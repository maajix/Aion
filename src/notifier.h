#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

class QSystemTrayIcon;

// Issue #88: desktop notifications. The channel is the freedesktop notification
// daemon over DBus; where there is no daemon the desktop tray carries a message
// once; where there is neither, nothing is attempted and Settings says so.
class Notifier : public QObject {
    Q_OBJECT
    // Read by the settings section: whether messages reach the desktop at all, and
    // one line saying how (or why not). Both follow `availabilityChanged`.
    Q_PROPERTY(bool available READ available NOTIFY availabilityChanged)
    Q_PROPERTY(QString status READ statusText NOTIFY availabilityChanged)
public:
    enum Channel { Unavailable, Bus, Tray };
    Q_ENUM(Channel)

    explicit Notifier(QObject *parent = nullptr);
    ~Notifier() override;

    // The application's own tray icon, used for the fallback path. Without it a
    // private icon is created on first use — no second tray icon appears beside
    // the app's, because that path only runs when there is no daemon anyway.
    void setTrayIcon(QSystemTrayIcon *tray);

    // Sends one message under `key`, updating the previous message of the same
    // key instead of stacking a second one. Returns the notification id, or 0
    // when nothing reached the desktop.
    int notify(const QString &key, const QString &summary, const QString &body,
               const QVariantList &actions = {});
    void close(const QString &key);

    bool available() const;
    Channel channel() const;
    // One line for Settings: how messages reach the desktop, or why they cannot.
    QString statusText() const;

signals:
    // A button the user pressed in one of our messages: `key` is the key the
    // message was sent under, `action` the action name it carried.
    void actionInvoked(const QString &key, const QString &action);
    void availabilityChanged();

private slots:
    void handleActionInvoked(uint id, const QString &action);

protected:
    // The seams a test replaces to drive both channels without a desktop.
    virtual bool haveSessionBus() const;
    virtual bool trayUsable() const;
    virtual int sendOnBus(const QString &summary, const QString &body,
                          const QVariantList &actions, int replacesId);
    virtual bool sendViaTray(const QString &summary, const QString &body);

    QString actionLabel(const QString &action) const;

private:
    class Private;
    Private *d;
};
