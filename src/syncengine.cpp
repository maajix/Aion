#include "syncengine.h"
#include "planner.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslCertificate>
#include <QSslError>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QSysInfo>
#include <QTimer>

// Wire protocol this client speaks — must match the relay's RelayServer::protocolVersion().
constexpr int kSyncProtocol = 1;
// Pull batches stay small: a device applies them in one transaction.
constexpr int kBatchLimit = 200;
// Debounce after a local change (issue #35 rule 8) and the catch-up period.
constexpr int kDebounceMs = 1200;
constexpr int kPeriodicMs = 45'000;
// The relay hands out id ranges in 2^40 steps, but this app's row ids are int32
// (the phase-1 API). The client therefore maps its range index onto an int-safe
// stride instead of the raw base — same guarantee (no cross-device primary key
// collisions), a documented deviation until ids widen to 64-bit.
constexpr qint64 kRangeStep = 1LL << 40;
constexpr qint64 kIdStride = 50'000'000;

namespace {

// Config lives in the phase-1 sync_meta key/value table — no new tables before pairing.
constexpr auto kUrlKey = "sync.server_url";
constexpr auto kDeviceKey = "sync.device_id";
constexpr auto kTokenKey = "sync.token";
constexpr auto kPinKey = "sync.pin";
constexpr auto kCursorKey = "sync.cursor";
constexpr auto kHeldBackKey = "sync.held_back"; // issue #60: persisted notice + hold-back marker
constexpr auto kHoldbackFailedKey = "sync.holdback_failed"; // issue #63: marking failed — visible until unpair()

// Payloads carry the row columns plus the sender's base stamp under "__base"
// (issue #35 rule 2: the revision of the row as this device last saw it).
constexpr auto kBaseKey = "__base";

const QStringList kSyncTables { "tasks", "goals", "sessions", "color_tags" };

QString pkColumn(const QString &table)
{
    return table == QLatin1String("color_tags") ? QStringLiteral("color") : QStringLiteral("id");
}

// Row ids travel as strings (color_tags keys are colours); bind them with the
// type the column actually uses, or SQLite compares TEXT '42' against INTEGER 42.
QVariant bindId(const QString &table, const QString &rowId)
{
    if (table == QLatin1String("color_tags"))
        return rowId;
    return static_cast<qlonglong>(rowId.toLongLong());
}

QString configValue(QSqlDatabase database, const char *key)
{
    QSqlQuery q(database);
    q.prepare("SELECT value FROM sync_meta WHERE key=?");
    q.addBindValue(QLatin1String(key));
    if (q.exec() && q.next())
        return q.value(0).toString();
    return {};
}

bool setConfigValue(QSqlDatabase database, const char *key, const QString &value)
{
    QSqlQuery q(database);
    q.prepare("INSERT INTO sync_meta(key,value) VALUES (?,?) "
              "ON CONFLICT(key) DO UPDATE SET value=excluded.value");
    q.addBindValue(QLatin1String(key));
    q.addBindValue(value);
    return q.exec();
}

void clearConfigValue(QSqlDatabase database, const char *key)
{
    QSqlQuery q(database);
    q.prepare("DELETE FROM sync_meta WHERE key=?");
    q.addBindValue(QLatin1String(key));
    q.exec();
}

bool isLoopback(const QUrl &url)
{
    const auto host = url.host();
    return host == QLatin1String("localhost") || host.startsWith(QLatin1String("127."));
}

// A reply killed by our own pin check (abort in the sslErrors slot) or by Qt's
// handshake failure — either way the certificate behind it was not the pinned one.
bool isPinRejection(QNetworkReply *reply)
{
    return reply->property("aionPinRejected").toBool()
        || reply->error() == QNetworkReply::SslHandshakeFailedError;
}

QJsonValue toWire(const QVariant &value)
{
    if (!value.isValid() || value.isNull())
        return QJsonValue::Null;
    switch (value.typeId()) {
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
    case QMetaType::Double:
        return value.toDouble();
    default:
        return value.toString();
    }
}

qint64 jsonInt(const QJsonObject &object, const QString &key)
{
    return static_cast<qint64>(object.value(key).toDouble());
}

QJsonObject parseJson(QNetworkReply *reply)
{
    const auto doc = QJsonDocument::fromJson(reply->readAll());
    return doc.isObject() ? doc.object() : QJsonObject {};
}

// One row waiting to travel, frozen at its current stamp.
struct PendingOp {
    QString opId;
    QString table;
    QString rowId;
    qint64 stamp = 0;
    QJsonObject payload;
};

} // namespace

