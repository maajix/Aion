#include "controlchannel.h"
#include "planner.h"

#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QStandardPaths>
#include <QTextStream>
#include <QTimer>
#include <utility>

// The control channel behind `aion <command>` (issue #79). One newline-delimited
// JSON object per request; every reply is one JSON object on a line. Data
// commands are dispatched onto the planner's existing public methods — this
// file adds no validation of its own, so planner.cpp stays the single place
// where rules live.

namespace {
constexpr int kMaxRequestBytes = 64 * 1024;      // one request line, nothing more
constexpr int kConnectTimeoutMs = 700;           // fast fail when no app is listening
constexpr int kReplyTimeoutMs = 5000;            // planner writes are local and quick

QString usageText()
{
    return QStringLiteral(
        "Usage: aion [export --json | status [--json] | today [--json]\n"
        "           | add \"Title\" [--goal Name] [--day today|YYYY-MM-DD|none]\n"
        "           | done <id> | focus start <id> [--intervals] | focus stop | focus finish\n"
        "           | show [plan|focus|capture|task <id>] | watch --json]");
}

QJsonObject okReply(const QJsonValue &result = QJsonValue())
{
    QJsonObject reply{{"ok", true}};
    if (!result.isUndefined())
        reply.insert("result", result);
    return reply;
}

QJsonObject refused(const QString &message) { return {{"ok", false}, {"error", message}}; }

// One JSON object per line, always exactly one trailing newline: Qt's toJson()
// appends its own, and version quirks there must not turn into blank records.
QByteArray jsonLine(const QJsonDocument &document)
{
    auto bytes = document.toJson(QJsonDocument::Compact);
    while (bytes.endsWith('\n') || bytes.endsWith('\r'))
        bytes.chop(1);
    return bytes + '\n';
}

QByteArray jsonLine(const QJsonObject &object)
{
    return jsonLine(QJsonDocument(object));
}

// ---- Snapshot builders shared by status/today and the watch stream ----------

QJsonObject statusObject(Planner &planner)
{
    QJsonObject active = QJsonObject::fromVariantMap(planner.active());
    if (!active.isEmpty()) {
        const qint64 started = active.value("started").toVariant().toLongLong();
        active.insert("elapsedSeconds", static_cast<int>(QDateTime::currentSecsSinceEpoch() - started));
    }
    int open = 0, done = 0;
    for (const auto &entry : planner.tasks()) {
        const auto row = entry.toMap();
        if (row.value("day").toString() != planner.today())
            continue;
        row.value("done").toBool() ? ++done : ++open;
    }
    QJsonObject result;
    result.insert("active", active);
    result.insert("intervals", QJsonObject::fromVariantMap(planner.focusIntervals()));
    result.insert("today", QJsonObject{{"open", open}, {"done", done}});
    return result;
}

QJsonArray todayArray(Planner &planner)
{
    QJsonArray tasks;
    for (const auto &entry : planner.tasks()) {
        const auto row = entry.toMap();
        if (row.value("day").toString() != planner.today())
            continue;
        QJsonObject task;
        task.insert("id", QJsonValue::fromVariant(row.value("id")));
        task.insert("title", row.value("title").toString());
        task.insert("goal", row.value("goalTitle").isNull() ? QString() : row.value("goalTitle").toString());
        task.insert("done", row.value("done").toBool());
        tasks.append(task);
    }
    return tasks;
}

QJsonObject watchEvent(Planner &planner, const char *event)
{
    return {{"event", QString::fromLatin1(event)},
            {"status", statusObject(planner)},
            {"today", todayArray(planner)}};
}

// A goal name is resolved to its id here because saveTask only speaks ids; an
// unknown name is refused before anything reaches the database.
bool resolveGoal(Planner &planner, const QJsonObject &request, int *goalId, QString *error)
{
    const auto name = request.value("goal").toString().trimmed();
    if (name.isEmpty()) {
        *goalId = 0;
        return true;
    }
    for (const auto &entry : planner.goals()) {
        const auto row = entry.toMap();
        if (row.value("title").toString().compare(name, Qt::CaseInsensitive) == 0) {
            *goalId = row.value("id").toInt();
            return true;
        }
    }
    *error = QStringLiteral("Unknown goal \"%1\".").arg(name);
    return false;
}

QString resolveDay(Planner &planner, const QJsonObject &request)
{
    const auto day = request.value("day").toString();
    if (day.compare(QLatin1String("today"), Qt::CaseInsensitive) == 0)
        return planner.today();
    if (day.compare(QLatin1String("none"), Qt::CaseInsensitive) == 0)
        return QString();
    // An ISO date — or anything else: saveTask validates the format.
    return day;
}

// Event-loop based waits: a blocking waitFor* would starve an in-process server.
bool connectToLocalSocket(QLocalSocket &socket, const QString &path)
{
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    QObject::connect(&socket, &QLocalSocket::connected, &loop, &QEventLoop::quit);
    QObject::connect(&socket, &QLocalSocket::errorOccurred, &loop, &QEventLoop::quit);
    socket.connectToServer(path);
    // A missing socket file fails synchronously: entering the loop then would
    // hang forever because the quit signal already went by.
    if (socket.state() == QLocalSocket::ConnectingState)
        loop.exec();
    return socket.state() == QLocalSocket::ConnectedState;
}

// Returns the first complete line received before the timeout.
QByteArray readFirstLine(QLocalSocket &socket, int timeoutMs)
{
    QByteArray buffer = socket.readAll();
    if (!buffer.contains('\n')) {
        QEventLoop loop;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
        QObject::connect(&socket, &QLocalSocket::readyRead, [&] {
            buffer += socket.readAll();
            if (buffer.contains('\n'))
                loop.quit();
        });
        timer.start(timeoutMs);
        loop.exec();
    }
    const int newline = buffer.indexOf('\n');
    return newline < 0 ? QByteArray() : buffer.left(newline);
}

QString notReachableMessage(const QString &path)
{
    return QObject::tr("Could not reach a running Aion at %1 — is it started?").arg(path);
}
}

