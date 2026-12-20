#include "controlchannel.h"
#include "planner.h"

#include <QLocalSocket>
#include <QPointer>
#include <utility>

// TDD scaffold for issue #79: the declared API exists and compiles, but every
// entry point refuses, so the new tests fail on behavior rather than linkage.
// The real implementation lands in the commit that follows this one.

struct ControlChannel::Client
{
    QPointer<QLocalSocket> socket;
    QByteArray buffer;
    bool watching = false;
};

QString aionSocketPath()
{
    return QStringLiteral("/tmp/aion.sock");
}

bool parseControlCommand(const QStringList &, QJsonObject *request, QString *error)
{
    if (error)
        *error = QStringLiteral("control command parsing is not implemented yet");
    if (request)
        *request = QJsonObject();
    return false;
}

bool commandNeedsRunningApp(const QJsonObject &)
{
    return false;
}

QJsonObject controlChannelReply(Planner &, const QJsonObject &request)
{
    return {{"ok", false},
            {"error", QStringLiteral("%1 is not implemented yet").arg(request.value("cmd").toString())}};
}

int printControlReply(const QJsonObject &)
{
    return 1;
}

int sendToRunningApp(const QJsonObject &, const QString &, QString *error)
{
    if (error)
        *error = QStringLiteral("the control channel is not implemented yet");
    return 1;
}

int watchRunningApp(const QString &, QString *error)
{
    if (error)
        *error = QStringLiteral("the control channel is not implemented yet");
    return 1;
}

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
        *error = QStringLiteral("the control channel is not implemented yet");
    return false;
}

void ControlChannel::stop() {}

void ControlChannel::setUiHandler(std::function<bool(const QString &, const QString &, QString *)> handler)
{
    m_uiHandler = std::move(handler);
}

void ControlChannel::onData() {}

void ControlChannel::onClientGone() {}

void ControlChannel::handleLine(Client *, const QByteArray &) {}

void ControlChannel::writeJson(Client *, const QJsonObject &) {}

void ControlChannel::pushWatchSnapshot(const char *) {}