SyncEngine::SyncEngine(Planner *planner, QObject *parent)
    : QObject(parent), planner(planner), http(new QNetworkAccessManager(this))
{
    // A pairing from a previous session resumes silently (rule 8: sync at start).
    serverUrl = configValue(db(), kUrlKey);
    deviceId = configValue(db(), kDeviceKey);
    token = configValue(db(), kTokenKey);
    pin = configValue(db(), kPinKey);
    cursor = configValue(db(), kCursorKey).toLongLong();
    heldBack = configValue(db(), kHeldBackKey) == QLatin1String("1");
    // Issue #63: a hold-back marking failure outlives the session that hit it — until unpair()
    // removes the pairing, the settings section must keep warning across restarts.
    holdbackError = configValue(db(), kHoldbackFailedKey) == QLatin1String("1");
    if (!heldBack) {
        // Issue #60 review finding 4: a crash between writing sync_holdback and committing the
        // flag used to leave exactly that split — the table filled, the flag false, so pushBatch
        // ignored the table and legacy edits travelled unheld. Derive hold-back from the table's
        // contents too; a paired database always has the table, an unpaired one just says no.
        QSqlQuery guard(db());
        if (guard.exec("SELECT 1 FROM sync_holdback LIMIT 1") && guard.next())
            heldBack = true;
    }

    debounce = new QTimer(this);
    debounce->setSingleShot(true);
    debounce->setInterval(kDebounceMs);
    connect(debounce, &QTimer::timeout, this, [this] { startRound(); });

    periodic = new QTimer(this);
    periodic->setInterval(kPeriodicMs);
    connect(periodic, &QTimer::timeout, this, [this] { startRound(); });

    // Local edits schedule a debounced round (rule 8). Applying remote ops must
    // not re-trigger the loop — the flag covers the refresh() at batch end.
    connect(planner, &Planner::changed, this, [this] {
        if (!applying && enabled())
            debounce->start();
    });

    // TLS trust-on-first-use: pairing captures the certificate, every later
    // round accepts only that exact one (issue #35 security checklist).
    connect(http, &QNetworkAccessManager::sslErrors, this,
            [this](QNetworkReply *reply, const QList<QSslError> &errors) {
        bool onlyUntrusted = !errors.isEmpty();
        for (const auto &error : errors)
            onlyUntrusted = onlyUntrusted && (error.error() == QSslError::SelfSignedCertificate ||
                                              error.error() == QSslError::SelfSignedCertificateInChain ||
                                              error.error() == QSslError::UnableToGetLocalIssuerCertificate ||
                                              error.error() == QSslError::UnableToVerifyFirstCertificate);
        QByteArray digest;
        for (const auto &error : errors) {
            const auto candidate = error.certificate().digest(QCryptographicHash::Sha256);
            if (!candidate.isEmpty()) {
                digest = candidate;
                break;
            }
        }
        if (!onlyUntrusted || digest.isEmpty())
            return; // real problems (expiry, host mismatch) must always fail
        const QString fingerprint = QString::fromLatin1(digest.toHex());
        if (capturingPin) {
            pin = fingerprint;
            setConfigValue(db(), kPinKey, pin);
            reply->ignoreSslErrors();
        } else if (!pin.isEmpty() && pin == fingerprint) {
            reply->ignoreSslErrors();
        } else {
            // An unrecognised certificate: with a slot connected to sslErrors,
            // Qt 6 considers the connection handled and keeps it open — so an
            // explicit abort is what actually turns a pin mismatch into a
            // failed request. The property lets round handlers report it as an
            // impostor rather than a plain connectivity problem.
            reply->setProperty("aionPinRejected", true);
            reply->abort();
        }
        // Otherwise the errors stay in place: the request fails and the round
        // reports it — an impostor never gets or writes data.
    });

    if (enabled()) {
        installLedger();
        stateValue = QStringLiteral("idle");
        periodic->start();
    }
}

bool SyncEngine::enabled() const
{
    return !deviceId.isEmpty() && !token.isEmpty() && !serverUrl.isEmpty();
}

QSqlDatabase SyncEngine::db() const
{
    return planner->database();
}

QString SyncEngine::state() const { return stateValue; }
bool SyncEngine::paired() const { return enabled(); }
QString SyncEngine::suggestedDeviceName() const { return QSysInfo::machineHostName(); }
QString SyncEngine::errorText() const { return errorTextValue; }
qint64 SyncEngine::lastSyncMs() const { return lastSyncMsValue; }
bool SyncEngine::conflictPossible() const { return conflict; }

int SyncEngine::pendingCount() const
{
    if (!enabled())
        return 0;
    QSqlQuery q(db());
    if (q.exec("SELECT COUNT(*) FROM sync_dirty") && q.next())
        return q.value(0).toInt();
    return 0;
}

void SyncEngine::setState(const QString &value)
{
    if (stateValue == value)
        return;
    stateValue = value;
    emit statusChanged();
}

void SyncEngine::setError(const QString &message)
{
    errorTextValue = message;
    emit statusChanged();
}

void SyncEngine::failRound(const QString &message, bool hard)
{
    setError(message);
    setState(hard ? QStringLiteral("error") : QStringLiteral("offline"));
}

// ---------------------------------------------------------------------------
// The dirty ledger — installed only while paired, dropped by unpair().
// ---------------------------------------------------------------------------

