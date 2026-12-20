#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <functional>

class Planner;
class QLocalServer;

// Control channel for `aion <command>` (issue #79). The running app listens on
// $XDG_RUNTIME_DIR/aion.sock; the CLI connects there while desktop.lock is held,
// and only falls back to opening the database headless when no instance owns
// the lock. Both paths call the same public Planner methods — validation stays
// in planner.cpp, this layer only maps argv/JSON onto existing calls.

// The socket path: Qt's RuntimeLocation resolves $XDG_RUNTIME_DIR and falls back
// to the system temp directory when it is unset, matching how the app already
// derives every other platform location through QStandardPaths.
QString aionSocketPath();

// Maps argv (without program name) onto one protocol request. Unknown commands
// or malformed flags return false with a usage line in `error`. Every reply is
// JSON, so the documented `--json` flags are accepted and have no effect.
bool parseControlCommand(const QStringList &args, QJsonObject *request, QString *error);

// True for the commands that only a running app can serve (raise/show/watch):
// the headless path must refuse these instead of opening a second write path.
bool commandNeedsRunningApp(const QJsonObject &request);

// Data commands (status/today/add/done/focus/export) against any Planner — the
// headless CLI path and the running app's channel share this dispatch. UI
// commands (raise/show/watch) need a window or live signals and are answered by
// ControlChannel itself; here they come back as an error reply.
QJsonObject controlChannelReply(Planner &planner, const QJsonObject &request);

// Prints one reply: result JSON on stdout, error text on stderr. Exit code 0
// when the reply is ok.
int printControlReply(const QJsonObject &reply);

// The exact stdout bytes printControlReply emits for an ok reply — one compact
// JSON line (the `result` value, or the whole reply when there is none). Split
// out so tests can pin the format: array answers like `today` must not render
// as {}.
QByteArray controlReplyOutput(const QJsonObject &reply);

// CLI client side. Connects to the running app, sends one request line and
// prints its reply. When no app is listening, `error` gets a clear message and
// nothing else happens — the CLI must never open a second write path while
// desktop.lock belongs to another instance.
int sendToRunningApp(const QJsonObject &request, const QString &socketPath, QString *error);

// Subscribes to the running app's change stream and copies every JSON line to
// stdout until the app disconnects; intended for `aion watch --json`.
int watchRunningApp(const QString &socketPath, QString *error);

class ControlChannel : public QObject
{
    Q_OBJECT
public:
    ControlChannel(Planner *planner, const QString &socketPath, QObject *parent = nullptr);
    ~ControlChannel() override;

    // Listens owner-only (0600). A stale socket file from a crashed run is
    // removed first — callers hold desktop.lock, so no live instance can own it.
    bool start(QString *error = nullptr);
    void stop();

    // raise/show reach the window through this hook, installed by main.cpp once
    // Main.qml is loaded. Actions: "raise", "show" (argument = page name),
    // "capture" (home with the capture field focused), "task" (argument = task
    // id as string). Return false with a message in `error` to refuse.
    void setUiHandler(std::function<bool(const QString &action, const QString &argument, QString *error)> handler);

private:
    struct Client;
    void onData();
    void onClientGone();
    void handleLine(Client *client, const QByteArray &line);
    void writeJson(Client *client, const QJsonObject &object);
    void pushWatchSnapshot(const char *event);

    Planner *m_planner;
    QString m_path;
    QLocalServer *m_server = nullptr;
    QList<Client> m_clients;
    std::function<bool(const QString &, const QString &, QString *)> m_uiHandler;
};
