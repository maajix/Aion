#include "relayserver.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUuid>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrlQuery>

namespace {

// Requests above this size are rejected outright — the relay is a buffer for
// planning rows, not a file service.
constexpr qint64 kMaxBodyBytes = 1 << 20;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString randomToken(int bytes)
{
    QByteArray raw(bytes, Qt::Uninitialized);
    auto *rng = QRandomGenerator::system();
    for (int i = 0; i < raw.size(); ++i)
        raw[i] = static_cast<char>(rng->bounded(256));
    return QString::fromLatin1(raw.toHex());
}

QString newPairingCode()
{
    // Six digits; generate()%range avoids the bounded(double,double) overload,
    // which would store a decimal string instead of a code.
    return QString::number(100000 + QRandomGenerator::system()->generate() % 900000);
}

QJsonObject parseObject(const QByteArray &body)
{
    const auto doc = QJsonDocument::fromJson(body);
    return doc.isObject() ? doc.object() : QJsonObject();
}

QByteArray jsonResponse(int status, const QJsonObject &payload)
{
    static const QHash<int, QByteArray> reasons{
        {200, "OK"}, {400, "Bad Request"}, {401, "Unauthorized"}, {403, "Forbidden"},
        {404, "Not Found"}, {409, "Conflict"}, {413, "Payload Too Large"},
        {426, "Upgrade Required"}, {431, "Request Header Fields Too Large"}};
    const QByteArray body = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    QByteArray head = "HTTP/1.1 " + QByteArray::number(status) + " " + reasons.value(status, "OK") +
                      "\r\nContent-Type: application/json\r\nContent-Length: " +
                      QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n";
    return head + body;
}

// A QTcpServer that hands out TLS sockets when a certificate was configured.
class RelayTcpServer final : public QTcpServer
{
public:
    explicit RelayTcpServer(QObject *parent = nullptr) : QTcpServer(parent) {}

    QSslConfiguration tls;
    bool useTls = false;

protected:
    void incomingConnection(qintptr socketDescriptor) override
    {
        if (!useTls) {
            QTcpServer::incomingConnection(socketDescriptor);
            return;
        }
        auto *ssl = new QSslSocket;
        ssl->setSslConfiguration(tls);
        if (!ssl->setSocketDescriptor(socketDescriptor)) {
            delete ssl;
            return;
        }
        ssl->startServerEncryption();
        addPendingConnection(ssl);
    }
};

} // namespace

RelayServer::RelayServer(QObject *parent) : QObject(parent) {}

RelayServer::~RelayServer()
{
    stop();
}

int RelayServer::protocolVersion()
{
    return 1;
}

bool RelayServer::initSchema()
{
    QSqlQuery q(db);
    // Info channel for running sessions (issue #35 rule 5): reported state,
    // never an op — it must not participate in the purge either. Added by
    // column check so reopening a database that already has them stays valid.
    bool hasRunningColumn = false;
    if (q.exec("PRAGMA table_info(devices)")) {
        while (q.next()) {
            if (q.value(1).toString() == "running_task") {
                hasRunningColumn = true;
                break;
            }
        }
    }
    if (!q.exec("CREATE TABLE IF NOT EXISTS devices ("
                "id TEXT PRIMARY KEY, name TEXT NOT NULL, token TEXT NOT NULL UNIQUE, "
                "created_ms INTEGER NOT NULL, last_seen_ms INTEGER NOT NULL, cursor INTEGER NOT NULL DEFAULT 0)") ||
        (!hasRunningColumn &&
         (!q.exec("ALTER TABLE devices ADD COLUMN running_task INTEGER") ||
          !q.exec("ALTER TABLE devices ADD COLUMN running_since_ms INTEGER"))) ||
        !q.exec("CREATE TABLE IF NOT EXISTS ops ("
                "seq INTEGER PRIMARY KEY AUTOINCREMENT, op_id TEXT UNIQUE NOT NULL, "
                "device_from TEXT NOT NULL, tbl TEXT NOT NULL, row_id TEXT NOT NULL, "
                "payload TEXT, pushed_ms INTEGER NOT NULL)") ||
        !q.exec("CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)") ||
        !q.exec("INSERT OR IGNORE INTO meta(key,value) VALUES ('purge_floor','0')") ||
        !q.exec("INSERT OR IGNORE INTO meta(key,value) VALUES ('head','0')") ||
        !q.exec("INSERT OR IGNORE INTO meta(key,value) VALUES ('next_range','1')"))
        return false;
    QSqlQuery code(db);
    if (!code.exec("SELECT value FROM meta WHERE key='pairing_code'"))
        return false;
    if (code.next() && !code.value(0).toString().isEmpty())
        return true;
    QSqlQuery seed(db);
    seed.prepare("INSERT INTO meta(key,value) VALUES ('pairing_code',?)");
    seed.addBindValue(newPairingCode());
    return seed.exec();
}

