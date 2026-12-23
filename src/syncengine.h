#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkRequest>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class Planner;
class QNetworkAccessManager;
class QSqlDatabase;
class QTimer;

// Client sync engine for issue #35 (phase 2). Local-first: every edit lands in
// the local database as before; a dirty-row ledger (SQLite triggers, installed
// only once paired) records what still needs sending. A loop of push → pull →
// apply → ack keeps peer devices current through the ephemeral relay. Without
// pairing nothing happens at all — Aion behaves exactly as before sync
// (acceptance criterion 5).
//
// Rules implemented here (issue #35): LWW per row over the HLC; base stamps
// ride along in each payload ("__base") so a real concurrent edit is reported
// instead of silently overwritten (no CRDT — documented); pull batches apply
// in one transaction with deferred foreign keys; only closed sessions travel,
// a re-open never does; running sessions go to the relay's info channel, not
// into ops; focus_state loses an invalidated task id after every apply.
class SyncEngine : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY statusChanged)
    Q_PROPERTY(bool paired READ paired NOTIFY statusChanged)
    Q_PROPERTY(QString serverAddress READ serverAddress NOTIFY statusChanged)
    Q_PROPERTY(QString errorText READ errorText NOTIFY statusChanged)
    Q_PROPERTY(qint64 lastSyncMs READ lastSyncMs NOTIFY statusChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY statusChanged)
    Q_PROPERTY(bool conflictPossible READ conflictPossible NOTIFY statusChanged)
    // Issue #60: this device had entries before pairing and the relay already held data
    // (or its contents could not be checked) — those entries stay local; the settings
    // section shows a persistent notice instead of letting half a sync happen silently.
    Q_PROPERTY(bool existingDataHeldBack READ existingDataHeldBack NOTIFY statusChanged)
    // Issue #63: marking that hold-back failed (transaction error) — pre-pairing rows are then
    // neither held nor announced, the one state that must never pass unseen. Persisted, so the
    // settings section keeps showing the danger notice across restarts until unpair().
    Q_PROPERTY(bool holdbackFailed READ holdbackFailed NOTIFY statusChanged)

public:
    explicit SyncEngine(Planner *planner, QObject *parent = nullptr);

    // off — no server configured; idle — caught up; syncing — a round runs;
    // offline — server unreachable, changes stack up; error — attention needed.
    QString state() const;
    bool paired() const;
    QString serverAddress() const { return serverUrl; }
    QString errorText() const;
    qint64 lastSyncMs() const;
    int pendingCount() const;         // local rows waiting to be pushed
    bool conflictPossible() const;    // a concurrent edit was resolved by LWW
    bool existingDataHeldBack() const; // pre-pairing entries kept off the wire (issue #60)
    bool holdbackFailed() const;       // marking them failed — unheld and unnoticed (issue #63)

    // Pair with the relay at url (http only on loopback, https elsewhere) using
    // the one-time code shown by the server. The TLS certificate is pinned
    // trust-on-first-use during this call.
    Q_INVOKABLE void pair(const QString &url, const QString &code, const QString &deviceName);
    // This machine's name, offered as the default device label when pairing.
    Q_INVOKABLE QString suggestedDeviceName() const;
    Q_INVOKABLE void unpair();
    Q_INVOKABLE void syncNow();

signals:
    void statusChanged();
    void pairFinished(bool ok, const QString &message);
    void syncFinished(bool ok);

private:
    bool enabled() const;
    QSqlDatabase db() const;
    void setState(const QString &value);
    void setError(const QString &message);
    void failRound(const QString &message, bool hard);
    void installLedger();
    bool hasLocalInventory() const;
    bool seedLocalInventory();      // pair into an empty relay: enqueue everything once
    bool markHeldBack();            // pair into a populated one: keep pre-pairing rows local
    void assessLocalInventory(const QString &host); // the /status roundtrip deciding both
    void startRound();
    void finishRound(bool ok);
    QNetworkRequest buildRequest(const QUrl &url, const QString &path, bool withAuth) const;
    void pushBatch(const std::function<void(bool)> &done);
    void pullStep(const std::function<void(bool)> &done);
    bool applyBatch(const QJsonArray &ops, qint64 &maxSeq);
    void ackStep(qint64 newCursor, const std::function<void(bool)> &done);
    void reportRunning(const std::function<void(bool)> &done);

    Planner *planner;
    QNetworkAccessManager *http;
    QTimer *debounce = nullptr;
    QTimer *periodic = nullptr;

    QString stateValue { QStringLiteral("off") };
    QString errorTextValue;
    QString serverUrl, deviceId, token, pin;
    bool heldBack = false;          // issue #60: pre-pairing rows must never go on the wire
    bool holdbackError = false;     // issue #63: marking held-back rows failed — persisted danger state
    qint64 cursor = 0;
    qint64 lastSyncMsValue = 0;
    bool conflict = false;
    bool applying = false;      // remote batch in progress — no self re-trigger
    bool capturingPin = false;  // pairing request: TOFU-capture the certificate
    bool roundRunning = false;
    qint64 reportedTask = -1;   // info-channel cache ("running since …")
    qint64 reportedSince = 0;
};