QString aionSocketPath()
{
    // RuntimeLocation resolves $XDG_RUNTIME_DIR and falls back to the system
    // temp directory when it is unset, matching how the app derives every other
    // platform location. The directory is per-user, so no other account can
    // reach the socket even before its 0600 mode applies.
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + "/aion.sock";
}

bool commandNeedsRunningApp(const QJsonObject &request)
{
    const auto cmd = request.value("cmd").toString();
    return cmd == QLatin1String("raise") || cmd == QLatin1String("show") || cmd == QLatin1String("watch");
}

bool parseControlCommand(const QStringList &args, QJsonObject *request, QString *error)
{
    static const QStringList focusActions{"start", "stop", "finish"};
    if (args.isEmpty() || args.first().startsWith(QLatin1Char('-'))) {
        if (error)
            *error = usageText();
        return false;
    }
    const auto cmd = args.first();
    const auto rest = args.mid(1);

    if (cmd == QLatin1String("export")) {
        if (rest != QStringList{"--json"}) {
            if (error) *error = usageText();
            return false;
        }
        *request = {{"cmd", "export"}};
        return true;
    }
    if (cmd == QLatin1String("status") || cmd == QLatin1String("today")) {
        if (!rest.isEmpty() && rest != QStringList{"--json"}) {
            if (error) *error = usageText();
            return false;
        }
        *request = {{"cmd", cmd}};
        return true;
    }
    if (cmd == QLatin1String("watch")) {
        if (!rest.isEmpty() && rest != QStringList{"--json"}) {
            if (error) *error = usageText();
            return false;
        }
        *request = {{"cmd", "watch"}};
        return true;
    }
    if (cmd == QLatin1String("add")) {
        QJsonObject entry{{"cmd", "add"}};
        for (int i = 0; i < rest.size(); ++i) {
            const auto &token = rest.at(i);
            if ((token == QLatin1String("--goal") || token == QLatin1String("--day")) && i + 1 < rest.size())
                entry.insert(token.mid(2), rest.at(++i));
            else if (!token.startsWith(QLatin1Char('-')) && !entry.contains("title"))
                entry.insert("title", token);
            else {
                if (error) *error = usageText();
                return false;
            }
        }
        if (!entry.contains("title")) {
            if (error) *error = usageText();
            return false;
        }
        *request = entry;
        return true;
    }
    if (cmd == QLatin1String("done")) {
        bool numeric = false;
        const int id = rest.size() == 1 ? rest.first().toInt(&numeric) : -1;
        if (!numeric || id <= 0) {
            if (error) *error = usageText();
            return false;
        }
        *request = {{"cmd", "done"}, {"id", id}};
        return true;
    }
    if (cmd == QLatin1String("focus")) {
        if (rest.isEmpty() || !focusActions.contains(rest.first())) {
            if (error) *error = usageText();
            return false;
        }
        const auto action = rest.first();
        QJsonObject entry{{"cmd", "focus"}, {"action", action}};
        if (action == QLatin1String("start")) {
            bool numeric = false;
            QString mode = QStringLiteral("free");
            QStringList tail;
            for (const auto &token : rest.mid(1)) {
                if (token == QLatin1String("--intervals"))
                    mode = QStringLiteral("intervals");
                else
                    tail << token;
            }
            const int id = tail.size() == 1 ? tail.first().toInt(&numeric) : -1;
            if (!numeric || id <= 0) {
                if (error) *error = usageText();
                return false;
            }
            entry.insert("id", id);
            entry.insert("mode", mode);
        } else if (!rest.mid(1).isEmpty()) {
            if (error) *error = usageText();
            return false;
        }
        *request = entry;
        return true;
    }
    if (cmd == QLatin1String("show")) {
        if (rest.isEmpty()) {
            *request = {{"cmd", "raise"}};   // `aion show` alone just raises the window
            return true;
        }
        if (rest.first() == QLatin1String("task")) {
            bool numeric = false;
            const int id = rest.size() == 2 ? rest.at(1).toInt(&numeric) : -1;
            if (!numeric || id <= 0) {
                if (error) *error = usageText();
                return false;
            }
            *request = {{"cmd", "show"}, {"target", "task"}, {"id", id}};
            return true;
        }
        if (rest.size() == 1 && !rest.first().startsWith(QLatin1Char('-'))) {
            *request = {{"cmd", "show"}, {"target", rest.first()}};
            return true;
        }
        if (error) *error = usageText();
        return false;
    }
    if (error)
        *error = usageText();
    return false;
}