bool RelayServer::start(const QString &dataDir, const QString &bindHost, quint16 port,
                        const QString &certificatePath, const QString &keyPath)
{
    if (server)
        return true;
    if (!QDir().mkpath(dataDir)) {
        qWarning("sync relay: cannot create data dir %s", qPrintable(dataDir));
        return false;
    }

    connectionName = QStringLiteral("relay-%1").arg(QUuid::createUuid().toString());
    db = QSqlDatabase::addDatabase("QSQLITE", connectionName);
    db.setDatabaseName(dataDir + "/relay.db");
    db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=5000");
    if (!db.open()) {
        qWarning("sync relay: cannot open store: %s", qPrintable(db.lastError().text()));
        return false;
    }
    if (!initSchema()) {
        qWarning("sync relay: schema init failed: %s", qPrintable(db.lastError().text()));
        return false;
    }

    server = new RelayTcpServer(this);
    if (!certificatePath.isEmpty() && !keyPath.isEmpty()) {
        QFile cert(certificatePath), key(keyPath);
        if (!cert.open(QIODevice::ReadOnly) || !key.open(QIODevice::ReadOnly)) {
            qWarning("sync relay: cannot read certificate or key");
            return false;
        }
        const auto sslCert = QSslCertificate::fromDevice(&cert, QSsl::Pem).value(0);
        const QByteArray keyBytes = key.readAll();
        QSslKey sslKey(keyBytes, QSsl::Rsa, QSsl::Pem);
        if (sslKey.isNull())
            sslKey = QSslKey(keyBytes, QSsl::Ec, QSsl::Pem);
        if (sslCert.isNull() || sslKey.isNull()) {
            qWarning("sync relay: certificate or key could not be parsed");
            return false;
        }
        QSslConfiguration tls;
        tls.setLocalCertificate(sslCert);
        tls.setPrivateKey(sslKey);
        auto *relay = static_cast<RelayTcpServer *>(server);
        relay->tls = tls;
        relay->useTls = true;
    }
    if (!server->listen(QHostAddress(bindHost), port)) {
        qWarning("sync relay: cannot listen on %s:%u: %s", qPrintable(bindHost), port,
                 qPrintable(server->errorString()));
        return false;
    }
    connect(server, &QTcpServer::newConnection, this, &RelayServer::handleNewConnection);
    return true;
}

void RelayServer::stop()
{
    if (server) {
        server->close();
        delete std::exchange(server, nullptr);
    }
    if (db.isValid()) {
        const auto name = connectionName;
        db = {};
        QSqlDatabase::removeDatabase(name);
    }
}

quint16 RelayServer::port() const
{
    return server ? server->serverPort() : 0;
}

QString RelayServer::pairingCode() const
{
    QSqlQuery q(db);
    if (q.exec("SELECT value FROM meta WHERE key='pairing_code'") && q.next())
        return q.value(0).toString();
    return {};
}