void SyncEngine::installLedger()
{
    QSqlQuery q(db());
    // Dirty rows are marked by triggers; the guard table lets a remote apply
    // write through without re-enqueueing what it just applied.
    q.exec("CREATE TABLE IF NOT EXISTS sync_dirty (tbl TEXT NOT NULL, row_id TEXT NOT NULL, "
           "stamp INTEGER NOT NULL, deleted INTEGER NOT NULL DEFAULT 0, PRIMARY KEY (tbl, row_id))");
    q.exec("CREATE TABLE IF NOT EXISTS sync_seen (tbl TEXT NOT NULL, row_id TEXT NOT NULL, "
           "seen INTEGER NOT NULL, PRIMARY KEY (tbl, row_id))");
    q.exec("CREATE TABLE IF NOT EXISTS sync_guard (n INTEGER)");
    // Issue #60: rows that existed when this device paired into a populated relay.
    // pushBatch skips them — their ids predate the device's id range and could
    // silently overwrite a peer's same-numbered row via LWW.
    q.exec("CREATE TABLE IF NOT EXISTS sync_holdback (tbl TEXT NOT NULL, row_id TEXT NOT NULL, "
           "PRIMARY KEY (tbl, row_id))");
    for (const auto &table : kSyncTables) {
        const auto id = pkColumn(table);
        // Same statement shape for insert and update: mark the row dirty with
        // its newest stamp. The WHEN guard skips remote applies.
        q.exec(QStringLiteral("CREATE TRIGGER IF NOT EXISTS sync_dirty_%1 AFTER INSERT ON %1 "
                              "WHEN (SELECT COUNT(*) FROM sync_guard) = 0 BEGIN "
                              "INSERT INTO sync_dirty(tbl,row_id,stamp) VALUES('%1',NEW.%2,COALESCE(NEW.updated_at,0)) "
                              "ON CONFLICT(tbl,row_id) DO UPDATE SET stamp=excluded.stamp; END")
                   .arg(table, id));
        q.exec(QStringLiteral("CREATE TRIGGER IF NOT EXISTS sync_dirty_%1_u AFTER UPDATE ON %1 "
                              "WHEN (SELECT COUNT(*) FROM sync_guard) = 0 BEGIN "
                              "INSERT INTO sync_dirty(tbl,row_id,stamp) VALUES('%1',NEW.%2,COALESCE(NEW.updated_at,0)) "
                              "ON CONFLICT(tbl,row_id) DO UPDATE SET stamp=excluded.stamp; END")
                   .arg(table, id));
    }
    // Hard deletes travel through the phase-1 tombstone ledger.
    q.exec("CREATE TRIGGER IF NOT EXISTS sync_dirty_tombstones AFTER INSERT ON tombstones "
           "WHEN (SELECT COUNT(*) FROM sync_guard) = 0 BEGIN "
           "INSERT INTO sync_dirty(tbl,row_id,stamp,deleted) VALUES(NEW.tbl,NEW.id,NEW.deleted_hlc,1) "
           "ON CONFLICT(tbl,row_id) DO UPDATE SET stamp=excluded.stamp, deleted=1; END");
}

// ---------------------------------------------------------------------------
// Pairing
// ---------------------------------------------------------------------------

void SyncEngine::pair(const QString &url, const QString &code, const QString &deviceName)
{
    const QUrl parsed(url);
    if (!parsed.isValid() || !parsed.host().size() ||
        !(parsed.scheme() == QLatin1String("https") ||
          (parsed.scheme() == QLatin1String("http") && isLoopback(parsed)))) {
        emit pairFinished(false, tr("Use https:// for a sync server — plain http only works on this machine."));
        return;
    }
    // A fresh pairing replaces the old identity — and pins the new certificate TOFU.
    token.clear();
    deviceId.clear();
    pin.clear();
    capturingPin = true;

    auto *reply = http->post(buildRequest(parsed, "/pair", false),
                             QJsonDocument(QJsonObject{{"name", deviceName}, {"code", code}}).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, parsed]() {
        capturingPin = false;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto json = parseJson(reply);
        if (reply->error() == QNetworkReply::SslHandshakeFailedError) {
            setState(QStringLiteral("error"));
            emit pairFinished(false, tr("The server's certificate could not be trusted — check the address."));
        } else if (status == 426 || json.value("error").toString() == QLatin1String("protocol_mismatch")) {
            // Criterion 6: an incompatible relay must leave a visible error, not silence.
            setState(QStringLiteral("error"));
            emit pairFinished(false, tr("Sync protocol mismatch — update Aion on both machines."));
        } else if (status == 200 && json.contains("token") && json.contains("device_id")) {
            serverUrl = parsed.toString();
            deviceId = json.value("device_id").toString();
            token = json.value("token").toString();
            cursor = 0;
            setConfigValue(db(), kUrlKey, serverUrl);
            setConfigValue(db(), kDeviceKey, deviceId);
            setConfigValue(db(), kTokenKey, token);
            setConfigValue(db(), kPinKey, pin);
            setConfigValue(db(), kCursorKey, QStringLiteral("0"));
            // Jump the local id counters into this device's permanent range so
            // rows created here can never collide with a peer's (see kIdStride).
            const qint64 rangeIndex = qMax(qint64(1), jsonInt(json, "id_base") / kRangeStep);
            const qint64 floorValue = rangeIndex * kIdStride + 1;
            QSqlQuery bump(db());
            for (const auto &table : { "tasks", "goals", "sessions" }) {
                bump.prepare("INSERT INTO sync_meta(key,value) VALUES (?,?) "
                             "ON CONFLICT(key) DO UPDATE SET value="
                             "CAST(MAX(CAST(sync_meta.value AS INTEGER), excluded.value) AS TEXT)");
                bump.addBindValue(QStringLiteral("next_id:%1").arg(table));
                bump.addBindValue(QString::number(floorValue));
                bump.exec();
            }
            installLedger();
            periodic->start();
            setState(QStringLiteral("idle"));
            // Issue #63: a re-pairing starts clean — if this round's marking fails again, the
            // failure path sets the flag fresh; a stale one must not ride along in between.
            holdbackError = false;
            clearConfigValue(db(), kHoldbackFailedKey);
            // Issue #60: triggers only see future edits, so whatever was written before
            // pairing must be dealt with explicitly — seed it into an empty relay, or
            // hold it back and say so when the relay already has content of its own.
            assessLocalInventory(parsed.host());
        } else if (status == 401 || status == 403) {
            emit pairFinished(false, tr("The pairing code was not accepted — show it again on the server."));
        } else if (reply->error() != QNetworkReply::NoError) {
            emit pairFinished(false, tr("The server is not reachable: %1").arg(reply->errorString()));
        } else {
            emit pairFinished(false, tr("Pairing failed (HTTP %1).").arg(status));
        }
        reply->deleteLater();
    });
}