QJsonObject controlChannelReply(Planner &planner, const QJsonObject &request)
{
    const auto cmd = request.value("cmd").toString();
    if (cmd == QLatin1String("status"))
        return okReply(statusObject(planner));
    if (cmd == QLatin1String("today"))
        return okReply(todayArray(planner));
    if (cmd == QLatin1String("export"))
        return okReply(QJsonValue::fromVariant(planner.exportData()));

    if (cmd == QLatin1String("add")) {
        int goal = 0;
        QString error;
        if (!resolveGoal(planner, request, &goal, &error))
            return refused(error);
        const bool saved = planner.saveTask(0, {{"title", request.value("title").toString()},
                                                {"day", resolveDay(planner, request)},
                                                {"goal", goal}});
        return saved ? okReply() : refused(planner.error());
    }
    if (cmd == QLatin1String("done"))
        return planner.setDone(request.value("id").toInt(), true) ? okReply() : refused(planner.error());

    if (cmd == QLatin1String("focus")) {
        const auto action = request.value("action").toString();
        bool done = false;
        // Mode routing stays inside the planner: `startFocus` already hands a
        // task over to an interval run that owns it, and `--intervals` maps to
        // startFocusIntervals — the channel never runs around either routine.
        if (action == QLatin1String("start"))
            done = request.value("mode").toString() == QLatin1String("intervals")
                ? planner.startFocusIntervals(request.value("id").toInt())
                : planner.startFocus(request.value("id").toInt());
        else if (action == QLatin1String("stop"))
            done = planner.stopFocus(false);
        else if (action == QLatin1String("finish"))
            done = planner.stopFocus(true);
        return done ? okReply() : refused(planner.error());
    }

    // raise/show/watch need the live window or live signals; ControlChannel
    // answers them before this dispatch is reached.
    return refused(QStringLiteral("%1 needs a running Aion.").arg(cmd));
}