qint64 RelayServer::head() const
{
    QSqlQuery q(db);
    if (q.exec("SELECT value FROM meta WHERE key='head'") && q.next())
        return q.value(0).toLongLong();
    return 0;
}

qint64 RelayServer::floor() const
{
    QSqlQuery q(db);
    if (q.exec("SELECT CAST(value AS INTEGER) FROM meta WHERE key='purge_floor'") && q.next())
        return q.value(0).toLongLong();
    return 0;
}

void RelayServer::purge()
{
    // Consumption-based retention: an op may only go once every registered
    // device has acknowledged it (Pravega-style truncation). With no devices
    // there is nobody to ack — keep everything instead of purging into void.
    //
    // Issue #60: a lone device must not purge its own history either. Pairing
    // is open-ended (any PIN can join at any time), and a device that pairs
    // later rebuilds from the ops pushed before it existed — the exact rows a
    // first device seeded after pairing. Only once a second device has seen
    // the log does every future joiner's need for the old range reduce to the
    // documented bootstrap path. Growth of one device's op stream is tiny
    // (one small row per edit); explicit removal still releases the bound.
    QSqlQuery count(db);
    if (!count.exec("SELECT COUNT(*) FROM devices") || !count.next() ||
        count.value(0).toInt() < 2)
        return;
    QSqlQuery min(db);
    if (!min.exec("SELECT MIN(cursor) FROM devices") || !min.next())
        return;
    const QVariant bound = min.value(0);
    if (bound.isNull())
        return;
    const qint64 keepUpTo = bound.toLongLong();
    QSqlQuery del(db);
    del.prepare("DELETE FROM ops WHERE seq <= ?");
    del.addBindValue(keepUpTo);
    if (!del.exec())
        return;
    QSqlQuery meta(db);
    meta.prepare("UPDATE meta SET value=? WHERE key='purge_floor' AND CAST(value AS INTEGER) < ?");
    meta.addBindValue(QString::number(keepUpTo));
    meta.addBindValue(keepUpTo);
    meta.exec();
}

QJsonObject RelayServer::deviceRow(const QString &id, qint64 headValue) const
{
    QSqlQuery q(db);
    q.prepare("SELECT name, created_ms, last_seen_ms, cursor, running_task, "
              "running_since_ms FROM devices WHERE id=?");
    q.addBindValue(id);
    if (!q.exec() || !q.next())
        return {};
    QJsonObject row;
    row.insert("id", id);
    row.insert("name", q.value(0).toString());
    row.insert("created_ms", static_cast<double>(q.value(1).toLongLong()));
    row.insert("last_seen_ms", static_cast<double>(q.value(2).toLongLong()));
    row.insert("cursor", static_cast<double>(q.value(3).toLongLong()));
    row.insert("behind", static_cast<double>(headValue - q.value(3).toLongLong()));
    // Running-session info channel: only reported while a task is running.
    if (!q.value(4).isNull()) {
        row.insert("running_task", static_cast<double>(q.value(4).toLongLong()));
        row.insert("running_since_ms", static_cast<double>(q.value(5).toLongLong()));
    }
    return row;
}

QJsonObject RelayServer::statusJson() const
{
    const qint64 headValue = head();
    QJsonArray devices;
    QSqlQuery q(db);
    // Gather the ids first: deviceRow runs its own query, and a second active
    // query on this connection would invalidate the outer result.
    QStringList ids;
    if (q.exec("SELECT id FROM devices ORDER BY created_ms")) {
        while (q.next())
            ids.append(q.value(0).toString());
    }
    for (const auto &id : ids)
        devices.append(deviceRow(id, headValue));
    qint64 oldestPendingAge = 0;
    if (q.exec("SELECT COUNT(*), COALESCE(MIN(pushed_ms),0) FROM ops") && q.next() && q.value(0).toLongLong() > 0)
        oldestPendingAge = nowMs() - q.value(1).toLongLong();
    // Complete means: every registered device has caught up to head. With no
    // devices at all nothing can ever be acknowledged, so an empty registry
    // with pending work reads as incomplete (shutdown warning basis).
    bool complete = true;
    if (q.exec("SELECT COALESCE(MIN(cursor),0) FROM devices") && q.next()) {
        const qint64 slowest = q.value(0).toLongLong();
        complete = devices.isEmpty() ? headValue == 0 : slowest >= headValue;
    }
    return {{"ok", true},
            {"protocol", protocolVersion()},
            {"head", static_cast<double>(headValue)},
            {"floor", static_cast<double>(floor())},
            {"complete", complete},
            {"oldest_pending_age_ms", static_cast<double>(oldestPendingAge)},
            {"devices", devices}};
}