// ---------------------------------------------------------------------------
// Issue #60 — what happens to rows that were written before pairing
// ---------------------------------------------------------------------------

bool SyncEngine::existingDataHeldBack() const { return heldBack; }

bool SyncEngine::holdbackFailed() const { return holdbackError; }

bool SyncEngine::hasLocalInventory() const
{
    QSqlQuery q(db());
    if (!q.exec("SELECT (SELECT COUNT(*) FROM tasks WHERE deleted=0) "
                "+ (SELECT COUNT(*) FROM goals) "
                "+ (SELECT COUNT(*) FROM color_tags) "
                "+ (SELECT COUNT(*) FROM sessions WHERE ended IS NOT NULL)"))
        return false; // an unreadable database is not inventory we could push anyway
    return q.next() && q.value(0).toLongLong() > 0;
}

// Pairing into an empty relay: every live local row enters the dirty ledger in ONE
// transaction, each with its own HLC stamp — from there it travels as a normal op.
bool SyncEngine::seedLocalInventory()
{
    QSqlQuery q(db());
    if (!q.exec("BEGIN IMMEDIATE"))
        return false;
    const bool ok =
        q.exec("INSERT INTO sync_dirty(tbl,row_id,stamp) "
               "SELECT 'tasks', CAST(id AS TEXT), COALESCE(updated_at, 0) FROM tasks WHERE deleted=0 "
               "ON CONFLICT(tbl,row_id) DO UPDATE SET stamp=excluded.stamp") &&
        q.exec("INSERT INTO sync_dirty(tbl,row_id,stamp) "
               "SELECT 'goals', CAST(id AS TEXT), COALESCE(updated_at, 0) FROM goals WHERE TRUE "
               "ON CONFLICT(tbl,row_id) DO UPDATE SET stamp=excluded.stamp") &&
        // Open sessions never travel (rule 4) — they enter the ledger when they close.
        q.exec("INSERT INTO sync_dirty(tbl,row_id,stamp) "
               "SELECT 'sessions', CAST(id AS TEXT), COALESCE(updated_at, 0) FROM sessions WHERE ended IS NOT NULL "
               "ON CONFLICT(tbl,row_id) DO UPDATE SET stamp=excluded.stamp") &&
        q.exec("INSERT INTO sync_dirty(tbl,row_id,stamp) "
               "SELECT 'color_tags', color, COALESCE(updated_at, 0) FROM color_tags WHERE TRUE "
               "ON CONFLICT(tbl,row_id) DO UPDATE SET stamp=excluded.stamp");
    if (!ok || !q.exec("COMMIT")) {
        q.exec("ROLLBACK");
        return false;
    }
    emit statusChanged(); // the pending count just jumped — the settings line should show it
    return true;
}

// Pairing into a populated relay (or one whose contents could not be checked): record
// every row that already existed here. pushBatch skips them forever after — two separate
// inventories must never overwrite each other per row_id and LWW (the collision trap).
bool SyncEngine::markHeldBack()
{
    QSqlQuery q(db());
    if (!q.exec("BEGIN IMMEDIATE"))
        return false;
    const bool ok =
        q.exec("INSERT INTO sync_holdback(tbl,row_id) SELECT 'tasks', CAST(id AS TEXT) FROM tasks WHERE TRUE "
               "ON CONFLICT(tbl,row_id) DO NOTHING") &&
        q.exec("INSERT INTO sync_holdback(tbl,row_id) SELECT 'goals', CAST(id AS TEXT) FROM goals WHERE TRUE "
               "ON CONFLICT(tbl,row_id) DO NOTHING") &&
        q.exec("INSERT INTO sync_holdback(tbl,row_id) SELECT 'sessions', CAST(id AS TEXT) FROM sessions WHERE TRUE "
               "ON CONFLICT(tbl,row_id) DO NOTHING") &&
        q.exec("INSERT INTO sync_holdback(tbl,row_id) SELECT 'color_tags', color FROM color_tags WHERE TRUE "
               "ON CONFLICT(tbl,row_id) DO NOTHING");
    // The flag commits with the rows (issue #60 review finding 4): a crash can no longer leave
    // the table filled while the persisted flag still says false.
    const bool flagSet = setConfigValue(db(), kHeldBackKey, QStringLiteral("1"));
    if (!ok || !flagSet || !q.exec("COMMIT")) {
        q.exec("ROLLBACK");
        // Issue #63: the rows and the flag are gone together — but the fact that protection was
        // never installed must not be. Persist it outside the dead transaction (writing inside
        // would roll it back too) so the paired section can warn about the unheld inventory now,
        // after a restart, and until unpair(). The error text alone renders nowhere: state stays
        // "idle" and pairMessage lives in the unpaired column. Even when this write itself fails,
        // the session keeps showing the notice; the retry on the next round costs nothing.
        setConfigValue(db(), kHoldbackFailedKey, QStringLiteral("1"));
        if (!holdbackError) {
            holdbackError = true;
            emit statusChanged();
        }
        return false;
    }
    heldBack = true;
    emit statusChanged();
    return true;
}