QByteArray controlReplyOutput(const QJsonObject &reply)
{
    const auto result = reply.value("result");
    if (result.isUndefined())
        return jsonLine(reply);
    if (result.isArray())   // `today` answers with an array — toObject() would print {}
        return jsonLine(QJsonDocument(result.toArray()));
    return jsonLine(result.toObject());
}

int printControlReply(const QJsonObject &reply)
{
    if (!reply.value("ok").toBool()) {
        QTextStream(stderr) << reply.value("error").toString() << '\n';
        return 1;
    }
    QTextStream(stdout) << controlReplyOutput(reply);   // already newline-terminated
    return 0;
}

int sendToRunningApp(const QJsonObject &request, const QString &socketPath, QString *error)
{
    if (error)
        error->clear();
    QLocalSocket socket;
    if (!connectToLocalSocket(socket, socketPath)) {
        if (error)
            *error = notReachableMessage(socketPath);
        return 1;
    }
    socket.write(jsonLine(request));
    socket.flush();
    const auto line = readFirstLine(socket, kReplyTimeoutMs);
    socket.disconnectFromServer();
    if (line.isEmpty()) {
        if (error)
            *error = QStringLiteral("The running Aion did not answer on its control channel.");
        return 1;
    }
    const auto reply = QJsonDocument::fromJson(line).object();
    return printControlReply(reply);
}

int watchRunningApp(const QString &socketPath, QString *error)
{
    if (error)
        error->clear();
    QLocalSocket socket;
    if (!connectToLocalSocket(socket, socketPath)) {
        if (error)
            *error = notReachableMessage(socketPath);
        return 1;
    }
    socket.write(jsonLine(QJsonObject{{"cmd", "watch"}}));
    socket.flush();

    // Stream every JSON line straight to stdout until the app closes the
    // subscription (app quit or socket gone). No parsing here: the consumer of
    // `aion watch --json` owns interpretation, so lines pass through untouched.
    QEventLoop loop;
    QObject::connect(&socket, &QLocalSocket::readyRead, [&] {
        QTextStream(stdout) << QString::fromUtf8(socket.readAll());   // flushes when the stream dies
    });
    QObject::connect(&socket, &QLocalSocket::disconnected, &loop, &QEventLoop::quit);
    QObject::connect(&socket, &QLocalSocket::errorOccurred, [&] {
        if (socket.state() == QLocalSocket::UnconnectedState)
            loop.quit();
    });
    loop.exec();
    return 0;
}

// ---------------------------------------------------------------------------
// Server side
// ---------------------------------------------------------------------------

struct ControlChannel::Client
{
    QPointer<QLocalSocket> socket;
    QByteArray buffer;
    bool watching = false;
};

ControlChannel::ControlChannel(Planner *planner, const QString &socketPath, QObject *parent)
    : QObject(parent), m_planner(planner), m_path(socketPath)
{
}

ControlChannel::~ControlChannel()
{
    stop();
}

bool ControlChannel::start(QString *error)
{
    if (error)
        error->clear();
    m_server = new QLocalServer(this);
    // The caller holds desktop.lock, so no live instance can own this path: a
    // socket file left there came from a crashed run and may be removed.
    QLocalServer::removeServer(m_path);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(m_path)) {
        const QString reason = m_server->errorString();
        delete m_server;
        m_server = nullptr;
        if (error)
            *error = reason;
        return false;
    }
    // Belt and braces: owner-only mode regardless of platform or umask quirks.
    QFile::setPermissions(m_path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);

    connect(m_server, &QLocalServer::newConnection, this, [this] {
        while (auto *socket = m_server->nextPendingConnection()) {
            socket->setParent(this);
            Client client;
            client.socket = socket;
            m_clients.append(client);
            connect(socket, &QLocalSocket::readyRead, this, [this] { onData(); });
            connect(socket, &QLocalSocket::disconnected, this, [this] { onClientGone(); });
        }
    });
    // One JSON line per Planner::changed — the bar's whole update mechanism.
    connect(m_planner, &Planner::changed, this, [this] { pushWatchSnapshot("changed"); });
    return true;
}

