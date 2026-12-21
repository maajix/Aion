#include "reminders.h"

#include "devicepreferences.h"
#include "notifier.h"
#include "planner.h"

#include <QDateTime>
#include <QStringList>
#include <QTime>

namespace {
// The three `kind` values of the notified table (schema 9). Each message key is
// the kind plus the task, so one lookup answers "has this gone out already".
constexpr auto kFocusEnd = "focusEnd";
constexpr auto kFocusWarn = "focusWarn";
constexpr auto kStart = "start";

// A start time may still be announced for two minutes after it passed — long
// enough to survive a laptop waking up late, short enough not to wakele a task
// that is already over (issue #88 criterion 4).
constexpr qint64 kStartGraceSeconds = 120;

QString messageKey(const char *kind, int taskId)
{
    return QString::fromLatin1(kind) + QLatin1Char(':') + QString::number(taskId);
}
}

Reminders::Reminders(Planner *planner, Notifier *notifier, DevicePreferences *preferences, QObject *parent)
    : QObject(parent), planner_(planner), notifier_(notifier), preferences_(preferences)
{
    if (planner_) {
        connect(planner_, &Planner::focusRunEnded, this, &Reminders::onRunEnded);
        connect(planner_, &Planner::focusIntervalChanged, this, &Reminders::observeFocusRun);
    }
    if (notifier_)
        connect(notifier_, &Notifier::actionInvoked, this, &Reminders::onAction);
}

// Which focus phase or free session is open now. A change means a new run began, so
// the previous cycle's claim on the report is dropped: every cycle announces itself
// exactly once, while duplicates inside one cycle stay blocked.
void Reminders::syncRunIdentity()
{
    if (!planner_)
        return;
    const auto intervals = planner_->focusIntervals();
    qint64 identity = 0;
    int focusTask = 0;
    if (intervals.value("active").toBool()) {
        // Breaks book no session, so their id is 0: the re-arm happens when the
        // next work phase opens, which is where a new cycle begins.
        identity = intervals.value("sessionId").toLongLong();
        focusTask = intervals.value("taskId").toInt();
    } else {
        const auto active = planner_->active();
        identity = active.value("sessionId").toLongLong();
        focusTask = active.value("task").toInt();
    }
    if (identity > 0 && identity != lastRunIdentity) {
        planner_->releaseNotification(QLatin1String(kFocusEnd), focusTask);
        planner_->releaseNotification(QLatin1String(kFocusWarn), focusTask);
    }
    lastRunIdentity = identity;
}

void Reminders::setNowSource(std::function<qint64()> source)
{
    nowSource = std::move(source);
}

qint64 Reminders::now() const
{
    return nowSource ? nowSource() : QDateTime::currentSecsSinceEpoch();
}

bool Reminders::switchedOn(const char *setting) const
{
    // All three switches default to on: the feature is meant to work before
    // anybody has looked for it in Settings.
    return !preferences_ || preferences_->value(QLatin1String(setting), true).toBool();
}

int Reminders::estimateOf(int taskId) const
{
    for (const auto &item : planner_->tasks()) {
        const auto task = item.toMap();
        if (task.value("id").toInt() == taskId)
            return task.value("estimate").toInt();
    }
    return 0;
}

QString Reminders::titleOf(int taskId) const
{
    for (const auto &item : planner_->tasks()) {
        const auto task = item.toMap();
        if (task.value("id").toInt() == taskId)
            return task.value("title").toString();
    }
    return QString();
}

// Planned times are shown as the plan shows them: the day grid's HH:mm, or the
// 12-hour reading when that is what Settings asks for.
QString Reminders::clockLabel(const QString &clock) const
{
    const auto time = QTime::fromString(clock, "HH:mm");
    if (!time.isValid())
        return clock;
    return preferences_ && !preferences_->value("time24", true).toBool()
        ? time.toString("h:mm AP")
        : time.toString("HH:mm");
}