// Ask the relay whether anyone else is home. Empty registry AND head == 0 (a cleared
// buffer from a removed device still counts as populated) → seed the inventory and let
// it flow; anything else, including an unreachable /status, holds it back — partial
// syncs must never happen quietly.
void SyncEngine::assessLocalInventory(const QString &host)
{
    if (!hasLocalInventory()) {
        emit pairFinished(true, tr("Paired with %1.").arg(host));
        return;
    }
    auto *reply = http->get(buildRequest(QUrl(serverUrl), "/status", true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, host]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto json = parseJson(reply);
        reply->deleteLater();
        bool emptyRelay = status == 200 && jsonInt(json, "head") == 0;
        if (emptyRelay) {
            for (const auto &entry : json.value("devices").toArray())
                if (entry.toObject().value("id").toString() != deviceId) {
                    emptyRelay = false;
                    break;
                }
        }
        if (emptyRelay && seedLocalInventory()) {
            startRound(); // no reason to wait for the periodic catch-up
            emit pairFinished(true, tr("Paired with %1 — transferring your existing data.").arg(host));
        } else if (!markHeldBack()) {
            // Issue #60 review finding 3: nothing was actually held back — the pairing message
            // must not promise protection, and the paired section must show why in red.
            setError(tr("Existing local data could not be protected — unpair and try again."));
            emit pairFinished(true, tr("Paired with %1 — existing local data could not be protected. Unpair and try again.").arg(host));
        } else {
            emit pairFinished(true, tr("Paired with %1 — existing local data stays on this device.").arg(host));
        }
    });
}

void SyncEngine::unpair()
{
    if (!enabled())
        return;
    // Criterion 5 the other way around: removing the pairing removes every
    // trace of the machinery from the database again.
    QSqlQuery q(db());
    for (const auto &table : kSyncTables) {
        q.exec(QStringLiteral("DROP TRIGGER IF EXISTS sync_dirty_%1").arg(table));
        q.exec(QStringLiteral("DROP TRIGGER IF EXISTS sync_dirty_%1_u").arg(table));
    }
    q.exec("DROP TRIGGER IF EXISTS sync_dirty_tombstones");
    q.exec("DROP TABLE IF EXISTS sync_dirty");
    q.exec("DROP TABLE IF EXISTS sync_seen");
    q.exec("DROP TABLE IF EXISTS sync_guard");
    q.exec("DROP TABLE IF EXISTS sync_holdback");
    for (const auto *key : { kUrlKey, kDeviceKey, kTokenKey, kPinKey, kCursorKey, kHeldBackKey, kHoldbackFailedKey })
        clearConfigValue(db(), key);
    serverUrl.clear();
    deviceId.clear();
    token.clear();
    pin.clear();
    heldBack = false;
    holdbackError = false;
    cursor = 0;
    reportedTask = -1;
    periodic->stop();
    debounce->stop();
    setError({});
    setState(QStringLiteral("off"));
}

void SyncEngine::syncNow()
{
    if (!enabled())
        return;
    debounce->stop();
    startRound();
}

// ---------------------------------------------------------------------------
// The round: push → pull → apply → ack → info channel
// ---------------------------------------------------------------------------

void SyncEngine::startRound()
{
    if (!enabled() || roundRunning)
        return;
    roundRunning = true;
    // The conflict flag reports the latest apply only — a resolved history
    // must not keep the status line yellow forever.
    conflict = false;
    setState(QStringLiteral("syncing"));
    pushBatch([this](bool ok) {
        if (ok)
            pullStep([this](bool pulled) { finishRound(pulled); });
        else
            finishRound(false);
    });
}

void SyncEngine::finishRound(bool ok)
{
    roundRunning = false;
    if (ok) {
        lastSyncMsValue = QDateTime::currentMSecsSinceEpoch();
        setState(QStringLiteral("idle"));
    }
    emit statusChanged();
    emit syncFinished(ok);
}

QNetworkRequest SyncEngine::buildRequest(const QUrl &base, const QString &path, bool withAuth) const
{
    QNetworkRequest request { QUrl(base.toString() + path) };
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("X-Aion-Sync-Protocol", QByteArray::number(kSyncProtocol));
    if (withAuth && !token.isEmpty())
        request.setRawHeader("Authorization", QByteArray("Bearer ") + token.toUtf8());
    return request;
}