void ControlChannel::stop()
{
    if (!m_server)
        return;
    m_server->close();
    delete m_server;
    m_server = nullptr;
    const auto clients = std::exchange(m_clients, {});   // disconnected() must not double-free
    for (const auto &client : clients)
        if (client.socket)
            client.socket->deleteLater();
}

void ControlChannel::setUiHandler(std::function<bool(const QString &, const QString &, QString *)> handler)
{
    m_uiHandler = std::move(handler);
}

void ControlChannel::onData()
{
    auto *socket = qobject_cast<QLocalSocket *>(sender());
    if (!socket)
        return;
    for (auto &client : m_clients) {
        if (client.socket != socket)
            continue;
        client.buffer += socket->readAll();
        if (client.buffer.size() > kMaxRequestBytes) {
            socket->disconnectFromServer();   // oversized request: drop the connection
            return;
        }
        while (true) {
            const int newline = client.buffer.indexOf('\n');
            if (newline < 0)
                break;
            const auto line = client.buffer.left(newline);
            client.buffer.remove(0, newline + 1);
            handleLine(&client, line);
        }
        return;
    }
}

void ControlChannel::onClientGone()
{
    auto *socket = qobject_cast<QLocalSocket *>(sender());
    if (!socket)
        return;
    for (int i = 0; i < m_clients.size(); ++i) {
        if (m_clients.at(i).socket == socket) {
            m_clients.removeAt(i);
            break;
        }
    }
    socket->deleteLater();
}

void ControlChannel::handleLine(Client *client, const QByteArray &line)
{
    auto *socket = client->socket.data();
    if (!socket)
        return;
    const auto doc = QJsonDocument::fromJson(line);
    if (!doc.isObject()) {
        writeJson(client, refused("Malformed request."));
        return;
    }
    const auto request = doc.object();
    const auto cmd = request.value("cmd").toString();

    if (cmd == QLatin1String("watch")) {
        client->watching = true;
        writeJson(client, watchEvent(*m_planner, "snapshot"));   // one snapshot paints a fresh bar at once
        return;
    }
    if (cmd == QLatin1String("raise") || cmd == QLatin1String("show")) {
        if (!m_uiHandler) {
            writeJson(client, refused(QStringLiteral("Aion has no window to control.")));
            return;
        }
        QString uiError;
        bool accepted = false;
        if (cmd == QLatin1String("raise"))
            accepted = m_uiHandler(QStringLiteral("raise"), QString(), &uiError);
        else {
            const auto target = request.value("target").toString();
            if (target == QLatin1String("capture"))
                accepted = m_uiHandler(QStringLiteral("capture"), QString(), &uiError);
            else if (target == QLatin1String("task"))
                accepted = m_uiHandler(QStringLiteral("task"), QString::number(request.value("id").toInt()), &uiError);
            else
                accepted = m_uiHandler(QStringLiteral("show"), target, &uiError);
        }
        writeJson(client, accepted ? okReply()
                                   : refused(uiError.isEmpty() ? QStringLiteral("The window refused the request.") : uiError));
        return;
    }
    writeJson(client, controlChannelReply(*m_planner, request));
}

void ControlChannel::writeJson(Client *client, const QJsonObject &object)
{
    auto *socket = client->socket.data();
    if (!socket)
        return;
    socket->write(jsonLine(object));
    socket->flush();
}

void ControlChannel::pushWatchSnapshot(const char *event)
{
    for (auto &client : m_clients) {
        if (client.watching)
            writeJson(&client, watchEvent(*m_planner, event));
    }
}