QJsonObject RelayServer::pullOps(qint64 since, qint64 headValue) const
{
    QJsonArray ops;
    QSqlQuery q(db);
    q.prepare("SELECT seq, op_id, device_from, tbl, row_id, payload FROM ops WHERE seq > ? ORDER BY seq");
    q.addBindValue(since);
    if (q.exec()) {
        while (q.next()) {
            QJsonObject op;
            op.insert("seq", static_cast<double>(q.value(0).toLongLong()));
            op.insert("op_id", q.value(1).toString());
            op.insert("device_from", q.value(2).toString());
            op.insert("tbl", q.value(3).toString());
            op.insert("row_id", q.value(4).toString());
            if (!q.value(5).isNull())
                op.insert("payload", QJsonDocument::fromJson(q.value(5).toByteArray()).object());
            ops.append(op);
        }
    }
    return {{"ok", true},
            {"protocol", protocolVersion()},
            {"ops", ops},
            {"head", static_cast<double>(headValue)},
            {"floor", static_cast<double>(floor())}};
}

QByteArray RelayServer::handle(const QString &method, const QString &path, const QString &query,
                               const QByteArray &body, const QString &authToken,
                               const QString &protocolHeader, int *status)
{
    // Protocol handshake (issue #35 rule 3): a client announcing a different
    // version is refused with a clear message — never synced half-way.
    if (!protocolHeader.isEmpty() && protocolHeader.toInt() != protocolVersion()) {
        *status = 426;
        return jsonResponse(*status, {{"error", "protocol_mismatch"},
                                      {"server_protocol", protocolVersion()},
                                      {"client_protocol", protocolHeader}});
    }

    if (method == "POST" && path == "/pair") {
        const auto request = parseObject(body);
        const QString name = request.value("name").toString().trimmed();
        const QString code = request.value("code").toString().trimmed();
        if (name.isEmpty() || name.size() > 64) {
            *status = 400;
            return jsonResponse(*status, {{"error", "name required"}});
        }
        QSqlQuery check(db);
        check.prepare("SELECT value FROM meta WHERE key='pairing_code'");
        if (!check.exec() || !check.next() || check.value(0).toString() != code) {
            *status = 403;
            return jsonResponse(*status, {{"error", "bad_pairing_code"}});
        }
        // Permanent id range (issue #35): index × 2^40. The counter only ever
        // moves forward — a removed or re-paired device never gets an old range.
        QSqlQuery range(db);
        if (!range.exec("SELECT CAST(value AS INTEGER) FROM meta WHERE key='next_range'") || !range.next()) {
            *status = 500;
            return jsonResponse(*status, {{"error", "storage"}});
        }
        const qint64 rangeIndex = range.value(0).toLongLong();
        const QString deviceId = randomToken(8);
        const QString token = randomToken(24);
        QSqlQuery insert(db);
        insert.prepare("INSERT INTO devices(id,name,token,created_ms,last_seen_ms,cursor) VALUES (?,?,?,?,?,0)");
        insert.addBindValue(deviceId);
        insert.addBindValue(name);
        insert.addBindValue(token);
        insert.addBindValue(nowMs());
        insert.addBindValue(nowMs());
        if (!insert.exec()) {
            *status = 500;
            return jsonResponse(*status, {{"error", "storage"}});
        }
        QSqlQuery bump(db);
        bump.prepare("UPDATE meta SET value=? WHERE key='next_range'");
        bump.addBindValue(QString::number(rangeIndex + 1));
        bump.exec();
        // One-time code: rotate immediately after use and surface the fresh one —
        // the operator needs it to pair the next device.
        QSqlQuery rotate(db);
        const QString nextCode = newPairingCode();
        rotate.prepare("UPDATE meta SET value=? WHERE key='pairing_code'");
        rotate.addBindValue(nextCode);
        rotate.exec();
        qInfo().noquote() << "next pairing code (one-time):" << nextCode;
        *status = 200;
        return jsonResponse(*status, {{"ok", true},
                                      {"protocol", protocolVersion()},
                                      {"device_id", deviceId},
                                      {"token", token},
                                      {"id_base", static_cast<double>(rangeIndex * (1LL << 40))}});
    }

    // Every endpoint after pairing requires the device token.
    QSqlQuery device(db);
    device.prepare("SELECT id, cursor FROM devices WHERE token=?");
    device.addBindValue(authToken);
    if (!device.exec() || !device.next()) {
        *status = 401;
        return jsonResponse(*status, {{"error", "unauthorized"}});
    }
    const QString deviceId = device.value(0).toString();

    QSqlQuery seen(db);
    seen.prepare("UPDATE devices SET last_seen_ms=? WHERE id=?");
    seen.addBindValue(nowMs());
    seen.addBindValue(deviceId);
    seen.exec();

    if (method == "POST" && path == "/push") {
        const auto request = parseObject(body);
        const auto array = request.value("ops").toArray();
        const qint64 headBefore = head();
        QJsonArray applied, duplicates;
        qint64 ownLastSeq = 0;
        QSqlQuery exists(db);
        exists.prepare("SELECT seq FROM ops WHERE op_id=?");
        QSqlQuery insert(db);
        for (const auto &entry : array) {
            const auto op = entry.toObject();
            const QString opId = op.value("op_id").toString();
            const QString tbl = op.value("tbl").toString();
            const QString rowId = op.value("row_id").toString();
            if (opId.isEmpty() || tbl.isEmpty() || rowId.isEmpty()) {
                *status = 400;
                return jsonResponse(*status, {{"error", "op needs op_id, tbl and row_id"}});
            }
            exists.bindValue(0, opId);
            if (exists.exec() && exists.next()) {
                // Duplicate push of an already-buffered op — at-least-once
                // clients may resend after a lost response; recognised, not
                // re-inserted. The sender has seen its own op either way.
                ownLastSeq = qMax(ownLastSeq, exists.value(0).toLongLong());
                duplicates.append(opId);
                continue;
            }
            insert.prepare("INSERT INTO ops(op_id,device_from,tbl,row_id,payload,pushed_ms) VALUES (?,?,?,?,?,?)");
            insert.bindValue(0, opId);
            insert.bindValue(1, deviceId);
            insert.bindValue(2, tbl);
            insert.bindValue(3, rowId);
            insert.bindValue(4, op.contains("payload")
                                    ? QJsonDocument(op.value("payload").toObject()).toJson(QJsonDocument::Compact)
                                    : QVariant());
            insert.bindValue(5, nowMs());
            if (!insert.exec()) {
                *status = 500;
                return jsonResponse(*status, {{"error", "storage"}});
            }
            QSqlQuery seq(db);
            seq.prepare("SELECT seq FROM ops WHERE op_id=?");
            seq.bindValue(0, opId);
            if (seq.exec() && seq.next())
                ownLastSeq = qMax(ownLastSeq, seq.value(0).toLongLong());
            applied.append(opId);
        }
        // Implicit ack: the sender has obviously seen its own ops — but only
        // when it had already pulled everything up to head before pushing.
        // Otherwise another device's ops still sit undelivered below the new
        // seq, and jumping past them would purge data never handed out
        // (the multi-device trap of ack-on-send).
        if (ownLastSeq > 0) {
            QSqlQuery state(db);
            state.prepare("SELECT cursor FROM devices WHERE id=?");
            state.addBindValue(deviceId);
            const bool caughtUp = state.exec() && state.next() && state.value(0).toLongLong() >= headBefore;
            if (caughtUp) {
                QSqlQuery cursor(db);
                cursor.prepare("UPDATE devices SET cursor=MAX(cursor,?) WHERE id=?");
                cursor.addBindValue(ownLastSeq);
                cursor.addBindValue(deviceId);
                cursor.exec();
            }
            QSqlQuery headMeta(db);
            headMeta.prepare("UPDATE meta SET value=? WHERE key='head' AND CAST(value AS INTEGER) < ?");
            headMeta.addBindValue(QString::number(ownLastSeq));
            headMeta.addBindValue(ownLastSeq);
            headMeta.exec();
        }
        purge();
        *status = 200;
        QJsonObject result{{"ok", true}, {"applied", applied}, {"duplicates", duplicates}};
        result.insert("head", static_cast<double>(head()));
        // The sender's authoritative cursor after the (possibly skipped) implicit
        // ack — clients adopt it so push and pull stay on one number line.
        {
            QSqlQuery state(db);
            state.prepare("SELECT cursor FROM devices WHERE id=?");
            state.addBindValue(deviceId);
            if (state.exec() && state.next())
                result.insert("cursor", static_cast<double>(state.value(0).toLongLong()));
        }
        return jsonResponse(*status, result);
    }

    if (method == "GET" && path == "/pull") {
        QUrlQuery url(query);
        bool ok = false;
        const qint64 since = url.queryItemValue("since").toLongLong(&ok);
        if (!ok) {
            *status = 400;
            return jsonResponse(*status, {{"error", "since required"}});
        }
        if (since < floor()) {
            // The device is behind the purge floor: some ops it never saw are
            // gone. A partial answer would silently skip data (the Kafka
            // auto.offset.reset trap) — so this is an explicit error and the
            // client must re-bootstrap from a partner device.
            *status = 409;
            return jsonResponse(*status, {{"error", "cursor_below_floor"},
                                          {"floor", static_cast<double>(floor())},
                                          {"head", static_cast<double>(head())}});
        }
        *status = 200;
        return jsonResponse(*status, pullOps(since, head()));
    }

    if (method == "POST" && path == "/ack") {
        const auto request = parseObject(body);
        const qint64 cursorValue = static_cast<qint64>(request.value("cursor").toDouble());
        QSqlQuery cursor(db);
        cursor.prepare("UPDATE devices SET cursor=MAX(cursor,?) WHERE id=?");
        cursor.addBindValue(cursorValue);
        cursor.addBindValue(deviceId);
        if (!cursor.exec()) {
            *status = 500;
            return jsonResponse(*status, {{"error", "storage"}});
        }
        purge();
        *status = 200;
        QJsonObject result{{"ok", true}};
        result.insert("head", static_cast<double>(head()));
        return jsonResponse(*status, result);
    }

    if (method == "GET" && path == "/status") {
        *status = 200;
        return jsonResponse(*status, statusJson());
    }

    if (method == "POST" && path == "/running") {
        // Info channel for the session currently running on this device
        // (issue #35 rule 5) — deliberately not an op: reported state that
        // must never block or participate in the purge. task null clears it.
        const auto request = parseObject(body);
        QSqlQuery update(db);
        if (request.contains("task") && !request.value("task").isNull()) {
            update.prepare("UPDATE devices SET running_task=?, running_since_ms=? WHERE id=?");
            update.addBindValue(static_cast<qlonglong>(request.value("task").toDouble()));
            const qint64 since = request.contains("since")
                ? static_cast<qint64>(request.value("since").toDouble())
                : QDateTime::currentMSecsSinceEpoch();
            update.addBindValue(since);
        } else {
            update.prepare("UPDATE devices SET running_task=NULL, running_since_ms=NULL WHERE id=?");
        }
        update.addBindValue(deviceId);
        if (!update.exec()) {
            *status = 500;
            return jsonResponse(*status, {{"error", "storage"}});
        }
        *status = 200;
        return jsonResponse(*status, {{"ok", true}});
    }

    if (method == "POST" && path == "/devices/remove") {
        const auto request = parseObject(body);
        const QString target = request.value("id").toString();
        if (target.isEmpty()) {
            *status = 400;
            return jsonResponse(*status, {{"error", "id required"}});
        }
        QSqlQuery remove(db);
        remove.prepare("DELETE FROM devices WHERE id=?");
        remove.addBindValue(target);
        if (!remove.exec() || remove.numRowsAffected() == 0) {
            *status = 404;
            return jsonResponse(*status, {{"error", "unknown device"}});
        }
        // Explicit removal releases the purge bound whenever two or more devices
        // remain — without it a device that never returns would hold the buffer
        // forever. With exactly one device left, single-device retention (issue #60)
        // keeps the log for whichever device joins next. Offline devices are never
        // removed automatically, only reported.
        purge();
        *status = 200;
        return jsonResponse(*status, {{"ok", true}, {"removed", target}});
    }

    *status = 404;
    return jsonResponse(*status, {{"error", "unknown endpoint"}});
}