void SyncEngine::pushBatch(const std::function<void(bool)> &done)
{
    // Freeze the dirty set and build wire ops from the current row state.
    QSqlQuery list(db());
    if (!list.exec(QStringLiteral(
            "SELECT tbl,row_id,stamp,deleted FROM sync_dirty ORDER BY stamp LIMIT %1").arg(kBatchLimit))) {
        failRound(tr("The local change ledger could not be read."), true);
        done(false);
        return;
    }
    QList<PendingOp> batch;
    QList<QPair<QString, QString>> heldBackEntries; // issue #60: never travel, drop from ledger
    while (list.next()) {
        PendingOp op;
        op.table = list.value(0).toString();
        op.rowId = list.value(1).toString();
        op.stamp = list.value(2).toLongLong();
        const bool deleted = list.value(3).toInt() != 0;
        if (!kSyncTables.contains(op.table))
            continue; // unknown table in the ledger — nothing on the wire knows it

        if (heldBack) {
            QSqlQuery keep(db());
            keep.prepare("SELECT 1 FROM sync_holdback WHERE tbl=? AND row_id=?");
            keep.addBindValue(op.table);
            keep.addBindValue(op.rowId);
            if (keep.exec() && keep.next()) {
                heldBackEntries.append(qMakePair(op.table, op.rowId));
                continue; // pre-pairing row: its id predates our range — edits stay local
            }
        }

        if (deleted) {
            op.payload = { { "deleted", 1 }, { "deleted_hlc", static_cast<double>(op.stamp) } };
        } else {
            QSqlQuery row(db());
            row.prepare(QStringLiteral("SELECT * FROM %1 WHERE %2=?").arg(op.table, pkColumn(op.table)));
            row.addBindValue(bindId(op.table, op.rowId));
            if (!row.exec() || !row.next())
                continue; // row vanished — the ledger entry is stale
            const auto record = row.record();
            // Rule 4: open sessions never travel. When it closes, the update
            // trigger marks it dirty again with a fresh stamp.
            if (op.table == QLatin1String("sessions") && record.value("ended").isNull())
                continue;
            for (int i = 0; i < record.count(); ++i)
                op.payload.insert(record.fieldName(i), toWire(record.value(i)));
            QSqlQuery seen(db());
            seen.prepare("SELECT seen FROM sync_seen WHERE tbl=? AND row_id=?");
            seen.addBindValue(op.table);
            seen.addBindValue(op.rowId);
            const qint64 base = (seen.exec() && seen.next()) ? seen.value(0).toLongLong() : 0;
            op.payload.insert(QLatin1String(kBaseKey), static_cast<double>(base));
        }
        op.opId = QStringLiteral("%1:%2:%3").arg(op.table, op.rowId, QString::number(op.stamp));
        batch.append(op);
    }

    // Pre-pairing rows leave the ledger without ever going on the wire — otherwise they
    // would inflate the pending count and re-enter this batch every round.
    if (!heldBackEntries.isEmpty()) {
        QSqlQuery drop(db());
        drop.prepare("DELETE FROM sync_dirty WHERE tbl=? AND row_id=?");
        for (const auto &entry : heldBackEntries) {
            drop.addBindValue(entry.first);
            drop.addBindValue(entry.second);
            drop.exec();
        }
    }

    // Drop ledger entries for rows that must not travel (open sessions).
    QJsonArray wire;
    for (const auto &op : batch) {
        QJsonObject entry { { "op_id", op.opId }, { "tbl", op.table },
                            { "row_id", op.rowId }, { "payload", op.payload } };
        wire.append(entry);
    }
    if (wire.isEmpty()) {
        // Flush the stale open-session markers that were skipped above.
        QSqlQuery sweep(db());
        sweep.exec("DELETE FROM sync_dirty WHERE tbl='sessions' AND deleted=0 AND "
                   "row_id IN (SELECT id FROM sessions WHERE ended IS NULL)");
        done(true);
        return;
    }

    auto *reply = http->post(buildRequest(QUrl(serverUrl), "/push", true),
                             QJsonDocument(QJsonObject { { "ops", wire } }).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, batch, done]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (isPinRejection(reply)) {
            failRound(tr("The server's certificate does not match the pinned one — possible impostor."), true);
            reply->deleteLater();
            done(false);
            return;
        }
        if (status == 0) {
            failRound(tr("The sync server is not reachable — changes are held locally."), false);
            reply->deleteLater();
            done(false);
            return;
        }
        if (status == 426) {
            failRound(tr("Sync protocol mismatch — update Aion on both machines."), true);
            reply->deleteLater();
            done(false);
            return;
        }
        if (status != 200) {
            failRound(tr("The server rejected the push (HTTP %1).").arg(status), status == 401);
            reply->deleteLater();
            done(false);
            return;
        }
        // Adopt the relay's view of our cursor — it only advances over ops we
        // have demonstrably seen (own pushes when caught up), so one number
        // line governs push and pull.
        const auto json = parseJson(reply);
        reply->deleteLater();
        const qint64 serverCursor = jsonInt(json, "cursor");
        if (serverCursor > cursor) {
            cursor = serverCursor;
            setConfigValue(db(), kCursorKey, QString::number(cursor));
        }
        // The relay implicitly acked our own ops: clear exactly what was sent,
        // and only if nothing newer happened locally in the meantime.
        QSqlQuery cleared(db());
        cleared.prepare("DELETE FROM sync_dirty WHERE tbl=? AND row_id=? AND stamp=?");
        QSqlQuery seen(db());
        seen.prepare("INSERT INTO sync_seen(tbl,row_id,seen) VALUES (?,?,?) "
                     "ON CONFLICT(tbl,row_id) DO UPDATE SET seen=excluded.seen");
        for (const auto &op : batch) {
            cleared.addBindValue(op.table);
            cleared.addBindValue(op.rowId);
            cleared.addBindValue(op.stamp);
            cleared.exec();
            seen.addBindValue(op.table);
            seen.addBindValue(op.rowId);
            seen.addBindValue(op.stamp);
            seen.exec();
        }
        if (pendingCount() > 0)
            pushBatch(done); // more than one batch waiting
        else
            done(true);
    });
}


void SyncEngine::pullStep(const std::function<void(bool)> &done)
{
    auto *reply = http->get(buildRequest(QUrl(serverUrl),
                                         QStringLiteral("/pull?since=%1").arg(cursor), true));
    connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool pinnedMismatch = isPinRejection(reply);
        const auto json = parseJson(reply);
        reply->deleteLater();
        if (pinnedMismatch) {
            failRound(tr("The server's certificate does not match the pinned one — possible impostor."), true);
            done(false);
            return;
        }
        if (status == 409) {
            // Never silently skip deltas behind the purge floor (issue #35):
            // the device must bootstrap from a peer before it can sync again.
            failRound(tr("The relay already discarded changes this device never saw — "
                         "bootstrap it from a paired device, then pair again."), true);
            done(false);
            return;
        }
        if (status == 426) {
            failRound(tr("Sync protocol mismatch — update Aion on both machines."), true);
            done(false);
            return;
        }
        if (status == 0) {
            failRound(tr("The sync server is not reachable — changes are held locally."), false);
            done(false);
            return;
        }
        if (status != 200) {
            failRound(tr("The server rejected the pull (HTTP %1).").arg(status), status == 401);
            done(false);
            return;
        }
        const auto ops = json.value("ops").toArray();
        qint64 maxSeq = cursor;
        if (!applyBatch(ops, maxSeq)) {
            failRound(tr("Incoming changes could not be applied and were rolled back."), true);
            done(false);
            return;
        }
        if (maxSeq > cursor) {
            cursor = maxSeq;
            setConfigValue(db(), kCursorKey, QString::number(cursor));
            ackStep(cursor, done);
        } else {
            reportRunning(done);
        }
    });
}

