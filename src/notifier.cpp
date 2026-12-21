#include "notifier.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QApplication>
#include <QCoreApplication>
#include <QDebug>
#include <QHash>
#include <QSystemTrayIcon>

namespace {
// The freedesktop notification spec's well-known name — the same one every
// desktop's daemon answers on, and the reason no extra dependency is needed.
constexpr auto kNotificationsService = "org.freedesktop.Notifications";
constexpr auto kNotificationsPath = "/org/freedesktop/Notifications";

// A delivered tray message has no notification id of its own; callers only ask
// whether something reached the desktop, so a positive marker answers that.
constexpr int kTrayDelivery = 1;
}

class Notifier::Private {
public:
    // Channel resolved once per run: -1 still unknown, otherwise a Channel value.
    int resolved = -1;
    bool actionsWired = false;
    QHash<QString, uint> ids;      // our key -> the daemon's id, for replaces_id
    QHash<uint, QString> keys;     // and back again, for ActionInvoked
    QSystemTrayIcon *tray = nullptr;
};

Notifier::Notifier(QObject *parent) : QObject(parent), d(new Private) {}

Notifier::~Notifier() = default;

void Notifier::setTrayIcon(QSystemTrayIcon *tray)
{
    d->tray = tray;
}

// ---- channel selection -----------------------------------------------------
// Exactly one resolution per run, and only ever downwards: a daemon that refuses
// once is not asked again while Aion runs (issue #88 criterion 6 — no retrying,
// no spam, just the status line in Settings).
Notifier::Channel Notifier::channel() const
{
    if (d->resolved < 0) {
        Channel resolved = Unavailable;
        if (haveSessionBus())
            resolved = Bus;
        else if (trayUsable())
            resolved = Tray;
        d->resolved = static_cast<int>(resolved);
    }
    return static_cast<Channel>(d->resolved);
}

bool Notifier::available() const
{
    return channel() != Unavailable;
}

QString Notifier::statusText() const
{
    switch (channel()) {
    case Bus:
        return tr("Notifications go to the desktop's notification centre.");
    case Tray:
        return tr("Notifications appear through the system tray.");
    case Unavailable:
        return tr("Notifications are not available on this system.");
    }
    return QString();
}

// ---- delivery --------------------------------------------------------------
int Notifier::notify(const QString &key, const QString &summary, const QString &body,
                     const QVariantList &actions)
{
    if (key.isEmpty() || summary.isEmpty())
        return 0;

    if (channel() == Bus) {
        const int replacesId = static_cast<int>(d->ids.value(key, 0));
        const int id = sendOnBus(summary, body, actions, replacesId);
        if (id > 0) {
            d->ids.insert(key, static_cast<uint>(id));
            d->keys.insert(static_cast<uint>(id), key);
            return id;
        }
        // The daemon did not take it. Demote for the rest of the run and let this
        // one message through the tray if there is one — never a second attempt
        // on the bus.
        d->resolved = static_cast<int>(trayUsable() ? Tray : Unavailable);
        emit availabilityChanged();
    }
    if (channel() == Tray && sendViaTray(summary, body))
        return kTrayDelivery;
    return 0;
}

void Notifier::close(const QString &key)
{
    const auto id = d->ids.take(key);
    if (!id)
        return;
    d->keys.remove(id);
    if (channel() != Bus)
        return;
    QDBusMessage message = QDBusMessage::createMethodCall(
        QLatin1String(kNotificationsService), QLatin1String(kNotificationsPath),
        QLatin1String(kNotificationsService), QStringLiteral("CloseNotification"));
    message << id;
    QDBusConnection::sessionBus().call(message, QDBus::NoBlock);
}

// ---- the real channels -----------------------------------------------------
bool Notifier::haveSessionBus() const
{
    return QDBusConnection::sessionBus().isConnected();
}

bool Notifier::trayUsable() const
{
    // The widget-side tray API only exists when a QApplication is running — a
    // CLI invocation (QCoreApplication) must never even ask it.
    if (!qobject_cast<QApplication *>(QCoreApplication::instance()))
        return false;
    return QSystemTrayIcon::isSystemTrayAvailable() && QSystemTrayIcon::supportsMessages();
}

int Notifier::sendOnBus(const QString &summary, const QString &body,
                        const QVariantList &actions, int replacesId)
{
    auto bus = QDBusConnection::sessionBus();
    if (!bus.isConnected())
        return -1;

    // ActionInvoked comes back with the daemon's id only, so the wiring that maps
    // it to our key has to exist before the first message can be answered.
    if (!d->actionsWired) {
        d->actionsWired = bus.connect(QLatin1String(kNotificationsService),
                                      QLatin1String(kNotificationsPath),
                                      QLatin1String(kNotificationsService),
                                      QStringLiteral("ActionInvoked"),
                                      this, SLOT(handleActionInvoked(uint, QString)));
    }

    QStringList pairs;
    for (const auto &action : actions) {
        const auto name = action.toString();
        if (name.isEmpty())
            continue;
        pairs << name << actionLabel(name);
    }

    QDBusMessage message = QDBusMessage::createMethodCall(
        QLatin1String(kNotificationsService), QLatin1String(kNotificationsPath),
        QLatin1String(kNotificationsService), QStringLiteral("Notify"));
    message << QStringLiteral("Aion")                              // app_name
            << static_cast<uint>(qMax(0, replacesId))          // replaces_id
            << QString()                                       // app_icon
            << summary << body << pairs << QVariantMap()       // hints
            << -1;                                             // expire_timeout: the daemon's default

    const QDBusReply<uint> reply = bus.call(message, QDBus::Block, 2000);
    if (!reply.isValid()) {
        qWarning() << "Aion: the notification daemon refused the message:" << reply.error().message();
        return -1;
    }
    return static_cast<int>(reply.value());
}

bool Notifier::sendViaTray(const QString &summary, const QString &body)
{
    if (!trayUsable())
        return false;
    if (!d->tray) {
        // No tray handed over by the application (tests, or a build without one):
        // an icon of our own, never shown — only its message bubble is used.
        d->tray = new QSystemTrayIcon(this);
    }
    d->tray->showMessage(summary, body, QSystemTrayIcon::Information, 8000);
    return true;
}

QString Notifier::actionLabel(const QString &action) const
{
    if (action == QLatin1String("open"))
        return tr("Open Aion");
    if (action == QLatin1String("start"))
        return tr("Start focus");
    return action;
}

void Notifier::handleActionInvoked(uint id, const QString &action)
{
    const auto key = d->keys.value(id);
    if (key.isEmpty())
        return;
    emit actionInvoked(key, action);
}
