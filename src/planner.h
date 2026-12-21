#pragma once

#include <QDate>
#include <QObject>
#include <functional>
#include <QPair>
#include <QSqlDatabase>
#include <QTimeZone>
#include <QVariant>

class Planner : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList tasks READ tasks NOTIFY changed)
    Q_PROPERTY(QVariantList goals READ goals NOTIFY changed)
    Q_PROPERTY(QVariantMap active READ active NOTIFY changed)
    Q_PROPERTY(QVariantMap colorTags READ colorTags NOTIFY changed)
    Q_PROPERTY(int localeRevision READ localeRevision NOTIFY localeChanged)
    Q_PROPERTY(int focusTask READ focusTask NOTIFY changed)
    Q_PROPERTY(QString today READ today NOTIFY dayChanged)
    Q_PROPERTY(QString systemTimeZone READ systemTimeZone CONSTANT)
    Q_PROPERTY(QString displayTimeZone READ displayTimeZone NOTIFY timeZoneChanged)
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(bool canUndoLogDeletion READ canUndoLogDeletion NOTIFY undoLogChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY undoLogChanged)
    Q_PROPERTY(QString undoLabel READ undoLabel NOTIFY undoLogChanged)
    Q_PROPERTY(QVariantMap focusIntervals READ focusIntervals NOTIFY focusIntervalChanged)
    Q_PROPERTY(QVariantMap focusIntervalSettings READ focusIntervalSettings NOTIFY focusIntervalChanged)