bool SyncEngine::applyBatch(const QJsonArray &ops, qint64 &maxSeq)
{
    if (ops.isEmpty())
        return true;
    auto database = db();
    QSqlQuery q(database);
    if (!q.exec("BEGIN IMMEDIATE"))
        return false;
    // Rule 3: a task may arrive after the goal it references — deferred keys
    // hold the checks until the whole batch is in.
    q.exec("PRAGMA defer_foreign_keys = ON");
    // Remote writes must not re-enter our own ledger.
    q.exec("INSERT INTO sync_guard(n) VALUES (1)");

    bool ok = true;
    for (const auto &entry : ops) {
        const auto op = entry.toObject();
        maxSeq = qMax(maxSeq, static_cast<qint64>(op.value("seq").toDouble()));
        if (op.value("device_from").toString() == deviceId)
            continue; // our own echo — the cursor already covers it
        const auto table = op.value("tbl").toString();
        const auto rowId = op.value("row_id").toString();
        if (!kSyncTables.contains(table))
            continue;
        auto payload = op.value("payload").toObject();
        const qint64 base = static_cast<qint64>(payload.value(QLatin1String(kBaseKey)).toDouble());
        payload.remove(QLatin1String(kBaseKey));

        if (payload.value("deleted").toInt() != 0) {
            // Delete op: an explicit tombstone, or a soft-deleted row whose
            // payload itself carries deleted=1 (Planner keeps such rows for
            // undo). Either way the newer stamp wins; a local copy edited
            // after the sender's base and then deleted over is a conflict.
            const qint64 deletedHlc = qMax(jsonInt(payload, "deleted_hlc"), jsonInt(payload, "updated_at"));
            QSqlQuery probe(database);
            probe.prepare(QStringLiteral("SELECT updated_at FROM %1 WHERE %2=?").arg(table, pkColumn(table)));
            probe.addBindValue(bindId(table, rowId));
            if (probe.exec() && probe.next()) {
                const qint64 localHlc = probe.value(0).isNull() ? 0 : probe.value(0).toLongLong();
                if (deletedHlc > localHlc && base < localHlc)
                    conflict = true; // deleted a state the sender never saw
            }
            // Tasks are only ever *soft*-deleted (Planner's model keeps the row;
            // sessions cascade below); every other table leaves no trace but a
            // tombstone. The DELETE is LWW-guarded either way.
            if (table == QLatin1String("tasks")) {
                QSqlQuery soft(database);
                soft.prepare("UPDATE tasks SET deleted=1, updated_at=? WHERE id=? "
                             "AND (updated_at IS NULL OR updated_at <= ?)");
                soft.addBindValue(deletedHlc);
                soft.addBindValue(bindId(table, rowId));
                soft.addBindValue(deletedHlc);
                if (!soft.exec()) { ok = false; break; }
            } else {
                QSqlQuery remove(database);
                remove.prepare(QStringLiteral("DELETE FROM %1 WHERE %2=? AND (updated_at IS NULL OR updated_at <= ?)")
                                   .arg(table, pkColumn(table)));
                remove.addBindValue(bindId(table, rowId));
                remove.addBindValue(deletedHlc);
                if (!remove.exec()) { ok = false; break; }
            }
            QSqlQuery tomb(database);
            tomb.prepare("INSERT INTO tombstones(tbl,id,deleted_hlc) VALUES (?,?,?) "
                         "ON CONFLICT(tbl,id) DO UPDATE SET deleted_hlc=excluded.deleted_hlc");
            tomb.addBindValue(table);
            tomb.addBindValue(rowId);
            tomb.addBindValue(deletedHlc);
            if (!tomb.exec()) { ok = false; break; }
            continue;
        }

        const qint64 incomingHlc = jsonInt(payload, "updated_at");
        if (incomingHlc <= 0)
            continue; // un-stamped row — cannot take part in LWW
        // Rule 4: open sessions never apply (the one_focus index trap).
        if (table == QLatin1String("sessions") && payload.value("ended").isNull())
            continue;

        // Local state decides LWW and the conflict report (rule 2).
        QSqlQuery local(database);
        local.prepare(QStringLiteral("SELECT updated_at FROM %1 WHERE %2=?").arg(table, pkColumn(table)));
        local.addBindValue(bindId(table, rowId));
        qint64 localHlc = -1;
        if (local.exec() && local.next())
            localHlc = local.value(0).isNull() ? 0 : local.value(0).toLongLong();
        if (localHlc >= 0) {
            // The winner overwrites a state the sender never saw → real conflict.
            if (incomingHlc > localHlc && base < localHlc)
                conflict = true;
            if (incomingHlc <= localHlc)
                continue; // we are newer — keep ours
        }

        // Upsert the payload's columns that this schema knows. Numbers bind as
        // doubles and SQLite column affinity converts them losslessly (task ids
        // to INTEGER, sort_key keeps its fractional order).
        QSqlQuery info(database);
        QStringList known;
        if (info.exec(QStringLiteral("PRAGMA table_info(%1)").arg(table))) {
            while (info.next())
                known << info.value(1).toString();
        }
        const auto pk = pkColumn(table);
        QStringList keys;
        for (auto it = payload.begin(); it != payload.end(); ++it) {
            if (known.contains(it.key()))
                keys << it.key();
        }
        if (!keys.contains(pk))
            keys.prepend(pk);
        QString setList;
        for (const auto &key : keys) {
            if (key == pk)
                continue;
            if (!setList.isEmpty())
                setList += ',';
            setList += QStringLiteral("%1=excluded.%1").arg(key);
        }
        QSqlQuery upsert(database);
        upsert.prepare(QStringLiteral("INSERT INTO %1 (%2) VALUES (%3) ON CONFLICT(%4) DO UPDATE SET %5")
                           .arg(table, keys.join(','),
                                QStringList(keys.size(), QStringLiteral("?")).join(','), pk, setList));
        for (const auto &key : keys)
            upsert.addBindValue(key == pk ? bindId(table, rowId) : payload.value(key).toVariant());
        if (!upsert.exec()) { ok = false; break; }

        QSqlQuery seen(database);
        seen.prepare("INSERT INTO sync_seen(tbl,row_id,seen) VALUES (?,?,?) "
                     "ON CONFLICT(tbl,row_id) DO UPDATE SET seen=excluded.seen");
        seen.addBindValue(table);
        seen.addBindValue(rowId);
        seen.addBindValue(incomingHlc);
        seen.exec();
    }

    // Invariants restored inside the same transaction (deferred FKs are only
    // checked at COMMIT): sessions die with their task — tombstoned, so the
    // removal propagates — nullable references to vanished goals go NULL, and
    // a tasks row is never hard-deleted: Planner's model keeps it soft.
    if (ok) {
        QSqlQuery clean(database);
        ok = clean.exec("INSERT INTO tombstones(tbl,id,deleted_hlc) "
                        "SELECT 'sessions', s.id, COALESCE(s.updated_at, 0) FROM sessions s "
                        "WHERE s.task NOT IN (SELECT id FROM tasks WHERE deleted=0) "
                        "ON CONFLICT(tbl,id) DO UPDATE SET deleted_hlc=excluded.deleted_hlc") &&
             clean.exec("DELETE FROM sessions WHERE task NOT IN "
                        "(SELECT id FROM tasks WHERE deleted=0)") &&
             clean.exec("UPDATE tasks SET goal=NULL WHERE goal IS NOT NULL "
                        "AND goal NOT IN (SELECT id FROM goals)") &&
             clean.exec("UPDATE sessions SET goal=NULL WHERE goal IS NOT NULL "
                        "AND goal NOT IN (SELECT id FROM goals)") &&
             clean.exec("UPDATE tasks SET previous=NULL WHERE previous IS NOT NULL "
                        "AND previous NOT IN (SELECT id FROM tasks)");
    }

    // Rule 6: focus_state must not keep a task id that this batch invalidated —
    // and the open session on it ends, or "active" would still show the ghost.
    if (ok) {
        QSqlQuery focus(database);
        ok = focus.exec("UPDATE focus_state SET task=NULL WHERE task IS NOT NULL "
                        "AND task NOT IN (SELECT id FROM tasks WHERE deleted=0)") &&
             focus.exec("UPDATE sessions SET ended=MAX(started, CAST(strftime('%s','now') AS INTEGER)) "
                        "WHERE ended IS NULL AND task NOT IN (SELECT id FROM tasks WHERE deleted=0)");
    }
    q.exec("DELETE FROM sync_guard");
    if (!ok || !q.exec("COMMIT")) {
        q.exec("ROLLBACK");
        return false;
    }
    // The UI must see applied changes — while the guard flag is up, so this
    // does not schedule a debounced round of our own echo.
    applying = true;
    planner->refresh();
    applying = false;
    return true;
}

