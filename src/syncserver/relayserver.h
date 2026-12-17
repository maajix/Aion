#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QObject>
#include <QSqlDatabase>
#include <QString>

class QTcpServer;
class QTcpSocket;

// Ephemeral sync relay for issue #35 (phase 2). The server is only a
// hand-off buffer: every op lives until all registered devices have
// acknowledged it, then it is purged — the devices stay the persistent
// memory (local-first). Storage model per the owner's comment on #35:
//
//   devices(id, name, token, created_ms, last_seen_ms, cursor)
//   ops(seq AUTOINCREMENT, op_id UNIQUE, device_from, tbl, row_id, payload, pushed_ms)
//
// Endpoints (JSON over HTTP; TLS with a self-signed certificate that the
// client pins during pairing):
//   POST /pair              {name, code} → {device_id, token, id_base}
//   POST /push              {ops:[…]}    → writes ops, raises the sender's
//                                          cursor to its own seq only when it
//                                          was caught up before the push (safe
//                                          implicit ack), then purges
//   GET  /pull?since=<seq>               → repeatable at-least-once feed of
//                                          ops with seq > since; below the
//                                          purge floor: 409 cursor_below_floor
//   POST /ack               {cursor}     → sets the device cursor, then purges
//                                          everything ≤ MIN(cursor) over all
//                                          devices
//   GET  /status                         → registry: per-device lag (behind =
//                                          head − cursor), global complete,
//                                          age of the oldest pending change
//   POST /running           {task,since} → info channel for currently running
//                                          sessions ("runs on laptop since …");
//                                          never part of ops or the purge
//   POST /devices/remove    {id}         → explicit removal; releases the
//                                          purge bound immediately. Offline
//                                          devices are never removed
//                                          automatically — only reported.
//
// Every endpoint except /pair requires "Authorization: Bearer <token>".
// Pairing is only possible with the one-time code the server prints at
// start; each success rotates it. A paired device gets a permanent id
// range (index × 2^40); re-pairing never reuses an old range.
class RelayServer : public QObject
{
    Q_OBJECT

public:
    explicit RelayServer(QObject *parent = nullptr);
    ~RelayServer() override;

    // Opens the SQLite store in dataDir and listens on bindHost:port
    // (0 picks a free port, reported by port()). certificatePath/keyPath
    // switch the socket to TLS; without them the relay serves plain HTTP
    // (loopback development only — LAN use requires a certificate).
    bool start(const QString &dataDir, const QString &bindHost, quint16 port,
               const QString &certificatePath = {}, const QString &keyPath = {});
    void stop();

    quint16 port() const;
    QString pairingCode() const;      // current one-time code (rotate after use)
    qint64 head() const;              // highest seq ever written (also kept in meta)
    QJsonObject statusJson() const;   // same payload as GET /status

    // Wire protocol version advertised to clients on every response.
    static int protocolVersion();

private:
    struct Connection
    {
        QTcpSocket *socket = nullptr;
        QByteArray buffer;
    };

    void handleNewConnection();
    void handleRequest(Connection &connection);
    bool initSchema();
    void purge();                     // DELETE ops ≤ MIN(cursor) over all devices
    qint64 floor() const;             // purge bound: everything ≤ this is gone
    QJsonObject deviceRow(const QString &id, qint64 headValue) const;

    QByteArray handle(const QString &method, const QString &path, const QString &query,
                      const QByteArray &body, const QString &authToken, const QString &protocolHeader,
                      int *status);
    QJsonObject pullOps(qint64 since, qint64 headValue) const;

    QTcpServer *server = nullptr;
    QSqlDatabase db;
    QString connectionName;
    QHash<QTcpSocket *, Connection *> connections;
};