public:
    explicit Planner(const QString &path);
    ~Planner() override;
    bool ready() const { return initialized; }
    QString error() const { return lastError; }
    // Same connection for the sync engine (issue #35): one thread, one SQLite
    // handle — no cross-connection lock games.
    QSqlDatabase database() const { return db; }
    QVariantList tasks() const;
    QVariantList goals() const;
    QVariantMap active() const;
    int focusTask() const;
    QVariantMap exportData() const;
    QString today() const { return currentDay.toString(Qt::ISODate); }
    QString systemTimeZone() const { return QString::fromUtf8(QTimeZone::systemTimeZoneId()); }
    QString displayTimeZone() const { return QString::fromUtf8(displayZone.id()); }
    bool canUndoLogDeletion() const { return !deletedLogs.isEmpty(); }
    bool canUndo() const { return !undoStack.isEmpty(); }
    QString undoLabel() const { return undoStack.isEmpty() ? QString() : undoStack.last().first; }

    Q_INVOKABLE QStringList timeZones() const;
    Q_INVOKABLE bool setDisplayTimeZone(const QString &zone);
    Q_INVOKABLE int localMinute(qint64 seconds) const;

    Q_INVOKABLE QString shiftDay(const QString &day, int offset) const;
    Q_INVOKABLE QString weekStart(const QString &day) const;
    Q_INVOKABLE bool hasPastTime(int taskId, int scope = 0) const;
    Q_INVOKABLE QVariantMap taskEditScopes(int id) const;
    Q_INVOKABLE QString dayLabel(const QString &day, const QString &format) const;
    Q_INVOKABLE QString localDayLabel(int, const QString &day, const QString &format) const { return dayLabel(day, format); }
    Q_INVOKABLE QVariantList review(const QString &week) const;
    Q_INVOKABLE QVariantList dailyGoalTime(const QString &week, int goalId = 0) const;
    Q_INVOKABLE QVariantList timeEntries(const QString &day) const;
    Q_INVOKABLE QVariantList taskCompletions(const QString &firstDay, int days) const;
    Q_INVOKABLE QVariantList scheduledBlocks(const QString &firstDay, int days) const;
    Q_INVOKABLE QVariantList loggedSessions(int taskId) const;
    Q_INVOKABLE bool saveTask(int id, const QVariantMap &task);
    Q_INVOKABLE bool setTaskClock(int id, const QString &clock);
    Q_INVOKABLE bool setTaskEstimate(int id, int estimate);
    Q_INVOKABLE int snapClockMinute(const QString &day, int minute) const;
    Q_INVOKABLE bool setDone(int id, bool done);
    Q_INVOKABLE bool removeTask(int id, int scope = 0);
    Q_INVOKABLE bool scheduleRepeats(const QString &through);
    Q_INVOKABLE bool stopRepeating(int id);
    Q_INVOKABLE bool saveGoal(int id, const QString &title, const QString &notes, const QString &color,
                              const QString &icon);
    Q_INVOKABLE bool archiveGoal(int id, bool archived);
    Q_INVOKABLE bool moveGoal(int id, int before);
    Q_INVOKABLE void refresh() { ++revision; emit localeChanged(); emit dayChanged(); emit changed(); }
    int localeRevision() const { return revision; }
    Q_INVOKABLE bool setColorTag(const QString &color, const QString &name);
    QVariantMap colorTags() const;
    Q_INVOKABLE bool removeGoal(int id, int destination = 0, bool updatePastWeeks = true);
    Q_INVOKABLE int pastWeekSeconds(int id) const;
    Q_INVOKABLE QString noteHtml(const QString &notes) const;
    Q_INVOKABLE QString lastIconGrapheme(const QString &input) const;
    Q_INVOKABLE void toggleCheck(QObject *document, int position);
    Q_INVOKABLE void formatNote(QObject *document, int start, int end, const QString &style);
    Q_INVOKABLE bool startFocus(int id);
    // Same open-task test startFocus applies, without starting anything: the UI
    // asks it before offering focus choices.
    Q_INVOKABLE bool canFocusTask(int id) const;
    Q_INVOKABLE bool stopFocus(bool complete = false);
    Q_INVOKABLE bool stopCurrentFocus(int sessionId);

    // Focus intervals (issue #74): an optional Pomodoro layer over the same
    // sessions table. Every work interval books its own session on the task;
    // breaks book nothing. State and settings live in sync_meta key/value
    // rows — deliberately no schema delta, `PRAGMA user_version` stays put.
    QVariantMap focusIntervals() const;
    Q_INVOKABLE bool startFocusIntervals(int id);
    Q_INVOKABLE bool continueFocusInterval();
    Q_INVOKABLE bool skipFocusIntervalBreak();
    Q_INVOKABLE bool setFocusIntervalSettings(int workMinutes, int shortBreakMinutes,
                                              int longBreakMinutes, int longBreakEvery,
                                              bool askBetweenIntervals);
    QVariantMap focusIntervalSettings() const;

    // Issue #88: the notification de-duplication store (schema 9). Claiming a
    // kind for a task succeeds exactly once — that is what keeps a start reminder
    // or a focus report from repeating across ticks, restarts and timezone
    // switches. Releasing is how a new focus phase re-arms the report for the
    // cycle it begins; `forgetNotificationsBefore` drops yesterday's claims.
    bool claimNotification(const QString &kind, int taskId, const QString &day);
    void releaseNotification(const QString &kind, int taskId);
    void forgetNotificationsBefore(const QString &day);

    // Test support: shifts the clock the interval engine measures against so
    // a suite can walk whole intervals without waiting. Only the interval
    // layer reads it — every other timestamp stays on the wall clock.
    void setClockOverride(qint64 epochSeconds);
    void clearClockOverride();
    Q_INVOKABLE bool saveTime(int id, int taskId, const QString &newTitle, const QString &day,
                              const QString &start, int minutes, int goal = -1,
                              bool preserveTime = false, int goalScope = 0);
    Q_INVOKABLE bool removeTime(int id);
    Q_INVOKABLE bool undoLogDeletion();
    Q_INVOKABLE bool undo();
    Q_INVOKABLE bool moveTask(int id, const QString &day, int anchor = 0, bool after = false);
    Q_INVOKABLE bool applyOrderScope(int id, int scope, bool unpin);
    // Issue #82: overdue recognition. An unfinished task dated before today is
    // overdue; live repeat-series occurrences are exempt (the Home filter has
    // always hidden them in the past), while a detached single occurrence —
    // repeat back to 0 — counts as a normal task and carries the marker. The
    // predicate takes the task map so every caller (card chip, Home line, week
    // hint) answers from one source of truth.
    Q_INVOKABLE bool isOverdue(const QVariantMap &task) const;
    // Ids of open, dated, non-series tasks before `day`, oldest first — exactly
    // the list the week-carry hint names and its batch actions move. A malformed
    // or empty boundary yields an empty list instead of guessing.
    Q_INVOKABLE QVariantList openTaskIdsBefore(const QString &day) const;
    // Issue #77: bulk actions for a multi-selection. Each call runs all single
    // operations in one transaction and pushes exactly one undo entry whose
    // label carries the count; an empty list is a silent no-op.
    Q_INVOKABLE bool bulkSetDone(const QVariantList &ids, bool done);
    Q_INVOKABLE bool bulkMoveToDay(const QVariantList &ids, const QString &day);
    Q_INVOKABLE bool bulkRemove(const QVariantList &ids);
    Q_INVOKABLE bool updateTaskDetails(int id, const QVariantMap &details, int scope = 0);
    Q_INVOKABLE bool setRepeatPin(int id, int pin);
    Q_INVOKABLE void clearError();

    // Backups (issue #6): snapshots of the whole database written with
    // VACUUM INTO from this live connection into <data-dir>/backups/.
    Q_INVOKABLE void backupNow();
    Q_INVOKABLE QVariantList backups() const;
    Q_INVOKABLE bool restoreBackup(const QString &id);
    Q_INVOKABLE QString backupDirectory() const;
    Q_INVOKABLE bool openBackupFolder();
    Q_INVOKABLE QVariantMap takeRestoreNotice();