void SyncEngine::ackStep(qint64 newCursor, const std::function<void(bool)> &done)
{
    auto *reply = http->post(buildRequest(QUrl(serverUrl), "/ack", true),
                             QJsonDocument(QJsonObject { { "cursor", static_cast<double>(newCursor) } })
                                 .toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, done]() {
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        reply->deleteLater();
        if (status != 200) {
            // The cursor is stored locally — the next round re-acks. Not fatal.
            reportRunning(done);
            return;
        }
        reportRunning(done);
    });
}

void SyncEngine::reportRunning(const std::function<void(bool)> &done)
{
    // Rule 5: the open session is reported to the info channel — never as an op.
    QSqlQuery q(db());
    qint64 task = -1;
    qint64 since = 0;
    if (q.exec("SELECT task, started FROM sessions WHERE ended IS NULL ORDER BY started DESC LIMIT 1") && q.next()) {
        task = q.value(0).toLongLong();
        since = q.value(1).toLongLong();
    }
    if (task == reportedTask && (task < 0 || since == reportedSince)) {
        done(true);
        return;
    }
    QJsonObject body;
    if (task < 0)
        body.insert("task", QJsonValue::Null);
    else
        body.insert("task", static_cast<double>(task));
    auto *reply = http->post(buildRequest(QUrl(serverUrl), "/running", true),
                             QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, task, since, done]() {
        if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200) {
            reportedTask = task;
            reportedSince = since;
        }
        reply->deleteLater();
        done(true); // info channel is best-effort — never fails a round
    });
}
