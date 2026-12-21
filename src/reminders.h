#pragma once

#include <QObject>
#include <QVariantMap>

#include <functional>

class DevicePreferences;
class Notifier;
class Planner;

// Issue #88: the two desktop reminders — the end of a focus run, and the planned
// start time of today's tasks. Which run ended is decided by Planner (it owns the
// interval state machine); whether anything may be sent, and only once, is decided
// here against the `notified` table.
class Reminders : public QObject {
    Q_OBJECT
public:
    Reminders(Planner *planner, Notifier *notifier, DevicePreferences *preferences,
              QObject *parent = nullptr);

    // Test seam for the wall clock the free timer and the start reminders measure
    // against. Production leaves it alone and reads the real clock.
    void setNowSource(std::function<qint64()> source);

    // One minute of ticking: focus target, pre-warning and start times.
    Q_INVOKABLE void scan();

signals:
    // The user asked for Aion from inside a message.
    void raiseRequested();

private slots:
    void onRunEnded(const QVariantMap &info);
    void onAction(const QString &key, const QString &action);
    // A new work phase re-arms the report the moment it begins — not only when the
    // minute ticker next happens to run, so a cycle that ends while the machine is
    // busy still gets its one message.
    void observeFocusRun() { syncRunIdentity(); }

private:
    void syncRunIdentity();
    qint64 now() const;
    bool switchedOn(const char *setting) const;
    int estimateOf(int taskId) const;
    QString titleOf(int taskId) const;
    QString clockLabel(const QString &clock) const;

    Planner *planner_;
    Notifier *notifier_;
    DevicePreferences *preferences_;
    std::function<qint64()> nowSource;
    // Which focus phase or session was open last: a change re-arms the report, so
    // each cycle can announce itself once while duplicates inside it stay blocked.
    qint64 lastRunIdentity = 0;
};