void RelayServer::handleNewConnection()
{
    while (server->hasPendingConnections()) {
        auto *socket = server->nextPendingConnection();
        auto *connection = new Connection{socket, {}};
        connections.insert(socket, connection);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            auto *entry = connections.value(socket);
            if (!entry)
                return;
            entry->buffer.append(socket->readAll());
            handleRequest(*entry);
        });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
            delete connections.take(socket);
        });
    }
}

void RelayServer::handleRequest(Connection &connection)
{
    const int headerEnd = connection.buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
        if (connection.buffer.size() > 64 * 1024)
            connection.socket->disconnectFromHost();
        return;
    }
    const QByteArray headersRaw = connection.buffer.left(headerEnd);
    const int contentLength = [&headersRaw] {
        for (const auto &line : headersRaw.split('\n')) {
            if (line.toLower().startsWith("content-length:"))
                return line.mid(15).trimmed().toInt();
        }
        return 0;
    }();
    if (contentLength > kMaxBodyBytes) {
        connection.socket->write(jsonResponse(413, {{"error", "too large"}}));
        connection.socket->disconnectFromHost();
        return;
    }
    if (connection.buffer.size() < headerEnd + 4 + contentLength)
        return; // body still arriving

    const QByteArray body = connection.buffer.mid(headerEnd + 4, contentLength);
    const QList<QByteArray> lines = headersRaw.split('\n'); // CR trimmed below
    const QList<QByteArray> requestLine = lines.value(0).split(' ');
    const QString method = QString::fromUtf8(requestLine.value(0));
    const QUrl target(QString::fromUtf8(requestLine.value(1)));
    QString authToken;
    QString protocolHeader;
    for (const auto &line : lines.mid(1)) {
        const int colon = line.indexOf(':');
        if (colon < 0)
            continue;
        const auto name = QString::fromUtf8(line.left(colon)).trimmed().toLower();
        const auto value = QString::fromUtf8(line.mid(colon + 1)).trimmed();
        if (name == "authorization") {
            authToken = value.startsWith("Bearer ", Qt::CaseInsensitive) ? value.mid(7) : value;
        } else if (name == "x-aion-sync-protocol") {
            protocolHeader = value;
        }
    }

    int status = 500;
    const auto response = handle(method, target.path(), target.query(), body, authToken, protocolHeader, &status);
    connection.socket->write(response);
    connection.socket->disconnectFromHost();
}