void Reminders::scan()
{
    if (!planner_ || !notifier_ || !switchedOn("notifications"))
        return;
    const qint64 moment = now();
    const auto today = planner_->today();
    // A start reminder belongs to one day only: yesterday's claims are dropped so
    // the same task can be announced again tomorrow.
    planner_->forgetNotificationsBefore(today);

    // A new work phase or a new free session re-arms the focus report.
    syncRunIdentity();

    const auto intervals = planner_->focusIntervals();
    const bool intervalRun = intervals.value("active").toBool();
    const int focusTask = intervalRun ? intervals.value("taskId").toInt()
                                      : planner_->active().value("task").toInt();

    if (intervalRun) {
        // An interval run reports its own end through Planner::focusRunEnded — the
        // closing long break of a cycle, or a run stopped by hand. The ticker adds
        // only the minute before that same moment: never one at an interval edge.
        const auto remaining = intervals.value("remaining").toLongLong();
        if (switchedOn("focusWarning") && focusTask > 0
            && intervals.value("phase").toString() == QLatin1String("longBreak")
            && remaining > 0 && remaining <= 60
            && planner_->claimNotification(QLatin1String(kFocusWarn), focusTask, today)) {
            notifier_->notify(messageKey(kFocusWarn, focusTask),
                              tr("Almost done — %1 · one minute left").arg(titleOf(focusTask)),
                              QString());
        }
    } else if (focusTask > 0) {
        // Frei mode has no countdown: a free run goes on until it is stopped. The
        // only prediction available is the task's own estimate, so "focus finished"
        // means the planned time has passed — session start plus estimate. A task
        // without an estimate has nothing to predict and stays silent, and stopping
        // a free run by hand never reports anything: nothing finished.
        const auto active = planner_->active();
        const int estimate = estimateOf(focusTask);
        if (estimate > 0) {
            const qint64 target = active.value("started").toLongLong() + estimate * 60;
            if (moment >= target) {
                if (planner_->claimNotification(QLatin1String(kFocusEnd), focusTask, today))
                    notifier_->notify(messageKey(kFocusEnd, focusTask),
                                      tr("Focus finished — %1 · %2 min")
                                          .arg(titleOf(focusTask)).arg(estimate),
                                      QString(), {QStringLiteral("open")});
            } else if (switchedOn("focusWarning") && moment >= target - 60
                       && planner_->claimNotification(QLatin1String(kFocusWarn), focusTask, today)) {
                notifier_->notify(messageKey(kFocusWarn, focusTask),
                                  tr("Almost done — %1 · one minute left").arg(titleOf(focusTask)),
                                  QString());
            }
        }
    }

    if (!switchedOn("startReminder"))
        return;
    // Today's open tasks with a start time, read through the same display-zone
    // conversion the week board and the agenda use — so a time that does not exist
    // on that day (the spring-forward gap) is not announced at all.
    for (const auto &item : planner_->scheduledBlocks(today, 1)) {
        const auto block = item.toMap();
        if (block.value("done").toInt() != 0)
            continue;
        const qint64 startsAt = block.value("startsAt").toLongLong();
        if (startsAt <= 0 || moment < startsAt || moment - startsAt > kStartGraceSeconds)
            continue;
        const int taskId = block.value("taskId").toInt();
        if (taskId <= 0 || !planner_->claimNotification(QLatin1String(kStart), taskId, today))
            continue;
        notifier_->notify(messageKey(kStart, taskId),
                          tr("Starting now: %1 (%2–%3)")
                              .arg(block.value("title").toString(),
                                   clockLabel(block.value("clock").toString()),
                                   clockLabel(block.value("endClock").toString())),
                          QString(), {QStringLiteral("start")});
    }
}

void Reminders::onRunEnded(const QVariantMap &info)
{
    if (!planner_ || !notifier_ || !switchedOn("notifications"))
        return;
    const int taskId = info.value("taskId").toInt();
    if (taskId <= 0)
        return;
    if (!planner_->claimNotification(QLatin1String(kFocusEnd), taskId, planner_->today()))
        return;
    notifier_->notify(messageKey(kFocusEnd, taskId),
                      tr("Focus finished — %1 · %2 min")
                          .arg(info.value("title").toString())
                          .arg(info.value("minutes").toInt()),
                      QString(), {QStringLiteral("open")});
}

void Reminders::onAction(const QString &key, const QString &action)
{
    if (action == QLatin1String("open")) {
        emit raiseRequested();
        return;
    }
    if (action != QLatin1String("start") || !key.startsWith(QLatin1String("start:")))
        return;
    const int taskId = key.section(QLatin1Char(':'), 1).toInt();
    if (taskId > 0 && planner_)
        planner_->startFocus(taskId);   // the very routine `aion focus --start` routes to
}