signals:
    void localeChanged();
    void changed();
    void dayChanged();
    void timeZoneChanged();
    void errorChanged();
    void undoLogChanged();
    void logDeleted();
    void undoPushed();
    void backupFinished(bool ok, const QString &message);
    void backupsChanged();
    void restartRequested();
    void focusIntervalChanged();
    // Issue #88: an interval run has reached its end — the closing long break of
    // a cycle, or a run stopped by hand. Carries title, minutes and mode so the
    // message can be worded without reading the database again.
    void focusRunEnded(const QVariantMap &info);

private slots:
    // Advances the focus-interval state machine against its target timestamps;
    // driven by the same one-second clock that watches for day rollovers.
    void checkFocusInterval();

private:
    int revision = 0;
    bool write(const QString &sql, const QVariantList &values = {});
    QVariantList rows(const QString &sql, const QVariantList &values = {}) const;
    bool change(const QString &sql, const QVariantList &values);
    qint64 bumpHlc();                              // advance and persist the hybrid logical clock (issue #34)
    int allocateId(const QString &table);          // explicit id from the per-table sync counter (issue #34)
    bool tombstone(const QString &table, const QVariant &id, qint64 hlc); // record a hard delete (issue #34)
    bool finish(bool success);
    bool fail(const QString &message);
    bool closeFocus(qint64 at = -1);
    // Focus-interval internals (issue #74): state lives in sync_meta rows
    // ('focus_interval_state', 'focus_interval_settings') so the schema never
    // moves; focusNow() is the wall clock unless a test shifted it.
    QVariantMap focusIntervalRow(const QString &key) const;
    bool writeFocusIntervalRow(const QString &key, const QVariantMap &value);
    bool clearFocusIntervalState();
    QVariantMap focusIntervalSettingsRow() const;
    bool startFocusPhase(const QString &phase, qint64 at);
    void endFocusIntervals();
    qint64 focusNow() const;
    // Issue #88: the wording data for one finished run — title, whole minutes of
    // booked focus time, and the mode the run was in.
    QVariantMap focusRunReport(const QVariantMap &state) const;
    qint64 clockOverride = -1;
    bool updateDone(int id, bool done, bool rehome = true);
    void bookScheduledTime(const QVariantMap &task);
    void pushBookingUndo(int taskId);
    int bookedSessionId = 0;       // session created by the last check-off, 0 when none
    int appendedOccurrenceId = 0;  // repeat occurrence added by the same check-off, 0 when none
    QVariantMap checkedTaskState;  // day and rank before the check-off, for undo
    bool appendOccurrence(const QVariantMap &source, const QDate &date, int index, int *newId = nullptr);
    bool removeSessionsOf(int taskId); // hard-deletes a task's sessions and records tombstones (issue #34)
    bool applySteps(int parentId, const QVariantList &steps); // issue #90: replace a task's child rows in the caller's transaction
    int seriesRoot(int id) const;
    QVariantMap seriesTail(int id) const;
    QVariantList scopedTasks(int id, int scope) const;
    bool writeTaskDetails(const QVariantList &tasks, const QVariantMap &details);
    bool prepareTaskDetailEdit(int id, int scope);
    bool initialized = false;
    QString lastError;
    QList<QVariantMap> deletedLogs;
    QList<QPair<QString, std::function<bool()>>> undoStack;
    void pushUndo(const QString &label, std::function<bool()> run);
    QTimeZone displayZone = QTimeZone::systemTimeZone();
    QDate currentDay = QDate::currentDate();
    QSqlDatabase db;
    QString databasePath;
    qint64 lastHlc = 0; // highest HLC stamp this client has issued or seen (issue #34)
    void checkDayRollover();
    void ensureDailyBackup();
    bool createBackup(const QString &kind, QString *fileName, QString *message);
    void rotateBackups() const;
    QVariantList listBackups() const;
    QString backupDirPath() const;
};
