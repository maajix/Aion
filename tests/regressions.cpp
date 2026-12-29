#include "autostart.h"
#include "controlchannel.h"
#include "devicepreferences.h"
#include "changelog.h"
#include "localizer.h"
#include "notifier.h"
#include "planner.h"
#include "releaseupdates.h"
#include "reminders.h"
#include "syncengine.h"
#include "syncserver/relayserver.h"

#include <QDesktopServices>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlExpression>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QSslSocket>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <QAccessible>
#include <algorithm>
#include <functional>
#include <sys/stat.h>

namespace {
QVariantMap findRow(const QVariantList &rows, const QString &key, const QVariant &value)
{
    for (const auto &entry : rows) {
        const auto row = entry.toMap();
        if (row.value(key) == value)
            return row;
    }
    return {};
}

bool execute(const QString &path, const QString &statement)
{
    const auto name = "fixture";
    bool success;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        success = db.open() && QSqlQuery(db).exec(statement);
    }
    QSqlDatabase::removeDatabase(name);
    return success;
}

// Reads raw rows through a separate short-lived connection while the planner
// sits idle between transactions — needed to look at columns the C++ API does
// not expose (updated_at, sort_key, sync_meta, tombstones).
QVariantList rawRows(const QString &path, const QString &sql)
{
    const auto name = QUuid::createUuid().toString();
    QVariantList items;
    {
        auto db = QSqlDatabase::addDatabase("QSQLITE", name);
        db.setDatabaseName(path);
        if (db.open()) {
            QSqlQuery result(db);
            if (result.exec(sql)) {
                const auto record = result.record();
                while (result.next()) {
                    QVariantMap row;
                    for (int i = 0; i < record.count(); ++i)
                        row.insert(record.fieldName(i), result.value(i));
                    items.append(row);
                }
            }
        }
    }
    QSqlDatabase::removeDatabase(name);
    return items;
}

qint64 rawScalar(const QString &path, const QString &sql, const QString &column)
{
    const auto row = rawRows(path, sql).value(0).toMap();
    return row.value(column).toLongLong();
}

QStringList tableColumns(const QString &path, const QString &table)
{
    QStringList names;
    for (const auto &entry : rawRows(path, "PRAGMA table_info(" + table + ")"))
        names.append(entry.toMap().value("name").toString());
    return names;
}

// Builds a schema-v5 or v6 database exactly like the shipped migration ladder
// leaves it, plus a small fixed dataset, so an upgrade to v7 can be verified.
bool createLegacySchema(const QString &path, int version)
{
    const QStringList statements = {
        "CREATE TABLE goals (id INTEGER PRIMARY KEY, title TEXT NOT NULL, notes TEXT NOT NULL DEFAULT '', "
        "archived INTEGER NOT NULL DEFAULT 0, color TEXT NOT NULL DEFAULT '#80aaff', icon TEXT NOT NULL DEFAULT '', "
        "rank INTEGER NOT NULL DEFAULT 0)",
        "CREATE TABLE tasks (id INTEGER PRIMARY KEY, title TEXT NOT NULL, notes TEXT NOT NULL, "
        "goal INTEGER REFERENCES goals(id), day TEXT, clock TEXT, estimate INTEGER NOT NULL, "
        "priority INTEGER NOT NULL, repeat INTEGER NOT NULL, done INTEGER NOT NULL DEFAULT 0, "
        "deleted INTEGER NOT NULL DEFAULT 0, previous INTEGER UNIQUE REFERENCES tasks(id), "
        "rank INTEGER NOT NULL DEFAULT 0, repeat_unit TEXT NOT NULL DEFAULT 'day', repeat_until TEXT, "
        "repeat_limit INTEGER NOT NULL DEFAULT 0, repeat_index INTEGER NOT NULL DEFAULT 1, "
        "repeat_anchor TEXT, repeat_pin INTEGER NOT NULL DEFAULT 0, completed_at INTEGER)",
        "CREATE TABLE sessions (id INTEGER PRIMARY KEY, task INTEGER NOT NULL REFERENCES tasks(id), "
        "goal INTEGER REFERENCES goals(id), started INTEGER NOT NULL, ended INTEGER, "
        "CHECK(ended IS NULL OR ended >= started))",
        "CREATE TABLE focus_state (singleton INTEGER PRIMARY KEY CHECK(singleton=1), task INTEGER REFERENCES tasks(id))",
        "CREATE TABLE color_tags (color TEXT PRIMARY KEY, name TEXT NOT NULL)",
        "CREATE UNIQUE INDEX one_focus ON sessions ((1)) WHERE ended IS NULL",
    };
    QStringList inserts = {
        "INSERT INTO goals (id,title,color,rank) VALUES (7,'Ship legacy','#809950',1)",
        "INSERT INTO tasks (id,title,notes,goal,day,clock,estimate,priority,repeat,done,deleted,rank,completed_at) "
        "VALUES (10,'Open task','',7,'2026-01-05',NULL,30,0,0,0,0,0,NULL)",
        "INSERT INTO tasks (id,title,notes,goal,day,clock,estimate,priority,repeat,done,deleted,rank,completed_at) "
        "VALUES (11,'Finished task','',7,'2026-01-05',NULL,30,0,0,1,0,1,1767600000)",
        "INSERT INTO tasks (id,title,notes,day,estimate,priority,repeat,deleted,rank) "
        "VALUES (12,'Gone task','',0,0,0,0,1,2)",
        "INSERT INTO sessions (id,task,goal,started,ended) VALUES (20,11,7,1767596400,1767600000)",
        "INSERT INTO color_tags (color,name) VALUES ('#ff0000','Legacy red')",
    };
    if (version >= 6)
        inserts.prepend("ALTER TABLE tasks ADD COLUMN repeat_schedule TEXT NOT NULL DEFAULT ''");
    inserts << QStringLiteral("PRAGMA user_version=%1").arg(version);
    bool ok = true;
    for (const auto &statement : statements)
        ok = ok && execute(path, statement);
    for (const auto &statement : inserts)
        ok = ok && execute(path, statement);
    return ok;
}

// The schema version a brand-new database is created at — the head of the ladder.
int headSchemaVersion()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    if (!planner.ready())
        return -1;
    return static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version"));
}

// --- issue #88: notification helpers ---------------------------------------
// A Notifier that never reaches for a real daemon: it records every message it
// would have shown and reports success or failure per channel, so both the
// trigger logic and the fallback chain can be tested headlessly. The seams are
// exactly the ones the production class uses for its own channels.
class RecordingNotifier : public Notifier {
public:
    struct Message {
        QString summary;
        QString body;
        QVariantList actions;
        int replacesId = 0;
    };

    RecordingNotifier() : Notifier(nullptr) {}

    QList<Message> messages;
    bool busConnected = true;   // haveSessionBus(): is a session bus reachable at all
    bool busDelivers = true;    // sendOnBus(): does the daemon accept Notify?
    bool trayPresent = false;   // trayUsable(): is a desktop tray there?
    bool trayDelivers = true;   // sendViaTray(): does showMessage() get through?
    int busAttempts = 0;
    int trayAttempts = 0;
    int lastSentId = 0;      // the id the base class would have tracked for replaces_id

protected:
    bool haveSessionBus() const override { return busConnected; }
    bool trayUsable() const override { return trayPresent; }
    int sendOnBus(const QString &summary, const QString &body,
                  const QVariantList &actions, int replacesId) override {
        ++busAttempts;
        if (!busDelivers)
            return -1;
        messages.append({summary, body, actions, replacesId});
        lastSentId = nextId;
        return nextId++;
    }
    bool sendViaTray(const QString &summary, const QString &body) override {
        ++trayAttempts;
        if (!trayDelivers)
            return false;
        messages.append({summary, body, {}, 0});
        return true;
    }

private:
    int nextId = 1000;
};

QQuickItem *visibleItem(QQuickItem *root, const std::function<bool(QQuickItem *)> &matches)
{
    if (!root->isVisible())
        return nullptr;
    if (matches(root))
        return root;
    for (auto *child : root->childItems())
        if (auto *match = visibleItem(child, matches))
            return match;
    return nullptr;
}

void typeText(QQuickWindow *window, const QByteArray &text)
{
    for (const char key : text)
        QTest::keyClick(window, key);
}

// The undo toast floats over the lower part of the home page for eight seconds after any
// undoable write (Main.qml's hideToast). A timeline click landing on it is swallowed — and
// whether it lands there depends on scroll position, which follows the clock, which makes
// the suite fail at some hours and pass at others (#76). Tests that click agenda slots
// after such a write dismiss the toast first.
void hideUndoToast(QQuickWindow *window)
{
    if (auto *toast = visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("objectName").toString() == QLatin1String("undoToast");
        }))
        toast->setProperty("visible", false);
}

QPoint centerOf(QQuickItem *item)
{
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

// Bring an item into view by scrolling every scrollable ancestor. The home timeline sits inside
// the page's ScrollView and scrolls to working hours on its own, but a block one hour ahead of
// "now" can still land below the fold — events only reach what shows, and per-ancestor alignment
// alone parks an item exactly on the clipped edge. Clamping here matters: QQuickFlickable folds
// out-of-range values back on the next polish, which would desynchronise the maths above.
void scrollIntoView(QQuickWindow *window, QQuickItem *item)
{
    QVERIFY2(item, "scrollIntoView needs an item");
    for (auto *ancestor = item->parentItem(); ancestor; ancestor = ancestor->parentItem()) {
        if (!ancestor->property("contentY").isValid() || !ancestor->property("contentHeight").isValid())
            continue;
        const qreal centre = item->mapToScene(QPointF(0, item->height() / 2)).y();
        if (centre < 40 || centre > window->height() - 40) {
            const qreal maxScroll = qMax(0.0, ancestor->property("contentHeight").toReal() - ancestor->height());
            const qreal wanted = ancestor->property("contentY").toReal() + centre - window->height() / 2;
            ancestor->setProperty("contentY", qBound(0.0, wanted, maxScroll));
        }
    }
    QTest::qWait(120);
}

// ---- #55 helpers: single-paint measurements over PlannerMenuItem lists -----------------

// Every visible PlannerMenuItem row under `root`, top to bottom — the same walk the
// capture-suggestion guards use, shared by the new suites.
QVector<QQuickItem *> menuRows(QQuickItem *root)
{
    QVector<QQuickItem *> rows;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
        if (QString(it->metaObject()->className()).contains(QStringLiteral("PlannerMenuItem"))
            && it->isVisible())
            rows.append(it);
        for (auto *c : it->childItems())
            walk(c);
    };
    walk(root);
    std::sort(rows.begin(), rows.end(), [](QQuickItem *a, QQuickItem *b) {
        return a->mapToScene(QPointF(0, 0)).y() < b->mapToScene(QPointF(0, 0)).y(); });
    return rows;
}

// Rows painting a selection background: the fill is a Rectangle whose color animates
// between transparent and Theme.fillHover, so any non-zero alpha counts — crossfade
// included. Callers settle with qWait() first. This is what the eye sees; the delegate's
// own `highlighted` flag can stay false while ItemDelegate paints an uncounted fill.
int paintedMenuRows(const QVector<QQuickItem *> &rows)
{
    int n = 0;
    for (auto *row : rows) {
        auto *bg = qvariant_cast<QQuickItem *>(row->property("background"));
        if (bg && bg->property("color").value<QColor>().alpha() > 0)
            ++n;
    }
    return n;
}

// Turn on each row's own hover painting — the desktop situation with hover effects enabled
// (QT_QUICK_CONTROLS_HOVER_ENABLED=1). Offscreen runs default ItemDelegate to hover-off,
// so without this step a suite never sees the second paint source and passes while the
// defect stands on the desktop. Set per delegate, not via environment: the red must not
// depend on how the process happens to be launched.
void armMenuHover(const QVector<QQuickItem *> &rows)
{
    for (auto *row : rows)
        row->setProperty("hoverEnabled", true);
}


// Load Main.qml the way main.cpp wires it, so a slot can drive the real window.
// `language` mirrors main.cpp's start-up localisation (issue #50 needs the German
// strings — longer than English, which is what makes the narrow-header defect red).
QQuickWindow *loadMainWindow(QQmlApplicationEngine &engine, Planner &planner, DevicePreferences &preferences,
                             const QString &language = QString())
{
    engine.addImportPath(QStringLiteral("qrc:/"));
    auto *localizer = new Localizer(&engine);
    if (!language.isEmpty())
        localizer->setLanguage(language);
    engine.rootContext()->setContextProperty("localizer", localizer);
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx1(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx1);
    // Issue #88: the settings section reads its own notification channel and the
    // autostart entry. Both stay idle here — no message is sent unless a test asks.
    auto *channel = new Notifier(&engine);
    auto *startup = new Autostart(&engine);
    engine.setInitialProperties({{"notificationChannel", QVariant::fromValue(channel)},
                                 {"autostartEntry", QVariant::fromValue(startup)}});
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return nullptr;
    return qobject_cast<QQuickWindow *>(engine.rootObjects().first());
}

// --- Control channel helpers (issue #79) -------------------------------------
// The channel server lives on the test thread, so every wait here runs a nested
// event loop instead of blocking waitFor* calls that would starve its handlers.

bool channelConnect(QLocalSocket &socket, const QString &path)
{
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    auto connected = QObject::connect(&socket, &QLocalSocket::connected, &loop, &QEventLoop::quit);
    auto failed = QObject::connect(&socket, &QLocalSocket::errorOccurred, &loop, &QEventLoop::quit);
    // The socket outlives this call: without disconnecting, a later signal on
    // it would quit an already destroyed loop.
    QScopeGuard cleanup([connected, failed, &timer] { timer.stop(); QObject::disconnect(connected); QObject::disconnect(failed); });
    socket.connectToServer(path);
    if (socket.state() != QLocalSocket::ConnectedState)
        loop.exec();
    return socket.state() == QLocalSocket::ConnectedState;
}

// Reads complete newline-delimited JSON lines until `want` arrived or the
// timeout passed — a short timeout doubles as "expect nothing more".
QJsonArray channelReadLines(QLocalSocket &socket, int want, int timeoutMs)
{
    QJsonArray lines;
    QByteArray buffer = socket.readAll();
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    auto readable = QObject::connect(&socket, &QLocalSocket::readyRead, [&] {
        buffer += socket.readAll();
        while (true) {
            const int newline = buffer.indexOf('\n');
            if (newline < 0)
                break;
            const auto line = buffer.left(newline).trimmed();   // blank separator lines are not records
            buffer.remove(0, newline + 1);
            if (!line.isEmpty())
                lines.append(QJsonDocument::fromJson(line).object());
            if (lines.size() >= want) {
                loop.quit();
                return;
            }
        }
    });
    // The socket outlives this call: without disconnecting, the next push would
    // run this lambda against the destroyed locals of a finished read.
    QScopeGuard cleanup([readable, &timer] { timer.stop(); QObject::disconnect(readable); });
    while (lines.size() < want && !buffer.isEmpty()) {   // bytes that landed before this call
        const int newline = buffer.indexOf('\n');
        if (newline < 0)
            break;
        const auto line = buffer.left(newline).trimmed();
        buffer.remove(0, newline + 1);
        if (!line.isEmpty())
            lines.append(QJsonDocument::fromJson(line).object());
    }
    if (lines.size() < want) {
        timer.start(timeoutMs);
        loop.exec();
    }
    return lines;
}

void channelSend(QLocalSocket &socket, const QJsonObject &request)
{
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    socket.flush();
}

QJsonObject channelRequest(const QString &path, const QJsonObject &request)
{
    QLocalSocket socket;
    if (!channelConnect(socket, path))
        return {};
    channelSend(socket, request);
    const auto lines = channelReadLines(socket, 1, 5000);
    socket.disconnectFromServer();
    return lines.isEmpty() ? QJsonObject() : lines.first().toObject();
}
}

class Regressions : public QObject
{
    Q_OBJECT

public:
    Q_INVOKABLE void captureUpdateUrl(const QUrl &url) { openedUpdateUrl = url; }

private:
    QUrl openedUpdateUrl;

private slots:
    void initTestCase() { QQuickStyle::setStyle("Basic"); }
    void timeEdit();
    void recurringDetailsAndPastTime();
    void recurringTiming();
    void pinAfterDeletingOccurrence();
    void staleTimer();
    void preferences();
    void updateChannels();
    void releaseCandidateUpdates();
    void signedReleaseAssets();
    void windowsUpdateAssets();
    void updateChannelSetting();
    void restartAfterUpdate();
    void desktopFlows();
    void focusTimer();
    void backupSection();
    void restartAfterRestore();
    void restoredNoticeAfterRestart();
    void quickCaptureUndo();
    void quickCaptureWhitespaceRejected();
    void quickCaptureInsertsOnTop();
    void inboxBadgeCountsUndated();
    void navBadgeRoundCentredAndSpaced();
    void homeScrollingKeepsContentBehindNavBar();
    void inboxTriage();
    void inboxCaptureFlow();
    void captureSuggestionSingleHighlight();
    void captureSuggestionScrollUnderRestingCursor();
    void editorGoalRowsSingleHighlight();
    void commandPaletteSingleHighlight();
    void goalSelectPopupSingleHighlight();
    void focusedMenuHoverSingleHighlight();
    void captureHashGoalPickerSingleHighlight();
    void menuHoverArrowSingleHighlight();
    void hoverWritebackUsesModelIndex();
    void naturalDateCaptureFlow();
    void dateChipTabChain();
    void germanTranslationsCoverNewDateString();
    void startPagePreference();
    void taskEditorStacksWhenNarrow();
    void taskEditorChoiceTipTracksRow();
    void weekHeaderDonePillRemoved();
    void calendarHeaderLogWorkFitsNarrow();
    void scheduledBlockApi();
    void scheduledBookingBooksAndUndoes();
    void scheduledBookingIdempotent();
    void scheduledBookingAdjustedOnEdit();
    void scheduledBookingMoveToPastUndoes();
    void scheduledBookingUndoRemovesOccurrence();
    void scheduledBlocksRender();
    void agendaBlockFallbackUsesThemeRoles();
    void overlappingPlannedLabelsKeepTheirColumns();
    void setTaskClockMovesAndUndoes();
    void setTaskEstimateResizesAndBooks();
    void scheduledBlockDragGuards();
    void scheduledBlockDstSpringDrag();
    void scheduledBlockDstAutumnDrag();
    void scheduledBlockDragUi();
    void clickScheduleDraftUi();
    void clickScheduleDraftDst();
    void syncMigrationFromFiveAndSix();
    void explicitIdsAvoidForeignCollision();
    void hlcBumpedOnEveryWritePath();
    void hlcSurvivesReopenAndFutureClock();
    void tombstonesRecordHardDeletes();
    void colorTagRenameCarriesHlcStamp();
    void taskWithSessionsNeverHardDeleted();
    void sortKeyOrderStableAfterMove();
    void planListOrderInUi();
    void syncDisabledLeavesEverythingAlone();
    void syncEndToEndTaskAppearsOnTheOtherDevice();
    void syncConsolidatesOfflineEditsWithoutDuplicates();
    void syncPropagatesHardDeletes();
    void syncSessionRulesCloseOnlyAndInfoChannel();
    void syncFocusStateValidityAfterRemoteDelete();
    void syncRefusesProtocolMismatch();
    void syncTlsPinningRejectsDifferentCertificate();
    void syncBelowPurgeFloorDemandsBootstrap();
    void syncSeedsExistingInventoryIntoEmptyRelay();
    void syncWarnsWhenOwnDataMeetsPopulatedRelay();
    void syncTwoPopulatedDevicesNeverOverwriteSilently();
    void syncHeldBackFlagIsDerivedFromTableAfterCrash();
    void syncReportsWhenHoldbackCannotBeMarked();
    void syncHoldbackFailureSurvivesRestart();
    void syncHeldBackFlagRollsBackWhenCommitFails();
    void focusIntervalsUiModeChoiceAndAskDialog();
    void focusIntervalsRefreshesCountdownEachTick();
    void focusIntervalsStartTaskIgnoresDoneTask();

    // Issue #77: multi-select with Shift+click / Space / Shift+arrows, the "N selected"
    // status line, and the bulk X / Delete / M actions with one undo per action.
    void bulkSelectionFlowUi();

    // Issue #82: overdue chip, Home's "N overdue (since …)" jump line with
    // overdue-before-today ordering, the hover and right-click "move to today"
    // actions, and the week-carry hint with its three buttons.
    void overdueChipAndHomeLineUi();
    void overdueDirectActionsUi();
    void weekCarryHintUi();

    // Issue #84: the priority marker — a filled dot before the title on every
    // card that carries one, quiet in compact and done views, announced to
    // screen readers in de and en, never changing the card's height.
    void priorityMarkerUi();

    // Issue #88: desktop notifications for focus end and start-time reminders.
    // Migration of the notified(kind, task, day) table both ways, the trigger
    // logic per focus mode (Frei counts up to its estimate; Intervalle reports
    // only when the whole run ends), the de-duplication across late ticks,
    // timezone switches and restarts, the fallback chain without a daemon, and
    // the settings section with its complete German dictionary coverage.
    void notifiedTableOnFreshSchema();
    void notifiedTableMigratesFromVersionEight();
    void freeFocusWarnsAtTargetAndFiresOnce();
    void freeFocusWithoutEstimateStaysSilent();
    void freeManualStopStaysSilent();
    void intervalRunReportsCycleEndNotIntervalEdges();
    void intervalManualStopReportsRunEnd();
    void startReminderFiresOnceAtPlannedClock();
    void startReminderIgnoresDoneTasksAndMissedWindows();
    void timezoneSwitchRefiresNothing();
    void notificationActionRoutesToPlannerRoutines();
    void notifierFallbackChainNeverRetries();
    void autostartFileLifecycle();
    void notificationSettingsSectionUi();
    void germanTranslationsCoverNotificationStrings();

    // Issue #87: Home renders cards in model order (shownTasks) and picks the
    // completed-stack head from the first element — never from the order the
    // delegates happened to be created in after a fresh window load.
    void homeCardOrderFollowsModelOnFreshLoad();

    // Issue #107: three visible orderings compared only a rank and stopped there —
    // agenda lane assignment (start, then end), completion-marker grouping (minute)
    // and the overdue jump target (day). Equal-rank entries have no defined order in
    // that situation: QML's Array.sort does not keep input order for ties, so which
    // block took the left lane, which badge stayed inline and which card the jump
    // landed on rode on sort internals. Each site must finish with a unique key so
    // its comparator is a total order — as TaskCard.qml already does for steps.
    void agendaLaneAssignmentIgnoresTiedInputOrder();
    void completionMarkerGroupsIgnoreTiedInputOrder();
    void overdueJumpPickIsDeterministicForSameDay();

    // Issue #90: subtasks — big tasks split into one-level steps. Migration 9→10
    // adds the `parent` column plus its index both on a fresh database and when an
    // existing v9 file is opened, without changing what any old row means. One
    // saveTask call writes the whole tree as a single undo step; children stay
    // plan-less (day/clock/estimate/priority rejected); deleting a parent takes
    // its children and one undo restores the tree under the same ids; the toggle,
    // list and sync paths treat the rows correctly.
    void subtaskSchemaOnFreshDatabase();
    void subtaskSchemaMigratesFromVersionNine();
    void subtaskSaveCreatesWholeTreeWithOneUndo();
    void subtaskEditReplacesStepsWithOneUndo();
    void subtaskChildrenRejectPlannedValues();
    void subtaskRejectsGrandchildrenAndSeries();
    void subtaskChildToggleSingleUndoNoSession();
    void subtaskDeleteCascadeRestoresSameIds();
    void subtaskBulkActionsTreatTreeAsExpected();
    void subtaskPlanlessRowsStayOutOfLists();
    void subtaskSyncRoundtripKeepsTree();
    void subtaskListsShowOnlyTopLevelUi();
    void subtaskEditorStepsSectionUi();

    // Control channel (issue #79)
    void controlChannelSocketPermissionsAndPath();
    void controlChannelParsesCliArguments();
    void controlChannelStatusAndTodayRoundtrip();
    void controlChannelAddRoundtrip();
    void controlChannelDoneRoundtrip();
    void controlChannelFocusRouting();
    void controlChannelWatchJson();
    void controlChannelDoneSeriesScope();
    void controlChannelShowAndRaiseRoutesToUiHandler();
    void controlChannelRevealTaskOpensEditor();
    void controlChannelCliFailsWhenNoAppIsListening();

    // Issue #92: the changelog experience — bundled release notes as one source for
    // both views, the update-notes modal shown once after a real version change, and
    // the "What's New & History" timeline in the app menu.
    void changelogDataComplete();
    void changelogUpdateNotesUi();
    void changelogSameVersionQuiet();
    void changelogFirstInstallSilent();
    void changelogTimelineMenuUi();
    void changelogModalTrimsLongEntryUi();
    void germanTranslationsCoverChangelogStrings();
};

void Regressions::signedReleaseAssets()
{
    const QByteArray defaultPolicy = "SigLevel = PackageRequired\nSigLevel = PackageTrustedOnly\n";
    QVERIFY(ReleaseUpdates::requiresTrustedSignatures(defaultPolicy));
    QVERIFY(ReleaseUpdates::requiresTrustedSignatures(
        "RemoteFileSigLevel = PackageRequired\nRemoteFileSigLevel = PackageTrustedOnly\n"));
    QVERIFY(!ReleaseUpdates::requiresTrustedSignatures(
        defaultPolicy + "RemoteFileSigLevel = PackageOptional\nRemoteFileSigLevel = PackageTrustedOnly\n"));
    QVERIFY(!ReleaseUpdates::requiresTrustedSignatures(
        defaultPolicy + "RemoteFileSigLevel = PackageRequired\nRemoteFileSigLevel = PackageTrustAll\n"));
    QVERIFY(!ReleaseUpdates::requiresTrustedSignatures({}));
    const QString tag = "v0.1.3-experimental.1";
    const QString package = "aion-x86_64.pkg.tar.zst";
    const auto asset = [](const QString &name, const QString &state = "uploaded", int size = 100) {
        return QJsonObject{{"name", name}, {"state", state}, {"size", size}};
    };
    const auto release = [&tag](const QJsonArray &assets) {
        return QJsonArray{QJsonObject{{"tag_name", tag}, {"assets", assets}}};
    };
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(package)}), tag, "linux", "x86_64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(package), asset(package + ".sig", "starter")}),
        tag, "linux", "x86_64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(package), asset(package + ".sig", "uploaded", 0)}),
        tag, "linux", "x86_64").isEmpty());
    const auto signedRelease = release({asset(package), asset(package + ".sig")});
    QCOMPARE(ReleaseUpdates::signedPackageUrl(signedRelease, tag, "linux", "x86_64"),
        QUrl("https://github.com/maajix/Aion/releases/download/" + tag + "/" + package));
    QVERIFY(ReleaseUpdates::signedPackageUrl(signedRelease, tag, "linux", "arm64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(signedRelease, "../other", "linux", "x86_64").isEmpty());
}

// Issue #33: the updater must pick the asset that matches its platform — the pacman package
// on Linux, the Windows setup (falling back to the portable zip) on Windows — and never
// offer a file from another platform. A signed asset for this platform is required in both
// cases; without one the answer is an empty URL (the UI then degrades to "open release
// page"), never a crash and never a silent success with a foreign or unsigned file.
void Regressions::windowsUpdateAssets()
{
    const QString tag = "v0.1.6";
    const QString linuxPackage = "aion-x86_64.pkg.tar.zst";
    const QString setup = "Aion-Setup-windows-x86_64.exe";
    const QString portableZip = "aion-windows-x86_64.zip";
    const auto asset = [](const QString &name, const QString &state = "uploaded", int size = 100) {
        return QJsonObject{{"name", name}, {"state", state}, {"size", size}};
    };
    const auto release = [&tag](const QJsonArray &assets) {
        return QJsonArray{QJsonObject{{"tag_name", tag}, {"assets", assets}}};
    };
    const auto url = [&tag](const QString &name) {
        return QUrl("https://github.com/maajix/Aion/releases/download/" + tag + "/" + name);
    };

    const auto everything = release({asset(linuxPackage), asset(linuxPackage + ".sig"),
        asset(setup), asset(setup + ".sig"), asset(portableZip), asset(portableZip + ".sig")});

    // Each platform gets its own asset; on Windows the setup outranks the portable zip.
    QCOMPARE(ReleaseUpdates::signedPackageUrl(everything, tag, "linux", "x86_64"), url(linuxPackage));
    QCOMPARE(ReleaseUpdates::signedPackageUrl(everything, tag, "windows", "x86_64"), url(setup));

    // No setup in this release: the signed portable zip is used instead.
    const auto zipOnly = release({asset(linuxPackage), asset(linuxPackage + ".sig"),
        asset(portableZip), asset(portableZip + ".sig")});
    QCOMPARE(ReleaseUpdates::signedPackageUrl(zipOnly, tag, "windows", "x86_64"), url(portableZip));

    // The signature must exist for the Windows assets too — same rules as for the package.
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(setup)}), tag, "windows", "x86_64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(portableZip), asset(portableZip + ".sig", "uploaded", 0)}),
        tag, "windows", "x86_64").isEmpty());

    // A release without any Windows asset is a clear miss for Windows; Linux is unaffected.
    const auto linuxOnly = release({asset(linuxPackage), asset(linuxPackage + ".sig")});
    QVERIFY(ReleaseUpdates::signedPackageUrl(linuxOnly, tag, "windows", "x86_64").isEmpty());
    QCOMPARE(ReleaseUpdates::signedPackageUrl(linuxOnly, tag, "linux", "x86_64"), url(linuxPackage));

    // …and the reverse: Windows-only assets are never offered to Linux.
    const auto windowsOnly = release({asset(setup), asset(setup + ".sig")});
    QVERIFY(ReleaseUpdates::signedPackageUrl(windowsOnly, tag, "linux", "x86_64").isEmpty());

    // v1 ships x86_64 only; unknown platforms or architectures never guess across the border.
    QVERIFY(ReleaseUpdates::signedPackageUrl(everything, tag, "windows", "arm64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(everything, tag, "darwin", "x86_64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(everything, tag, "", "x86_64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(everything, "../other", "windows", "x86_64").isEmpty());

    // aarch64 on Linux keeps choosing the ARM package.
    const auto armRelease = release({asset("aion-aarch64.pkg.tar.zst"), asset("aion-aarch64.pkg.tar.zst.sig")});
    QCOMPARE(ReleaseUpdates::signedPackageUrl(armRelease, tag, "linux", "arm64"), url("aion-aarch64.pkg.tar.zst"));
}

void Regressions::updateChannels()
{
    const auto release = [](const QString &tag, bool preview = false, bool draft = false) {
        return QJsonObject{{"tag_name", tag}, {"prerelease", preview}, {"draft", draft}};
    };
    const QJsonArray releases{
        release("v0.1.10-experimental.2", true),
        release("v0.1.10-experimental.10", true),
        release("v0.1.9"),
        release("v0.1.8"),
        release("v9.0.0", false, true),
        release("v8.0.0", true),
        release("v7.0.0-experimental.1"),
        release("v6.0.0/../unexpected")
    };
    QCOMPARE(ReleaseUpdates::selectUpdate(releases, "0.1.8", false), QString("v0.1.9"));
    QCOMPARE(ReleaseUpdates::selectUpdate(releases, "0.1.9", true), QString("v0.1.10-experimental.10"));
    QVERIFY(ReleaseUpdates::selectUpdate(releases, "0.1.10-experimental.2", false).isEmpty());
    const QJsonArray promoted{release("v0.1.10"), release("v0.1.10-experimental.10", true)};
    QCOMPARE(ReleaseUpdates::selectUpdate(promoted, "0.1.10-experimental.10", false), QString("v0.1.10"));
    QCOMPARE(ReleaseUpdates::selectUpdate(promoted, "0.1.10-experimental.10", true), QString("v0.1.10"));
    QCOMPARE(ReleaseUpdates::selectUpdate(promoted, "0.1.9", true), QString("v0.1.10"));
    QVERIFY(ReleaseUpdates::selectUpdate(promoted, "0.1.10", true).isEmpty());

    const QJsonArray titled{
        QJsonObject{{"tag_name", "v0.1.11"}, {"name", "v0.1.11 Security: fix path handling"}},
        QJsonObject{{"tag_name", "v0.1.10"}, {"name", "v0.1.10"}}};
    QVERIFY(ReleaseUpdates::isSecurityRelease(titled, "v0.1.11"));
    QVERIFY(!ReleaseUpdates::isSecurityRelease(titled, "v0.1.10"));
    QVERIFY(!ReleaseUpdates::isSecurityRelease(titled, "v9.9.9"));
}

void Regressions::releaseCandidateUpdates()
{
    const auto release = [](const QString &tag, bool preview = false, bool draft = false) {
        return QJsonObject{{"tag_name", tag}, {"prerelease", preview}, {"draft", draft}};
    };

    // Ordering inside one base: final > -rcN > -experimental.M, numerically per kind.
    QCOMPARE(ReleaseUpdates::selectUpdate({release("v0.1.5-rc1", true)}, "0.1.5-experimental.2", true),
        QString("v0.1.5-rc1"));  // rc1 > experimental.2
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5-experimental.9", true)}, "0.1.5-rc1", true).isEmpty());
    QCOMPARE(ReleaseUpdates::selectUpdate({release("v0.1.5")}, "0.1.5-rc1", false), QString("v0.1.5"));
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5-rc1", true)}, "0.1.5-rc1", true).isEmpty());  // equal is not newer
    QCOMPARE(ReleaseUpdates::selectUpdate({release("v0.1.5-rc2", true)}, "0.1.5-rc1", true), QString("v0.1.5-rc2"));
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5-rc1", true)}, "0.1.5-rc2", true).isEmpty());  // rc1 < rc2
    QCOMPARE(ReleaseUpdates::selectUpdate(
        {release("v0.1.5-experimental.999999999", true), release("v0.1.5-rc1", true)}, "0.1.4", true),
        QString("v0.1.5-rc1"));  // every rc outranks every experimental of the same base
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5-experimental.999999999", true)}, "0.1.5-rc1", true).isEmpty());
    QCOMPARE(ReleaseUpdates::selectUpdate({release("v0.1.6-rc1", true)}, "0.1.5", true), QString("v0.1.6-rc1"));

    // rc is a prerelease: the GitHub flag must agree, and prereleases only surface on the
    // experimental channel; drafts never do.
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5-rc1")}, "0.1.4", false).isEmpty());  // hidden on stable channel
    QCOMPARE(ReleaseUpdates::selectUpdate({release("v0.1.5-rc1", true)}, "0.1.4", true), QString("v0.1.5-rc1"));
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5-rc1")}, "0.1.4", true).isEmpty());  // flag mismatch: rc marked final
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5", true)}, "0.1.4", true).isEmpty());  // flag mismatch: final marked rc
    QVERIFY(ReleaseUpdates::selectUpdate({release("v0.1.5-rc1", true, true)}, "0.1.4", true).isEmpty());

    // Malformed forms stay rejected as candidates…
    const QStringList malformed{"v0.1.5-RC1", "v0.1.5-rc0", "v0.1.5-rc1.2", "v0.1.5-rc", "v0.1.5-rc01",
        "v0.1.5-experimental.rc1", "v0.1.5-rc1-experimental.2"};
    for (const auto &tag : malformed)
        QVERIFY2(ReleaseUpdates::selectUpdate({release(tag, true)}, "0.1.4", true).isEmpty(), qPrintable(tag));
    // …and as installed versions: nothing can be compared against them.
    for (const auto &installed : QStringList{"0.1.5-rc", "0.1.5-RC1", "0.1.5-rc0"})
        QVERIFY2(ReleaseUpdates::selectUpdate({release("v0.1.6")}, installed, false).isEmpty(), qPrintable(installed));

    // Security detection and signed packages work for rc tags the same way as for finals.
    const QJsonArray titled{
        QJsonObject{{"tag_name", "v0.1.6-rc2"}, {"name", "Aion 0.1.6 RC 2 security fix"}},
        QJsonObject{{"tag_name", "v0.1.6-rc1"}, {"name", "Aion 0.1.6 RC 1"}}};
    QVERIFY(ReleaseUpdates::isSecurityRelease(titled, "v0.1.6-rc2"));
    QVERIFY(!ReleaseUpdates::isSecurityRelease(titled, "v0.1.6-rc1"));

    const QString package = "aion-x86_64.pkg.tar.zst";
    const auto asset = [](const QString &name) {
        return QJsonObject{{"name", name}, {"state", "uploaded"}, {"size", 100}};
    };
    const QString rcTag = "v0.1.6-rc1";
    const QJsonArray rcRelease{QJsonObject{{"tag_name", rcTag}, {"prerelease", true},
        {"assets", QJsonArray{asset(package), asset(package + ".sig")}}}};
    QCOMPARE(ReleaseUpdates::signedPackageUrl(rcRelease, rcTag, "linux", "x86_64"),
        QUrl("https://github.com/maajix/Aion/releases/download/" + rcTag + "/" + package));
    QVERIFY(ReleaseUpdates::signedPackageUrl(rcRelease, "v0.1.6-rc0", "linux", "x86_64").isEmpty());  // malformed tag never resolves
}

void Regressions::updateChannelSetting()
{
    QCoreApplication::setApplicationVersion("1.2.3-experimental.2");
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    auto updates = engine.evaluate(
        "({status: 'ready', availableTag: '', calls: [], check: function(channel) { this.calls.push(channel) }})");
    QVERIFY(!updates.isError());
    engine.setInitialProperties({{"releaseUpdates", QVariant::fromValue(updates)}});
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx2(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx2);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("settings")));
    const auto radio = [window](const QString &text) {
        return visibleItem(window->contentItem(), [text](QQuickItem *item) {
            return item->property("text").toString() == text;
        });
    };
    QTRY_VERIFY(radio("Experimental"));
    QTRY_VERIFY(radio("Stable channel active. This experimental build stays installed until a newer stable release is available."));
    QTest::qWait(60);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(radio("Experimental")));
    QTRY_VERIFY(preferences.value("experimentalUpdates", false).toBool());
    QTRY_VERIFY(radio("Experimental channel active. Aion checks for prereleases and stable releases."));
    QCOMPARE(updates.property("calls").property(0).toBool(), false);
    QCOMPARE(updates.property("calls").property(1).toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("home")));
    auto *menu = qmlContext(window)->objectForName("appMenu");
    QVERIFY(menu);
    QVERIFY(QMetaObject::invokeMethod(menu, "open"));
    auto *popupContent = menu->property("contentItem").value<QQuickItem *>();
    QVERIFY(popupContent);
    const auto menuLabel = [popupContent](const QString &text) {
        return visibleItem(popupContent, [text](QQuickItem *item) {
            return item->property("text").toString() == text;
        });
    };
    QTRY_VERIFY(menuLabel("Aion 1.2.3-experimental.2"));
    QTRY_VERIFY(menuLabel("Check for updates"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(menuLabel("Check for updates")));
    QTRY_COMPARE(window->property("page").toString(), QString("settings"));
    QCOMPARE(updates.property("calls").property(2).toBool(), true);
    QVERIFY(radio("Stable"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(radio("Stable")));
    QTRY_VERIFY(!preferences.value("experimentalUpdates", true).toBool());
    QTRY_VERIFY(radio("Stable channel active. This experimental build stays installed until a newer stable release is available."));
    QCOMPARE(updates.property("calls").property("length").toInt(), 4);
    QCOMPARE(updates.property("calls").property(3).toBool(), false);

    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("home")));
    auto *notice = qobject_cast<QQuickItem *>(qmlContext(window)->objectForName("updateNotice"));
    QVERIFY(notice && !notice->isVisible());
    const QUrl releaseUrl("https://github.com/maajix/Aion/releases/tag/v1.2.4");
    const auto available = engine.evaluate(
        "({status: 'ready', availableTag: 'v1.2.4', releaseUrl: 'https://github.com/maajix/Aion/releases/tag/v1.2.4'})");
    QVERIFY(window->setProperty("releaseUpdates", QVariant::fromValue(available)));
    QTRY_VERIFY(notice->isVisible());
    auto *search = qobject_cast<QQuickItem *>(qmlContext(window)->objectForName("headerSearch"));
    QVERIFY(search);
    for (const int width : {560, 980, 1150}) {
        window->setWidth(width);
        QTRY_COMPARE(notice->property("text").toString(), QString("Update available"));
        QTRY_VERIFY(notice->width() >= notice->implicitWidth());
        QTRY_VERIFY(notice->mapToScene(QPointF(notice->width(), 0)).x() < search->mapToScene(QPointF()).x());
    }
    openedUpdateUrl.clear();
    QDesktopServices::setUrlHandler("https", this, "captureUpdateUrl");
    const auto resetUrlHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
    QVERIFY(QMetaObject::invokeMethod(notice, "clicked"));
    QTRY_COMPARE(window->property("page").toString(), QString("settings"));
    QVERIFY(openedUpdateUrl.isEmpty());
    QTRY_VERIFY(radio("Download update"));
    QVERIFY(QMetaObject::invokeMethod(radio("Download update"), "clicked"));
    QCOMPARE(openedUpdateUrl, releaseUrl);
}

void Regressions::restartAfterUpdate()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Test update"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Test update").value("id").toInt();
    QVERIFY(planner.startFocus(task));
    const int session = planner.active().value("sessionId").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx3(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx3);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "showFocusTimer"));

    const auto installed = engine.evaluate("({status: 'installed'})");
    QVERIFY(window->setProperty("releaseUpdates", QVariant::fromValue(installed)));
    QCoreApplication::processEvents();
    QVERIFY(!window->property("restartingForUpdate").toBool());
    auto *timer = window->findChild<QQuickWindow *>("focusTimer");
    QVERIFY(timer && timer->isVisible());
    QCOMPARE(planner.active().value("sessionId").toInt(), session);

    QVERIFY(QMetaObject::invokeMethod(window, "restoreMainWindow"));
    QVERIFY(QMetaObject::invokeMethod(window, "newTask"));
    auto *editor = qmlContext(window)->objectForName("taskEditor");
    QTRY_VERIFY(editor && editor->property("visible").toBool());
    QVERIFY(planner.stopCurrentFocus(session));
    QCoreApplication::processEvents();
    QVERIFY(!window->property("restartingForUpdate").toBool());
    QVERIFY(window->isVisible());

    QVERIFY(QMetaObject::invokeMethod(editor, "close"));
    QTRY_VERIFY(window->property("restartingForUpdate").toBool());
    QVERIFY(!window->isVisible());
}

void Regressions::timeEdit()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto day = planner.shiftDay(planner.today(), -3);
    QVERIFY(planner.saveTask(0, {{"title", "Task"}, {"day", day}}));
    const auto task = planner.tasks().first().toMap().value("id").toInt();
    QVERIFY(planner.saveTime(0, task, {}, day, "10:00", 1));
    QVERIFY(execute(path, "UPDATE sessions SET started=started+58, ended=ended+2"));
    const auto session = [&] { return planner.loggedSessions(task).first().toMap(); };
    const auto original = session();
    const auto id = planner.timeEntries(day).first().toMap().value("id").toInt();
    QVERIFY(id > 0);
    QVERIFY(planner.saveTime(id, task, {}, day, "10:00", 1, -1, true));
    QCOMPARE(session().value("started"), original.value("started"));
    QCOMPARE(session().value("ended"), original.value("ended"));
    QVERIFY(planner.saveTime(id, task, {}, day, "10:01", 1));
    QCOMPARE(session().value("started").toLongLong(), original.value("started").toLongLong() + 2);
    QCOMPARE(session().value("ended").toLongLong() - session().value("started").toLongLong(), 60);
}

void Regressions::recurringDetailsAndPastTime()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();
    const auto today = planner.today();
    QVERIFY(planner.saveTask(0, {{"title", "Exercise"}, {"notes", "First note"}, {"day", today},
                                 {"repeat", 1}, {"repeat_limit", 2}}));
    const auto root = findRow(planner.tasks(), "day", today).value("id").toInt();
    auto next = findRow(planner.tasks(), "previous", root);
    const auto nextId = next.value("id").toInt();
    QVERIFY(root > 0 && nextId > 0);
    QVERIFY(!next.value("hasNextOccurrence").toBool());
    QVERIFY(!planner.taskEditScopes(nextId).value("future").toBool());
    QVERIFY(planner.taskEditScopes(nextId).value("all").toBool());
    next.insert("notes", "Second note");
    QVERIFY(planner.saveTask(nextId, next));
    const auto past = planner.shiftDay(planner.weekStart(today), -1);
    QVERIFY(planner.saveTime(0, nextId, {}, past, "10:00", 15));
    QVERIFY(!planner.hasPastTime(root));
    QVERIFY(planner.hasPastTime(root, 1));
    auto first = findRow(planner.tasks(), "id", root);
    first.insert("title", "Renamed");
    first.insert("detail_scope", 1);
    QVERIFY(planner.saveTask(root, first));
    next = findRow(planner.tasks(), "id", nextId);
    QCOMPARE(next.value("title").toString(), QString("Renamed"));
    QCOMPARE(next.value("notes").toString(), QString("Second note"));
    QVERIFY(planner.updateTaskDetails(nextId, {{"goal", goal}}, 2));
    QCOMPARE(findRow(planner.tasks(), "id", root).value("goal").toInt(), goal);
    QVERIFY(planner.setDone(nextId, true));
    QCOMPARE(planner.loggedSessions(nextId).size(), 1);

    QVERIFY(planner.saveTask(0, {{"title", "Monthly"}, {"day", today}, {"repeat", 1}, {"repeat_unit", "month"}}));
    const auto monthly = findRow(planner.tasks(), "title", "Monthly").value("id").toInt();
    QVERIFY(planner.taskEditScopes(monthly).value("future").toBool());
    QVERIFY(planner.updateTaskDetails(monthly, {{"title", "Just today"}}));
    QCOMPARE(findRow(planner.tasks(), "previous", monthly).value("title").toString(), QString("Monthly"));
}

void Regressions::recurringTiming()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    QVariantMap meeting;
    {
        Planner legacy(path);
        const auto sunday = legacy.shiftDay(legacy.weekStart(legacy.today()), 6);
        QVERIFY(legacy.saveTask(0, {{"title", "Meeting"}, {"day", sunday}}));
        meeting = legacy.tasks().first().toMap();
    }
    // Simulate a schema-5 file: drop every column that arrived after v5, so the
    // upgrade ladder from version 5 runs its full ALTER path (issue #34 added two,
    // issue #35 phase 2 added color_tags.updated_at).
    QVERIFY(execute(path, "ALTER TABLE tasks DROP COLUMN repeat_schedule"));
    QVERIFY(execute(path, "ALTER TABLE tasks DROP COLUMN sort_key"));
    QVERIFY(execute(path, "ALTER TABLE tasks DROP COLUMN updated_at"));
    QVERIFY(execute(path, "ALTER TABLE goals DROP COLUMN updated_at"));
    QVERIFY(execute(path, "ALTER TABLE sessions DROP COLUMN updated_at"));
    QVERIFY(execute(path, "ALTER TABLE color_tags DROP COLUMN updated_at"));
    QVERIFY(execute(path, "PRAGMA user_version=5"));
    Planner planner(path);
    QVERIFY(planner.ready());
    const auto id = meeting.value("id");
    meeting = findRow(planner.tasks(), "id", id);

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx4(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx4);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    window->resize(1000, 660);
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *editor = qmlContext(window)->objectForName("taskEditor");
    QVERIFY(editor);
    QVERIFY(QMetaObject::invokeMethod(editor, "showTask", QVariant(meeting), QVariant(""), QVariant()));
    QVERIFY(QMetaObject::invokeMethod(editor, "openRepeat"));
    const auto item = [window](const char *property, const QString &value) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) { return item->property(property) == value; });
    };
    QTRY_VERIFY(item("currentText", "day"));
    QVERIFY(item("currentText", "day")->setProperty("currentIndex", 1));
    const auto button = [window](const QString &text) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) { return item->property("text") == text; });
    };
    QTRY_VERIFY(button("Mon"));
    for (const auto *day : {"Mon", "Tue", "Wed", "Thu", "Fri"}) {
        auto *weekday = button(day);
        QVERIFY(weekday);
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(weekday));
    }
    auto *defaults = item("label", "Default");
    QVERIFY(defaults);
    QVERIFY(defaults->setProperty("clock", "9:00"));
    QVERIFY(defaults->setProperty("minutes", "45"));
    auto *custom = button("Customize weekdays");
    QVERIFY(custom);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(custom));
    auto *mondayTiming = item("label", "Mon");
    QVERIFY(mondayTiming && mondayTiming->isVisible());
    QVERIFY(mondayTiming->setProperty("clock", "10:00"));
    auto *save = button("Save");
    QVERIFY(save && save->isEnabled());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(save));

    const auto monday = planner.shiftDay(meeting.value("day").toString(), 1);
    const auto tuesday = planner.shiftDay(monday, 1);
    const auto wednesday = planner.shiftDay(monday, 2);
    const auto taskOn = [&](const QString &day) { return findRow(planner.tasks(), "day", day); };
    QTRY_COMPARE(taskOn(monday).value("id"), id);
    QCOMPARE(taskOn(monday).value("clock").toString(), QString("10:00"));
    QCOMPARE(taskOn(tuesday).value("clock").toString(), QString("09:00"));
    QCOMPARE(taskOn(tuesday).value("estimate").toInt(), 45);
    QVERIFY(taskOn(planner.shiftDay(monday, 5)).isEmpty());

    auto next = taskOn(tuesday);
    const auto nextId = next.value("id");
    next.insert("notes", "Keep this note");
    next.remove("repeat_schedule");
    QVERIFY(planner.saveTask(nextId.toInt(), next));
    const auto done = taskOn(wednesday);
    QVERIFY(planner.setDone(done.value("id").toInt(), true));
    auto rule = taskOn(monday);
    rule.insert("repeat_schedule", R"({"0":{"clock":"08:30","estimate":30},"1":{"clock":"10:00","estimate":45}})");
    QVERIFY(planner.saveTask(id.toInt(), rule));
    QCOMPARE(taskOn(tuesday).value("id"), nextId);
    QCOMPARE(taskOn(tuesday).value("notes").toString(), QString("Keep this note"));
    QCOMPARE(taskOn(tuesday).value("clock").toString(), QString("08:30"));
    QCOMPARE(findRow(planner.tasks(), "id", done.value("id")).value("estimate").toInt(), 45);
    QVERIFY(planner.scheduleRepeats(planner.shiftDay(monday, 28)));
    QCOMPARE(taskOn(planner.shiftDay(monday, 21)).value("clock").toString(), QString("10:00"));
    QCOMPARE(taskOn(planner.shiftDay(monday, 22)).value("estimate").toInt(), 30);
}

void Regressions::pinAfterDeletingOccurrence()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Recurring"}, {"day", planner.today()}, {"repeat", 1},
                                 {"repeat_unit", "month"}}));
    const auto root = planner.tasks().first().toMap().value("id").toInt();
    QVERIFY(planner.removeTask(root));
    QVERIFY(planner.setRepeatPin(root, 1));
    QVERIFY(planner.scheduleRepeats(planner.shiftDay(planner.today(), 45)));
    QCOMPARE(findRow(planner.tasks(), "previous", root).value("repeat_pin").toInt(), 1);
    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "previous", root).value("repeat_pin").toInt(), 0);
}

void Regressions::staleTimer()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "First"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Second"}, {"day", planner.today()}}));
    const auto first = findRow(planner.tasks(), "title", "First").value("id").toInt();
    const auto second = findRow(planner.tasks(), "title", "Second").value("id").toInt();
    QVERIFY(planner.startFocus(first));
    const auto old = planner.active().value("sessionId").toInt();
    QVERIFY(planner.startFocus(second));
    QVERIFY(!planner.stopCurrentFocus(old));
    QCOMPARE(planner.active().value("task").toInt(), second);
    QVERIFY(planner.stopCurrentFocus(planner.active().value("sessionId").toInt()));
    QCOMPARE(planner.loggedSessions(second).size(), 1);
}

void Regressions::preferences()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("preferences.ini");
    QFile previous(path);
    QVERIFY(previous.open(QIODevice::WriteOnly));
    previous.write("[Planner]\nlanguage=de\naddFirst=false\n");
    previous.close();
    const DevicePreferences preferences(path);
    QCOMPARE(preferences.value("language", "en").toString(), QString("de"));
    QCOMPARE(preferences.value("addFirst", true).toBool(), false);
    QVERIFY(preferences.save("addFirst", true));
    const DevicePreferences restarted(path);
    QCOMPARE(restarted.value("addFirst", false).toBool(), true);
    const DevicePreferences unavailable(path + "/preferences.ini");
    QVERIFY(!unavailable.save("language", "en"));
    QCOMPARE(restarted.value("language", "en").toString(), QString("de"));
}

void Regressions::desktopFlows()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap();
    QVERIFY(planner.saveTask(0, {{"title", "Goal task"}, {"day", planner.today()}, {"goal", goal.value("id")}}));
    QVERIFY(planner.saveTask(0, {{"title", "Unassigned"}, {"day", planner.today()}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    auto *localizer = new Localizer(&engine);
    engine.rootContext()->setContextProperty("localizer", localizer);
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx5(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx5);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));
    QVERIFY(window->setProperty("visibleGoals", QVariantList{goal.value("id")}));
    QCOMPARE(window->property("shownTasks").value<QJSValue>().toVariant().toList().size(), 1);
    QVERIFY(window->setProperty("visibleGoals", QVariantList{}));
    QVERIFY(QMetaObject::invokeMethod(window, "setTaskInsertion", QVariant(true)));
    QVERIFY(window->property("addFirst").toBool());
    QVERIFY(preferences.value("addFirst", false).toBool());
    QCOMPARE(planner.lastIconGrapheme(QString::fromUtf8("⭐👩‍🚀")), QString::fromUtf8("👩‍🚀"));

    const auto task = findRow(planner.tasks(), "title", "Goal task");
    const auto taskCard = [window](const QVariant &id) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            if (!QByteArrayView(item->metaObject()->className()).startsWith("TaskCard_"))
                return false;
            const auto value = item->property("task");
            const auto row = value.metaType() == QMetaType::fromType<QJSValue>()
                ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
            return row.value("id") == id
                && QRect(QPoint(), window->size()).contains(centerOf(item));
        });
    };
    auto *card = taskCard(task.value("id"));
    QVERIFY(card);
    auto *capture = window->property("goalCaptureField").value<QObject *>();
    auto *field = qobject_cast<QQuickItem *>(capture);
    QVERIFY(field);
    field->forceActiveFocus();
    QTest::mouseMove(window, centerOf(card));
    QTRY_COMPARE(window->property("hoveredTask").toInt(), task.value("id").toInt());
    typeText(window, "hpcx");
    QCOMPARE(field->property("text").toString(), QString("hpcx"));
    QCOMPARE(window->property("page").toString(), QString("home"));
    QCOMPARE(planner.tasks().size(), 2);

    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("plan")));
    QTRY_VERIFY(taskCard(task.value("id")));
    const auto unassigned = findRow(planner.tasks(), "title", "Unassigned").value("id");
    QTRY_VERIFY(taskCard(unassigned));
    QVERIFY(window->setProperty("visibleGoals", QVariantList{goal.value("id")}));
    QTRY_VERIFY(!taskCard(unassigned));
    QVERIFY(window->setProperty("visibleGoals", QVariantList{}));
    auto *column = taskCard(task.value("id"))->parentItem();
    while (column && column->property("day").toString() != planner.today())
        column = column->parentItem();
    QVERIFY(column);
    const auto isCapture = [](QQuickItem *item) { return item->property("placeholderText").toString() == "Add a task…"; };
    auto *planCapture = visibleItem(column, isCapture);
    QVERIFY(planCapture);
    planCapture->forceActiveFocus();
    QTest::mouseMove(window, centerOf(taskCard(task.value("id"))));
    QTRY_COMPARE(window->property("hoveredTask").toInt(), task.value("id").toInt());
    typeText(window, "hpcx");
    QCOMPARE(planCapture->property("text").toString(), QString("hpcx"));
    QCOMPARE(window->property("page").toString(), QString("plan"));

    const auto previousWeek = planner.shiftDay(planner.weekStart(planner.today()), -1);
    QVERIFY(planner.saveTime(0, unassigned.toInt(), {}, previousWeek, "10:00", 15));
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("home")));
    QTRY_VERIFY(taskCard(unassigned));
    const auto hoverUnassigned = [&] {
        const auto center = centerOf(taskCard(unassigned));
        QTest::mouseMove(window, center + QPoint(1, 0));
        QTest::mouseMove(window, center);
        return window->property("hoveredTask").toInt();
    };
    QTRY_COMPARE(hoverUnassigned(), unassigned.toInt());
    QVERIFY(window->property("hoverKeys").toBool());
    QTest::keyClick(window, Qt::Key_Backspace, Qt::ControlModifier);
    const auto button = [window](const QString &text) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) { return item->property("text") == text; });
    };
    QTRY_VERIFY(button("Complete task"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("Complete task")));
    QTRY_VERIFY(findRow(planner.tasks(), "id", unassigned).value("done").toBool());
    QCOMPARE(planner.loggedSessions(unassigned.toInt()).size(), 1);

    auto *taskEditor = qmlContext(window)->objectForName("taskEditor");
    QVERIFY(taskEditor);
    QVERIFY(QMetaObject::invokeMethod(taskEditor, "showTask", QVariant(task), QVariant(""), QVariant()));
    const auto isNotes = [](QQuickItem *item) { return item->property("placeholderText").toString() == "Notes"; };
    QTRY_VERIFY(visibleItem(window->contentItem(), isNotes));
    auto *body = visibleItem(window->contentItem(), isNotes);
    body->forceActiveFocus();
    typeText(window, "kept");
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!taskEditor->property("visible").toBool());
    QVERIFY(findRow(planner.tasks(), "id", task.value("id")).value("notes").toString().contains("kept"));

    auto *goalEditor = qmlContext(window)->objectForName("goalEditor");
    QVERIFY(goalEditor);
    QVERIFY(QMetaObject::invokeMethod(goalEditor, "edit", QVariant(goal)));
    QTRY_VERIFY(visibleItem(window->contentItem(), isNotes));
    visibleItem(window->contentItem(), isNotes)->forceActiveFocus();
    typeText(window, "kept");
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!goalEditor->property("visible").toBool());
    QVERIFY(planner.goals().first().toMap().value("notes").toString().contains("kept"));

    QVERIFY(planner.saveTask(0, {{"title", "Recurring"}, {"day", planner.today()}, {"repeat", 1}, {"repeat_limit", 2}}));
    const auto root = findRow(planner.tasks(), "title", "Recurring");
    const auto last = findRow(planner.tasks(), "previous", root.value("id"));
    QVERIFY(QMetaObject::invokeMethod(taskEditor, "showTask", QVariant(last), QVariant(""), QVariant()));
    QTRY_VERIFY(taskEditor->property("opened").toBool());
    QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
    typeText(window, "renamed");
    const auto isCloseButton = [](QQuickItem *item) { return item->property("iconName").toString() == "close"; };
    auto *closeButton = visibleItem(window->contentItem(), isCloseButton);
    QVERIFY(closeButton);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(closeButton));
    QTRY_VERIFY(button("This occurrence"));
    QVERIFY(!button("This and future occurrences")->isEnabled());
    QVERIFY(button("All occurrences")->isEnabled());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("This occurrence")));
    QTRY_COMPARE(findRow(planner.tasks(), "id", last.value("id")).value("title").toString(), QString("renamed"));
    QCOMPARE(findRow(planner.tasks(), "id", root.value("id")).value("title").toString(), QString("Recurring"));
    QTRY_VERIFY(!taskEditor->property("visible").toBool());

    for (int index = 0; index < 8; ++index) {
        const auto title = QString("Completion %1").arg(index);
        QVERIFY(planner.saveTask(0, {{"title", title}, {"day", planner.today()}}));
        QVERIFY(planner.setDone(findRow(planner.tasks(), "title", title).value("id").toInt(), true));
    }
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("calendar")));
    QVERIFY(planner.taskCompletions(planner.weekStart(planner.today()), 7).size() >= 8);
    const auto marker = [window] {
        return visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("expandable").toBool() && item->property("text").toString().startsWith("+");
        });
    };
    QTRY_VERIFY(marker());
    const auto openedLists = [window] {
        int count = 0;
        const auto objects = window->findChildren<QObject *>();
        for (auto *object : objects)
            if (object->property("title").toString() == "Completed tasks" && object->property("opened").toBool())
                ++count;
        return count;
    };
    // Keyboard first; under heavy machine load the synthetic key can lose its race
    // against page settling, so retry while no list has opened yet.
    for (int attempt = 0; openedLists() == 0 && attempt < 12; ++attempt) {
        if (auto *badge = marker()) {
            badge->forceActiveFocus();
            if (attempt < 4) {
                QTest::keyClick(window, Qt::Key_Space);
            } else {
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
                QCoreApplication::sendEvent(badge, &press);
                QKeyEvent release(QEvent::KeyRelease, Qt::Key_Space, Qt::NoModifier);
                QCoreApplication::sendEvent(badge, &release);
            }
        }
        QTest::qWait(50);
    }
    QTRY_VERIFY(button("Completed tasks"));
    QVERIFY(visibleItem(window->contentItem(), [](QQuickItem *item) {
        return item->property("text").toString().startsWith("Completion ");
    }));
    for (int attempt = 0; openedLists() > 0 && attempt < 12; ++attempt) {
        QTest::keyClick(window, Qt::Key_Escape);
        QTest::qWait(50);
    }
    if (openedLists() > 0)
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("Close")));
    QTRY_VERIFY(!button("Completed tasks"));

    QVERIFY(planner.setDone(task.value("id").toInt(), true));
    QVERIFY(planner.setDone(root.value("id").toInt(), true));
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("focus")));
    QTRY_VERIFY(button("All caught up"));
    auto *focusCard = qobject_cast<QQuickItem *>(qmlContext(window)->objectForName("focusCard"));
    QVERIFY(focusCard);
    QTRY_VERIFY((centerOf(focusCard) - QPoint(window->width() / 2, window->height() / 2)).manhattanLength() <= 2);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("Back home")));
    QTRY_COMPARE(window->property("page").toString(), QString("home"));
}

void Regressions::focusTimer()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Write release notes"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Next task"}, {"day", planner.today()}}));
    const auto task = findRow(planner.tasks(), "title", "Write release notes").value("id");
    QVERIFY(planner.startFocus(task.toInt()));
    const auto session = planner.active().value("sessionId");
    QVERIFY(execute(path, "UPDATE sessions SET started=started-65 WHERE ended IS NULL"));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx6(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx6);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    auto *timer = window->findChild<QQuickWindow *>("focusTimer");
    QVERIFY(timer);
    QVERIFY(!timer->transientParent());

    const auto click = [](QQuickWindow *surface, const char *name) {
        auto *item = surface->findChild<QQuickItem *>(name);
        QVERIFY(item && item->isVisible() && item->isEnabled());
        QTest::mouseClick(surface, Qt::LeftButton, Qt::NoModifier, centerOf(item));
    };
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("focus")));
    click(window, "compactFocus");
    QTRY_VERIFY(timer->isVisible());
    QVERIFY(!window->isVisible());
    QCOMPARE(planner.active().value("sessionId"), session);
    QVERIFY(timer->property("elapsed").toString().startsWith("1:"));

    auto *drag = timer->findChild<QObject *>("timerDrag");
    QVERIFY(drag);
    const QPoint grip(24, timer->height() / 2);
    QTest::mousePress(timer, Qt::LeftButton, Qt::NoModifier, grip);
    QVERIFY(!drag->property("active").toBool());
    QTest::mouseMove(timer, grip + QPoint(40, 0));
    QTRY_VERIFY(drag->property("active").toBool());
    QTest::mouseRelease(timer, Qt::LeftButton, Qt::NoModifier, grip + QPoint(40, 0));
    QVERIFY(!drag->property("active").toBool());

    auto *title = timer->findChild<QQuickItem *>("timerTaskTitle");
    QVERIFY(title);
    QCOMPARE(title->property("text").toString(), QString("Write release notes"));
    QCOMPARE(title->property("color").value<QColor>(), QColor("#f4f4f5"));
    QVERIFY(QMetaObject::invokeMethod(window, "toggleTheme"));
    QTRY_COMPARE(title->property("color").value<QColor>(), QColor("#1b1715"));

    click(timer, "timerPauseResume");
    QTRY_VERIFY(planner.active().isEmpty());
    QCOMPARE(planner.focusTask(), task.toInt());
    QVERIFY(timer->property("elapsed").toString().startsWith("1:"));
    click(timer, "timerPauseResume");
    QTRY_COMPARE(planner.active().value("task"), task);
    const auto resumedSession = planner.active().value("sessionId");
    QVERIFY(resumedSession != session);

    click(timer, "timerRestore");
    QTRY_VERIFY(window->isVisible());
    QVERIFY(!timer->isVisible());
    QCOMPARE(window->property("page").toString(), QString("focus"));
    QCOMPARE(planner.active().value("sessionId"), resumedSession);

    QVERIFY(QTest::qWaitForWindowActive(window));
    QTest::keyClick(window, Qt::Key_K, Qt::ControlModifier);
    const auto commandField = [window] {
        return visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->hasActiveFocus() && item->property("placeholderText").toString() == "Type a command or search…";
        });
    };
    QTRY_VERIFY(commandField());
    typeText(window, "show focus timer");
    QCOMPARE(commandField()->property("text").toString(), QString("show focus timer"));
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(timer->isVisible());
    click(timer, "timerPauseResume");
    QTRY_VERIFY(planner.active().isEmpty());
    click(timer, "timerComplete");
    QTRY_VERIFY(findRow(planner.tasks(), "id", task).value("done").toBool());
    QVERIFY(!findRow(planner.tasks(), "title", "Next task").value("done").toBool());
    QCOMPARE(title->property("text").toString(), QString("No active timer"));
    QVERIFY(timer->isVisible());
    timer->close();
    QTRY_VERIFY(window->isVisible());
    QVERIFY(!timer->isVisible());
}

void Regressions::backupSection()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    auto *localizer = new Localizer(&engine);
    engine.rootContext()->setContextProperty("localizer", localizer);
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx7(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx7);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("settings")));

    const auto button = [window](const QString &text) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            return item->property("text").toString() == text && item->isEnabled();
        });
    };
    const auto startingWith = [window](const QString &prefix) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            return item->property("text").toString().startsWith(prefix);
        });
    };
    QTRY_VERIFY([window] {
        return visibleItem(window->contentItem(), [window](QQuickItem *item) {
            return item->property("text").toString() == "Data backup";
        });
    }()); // the new settings section (criterion 6)
    QVERIFY(button("Create backup now"));
    QVERIFY(button("Manage backups…"));
    QVERIFY(button("Open folder"));

    QTRY_COMPARE_WITH_TIMEOUT(planner.backups().size(), 1, 5000); // startup automatic backup
    QTRY_VERIFY(startingWith("Last backup:"));

    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("Create backup now")));
    QTRY_COMPARE_WITH_TIMEOUT(planner.backups().size(), 2, 5000); // manual copy added

    // Item-view delegates can be QObject-parentless while still rendered, so
    // count through the visual tree (like visibleItem does), not findChildren.
    const auto restoreButtons = [window] {
        auto *dialog = window->findChild<QObject *>("backupManageDialog");
        auto *content = dialog ? dialog->property("contentItem").value<QQuickItem *>() : nullptr;
        if (!content)
            return 0;
        int count = 0;
        std::function<void(QQuickItem *)> visit = [&](QQuickItem *item) {
            if (!item->isVisible())
                return;
            if (QByteArrayView(item->metaObject()->className()).startsWith("PlannerButton_")
                && item->property("text").toString() == "Restore")
                ++count;
            for (auto *child : item->childItems())
                visit(child);
        };
        visit(content);
        return count;
    };
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("Manage backups…")));
    QObject *manage = nullptr; // dialogs live in the overlay, not under contentItem
    QTRY_VERIFY_WITH_TIMEOUT(manage = window->findChild<QObject *>("backupManageDialog"), 5000);
    QTRY_VERIFY(manage->property("visible").toBool());
    const auto inDialog = [window](const QString &dialogName) {
        return [window, dialogName](const QString &text) -> QQuickItem * {
            auto *dialog = window->findChild<QObject *>(dialogName);
            if (!dialog || !dialog->property("visible").toBool())
                return nullptr;
            auto *content = dialog->property("contentItem").value<QQuickItem *>();
            return content ? visibleItem(content, [&](QQuickItem *item) {
                return item->property("text").toString() == text && item->isEnabled(); }) : nullptr;
        };
    };
    QTRY_COMPARE(restoreButtons(), 2);

    // Criterion 4: restoring needs an explicit confirmation naming the loss.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(inDialog("backupManageDialog")("Restore")));
    QObject *confirm = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT(confirm = window->findChild<QObject *>("backupRestoreConfirm"), 5000);
    QTRY_VERIFY(confirm->property("visible").toBool());
    QVERIFY(confirm->property("lostWarning").toString().contains("will be lost"));
    const int tasksBefore = planner.tasks().size();
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(inDialog("backupRestoreConfirm")("Cancel")));
    QTRY_VERIFY(!confirm->property("visible").toBool());
    QCOMPARE(planner.tasks().size(), tasksBefore); // cancelling restored nothing

    if (auto *close = inDialog("backupManageDialog")("Close"))
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(close));
    else
        QVERIFY(QMetaObject::invokeMethod(manage, "close"));
    QTRY_VERIFY(!manage->property("visible").toBool()); // wait out the modal exit transition

    // Criterion 6: a failing backup shows a banner instead of dying silently.
    const auto backupsDir = directory.path() + "/backups";
    QVERIFY(QFile::setPermissions(backupsDir, QFileDevice::ReadOwner | QFileDevice::ExeOwner));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("Create backup now")));
    QTRY_VERIFY(startingWith("Backup failed:"));
    QVERIFY(QFile::setPermissions(backupsDir,
        QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(button("Create backup now")));
    QTRY_VERIFY(!startingWith("Backup failed:"));
    QTRY_COMPARE_WITH_TIMEOUT(planner.backups().size(), 3, 5000);
}

// Criterion 4: a successful restore drives the existing restart path — the
// window property main.cpp checks must flip and the window must close.
void Regressions::restartAfterRestore()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Alpha"}, {"day", planner.today()}}));
    QSignalSpy backup(&planner, &Planner::backupFinished);
    planner.backupNow();
    QTRY_COMPARE_WITH_TIMEOUT(backup.count(), 1, 5000);
    QVERIFY(backup.at(0).at(0).toBool());
    const auto id = planner.backups().first().toMap().value("id").toString();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncCtx8(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx8);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));

    QVERIFY(planner.restoreBackup(id));
    QTRY_VERIFY(window->property("restartingForUpdate").toBool());
    QTRY_VERIFY(!window->isVisible());
}

// Concept: after the restart the app explains what happened, once.
void Regressions::restoredNoticeAfterRestart()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    {
        Planner planner(path);
        QVERIFY(planner.ready());
        QVERIFY(planner.saveTask(0, {{"title", "Alpha"}, {"day", planner.today()}}));
        QSignalSpy backup(&planner, &Planner::backupFinished);
        planner.backupNow();
        QTRY_COMPARE_WITH_TIMEOUT(backup.count(), 1, 5000);
        const auto id = planner.backups().first().toMap().value("id").toString();
        QVERIFY(planner.restoreBackup(id)); // no window yet: restart request unused
    }
    Planner restarted(path);
    QVERIFY(restarted.ready());

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &restarted);
    SyncEngine syncCtx9(&restarted); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncCtx9);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));

    const auto startingWith = [window](const QString &prefix) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            return item->property("text").toString().startsWith(prefix);
        });
    };
    QTRY_VERIFY(startingWith("Restored from")); // banner names the snapshot
    auto *dismiss = [window] {
        return visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("text").toString() == "Dismiss";
        });
    }();
    QVERIFY(dismiss);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(dismiss));
    QTRY_VERIFY(!startingWith("Restored from"));

    // and the notice is really one-shot: another launch shows nothing
    Planner secondLaunch(path);
    QVERIFY(secondLaunch.ready());
    QVERIFY(secondLaunch.takeRestoreNotice().isEmpty());
}

void Regressions::quickCaptureUndo()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    // A captured task carries the title only: no day, no goal.
    QVERIFY(planner.saveTask(0, {{"title", "Call the plumber"}, {"undo", true}}));
    QCOMPARE(planner.tasks().size(), 1);
    const auto task = planner.tasks().first().toMap();
    QCOMPARE(task.value("title").toString(), QString("Call the plumber"));
    QVERIFY(task.value("day").isNull());
    QVERIFY(task.value("goal").isNull());

    // The capture lands in the existing undo log, and undo removes it without a trace.
    QVERIFY(planner.canUndo());
    QCOMPARE(planner.undoLabel(), QString("Task added"));
    QVERIFY(planner.undo());
    QVERIFY(planner.tasks().isEmpty());
    QVERIFY(!planner.canUndo());

    // The full editor path (no undo flag) keeps its old behaviour.
    QVERIFY(planner.saveTask(0, {{"title", "From the editor"}}));
    QVERIFY(!planner.canUndo());
}

void Regressions::quickCaptureWhitespaceRejected()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    // Whitespace-only titles never create a task, not even through quick capture.
    QVERIFY(!planner.saveTask(0, {{"title", "  \t  "}, {"undo", true}}));
    QVERIFY(planner.tasks().isEmpty());
    QVERIFY(!planner.canUndo());

    // Surrounding whitespace is trimmed off the stored title.
    QVERIFY(planner.saveTask(0, {{"title", "  Ship the docs  "}, {"undo", true}}));
    QCOMPARE(planner.tasks().first().toMap().value("title").toString(), QString("Ship the docs"));
}

void Regressions::quickCaptureInsertsOnTop()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "One"}, {"undo", true}}));
    QVERIFY(planner.saveTask(0, {{"title", "Two"}, {"first", true}, {"undo", true}}));
    QVERIFY(planner.saveTask(0, {{"title", "Three"}, {"first", true}, {"undo", true}}));

    const auto titles = [&planner] {
        QStringList list;
        for (const auto &entry : planner.tasks())
            list << entry.toMap().value("title").toString();
        return list;
    };
    QCOMPARE(titles(), (QStringList{"Three", "Two", "One"}));

    // Undoing the newest capture leaves the earlier ones untouched.
    QVERIFY(planner.undo());
    QCOMPARE(titles(), (QStringList{"Two", "One"}));
}

void Regressions::inboxBadgeCountsUndated()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Undated one"}}));
    QVERIFY(planner.saveTask(0, {{"title", "Undated two"}}));
    QVERIFY(planner.saveTask(0, {{"title", "Scheduled today"}, {"day", planner.today()}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);

    // Inbox sits directly after Home and is renamed from "Unscheduled".
    QCOMPARE(window->property("page").toString(), QString("home"));
    const auto menu = window->property("menu").toList();
    QVERIFY(menu.size() >= 2);
    QCOMPARE(menu.at(0).toMap().value("page").toString(), QString("home"));
    QCOMPARE(menu.at(1).toMap().value("page").toString(), QString("backlog"));
    QCOMPARE(menu.at(1).toMap().value("label").toString(), QString("Inbox"));

    // The badge counts exactly the undated tasks.
    QCOMPARE(window->property("inboxCount").toInt(), 2);
    QCOMPARE(window->property("inboxBadgeText").toString(), QString("2"));

    // …and stops at "99+" instead of widening the nav item. One bulk statement keeps this
    // fast; the rows are undated by construction (day stays NULL).
    QStringList rows;
    for (int i = 0; i < 103; ++i)
        rows << QStringLiteral("('Extra %1','',0,0,0,%2)").arg(i).arg(i + 1);
    const auto statement = QStringLiteral(
        "INSERT INTO tasks (title,notes,estimate,priority,repeat,rank) VALUES ") + rows.join(QLatin1Char(','));
    bool seeded = false;
    for (int attempt = 0; attempt < 5 && !seeded; ++attempt) {
        seeded = execute(path, statement);
        if (!seeded)
            QTest::qWait(60); // the planner connection may still be finishing its own write
    }
    QVERIFY(seeded);
    planner.refresh();
    QCOMPARE(window->property("inboxCount").toInt(), 105);
    QCOMPARE(window->property("inboxBadgeText").toString(), QString("99+"));
}

// The count pill must read as a circle with one optically centred digit and clear space to
// the label (owner report): width == height for single digits, no crowding of the label, and
// the number inside with even side margins. Optical vertical nudging is deliberately not
// asserted here — it is judged from screenshots.
void Regressions::navBadgeRoundCentredAndSpaced()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Undated one"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QCOMPARE(window->property("inboxBadgeText").toString(), QString("1"));

    QList<QQuickItem *> visibleBadges;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (item->objectName() == QLatin1String("inboxBadge") && item->isVisible())
            visibleBadges.append(item);
        for (auto *child : item->childItems())
            walk(child);
    };
    walk(window->contentItem());
    QCOMPARE(visibleBadges.size(), 1);
    auto *badge = visibleBadges.first();

    // A single digit gets a true circle.
    QVERIFY2(qFuzzyCompare(badge->width(), badge->height()),
             qPrintable(QStringLiteral("pill is %1x%2, not round").arg(badge->width()).arg(badge->height())));

    auto *text = badge->childItems().value(0);
    QVERIFY(text && text->inherits("QQuickText"));

    // The number sits inside the pill with even margins left and right.
    const QPointF bp = badge->mapToScene(QPointF(0, 0));
    const QPointF tp = text->mapToScene(QPointF(0, 0));
    const qreal leftMargin = tp.x() - bp.x();
    const qreal rightMargin = bp.x() + badge->width() - (tp.x() + text->width());
    QVERIFY2(leftMargin >= 3.0 && rightMargin >= 3.0 && qAbs(leftMargin - rightMargin) <= 1.5,
             qPrintable(QStringLiteral("number margins l=%1 r=%2").arg(leftMargin).arg(rightMargin)));

    // The label keeps clear space: the badge is never crammed against the tab text.
    auto *button = badge->parentItem();
    QVERIFY(button);
    QQuickItem *caption = nullptr;
    std::function<void(QQuickItem *)> findCaption = [&](QQuickItem *item) {
        if (caption || item == badge)
            return;
        if (item->inherits("QQuickText") && item != text) {
            const QString t = item->property("text").toString();
            if (!t.isEmpty() && item->isVisible()) {
                caption = item;
                return;
            }
        }
        for (auto *child : item->childItems())
            findCaption(child);
    };
    findCaption(button);
    QVERIFY(caption);
    const qreal gap = bp.x() - (caption->mapToScene(QPointF(caption->width(), 0)).x());
    QVERIFY2(gap >= 4.0, qPrintable(QStringLiteral("label-to-pill gap %1 px").arg(gap)));
}

// Issue #51: scrolled Home content (the QuickCapture dashed box and the insertion pills)
// bled into the band under the nav bar and stayed there. A stepped programmatic scroll —
// the same render sequence a wheel scroll produces — must leave every pixel above the
// viewport top identical to the resting image: the opaque bar owns that band, and nothing
// may repaint it with scrolled content or leave stale copies of it behind.
void Regressions::homeScrollingKeepsContentBehindNavBar()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    const QString today = planner.today();
    QVERIFY(planner.saveGoal(0, "Ship release", "Product work", "#3b82f6", ""));
    QVERIFY(planner.saveGoal(0, "Exercise", "Health", "#22c55e", ""));
    const int goalWork = planner.goals().at(0).toMap().value("id").toInt();
    // Enough Home content that the viewport top is well below the content start.
    for (int i = 0; i < 9; ++i)
        QVERIFY(planner.saveTask(0, {{"title", QStringLiteral("Task %1").arg(i)},
                                     {"day", today},
                                     {"goal", i % 2 ? goalWork : 0}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    window->resize(560, 530);   // narrow: compact nav bar, the reported layout
    QTest::qWait(400);

    // The outer page scroller: a visible Flickable with no Flickable ancestor.
    QList<QQuickItem *> flicks;
    std::function<void(QQuickItem *)> walkFlicks = [&](QQuickItem *item) {
        if (item->isVisible() && item->inherits("QQuickFlickable"))
            flicks.append(item);
        for (auto *child : item->childItems())
            walkFlicks(child);
    };
    walkFlicks(window->contentItem());
    QQuickItem *page = nullptr;
    for (auto *f : std::as_const(flicks)) {
        bool nested = false;
        for (auto *p = f->parentItem(); p; p = p->parentItem())
            if (p->inherits("QQuickFlickable"))
                nested = true;
        if (!nested && (!page || f->height() > page->height()))
            page = f;
    }
    QVERIFY2(page, "no outer page Flickable found");
    const qreal viewportTop = page->mapToScene(QPointF(0, 0)).y();
    QVERIFY2(viewportTop > 40.0, qPrintable(QStringLiteral("viewport top %1 — nav band missing").arg(viewportTop)));
    QVERIFY2(page->property("contentHeight").toReal() > page->height() + 300.0,
             qPrintable(QStringLiteral("content %1 not scrollable past the bar")
                            .arg(page->property("contentHeight").toReal())));

    const QImage rest = window->grabWindow();
    auto bandChanged = [&](const QImage &image) {
        int changed = 0;
        for (int y = 0; y < static_cast<int>(viewportTop) && y < image.height(); ++y) {
            const QRgb *a = reinterpret_cast<const QRgb *>(rest.constScanLine(y));
            const QRgb *b = reinterpret_cast<const QRgb *>(image.constScanLine(y));
            for (int x = 0; x < image.width(); ++x)
                if (a[x] != b[x])
                    ++changed;
        }
        return changed;
    };

    // Step the scroll like a wheel does: small jumps, one render pass each.
    int worstStep = 0;
    for (int step = 1; step <= 8; ++step) {
        page->setProperty("contentY", 240.0 * step / 8.0);
        QTest::qWait(60);
        const QImage frame = window->grabWindow();
        const int changed = bandChanged(frame);
        worstStep = qMax(worstStep, changed);
    }
    QCOMPARE(page->property("contentY").toReal(), 240.0);
    QVERIFY2(worstStep == 0,
             qPrintable(QStringLiteral("%1 pixels of scrolled content painted above the viewport top")
                            .arg(worstStep)));
}

void Regressions::inboxTriage()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Undated one"}}));
    QVERIFY(planner.saveTask(0, {{"title", "Undated two"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QCOMPARE(window->property("inboxCount").toInt(), 2);

    // Triage "today" sets today's date; the task leaves the inbox. The day is taken
    // from planner.today at click time, so a late-night click gets the right day.
    const auto first = findRow(planner.tasks(), "title", "Undated one").value("id").toInt();
    QVariant moved;
    QVERIFY(QMetaObject::invokeMethod(window, "triageTask", Q_RETURN_ARG(QVariant, moved),
                                      Q_ARG(QVariant, first), Q_ARG(QVariant, 0)));
    QVERIFY(moved.toBool());
    QCOMPARE(findRow(planner.tasks(), "id", first).value("day").toString(), planner.today());
    QCOMPARE(window->property("inboxCount").toInt(), 1);

    // Triage "tomorrow" sets the day after today — month and year boundaries included.
    const auto second = findRow(planner.tasks(), "title", "Undated two").value("id").toInt();
    moved = {};
    QVERIFY(QMetaObject::invokeMethod(window, "triageTask", Q_RETURN_ARG(QVariant, moved),
                                      Q_ARG(QVariant, second), Q_ARG(QVariant, 1)));
    QVERIFY(moved.toBool());
    QCOMPARE(findRow(planner.tasks(), "id", second).value("day").toString(),
             planner.shiftDay(planner.today(), 1));
    QCOMPARE(window->property("inboxCount").toInt(), 0);
    QCOMPARE(window->property("inboxBadgeText").toString(), QString(""));

    // Triage rides the existing undo log ("Moved to …"), so it can be undone.
    QVERIFY(planner.canUndo());
}

void Regressions::inboxCaptureFlow()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);

    // Opening the Inbox puts the cursor in the capture field.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *capture = qmlContext(window)->objectForName("inboxCapture");
    QVERIFY(capture);
    auto *field = capture->property("field").value<QQuickItem *>();
    QVERIFY(field);
    QTRY_VERIFY(window->activeFocusItem() == field);

    // Empty or whitespace-only Enter creates nothing.
    const int before = planner.tasks().size();
    QTest::keyClick(window, Qt::Key_Return);
    field->setProperty("text", QStringLiteral("   "));
    QTest::keyClick(window, Qt::Key_Return);
    QCOMPARE(planner.tasks().size(), before);

    // Enter captures a title-only task; it lands on top and the field stays open.
    field->setProperty("text", QStringLiteral("Buy milk"));
    QTest::keyClick(window, Qt::Key_Return);
    const auto captured = findRow(planner.tasks(), "title", "Buy milk");
    QVERIFY(!captured.isEmpty());
    QVERIFY(captured.value("day").isNull());
    QVERIFY(captured.value("goal").isNull());
    QCOMPARE(planner.tasks().first().toMap().value("title").toString(), QString("Buy milk"));
    QCOMPARE(field->property("text").toString(), QString(""));

    // The feedback toast offers "Undo", and one click removes the task without a trace.
    auto *toast = qmlContext(window)->objectForName("undoToast");
    QVERIFY(toast);
    QTRY_VERIFY(toast->property("visible").toBool());
    auto *undoButton = window->findChild<QQuickItem *>("undoToastButton");
    QVERIFY(undoButton);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(undoButton));
    QTRY_VERIFY(findRow(planner.tasks(), "title", "Buy milk").isEmpty());
    QCOMPARE(window->property("inboxCount").toInt(), 1);
}

void Regressions::captureSuggestionSingleHighlight()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Alpha", "", "#a855f7", ""));
    QVERIFY(planner.saveGoal(0, "Beta", "", "#3b82f6", ""));
    QVERIFY(planner.saveGoal(0, "Gamma", "", "#22c55e", ""));
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *capture = qmlContext(window)->objectForName("inboxCapture");
    QVERIFY(capture);
    auto *field = capture->property("field").value<QQuickItem *>();
    QVERIFY(field);
    QTRY_VERIFY(window->activeFocusItem() == field);

    // The "#" token opens the goal picker with every active goal.
    field->setProperty("text", QStringLiteral("#"));
    auto collectRows = [&]() {
        QVector<QQuickItem *> rows;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
            if (QString(it->metaObject()->className()).contains(QStringLiteral("PlannerMenuItem"))
                && it->isVisible())
                rows.append(it);
            for (auto *c : it->childItems())
                walk(c);
        };
        walk(window->contentItem());
        std::sort(rows.begin(), rows.end(), [](QQuickItem *a, QQuickItem *b) {
            return a->mapToScene(QPointF(0, 0)).y() < b->mapToScene(QPointF(0, 0)).y(); });
        return rows;
    };
    QTRY_VERIFY_WITH_TIMEOUT(collectRows().size() == 3, 2000);
    auto rows = collectRows();
    QCOMPARE(rows.size(), 3);

    // Turn on the delegate's own hover painting — what a desktop does when hover effects
    // are enabled (QT_QUICK_CONTROLS_HOVER_ENABLED=1). Offscreen runs default ItemDelegate
    // to hover-off, so without this step the test never sees that second paint source and
    // passes while the defect stands on the desktop. Set here, not via environment: the
    // red must not depend on how the process happens to be launched.
    for (auto *row : rows)
        row->setProperty("hoverEnabled", true);

    // Hover moves the highlight (pointer control).
    QTest::mouseMove(window, centerOf(rows.at(1)));
    QTRY_COMPARE(capture->property("highlighted").toInt(), 1);

    // Arrow keys take over. Exactly one row may still paint as highlighted afterwards:
    // the hovered row must not keep its fill next to the keyboard row (owner report of
    // two selected projects at once).
    QTest::keyClick(window, Qt::Key_Down);
    QTRY_COMPARE(capture->property("highlighted").toInt(), 2);
    int painted = 0;
    for (auto *row : collectRows())
        if (row->property("highlighted").toBool())
            ++painted;
    QCOMPARE(painted, 1);

    // Real pointer motion hands control back to hover (a single teleport only enters).
    const QPoint top = centerOf(rows.at(0));
    QTest::mouseMove(window, top);
    QTest::mouseMove(window, top + QPoint(2, 0));
    QTRY_COMPARE(capture->property("highlighted").toInt(), 0);
}

void Regressions::captureSuggestionScrollUnderRestingCursor()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    // More goals than the suggestion list can show, so the wheel really scrolls.
    const QStringList names = {"Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta",
                               "Eta", "Theta", "Iota", "Kappa", "Lambda", "Mu"};
    for (const auto &name : names)
        QVERIFY(planner.saveGoal(0, name, "", "#606067", ""));
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *capture = qmlContext(window)->objectForName("inboxCapture");
    QVERIFY(capture);
    auto *field = capture->property("field").value<QQuickItem *>();
    QVERIFY(field);
    QTRY_VERIFY(window->activeFocusItem() == field);

    // The "#" token opens the goal picker with every active goal.
    field->setProperty("text", QStringLiteral("#"));
    auto collectRows = [&]() {
        QVector<QQuickItem *> rows;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
            if (QString(it->metaObject()->className()).contains(QStringLiteral("PlannerMenuItem"))
                && it->isVisible())
                rows.append(it);
            for (auto *c : it->childItems())
                walk(c);
        };
        walk(window->contentItem());
        std::sort(rows.begin(), rows.end(), [](QQuickItem *a, QQuickItem *b) {
            return a->mapToScene(QPointF(0, 0)).y() < b->mapToScene(QPointF(0, 0)).y(); });
        return rows;
    };
    QTRY_VERIFY_WITH_TIMEOUT(collectRows().size() >= 8, 2000); // viewport full: it can scroll

    // Rest the pointer on one row (pointer control), then let the arrow keys take over.
    auto rows = collectRows();
    const QPoint rest = centerOf(rows.at(1));
    QTest::mouseMove(window, rest);
    QTRY_COMPARE(capture->property("highlighted").toInt(), 1);
    QVERIFY(!capture->property("keyboardDriven").toBool());
    QTest::keyClick(window, Qt::Key_Down);
    QTRY_VERIFY(capture->property("keyboardDriven").toBool());
    QTRY_COMPARE(capture->property("highlighted").toInt(), 2);

    // Wheel-scroll without moving the mouse by a single pixel. Qt re-delivers hover events
    // whenever new rows slide under the resting cursor — entered *and* positionChanged fire
    // there (measured: 7 enters + 19 moves in one gesture, all at the unchanged pointer
    // position) — and the keyboard selection must not follow them.
    auto *list = rows.first()->parentItem(); // delegate → contentItem → ListView
    while (list && !QString::fromLatin1(list->metaObject()->className())
                        .contains(QStringLiteral("ListView")))
        list = list->parentItem();
    QVERIFY(list);
    const qreal scrolledFrom = list->property("contentY").toReal();
    for (int notch = 0; notch < 4; ++notch) {
        QTest::wheelEvent(window, QPointF(rest), QPoint(0, -120), QPoint(0, 0));
        QTest::qWait(80); // frames must flush: that is where Qt re-delivers the hover events
    }
    QTRY_VERIFY_WITH_TIMEOUT(list->property("contentY").toReal() > scrolledFrom, 4000);

    // Both stay exactly where the arrow keys left them. (Red before the fix: the slide-in
    // signals snapped highlighted to the row under the cursor and fell back to pointer mode.)
    QCOMPARE(capture->property("highlighted").toInt(), 2);
    QVERIFY(capture->property("keyboardDriven").toBool());

    // Wait until the wheel gesture has fully played out before aiming at a row: the
    // flick's end can still trigger a positionViewAtIndex snap (keyboard nav re-contains
    // the selected row once deceleration finishes), which jumps contentY by ~two rows.
    // Geometry sampled mid-motion describes places that no longer hold when the move
    // lands — hover would take over whatever row slid under the point instead.
    int quietStreak = 0;
    qreal lastCy = list->property("contentY").toReal();
    for (int i = 0; i < 160 && quietStreak < 8; ++i) { // 400 ms of stillness
        QTest::qWait(50);
        const qreal cy = list->property("contentY").toReal();
        quietStreak = qAbs(cy - lastCy) < 0.5 ? quietStreak + 1 : 0;
        lastCy = cy;
    }
    QVERIFY2(quietStreak == 8, "suggestion list never came to rest");

    // Real motion still takes over immediately — one move, into a row that is not the one
    // the pointer rested on and far enough from it to be unambiguous (after a short scroll
    // a later row can slide to almost exactly the resting point; integer centers alone
    // would call that a move while the pointer effectively did not move).
    const auto afterRows = collectRows();
    const QPointF viewTopLeft = list->mapToScene(QPointF(0, 0));
    QQuickItem *target = nullptr;
    for (auto *r : afterRows) {
        // Only a row fully inside the clipped viewport can actually be hovered — one half
        // scrolled out has its center outside the list. And it must be far enough from
        // rest to be an unambiguous move, not sub-pixel jitter of the resting cursor.
        const QPointF topLeft = r->mapToScene(QPointF(0, 0));
        const bool withinViewport = topLeft.x() >= viewTopLeft.x() - 0.5
            && topLeft.y() >= viewTopLeft.y() - 0.5
            && topLeft.x() + r->width() <= viewTopLeft.x() + list->width() + 0.5
            && topLeft.y() + r->height() <= viewTopLeft.y() + list->height() + 0.5;
        if (withinViewport && (centerOf(r) - rest).manhattanLength() > 20) {
            target = r;
            break;
        }
    }
    QVERIFY(target);
    const int targetIndex = target->property("index").toInt();
    QTest::mouseMove(window, centerOf(target));
    QTRY_COMPARE_WITH_TIMEOUT(capture->property("highlighted").toInt(), targetIndex, 1000);
    QVERIFY(!capture->property("keyboardDriven").toBool());
}

// Issue #26: natural-language date and time in the inbox capture line, driven
// with real keystrokes against the real planner. Expected days are derived from
// planner.today(), so the slot holds under TZ=UTC just as under Etc/GMT+12/-14.
void Regressions::naturalDateCaptureFlow()
{
    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *capture = qmlContext(window)->objectForName("inboxCapture");
    QVERIFY(capture);
    auto *field = capture->property("field").value<QQuickItem *>();
    QVERIFY(field);
    QTRY_VERIFY(window->activeFocusItem() == field);

    const QString tomorrow = QDate::fromString(planner.today(), Qt::ISODate)
                                 .addDays(1).toString(Qt::ISODate);
    // Issue #42 point 2: the chip bar is gone — the soft marks behind the words
    // carry all the feedback, so they are what these checks count. Scoped to the
    // inbox capture; other pages instantiate their own fields.
    const auto markCount = [capture]() {
        int n = 0;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *root) {
            for (auto *child : root->childItems()) {
                if (child->objectName() == QLatin1String("dateMark") && child->property("visible").toBool())
                    ++n;
                walk(child);
            }
        };
        if (auto *root = qobject_cast<QQuickItem *>(capture))
            walk(root);
        return n;
    };

    // Date words leave the title and arrive as day and clock (criteria 1 and 5);
    // "morgen 9:30" reads as one continuous section behind the words (#42).
    field->setProperty("text", QStringLiteral("Zahnarzt morgen 9:30"));
    QCOMPARE(markCount(), 1);
    // The soft marks behind date words must sit at the words, not collapsed
    // into a corner — undefined TextField properties once made every mark (0,0).
    // Repeater delegates live in the *visual* tree only, so walk childItems().
    QList<QQuickItem *> marks;
    const std::function<void(QQuickItem *)> collectMarks = [&](QQuickItem *root) {
        for (auto *child : root->childItems()) {
            if (child->objectName() == QLatin1String("dateMark"))
                marks.append(child);
            collectMarks(child);
        }
    };
    collectMarks(field);
    QCOMPARE(marks.size(), 1);
    for (const auto *mark : marks) {
        QVERIFY2(mark->x() > 10.0, qPrintable(QStringLiteral("mark x %1").arg(mark->x())));
        QVERIFY2(mark->width() > 10.0, qPrintable(QStringLiteral("mark width %1").arg(mark->width())));
    }
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(!findRow(planner.tasks(), "title", "Zahnarzt").isEmpty());
    const auto dentist = findRow(planner.tasks(), "title", "Zahnarzt");
    QVERIFY(!dentist.isEmpty());
    QCOMPARE(dentist.value("day").toString(), tomorrow);
    QCOMPARE(dentist.value("clock").toString(), QString("09:30"));
    QCOMPARE(markCount(), 0);

    // Issue #42 point 3: a leading time resolves just like a trailing one —
    // "13 Uhr" up front and "am Dienstag" after the words, two separate marks.
    const int isoToday = QDate::fromString(planner.today(), Qt::ISODate).dayOfWeek();
    const QString nextTuesday = QDate::fromString(planner.today(), Qt::ISODate)
                                    .addDays((2 - isoToday + 7) % 7)
                                    .toString(Qt::ISODate);
    field->setProperty("text", QStringLiteral("13 Uhr Augenarzt am Dienstag"));
    QCOMPARE(markCount(), 2);
    // A mark at offset 0 has no preceding text to measure from; deriving height
    // from that empty pre-mark once painted leading times invisible (#42).
    marks.clear();
    collectMarks(field);
    QCOMPARE(marks.size(), 2);
    for (const auto *mark : marks) {
        QVERIFY2(mark->height() > 5.0, qPrintable(QStringLiteral("mark height %1").arg(mark->height())));
        QVERIFY2(mark->width() > 5.0, qPrintable(QStringLiteral("mark width %1").arg(mark->width())));
    }
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(!findRow(planner.tasks(), "title", "Augenarzt").isEmpty());
    const auto eye = findRow(planner.tasks(), "title", "Augenarzt");
    QVERIFY(!eye.isEmpty());
    QCOMPARE(eye.value("day").toString(), nextTuesday);
    QCOMPARE(eye.value("clock").toString(), QString("13:00"));

    // Backspace at the end of a date word pulls it back into the title (criterion 3).
    field->setProperty("text", QStringLiteral("Kaffee morgen"));
    field->setProperty("cursorPosition", field->property("text").toString().length());
    QCOMPARE(markCount(), 1);
    QTest::keyClick(window, Qt::Key_Backspace);
    QCOMPARE(markCount(), 0);
    QCOMPARE(field->property("text").toString(), QString("Kaffee morgen"));
    QTest::keyClick(window, Qt::Key_Return);
    const auto coffee = findRow(planner.tasks(), "title", "Kaffee morgen");
    QVERIFY(!coffee.isEmpty());
    QVERIFY(coffee.value("day").isNull());

    // Esc drops only the detection: marks go away, every character stays (criterion 3).
    field->setProperty("text", QString::fromUtf8("Review nächste woche"));
    QCOMPARE(markCount(), 1);
    QTest::keyClick(window, Qt::Key_Escape);
    QCOMPARE(markCount(), 0);
    QCOMPARE(field->property("text").toString(), QString::fromUtf8("Review nächste woche"));
    QTest::keyClick(window, Qt::Key_Return);
    const auto review = findRow(planner.tasks(), "title", QString::fromUtf8("Review nächste woche"));
    QVERIFY(!review.isEmpty());
    QVERIFY(review.value("day").isNull());

    // A bare time resolves to today (criterion 5).
    field->setProperty("text", QStringLiteral("Spiegel 7 uhr"));
    QCOMPARE(markCount(), 1);
    QTest::keyClick(window, Qt::Key_Return);
    const auto mirror = findRow(planner.tasks(), "title", "Spiegel");
    QVERIFY(!mirror.isEmpty());
    QCOMPARE(mirror.value("day").toString(), planner.today());
    QCOMPARE(mirror.value("clock").toString(), QString("07:00"));
}

// Issue #42 point 2 removed the date/time chips and their remove buttons from the
// capture box. The Tab chain through them (#31 B1) must not leave a phantom station
// behind: no chip objects exist anywhere, and Tabbing out of the field still moves
// focus on to the next control.
void Regressions::dateChipTabChain()
{
    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *capture = qmlContext(window)->objectForName("inboxCapture");
    QVERIFY(capture);
    auto *field = capture->property("field").value<QQuickItem *>();
    QVERIFY(field);
    QTRY_VERIFY(window->activeFocusItem() == field);

    for (const char *gone : {"dateChips", "dayChip", "clockChip", "dayChipRemove", "clockChipRemove"}) {
        QVERIFY2(!capture->findChild<QQuickItem *>(QLatin1String(gone)),
                 qPrintable(QStringLiteral("chip object still present: %1").arg(gone)));
        QVERIFY2(!window->findChild<QQuickItem *>(QLatin1String(gone)),
                 qPrintable(QStringLiteral("chip object still present in window: %1").arg(gone)));
    }

    field->setProperty("text", QStringLiteral("Zahnarzt morgen 9:30"));
    QTest::keyClick(window, Qt::Key_Tab);
    QTest::qWait(20);
    auto *moved = window->activeFocusItem();
    QVERIFY2(moved && moved != field, "Tab from the capture field no longer moves focus");
}

// Acceptance criterion 6 (de part): every user-facing string still added by the
// date capture has a German dictionary entry — and the chip labels dropped with
// issue #42 stay out of the dictionary, so dead vocabulary cannot creep back.
void Regressions::germanTranslationsCoverNewDateString()
{
#ifdef AION_SOURCE_ROOT
    const QString dictionaryPath = QStringLiteral(AION_SOURCE_ROOT "/../src/de.json");
#else
    const QString dictionaryPath = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../src/de.json";
#endif
    QFile dictionary(dictionaryPath);
    QVERIFY2(dictionary.open(QIODevice::ReadOnly), qPrintable(dictionary.fileName()));
    const auto words = QJsonDocument::fromJson(dictionary.readAll()).object();
    const QStringList sources{
        "Today",
        "Tomorrow",
        // Issue #82: overdue chip, Home line and the week-carry question.
        "%1 overdue (since %2)",
        "Overdue · %1",
        "%1 tasks from last week are still open",
        "1 task from last week is still open",
        "All to today",
        "To inbox",
        "Don't ask again",
    };
    for (const auto &source : sources) {
        const auto translation = words.value(source).toString();
        QVERIFY2(!translation.isEmpty(), qUtf8Printable(QStringLiteral("missing German for: %1").arg(source)));
        QVERIFY2(translation != source || source.contains('%'),
                 qUtf8Printable(QStringLiteral("German equals English for: %1").arg(source)));
    }
    const QStringList removed{
        "Day after tomorrow",
        "Keep as title text",
    };
    for (const auto &gone : removed)
        QVERIFY2(!words.contains(gone), qUtf8Printable(QStringLiteral("chip-era string still in de.json: %1").arg(gone)));
}

void Regressions::startPagePreference()
{
    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("startPage", QStringLiteral("backlog")));
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QCOMPARE(window->property("page").toString(), QString("backlog"));
}

void Regressions::taskEditorStacksWhenNarrow()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Stack check"}, {"day", planner.today()}}));
    // A goal whose name is guaranteed to truncate in the details rail (issue #38 criterion 3).
    const QString longGoal = QStringLiteral("Wochenbericht und Review der Pull requests für die Abrechnung");
    QVERIFY(planner.saveGoal(0, longGoal, "", "#f97316", ""));
    const auto task = findRow(planner.tasks(), "title", "Stack check");

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);

    auto *editor = qmlContext(window)->objectForName("taskEditor");
    QVERIFY(editor);
    QVERIFY(QMetaObject::invokeMethod(editor, "showTask", QVariant(task), QVariant(""), QVariant()));
    QTRY_VERIFY(editor->property("visible").toBool());
    QVERIFY(editor->property("modalMode").toBool());

    // The modal body must expose the GoalEditor stacking breakpoint; without it the
    // fixed-width details rail runs past the dialog edge on narrow windows (issue #38).
    const auto modalBody = [editor] {
        for (auto *item : editor->findChildren<QQuickItem *>())
            if (item->property("stacked").isValid() && item->property("columns").isValid())
                return item;
        return static_cast<QQuickItem *>(nullptr);
    };
    QTRY_VERIFY(modalBody());

    const auto isNotes = [](QQuickItem *item) { return item->property("placeholderText").toString() == "Notes"; };
    const auto isDateLabel = [](QQuickItem *item) { return item->property("text").toString() == "DATE"; };
    auto *notes = visibleItem(window->contentItem(), isNotes);
    auto *date = visibleItem(window->contentItem(), isDateLabel);
    QVERIFY(notes);
    QVERIFY(date);

    // Wide dialog: today's two-column layout — the details rail sits beside the notes.
    QVERIFY(!modalBody()->property("stacked").toBool());
    QCOMPARE(modalBody()->property("columns").toInt(), 2);
    QTRY_VERIFY(date->mapToScene(QPointF(0, 0)).x() > notes->mapToScene(QPointF(notes->width(), 0)).x());

    // A goal name truncated by the fixed-width rail stays reachable in full through an
    // overlay tooltip (issue #38 criterion 3). Repeater delegates are only attached to the
    // visual tree — their QObject parent is null — so search childItems() down to the row's
    // label and then that delegate's own children for the ToolTip carrying the full title.
    const std::function<QQuickItem *(QQuickItem *, const QString &)> findText =
        [&findText](QQuickItem *root, const QString &needle) -> QQuickItem * {
            if (!root)
                return nullptr;
            if (root->property("text").toString() == needle)
                return root;
            for (auto *kid : root->childItems())
                if (auto *hit = findText(kid, needle))
                    return hit;
            return nullptr;
        };
    const std::function<bool(QObject *)> hasFullGoalTip =
        [&hasFullGoalTip, &longGoal](QObject *root) {
            for (auto *child : root->children()) {
                if (QByteArrayView(child->metaObject()->className()).startsWith("ToolTip_")
                    && child->property("text").toString() == longGoal)
                    return true;
                if (hasFullGoalTip(child))
                    return true;
            }
            return false;
        };
    QTRY_VERIFY(findText(modalBody(), longGoal));
    auto *goalLabel = findText(modalBody(), longGoal);
    QVERIFY(goalLabel->implicitWidth() > goalLabel->width());  // truncated in the wide rail
    QVERIFY(hasFullGoalTip(goalLabel->parentItem()->parentItem()));

    // Below Theme.dialogStackWidth (720) the rail stacks under the content.
    window->resize(640, 500);
    QTRY_VERIFY(modalBody()->property("stacked").toBool());
    QCOMPARE(modalBody()->property("columns").toInt(), 1);
    QTRY_VERIFY(date->mapToScene(QPointF(0, 0)).y() >= notes->mapToScene(QPointF(0, notes->height())).y());

    // Even at the window's minimum width nothing runs past the dialog edge: the details
    // scroll column itself spans the body inside its margins (its inner column may be
    // taller than the clipped viewport by design). The modal grid fills the dialog.
    window->resize(560, 500);
    QTRY_VERIFY(modalBody()->property("stacked").toBool());
    auto *rail = date->parentItem();
    while (rail && !rail->property("availableWidth").isValid())
        rail = rail->parentItem();
    QVERIFY(rail);
    QVERIFY(rail->width() > modalBody()->width() * 0.5);
    const QRectF railInBody = rail->mapRectToItem(modalBody(), QRectF(0, 0, rail->width(), rail->height()));
    QVERIFY(QRectF(0, 0, modalBody()->width(), modalBody()->height()).contains(railInBody));

    // Stacked, the rail spans the body so long names fit again — no tooltip is needed.
    goalLabel = findText(modalBody(), longGoal);
    QVERIFY(goalLabel->implicitWidth() <= goalLabel->width());
}

void Regressions::taskEditorChoiceTipTracksRow()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Tip anchor"}, {"day", planner.today()}}));
    const QString longGoal = QStringLiteral("Wochenbericht und Review der Pull requests für die Abrechnung");
    QVERIFY(planner.saveGoal(0, longGoal, "", "#f97316", ""));
    // Enough goal rows that the details rail scrolls in wide mode, so the tooltip can be
    // observed while its anchor row moves under scrolling.
    for (int i = 2; i <= 8; ++i)
        QVERIFY(planner.saveGoal(0, QStringLiteral("Goal %1").arg(i), "", "#22c55e", ""));
    const auto task = findRow(planner.tasks(), "title", "Tip anchor");

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);

    auto *editor = qmlContext(window)->objectForName("taskEditor");
    QVERIFY(editor);
    QVERIFY(QMetaObject::invokeMethod(editor, "showTask", QVariant(task), QVariant(""), QVariant()));
    QTRY_VERIFY(editor->property("visible").toBool());

    // Scope the search to the dialog body: goal titles also appear on the planner page behind it.
    const auto modalBody = [editor] {
        for (auto *item : editor->findChildren<QQuickItem *>())
            if (item->property("stacked").isValid() && item->property("columns").isValid())
                return item;
        return static_cast<QQuickItem *>(nullptr);
    };
    QTRY_VERIFY(modalBody());

    const std::function<QQuickItem *(QQuickItem *, const QString &)> findText =
        [&findText](QQuickItem *root, const QString &needle) -> QQuickItem * {
            if (!root)
                return nullptr;
            if (root->property("text").toString() == needle)
                return root;
            for (auto *kid : root->childItems())
                if (auto *hit = findText(kid, needle))
                    return hit;
            return nullptr;
        };
    auto *goalLabel = findText(modalBody(), longGoal);
    QVERIFY(goalLabel);
    // Truncated in the wide rail, which is the condition that shows the tooltip naturally.
    // QTRY: the dialog layout needs an event-loop pass to settle after open().
    QTRY_VERIFY(goalLabel->width() < goalLabel->implicitWidth());
    auto *row = goalLabel->parentItem()->parentItem();  // RowLayout → ItemDelegate row

    // A ToolTip is a QQuickPopup — a QObject controller, not a QQuickItem; its x/y are the
    // position of the popup it renders into the overlay.
    QObject *tip = nullptr;
    const std::function<bool(QObject *)> findTip =
        [&findTip, &longGoal, &tip](QObject *root) {
            for (auto *child : root->children()) {
                if (QByteArrayView(child->metaObject()->className()).startsWith("ToolTip_")
                    && child->property("text").toString() == longGoal) {
                    tip = child;
                    return true;
                }
                if (findTip(child))
                    return true;
            }
            return false;
        };
    QVERIFY(findTip(row));

    // The tooltip renders in the window's overlay, so its x/y are overlay coordinates.
    QQuickItem *overlay = nullptr;
    for (auto *kid : window->contentItem()->childItems())
        if (qstrcmp(kid->metaObject()->className(), "QQuickOverlay") == 0)
            overlay = kid;
    QVERIFY(overlay);

    const auto anchor = [row, overlay] { return row->mapToItem(overlay, QPointF(0, row->height() + 6)); };
    // The popup positioner keeps popups fully inside the window (the Basic style's ToolTip
    // margins): a requested position overflowing the right or bottom edge is pushed flush with it.
    const auto tipPlaced = [tip, &anchor, overlay] {
        const QPointF expected = anchor();
        const qreal margin = tip->property("margins").toReal();
        const qreal wantX = qMin(expected.x(), overlay->width() - margin - tip->property("width").toReal());
        const qreal wantY = qMin(expected.y(), overlay->height() - margin - tip->property("height").toReal());
        return qAbs(tip->property("x").toReal() - wantX) < 0.5
            && qAbs(tip->property("y").toReal() - wantY) < 0.5;
    };

    // Showing the tooltip places it directly under its row — not at a position frozen at
    // creation or during the dialog's enter animation (issue #38 review blocker).
    tip->setProperty("visible", true);
    QTRY_VERIFY(tip->property("visible").toBool());
    QTRY_VERIFY(tipPlaced());

    // Scrolling the details rail keeps it glued to the row.
    auto *flick = goalLabel->parentItem();
    while (flick && !flick->property("contentY").isValid())
        flick = flick->parentItem();
    QVERIFY(flick);
    QTRY_VERIFY(flick->property("contentHeight").toReal() - flick->height() > 40.0);
    flick->setProperty("contentY", 30.0);
    QTRY_VERIFY(qAbs(flick->property("contentY").toReal() - 30.0) < 1.0);
    QTRY_VERIFY(tipPlaced());

    // Resizing the window moves and re-lays-out the dialog; the tooltip follows. Wait for the
    // scene to actually move first — otherwise tipPlaced() could pass on stale wide geometry.
    const qreal oldAnchorY = anchor().y();
    window->resize(900, 640);
    QTRY_VERIFY(qAbs(anchor().y() - oldAnchorY) > 0.5);
    QTRY_VERIFY(tipPlaced());

    // Stacked narrow mode — the exact review failure: the tooltip froze over the notes.
    // Scroll back to the top first so the row is on-screen, as in the reviewer's scenario.
    flick->setProperty("contentY", 0.0);
    QTRY_VERIFY(qAbs(flick->property("contentY").toReal()) < 1.0);
    window->resize(560, 530);
    QTRY_VERIFY(modalBody()->property("stacked").toBool());
    QTRY_VERIFY(tipPlaced());
}

void Regressions::weekHeaderDonePillRemoved()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Logged", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap();

    // Every assertion below anchors to the week that contains today, so the legacy pill and
    // the tick marker always land in a visible column whatever weekday it is. The hours need
    // a goal-bound session inside that same week: yesterday whenever it still belongs to it,
    // otherwise (Mondays) a fixed slice on today. Seeded as one closed 40-minute session row
    // so the fixture is independent of the wall clock; the day header sums sessions without a
    // past check, and 2400 seconds must keep rendering as "0.7h".
    const QString week = planner.weekStart(planner.today());
    const QString yesterday = planner.shiftDay(planner.today(), -1);
    const QString hoursDay = yesterday >= week ? yesterday : planner.today();
    QVERIFY(planner.saveTask(0, {{"title", "Logged work"}, {"day", hoursDay}, {"goal", goal.value("id")}}));
    const auto logged = findRow(planner.tasks(), "title", "Logged work").value("id").toInt();
    const qint64 sessionStart = QDateTime(QDate::fromString(hoursDay, Qt::ISODate), QTime(10, 0),
                                          QTimeZone::systemTimeZone()).toSecsSinceEpoch();
    QVERIFY(execute(path, QStringLiteral("INSERT INTO sessions(task,goal,started,ended) VALUES (%1,%2,%3,%4)")
                        .arg(logged).arg(goal.value("id").toInt()).arg(sessionStart).arg(sessionStart + 2400)));

    // A legacy completion without completed_at — the only rows the removed week-header
    // pill used to count ("1 done" under today).
    QVERIFY(planner.saveTask(0, {{"title", "Legacy completion"}, {"day", planner.today()}}));
    const auto legacy = findRow(planner.tasks(), "title", "Legacy completion").value("id").toInt();
    QVERIFY(planner.setDone(legacy, true));
    QVERIFY(execute(path, QStringLiteral("UPDATE tasks SET completed_at=NULL WHERE id=%1").arg(legacy)));

    // A fresh timestamped completion — these belong to the grid markers, never to the pill.
    QVERIFY(planner.saveTask(0, {{"title", "Timed completion"}}));
    const auto timed = findRow(planner.tasks(), "title", "Timed completion").value("id").toInt();
    QVERIFY(planner.setDone(timed, true));

    // Fixture sanity: the week's completions hold exactly one legacy row (no minute) and
    // one timestamped row — the split that made the pill count wrong.
    const auto completions = planner.taskCompletions(week, 7);
    int legacyRows = 0;
    int timedRows = 0;
    for (const auto &entry : completions) {
        const auto row = entry.toMap();
        if (row.value("title").toString() == "Legacy completion")
            QVERIFY(!row.contains("minute"));
        if (!row.contains("minute"))
            ++legacyRows;
        else
            ++timedRows;
    }
    QCOMPARE(legacyRows, 1);
    QVERIFY(timedRows >= 1);

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    // Pin the language so Localizer fixes QLocale::setDefault (en -> English US): the hours
    // label below is locale-formatted and must not depend on the host's system locale.
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));
    // Anchor the shown week to today: unlike last week's Monday, it always holds the legacy
    // pill row and the tick marker.
    QVERIFY(window->setProperty("calendarDay", week));
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("calendar")));

    // No "N done" pill survives anywhere in the visible week header.
    const auto isDonePill = [](QQuickItem *item) {
        if (!item->inherits("QQuickText") || !item->isVisible())
            return false;
        static const QRegularExpression pattern(QStringLiteral("^\\d+ done$"));
        return pattern.match(item->property("text").toString()).hasMatch();
    };
    QVERIFY2(!visibleItem(window->contentItem(), isDonePill), "week header still shows a done pill");

    // The per-day hours label stays visible and unchanged. Expected text is produced with the
    // same formula and locale formatting clockHours applies in QML (Math.round(seconds / 360)
    // / 10, one decimal when fractional), so it reads "0.7h" under en and "0,7h" under de —
    // still an exact string match on the number, never a looser pattern.
    const double hours = qRound(2400.0 / 360) / 10.0;
    const QString expectedHours = QStringLiteral("%1h").arg(QLocale().toString(hours, 'f', 1));
    QTRY_VERIFY(visibleItem(window->contentItem(), [&](QQuickItem *item) {
        return item->inherits("QQuickText") && item->isVisible()
            && item->property("text").toString() == expectedHours;
    }));

    // The grid's completion markers keep working: the timestamped task shows its tick badge.
    QTRY_VERIFY(visibleItem(window->contentItem(), [](QQuickItem *item) {
        return item->inherits("QQuickText") && item->isVisible()
            && item->property("text").toString() == QString::fromUtf8("\u2713");
    }));
}

// Issue #50: at the window's minimum width (560 px) in German, the calendar header's
// "Arbeit erfassen" button ran past the right edge — the week-navigation row kept its full
// implicit width while the content column shrank around it. This slot pins the acceptance:
// on every matrix width all navigation-row controls sit fully inside the window, keep their
// text (no elision), and stay hit-testable at their right edge; whatever stands in for a
// label once space runs out (compact variant or tooltip) must keep the full accessible name.
// The language is pinned to de — English happened to fit even before the fix, so only the
// longer German labels turn this red.
void Regressions::calendarHeaderLogWorkFitsNarrow()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "de"));
    QVERIFY(preferences.save("reduceMotion", true));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences, QStringLiteral("de"));
    QVERIFY(window);
    QTRY_VERIFY(QTest::qWaitForWindowExposed(window));   // pointer events need an exposed window
    QTRY_VERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("calendar")));
    QTRY_COMPARE(window->property("page").toString(), QString("calendar"));

    const std::function<QQuickItem *(QQuickItem *, const QString &)> buttonByText =
        [&buttonByText](QQuickItem *root, const QString &text) -> QQuickItem * {
            if (!root || !root->isVisible())
                return nullptr;
            if (root->inherits("QQuickButton") && root->property("text").toString() == text)
                return root;
            for (auto *child : root->childItems())
                if (auto *hit = buttonByText(child, text))
                    return hit;
            return nullptr;
        };
    // The compact variant empties `text`, so the full label must survive on the attached
    // Accessible.name — which lives on a QQuickAccessibleAttached child object.
    const std::function<QQuickItem *(QQuickItem *, const QString &)> buttonByAccessibleName =
        [&buttonByAccessibleName](QQuickItem *root, const QString &name) -> QQuickItem * {
            if (!root || !root->isVisible())
                return nullptr;
            if (root->inherits("QQuickButton"))
                for (auto *child : root->children())
                    if (QString::fromUtf8(child->metaObject()->className()).contains("AccessibleAttached")
                        && child->property("name").toString() == name)
                        return root;
            for (auto *child : root->childItems())
                if (auto *hit = buttonByAccessibleName(child, name))
                    return hit;
            return nullptr;
        };
    const auto accessibleName = [](QQuickItem *button) {
        for (auto *child : button->children())
            if (QString::fromUtf8(child->metaObject()->className()).contains("AccessibleAttached"))
                return child->property("name").toString();
        return QString();
    };
    // "trafbar" is proven where clipping bites: the delivery agent must route pointer motion
    // at the button's own right edge to the button itself — hover follows the same hit-testing
    // as a click, without opening TimeEditor as a side effect. Hover is armed per item
    // (armMenuHover precedent) so the red never depends on how the process was launched.
    const auto hittableAtRightEdge = [window](QQuickItem *button) {
        button->setProperty("hoverEnabled", true);
        const QPointF scene = button->mapToScene(QPointF(button->width() - 2.0, button->height() / 2.0));
        QTest::mouseMove(window, scene.toPoint());
        QTest::qWait(150);
        const bool hovered = button->property("hovered").toBool();
        QTest::mouseMove(window, QPoint(4, 4));   // leave no residual hover behind
        QTest::qWait(80);
        return hovered;
    };

    for (const int width : {560, 740, 1150}) {
        window->resize(width, 530);
        QTRY_VERIFY(window->width() == width);
        QTest::qWait(250);   // let the header relayout and retranslate

        auto *logWork = buttonByText(window->contentItem(), QStringLiteral("Arbeit erfassen"));
        QVERIFY2(logWork, qPrintable(QStringLiteral("%1 px: 'Arbeit erfassen' button missing").arg(width)));
        const QRectF logRect = logWork->mapRectToScene(QRectF(0, 0, logWork->width(), logWork->height()));
        QVERIFY2(logWork->width() + 1.0 >= logWork->implicitWidth(),
                 qPrintable(QStringLiteral("%1 px: 'Arbeit erfassen' elided (%2 < %3)")
                                .arg(width).arg(logWork->width()).arg(logWork->implicitWidth())));
        QVERIFY2(logRect.left() >= 0.0 && logRect.right() <= width - 8.0,
                 qPrintable(QStringLiteral("%1 px: 'Arbeit erfassen' outside the window (left %2, right %3)")
                                .arg(width).arg(logRect.left()).arg(logRect.right())));
        QVERIFY2(hittableAtRightEdge(logWork),
                 qPrintable(QStringLiteral("%1 px: 'Arbeit erfassen' not hittable at its right edge").arg(width)));
        QCOMPARE(accessibleName(logWork), QStringLiteral("Arbeit erfassen"));

        // The jump to the current week stays reachable on every width — as a text pill while
        // there is room, and through the compact variant otherwise; either way its accessible
        // name keeps the full label.
        auto *thisWeek = buttonByText(window->contentItem(), QStringLiteral("Diese Woche"));
        if (!thisWeek)
            thisWeek = buttonByAccessibleName(window->contentItem(), QStringLiteral("Diese Woche"));
        QVERIFY2(thisWeek, qPrintable(QStringLiteral("%1 px: 'Diese Woche' control missing").arg(width)));
        const QRectF weekRect = thisWeek->mapRectToScene(QRectF(0, 0, thisWeek->width(), thisWeek->height()));
        QVERIFY2(weekRect.left() >= 0.0 && weekRect.right() <= width - 8.0,
                 qPrintable(QStringLiteral("%1 px: 'Diese Woche' outside the window (left %2, right %3)")
                                .arg(width).arg(weekRect.left()).arg(weekRect.right())));
        QCOMPARE(accessibleName(thisWeek), QStringLiteral("Diese Woche"));
    }
}

// Issue #27 acceptance 1: the read-only planner.scheduledBlocks API exposes every
// non-deleted dated task with a clock as a block from clock to clock+estimate,
// defaulting to 30 minutes so it never collapses to zero height.
void Regressions::scheduledBlockApi()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveGoal(0, "Work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Standup"}, {"day", today}, {"clock", "09:30"},
                                 {"estimate", 15}, {"goal", goal}}));
    QVERIFY(planner.saveTask(0, {{"title", "Focus block"}, {"day", today}, {"clock", "13:00"}}));
    // Without a clock, undated, or deleted, a task is not a planned block.
    QVERIFY(planner.saveTask(0, {{"title", "No clock"}, {"day", today}}));
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));
    QVERIFY(planner.saveTask(0, {{"title", "Deleted"}, {"day", today}, {"clock", "11:00"}}));
    QVERIFY(planner.removeTask(findRow(planner.tasks(), "title", "Deleted").value("id").toInt()));

    const auto blocks = planner.scheduledBlocks(today, 1);
    QStringList titles;
    for (const auto &entry : blocks)
        titles << entry.toMap().value("title").toString();
    QCOMPARE(titles, QStringList({"Standup", "Focus block"}));

    const auto standup = findRow(blocks, "title", "Standup");
    QCOMPARE(standup.value("startMinute").toDouble(), 570.0);
    QCOMPARE(standup.value("endMinute").toDouble(), 585.0);
    QVERIFY(!standup.value("done").toBool());
    QCOMPARE(standup.value("goalColor").toString(), QString("#809950"));
    const auto focus = findRow(blocks, "title", "Focus block");
    QCOMPARE(focus.value("startMinute").toDouble(), 780.0);
    QCOMPARE(focus.value("endMinute").toDouble(), 810.0);  // the 30-minute default

    // Blocks belong to the requested window; malformed input yields nothing.
    QVERIFY(planner.scheduledBlocks(planner.shiftDay(today, 1), 1).isEmpty());
    QCOMPARE(planner.scheduledBlocks(today, 2).size(), 2);
    QVERIFY(planner.scheduledBlocks("", 7).isEmpty());
    QVERIFY(planner.scheduledBlocks("garbage", 7).isEmpty());
    QVERIFY(planner.scheduledBlocks(today, 0).isEmpty());

    // A completed scheduled task stays a block (flagged done) and the completion
    // list carries its id so the calendar can suppress the stray dot.
    QVERIFY(planner.setDone(standup.value("taskId").toInt(), true));
    const auto after = planner.scheduledBlocks(today, 1);
    QCOMPARE(after.size(), 2);
    QVERIFY(findRow(after, "title", "Standup").value("done").toBool());
    QVERIFY(!findRow(planner.taskCompletions(today, 1), "taskId", standup.value("taskId")).isEmpty());
}

// Issue #27 acceptance 3 and 5: checking a scheduled task books clock to
// clock+estimate on its goal; undo removes the booking and the completion again.
void Regressions::scheduledBookingBooksAndUndoes()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    const auto week = planner.weekStart(today);
    QVERIFY(planner.saveGoal(0, "Work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();
    const auto goalSeconds = [&](void) {
        for (const auto &entry : planner.review(week))
            if (entry.toMap().value("goal").toInt() == goal)
                return entry.toMap().value("seconds").toLongLong();
        return 0LL;
    };

    QVERIFY(planner.saveTask(0, {{"title", "Meeting"}, {"day", today}, {"clock", "09:00"},
                                 {"estimate", 45}, {"goal", goal}}));
    const auto meeting = findRow(planner.tasks(), "title", "Meeting").value("id").toInt();
    QCOMPARE(goalSeconds(), 0LL);

    QVERIFY(planner.setDone(meeting, true));
    const auto entries = planner.timeEntries(today);
    QCOMPARE(entries.size(), 1);
    const auto booking = entries.first().toMap();
    QCOMPARE(booking.value("goal").toInt(), goal);
    QCOMPARE(booking.value("seconds").toLongLong(), 45 * 60LL);
    QCOMPARE(booking.value("entryClock").toString(), QString("09:00"));
    QCOMPARE(booking.value("entryEnd").toString(), QString("09:45"));
    QCOMPARE(goalSeconds(), 45 * 60LL);

    // The booking is undoable through the existing undo log, without residue.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QVERIFY(planner.timeEntries(today).isEmpty());
    QCOMPARE(goalSeconds(), 0LL);
    const auto task = findRow(planner.tasks(), "title", "Meeting");
    QVERIFY(!task.value("done").toBool());
    QVERIFY(task.value("completed_at").isNull());

    // A past-dated scheduled task books on its own day, and undo restores its date.
    const auto yesterday = planner.shiftDay(today, -1);
    QVERIFY(planner.saveTask(0, {{"title", "Yesterday call"}, {"day", yesterday},
                                 {"clock", "16:00"}, {"estimate", 30}, {"goal", goal}}));
    const auto past = findRow(planner.tasks(), "title", "Yesterday call").value("id").toInt();
    QVERIFY(planner.setDone(past, true));
    QCOMPARE(planner.timeEntries(yesterday).size(), 1);
    QVERIFY(planner.undo());
    QVERIFY(planner.timeEntries(yesterday).isEmpty());
    QCOMPARE(findRow(planner.tasks(), "title", "Yesterday call").value("day").toString(), yesterday);

    // A clock without an estimate books the 30-minute default.
    QVERIFY(planner.saveTask(0, {{"title", "Untitled slot"}, {"day", today}, {"clock", "20:00"}}));
    const auto slot = findRow(planner.tasks(), "title", "Untitled slot").value("id").toInt();
    QVERIFY(planner.setDone(slot, true));
    const auto booked = planner.timeEntries(today);
    QCOMPARE(booked.size(), 1);
    QCOMPARE(booked.first().toMap().value("seconds").toLongLong(), 30 * 60LL);
}

// Issue #27 acceptance 4: a real focus session (running or saved) on the task's
// day means checking off must not book anything in addition.
void Regressions::scheduledBookingIdempotent()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();

    QVERIFY(planner.saveTask(0, {{"title", "Pairing"}, {"day", today}, {"clock", "09:00"}, {"estimate", 45}}));
    const auto pairing = findRow(planner.tasks(), "title", "Pairing").value("id").toInt();
    QVERIFY(planner.startFocus(pairing));
    QVERIFY(planner.setDone(pairing, true));
    QCOMPARE(planner.loggedSessions(pairing).size(), 1);  // only the real session
    QVERIFY(!planner.canUndo());                          // nothing booked → nothing to undo

    // A time entry already saved on the same day counts as booked as well.
    const auto yesterday = planner.shiftDay(today, -1);
    QVERIFY(planner.saveTask(0, {{"title", "Old call"}, {"day", yesterday}, {"clock", "09:00"}, {"estimate", 30}}));
    const auto old = findRow(planner.tasks(), "title", "Old call").value("id").toInt();
    QVERIFY(planner.saveTime(0, old, {}, yesterday, "10:00", 20));
    QVERIFY(planner.setDone(old, true));
    QCOMPARE(planner.loggedSessions(old).size(), 1);
}

// Issue #27 edge case: changing clock or estimate after checking off adjusts the
// existing booking in place instead of stacking another session.
void Regressions::scheduledBookingAdjustedOnEdit()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveTask(0, {{"title", "Sync"}, {"day", today}, {"clock", "09:00"}, {"estimate", 45}}));
    const auto sync = findRow(planner.tasks(), "title", "Sync").value("id").toInt();
    QVERIFY(planner.setDone(sync, true));
    QCOMPARE(planner.timeEntries(today).size(), 1);
    const auto sessionId = planner.timeEntries(today).first().toMap().value("id");

    // Moving the start time moves the booking; no second one appears.
    auto task = findRow(planner.tasks(), "title", "Sync");
    task.insert("clock", "10:00");
    QVERIFY(planner.saveTask(sync, task));
    const auto moved = planner.timeEntries(today);
    QCOMPARE(moved.size(), 1);
    QCOMPARE(moved.first().toMap().value("id"), sessionId);
    QCOMPARE(moved.first().toMap().value("entryClock").toString(), QString("10:00"));
    QCOMPARE(moved.first().toMap().value("entryEnd").toString(), QString("10:45"));

    // Changing the estimate resizes the same booking.
    task = findRow(planner.tasks(), "title", "Sync");
    task.insert("estimate", 90);
    QVERIFY(planner.saveTask(sync, task));
    const auto resized = planner.timeEntries(today);
    QCOMPARE(resized.size(), 1);
    QCOMPARE(resized.first().toMap().value("id"), sessionId);
    QCOMPARE(resized.first().toMap().value("entryEnd").toString(), QString("11:30"));

    // Clearing the estimate keeps the booking's 30-minute floor — the same one a fresh
    // check-off applies — instead of collapsing it to zero length.
    task = findRow(planner.tasks(), "title", "Sync");
    task.insert("estimate", 0);
    QVERIFY(planner.saveTask(sync, task));
    const auto floored = planner.timeEntries(today);
    QCOMPARE(floored.size(), 1);
    QCOMPARE(floored.first().toMap().value("id"), sessionId);
    QCOMPARE(floored.first().toMap().value("entryClock").toString(), QString("10:00"));
    QCOMPARE(floored.first().toMap().value("entryEnd").toString(), QString("10:30"));

    // Removing the clock leaves the booked time alone as a normal log entry.
    task = findRow(planner.tasks(), "title", "Sync");
    task.insert("clock", "");
    QVERIFY(planner.saveTask(sync, task));
    QCOMPARE(planner.timeEntries(today).size(), 1);
    QCOMPARE(planner.timeEntries(today).first().toMap().value("id"), sessionId);

    // A session that does not match the old block window is never touched.
    const auto yesterday = planner.shiftDay(today, -1);
    QVERIFY(planner.saveTask(0, {{"title", "Deep work"}, {"day", yesterday}, {"clock", "09:00"}, {"estimate", 30}}));
    const auto deep = findRow(planner.tasks(), "title", "Deep work").value("id").toInt();
    QVERIFY(planner.saveTime(0, deep, {}, yesterday, "14:00", 25));
    QVERIFY(planner.setDone(deep, true));  // same-day session → no booking at all
    QCOMPARE(planner.timeEntries(yesterday).size(), 1);
    task = findRow(planner.tasks(), "title", "Deep work");
    task.insert("clock", "09:30");
    QVERIFY(planner.saveTask(deep, task));
    const auto untouched = planner.timeEntries(yesterday);
    QCOMPARE(untouched.size(), 1);
    QCOMPARE(untouched.first().toMap().value("entryClock").toString(), QString("14:00"));
}

// Issue #27 review blocker: dragging a task onto a past day checks it off through moveTask,
// which books its planned window. The "Moved to …" undo must remove exactly that booking —
// and nothing else: a move that booked nothing (no clock, or the day already holds a real
// session) deletes no session at all, and a stale id from an earlier action is never reused.
void Regressions::scheduledBookingMoveToPastUndoes()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    const auto yesterday = planner.shiftDay(today, -1);
    QVERIFY(planner.saveGoal(0, "Work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();

    // The WeekBoard drop path: moveTask onto a past day checks the task off implicitly.
    QVERIFY(planner.saveTask(0, {{"title", "Draft"}, {"day", today}, {"clock", "16:00"},
                                 {"estimate", 45}, {"goal", goal}}));
    const auto draft = findRow(planner.tasks(), "title", "Draft").value("id").toInt();
    QVERIFY(planner.moveTask(draft, yesterday));
    QVERIFY(findRow(planner.tasks(), "title", "Draft").value("done").toBool());
    QCOMPARE(planner.timeEntries(yesterday).size(), 1);  // the implicit check-off booked it
    QCOMPARE(planner.timeEntries(yesterday).first().toMap().value("seconds").toLongLong(), 45 * 60LL);

    // Undoing the move removes the booking together with day/rank/done — no orphan session.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QVERIFY(planner.timeEntries(yesterday).isEmpty());
    const auto moved = findRow(planner.tasks(), "title", "Draft");
    QCOMPARE(moved.value("day").toString(), today);
    QVERIFY(!moved.value("done").toBool());
    QVERIFY(moved.value("completed_at").isNull());

    // A move that books nothing (no clock) must not delete anything on undo either.
    QVERIFY(planner.saveTask(0, {{"title", "No clock"}, {"day", today}}));
    const auto plain = findRow(planner.tasks(), "title", "No clock").value("id").toInt();
    QVERIFY(planner.moveTask(plain, yesterday));
    QVERIFY(findRow(planner.tasks(), "title", "No clock").value("done").toBool());
    QVERIFY(planner.timeEntries(yesterday).isEmpty());
    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "title", "No clock").value("day").toString(), today);
    QVERIFY(!findRow(planner.tasks(), "title", "No clock").value("done").toBool());

    // A pre-existing session on the target day survives: it was not booked by this move.
    QVERIFY(planner.saveTask(0, {{"title", "Pairing"}, {"day", today}, {"clock", "18:00"},
                                 {"estimate", 30}}));
    const auto pairing = findRow(planner.tasks(), "title", "Pairing").value("id").toInt();
    QVERIFY(planner.saveTime(0, pairing, {}, yesterday, "10:00", 25));
    QVERIFY(planner.moveTask(pairing, yesterday));
    QCOMPARE(planner.timeEntries(yesterday).size(), 1);
    QVERIFY(planner.undo());
    QCOMPARE(planner.timeEntries(yesterday).size(), 1);

    // An already-done task books nothing on the move, so undo must not touch a booking an
    // earlier action made — the id from that check-off must never ride the move's undo.
    QVERIFY(planner.setDone(draft, true));
    QCOMPARE(planner.timeEntries(today).size(), 1);
    const auto booked = planner.timeEntries(today).first().toMap().value("id");
    QVERIFY(planner.moveTask(draft, yesterday));
    QVERIFY(planner.undo());
    const auto kept = planner.timeEntries(today);
    QCOMPARE(kept.size(), 1);
    QCOMPARE(kept.first().toMap().value("id"), booked);
}

// Issue #27 review note: undoing a booking also removes the repeat occurrence the same
// check-off materialised (pushBookingUndo). Not yet materialised successors are appended
// by the check-off itself, so a far-future series reaches that path deterministically.
void Regressions::scheduledBookingUndoRemovesOccurrence()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    const auto future = planner.shiftDay(today, 20);  // beyond the scheduler's 14-day horizon

    QVERIFY(planner.saveTask(0, {{"title", "Audit"}, {"day", future}, {"clock", "09:00"},
                                 {"estimate", 30}, {"repeat", 1}}));
    const auto audit = findRow(planner.tasks(), "title", "Audit").value("id").toInt();
    const auto nextDay = planner.shiftDay(future, 1);
    QVERIFY(findRow(planner.tasks(), "day", nextDay).isEmpty());  // not materialised yet

    QVERIFY(planner.setDone(audit, true));
    QCOMPARE(planner.timeEntries(future).size(), 1);              // the booking
    const auto occurrence = findRow(planner.tasks(), "day", nextDay);
    QVERIFY(!occurrence.isEmpty());                               // appended by the same action

    // Undo removes both — no orphan session, and no occurrence left behind.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QVERIFY(planner.timeEntries(future).isEmpty());
    QVERIFY(findRow(planner.tasks(), "day", nextDay).isEmpty());
    const auto task = findRow(planner.tasks(), "title", "Audit");
    QCOMPARE(task.value("id").toInt(), occurrence.value("previous").toInt());  // sanity: it was the successor
    QVERIFY(!task.value("done").toBool());
}

// Issue #27 acceptance 1, 2 and the "done scheduled task" rule in QML: open planned
// blocks render in day and week view; a done one shows no outline block but a check
// on its booked session block, with no stray completion dot next to it.
void Regressions::scheduledBlocksRender()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveGoal(0, "Work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();

    // Fixed clock times keep the fixture deterministic; the timeline's own scroll is not part
    // of this check (the screenshots on the issue show the blocks inside the viewport).
    QVERIFY(planner.saveTask(0, {{"title", "Daily sync"}, {"day", today}, {"clock", "09:00"},
                                 {"estimate", 45}, {"goal", goal}}));
    QVERIFY(planner.saveTask(0, {{"title", "Series"}, {"day", today}, {"clock", "13:30"},
                                 {"estimate", 45}, {"repeat", 1}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    // Issue #57: Main.qml re-applies the persisted zone on load, and an unset value falls back
    // to the system zone — under TZ=Europe/Berlin between local and UTC midnight that silently
    // moved `planner.today()` a day past the fixture above. Pin the zone through the same path
    // the app uses, so the display zone stays UTC whatever zone the suite runs in.
    QVERIFY(preferences.save("displayZone", "UTC"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    window->resize(1000, 760);
    QVERIFY(QTest::qWaitForWindowActive(window));

    const auto renderedBlock = [&](const QString &title) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            if (item->property("objectName").toString() != "scheduledBlock" || item->height() < 11)
                return false;
            const auto row = item->property("scheduledEntry").toMap();  // a QML "var" arrives converted
            return row.value("title").toString() == title;
        });
    };
    const auto counted = [&](const char *name) {
        int found = 0;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (item->isVisible() && item->property("objectName").toString() == QLatin1String(name))
                ++found;
            for (auto *child : item->childItems())
                walk(child);
        };
        walk(window->contentItem());
        return found;
    };

    // Day view (home): planned tasks render as blocks.
    QTRY_VERIFY(renderedBlock("Daily sync"));
    QVERIFY(renderedBlock("Series"));

    // Checking one off: no outline block remains; the booked session block carries
    // a check mark and no completion dot appears next to it.
    const auto seriesId = findRow(planner.tasks(), "title", "Series").value("id").toInt();
    QVERIFY(planner.setDone(seriesId, true));
    QTRY_VERIFY(!renderedBlock("Series"));
    QTRY_VERIFY(counted("scheduleCheck") == 1);
    int strayDots = 0;
    std::function<void(QQuickItem *)> walkDots = [&](QQuickItem *item) {
        if (item->isVisible() && item->property("text").toString() == QString::fromUtf8("\u2713")
            && item->property("objectName").toString() != "scheduleCheck")
            ++strayDots;
        for (auto *child : item->childItems())
            walkDots(child);
    };
    walkDots(window->contentItem());
    QCOMPARE(strayDots, 0);

    // Issue #27 UI review: a short block sits at the 11px height floor — its title stays
    // hidden there instead of overflowing onto the text below (the tooltip carries the full
    // text), and both delegates inset their labels identically so titles line up in a column.
    QVERIFY(planner.saveTask(0, {{"title", "Coffee"}, {"day", today}, {"clock", "17:00"},
                                 {"estimate", 5}}));
    QTRY_VERIFY(renderedBlock("Coffee"));
    const auto titledLabel = [](QQuickItem *root, const QString &text) {
        QQuickItem *found = nullptr;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (!found && item->inherits("QQuickText") && item->property("text").toString() == text)
                found = item;
            for (auto *child : item->childItems())
                walk(child);
        };
        walk(root);
        return found;
    };
    const auto bookedBlock = [&](const QString &title) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            const auto row = item->property("entry").toMap();
            return !row.isEmpty() && row.value("title").toString() == title && item->height() >= 11;
        });
    };

    auto *coffee = renderedBlock("Coffee");
    QVERIFY(coffee);
    QVERIFY(coffee->height() < 16);                        // the floor-height block
    auto *coffeeTitle = titledLabel(coffee, "Coffee");
    QVERIFY(coffeeTitle);
    QVERIFY(!coffeeTitle->isVisible());                    // hidden instead of overflowing

    const auto insetOf = [&](QQuickItem *block, const QString &title) {
        auto *label = titledLabel(block, title);
        return label ? label->mapToItem(block, QPointF(0, 0)).x() : -1.0;
    };
    auto *syncBlock = renderedBlock("Daily sync");         // 45 min: the title stays visible
    QVERIFY(syncBlock);
    QVERIFY(titledLabel(syncBlock, "Daily sync")->isVisible());
    QCOMPARE(insetOf(syncBlock, "Daily sync"), 5.0);
    auto *seriesBlock = bookedBlock("Series");             // the booked delegate
    QVERIFY(seriesBlock);
    QVERIFY(titledLabel(seriesBlock, "Series")->isVisible());
    QCOMPARE(insetOf(seriesBlock, "Series"), 5.0);

    // Week view: every open scheduled task in the shown week renders exactly one block.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("calendar")));
    QTRY_VERIFY(renderedBlock("Daily sync"));
    const auto week = planner.weekStart(today);
    const auto weekEnd = planner.shiftDay(week, 7);
    int expectedOpen = 0;
    for (const auto &entry : planner.tasks()) {
        const auto task = entry.toMap();
        if (!task.value("done").toBool() && !task.value("clock").isNull()
            && task.value("day").toString() >= week && task.value("day").toString() < weekEnd)
            ++expectedOpen;
    }
    QVERIFY(expectedOpen >= 2);  // today plus at least one materialised series day
    QCOMPARE(counted("scheduledBlock"), expectedOpen);
}

// Issue #49: a session block whose task has no goal must take its fallback fill and
// border from the Theme roles — not from inline hexes (#948f8a / #5a5a61), which left
// the theme unable to own them. Renders the real agenda in both appearances and compares
// the delegate's resolved colours against the roles evaluated through the very QML scope
// the delegate reads (AgendaTimeline imports aion). Pre-fix this fails twice: the light
// fill is an alpha literal, and `blockNeutralBorder` does not exist at all.
void Regressions::agendaBlockFallbackUsesThemeRoles()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    // Issue #101: the booking below ends at 09:45 on planner.today(), and saveTime
    // refuses entries that end in the future (intended product behaviour, same class
    // as issue #23). Under a plain UTC pin this raced the wall clock between 00:00
    // and 09:45 — it broke the post-merge push on experimental once CI crossed UTC
    // midnight. Pin a fixed-offset zone whose local clock always reads ~noon instead:
    // such an offset exists within UTC−12…UTC+14 for every instant, so the booking
    // is always hours in the past and no day rollover can fall inside this test.
    const int shift = [] {
        int s = (12 - QDateTime::currentDateTimeUtc().time().hour() + 24) % 24;
        return s > 14 ? s - 24 : s;   // Etc zones span UTC−12…UTC+14
    }();
    const QString zone = shift == 0 ? QStringLiteral("UTC")
                                    : QStringLiteral("Etc/GMT%1%2").arg(shift < 0 ? '+' : '-').arg(qAbs(shift));
    QVERIFY(planner.setDisplayTimeZone(zone));
    QCOMPARE(planner.displayTimeZone(), zone);
    const auto today = planner.today();

    // A booked session on a goal-less task: the LEFT JOIN arrives with goalColor NULL,
    // so both fallbacks — fill and border — are what the block resolves.
    QVERIFY(planner.saveTask(0, {{"title", "Unbound"}, {"day", today}}));
    const auto taskId = findRow(planner.tasks(), "title", "Unbound").value("id").toInt();
    QVERIFY(planner.saveTime(0, taskId, {}, today, "09:00", 45));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QVERIFY(preferences.save("displayZone", zone));   // #57: pin the same zone through the app's own path

    for (const int appearance : {0, 1}) {
        QVERIFY(preferences.save("appearance", appearance));
        QQmlApplicationEngine engine;   // fresh Theme singleton per theme, fed by Main.qml's Binding
        auto *window = loadMainWindow(engine, planner, preferences);
        QVERIFY(window);
        window->resize(1000, 760);
        QVERIFY(QTest::qWaitForWindowActive(window));

        const auto sessionBlock = [&](QQuickWindow *w) {
            return visibleItem(w->contentItem(), [](QQuickItem *item) {
                const auto row = item->property("entry").toMap();   // only the session delegate has it
                return !row.isEmpty() && row.value("title").toString() == QLatin1String("Unbound")
                    && item->height() >= 11;
            });
        };
        QTRY_VERIFY(sessionBlock(window));
        auto *block = sessionBlock(window);

        // Resolve a Theme role through the delegate's own component context — the exact
        // `Theme.<role>` the fixed binding would read. A missing property yields an error,
        // which is itself the defect the test reports.
        const auto roleColour = [block](const char *role) {
            QQmlExpression expr(QQmlEngine::contextForObject(block), block, QLatin1String(role));
            const auto value = expr.evaluate();
            if (expr.hasError() || !value.canConvert<QColor>()) {
                const auto reason = expr.hasError() ? expr.error().toString()
                                                    : QStringLiteral("resolved to a non-colour");
                qWarning() << role << "did not resolve to a colour:" << reason;
            }
            return value.value<QColor>();
        };

        const auto neutral = roleColour("Theme.blockNeutral");
        const auto outline = roleColour("Theme.blockNeutralBorder");
        QVERIFY2(neutral.isValid(), "Theme.blockNeutral must resolve to a colour in both themes");
        QVERIFY2(outline.isValid(), "Theme.blockNeutralBorder must exist as a theme-owned colour (issue #49)");

        const QColor fill = block->property("color").value<QColor>();
        auto *borderObject = block->property("border").value<QObject *>();   // QQuickRectangleBorder
        QVERIFY(borderObject);
        const QColor border = borderObject->property("color").value<QColor>();

        QCOMPARE(fill, neutral);      // the fallback fill is exactly the role's value
        QCOMPARE(border, outline);    // and so is the fallback border
    }
}

// Issue #48: two planned blocks in the same window — both past the 28 px height where a
// block shows its title and time row — laid their label columns at the very same x, so
// one block's time row landed on the other block's title and both reads broke. The gate
// is what the user sees: no visible label of any rendered block may intersect a visible
// label of another, while every label stays shown. Pre-fix the overlapping rows share
// their full width and the pairwise intersection fails. A booked session overlaps the
// two plans as well, since the issue names both delegates' label columns.
void Regressions::overlappingPlannedLabelsKeepTheirColumns()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    // The booking below runs 09:45–10:30 and saveTime refuses entries ending in the
    // future (#23), so pin a fixed-offset zone whose local clock always reads ~noon,
    // exactly as the #102 fix does — no day rollover can fall inside this test either.
    const int shift = [] {
        int s = (12 - QDateTime::currentDateTimeUtc().time().hour() + 24) % 24;
        return s > 14 ? s - 24 : s;   // Etc zones span UTC−12…UTC+14
    }();
    const QString zone = shift == 0 ? QStringLiteral("UTC")
                                    : QStringLiteral("Etc/GMT%1%2").arg(shift < 0 ? '+' : '-').arg(qAbs(shift));
    QVERIFY(planner.setDisplayTimeZone(zone));
    QCOMPARE(planner.displayTimeZone(), zone);
    const auto today = planner.today();

    // Fixed clocks; every span ≥ 39 minutes, i.e. ≥ 28 px at the timeline's 44 px per
    // hour — the issue's precondition that both label rows render. Plans may start in
    // the past freely, so only the session needed the noon-pinned zone above.
    QVERIFY(planner.saveTask(0, {{"title", "Quarter review"}, {"day", today}, {"clock", "09:00"},
                                 {"estimate", 60}}));
    QVERIFY(planner.saveTask(0, {{"title", "Contract call"}, {"day", today}, {"clock", "09:15"},
                                 {"estimate", 45}}));
    // A booked session on its own goal-less task (no clock → never a planned block),
    // overlapping both plans so all three rendered blocks form one cluster.
    QVERIFY(planner.saveTask(0, {{"title", "Support shift"}, {"day", today}}));
    const auto shiftId = findRow(planner.tasks(), "title", "Support shift").value("id").toInt();
    QVERIFY(planner.saveTime(0, shiftId, {}, today, "09:45", 45));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QVERIFY(preferences.save("displayZone", zone));   // #57: pin the same zone through the app's own path

    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    window->resize(1000, 760);
    QVERIFY(QTest::qWaitForWindowActive(window));

    const auto plannedBlock = [&](const QString &title) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            if (item->property("objectName").toString() != "scheduledBlock" || item->height() < 11)
                return false;
            const auto row = item->property("scheduledEntry").toMap();
            return row.value("title").toString() == title;
        });
    };
    const auto bookedBlock = [&](const QString &title) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            if (item->property("objectName").toString() == "scheduledBlock")
                return false;   // the planned delegate also carries an `entry` role
            const auto row = item->property("entry").toMap();
            return !row.isEmpty() && row.value("title").toString() == title && item->height() >= 11;
        });
    };
    QTRY_VERIFY(plannedBlock("Quarter review"));
    QVERIFY(plannedBlock("Contract call"));
    QVERIFY(bookedBlock("Support shift"));
    const QVector<QQuickItem *> blocks = {plannedBlock("Quarter review"), plannedBlock("Contract call"),
                                          bookedBlock("Support shift")};

    // The fixture must be the issue's situation: every block tall enough for both label
    // rows, and every pair genuinely overlapping in time — else the assertion below
    // could pass vacuously.
    for (auto *block : blocks)
        QVERIFY2(block->height() >= 28, qPrintable(QStringLiteral("a fixture block is only %1 px tall")
                                                       .arg(block->height())));
    for (int a = 0; a < blocks.size(); ++a) {
        for (int b = a + 1; b < blocks.size(); ++b) {
            const qreal aTop = blocks[a]->mapToScene(QPointF(0, 0)).y();
            const qreal bTop = blocks[b]->mapToScene(QPointF(0, 0)).y();
            const qreal overlap = qMin(aTop + blocks[a]->height(), bTop + blocks[b]->height()) - qMax(aTop, bTop);
            QVERIFY2(overlap > 0, "the fixture must render genuinely overlapping blocks");
        }
    }

    // Every visible label inside a delegate — title and time row. Hidden tooltips and the
    // adjusting label contribute nothing; an empty Text paints nothing either.
    const auto labelsOf = [](QQuickItem *block) {
        QVector<QQuickItem *> texts;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (item->inherits("QQuickText") && item->isVisible()
                && !item->property("text").toString().isEmpty())
                texts.append(item);
            for (auto *child : item->childItems())
                walk(child);
        };
        walk(block);
        return texts;
    };
    const QVector<QVector<QQuickItem *>> labels = {labelsOf(blocks[0]), labelsOf(blocks[1]),
                                                   labelsOf(blocks[2])};
    for (int i = 0; i < labels.size(); ++i)
        QVERIFY2(labels[i].size() >= 2, qPrintable(QStringLiteral("block %1 shows only %2 label(s)")
                                                       .arg(i).arg(labels[i].size())));

    // The gate: across different blocks no two visible labels may cover each other.
    for (int i = 0; i < labels.size(); ++i) {
        for (int j = i + 1; j < labels.size(); ++j) {
            for (auto *a : labels[i]) {
                for (auto *b : labels[j]) {
                    const QRectF ra(a->mapToScene(QPointF(0, 0)), QSizeF(a->width(), a->height()));
                    const QRectF rb(b->mapToScene(QPointF(0, 0)), QSizeF(b->width(), b->height()));
                    const QRectF hit = ra.intersected(rb);
                    QVERIFY2(hit.width() <= 0.5 || hit.height() <= 0.5,
                             qPrintable(QStringLiteral("“%1” and “%2” labels overlap by %3x%4 px")
                                            .arg(a->property("text").toString(),
                                                 b->property("text").toString())
                                            .arg(hit.width()).arg(hit.height())));
                }
            }
        }
    }
}

// --- issue #68: drag planned blocks to move and resize them ------------------

// Acceptance 1 (API layer): the drag write-back is one transaction that touches only
// tasks.clock, reactive in the model, with exactly one undo step restoring the exact
// original value. Estimate stays put on a pure move (#27's "one data path").
void Regressions::setTaskClockMovesAndUndoes()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveGoal(0, "Work", "", "#809950", ""));
    const auto goal = planner.goals().first().toMap().value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Standup"}, {"day", today}, {"clock", "09:30"},
                                 {"estimate", 15}, {"goal", goal}}));
    const auto standup = findRow(planner.tasks(), "title", "Standup").value("id").toInt();

    QVERIFY(planner.setTaskClock(standup, "10:05"));
    auto task = findRow(planner.tasks(), "title", "Standup");
    QCOMPARE(task.value("clock").toString(), QString("10:05"));
    QCOMPARE(task.value("estimate").toInt(), 15);   // a pure move never touches the estimate

    // The model is reactive: the calendar's own source for blocks shows the new position.
    const auto block = findRow(planner.scheduledBlocks(today, 1), "title", "Standup");
    QCOMPARE(block.value("startMinute").toDouble(), 605.0);
    QCOMPARE(block.value("endMinute").toDouble(), 620.0);

    // Exactly one undo restores the exact original value — no residue in the calendar.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    task = findRow(planner.tasks(), "title", "Standup");
    QCOMPARE(task.value("clock").toString(), QString("09:30"));
    QCOMPARE(task.value("estimate").toInt(), 15);

    // The same rule as saveTask's: a clock needs a day. An undated task keeps nothing.
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));
    const auto undated = findRow(planner.tasks(), "title", "Undated").value("id").toInt();
    QVERIFY(!planner.setTaskClock(undated, "10:00"));
    QVERIFY(findRow(planner.tasks(), "title", "Undated").value("clock").isNull());

    // Malformed clocks and unknown tasks are refused without touching anything.
    QVERIFY(!planner.setTaskClock(standup, "25:00"));
    QVERIFY(!planner.setTaskClock(standup, "9:30"));
    QVERIFY(!planner.setTaskClock(4242, "10:00"));
    QCOMPARE(findRow(planner.tasks(), "title", "Standup").value("clock").toString(), QString("09:30"));

    // A checked-off plan lives on the session it booked (#27): the calendar route refuses
    // to move it instead of desynchronising plan and booking behind saveTask's back.
    QVERIFY(planner.setDone(standup, true));
    QCOMPARE(planner.timeEntries(today).size(), 1);
    QVERIFY(!planner.setTaskClock(standup, "12:00"));
    QCOMPARE(findRow(planner.tasks(), "title", "Standup").value("clock").toString(), QString("09:30"));
    QCOMPARE(planner.timeEntries(today).first().toMap().value("entryClock").toString(), QString("09:30"));
}

// Acceptance 2 (API layer): the bottom handle writes tasks.estimate in one transaction
// with one undo step, and checking off afterwards books the new duration through the
// untouched clock→clock+estimate path.
void Regressions::setTaskEstimateResizesAndBooks()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveTask(0, {{"title", "Deep work"}, {"day", today}, {"clock", "13:00"},
                                 {"estimate", 30}}));
    const auto deep = findRow(planner.tasks(), "title", "Deep work").value("id").toInt();

    QVERIFY(planner.setTaskEstimate(deep, 50));
    auto task = findRow(planner.tasks(), "title", "Deep work");
    QCOMPARE(task.value("estimate").toInt(), 50);
    QCOMPARE(task.value("clock").toString(), QString("13:00"));   // the clock stays put
    const auto block = findRow(planner.scheduledBlocks(today, 1), "title", "Deep work");
    QCOMPARE(block.value("startMinute").toDouble(), 780.0);
    QCOMPARE(block.value("endMinute").toDouble(), 830.0);         // the block grows live

    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    task = findRow(planner.tasks(), "title", "Deep work");
    QCOMPARE(task.value("estimate").toInt(), 30);
    QCOMPARE(task.value("clock").toString(), QString("13:00"));

    // The resized plan books the new duration on check-off — acceptance 2's second half.
    QVERIFY(planner.setTaskEstimate(deep, 50));
    QVERIFY(planner.setDone(deep, true));
    const auto entries = planner.timeEntries(today);
    QCOMPARE(entries.size(), 1);
    QCOMPARE(entries.first().toMap().value("seconds").toLongLong(), 50 * 60LL);
    QCOMPARE(entries.first().toMap().value("entryClock").toString(), QString("13:00"));
    QCOMPARE(entries.first().toMap().value("entryEnd").toString(), QString("13:50"));

    // Range validation mirrors saveTask; the checked-off plan is refused like in setTaskClock.
    QVERIFY(!planner.setTaskEstimate(deep, -5));
    QVERIFY(!planner.setTaskEstimate(deep, 1441));
    QVERIFY(!planner.setTaskEstimate(deep, 60));
    QCOMPARE(findRow(planner.tasks(), "title", "Deep work").value("estimate").toInt(), 50);
}

// Acceptance 3: series occurrences and midnight-overflow blocks are flagged for the
// calendar (so it keeps them static), and the drag APIs refuse recurring plans outright.
void Regressions::scheduledBlockDragGuards()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();
    QVERIFY(planner.saveTask(0, {{"title", "Series"}, {"day", today}, {"clock", "13:30"},
                                 {"estimate", 45}, {"repeat", 1}}));
    const auto series = findRow(planner.tasks(), "title", "Series").value("id").toInt();

    const auto occurrence = findRow(planner.scheduledBlocks(today, 1), "title", "Series");
    QVERIFY(!occurrence.isEmpty());
    QCOMPARE(occurrence.value("repeat").toInt(), 1);              // the calendar's drag guard flag
    QVERIFY(!occurrence.value("endsNextDay").toBool());

    // Dragging a materialised occurrence would silently move one row of a series while the
    // template keeps running — both write APIs refuse recurring plans.
    QVERIFY(!planner.setTaskClock(series, "14:00"));
    QVERIFY(!planner.setTaskEstimate(series, 60));
    const auto untouched = findRow(planner.tasks(), "id", series);
    QCOMPARE(untouched.value("clock").toString(), QString("13:30"));
    QCOMPARE(untouched.value("estimate").toInt(), 45);

    // A block running past midnight is flagged so the calendar keeps it static, mirroring
    // the session rule `movable && !endsNextDay` — while the editor route stays open.
    QVERIFY(planner.saveTask(0, {{"title", "Late plan"}, {"day", today}, {"clock", "23:30"},
                                 {"estimate", 90}}));
    const auto late = findRow(planner.tasks(), "title", "Late plan").value("id").toInt();
    const auto overrun = findRow(planner.scheduledBlocks(today, 1), "title", "Late plan");
    QVERIFY(overrun.value("endsNextDay").toBool());
    QCOMPARE(overrun.value("endMinute").toDouble(), 1440.0);      // clamped at the column floor (#27)
    QVERIFY(planner.setTaskClock(late, "23:35"));                 // not-movable is a drag rule, not a data rule
    QCOMPARE(findRow(planner.tasks(), "id", late).value("clock").toString(), QString("23:35"));
}

// Acceptance 4 (spring): with the display zone in Europe/Berlin, every snapped drag target
// on the transition day names an existing wall-clock time; a target inside the gap lands
// visibly on the gap edge (03:00) instead of being discarded. Fixed dates pin both DST
// transitions deterministically, whatever zone the suite itself runs in (the #57 lesson).
void Regressions::scheduledBlockDstSpringDrag()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("dst-spring.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    // Berlin springs forward 2026-03-29: 02:00 jumps to 03:00, so 02:00–02:59 never existed.
    const QString day = "2026-03-29";

    // The drag preview maps grid minutes onto existing wall-clock minutes: identity below
    // and above the gap, forward onto its edge inside it.
    QCOMPARE(planner.snapClockMinute(day, 115), 115);   // 01:55 stays put
    QCOMPARE(planner.snapClockMinute(day, 120), 180);   // 02:00 → the gap edge
    QCOMPARE(planner.snapClockMinute(day, 135), 180);   // 02:15 …
    QCOMPARE(planner.snapClockMinute(day, 179), 180);   // … through 02:59
    QCOMPARE(planner.snapClockMinute(day, 180), 180);   // 03:00 exists again
    QCOMPARE(planner.snapClockMinute(day, 600), 600);

    QVERIFY(planner.saveTask(0, {{"title", "Spring plan"}, {"day", day}, {"clock", "01:45"},
                                 {"estimate", 30}}));
    const auto id = findRow(planner.tasks(), "title", "Spring plan").value("id").toInt();

    // The write path applies the same rule defensively — a nonexistent target is pushed to
    // the gap edge, stored there, and renders: never a phantom time, never silence.
    QVERIFY(planner.setTaskClock(id, "02:30"));
    QCOMPARE(findRow(planner.tasks(), "title", "Spring plan").value("clock").toString(), QString("03:00"));
    const auto block = findRow(planner.scheduledBlocks(day, 1), "title", "Spring plan");
    QVERIFY(!block.isEmpty());
    QCOMPARE(block.value("startMinute").toDouble(), 180.0);

    // One undo restores the pre-drag value exactly.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "title", "Spring plan").value("clock").toString(), QString("01:45"));

    // The gap's boundary minutes go to the edge; existing times are stored verbatim.
    QVERIFY(planner.setTaskClock(id, "02:00"));
    QCOMPARE(findRow(planner.tasks(), "title", "Spring plan").value("clock").toString(), QString("03:00"));
    QVERIFY(planner.setTaskClock(id, "01:59"));
    QCOMPARE(findRow(planner.tasks(), "title", "Spring plan").value("clock").toString(), QString("01:59"));

    // The invariant behind acceptance 4, checked over the whole grid of the transition day.
    const QDate date(2026, 3, 29);
    for (int minute = 0; minute < 1440; ++minute) {
        const auto snapped = planner.snapClockMinute(day, minute);
        QVERIFY2(snapped >= minute && snapped < 1440,
                 qPrintable(QStringLiteral("snap(%1)=%2 not forward-bounded").arg(minute).arg(snapped)));
        const QTime time(snapped / 60, snapped % 60);
        const auto when = QDateTime(date, time, QTimeZone("Europe/Berlin"));
        QVERIFY2(when.isValid() && when.time() == time,
                 qPrintable(QStringLiteral("snap(%1)=%2 names a nonexistent wall clock").arg(minute).arg(snapped)));
    }
}

// Acceptance 4 (autumn): on the fall-back day every wall-clock minute exists — the repeated
// hour is accepted as-is (Qt resolves it to its first pass, exactly like #27's bookings),
// and a block started there keeps its planned length instead of running backwards.
void Regressions::scheduledBlockDstAutumnDrag()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("dst-autumn.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    // Berlin falls back 2026-10-25: 03:00 turns back to 02:00, so 02:00–02:59 occur twice.
    const QString day = "2026-10-25";

    // Nothing to clamp — the mapping is identity, including through the repeated hour.
    QCOMPARE(planner.snapClockMinute(day, 90), 90);
    QCOMPARE(planner.snapClockMinute(day, 120), 120);   // first minute of the repeated hour
    QCOMPARE(planner.snapClockMinute(day, 150), 150);   // 02:30 — exists twice, still valid
    QCOMPARE(planner.snapClockMinute(day, 179), 179);
    QCOMPARE(planner.snapClockMinute(day, 180), 180);

    QVERIFY(planner.saveTask(0, {{"title", "Autumn plan"}, {"day", day}, {"clock", "01:45"},
                                 {"estimate", 45}}));
    const auto id = findRow(planner.tasks(), "title", "Autumn plan").value("id").toInt();

    // Dragging into the repeated hour stores the time and renders — it is never refused.
    QVERIFY(planner.setTaskClock(id, "02:30"));
    QCOMPARE(findRow(planner.tasks(), "title", "Autumn plan").value("clock").toString(), QString("02:30"));
    const auto block = findRow(planner.scheduledBlocks(day, 1), "title", "Autumn plan");
    QVERIFY(!block.isEmpty());
    QCOMPARE(block.value("startMinute").toDouble(), 150.0);
    // A single-day column cannot show the repeated hour twice: the planned length wins
    // over the wall-clock end (#27's rule), so the block never runs backwards.
    QCOMPARE(block.value("endMinute").toDouble(), 195.0);

    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "title", "Autumn plan").value("clock").toString(), QString("01:45"));

    // Every minute a drag can target on this day names an existing wall-clock time.
    const QDate date(2026, 10, 25);
    for (int minute = 0; minute < 1440; ++minute) {
        const auto snapped = planner.snapClockMinute(day, minute);
        QCOMPARE(snapped, minute);
        const QTime time(minute / 60, minute % 60);
        const auto when = QDateTime(date, time, QTimeZone("Europe/Berlin"));
        QVERIFY2(when.isValid() && when.time() == time,
                 qPrintable(QStringLiteral("minute %1 on the fall-back day is not a wall clock").arg(minute)));
    }
}

// Acceptance 1 and 3 (whole chain): a real mouse drag inside the timeline's Flickable
// moves an open plan in the day view and the week view, updates Accessible.name, and
// exactly one undo restores the start. A series occurrence ignores clicks; its block is
// flagged static so no drag can even begin on it.
void Regressions::scheduledBlockDragUi()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("drag-ui.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();

    // A block one hour ahead of "now" always sits inside the home timeline's viewport —
    // initialScroll centres the working hours around the current time. Late in the day the
    // fixture flips to an earlier block and drags it up instead.
    const int now = planner.localMinute(QDateTime::currentSecsSinceEpoch());
    bool upward = false;
    int startMinute = (now / 60 + 1) * 60;
    if (startMinute > 1320) {
        startMinute = qMax(60, (now / 60 - 1) * 60);
        upward = true;
    }
    const auto clockOf = [](int minute) {
        return QStringLiteral("%1:%2").arg(minute / 60, 2, 10, QLatin1Char('0'))
                                      .arg(minute % 60, 2, 10, QLatin1Char('0'));
    };
    QVERIFY(planner.saveTask(0, {{"title", "Gym"}, {"day", today}, {"clock", clockOf(startMinute)},
                                 {"estimate", 45}}));
    const auto gym = findRow(planner.tasks(), "title", "Gym").value("id").toInt();
    // A series occurrence nearby: it renders, but the mouse must not move it.
    QVERIFY(planner.saveTask(0, {{"title", "Series"}, {"day", today},
                                 {"clock", clockOf(qMin(1435, startMinute + 90))},
                                 {"estimate", 30}, {"repeat", 1}}));
    const auto series = findRow(planner.tasks(), "title", "Series").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    // #57's pinning: the persisted zone survives whatever TZ the suite itself runs under.
    QVERIFY(preferences.save("displayZone", "UTC"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    window->resize(1000, 760);
    QVERIFY(QTest::qWaitForWindowActive(window));
    QTest::qWait(800);   // past the timeline's initialScroll (100 ms) and settle (700 ms)

    const auto plannedBlock = [&](const QString &title) {
        return visibleItem(window->contentItem(), [&](QQuickItem *item) {
            if (item->property("objectName").toString() != "scheduledBlock")
                return false;
            const auto row = item->property("scheduledEntry").toMap();   // a QML "var" arrives converted
            return row.value("title").toString() == title;
        });
    };

    QTRY_VERIFY(plannedBlock("Gym"));
    QTRY_VERIFY(plannedBlock("Series"));

    auto *gymBlock = plannedBlock("Gym");
    QVERIFY(gymBlock);
    QCOMPARE(gymBlock->property("movable").toBool(), true);
    // Acceptance 3: the series occurrence is flagged static in both views' shared delegate.
    QCOMPARE(plannedBlock("Series")->property("movable").toBool(), false);

    scrollIntoView(window, gymBlock);
    // Press near the top edge: a short block's bottom half belongs to the resize handle, whose
    // hover would disable the move handler before the drag threshold passes. From the top, the
    // grab wins while the pointer is still clear of the handle and then stays won (`active ||`).
    const QPoint press = gymBlock->mapToScene(QPointF(gymBlock->width() / 2, 6)).toPoint();
    QVERIFY(press.y() > 0 && press.y() < window->height());   // inside the viewport: real events reach it
    const qreal yBefore = gymBlock->mapToScene(QPointF(0, 0)).y();

    // hourHeight is 44 → a 22 px drag snaps to exactly ±30 minutes on the 5-minute grid.
    const int dragPx = upward ? -22 : 22;
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, press);
    // Moves must carry the held button: without it Quick delivers hover-only and no DragHandler grabs.
    QTest::mouseMove(window, press + QPoint(0, dragPx / 2), Qt::LeftButton);   // past the 3 px threshold …
    QTest::mouseMove(window, press + QPoint(0, dragPx), Qt::LeftButton);       // … then to the full offset
    QTRY_VERIFY(qAbs(gymBlock->mapToScene(QPointF(0, 0)).y() - (yBefore + dragPx)) < 1.0);   // live preview follows
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, press + QPoint(0, dragPx));

    const int target = startMinute + (upward ? -30 : 30);
    QTRY_COMPARE(findRow(planner.tasks(), "title", "Gym").value("clock").toString(), clockOf(target));

    // Acceptance 1: exactly one undo step restores the exact original value, and the
    // calendar shows the block back at the start without residue.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "title", "Gym").value("clock").toString(), clockOf(startMinute));
    QTRY_COMPARE(plannedBlock("Gym")->property("scheduledEntry").toMap().value("startMinute").toDouble(),
                 double(startMinute));

    // Acceptance 6: Accessible.name keeps "Title at time" and follows the new position.
    QVERIFY(planner.setTaskClock(gym, clockOf(target)));
    QTRY_VERIFY(plannedBlock("Gym"));
    QObject *attached = nullptr;   // the delegate's Accessible.name lives on its attached object
    for (auto *child : plannedBlock("Gym")->children())
        if (QString::fromLatin1(child->metaObject()->className()) == "QQuickAccessibleAttached") {
            attached = child;
            break;
        }
    QVERIFY(attached);
    QCOMPARE(attached->property("name").toString(), QStringLiteral("Gym at %1").arg(clockOf(target)));
    QVERIFY(planner.undo());

    // Acceptance 3: a plain click on the static occurrence changes no data.
    const auto clockBefore = findRow(planner.tasks(), "id", series).value("clock").toString();
    auto *seriesBlock = plannedBlock("Series");
    QVERIFY(seriesBlock);
    const QPoint seriesPress = centerOf(seriesBlock);
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, seriesPress);
    QTest::mouseMove(window, seriesPress + QPoint(0, 1));      // below the drag threshold
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, seriesPress + QPoint(0, 1));
    QTest::qWait(120);
    QCOMPARE(findRow(planner.tasks(), "id", series).value("clock").toString(), clockBefore);

    // Acceptance 1 (week view): the calendar page's timeline moves plans the same way.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("calendar")));
    QTRY_VERIFY(plannedBlock("Gym"));
    auto *weekBlock = plannedBlock("Gym");
    scrollIntoView(window, weekBlock);
    const QPoint weekPress = weekBlock->mapToScene(QPointF(weekBlock->width() / 2, 6)).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, weekPress);
    QTest::mouseMove(window, weekPress + QPoint(0, dragPx / 2), Qt::LeftButton);
    QTest::mouseMove(window, weekPress + QPoint(0, dragPx), Qt::LeftButton);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, weekPress + QPoint(0, dragPx));
    QTRY_COMPARE(findRow(planner.tasks(), "title", "Gym").value("clock").toString(), clockOf(target));
}

// --- issue #71: a click on an empty raster slot drafts a task ----------------

// Whole chain, day view: one real click on an empty snapped slot opens an inline title
// field; Enter saves exactly one task through saveTask's route (the column's day, the
// clicked clock, the standard estimate, the capture goal else Inbox) and renders it as a
// scheduled block; exactly one undo removes it without residue. Esc, a click beside the
// draft, and Enter on an empty title all write nothing. A click on an occupied slot opens
// no draft.
void Regressions::clickScheduleDraftUi()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("draft-ui.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("UTC"));
    const auto today = planner.today();

    // Same viewport logic as #68's drag suite: the occupied block sits an hour ahead of
    // "now" (or one hour behind late in the day), and the free target slot next to it.
    // The late-day branch starts at base > 1260, not merely before midnight (#94): with the
    // old boundary of 1320, wall-clock 21:00-21:59 kept the downward layout and produced
    // target = 1410, whose draft ends exactly at 1440 and trips the guard below. With 1260,
    // a downward target is at most 1350 and always leaves the draft's 30 minutes inside the day.
    const int now = planner.localMinute(QDateTime::currentSecsSinceEpoch());
    bool upward = false;
    int base = (now / 60 + 1) * 60;
    if (base > 1260) {
        base = qMax(120, (now / 60 - 1) * 60);
        upward = true;
    }
    const int target = upward ? base - 120 : base + 90;
    QVERIFY(target >= 5 && target + 30 < 1440);
    const auto clockOf = [](int minute) {
        return QStringLiteral("%1:%2").arg(minute / 60, 2, 10, QLatin1Char('0'))
                                      .arg(minute % 60, 2, 10, QLatin1Char('0'));
    };
    QVERIFY(planner.saveTask(0, {{"title", "Occupied"}, {"day", today}, {"clock", clockOf(base)},
                                 {"estimate", 45}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QVERIFY(preferences.save("displayZone", "UTC"));   // #57's pinning
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    window->resize(1000, 760);
    QVERIFY(QTest::qWaitForWindowActive(window));
    QTest::qWait(800);   // past initialScroll and settle

    // Both timelines exist in the tree; only the home page's is visible — and hidden
    // items map to stale coordinates, so the column must come from the visible walk.
    auto *column = visibleItem(window->contentItem(), [](QQuickItem *item) {
        return item->property("objectName").toString() == QLatin1String("agendaDayColumn");
    });
    QVERIFY(column);
    const auto draftBlock = [&] {
        return visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("objectName").toString() == QLatin1String("draftBlock");
        });
    };
    const auto draftField = [&] {
        return visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("objectName").toString() == QLatin1String("draftField");
        });
    };
    // Centre a minute of the day column in its Flickable viewport so real mouse events
    // reach it (the column itself is 24 h tall and clipped).
    const auto centreMinute = [&](int minute) {
        // The agenda can sit below the fold of a page ScrollView as well as inside the
        // timeline Flickable; centring only the inner one (and breaking there) leaves
        // late target minutes outside the window — a deterministic daily failure from
        // ~04:00 UTC (#76). Centre the minute inside every scrollable ancestor's own
        // band, innermost first, re-measuring until all of them contain it.
        for (int pass = 0; pass < 4; ++pass) {
            bool moved = false;
            const qreal y = minute / 60.0 * 44.0;
            const qreal atY = column->mapToScene(QPointF(0, y)).y();
            for (auto *a = column->parentItem(); a; a = a->parentItem()) {
                if (!a->property("contentY").isValid() || !a->property("contentHeight").isValid())
                    continue;
                const qreal content = a->property("contentHeight").toReal();
                if (a->height() >= content)
                    continue;
                const qreal top = a->mapToScene(QPointF(0, 0)).y();
                if (atY >= top && atY < top + a->height())
                    continue;
                const qreal wanted =
                    a->property("contentY").toReal() + (atY - top) - a->height() / 2.0;
                a->setProperty("contentY", qBound(0.0, wanted, content - a->height()));
                moved = true;
            }
            if (!moved)
                break;
            QTest::qWait(120);
        }
    };
    // The page's outermost scrollable ancestor and its settled content height, captured before
    // the test writes anything (#94). Adding a task grows the home list by exactly one card; the
    // frame after an undo still carries the old (larger) height while the layout re-settles, and
    // until it does the timeline sits ~78 px lower than in its final layout. Mapping scene
    // coordinates inside that window dispatches real mouse events against stale geometry — at
    // night the shift lands on the occupied block and no draft opens, by day it silently hits
    // an empty slot a hundred minutes away. A user can only click what has arrived on screen;
    // the helper waits for the same: the settled height back in place, plus three identical
    // samples of the column's scene position one frame apart (bounded, so it can never hang).
    const auto pageColumn = [column] {
        QQuickItem *outer = nullptr;
        for (auto *a = column->parentItem(); a; a = a->parentItem())
            if (a->property("contentHeight").isValid())
                outer = a;   // the walk ends at the outermost scroll ancestor
        return outer;
    };
    const qreal pageBaseline = pageColumn()->property("contentHeight").toReal();
    const auto waitForSettledLayout = [&]() {
        QPointF lastScene;
        int stable = 0;
        for (int attempt = 0; attempt < 40 && stable < 3; ++attempt) {
            QTest::qWait(16);
            const QPointF scene = column->mapToScene(QPointF(column->width() / 2, 0.0));
            const bool heightSettled =
                qFuzzyCompare(pageColumn()->property("contentHeight").toReal(), pageBaseline);
            if (heightSettled && scene == lastScene)
                ++stable;
            else
                stable = 0;
            lastScene = scene;
        }
    };
    const auto clickAt = [&](int minute) {
        hideUndoToast(window);   // a toast parked over the slot would eat the click (#76)
        waitForSettledLayout();  // clicks must map against settled geometry (#94)
        centreMinute(minute);
        const QPoint at = column->mapToScene(QPointF(column->width() / 2, minute / 60.0 * 44.0)).toPoint();
        QVERIFY2(at.y() > 0 && at.y() < window->height(), "click point inside the viewport");
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, at);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, at);
        QTest::qWait(120);
    };

    // An occupied slot opens nothing.
    clickAt(base + 20);
    QVERIFY(!draftBlock());
    QCOMPARE(planner.tasks().size(), 1);

    // The empty slot: a draft appears on the snapped grid line, its field focused.
    clickAt(target);
    QTRY_VERIFY(draftField());
    auto *block = draftBlock();
    QVERIFY(block);
    QVERIFY(qAbs(block->y() - target / 60.0 * 44.0) < 1.0);
    QCOMPARE(window->activeFocusItem(), draftField());

    // Enter on an empty title saves nothing and keeps the draft open.
    const auto tasksBefore = planner.tasks().size();
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(150);
    QVERIFY(draftBlock());
    QCOMPARE(planner.tasks().size(), tasksBefore);

    // Type and Enter: exactly one task on the column's day with the clicked clock and
    // the standard 30-minute estimate; no goal exists, so it lands in the Inbox.
    typeText(window, "Zahnarzt");
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(!draftBlock());
    QCOMPARE(planner.tasks().size(), tasksBefore + 1);
    const auto saved = findRow(planner.tasks(), "title", "Zahnarzt");
    QVERIFY(!saved.isEmpty());
    QCOMPARE(saved.value("day").toString(), today);
    QCOMPARE(saved.value("clock").toString(), clockOf(target));
    QCOMPARE(saved.value("estimate").toInt(), 30);
    QVERIFY(saved.value("goal").isNull());

    // It renders through the existing #27 block path.
    QTRY_VERIFY(visibleItem(window->contentItem(), [&](QQuickItem *item) {
        if (item->property("objectName").toString() != "scheduledBlock")
            return false;
        return item->property("scheduledEntry").toMap().value("title").toString() == QLatin1String("Zahnarzt");
    }));

    // Exactly one undo removes the task and its block — no residue.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QVERIFY(findRow(planner.tasks(), "title", "Zahnarzt").isEmpty());
    QTRY_VERIFY(!visibleItem(window->contentItem(), [&](QQuickItem *item) {
        return item->property("objectName").toString() == QLatin1String("scheduledBlock")
            && item->property("scheduledEntry").toMap().value("title").toString() == QLatin1String("Zahnarzt");
    }));

    // Escape discards without a write.
    clickAt(target);
    QTRY_VERIFY(draftField());
    QTest::keyClick(window, Qt::Key_Escape);
    QTest::qWait(150);
    QVERIFY(!draftBlock());
    QCOMPARE(planner.tasks().size(), tasksBefore);

    // A click beside the draft discards it without a write.
    clickAt(target);
    QTRY_VERIFY(draftField());
    clickAt(upward ? base + 90 : qMax(5, base - 60));
    QTest::qWait(150);
    QVERIFY(!draftBlock());
    QCOMPARE(planner.tasks().size(), tasksBefore);
}

// TZ acceptance: with the display zone in Europe/Berlin, clicks on both changeover days
// only ever produce wall-clock times that exist — a click inside the spring-forward gap
// jumps visibly to 03:00, the repeated autumn hour is taken as-is — and clicks at the
// midnight edge clamp the span to the day's end while leaving no room under five minutes
// opens nothing. Fixed reference dates (#57's pattern), so the suite is deterministic in
// any process zone.
void Regressions::clickScheduleDraftDst()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("draft-dst.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QVERIFY(preferences.save("displayZone", "Europe/Berlin"));   // #57's pinning
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    window->resize(1000, 760);
    QVERIFY(QTest::qWaitForWindowActive(window));

    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("calendar")));
    QTest::qWait(800);   // past the timeline's initialScroll and settle

    // Repeater delegates answer to a childItems walk, not to findChildren — use the same
    // visible walk as the other UI slots; the first visible column is index 0 = firstDay.
    auto *column = visibleItem(window->contentItem(), [](QQuickItem *item) {
        return item->property("objectName").toString() == QLatin1String("agendaDayColumn");
    });
    QVERIFY(column);   // column 0 is firstDay itself — the day set below
    const auto draftBlock = [&] {
        return visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("objectName").toString() == QLatin1String("draftBlock");
        });
    };
    const auto centreMinute = [&](int minute) {
        // The agenda can sit below the fold of a page ScrollView as well as inside the
        // timeline Flickable; centring only the inner one (and breaking there) leaves
        // late target minutes outside the window — a deterministic daily failure from
        // ~04:00 UTC (#76). Centre the minute inside every scrollable ancestor's own
        // band, innermost first, re-measuring until all of them contain it.
        for (int pass = 0; pass < 4; ++pass) {
            bool moved = false;
            const qreal y = minute / 60.0 * 44.0;
            const qreal atY = column->mapToScene(QPointF(0, y)).y();
            for (auto *a = column->parentItem(); a; a = a->parentItem()) {
                if (!a->property("contentY").isValid() || !a->property("contentHeight").isValid())
                    continue;
                const qreal content = a->property("contentHeight").toReal();
                if (a->height() >= content)
                    continue;
                const qreal top = a->mapToScene(QPointF(0, 0)).y();
                if (atY >= top && atY < top + a->height())
                    continue;
                const qreal wanted =
                    a->property("contentY").toReal() + (atY - top) - a->height() / 2.0;
                a->setProperty("contentY", qBound(0.0, wanted, content - a->height()));
                moved = true;
            }
            if (!moved)
                break;
            QTest::qWait(120);
        }
    };
    const auto clickAt = [&](int minute) {
        hideUndoToast(window);   // a toast parked over the slot would eat the click (#76)
        centreMinute(minute);
        const QPoint at = column->mapToScene(QPointF(column->width() / 2, minute / 60.0 * 44.0)).toPoint();
        QVERIFY2(at.y() > 0 && at.y() < window->height(), "click point inside the viewport");
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, at);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, at);
        QTest::qWait(120);
    };

    // Spring forward 2026-03-29: a click inside the 02:00 gap drafts visibly on the
    // gap's edge — never silently rejected, never a phantom time.
    window->setProperty("calendarDay", QStringLiteral("2026-03-29"));
    QTRY_COMPARE(column->property("day").toString(), QStringLiteral("2026-03-29"));
    clickAt(135);   // 02:15 — the minute never existed
    QTRY_VERIFY(draftBlock());
    QVERIFY(qAbs(draftBlock()->y() - 180 / 60.0 * 44.0) < 1.0);   // sits on 03:00
    QTest::keyClick(window, Qt::Key_Return);                      // empty title: nothing yet
    QTest::qWait(50);
    typeText(window, "Fruehling");
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(!draftBlock());
    const auto spring = findRow(planner.tasks(), "title", "Fruehling");
    QVERIFY(!spring.isEmpty());
    QCOMPARE(spring.value("clock").toString(), QStringLiteral("03:00"));

    // Autumn 2026-10-25: the repeated hour exists twice on the wall clock — the click is
    // taken as-is and keeps its full standard span.
    window->setProperty("calendarDay", QStringLiteral("2026-10-25"));
    QTRY_COMPARE(column->property("day").toString(), QStringLiteral("2026-10-25"));
    clickAt(150);   // 02:30 — exists twice, still valid
    QTRY_VERIFY(draftBlock());
    QVERIFY(qAbs(draftBlock()->y() - 150 / 60.0 * 44.0) < 1.0);
    typeText(window, "Herbst");
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(!draftBlock());
    const auto autumn = findRow(planner.tasks(), "title", "Herbst");
    QVERIFY(!autumn.isEmpty());
    QCOMPARE(autumn.value("clock").toString(), QStringLiteral("02:30"));

    // Midnight edge: a draft at 23:40 truncates its span visibly to the day's end.
    clickAt(1420);
    QTRY_VERIFY(draftBlock());
    QVERIFY(qAbs(draftBlock()->height() - qMax(16.0, 20 / 60.0 * 44.0)) < 1.0);
    typeText(window, "Mitternacht");
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(!draftBlock());
    QCOMPARE(findRow(planner.tasks(), "title", "Mitternacht").value("estimate").toInt(), 20);

    // Under five minutes of day left there is nothing to plan: no draft, no write.
    const auto tasksBefore = planner.tasks().size();
    clickAt(1439);   // snaps down onto the very edge — zero minutes remain
    QTest::qWait(150);
    QVERIFY(!draftBlock());
    QCOMPARE(planner.tasks().size(), tasksBefore);
}

// --- issue #35 phase 2 (M3): colour tag edits must reach the sync path -----

void Regressions::colorTagRenameCarriesHlcStamp()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());

    // Sync captures changes by their HLC stamp — without updated_at on the
    // table, a tag rename is invisible to every other device forever.
    QVERIFY2(tableColumns(path, "color_tags").contains("updated_at"),
             "color_tags must carry updated_at so renames reach sync");

    const auto tagRow = [&](const QString &name) {
        for (const auto &entry : rawRows(path, "SELECT color,name,updated_at AS u FROM color_tags"))
            if (entry.toMap().value("name").toString() == name)
                return entry.toMap();
        return QVariantMap{};
    };

    // A freshly set tag carries an epoch stamp …
    QVERIFY(planner.setColorTag("#e05d5d", "Focus"));
    const auto created = tagRow("Focus");
    QVERIFY(!created.isEmpty());
    QVERIFY(created.value("u").toLongLong() > 1'000'000'000'000LL);

    // … and renaming it advances the global HLC and restamps the row.
    const qint64 hlcBefore = rawScalar(path, "SELECT value AS v FROM sync_meta WHERE key='hlc'", "v");
    QVERIFY(planner.setColorTag("#e05d5d", "Deep Work"));
    const qint64 hlcAfter = rawScalar(path, "SELECT value AS v FROM sync_meta WHERE key='hlc'", "v");
    QVERIFY2(hlcAfter > hlcBefore, "renaming a colour tag must bump the HLC");
    const auto renamed = tagRow("Deep Work");
    QVERIFY(!renamed.isEmpty());
    QVERIFY(renamed.value("u").toLongLong() >= hlcAfter);

    // Migration in phase-1 style: tags of an older database get backfilled.
    QVERIFY(execute(path, "ALTER TABLE color_tags DROP COLUMN updated_at"));
    QVERIFY(execute(path, "PRAGMA user_version = 7"));
    {
        Planner reopened(path);
        QVERIFY2(reopened.ready(), qPrintable(reopened.error()));
    }
    QCOMPARE(static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version")), headSchemaVersion());
    const auto migrated = tagRow("Deep Work");
    QVERIFY(!migrated.isEmpty());
    QVERIFY2(migrated.value("u").toLongLong() > 1'000'000'000'000LL,
             "existing tags must be backfilled with the migration instant");

    // And the app keeps working on the migrated database.
    QVERIFY(planner.setColorTag("#3fa7d6", "Admin"));
    QCOMPARE(planner.colorTags().size(), 2);
}

// --- issue #34: sync foundation (HLC stamps, explicit ids, tombstones, sort key) -----

void Regressions::syncMigrationFromFiveAndSix()
{
    const int head = headSchemaVersion();
    QVERIFY2(head >= 7, "the schema head must be v7 or later for this test to prove anything");
    for (const int from : {5, 6}) {
        QTemporaryDir directory;
        const auto path = directory.filePath("planner.sqlite3");
        QVERIFY2(createLegacySchema(path, from), qPrintable(QStringLiteral("fixture v%1").arg(from)));
        QCOMPARE(static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version")), from);

        Planner planner(path);
        QVERIFY2(planner.ready(), qPrintable(planner.error()));
        QCOMPARE(static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version")), head);

        // Every row survived with its original id — a future sync must not renumber data.
        QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM tasks", "n"), 3LL);
        QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM sessions", "n"), 1LL);
        QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM goals", "n"), 1LL);
        QCOMPARE(findRow(planner.tasks(), "id", 10).value("title").toString(), QString("Open task"));
        QCOMPARE(findRow(planner.goals(), "id", 7).value("title").toString(), QString("Ship legacy"));
        QCOMPARE(rawScalar(path, "SELECT id AS v FROM sessions LIMIT 1", "v"), 20LL);

        // The new columns exist on every synchronised table …
        const auto taskCols = tableColumns(path, "tasks");
        QVERIFY2(taskCols.contains("updated_at") && taskCols.contains("sort_key"),
                 qPrintable(QStringLiteral("v%1 tasks: %2").arg(from).arg(taskCols.join(','))));
        for (const QString &table : {QStringLiteral("goals"), QStringLiteral("sessions")})
            QVERIFY2(tableColumns(path, table).contains("updated_at"),
                     qPrintable(table + " lacks updated_at"));
        QVERIFY(tableColumns(path, "tombstones").contains("deleted_hlc"));

        // … and were backfilled with the migration instant (epoch milliseconds).
        const qint64 migrated = rawScalar(path, "SELECT updated_at AS v FROM tasks WHERE id=10", "v");
        QVERIFY2(migrated > 1'000'000'000'000LL, "backfill must be epoch milliseconds");
        QCOMPARE(rawScalar(path, "SELECT updated_at AS v FROM goals WHERE id=7", "v"), migrated);
        QCOMPARE(rawScalar(path, "SELECT updated_at AS v FROM sessions WHERE id=20", "v"), migrated);

        // sort_key was seeded from the old rank, so the visible order is unchanged:
        // open before done, then by rank.
        QCOMPARE(rawScalar(path, "SELECT sort_key AS v FROM tasks WHERE id=10", "v"), 0LL);
        QCOMPARE(rawScalar(path, "SELECT sort_key AS v FROM tasks WHERE id=11", "v"), 1LL);
        QStringList order;
        for (const auto &entry : planner.tasks())
            order << QString::number(entry.toMap().value("id").toInt());
        QCOMPARE(order, QStringList({"10", "11"}));

        // The per-table id counters and the HLC seed are in place.
        for (const QString &key : {QStringLiteral("next_id:tasks"), QStringLiteral("next_id:goals"),
                                   QStringLiteral("next_id:sessions"), QStringLiteral("hlc")})
            QVERIFY2(!rawRows(path, "SELECT value AS v FROM sync_meta WHERE key='" + key + "'").isEmpty(),
                     qPrintable(key + " missing from sync_meta"));

        // And the upgraded database keeps working normally.
        QVERIFY(planner.saveTask(0, {{"title", "Added after upgrade"}, {"day", planner.today()}}));
        QVERIFY(findRow(planner.tasks(), "title", "Added after upgrade").value("id").toInt() > 0);
    }
}

void Regressions::explicitIdsAvoidForeignCollision()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());

    QVERIFY(planner.saveTask(0, {{"title", "First"}}));
    QVERIFY(planner.saveGoal(0, "North", "", "#809950", ""));
    const auto first = findRow(planner.tasks(), "title", "First");
    QVERIFY2(first.value("id").toInt() > 0, "ids must stay in the positive rowid range (0 means 'new')");

    // The new id comes from the per-table counter — not from SQLite's rowid.
    const qint64 nextTask = rawScalar(path, "SELECT value AS v FROM sync_meta WHERE key='next_id:tasks'", "v");
    QVERIFY2(nextTask > 0, "a per-table id counter must exist");
    QVERIFY(planner.saveTask(0, {{"title", "Counter child"}}));
    const int counterChild = findRow(planner.tasks(), "title", "Counter child").value("id").toInt();
    QCOMPARE(counterChild, static_cast<int>(nextTask));
    QCOMPARE(rawScalar(path, "SELECT value AS v FROM sync_meta WHERE key='next_id:tasks'", "v"), nextTask + 1);

    // A row from a foreign device's id range sits in every table. The next local
    // INSERT must not land on it — max(rowid)+1 would.
    const int foreign = 900000001;
    QVERIFY(execute(path, QStringLiteral("INSERT INTO tasks (id,title,notes,estimate,priority,repeat) "
                                         "VALUES (%1,'Foreign task','',0,0,0)").arg(foreign)));
    QVERIFY(execute(path, QStringLiteral("INSERT INTO goals (id,title) VALUES (%1,'Foreign goal')").arg(foreign)));
    QVERIFY(execute(path, QStringLiteral("INSERT INTO sessions (id,task,started,ended) VALUES (%1,%2,1767596400,1767600000)")
                             .arg(foreign).arg(first.value("id").toInt())));

    QVERIFY(planner.saveTask(0, {{"title", "Local after foreign"}}));
    const auto local = findRow(planner.tasks(), "title", "Local after foreign");
    QVERIFY2(local.value("id").toInt() != foreign, "the task counter must skip the foreign id");
    QCOMPARE(rawScalar(path, QStringLiteral("SELECT COUNT(*) AS n FROM tasks WHERE id=%1")
                           .arg(local.value("id").toInt()), "n"), 1LL);

    QVERIFY(planner.saveGoal(0, "Local goal", "", "#809950", ""));
    const auto localGoal = findRow(planner.goals(), "title", "Local goal");
    QVERIFY2(localGoal.value("id").toInt() != foreign, "the goal counter must skip the foreign id");

    // A session started on the new task also avoids the foreign id.
    QVERIFY(planner.startFocus(local.value("id").toInt()));
    const int sessionId = planner.active().value("sessionId").toInt();
    QVERIFY2(sessionId > 0 && sessionId != foreign, "the session counter must skip the foreign id");
    QCOMPARE(rawScalar(path, QStringLiteral("SELECT COUNT(*) AS n FROM sessions WHERE id=%1")
                           .arg(sessionId), "n"), 1LL);
    QVERIFY(planner.stopFocus());

    // No table holds duplicate ids.
    for (const char *table : {"tasks", "goals", "sessions"})
        QCOMPARE(rawScalar(path, QStringLiteral("SELECT COUNT(*) - COUNT(DISTINCT id) AS n FROM %1").arg(table), "n"), 0LL);
}

void Regressions::hlcBumpedOnEveryWritePath()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    const auto taskStamp = [&](int id) {
        return rawScalar(path, QStringLiteral("SELECT updated_at AS v FROM tasks WHERE id=%1").arg(id), "v");
    };

    QVERIFY(planner.saveTask(0, {{"title", "Edit me"}, {"day", planner.today()}}));
    const int editId = findRow(planner.tasks(), "title", "Edit me").value("id").toInt();
    qint64 seen = taskStamp(editId);
    QVERIFY2(seen > 1'000'000'000'000LL, "updated_at must be epoch milliseconds");

    // Edit through the full save path.
    QVERIFY(planner.saveTask(editId, {{"title", "Edited"}, {"day", planner.today()}}));
    QVERIFY2(taskStamp(editId) > seen, qPrintable(QStringLiteral("saveTask edit kept stamp %1").arg(seen)));
    seen = taskStamp(editId);

    // Edit through the detail path.
    QVERIFY(planner.updateTaskDetails(editId, {{"title", "Edited again"}}));
    QVERIFY2(taskStamp(editId) > seen, "updateTaskDetails must raise updated_at");
    seen = taskStamp(editId);

    // Move to another day.
    QVERIFY(planner.moveTask(editId, planner.shiftDay(planner.today(), 1)));
    QVERIFY2(taskStamp(editId) > seen, "moveTask must raise updated_at");
    seen = taskStamp(editId);

    // Issue #68: the calendar drag write-backs are sync-visible writes too.
    QVERIFY(planner.saveTask(0, {{"title", "Drag me"}, {"day", planner.today()}, {"clock", "10:00"},
                                 {"estimate", 30}}));
    const int dragged = findRow(planner.tasks(), "title", "Drag me").value("id").toInt();
    seen = taskStamp(dragged);
    QVERIFY(planner.setTaskClock(dragged, "10:30"));
    QVERIFY2(taskStamp(dragged) > seen, "setTaskClock must raise updated_at");
    seen = taskStamp(dragged);
    QVERIFY(planner.setTaskEstimate(dragged, 45));
    QVERIFY2(taskStamp(dragged) > seen, "setTaskEstimate must raise updated_at");
    seen = taskStamp(dragged);

    // Check-off raises the HLC and stamps completed_at.
    QVERIFY(planner.setDone(editId, true));
    QVERIFY2(taskStamp(editId) > seen, "checking off must raise updated_at");
    QVERIFY(rawScalar(path, QStringLiteral("SELECT completed_at AS v FROM tasks WHERE id=%1").arg(editId), "v") > 0);
    seen = taskStamp(editId);

    // Un-checking is a write too.
    QVERIFY(planner.setDone(editId, false));
    QVERIFY2(taskStamp(editId) > seen, "un-checking must raise updated_at");
    seen = taskStamp(editId);

    // Soft-delete raises the HLC and keeps the row with deleted=1.
    QVERIFY(planner.removeTask(editId));
    QVERIFY2(taskStamp(editId) > seen, "soft-delete must raise updated_at");
    QCOMPARE(rawScalar(path, QStringLiteral("SELECT deleted AS v FROM tasks WHERE id=%1").arg(editId), "v"), 1LL);

    // Starting and ending a session raises the session's HLC.
    QVERIFY(planner.saveTask(0, {{"title", "Focus me"}, {"day", planner.today()}}));
    const int focusId = findRow(planner.tasks(), "title", "Focus me").value("id").toInt();
    QVERIFY(planner.startFocus(focusId));
    const int sessionId = planner.active().value("sessionId").toInt();
    QVERIFY(sessionId > 0);
    const auto sessionStamp = [&]() {
        return rawScalar(path, QStringLiteral("SELECT updated_at AS v FROM sessions WHERE id=%1").arg(sessionId), "v");
    };
    const qint64 startedAt = sessionStamp();
    QVERIFY2(startedAt > 1'000'000'000'000LL, "sessions need an HLC stamp as well");
    QTest::qWait(5); // keep the two stamps unambiguously ordered
    QVERIFY(planner.stopFocus());
    QVERIFY2(sessionStamp() > startedAt, "ending a session must raise its updated_at");

    // Goal writes raise the goal's HLC.
    QVERIFY(planner.saveGoal(0, "Track", "", "#809950", ""));
    const int goalId = findRow(planner.goals(), "title", "Track").value("id").toInt();
    const auto goalStamp = [&]() {
        return rawScalar(path, QStringLiteral("SELECT updated_at AS v FROM goals WHERE id=%1").arg(goalId), "v");
    };
    qint64 goalSeen = goalStamp();
    QVERIFY(goalSeen > 1'000'000'000'000LL);
    QVERIFY(planner.saveGoal(goalId, "Track renamed", "", "#809950", ""));
    QVERIFY2(goalStamp() > goalSeen, "saveGoal edit must raise updated_at");
    goalSeen = goalStamp();
    QVERIFY(planner.archiveGoal(goalId, true));
    QVERIFY2(goalStamp() > goalSeen, "archiving a goal must raise updated_at");
}

void Regressions::hlcSurvivesReopenAndFutureClock()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    qint64 lastSeen = 0;
    {
        Planner planner(path);
        QVERIFY(planner.ready());
        QVERIFY(planner.saveTask(0, {{"title", "Before reopen"}}));
        lastSeen = rawScalar(path, "SELECT value AS v FROM sync_meta WHERE key='hlc'", "v");
        QVERIFY(lastSeen > 1'000'000'000'000LL);
    }

    // A clock that ran ahead (the stamp of a future sync peer) must be respected:
    // hlc = max(wall clock, last seen + 1), never simply the wall clock.
    const qint64 future = QDateTime::currentMSecsSinceEpoch() + 600'000;
    QVERIFY(execute(path, "UPDATE sync_meta SET value='" + QString::number(future) + "' WHERE key='hlc'"));

    Planner reopened(path);
    QVERIFY(reopened.ready());
    QVERIFY(reopened.saveTask(0, {{"title", "After reopen"}}));
    const int id = findRow(reopened.tasks(), "title", "After reopen").value("id").toInt();
    const qint64 stamp = rawScalar(path, QStringLiteral("SELECT updated_at AS v FROM tasks WHERE id=%1").arg(id), "v");
    QVERIFY2(stamp > future, qPrintable(QStringLiteral("expected a stamp past %1, got %2").arg(future).arg(stamp)));
    QVERIFY(rawScalar(path, "SELECT value AS v FROM sync_meta WHERE key='hlc'", "v") >= stamp);
}

void Regressions::tombstonesRecordHardDeletes()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    const auto tombstone = [&](const QString &table, const QString &id) {
        return rawRows(path, QStringLiteral(
            "SELECT deleted_hlc AS v FROM tombstones WHERE tbl='%1' AND id='%2'").arg(table, id));
    };

    // Removing a colour tag leaves "deleted at HLC x" behind.
    QVERIFY(planner.setColorTag("#ff0000", "Coral"));
    QVERIFY(!planner.colorTags().isEmpty());
    QVERIFY(planner.setColorTag("#ff0000", ""));
    const auto tagTomb = tombstone("color_tags", "#ff0000");
    QVERIFY2(!tagTomb.isEmpty(), "removing a colour tag must leave a tombstone");
    const qint64 tagHlc = tagTomb.first().toMap().value("v").toLongLong();
    QVERIFY(tagHlc > 1'000'000'000'000LL);
    QVERIFY(planner.colorTags().isEmpty());

    // Removing a goal leaves a tombstone; the row is gone from the app.
    QVERIFY(planner.saveGoal(0, "Retire", "", "#809950", ""));
    const int goalId = findRow(planner.goals(), "title", "Retire").value("id").toInt();
    QVERIFY(planner.removeGoal(goalId));
    const auto goalTomb = tombstone("goals", QString::number(goalId));
    QVERIFY2(!goalTomb.isEmpty(), "removing a goal must leave a tombstone");
    const qint64 goalHlc = goalTomb.first().toMap().value("v").toLongLong();
    QVERIFY(goalHlc > tagHlc); // strictly monotonic across operations
    QVERIFY(findRow(planner.goals(), "id", goalId).isEmpty());
    QCOMPARE(rawScalar(path, QStringLiteral("SELECT COUNT(*) AS n FROM goals WHERE id=%1").arg(goalId), "n"), 0LL);

    // Removing a time entry (a hard session delete) leaves a tombstone.
    QVERIFY(planner.saveTask(0, {{"title", "Measured"}, {"day", planner.today()}}));
    const int taskId = findRow(planner.tasks(), "title", "Measured").value("id").toInt();
    const auto loggedDay = planner.shiftDay(planner.today(), -1);
    QVERIFY(planner.saveTime(0, taskId, QString(), loggedDay, "12:00", 30, -1, false, 0));
    const auto entries = planner.timeEntries(loggedDay);
    QCOMPARE(entries.size(), 1);
    const int entryId = entries.first().toMap().value("id").toInt();
    QVERIFY(planner.removeTime(entryId));
    const auto sessionTomb = tombstone("sessions", QString::number(entryId));
    QVERIFY2(!sessionTomb.isEmpty(), "removing a time entry must leave a tombstone");
    QVERIFY(sessionTomb.first().toMap().value("v").toLongLong() > goalHlc);
    QVERIFY(planner.timeEntries(loggedDay).isEmpty());
}

void Regressions::taskWithSessionsNeverHardDeleted()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Has history"}, {"day", planner.today()}}));
    const int taskId = findRow(planner.tasks(), "title", "Has history").value("id").toInt();
    QVERIFY(planner.startFocus(taskId));
    QTest::qWait(5);
    QVERIFY(planner.stopFocus());

    QVERIFY(planner.removeTask(taskId));
    // The task survives as a soft delete …
    QCOMPARE(rawScalar(path, QStringLiteral("SELECT deleted AS v FROM tasks WHERE id=%1").arg(taskId), "v"), 1LL);
    // … its sessions are gone from the live table but visible to a future sync.
    QCOMPARE(rawScalar(path, QStringLiteral("SELECT COUNT(*) AS n FROM sessions WHERE task=%1").arg(taskId), "n"), 0LL);
    QVERIFY(!rawRows(path, QStringLiteral("SELECT id AS v FROM tombstones WHERE tbl='sessions'")).isEmpty());
}

void Regressions::sortKeyOrderStableAfterMove()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    for (const QString &title : {"Alpha", "Bravo", "Charlie", "Delta"})
        QVERIFY(planner.saveTask(0, {{"title", title}, {"day", planner.today()}}));

    const auto titles = [&]() {
        QStringList list;
        for (const auto &entry : planner.tasks()) {
            const auto task = entry.toMap();
            if (task.value("day").toString() == planner.today() && !task.value("done").toBool())
                list << task.value("title").toString();
        }
        return list;
    };
    const auto keys = [&]() {
        QVariantMap map;
        for (const auto &row : rawRows(path, "SELECT id AS i, sort_key AS k FROM tasks WHERE day IS NOT NULL"))
            map.insert(row.toMap().value("i").toString(), row.toMap().value("k"));
        return map;
    };
    const auto idOf = [&](const QString &title) {
        return findRow(planner.tasks(), "title", title).value("id").toInt();
    };

    QCOMPARE(titles(), QStringList({"Alpha", "Bravo", "Charlie", "Delta"}));
    QVariantMap before = keys();
    QVERIFY(!before.isEmpty());

    // Reorder Delta between Bravo and Charlie: the visible order follows …
    QVERIFY(planner.moveTask(idOf("Delta"), planner.today(), idOf("Bravo"), true));
    QCOMPARE(titles(), QStringList({"Alpha", "Bravo", "Delta", "Charlie"}));
    QVariantMap after = keys();
    const double deltaKey = after.value(QString::number(idOf("Delta"))).toDouble();
    QVERIFY2(deltaKey > before.value(QString::number(idOf("Bravo"))).toDouble()
                 && deltaKey < before.value(QString::number(idOf("Charlie"))).toDouble(),
             "the moved task must sit fractionally between its new neighbours");
    // … and only that one row was written — siblings keep their keys (no renumbering).
    for (const QString &title : {"Alpha", "Bravo", "Charlie"})
        QCOMPARE(after.value(QString::number(idOf(title))), before.value(QString::number(idOf(title))));

    // Move Alpha behind Charlie, then Bravo to the end of the day.
    before = after; // keys may have shifted for Delta in the first move — compare per step
    QVERIFY(planner.moveTask(idOf("Alpha"), planner.today(), idOf("Charlie"), true));
    QCOMPARE(titles(), QStringList({"Bravo", "Delta", "Charlie", "Alpha"}));
    after = keys();
    for (const QString &title : {"Bravo", "Delta", "Charlie"})
        QCOMPARE(after.value(QString::number(idOf(title))), before.value(QString::number(idOf(title))));
    QVERIFY(planner.moveTask(idOf("Bravo"), planner.today()));
    QCOMPARE(titles(), QStringList({"Delta", "Charlie", "Alpha", "Bravo"}));
}

// --- issue #35 phase 2 (M2): client sync engine -----------------------------------

namespace {

// Pair an engine with a local relay and wait for the result.
bool pairEngine(SyncEngine &engine, RelayServer &relay)
{
    QSignalSpy spy(&engine, &SyncEngine::pairFinished);
    engine.pair(QStringLiteral("http://127.0.0.1:%1").arg(relay.port()), relay.pairingCode(),
                QStringLiteral("test-device"));
    return spy.wait(5000) && spy.takeFirst().at(0).toBool();
}

// One full sync round (push, pull, apply, ack) — the timer loop's manual twin.
bool syncOnce(SyncEngine &engine)
{
    QSignalSpy spy(&engine, &SyncEngine::syncFinished);
    engine.syncNow();
    const bool ok = spy.wait(8000) && spy.takeFirst().at(0).toBool();
    if (!ok)
        qWarning() << "sync round failed:" << engine.errorText();
    return ok;
}

// Throwaway self-signed certificate (SAN IP:127.0.0.1), same recipe as the relay suite.
bool makeThrowawayCert(const QString &dir, const QString &base)
{
    QProcess gen;
    auto env = QProcessEnvironment::systemEnvironment();
    env.remove("LD_LIBRARY_PATH");
    env.remove("LIBRARY_PATH");
    gen.setProcessEnvironment(env);
    gen.start("openssl", {"req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                          "-addext", "subjectAltName=IP:127.0.0.1",
                          "-nodes", "-days", "1", "-subj", "/CN=aion-test",
                          "-keyout", dir + "/" + base + "-key.pem", "-out", dir + "/" + base + ".pem"});
    return gen.waitForFinished(15000) && gen.exitStatus() == QProcess::NormalExit && gen.exitCode() == 0;
}

// Minimal HTTP stub answering every request with a protocol mismatch (426).
struct MismatchStub
{
    QTcpServer server;
    MismatchStub()
    {
        QObject::connect(&server, &QTcpServer::newConnection, [this] {
            auto *sock = server.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock] {
                const QByteArray body = "{\"error\":\"protocol_mismatch\",\"server_protocol\":99}";
                sock->write("HTTP/1.1 426 Upgrade Required\r\nContent-Type: application/json\r\n"
                            "X-Aion-Sync-Protocol: 99\r\nContent-Length: " +
                            QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                sock->flush();
                sock->disconnectFromHost();
            }, Qt::SingleShotConnection);
        });
    }
};

// Count of synchronised rows, straight from the file — what a device really holds.
qint64 tableCount(const QString &path, const QString &table)
{
    return rawScalar(path, QStringLiteral("SELECT COUNT(*) AS c FROM %1").arg(table), "c");
}

} // namespace

void Regressions::syncDisabledLeavesEverythingAlone()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    SyncEngine engine(&planner);
    QCOMPARE(engine.state(), QStringLiteral("off"));
    QVERIFY(!engine.paired());

    // Everyday work proceeds untouched …
    QVERIFY(planner.saveTask(0, {{"title", "No server"}, {"day", planner.today()}}));
    QVERIFY(planner.setColorTag("#ff8800", "Urgent"));
    QCOMPARE(engine.state(), QStringLiteral("off"));

    // … and nothing of the sync machinery ever touches the database (criterion 5:
    // without a configured server Aion behaves exactly as before).
    QStringList names;
    for (const auto &entry : rawRows(path, "SELECT name FROM sqlite_master WHERE name LIKE 'sync\\_%' ESCAPE '\\'"))
        names << entry.toMap().value("name").toString();
    names.removeAll("sync_meta"); // the phase-1 config store — not a sync trace
    QVERIFY2(names.isEmpty(), qPrintable(names.join(", ")));
}

void Regressions::syncEndToEndTaskAppearsOnTheOtherDevice()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    Planner a(dirA.filePath("planner.sqlite3"));
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(b.ready());
    SyncEngine engineA(&a), engineB(&b);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(pairEngine(engineB, relay));

    QVERIFY(a.saveTask(0, {{"title", "Shared plan"}, {"day", a.today()}}));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));

    // Criterion 1: B shows A's task without any manual step.
    QCOMPARE(findRow(b.tasks(), "title", "Shared plan").value("title").toString(),
             QStringLiteral("Shared plan"));
    // And the buffer is empty again — ephemeral by model.
    QVERIFY(relay.statusJson().value("complete").toBool());
}

void Regressions::syncConsolidatesOfflineEditsWithoutDuplicates()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));
    Planner a(dirA.filePath("planner.sqlite3"));
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(b.ready());
    SyncEngine engineA(&a), engineB(&b);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(pairEngine(engineB, relay));

    // Shared starting point.
    QVERIFY(a.saveTask(0, {{"title", "Meeting"}, {"day", a.today()}}));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));

    // Both edit offline: B renames first and adds its own task …
    const int sharedOnB = findRow(b.tasks(), "title", "Meeting").value("id").toInt();
    QVERIFY(sharedOnB > 0);
    QVERIFY(b.saveTask(sharedOnB, {{"title", "B rename"}, {"day", b.today()}}));
    QVERIFY(b.saveTask(0, {{"title", "B own"}, {"day", b.today()}}));
    QTest::qWait(5); // distinct wall-clock instant for the later edit
    // … and A renames later, plus its own task.
    const int sharedOnA = findRow(a.tasks(), "title", "Meeting").value("id").toInt();
    QVERIFY(a.saveTask(sharedOnA, {{"title", "A rename"}, {"day", a.today()}}));
    QVERIFY(a.saveTask(0, {{"title", "A own"}, {"day", a.today()}}));

    // Consolidate: A pushes, B pulls and pushes back, A pulls B's creation.
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));
    QVERIFY(syncOnce(engineA));

    // Criterion 2: one consolidated state — the later rename wins (LWW),
    // both devices created their own rows without id collisions, no duplicates.
    QCOMPARE(findRow(a.tasks(), "title", "A rename").value("id").toInt(), sharedOnB);
    QCOMPARE(findRow(b.tasks(), "title", "A rename").value("id").toInt(), sharedOnB);
    QVERIFY(!findRow(a.tasks(), "title", "B own").isEmpty());
    QVERIFY(!findRow(b.tasks(), "title", "A own").isEmpty());
    QCOMPARE(tableCount(dirA.filePath("planner.sqlite3"), "tasks"), 3LL);
    QCOMPARE(tableCount(dirB.filePath("planner.sqlite3"), "tasks"), 3LL);
}

void Regressions::syncPropagatesHardDeletes()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));
    Planner a(dirA.filePath("planner.sqlite3"));
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(b.ready());
    SyncEngine engineA(&a), engineB(&b);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(pairEngine(engineB, relay));

    QVERIFY(a.saveGoal(0, "Retire", "", "#809950", ""));
    QVERIFY(a.setColorTag("#ff0000", "Coral"));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));
    QCOMPARE(findRow(b.goals(), "title", "Retire").value("title").toString(), QStringLiteral("Retire"));

    // Criterion 3: hard deletes travel as tombstones and remove the row everywhere.
    const int goalOnA = findRow(a.goals(), "title", "Retire").value("id").toInt();
    QVERIFY(goalOnA > 0);
    QVERIFY(a.removeGoal(goalOnA));
    QVERIFY(a.setColorTag("#ff0000", ""));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));

    QVERIFY(findRow(b.goals(), "title", "Retire").isEmpty());
    for (const auto &tag : b.colorTags())
        QVERIFY(tag.toMap().value("color").toString() != QStringLiteral("#ff0000"));
}

void Regressions::syncSessionRulesCloseOnlyAndInfoChannel()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));
    Planner a(dirA.filePath("planner.sqlite3"));
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(b.ready());
    SyncEngine engineA(&a), engineB(&b);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(pairEngine(engineB, relay));

    QVERIFY(a.saveTask(0, {{"title", "Deep"}, {"day", a.today()}}));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));
    const int task = findRow(b.tasks(), "title", "Deep").value("id").toInt();
    QVERIFY(task > 0);

    // A closed session travels and counts into B's bookings (criterion 4).
    QVERIFY(a.startFocus(task));
    const int session = a.active().value("sessionId").toInt();
    QTest::qWait(5);
    QVERIFY(a.stopCurrentFocus(session));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));
    QCOMPARE(b.loggedSessions(task).size(), 1);

    // Re-opening on the sender must never travel (unique one_focus trap): wipe
    // ended away with a raw write and bump past B's stamp.
    const auto pathA = dirA.filePath("planner.sqlite3");
    QVERIFY(execute(pathA, QStringLiteral(
        "UPDATE sessions SET ended=NULL, updated_at=(SELECT CAST(value AS INTEGER) FROM sync_meta WHERE key='hlc')+1000000 WHERE id=%1").arg(session)));
    QVERIFY(syncOnce(engineA)); // the open session must not be pushed …
    QVERIFY(syncOnce(engineB)); // … so B keeps it closed

    QCOMPARE(tableCount(dirB.filePath("planner.sqlite3"), "sessions"), 1LL);
    QVERIFY2(rawScalar(pathA, QStringLiteral("SELECT ended IS NULL AS v FROM sessions WHERE id=%1").arg(session), "v") == 1,
             "sender kept its reopen locally");

    // Rule 5: the open session is visible to others as reported info — never as a sync op.
    bool seenRunning = false;
    for (const auto &entry : relay.statusJson().value("devices").toArray()) {
        const auto row = entry.toObject();
        if (row.contains("running_task")) {
            QCOMPARE(row.value("running_task").toDouble(), static_cast<double>(task));
            seenRunning = true;
        }
    }
    QVERIFY2(seenRunning, "running session must appear on the info channel");
}

void Regressions::planListOrderInUi()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    for (const QString &title : {"One", "Two", "Three"})
        QVERIFY(planner.saveTask(0, {{"title", title}, {"day", planner.today()}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QVERIFY(preferences.save("reduceMotion", true));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    window->resize(1000, 760);
    QVERIFY(QTest::qWaitForWindowActive(window));

    // The rendered card order on the plan page is the model's order — that is what
    // criterion 5 promises the user after the switch to the sort key.
    const auto renderedOrder = [&]() {
        QList<QPair<qreal, QString>> cards;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            const QVariant task = item->property("task");
            if (item->isVisible() && task.canConvert<QVariantMap>() && !task.toMap().isEmpty()
                && task.toMap().contains(QStringLiteral("title")))
                cards.append({item->mapToScene(QPointF(0, 0)).y(), task.toMap().value("title").toString()});
            for (auto *child : item->childItems())
                walk(child);
        };
        walk(window->contentItem());
        std::sort(cards.begin(), cards.end(), [](const auto &left, const auto &right) { return left.first < right.first; });
        QStringList titles;
        for (const auto &card : cards)
            if (QStringList({"One", "Two", "Three"}).contains(card.second))
                titles << card.second;
        return titles;
    };
    QTRY_COMPARE(renderedOrder(), QStringList({"One", "Two", "Three"}));

    // Drag-equivalent reorder (the same moveTask the drop handler calls) reorders the UI.
    const int one = findRow(planner.tasks(), "title", "One").value("id").toInt();
    const int three = findRow(planner.tasks(), "title", "Three").value("id").toInt();
    QVERIFY(planner.moveTask(one, planner.today(), three, true));
    QTRY_COMPARE(renderedOrder(), QStringList({"Two", "Three", "One"}));
}

// Issue #55 class: the compact editor's inline goal rows and the command palette painted
// `parent.hovered || currentIndex === index`, so a pointer resting on one row next to a
// keyboard/selection highlight on another lit *two* rows at once. Exactly one fill may be
// painted in every state. Offscreen runs default ItemDelegate to hover-off, so the tests
// turn each delegate's own hover painting on — the desktop situation with hover effects
// enabled (QT_QUICK_CONTROLS_HOVER_ENABLED=1) must not decide whether the red shows.
void Regressions::editorGoalRowsSingleHighlight()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Alpha", "", "#a855f7", ""));
    QVERIFY(planner.saveGoal(0, "Beta", "", "#3b82f6", ""));
    QVERIFY(planner.saveGoal(0, "Gamma", "", "#22c55e", ""));
    QVERIFY(planner.saveTask(0, {{"title", "Draft"}}));
    const auto task = planner.tasks().first().toMap();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *taskEditor = qmlContext(window)->objectForName("taskEditor");
    QVERIFY(taskEditor);
    auto *capture = qmlContext(window)->objectForName("inboxCapture");
    QVERIFY(capture);
    auto *anchor = capture->property("field").value<QQuickItem *>();
    QVERIFY(anchor);

    // Open the editor anchored to the capture field — the compact popover with inline goal rows.
    QVERIFY(QMetaObject::invokeMethod(taskEditor, "showTask", QVariant(task), QVariant(""),
                                      QVariant::fromValue(anchor)));
    // The anchor sits right of a full-width field, which would push the popover offscreen;
    // pull it back to a fully visible spot (its x/y bindings clamp within the window).
    taskEditor->setProperty("anchorPosition", QPointF(240.0, 160.0));
    QTRY_VERIFY(taskEditor->property("compact").toBool());
    QTRY_VERIFY(taskEditor->property("visible").toBool());
    // onOpened may reset state once the enter transition finishes — wait it out first.
    QTRY_VERIFY_WITH_TIMEOUT(taskEditor->property("opened").toBool(), 3000);

    // Repeater delegates live in the *visual* tree only (docs pattern of
    // captureSuggestionScrollUnderRestingCursor), so walk childItems() from the window root;
    // the open dialog reparents its content to the overlay, which hangs under it.
    const auto collectRows = [window]() {
        QVector<QQuickItem *> rows;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
            if (it->objectName() == QLatin1String("goalChoiceRow") && it->isVisible())
                rows.append(it);
            for (auto *c : it->childItems())
                walk(c);
        };
        walk(window->contentItem());
        std::sort(rows.begin(), rows.end(), [](QQuickItem *a, QQuickItem *b) {
            return a->mapToScene(QPointF(0, 0)).y() < b->mapToScene(QPointF(0, 0)).y(); });
        return rows;
    };
    const auto painted = [](const QVector<QQuickItem *> &rows) {
        int n = 0;
        for (auto *row : rows) {
            auto *bg = qvariant_cast<QQuickItem *>(row->property("background"));
            if (bg && bg->property("color").value<QColor>().alpha() > 0)
                ++n;
        }
        return n;
    };
    auto *goalSelect = taskEditor->findChild<QQuickItem *>("goalSelect");
    QVERIFY(goalSelect);
    QTRY_VERIFY_WITH_TIMEOUT(collectRows().size() == 4, 2000); // "No goal" plus the three goals

    for (auto *row : collectRows())
        row->setProperty("hoverEnabled", true);

    // Select Beta, then rest the pointer on Alpha. Before the fix: fill under the cursor plus
    // fill on the selected row — painted=2, the two-rows-selected look from the issue report.
    goalSelect->setProperty("currentIndex", 2);
    QTRY_COMPARE(goalSelect->property("currentIndex").toInt(), 2);
    auto rows = collectRows();
    QTest::mouseMove(window, QPoint(5, 5)); // park outside first
    QTest::qWait(60);
    QTest::mouseMove(window, centerOf(rows.at(0)));
    QTest::mouseMove(window, centerOf(rows.at(0)) + QPoint(1, 0)); // nudge: guarantees a delivered enter
    QTRY_VERIFY(rows.at(0)->property("hovered").toBool()); // the red below is the defect, not a dead hover
    QTest::qWait(250); // let any color crossfade settle before counting
    QCOMPARE(painted(collectRows()), 1);

    // Hover the selected row itself: one highlight.
    rows = collectRows();
    QTest::mouseMove(window, centerOf(rows.at(2)));
    QTest::mouseMove(window, centerOf(rows.at(2)) + QPoint(1, 0)); // nudge for a delivered enter
    QTRY_VERIFY(rows.at(2)->property("hovered").toBool());
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);

    // Move the selection while the pointer rests on another row — arrows and hover must share
    // one state, never each paint their own.
    goalSelect->setProperty("currentIndex", 0);
    QTRY_COMPARE(goalSelect->property("currentIndex").toInt(), 0);
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);

    // Leaving the list hands the single fill back to the selection.
    QTest::mouseMove(window, QPoint(4, 4));
    QTRY_VERIFY(!rows.at(0)->property("hovered").toBool());
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);

    // The modal editor repeats the same row list (its own Repeater) — same rule there.
    QVERIFY(QMetaObject::invokeMethod(taskEditor, "close"));
    QTRY_VERIFY(!taskEditor->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(taskEditor, "showTask", QVariant(task), QVariant(""), QVariant()));
    QTRY_VERIFY(taskEditor->property("modalMode").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(taskEditor->property("opened").toBool(), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(collectRows().size() == 4, 2000);

    auto modalRows = collectRows();
    for (auto *row : modalRows)
        row->setProperty("hoverEnabled", true);
    goalSelect->setProperty("currentIndex", 2);
    QTRY_COMPARE(goalSelect->property("currentIndex").toInt(), 2);
    QTest::mouseMove(window, centerOf(collectRows().at(0)));
    QTest::mouseMove(window, centerOf(collectRows().at(0)) + QPoint(1, 0)); // nudge for enter
    QTRY_VERIFY(collectRows().at(0)->property("hovered").toBool());
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);

    // Selection moves under a resting pointer: still one fill.
    goalSelect->setProperty("currentIndex", 3);
    QTRY_COMPARE(goalSelect->property("currentIndex").toInt(), 3);
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);
}

void Regressions::commandPaletteSingleHighlight()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Draft"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));

    QTest::keyClick(window, Qt::Key_K, Qt::ControlModifier);
    auto *list = window->findChild<QQuickItem *>("commandList");
    QVERIFY(list);
    // onOpened resets currentIndex and grabs focus — it fires only when the enter transition
    // finishes, so drive nothing before it has (otherwise a late reset wipes test state).
    QTRY_VERIFY(window->findChild<QObject *>("commandPalette")->property("opened").toBool());

    const auto collectRows = [window]() {
        QVector<QQuickItem *> rows;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *it) {
            if (it->objectName() == QLatin1String("commandRow") && it->isVisible())
                rows.append(it);
            for (auto *c : it->childItems())
                walk(c);
        };
        walk(window->contentItem());
        std::sort(rows.begin(), rows.end(), [](QQuickItem *a, QQuickItem *b) {
            return a->mapToScene(QPointF(0, 0)).y() < b->mapToScene(QPointF(0, 0)).y(); });
        return rows;
    };
    const auto painted = [](const QVector<QQuickItem *> &rows) {
        int n = 0;
        for (auto *row : rows) {
            auto *bg = qvariant_cast<QQuickItem *>(row->property("background"));
            if (bg && bg->property("color").value<QColor>().alpha() > 0)
                ++n;
        }
        return n;
    };
    QTRY_VERIFY_WITH_TIMEOUT(collectRows().size() >= 3, 2000);
    QTRY_COMPARE(list->property("currentIndex").toInt(), 0);

    for (auto *row : collectRows())
        row->setProperty("hoverEnabled", true);

    // Real pointer motion moves the selection itself (Spotlight-style), so exactly one shared
    // state can ever paint a fill. Before the fix: hover painted its own highlight next to the
    // current-index fill — painted=2 while the cursor stayed on row 0.
    auto rows = collectRows();
    QTest::mouseMove(window, centerOf(rows.at(1)));
    QTRY_VERIFY(rows.at(1)->property("hovered").toBool());
    QTRY_COMPARE(list->property("currentIndex").toInt(), rows.at(1)->property("index").toInt());
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);

    // Arrow key while the pointer rests on the row it entered: the resting hover must not keep
    // its own fill next to the keyboard row.
    QTest::keyClick(window, Qt::Key_Down);
    QTRY_VERIFY(list->property("currentIndex").toInt() >= 2);
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);

    // Hover the cursor's own row: still exactly one.
    rows = collectRows();
    const int cursor = list->property("currentIndex").toInt();
    auto *cursorRow = rows.at(qMin(cursor, rows.size() - 1));
    QTest::mouseMove(window, centerOf(cursorRow) + QPoint(3, 0)); // real motion, same row
    QTRY_VERIFY(cursorRow->property("hovered").toBool());
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);

    // Leaving the list hands the single fill back to the selection.
    QTest::mouseMove(window, QPoint(4, 4));
    QTRY_VERIFY(!cursorRow->property("hovered").toBool());
    QTest::qWait(250);
    QCOMPARE(painted(collectRows()), 1);
}

void Regressions::syncFocusStateValidityAfterRemoteDelete()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));
    Planner a(dirA.filePath("planner.sqlite3"));
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(b.ready());
    SyncEngine engineA(&a), engineB(&b);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(pairEngine(engineB, relay));

    QVERIFY(a.saveTask(0, {{"title", "Doomed"}, {"day", a.today()}}));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));
    const int doomed = findRow(a.tasks(), "title", "Doomed").value("id").toInt();

    // A focuses the task; B deletes it meanwhile.
    QVERIFY(a.startFocus(doomed));
    const int doomedOnB = findRow(b.tasks(), "title", "Doomed").value("id").toInt();
    QVERIFY(b.removeTask(doomedOnB));
    QVERIFY(syncOnce(engineB));

    // Rule 6: after applying, A's focus_state must not keep the invalid id.
    QVERIFY(syncOnce(engineA));
    QVERIFY2(a.active().isEmpty() || a.active().value("task").toInt() != doomed,
             "focus_state must drop a task id that sync invalidated");
}

void Regressions::syncRefusesProtocolMismatch()
{
    MismatchStub stub;
    QVERIFY(stub.server.listen(QHostAddress(QHostAddress::SpecialAddress::LocalHost), 0));
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    SyncEngine engine(&planner);

    // Criterion 6: a mismatching protocol version blocks pairing with a clear message.
    QSignalSpy spy(&engine, &SyncEngine::pairFinished);
    engine.pair(QStringLiteral("http://127.0.0.1:%1").arg(stub.server.serverPort()), "123456", "x");
    QVERIFY(spy.wait(5000));
    const auto args = spy.takeFirst();
    QVERIFY(!args.at(0).toBool());
    QVERIFY2(args.at(1).toString().contains("protocol", Qt::CaseInsensitive), qPrintable(args.at(1).toString()));
    QCOMPARE(engine.state(), QStringLiteral("error"));
    QVERIFY(!engine.paired());
}

void Regressions::syncTlsPinningRejectsDifferentCertificate()
{
    if (!QSslSocket::supportsSsl())
        QSKIP("no TLS backend on this machine");
    QTemporaryDir relayDir, directory, certDir;
    QVERIFY(makeThrowawayCert(certDir.path(), "one"));
    QVERIFY(makeThrowawayCert(certDir.path(), "two"));

    RelayServer *first = new RelayServer;
    QVERIFY(first->start(relayDir.path(), "127.0.0.1", 0,
                         certDir.filePath("one.pem"), certDir.filePath("one-key.pem")));
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    SyncEngine engine(&planner);

    // Pairing over TLS pins the certificate (trust-on-first-use) …
    QSignalSpy spy(&engine, &SyncEngine::pairFinished);
    engine.pair(QStringLiteral("https://127.0.0.1:%1").arg(first->port()), first->pairingCode(), "x");
    QVERIFY(spy.wait(8000));
    QVERIFY2(spy.takeFirst().at(0).toBool(), "pairing over TLS with the shown code must succeed");
    QVERIFY(syncOnce(engine)); // … and later rounds work against the pinned certificate.

    // Criterion 6: a different certificate (impostor) is rejected, loudly.
    // The original relay must truly die — QNAM would otherwise reuse its live
    // keep-alive connection and never see the impostor's handshake.
    const quint16 port = first->port();
    delete first;
    QTest::qWait(50);
    RelayServer second;
    QVERIFY(second.start(relayDir.path(), "127.0.0.1", port,
                         certDir.filePath("two.pem"), certDir.filePath("two-key.pem")));
    QVERIFY(!syncOnce(engine));
    QVERIFY2(engine.errorText().contains("certificate", Qt::CaseInsensitive), qPrintable(engine.errorText()));
}

void Regressions::syncBelowPurgeFloorDemandsBootstrap()
{
    QTemporaryDir relayDir, dirA, dirB, dirC;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));
    Planner a(dirA.filePath("planner.sqlite3"));
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(b.ready());
    SyncEngine engineA(&a), engineB(&b);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(pairEngine(engineB, relay));

    // One change, fully synced — the ephemeral server purges it (floor moves up).
    QVERIFY(a.saveTask(0, {{"title", "Gone from buffer"}, {"day", a.today()}}));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));
    QVERIFY(relay.statusJson().value("complete").toBool());

    // A freshly paired third device starts at cursor 0 behind the purge floor:
    // never silently skip deltas — demand an explicit bootstrap instead.
    Planner c(dirC.filePath("planner.sqlite3"));
    QVERIFY(c.ready());
    SyncEngine engineC(&c);
    QVERIFY(pairEngine(engineC, relay));
    QVERIFY(!syncOnce(engineC));
    QVERIFY2(engineC.errorText().contains("bootstrap", Qt::CaseInsensitive), qPrintable(engineC.errorText()));
}

// Issue #60 acceptance (a): pairing a device that already has an inventory against an EMPTY
// relay must seed that inventory into the dirty ledger — one transaction, each row with its
// own HLC stamp — so it flows over the existing push/pull path like any other op. Before the
// fix installLedger only installs triggers and startRound/pushBatch read nothing but the
// ledger: the second device stayed empty forever.
void Regressions::syncSeedsExistingInventoryIntoEmptyRelay()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    // A worked long before sync existed: tasks, a goal and a colour tag, all unpaired.
    Planner a(dirA.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(a.saveTask(0, {{"title", "Fahrrad reparieren"}, {"day", a.today()}}));
    QVERIFY(a.saveTask(0, {{"title", "Steuererklaerung abgeben"}, {"day", a.today()}}));
    QVERIFY(a.saveGoal(0, "Werkstattkram", "", "#ff8800", ""));
    QVERIFY(a.setColorTag("#ff8800", "Wichtig"));

    SyncEngine engineA(&a);
    QVERIFY(pairEngine(engineA, relay)); // empty relay → the inventory enters the ledger here

    // The freshly paired laptop catches up: every legacy row arrives as a normal op.
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(b.ready());
    SyncEngine engineB(&b);
    QVERIFY(pairEngine(engineB, relay));
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));

    QVERIFY2(!findRow(b.tasks(), "title", "Fahrrad reparieren").isEmpty(),
             "legacy task 1 never reached the second device");
    QVERIFY2(!findRow(b.tasks(), "title", "Steuererklaerung abgeben").isEmpty(),
             "legacy task 2 never reached the second device");
    QCOMPARE(tableCount(dirB.filePath("planner.sqlite3"), "tasks"), qint64(2));
    QCOMPARE(tableCount(dirB.filePath("planner.sqlite3"), "goals"), qint64(1));
    QCOMPARE(tableCount(dirB.filePath("planner.sqlite3"), "color_tags"), qint64(1));

    // The ledger drains — the seed was ops, not a one-off copy.
    QVERIFY(syncOnce(engineA));
    QCOMPARE(engineA.pendingCount(), 0);
}

// Issue #60 acceptance (b): a device with its own inventory pairing to an already POPULATED
// relay must surface the situation instead of syncing half of it silently: pairing still
// succeeds, but the engine sets a visible flag and the pre-pairing rows are never uploaded.
void Regressions::syncWarnsWhenOwnDataMeetsPopulatedRelay()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    // The server side is already in use: A pairs into the empty relay and seeds its data.
    Planner a(dirA.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(a.saveTask(0, {{"title", "Server-Kopie"}, {"day", a.today()}}));
    SyncEngine engineA(&a);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(syncOnce(engineA));

    // B arrives with its own pre-pairing inventory and pairs into the populated relay.
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(b.ready());
    QVERIFY(b.saveTask(0, {{"title", "Lokale Altlast"}, {"day", b.today()}}));
    SyncEngine engineB(&b);
    QVERIFY(pairEngine(engineB, relay)); // pairing itself must not fail — the notice is the point

    // The visible signal the settings section renders (engine property, red before the fix).
    QVERIFY2(engineB.property("existingDataHeldBack").toBool(),
             "pairing own data to a populated relay stayed silent");
    QVERIFY(!engineA.property("existingDataHeldBack").toBool()); // A paired into an empty one

    // No silent upload: B's legacy row must never travel, in either direction.
    QVERIFY(syncOnce(engineB));
    QVERIFY(syncOnce(engineA));
    QVERIFY2(findRow(a.tasks(), "title", "Lokale Altlast").isEmpty(),
             "the second device's pre-pairing inventory was uploaded anyway");
    QCOMPARE(tableCount(dirA.filePath("planner.sqlite3"), "tasks"), qint64(1));
}

// Issue #60 acceptance (c), the collision trap: two devices with separate histories pair to
// one relay (A first into an empty one, B second into a populated one). Editing B's legacy
// row after pairing must NOT silently overwrite A's same-numbered row via row_id + LWW —
// B's held-back inventory never goes on the wire, and both sides keep their own rows.
void Regressions::syncTwoPopulatedDevicesNeverOverwriteSilently()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    Planner a(dirA.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(a.saveTask(0, {{"title", "Alpha auf A"}, {"day", a.today()}})); // row id 1 on A
    SyncEngine engineA(&a);
    QVERIFY(pairEngine(engineA, relay)); // empty → seeded
    QVERIFY(syncOnce(engineA));

    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(b.ready());
    QVERIFY(b.saveTask(0, {{"title", "Beta auf B"}, {"day", b.today()}})); // same row id on B
    SyncEngine engineB(&b);
    QVERIFY(pairEngine(engineB, relay)); // populated + own data → notice, nothing seeded

    // The trap: the user edits B's legacy row after pairing — triggers fire for it.
    const int betaId = findRow(b.tasks(), "title", "Beta auf B").value("id").toInt();
    QVERIFY(betaId > 0);
    QVERIFY(b.saveTask(betaId, {{"title", "Beta auf B bearbeitet"}}));
    QVERIFY(syncOnce(engineB));
    QVERIFY(syncOnce(engineA));

    // Neither side may lose a row silently: A keeps its Alpha, B keeps its edited Beta.
    QVERIFY2(!findRow(a.tasks(), "title", "Alpha auf A").isEmpty(),
             "B's legacy edit silently overwrote A's same-id task");
    QVERIFY2(!findRow(b.tasks(), "title", "Beta auf B bearbeitet").isEmpty(),
             "B lost its own edited legacy row");

    // The collision case is only survivable because the notice tells the user about it.
    QVERIFY2(engineB.property("existingDataHeldBack").toBool(),
             "the collision case must carry the visible notice");
}

// Issue #60 review finding 4: a crash between writing sync_holdback and committing its config
// flag leaves the table filled while the flag reads false — pushBatch only consults the table
// when heldBack is set, so pre-pairing edits would travel with no warning. A rebuilt engine
// must derive hold-back from the table contents, not trust the flag alone.
void Regressions::syncHeldBackFlagIsDerivedFromTableAfterCrash()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    Planner a(dirA.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(a.saveTask(0, {{"title", "Server-Kopie"}, {"day", a.today()}}));
    SyncEngine engineA(&a);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(syncOnce(engineA));

    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(b.ready());
    QVERIFY(b.saveTask(0, {{"title", "Lokale Altlast"}, {"day", b.today()}}));
    SyncEngine engineB(&b);
    QVERIFY(pairEngine(engineB, relay));
    QVERIFY(engineB.property("existingDataHeldBack").toBool());

    // Simulate the crash window: only the config commit is lost — the table keeps its rows.
    const auto pathB = dirB.filePath("planner.sqlite3");
    QVERIFY(execute(pathB, "UPDATE sync_meta SET value='0' WHERE key='sync.held_back'"));
    QVERIFY(tableCount(pathB, "sync_holdback") > 0);

    // A fresh engine over the same database must see through the lost flag.
    SyncEngine rebuilt(&b);
    QVERIFY2(rebuilt.property("existingDataHeldBack").toBool(),
             "table filled but flag lost — edits of legacy rows would go on the wire unheld");
}

// Issue #60 review finding 3: if markHeldBack() fails (BEGIN IMMEDIATE/COMMIT error), pairing
// must not claim "existing local data stays on this device" while nothing is actually held.
// The injection pre-installs sync_holdback with a row-rejecting CHECK, so the marking fails
// deterministically (a RAISE(ABORT) trigger body would be the cleaner cut, but Qt's QSQLITE
// driver rejects multi-statement trigger bodies through QSqlQuery::exec).
void Regressions::syncReportsWhenHoldbackCannotBeMarked()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    Planner a(dirA.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(a.saveTask(0, {{"title", "Server-Kopie"}, {"day", a.today()}}));
    SyncEngine engineA(&a);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(syncOnce(engineA));

    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(b.ready());
    QVERIFY(b.saveTask(0, {{"title", "Lokale Altlast"}, {"day", b.today()}}));
    SyncEngine engineB(&b);

    // Pre-create the hold-back table with a constraint that rejects every row: pair()'s
    // installLedger keeps an existing table (CREATE IF NOT EXISTS), so markHeldBack's
    // INSERT fails deterministically once the /status answer arrives.
    const auto pathB = dirB.filePath("planner.sqlite3");
    QVERIFY(execute(pathB,
        "CREATE TABLE sync_holdback(tbl TEXT CHECK(0), row_id TEXT, PRIMARY KEY(tbl,row_id))"));

    QSignalSpy spy(&engineB, &SyncEngine::pairFinished);
    engineB.pair(QStringLiteral("http://127.0.0.1:%1").arg(relay.port()), relay.pairingCode(),
                 QStringLiteral("test-device"));
    QVERIFY(spy.wait(5000));
    const QString message = spy.takeFirst().at(1).toString();

    // Nothing was held — so the pairing message must not promise protection, and a visible
    // error (the red text in the paired section) must say so. Red before the fix: the calm
    // "stays on this device" wording arrives with an empty errorText.
    QVERIFY2(!engineB.errorText().isEmpty(),
             "hold-back marking failed silently — no visible error at all");
    QVERIFY2(!message.contains(QStringLiteral("stays on this device")),
             qPrintable(QStringLiteral("claims protection that was never installed: %1").arg(message)));
    QVERIFY(!engineB.property("existingDataHeldBack").toBool()); // honestly unheld
}

// Issue #63: the honest error from finding 3 existed only as transient engine state — errorText
// renders solely at state=="error", which never happens here, and pairMessage lives in the unpaired
// column that hides once paired. "Neither held back nor announced" was invisible again. The failure
// therefore needs its own persisted flag the settings section can render: set when marking fails,
// stored so a restart keeps it, cleared by unpair(). Red before the fix: no such property exists,
// nothing survives a restart, and only the calm paired status line shows.
void Regressions::syncHoldbackFailureSurvivesRestart()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    Planner a(dirA.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(a.saveTask(0, {{"title", "Server-Kopie"}, {"day", a.today()}}));
    SyncEngine engineA(&a);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(syncOnce(engineA));

    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(b.ready());
    QVERIFY(b.saveTask(0, {{"title", "Lokale Altlast"}, {"day", b.today()}}));
    SyncEngine engineB(&b);

    // The deterministic marking failure from syncReportsWhenHoldbackCannotBeMarked: a CHECK(0)
    // table rejects every hold-back row, so markHeldBack() rolls back and returns false.
    const auto pathB = dirB.filePath("planner.sqlite3");
    QVERIFY(execute(pathB,
        "CREATE TABLE sync_holdback(tbl TEXT CHECK(0), row_id TEXT, PRIMARY KEY(tbl,row_id))"));

    QSignalSpy spy(&engineB, &SyncEngine::pairFinished);
    engineB.pair(QStringLiteral("http://127.0.0.1:%1").arg(relay.port()), relay.pairingCode(),
                 QStringLiteral("test-device"));
    QVERIFY(spy.wait(5000));

    // The failure is visible as an engine state, not just a transient message (finding 3's errorText).
    QVERIFY2(!engineB.errorText().isEmpty(), "hold-back marking failed silently");
    QVERIFY2(engineB.property("holdbackFailed").toBool(),
             "the hold-back failure must be a rendered state on the engine, not only an error text");

    // And it is persisted — the whole point: after this session ends, the next one still knows.
    QCOMPARE(rawScalar(pathB,
               "SELECT COUNT(*) AS n FROM sync_meta WHERE key='sync.holdback_failed' AND value='1'", "n"), 1LL);

    // Survives a restart: a fresh engine over the same database must still report it.
    SyncEngine rebuilt(&b);
    QVERIFY2(rebuilt.property("holdbackFailed").toBool(),
             "the hold-back failure vanished over a restart — the silent state #60 closed is back");

    // Unpairing removes the pairing that produced it, notice included.
    rebuilt.unpair();
    QVERIFY(!rebuilt.property("holdbackFailed").toBool());
    QCOMPARE(rawScalar(pathB, "SELECT COUNT(*) AS n FROM sync_meta WHERE key='sync.holdback_failed'", "n"), 0LL);
}

// Issue #63 guard (carried from the PR #62 review): the persisted hold-back flag must commit in the
// same transaction as its rows — otherwise a failure can split table and flag again, exactly the
// crash window finding 4 closed. The injection makes only the 'sync.held_back'='1' write violate a
// deferred foreign key: the INSERT succeeds inside the transaction and COMMIT fails on it, so either
// flag and rows vanish together (flag in-transaction) or this test says where they ended up.
void Regressions::syncHeldBackFlagRollsBackWhenCommitFails()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));

    Planner a(dirA.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(a.saveTask(0, {{"title", "Server-Kopie"}, {"day", a.today()}}));
    SyncEngine engineA(&a);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(syncOnce(engineA));

    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(b.ready());
    QVERIFY(b.saveTask(0, {{"title", "Lokale Altlast"}, {"day", b.today()}}));
    SyncEngine engineB(&b);

    const auto pathB = dirB.filePath("planner.sqlite3");
    // sync_meta gains a deferred FK that fires only for the hold-back flag write: every other config
    // row keeps its NULL ref and passes. Planner already runs with PRAGMA foreign_keys=ON.
    QVERIFY(execute(pathB, "CREATE TABLE guard_parent(id TEXT PRIMARY KEY)"));
    QVERIFY(execute(pathB,
        "ALTER TABLE sync_meta ADD COLUMN ref TEXT REFERENCES guard_parent(id) DEFERRABLE INITIALLY DEFERRED"));
    QVERIFY(execute(pathB,
        "CREATE TRIGGER flag_guard AFTER INSERT ON sync_meta WHEN NEW.key='sync.held_back' AND NEW.value='1' "
        "BEGIN UPDATE sync_meta SET ref='missing-guard' WHERE key=NEW.key; END"));

    QSignalSpy spy(&engineB, &SyncEngine::pairFinished);
    engineB.pair(QStringLiteral("http://127.0.0.1:%1").arg(relay.port()), relay.pairingCode(),
                 QStringLiteral("test-device"));
    QVERIFY(spy.wait(5000));

    // The COMMIT failure must surface as the same honest error as any other marking failure …
    QVERIFY2(!engineB.errorText().isEmpty(),
             "the flag write escaped its transaction — COMMIT succeeded and nothing reported the split");
    // … and both halves of the marking are gone: rows rolled back with the flag they were paired with.
    QCOMPARE(rawScalar(pathB, "SELECT COUNT(*) AS n FROM sync_holdback", "n"), 0LL);
    QCOMPARE(rawScalar(pathB, "SELECT COUNT(*) AS n FROM sync_meta WHERE key='sync.held_back'", "n"), 0LL);
    QVERIFY(!engineB.property("existingDataHeldBack").toBool());
}

// Issue #55 class A: the GoalSelect popup (PreferencesView ×4, GoalEditor, TaskEditor's
// anchored goal picker) painted two rows at once — hovering row X lit it via
// ItemDelegate.hovered while an arrow key moved the ComboBox's highlightedIndex to Y, which
// then painted via `active` with the pointer still resting on X. This guard loads the real
// component and demands exactly one painted row after every hover/key mix; the TaskEditor
// goal ROWS (compact + modal repeaters) have their own guard from PR #56 (untouched).
// Red at rc4 (v0.1.6-rc4, 1518c11): hover row 1 + Down → painted=2, rowAlpha=[0,100,100,0,0].
void Regressions::goalSelectPopupSingleHighlight()
{
    // The component stands alone here: GoalSelect is a plain ComboBox needing no planner
    // context, exactly as PreferencesView and GoalEditor instantiate it. Loaded through the
    // resource import path so it is the shipped qrc:/GoalSelect.qml under test.
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    QQmlComponent component(&engine);
    component.setData(R"(import QtQuick
import QtQuick.Window
import "qrc:/"
Window { width: 420; height: 600; visible: true
  Column { anchors.fill: parent
    Item { width: 1; height: 150 }
    GoalSelect { objectName: "goalSelect"; width: 300; currentIndex: 0
      model: ["alpha","beta","gamma","delta","epsilon"] }
    Item { width: 1; height: 150 } } })", QUrl("qrc:/goalselect-single-highlight.qml"));
    if (component.isError())
        QFAIL(qPrintable(component.errorString()));
    auto *window = qobject_cast<QQuickWindow *>(component.create());
    QVERIFY(window);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *goalSelect = window->findChild<QQuickItem *>("goalSelect");
    QVERIFY(goalSelect);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(goalSelect));
    QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).size() == 5, 2000);
    armMenuHover(menuRows(window->contentItem()));
    QTest::qWait(300);

    // Opened with the remembered selection: exactly one row paints.
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Hover takes the ComboBox's highlightedIndex over (measured on Qt 6.8): still one.
    auto rows = menuRows(window->contentItem());
    QTest::mouseMove(window, centerOf(rows.at(2)));
    QTest::mouseMove(window, centerOf(rows.at(2)) + QPoint(1, 0)); // nudge: guarantees a delivered enter
    QTRY_VERIFY(rows.at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Arrow onto the next row while the pointer rests on the row it entered — GS-c2. Before
    // the fix: X keeps painting via `hovered` and Y starts painting via `active`.
    QTest::keyClick(window, Qt::Key_Down);
    QTRY_VERIFY(goalSelect->property("highlightedIndex").toInt() >= 3);
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Leaving the popup hands the single fill back to the selection.
    QTest::mouseMove(window, QPoint(4, 4));
    QTRY_VERIFY(!menuRows(window->contentItem()).at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);
}

// Issue #55 class B: menu popups that grab active focus on open painted two rows at once —
// the row at currentIndex paints via `isCurrentItem && view.activeFocus`, and a pointer
// resting on another row lights it via ItemDelegate.hovered. Guards both real call sites:
// appMenu (plain PlannerMenuItem delegates, strict one-paint) and goalFilters on Home
// (Loader-wrapped rows never see the attached view, so there is no keyboard-cursor fill at
// all — asserted as never more than one, with exactly one under hover).
// Red at rc4: focused list, hover another row → painted=2, rowAlpha=[100,0,100,0].
void Regressions::focusedMenuHoverSingleHighlight()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Alpha", "", "#a855f7", ""));
    QVERIFY(planner.saveGoal(0, "Beta", "", "#3b82f6", ""));
    QVERIFY(planner.saveGoal(0, "Gamma", "", "#22c55e", ""));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("home"))));
    QVERIFY(QTest::qWaitForWindowActive(window));

    // --- appMenu (top bar): plain delegates, list takes focus on open.
    auto *appMenu = window->findChild<QObject *>("appMenuPopup");
    QVERIFY(appMenu);
    QMetaObject::invokeMethod(appMenu, "open");
    QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).size() >= 4, 2000);
    armMenuHover(menuRows(window->contentItem()));
    QTest::qWait(300);

    // Opened and focused: the current row paints once.
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Pointer over another row while the list keeps focus and currentIndex — the defect.
    auto rows = menuRows(window->contentItem());
    QTest::mouseMove(window, centerOf(rows.at(2)));
    QTest::mouseMove(window, centerOf(rows.at(2)) + QPoint(1, 0)); // nudge: guarantees a delivered enter
    QTRY_VERIFY(rows.at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Leaving hands the single fill back to the focused current row.
    QTest::mouseMove(window, QPoint(4, 4));
    QTRY_VERIFY(!rows.at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    QMetaObject::invokeMethod(appMenu, "close");
    QTRY_VERIFY(!appMenu->property("visible").toBool());
    QTest::qWait(250);

    // --- goalFilters on Home: Loader-wrapped delegates (the attached ListView.view caveat),
    // opened through the real filter button. Qt 6 keeps Repeater delegates out of the QObject
    // tree (they hang off the visual parent only), so window->findChild cannot see into a
    // delegate; reach the section through the goal-work capture field the delegate registers
    // on the window at completion, and search from that ancestor instead.
    auto *goalField = window->property("goalCaptureField").value<QQuickItem *>();
    QVERIFY(goalField);
    QObject *goalCapture = goalField;
    while (goalCapture && !QString::fromUtf8(goalCapture->metaObject()->className()).contains(QLatin1String("QuickCapture")))
        goalCapture = goalCapture->parent();
    QVERIFY(goalCapture);
    // The capture and the filter button are siblings in the same "goal" section delegate.
    auto *filterButton = goalCapture->parent()
        ? goalCapture->parent()->findChild<QQuickItem *>("goalFilterButton") : nullptr;
    QVERIFY(filterButton);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(filterButton));
    auto *filters = window->findChild<QObject *>("goalFiltersPopup");
    QVERIFY(filters);
    QTRY_VERIFY(filters->property("visible").toBool());
    // "All goals" plus the three goals; the separator is not a PlannerMenuItem.
    QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).size() == 4, 2000);
    armMenuHover(menuRows(window->contentItem()));
    QTest::qWait(300);

    // Loader-wrapped rows never see the view's focus state (ListView.view is null inside a
    // sourceComponent — measured), so goalFilters shows no keyboard-cursor fill at all; that
    // predates #55. What must hold: exactly the hovered row paints, and nothing doubles.
    QVERIFY(paintedMenuRows(menuRows(window->contentItem())) <= 1);
    rows = menuRows(window->contentItem());
    QTest::mouseMove(window, centerOf(rows.at(2)));
    QTest::mouseMove(window, centerOf(rows.at(2)) + QPoint(1, 0)); // nudge: guarantees a delivered enter
    QTRY_VERIFY(rows.at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    QTest::mouseMove(window, QPoint(4, 4));
    QTRY_VERIFY(!rows.at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QVERIFY(paintedMenuRows(menuRows(window->contentItem())) <= 1);
}

// Issue #55 primary reproduction (owner report of 16.12.): typing "#" in the quick capture
// on Home or Inbox opens the project picker; selecting with hover + arrow keys mixed showed
// two projects selected at once. The rc4 guards measure this path through the delegate's
// `highlighted` flag only — this suite counts PAINTED rows (background alpha > 0) instead,
// across every mixed path: keys only, hover row X then an arrow away, an arrow back onto the
// hovered row, and the mouse resting while the list scrolls underneath it. Home's goal-work
// capture is the owner's exact scenario; Inbox shares the component but not its settings.
void Regressions::captureHashGoalPickerSingleHighlight()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    // More goals than the suggestion list shows, so navigation and the wheel really scroll
    // rows under a resting cursor (the #30 trap).
    const QStringList names = {"Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta",
                               "Eta", "Theta", "Iota", "Kappa", "Lambda", "Mu"};
    for (const auto &name : names)
        QVERIFY(planner.saveGoal(0, name, "", "#606067", ""));
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);

    const auto paintedNow = [window] { return paintedMenuRows(menuRows(window->contentItem())); };

    // One capture → one suggestion popup → the full mixed-path battery. The field comes from
    // outside; focus is forced so the picker opens regardless of what navigation focused.
    const auto runBattery = [&](QQuickItem *field, QObject *capture, const char *where) {
        QVERIFY2(field, where);
        field->forceActiveFocus();
        QTRY_VERIFY(window->activeFocusItem() == field);
        field->setProperty("text", QStringLiteral("#"));
        QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).size() >= 8, 2000);
        armMenuHover(menuRows(window->contentItem()));
        QTest::qWait(400);

        // Opened, nothing hovered: row 0 paints once.
        QCOMPARE(paintedNow(), 1);

        // Keys only — one painted row at every step.
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(capture->property("highlighted").toInt(), 1);
        QTest::qWait(300);
        QCOMPARE(paintedNow(), 1);

        // Hover row 4 (pointer takes the highlight), then an arrow away while it rests:
        // the resting hover must not keep its fill next to the keyboard row.
        auto rows = menuRows(window->contentItem());
        const QPoint rest = centerOf(rows.at(4));
        QTest::mouseMove(window, rest);
        QTest::mouseMove(window, rest + QPoint(1, 0)); // nudge: guarantees a delivered enter
        QTRY_COMPARE(capture->property("highlighted").toInt(), 4);
        QTest::qWait(250);
        QCOMPARE(paintedNow(), 1);
        QTest::keyClick(window, Qt::Key_Down);
        QTRY_COMPARE(capture->property("highlighted").toInt(), 5);
        QTest::qWait(300);
        QCOMPARE(paintedNow(), 1);

        // An arrow back onto the hovered row: the fill lands on it, nowhere else.
        QTest::keyClick(window, Qt::Key_Up);
        QTRY_COMPARE(capture->property("highlighted").toInt(), 4);
        QTest::qWait(300);
        QCOMPARE(paintedNow(), 1);

        // The mouse rests while the wheel scrolls new rows underneath it (flag semantics are
        // guarded by captureSuggestionScrollUnderRestingCursor — here: never two fills).
        auto *list = menuRows(window->contentItem()).first()->parentItem();
        while (list && !QString::fromLatin1(list->metaObject()->className())
                            .contains(QStringLiteral("ListView")))
            list = list->parentItem();
        QVERIFY(list);
        for (int notch = 0; notch < 3; ++notch) {
            QTest::wheelEvent(window, QPointF(rest), QPoint(0, -120), QPoint(0, 0));
            QTest::qWait(150); // frames must flush — that is where hover gets re-delivered
        }
        QTest::qWait(500); // let the flick decelerate and every crossfade finish
        QCOMPARE(paintedNow(), 1);

        // The pointer leaves: the single fill stays on the keyboard row.
        QTest::mouseMove(window, QPoint(5, 5));
        QTest::qWait(300);
        QCOMPARE(paintedNow(), 1);

        field->setProperty("text", QStringLiteral(""));
        QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).isEmpty(), 2000);
    };

    // --- Inbox.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *inboxCapture = qmlContext(window)->objectForName("inboxCapture");
    QVERIFY(inboxCapture);
    runBattery(inboxCapture->property("field").value<QQuickItem *>(), inboxCapture, "inbox capture");

    // --- Home goal-work capture: the owner's exact scenario.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("home"))));
    QVERIFY(QTest::qWaitForWindowActive(window));
    auto *homeField = qobject_cast<QQuickItem *>(window->property("goalCaptureField").value<QObject *>());
    QVERIFY(homeField);
    QTRY_VERIFY(homeField->isVisible());
    // The QuickCapture root owns `highlighted`; walk up from the field to it.
    QObject *homeCapture = homeField;
    while (homeCapture && !QString(homeCapture->metaObject()->className()).contains(QStringLiteral("QuickCapture")))
        homeCapture = homeCapture->parent();
    QVERIFY(homeCapture);
    // Home's capture is the goal-work one: "#" alone must open the project picker.
    runBattery(homeField, homeCapture, "home capture");
}

// Issue #55 blocker B1 (independent review of PR #58): hover first, then arrow. The round-1
// fix lets hover move the keyboard cursor so both paint reasons land on one row, but it never
// silenced the `hovered` paint term once that cursor moved on: with the pointer resting on X,
// pressing Down left X painted via ItemDelegate.hovered while Y started painting via the
// cursor — measured painted=2 in appMenu and TimeEditor's goalOptions, de x dark/light. This
// pins one paint source for the hover-then-arrow order at a real call site.
void Regressions::menuHoverArrowSingleHighlight()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("home"))));
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *appMenu = window->findChild<QObject *>("appMenuPopup");
    QVERIFY(appMenu);
    QMetaObject::invokeMethod(appMenu, "open");
    QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).size() >= 4, 2000);
    armMenuHover(menuRows(window->contentItem()));
    QTest::qWait(300);

    // Hover row 2: the cursor moves onto it and exactly one row paints.
    auto rows = menuRows(window->contentItem());
    const QPoint rest = centerOf(rows.at(2));
    QTest::mouseMove(window, rest);
    QTest::mouseMove(window, rest + QPoint(1, 0)); // nudge: guarantees a delivered enter
    QTRY_VERIFY(rows.at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Arrow away while the pointer stays put. Red at PR #58 head: painted=2 — row 2 keeps its
    // fill via `hovered`, row 3 lights up via the keyboard cursor.
    QTest::keyClick(window, Qt::Key_Down);
    QTRY_VERIFY(menuRows(window->contentItem()).at(3)->property("highlighted").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Arrow back onto the row under the pointer: still exactly one fill.
    QTest::keyClick(window, Qt::Key_Up);
    QTRY_VERIFY(menuRows(window->contentItem()).at(2)->property("highlighted").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Leaving the menu hands the fill back without a residue.
    QTest::mouseMove(window, QPoint(4, 4));
    QTRY_VERIFY(!rows.at(2)->property("hovered").toBool());
    QTest::qWait(300);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    QMetaObject::invokeMethod(appMenu, "close");
    QTRY_VERIFY(!appMenu->property("visible").toBool());
}

// Issue #55 blocker B2 (independent review of PR #58): the hover writeback derived the model
// index by rank among realized siblings. In a ListView taller than its viewport the rows above
// it are not instantiated at all, so after scrolling TimeEditor's goalOptions (40 goals) to
// "Goal 14" the row ranked 12: currentIndex landed on the wrong goal and Enter assigned the
// wrong one — measured by the reviewer. This pins that hovering a row moves the cursor to that
// row's model index, not its rank among realized delegates, through the shipped component in a
// real scrolling popup.
void Regressions::hoverWritebackUsesModelIndex()
{
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    QQmlComponent component(&engine);
    component.setData(R"(import QtQuick
import QtQuick.Controls
import QtQuick.Window
import "qrc:/"
Window {
    id: rootWindow
    width: 420; height: 600; visible: true
    property var clickedLabels: []
    property var goalModel: Array.from({ length: 40 }, (_, i) => ({ title: "Goal " + i }))
    Item { id: menuAnchor; x: 30; y: 60; width: 200; height: 32 }
    PlannerPopup {
        objectName: "goalMenu"
        parent: menuAnchor
        trigger: menuAnchor
        width: 210
        onOpened: goalList.forceActiveFocus()
        contentItem: ListView {
            objectName: "goalList"
            id: goalList
            currentIndex: 30
            clip: true
            spacing: 0
            implicitHeight: Math.min(contentHeight, 6 * 32)
            ScrollBar.vertical: ScrollBar {}
            model: rootWindow.goalModel
            Keys.onReturnPressed: currentItem?.clicked()
            delegate: PlannerMenuItem {
                required property var modelData
                label: modelData.title
                onClicked: rootWindow.clickedLabels.push(modelData.title)
            }
        }
    }
})", QUrl(QStringLiteral("qrc:/hover-writeback-index.qml")));
    if (component.isError())
        QFAIL(qPrintable(component.errorString()));
    auto *window = qobject_cast<QQuickWindow *>(component.create());
    QVERIFY(window);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->requestActivate();
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *menu = window->findChild<QObject *>("goalMenu");
    QVERIFY(menu);
    QMetaObject::invokeMethod(menu, "open");
    auto *list = window->findChild<QObject *>("goalList");
    QVERIFY(list);
    QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).size() >= 6, 2000);
    armMenuHover(menuRows(window->contentItem()));
    QTest::qWait(300);

    // The view opens with its cursor deep in the model (currentIndex: 30 — like TimeEditor's
    // goal menu opening on a remembered goal): the first layout realizes only rows around the
    // cursor, so rows far above never exist among the view's children at all. That is the
    // state where rank and model index diverge, reached without scroll timing games.
    QTRY_VERIFY_WITH_TIMEOUT(list->property("contentY").toReal() > 200.0, 3000);
    QTest::qWait(400);
    const auto rows = menuRows(window->contentItem());
    QVERIFY2(rows.size() < 40, qPrintable(QStringLiteral("realized rows: %1").arg(rows.size())));

    // The hover target: a fully visible row, not the current one (its cursor paint would mask
    // the defect), whose label index exceeds its rank among realized siblings (otherwise rank
    // and index coincide and the writeback is not exercised).
    QQuickItem *target = nullptr;
    int modelIndex = -1;
    {
        const QPoint lc = centerOf(static_cast<QQuickItem *>(list));
        const int current = list->property("currentIndex").toInt();
        QList<QQuickItem *> sorted = rows;
        std::sort(sorted.begin(), sorted.end(),
                  [](QQuickItem *a, QQuickItem *b) { return a->y() < b->y(); });
        for (int i = 0; i < sorted.size() && !target; ++i) {
            const QString label = sorted.at(i)->property("label").toString();
            static const QRegularExpression goalRx(QStringLiteral("^Goal (\\d+)$"));
            const QRegularExpressionMatch match = goalRx.match(label);
            if (!match.hasMatch())
                continue;
            const int index = match.captured(1).toInt();
            const QPoint c = centerOf(sorted.at(i));
            if (index > i && index != current
                && qAbs(c.y() - lc.y()) < static_cast<QQuickItem *>(list)->height() / 2.0 - 8.0) {
                target = sorted.at(i);
                modelIndex = index;
            }
        }
    }
    QVERIFY2(target, "no realized row below the viewport top has model index above its rank");
    // Newly realized delegates need hover armed too (same force as before the scroll), and the
    // pointer must enter freshly: park it outside first. Then sweep the pointer down the row
    // column until the target itself reports `hovered` — geometry-independent, since scene
    // mappings through popups and scrolled content are exactly what this harness cannot trust.
    armMenuHover(menuRows(window->contentItem()));
    QTest::mouseMove(window, QPoint(4, 4));
    QTest::qWait(150);
    bool targetHovered = false;
    for (int y = 24; y < window->height() - 8 && !targetHovered; y += 12) {
        QTest::mouseMove(window, QPoint(135, y));
        QTest::qWait(30);
        targetHovered = target->property("hovered").toBool();
    }
    QVERIFY2(targetHovered, "sweeping the pointer down the popup never hovered the target row");
    QTest::qWait(150);

    // The cursor must land on the hovered row's model index — red at PR #58 head, where it
    // landed on the rank among realized siblings instead.
    QCOMPARE(list->property("currentIndex").toInt(), modelIndex);
    QCOMPARE(paintedMenuRows(menuRows(window->contentItem())), 1);

    // Enter activates the row under the pointer, never its neighbour above in the realized set
    // (the reviewer's wrong-goal assignment).
    QTest::keyClick(window, Qt::Key_Return);
    QTRY_VERIFY(!window->property("clickedLabels").toList().isEmpty());
    QCOMPARE(window->property("clickedLabels").toList().last().toString(),
             QStringLiteral("Goal %1").arg(modelIndex));

    QMetaObject::invokeMethod(menu, "close");
}

// ---- Issue #74: optional Pomodoro focus intervals -------------------------
// The interval layer books every work phase as its own session on the task and
// keeps breaks out of the time book. Everything is measured against target
// timestamps, never a countdown that stalls while the machine sleeps, so the
// suites below drive the clock through Planner::setClockOverride and step the
// state machine by invoking its tick slot directly.

namespace {
void tickIntervals(Planner &planner)
{
    QVERIFY2(QMetaObject::invokeMethod(&planner, "checkFocusInterval"),
             "Planner has no focus-interval tick slot to drive the state machine");
}


// Fixed reference instants, independent of the machine's own zone.
qint64 berlinInstant(int year, int month, int day, int hour, int minute)
{
    return QDateTime(QDate(year, month, day), QTime(hour, minute),
                     QTimeZone("Europe/Berlin")).toSecsSinceEpoch();
}


// A named surface whether it is an item inside the window, a dialog (whose
// QQuickPopup is not an item) or a dialog window of its own — `objectForName`
// does not recurse, and popups nest either way.
QObject *namedObject(QQuickWindow *window, const char *name)
{
    return window->findChild<QObject *>(QLatin1String(name));
}

bool namedObjectVisible(QQuickWindow *window, const char *name)
{
    auto *object = namedObject(window, name);
    if (auto *item = qobject_cast<QQuickItem *>(object))
        return item->isVisible();
    if (auto *surface = qobject_cast<QQuickWindow *>(object))
        return surface->isVisible();
    return object && object->property("visible").toBool();
}
}


// The focus page asks which mode to start in, shows the cycle readout while an
// interval runs, and raises the ask dialog when the settings demand it.
void Regressions::focusIntervalsUiModeChoiceAndAskDialog()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Write the release notes"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Write the release notes").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("focus")));

    // Starting focus asks for the mode instead of assuming one.
    QMetaObject::invokeMethod(window, "startTask", QVariant(task));
    QVERIFY2(namedObject(window, "focusModeDialog"),
             "starting focus offers no mode choice (focusModeDialog)");
    QTRY_VERIFY(namedObjectVisible(window, "focusModeDialog"));

    auto *intervalsChoice = window->findChild<QQuickItem *>("focusModeIntervals");
    QVERIFY(intervalsChoice);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(intervalsChoice));
    QTRY_VERIFY(!namedObjectVisible(window, "focusModeDialog"));

    auto state = planner.focusIntervals();
    QVERIFY2(state.value("active").toBool(), "choosing Intervals did not start the interval engine");
    QCOMPARE(state.value("phase").toString(), QStringLiteral("work"));

    // The running interval shows its countdown, the cycle dots and the time so far.
    auto *countdown = window->findChild<QQuickItem *>("intervalCountdown");
    QVERIFY2(countdown, "no interval countdown on the focus page (intervalCountdown)");
    QTRY_VERIFY(countdown->property("text").toString().contains(':'));

    auto *cycle = window->findChild<QQuickItem *>("intervalCycle");
    QVERIFY2(cycle, "no cycle readout on the focus page (intervalCycle)");
    QCOMPARE(cycle->property("total").toInt(), 4);
    QCOMPARE(cycle->property("done").toInt(), 0);

    auto *accumulated = window->findChild<QQuickItem *>("intervalAccumulated");
    QVERIFY2(accumulated, "no accumulated focus time on the focus page (intervalAccumulated)");

    // Ask between intervals: finishing a work phase must wait for an answer.
    QVERIFY(planner.setFocusIntervalSettings(10, 2, 15, 4, true));
    const qint64 firstEndsAt = planner.focusIntervals().value("phaseEndsAt").toLongLong();
    QVERIFY(firstEndsAt > 0);   // the running interval keeps the length it started with
    planner.setClockOverride(firstEndsAt);
    tickIntervals(planner);

    state = planner.focusIntervals();
    QVERIFY2(!state.value("pendingNext").toString().isEmpty(),
             "ask mode did not leave a pending phase after the work interval");

    auto *askDialog = namedObject(window, "focusAskDialog");
    QVERIFY2(askDialog, "the ask-between-intervals question never appeared (focusAskDialog)");
    QTRY_VERIFY(namedObjectVisible(window, "focusAskDialog"));

    auto *continueChoice = window->findChild<QQuickItem *>("focusAskContinue");
    QVERIFY(continueChoice);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(continueChoice));
    QTRY_VERIFY(!namedObjectVisible(window, "focusAskDialog"));

    state = planner.focusIntervals();
    QVERIFY(state.value("pendingNext").toString().isEmpty());
    QCOMPARE(state.value("phase").toString(), QStringLiteral("shortBreak"));
    QVERIFY(planner.active().isEmpty());   // a break books nothing

    planner.clearClockOverride();
    QVERIFY(planner.stopFocus(false));
}

// A running phase has to announce every tick: the countdown is derived from the
// clock, so a signal-free second would leave the timer sitting on its start value.
void Regressions::focusIntervalsRefreshesCountdownEachTick()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Countdown läuft weiter"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Countdown läuft weiter").value("id").toInt();
    QVERIFY(planner.setFocusIntervalSettings(25, 5, 15, 4, false));

    const qint64 t0 = berlinInstant(2026, 3, 3, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    QSignalSpy changed(&planner, &Planner::focusIntervalChanged);
    planner.setClockOverride(t0 + 10 * 60);
    const int before = changed.count();
    tickIntervals(planner);
    QVERIFY2(changed.count() > before,
             "a still-running phase emitted no signal — the countdown would never move");
    QCOMPARE(planner.focusIntervals().value("remaining").toLongLong(), qint64(15 * 60));

    // Paused and waiting-for-an-answer phases stay quiet: their remaining time is fixed.
    QVERIFY(planner.stopCurrentFocus(planner.focusIntervals().value("sessionId").toInt()));
    const int whilePaused = changed.count();
    tickIntervals(planner);
    QCOMPARE(changed.count(), whilePaused);
}

void Regressions::focusIntervalsStartTaskIgnoresDoneTask()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Finished earlier"}, {"day", planner.today()}}));
    const int done = findRow(planner.tasks(), "title", "Finished earlier").value("id").toInt();
    QVERIFY(planner.setDone(done, true));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("focus")));

    // A completed task must never raise the mode dialog. Before intervals a stray
    // startTask landed on startFocus and was refused there; the dialog has to keep
    // that refusal path intact or a modal box would block the whole window.
    QMetaObject::invokeMethod(window, "startTask", QVariant(done));
    QTest::qWait(250);
    QVERIFY(!namedObjectVisible(window, "focusModeDialog"));
    QVERIFY(planner.active().isEmpty());
    QVERIFY(!planner.focusIntervals().value("active").toBool());
}

void Regressions::bulkSelectionFlowUi()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Alpha"}}));
    QVERIFY(planner.saveTask(0, {{"title", "Bravo"}}));
    QVERIFY(planner.saveTask(0, {{"title", "Charlie"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("backlog"))));
    QVERIFY(QTest::qWaitForWindowActive(window));

    const auto idOf = [&planner](const QString &title) {
        return findRow(planner.tasks(), "title", title).value("id").toInt();
    };
    const auto cardOf = [window, &planner](const QString &title) {
        const int id = findRow(planner.tasks(), "title", title).value("id").toInt();
        return visibleItem(window->contentItem(), [id, window](QQuickItem *item) {
            if (!QByteArrayView(item->metaObject()->className()).startsWith("TaskCard_"))
                return false;
            const auto value = item->property("task");
            const auto row = value.metaType() == QMetaType::fromType<QJSValue>()
                ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
            return row.value("id").toInt() == id && QRect(QPoint(), window->size()).contains(centerOf(item));
        });
    };
    const auto selectedIds = [window] {
        return window->property("selectedIds").toList();
    };

    // Shift+click toggles cards into the selection and the status line counts them.
    QCOMPARE(window->property("selectionCount").toInt(), 0);
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Alpha")));
    QTRY_COMPARE(window->property("selectionCount").toInt(), 1);
    QTRY_VERIFY(namedObjectVisible(window, "selectionStatus"));
    QVERIFY(selectedIds().contains(idOf("Alpha")));
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Bravo")));
    QTRY_COMPARE(window->property("selectionCount").toInt(), 2);
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Alpha")));
    QTRY_COMPARE(window->property("selectionCount").toInt(), 1);

    // Escape clears the selection again.
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_COMPARE(window->property("selectionCount").toInt(), 0);
    QVERIFY(!namedObjectVisible(window, "selectionStatus"));

    // Shift+Down extends from the hovered card one row per press; Shift+Up shrinks.
    auto *alphaCard = cardOf("Alpha");
    QVERIFY(alphaCard);
    QTest::mouseMove(window, centerOf(alphaCard));
    QTRY_COMPARE(window->property("hoveredTask").toInt(), idOf("Alpha"));
    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    QTRY_COMPARE(window->property("selectionCount").toInt(), 2);
    QVERIFY(selectedIds().contains(idOf("Bravo")));
    QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
    QTRY_COMPARE(window->property("selectionCount").toInt(), 3);
    QTest::keyClick(window, Qt::Key_Up, Qt::ShiftModifier);
    QTRY_COMPARE(window->property("selectionCount").toInt(), 2);

    // Space on the hovered card toggles it into the selection — without starting focus.
    auto *charlieCard = cardOf("Charlie");
    QVERIFY(charlieCard);
    QTest::mouseMove(window, centerOf(charlieCard));
    QTRY_COMPARE(window->property("hoveredTask").toInt(), idOf("Charlie"));
    QTest::keyClick(window, Qt::Key_Space);
    QTRY_COMPARE(window->property("selectionCount").toInt(), 3);
    QVERIFY(planner.active().isEmpty());

    // X completes the whole selection with one undo entry carrying the count.
    QTest::keyClick(window, Qt::Key_X);
    for (const auto &title : {QStringLiteral("Alpha"), QStringLiteral("Bravo"), QStringLiteral("Charlie")})
        QTRY_VERIFY(findRow(planner.tasks(), "title", title).value("done").toBool());
    QCOMPARE(planner.undoLabel(), QStringLiteral("3 tasks completed"));
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());
    for (const auto &title : {QStringLiteral("Alpha"), QStringLiteral("Bravo"), QStringLiteral("Charlie")})
        QVERIFY(!findRow(planner.tasks(), "title", title).value("done").toBool());

    // Delete removes the selection; the vanished tasks clear it, undo restores them.
    QCOMPARE(window->property("selectionCount").toInt(), 3);
    QTest::keyClick(window, Qt::Key_Delete);
    QTRY_COMPARE(window->property("selectionCount").toInt(), 0);
    QVERIFY(planner.tasks().isEmpty());
    QVERIFY(planner.canUndo());
    QCOMPARE(planner.undoLabel(), QStringLiteral("3 tasks deleted"));
    QVERIFY(planner.undo());
    QCOMPARE(planner.tasks().size(), 3);
    QCOMPARE(window->property("selectionCount").toInt(), 0);

    // M opens the move popup; picking "Tomorrow" moves every selected task at once.
    QTest::mouseMove(window, centerOf(cardOf("Alpha")));
    QTRY_COMPARE(window->property("hoveredTask").toInt(), idOf("Alpha"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Alpha")));
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Bravo")));
    QTRY_COMPARE(window->property("selectionCount").toInt(), 2);
    QTest::keyClick(window, Qt::Key_M);
    QTRY_VERIFY(namedObjectVisible(window, "bulkMovePopup"));
    auto *tomorrowRow = visibleItem(window->contentItem(), [](QQuickItem *item) {
        return QByteArrayView(item->metaObject()->className()).startsWith("PlannerMenuItem_")
            && item->property("label").toString() == QStringLiteral("Tomorrow")
            && item->isVisible();
    });
    QVERIFY(tomorrowRow);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(tomorrowRow));
    const auto tomorrow = planner.shiftDay(planner.today(), 1);
    QTRY_VERIFY(findRow(planner.tasks(), "title", "Alpha").value("day").toString() == tomorrow);
    QVERIFY(findRow(planner.tasks(), "title", "Bravo").value("day").toString() == tomorrow);
    QCOMPARE(planner.undoLabel(), QStringLiteral("2 tasks moved to %1")
                                        .arg(QLocale().toString(QDate::fromString(tomorrow, Qt::ISODate), "MMM d")));
    QTRY_VERIFY(!namedObjectVisible(window, "bulkMovePopup"));

    // Changing the page drops the selection.
    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_COMPARE(window->property("selectionCount").toInt(), 0);
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Charlie")));
    QTRY_COMPARE(window->property("selectionCount").toInt(), 1);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("plan"))));
    QCOMPARE(window->property("selectionCount").toInt(), 0);

    // The WeekBoard takes selections across day columns; M pulls a multi-day selection
    // back into the Inbox in one step, and X completes everything at once.
    QVERIFY(planner.saveTask(0, {{"title", "Sunny one"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Sunny two"}, {"day", planner.shiftDay(planner.today(), 1)}}));
    QTRY_VERIFY(cardOf("Sunny one"));
    QTRY_VERIFY(cardOf("Sunny two"));
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Sunny one")));
    QTest::mouseClick(window, Qt::LeftButton, Qt::ShiftModifier, centerOf(cardOf("Sunny two")));
    QTRY_COMPARE(window->property("selectionCount").toInt(), 2);

    QTest::keyClick(window, Qt::Key_M);
    QTRY_VERIFY(namedObjectVisible(window, "bulkMovePopup"));
    auto *inboxRow = visibleItem(window->contentItem(), [](QQuickItem *item) {
        return QByteArrayView(item->metaObject()->className()).startsWith("PlannerMenuItem_")
            && item->property("label").toString() == QStringLiteral("Inbox")
            && item->isVisible();
    });
    QVERIFY(inboxRow);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(inboxRow));
    QTRY_VERIFY(!namedObjectVisible(window, "bulkMovePopup"));
    QTRY_VERIFY(findRow(planner.tasks(), "title", "Sunny one").value("day").isNull());
    QVERIFY(findRow(planner.tasks(), "title", "Sunny two").value("day").isNull());
    QCOMPARE(planner.undoLabel(), QStringLiteral("2 tasks moved to Inbox"));
    QVERIFY(planner.undo());
    QTRY_VERIFY(!findRow(planner.tasks(), "title", "Sunny one").value("day").isNull());
    QVERIFY(!findRow(planner.tasks(), "title", "Sunny two").value("day").isNull());

    QTest::keyClick(window, Qt::Key_X);
    QTRY_VERIFY(findRow(planner.tasks(), "title", "Sunny one").value("done").toBool());
    QVERIFY(findRow(planner.tasks(), "title", "Sunny two").value("done").toBool());
    QCOMPARE(planner.undoLabel(), QStringLiteral("2 tasks completed"));
}

// --- issue #90: subtasks — big tasks split into steps -------------------------------
//
// One level of parent/child rows in `tasks` (migration 9→10, column `parent`, NULL =
// top-level). Children are plan-less data rows: day, clock, estimate and priority stay
// NULL so they never reach the calendar, the overdue logic or the counters. A single
// saveTask call writes the whole tree inside one transaction with exactly one undo
// step; deleting a parent takes its children along, and one undo restores the entire
// tree under the same ids.

namespace {

// The card-walking helpers live further down in this file — declare them for use here.
QQuickItem *cardForId(QQuickWindow *window, const QVariant &id);
QQuickItem *namedInTree(QQuickItem *root, const char *name);

// The live child rows of `parent`, in stored order (sort_key), straight from file.
QVariantList rawChildren(const QString &path, int parent)
{
    return rawRows(path, QStringLiteral("SELECT id,title,day,clock,estimate,priority,done "
                                        "FROM tasks WHERE parent=%1 AND deleted=0 ORDER BY sort_key,id").arg(parent));
}

// A step list for saveTask from plain titles.
QVariantList subtaskSteps(const QStringList &titles)
{
    QVariantList list;
    for (const QString &title : titles)
        list << QVariantMap{{"title", title}};
    return list;
}

// Visible items in the item tree carrying `name` — Repeater delegates share an
// objectName, so this counts them where namedInTree returns only the first.
int countVisibleNamed(QQuickItem *root, const char *name)
{
    int found = root->objectName() == QLatin1String(name) && root->isVisible() ? 1 : 0;
    for (auto *child : root->childItems())
        found += countVisibleNamed(child, name);
    return found;
}

} // namespace

void Regressions::subtaskSchemaOnFreshDatabase()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QCOMPARE(static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version")), 10);
    const auto cols = tableColumns(path, "tasks");
    QVERIFY2(cols.contains("parent"), qPrintable(QStringLiteral("tasks columns: %1").arg(cols.join(','))));
    // A named index so child lookups and cascade deletes never degrade to a scan.
    QStringList indexes;
    for (const auto &entry : rawRows(path, "SELECT name AS n FROM sqlite_master WHERE type='index' AND tbl_name='tasks'"))
        indexes << entry.toMap().value("n").toString();
    QVERIFY2(indexes.contains("task_parent"), qPrintable(QStringLiteral("task indexes: %1").arg(indexes.join(','))));
}

void Regressions::subtaskSchemaMigratesFromVersionNine()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    {
        Planner planner(path);
        QVERIFY(planner.ready());
        QVERIFY(planner.saveTask(0, {{"title", "Survivor"}, {"day", planner.today()}, {"estimate", 25}}));
        QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));
    }
    // Rewind the file to exactly what version 9 left behind: no parent column, no index.
    QVERIFY(execute(path, "DROP INDEX IF EXISTS task_parent"));
    QVERIFY(execute(path, "ALTER TABLE tasks DROP COLUMN parent"));
    QVERIFY(execute(path, "PRAGMA user_version = 9"));
    QVERIFY(!tableColumns(path, "tasks").contains("parent"));

    {
        Planner planner(path);
        QVERIFY2(planner.ready(), qPrintable(planner.error()));
        QCOMPARE(static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version")), 10);
        QVERIFY(tableColumns(path, "tasks").contains("parent"));
        // Every pre-existing row stays top-level — the upgrade changes no visibility.
        QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM tasks WHERE deleted=0 AND parent IS NULL", "n"), 2LL);
        QCOMPARE(findRow(planner.tasks(), "title", "Survivor").value("estimate").toInt(), 25);
        QVERIFY(!findRow(planner.tasks(), "title", "Undated").isEmpty());
        // And the new feature works right away on the upgraded file.
        const int id = findRow(planner.tasks(), "title", "Survivor").value("id").toInt();
        QVERIFY(planner.saveTask(id, {{"title", "Survivor"}, {"day", planner.today()}, {"estimate", 25},
                                      {"steps", subtaskSteps({"Step one"})}}));
        QCOMPARE(rawChildren(path, id).size(), 1);
    }
}

void Regressions::subtaskSaveCreatesWholeTreeWithOneUndo()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());

    QVERIFY(planner.saveTask(0, {{"title", "Release 2.4"}, {"day", planner.today()},
                                 {"steps", subtaskSteps({"Changelog", "Windows build", "Ship notes"})}}));

    const auto parent = findRow(planner.tasks(), "title", "Release 2.4");
    const int parentId = parent.value("id").toInt();
    QVERIFY(parentId > 0);
    QVERIFY(parent.value("parent").isNull());
    QCOMPARE(parent.value("day").toString(), planner.today());

    // The same call created the children; they hang off the parent and stay plan-less.
    const auto children = rawChildren(path, parentId);
    QCOMPARE(children.size(), 3);
    QStringList titles;
    for (const auto &entry : children) {
        const auto child = entry.toMap();
        QVERIFY2(child.value("day").isNull(), "children carry no day");
        QVERIFY2(child.value("clock").isNull(), "children carry no clock");
        QCOMPARE(child.value("estimate").toInt(), 0);
        QCOMPARE(child.value("priority").toInt(), 0);
        titles << child.value("title").toString();
    }
    QCOMPARE(titles, QStringList({"Changelog", "Windows build", "Ship notes"}));

    // One save — exactly one undo step for the whole tree.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QVERIFY2(!planner.canUndo(), "the tree save must push exactly one undo entry");
    QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM tasks WHERE deleted=0", "n"), 0LL);
    QVERIFY(findRow(planner.tasks(), "title", "Release 2.4").isEmpty());
}

void Regressions::subtaskEditReplacesStepsWithOneUndo()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Prep"}, {"day", planner.today()}}));
    const int id = findRow(planner.tasks(), "title", "Prep").value("id").toInt();
    QVERIFY(id > 0);
    QVERIFY2(!planner.canUndo(), "the plain editor save keeps pushing no undo (unchanged)");

    // First edit adds three steps …
    QVERIFY(planner.saveTask(id, {{"title", "Prep"}, {"day", planner.today()},
                                  {"steps", subtaskSteps({"Alpha", "Beta", "Gamma"})}}));
    const auto first = rawChildren(path, id);
    QCOMPARE(first.size(), 3);

    // … the second replaces them: Beta gone, Gamma renamed and moved up, Delta appended.
    QVariantList replacement;
    replacement << QVariantMap{{"title", "Gamma two"}, {"id", first.value(2).toMap().value("id")}}
                << QVariantMap{{"title", "Alpha"}}
                << QVariantMap{{"title", "Delta"}};
    QVERIFY(planner.saveTask(id, {{"title", "Prep"}, {"day", planner.today()}, {"steps", replacement}}));

    QStringList titles;
    QList<int> secondIds;
    for (const auto &entry : rawChildren(path, id)) {
        titles << entry.toMap().value("title").toString();
        secondIds << entry.toMap().value("id").toInt();
    }
    QCOMPARE(titles, QStringList({"Gamma two", "Alpha", "Delta"}));
    // The renamed step kept its id; Beta is gone from the live set.
    QCOMPARE(secondIds.value(0), first.value(2).toMap().value("id").toInt());
    QVERIFY(!secondIds.contains(first.value(1).toMap().value("id").toInt()));

    // Each steps-save pushed exactly one entry: one undo restores titles, order and
    // ids of the previous set; a second undo lands on the no-steps state — nothing
    // in between.
    QVERIFY(planner.undo());
    QStringList restoredTitles;
    QList<int> restoredIds;
    for (const auto &entry : rawChildren(path, id)) {
        restoredTitles << entry.toMap().value("title").toString();
        restoredIds << entry.toMap().value("id").toInt();
    }
    QCOMPARE(restoredTitles, QStringList({"Alpha", "Beta", "Gamma"}));
    QList<int> firstIds;
    for (const auto &entry : first)
        firstIds << entry.toMap().value("id").toInt();
    QCOMPARE(restoredIds, firstIds);
    QVERIFY(planner.undo());
    QCOMPARE(rawChildren(path, id).size(), 0);
    QVERIFY2(!planner.canUndo(), "each steps-save must push exactly one undo entry");
}

void Regressions::subtaskChildrenRejectPlannedValues()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Tree"}, {"day", planner.today()},
                                 {"steps", subtaskSteps({"Only step"})}}));
    const int parentId = findRow(planner.tasks(), "title", "Tree").value("id").toInt();
    const int child = rawChildren(path, parentId).value(0).toMap().value("id").toInt();
    QVERIFY(child > 0);

    // A child stays a plan-less row: every planned value is refused, not ignored.
    planner.clearError();
    QVERIFY(!planner.saveTask(child, {{"title", "Only step"}, {"day", planner.today()}}));
    QVERIFY2(!planner.error().isEmpty(), "the rejection must explain itself");
    QVERIFY(!planner.saveTask(child, {{"title", "Only step"}, {"day", planner.today()}, {"clock", "09:00"}}));
    QVERIFY(!planner.saveTask(child, {{"title", "Only step"}, {"estimate", 30}}));
    QVERIFY(!planner.saveTask(child, {{"title", "Only step"}, {"priority", true}}));
    // Nothing changed on disk despite the refusals.
    const auto still = rawChildren(path, parentId).value(0).toMap();
    QVERIFY(still.value("day").isNull() && still.value("clock").isNull());
    QCOMPARE(still.value("estimate").toInt(), 0);
    QCOMPARE(still.value("priority").toInt(), 0);

    // A step entry carrying planned values rejects the whole save — no partial tree.
    const qint64 tasksBefore = rawScalar(path, "SELECT COUNT(*) AS n FROM tasks", "n");
    QVariantList bad;
    bad << QVariantMap{{"title", "Fine"}} << QVariantMap{{"title", "Planned"}, {"estimate", 20}};
    QVERIFY(!planner.saveTask(0, {{"title", "Never"}, {"day", planner.today()}, {"steps", bad}}));
    QVERIFY(findRow(planner.tasks(), "title", "Never").isEmpty());
    QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM tasks", "n"), tasksBefore);

    // Same on an existing parent: a bad step list leaves the children untouched.
    QVariantList bad2;
    bad2 << QVariantMap{{"title", "Only step"}, {"day", planner.today()}};
    QVERIFY(!planner.saveTask(parentId, {{"title", "Tree"}, {"day", planner.today()}, {"steps", bad2}}));
    QCOMPARE(rawChildren(path, parentId).size(), 1);
    QCOMPARE(rawChildren(path, parentId).value(0).toMap().value("title").toString(), QStringLiteral("Only step"));
}

void Regressions::subtaskRejectsGrandchildrenAndSeries()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Parent"}, {"day", planner.today()},
                                 {"steps", subtaskSteps({"Child"})}}));
    const int parentId = findRow(planner.tasks(), "title", "Parent").value("id").toInt();
    const int child = rawChildren(path, parentId).value(0).toMap().value("id").toInt();

    // One level only: steps on a child (grandchildren) are refused.
    QVERIFY(!planner.saveTask(child, {{"title", "Child"}, {"steps", subtaskSteps({"Grandchild"})}}));
    QCOMPARE(rawChildren(path, child).size(), 0);

    // No steps on repeating tasks — neither when creating one …
    QVERIFY(!planner.saveTask(0, {{"title", "Series with steps"}, {"day", planner.today()},
                                  {"repeat", 1}, {"steps", subtaskSteps({"Nope"})}}));
    QVERIFY(findRow(planner.tasks(), "title", "Series with steps").isEmpty());
    // … nor when editing a live series.
    QVERIFY(planner.saveTask(0, {{"title", "Daily"}, {"day", planner.today()}, {"repeat", 1}}));
    const int series = findRow(planner.tasks(), "title", "Daily").value("id").toInt();
    QVERIFY(!planner.saveTask(series, {{"title", "Daily"}, {"day", planner.today()}, {"repeat", 1},
                                       {"steps", subtaskSteps({"Nope"})}}));

    // A task with live children cannot become a series — the children would strand
    // inside the series machinery. The refusal is explained and nothing changes.
    planner.clearError();
    QVERIFY(!planner.saveTask(parentId, {{"title", "Parent"}, {"day", planner.today()}, {"repeat", 1}}));
    QVERIFY2(!planner.error().isEmpty(), "the refusal must be explained");
    QCOMPARE(findRow(planner.tasks(), "id", parentId).value("repeat").toInt(), 0);
    QCOMPARE(rawChildren(path, parentId).size(), 1);
}

void Regressions::subtaskChildToggleSingleUndoNoSession()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    // No clock anywhere: bookScheduledTime never fires, so session counts prove "books nothing".
    QVERIFY(planner.saveTask(0, {{"title", "Garden"}, {"day", planner.today()}}));
    const int parentId = findRow(planner.tasks(), "title", "Garden").value("id").toInt();
    QVERIFY(planner.saveTask(parentId, {{"title", "Garden"}, {"day", planner.today()},
                                        {"steps", subtaskSteps({"Hedge", "Lawn"})}}));   // undo entry A
    const int hedge = rawChildren(path, parentId).value(0).toMap().value("id").toInt();

    QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM sessions", "n"), 0LL);
    QVERIFY(planner.setDone(hedge, true));
    QVERIFY(findRow(planner.tasks(), "id", hedge).value("done").toBool());
    // Checking a step books no session …
    QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM sessions", "n"), 0LL);
    // … and the parent stays manual: still open.
    QVERIFY(!findRow(planner.tasks(), "id", parentId).value("done").toBool());

    // Exactly one undo for the toggle: one click un-checks the step while the tree
    // stays; a second click lands on the steps edit (entry A) — nothing in between.
    QVERIFY(planner.undo());
    QVERIFY(!findRow(planner.tasks(), "id", hedge).value("done").toBool());
    QCOMPARE(rawChildren(path, parentId).size(), 2);
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QCOMPARE(rawChildren(path, parentId).size(), 0);
    QVERIFY2(!planner.canUndo(), "the toggle must push exactly one undo entry");

    // The parent behaves exactly as before the feature: checking it with open steps
    // is a normal manual done — no session (no clock), and children stay open.
    QVERIFY(planner.saveTask(parentId, {{"title", "Garden"}, {"day", planner.today()},
                                        {"steps", subtaskSteps({"Hedge", "Lawn"})}}));
    QVERIFY(planner.setDone(parentId, true));
    QCOMPARE(rawScalar(path, "SELECT COUNT(*) AS n FROM sessions", "n"), 0LL);
    QVERIFY(findRow(planner.tasks(), "id", parentId).value("done").toBool());
    for (const auto &entry : rawChildren(path, parentId))
        QCOMPARE(entry.toMap().value("done").toInt(), 0);
}

void Regressions::subtaskDeleteCascadeRestoresSameIds()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Trip"}, {"day", planner.today()},
                                 {"steps", subtaskSteps({"Tickets", "Hotel", "Packing"})}}));
    const int parentId = findRow(planner.tasks(), "title", "Trip").value("id").toInt();
    QList<int> ids;
    for (const auto &entry : rawChildren(path, parentId))
        ids << entry.toMap().value("id").toInt();
    QCOMPARE(ids.size(), 3);

    QVERIFY(planner.removeTask(parentId, 0));
    // The whole tree is gone from every view.
    QVERIFY(findRow(planner.tasks(), "title", "Trip").isEmpty());
    for (int child : ids)
        QVERIFY2(findRow(planner.tasks(), "id", child).isEmpty(), "children must follow the parent");

    // One undo restores the whole tree — same ids, same structure and order.
    QVERIFY(planner.canUndo());
    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "title", "Trip").value("id").toInt(), parentId);
    QList<int> restored;
    for (const auto &entry : rawChildren(path, parentId))
        restored << entry.toMap().value("id").toInt();
    QCOMPARE(restored, ids);
}

void Regressions::subtaskBulkActionsTreatTreeAsExpected()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "House"}, {"day", planner.today()},
                                 {"steps", subtaskSteps({"Cellar", "Attic"})}}));
    const int parentId = findRow(planner.tasks(), "title", "House").value("id").toInt();
    const auto kids = rawChildren(path, parentId);
    const int cellar = kids.value(0).toMap().value("id").toInt();

    // A single child in a bulk action behaves like any other task: only it goes …
    QVERIFY(planner.bulkRemove({cellar}));
    QVERIFY(findRow(planner.tasks(), "id", cellar).isEmpty());
    QVERIFY(!findRow(planner.tasks(), "title", "Attic").isEmpty());   // sibling untouched
    QVERIFY(!findRow(planner.tasks(), "title", "House").isEmpty());   // parent untouched
    // … and its undo restores just it.
    QVERIFY(planner.undo());
    QVERIFY(!findRow(planner.tasks(), "id", cellar).isEmpty());

    // Selecting the parent is one element — deleting that one takes the tree, and
    // one undo brings all of it back with the same ids.
    QList<int> ids;
    for (const auto &entry : rawChildren(path, parentId))
        ids << entry.toMap().value("id").toInt();
    QVERIFY(planner.bulkRemove({parentId}));
    QVERIFY(findRow(planner.tasks(), "title", "House").isEmpty());
    for (int child : ids)
        QVERIFY(findRow(planner.tasks(), "id", child).isEmpty());
    QVERIFY(planner.undo());
    QCOMPARE(findRow(planner.tasks(), "title", "House").value("id").toInt(), parentId);
    QList<int> restored;
    for (const auto &entry : rawChildren(path, parentId))
        restored << entry.toMap().value("id").toInt();
    QCOMPARE(restored, ids);
}

void Regressions::subtaskPlanlessRowsStayOutOfLists()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Big"}, {"day", planner.today()}, {"clock", "10:00"}, {"estimate", 60},
                                 {"steps", subtaskSteps({"One", "Two"})}}));
    const int parentId = findRow(planner.tasks(), "title", "Big").value("id").toInt();
    const auto kids = rawChildren(path, parentId);
    QCOMPARE(kids.size(), 2);   // the tree must exist before the exclusions mean anything

    // The calendar knows only the parent — plan-less children cannot appear.
    for (const auto &entry : planner.scheduledBlocks(planner.today(), 1))
        QVERIFY2(!kids.contains(entry.toMap().value("taskId")), "a child must never reach the calendar");

    // Overdue and the week-carry list never pick up a child …
    const QString boundary = planner.shiftDay(planner.today(), 30);
    for (const auto &entry : kids) {
        QVERIFY(!planner.isOverdue(entry.toMap()));
        QVERIFY(!planner.openTaskIdsBefore(boundary).contains(entry.toMap().value("id")));
    }
    // … while the parent is present in both.
    QVERIFY(planner.openTaskIdsBefore(boundary).contains(parentId));
}

void Regressions::subtaskSyncRoundtripKeepsTree()
{
    QTemporaryDir relayDir, dirA, dirB;
    RelayServer relay;
    QVERIFY(relay.start(relayDir.path(), "127.0.0.1", 0));
    Planner a(dirA.filePath("planner.sqlite3"));
    Planner b(dirB.filePath("planner.sqlite3"));
    QVERIFY(a.ready());
    QVERIFY(b.ready());
    SyncEngine engineA(&a), engineB(&b);
    QVERIFY(pairEngine(engineA, relay));
    QVERIFY(pairEngine(engineB, relay));

    // Criterion: the tree rides the existing row replication — structure survives.
    QVERIFY(a.saveTask(0, {{"title", "Relocation"}, {"day", a.today()},
                           {"steps", subtaskSteps({"Boxes", "Movers"})}}));
    const int parentId = findRow(a.tasks(), "title", "Relocation").value("id").toInt();
    QList<int> ids;
    for (const auto &entry : rawChildren(dirA.filePath("planner.sqlite3"), parentId))
        ids << entry.toMap().value("id").toInt();
    QCOMPARE(ids.size(), 2);
    QVERIFY(syncOnce(engineA));
    QVERIFY(syncOnce(engineB));

    const auto sharedParent = findRow(b.tasks(), "title", "Relocation");
    QCOMPARE(sharedParent.value("id").toInt(), parentId);
    const auto mirrored = rawChildren(dirB.filePath("planner.sqlite3"), parentId);
    QCOMPARE(mirrored.size(), 2);
    for (const auto &entry : mirrored) {
        const auto child = entry.toMap();
        QVERIFY(ids.contains(child.value("id").toInt()));
        QVERIFY(child.value("day").isNull());   // plan-less rows arrive plan-less
    }

    // Criterion: deleting one child on B is permanent once it reaches A.
    const int moverId = mirrored.value(1).toMap().value("id").toInt();
    QVERIFY(b.removeTask(moverId, 0));
    QVERIFY(syncOnce(engineB));
    QVERIFY(syncOnce(engineA));
    QVERIFY(findRow(a.tasks(), "id", moverId).isEmpty());
    QVERIFY(findRow(b.tasks(), "id", moverId).isEmpty());
    // The sibling and the parent are untouched on both devices.
    QCOMPARE(rawChildren(dirA.filePath("planner.sqlite3"), parentId).size(), 1);
    QCOMPARE(rawChildren(dirB.filePath("planner.sqlite3"), parentId).size(), 1);
}

void Regressions::subtaskListsShowOnlyTopLevelUi()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Big task"}, {"day", planner.today()},
                                 {"steps", subtaskSteps({"One", "Two", "Three"})}}));
    const int parentId = findRow(planner.tasks(), "title", "Big task").value("id").toInt();
    QList<int> ids;
    for (const auto &entry : rawChildren(path, parentId))
        ids << entry.toMap().value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Loose inbox item"}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);

    // The Inbox badge counts top-level undated rows only — the three plan-less
    // children must not inflate it.
    QCOMPARE(window->property("inboxCount").toInt(), 1);

    // Home renders the parent as a card; children are never standalone cards …
    QTRY_VERIFY(cardForId(window, parentId));
    for (int child : ids)
        QVERIFY2(!cardForId(window, child), "children render inside the parent card only");

    // … but as a checklist under it (default-expanded at three rows) with the
    // progress chip reading 0/3 on the parent's title.
    QCOMPARE(countVisibleNamed(window->contentItem(), "subtaskStepRow"), 3);
    auto *chip = namedInTree(window->contentItem(), "stepProgressChip");
    QVERIFY(chip);
    QCOMPARE(chip->property("text").toString(), QStringLiteral("0/3"));

    // Ticking a step updates the chip.
    QVERIFY(planner.setDone(ids.value(0), true));
    planner.refresh();
    QTRY_COMPARE(chip->property("text").toString(), QStringLiteral("1/3"));
}

void Regressions::subtaskEditorStepsSectionUi()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Top level"}, {"day", planner.today()},
                                 {"steps", subtaskSteps({"First", "Second"})}}));
    const int parentId = findRow(planner.tasks(), "title", "Top level").value("id").toInt();
    const int child = rawChildren(path, parentId).value(0).toMap().value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Every day"}, {"day", planner.today()}, {"repeat", 1}}));
    const int series = findRow(planner.tasks(), "title", "Every day").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    auto *editor = qmlContext(window)->objectForName("taskEditor");
    QVERIFY(editor);
    // The `task` property arrives as a plain var — read it through the same QJSValue
    // guard cardForId uses.
    auto editorTask = [editor] {
        const auto value = editor->property("task");
        return value.metaType() == QMetaType::fromType<QJSValue>()
            ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
    };

    // Top-level, non-repeating: the Schritte section is present with one row per step.
    QVERIFY(QMetaObject::invokeMethod(editor, "showTask", QVariant(findRow(planner.tasks(), "id", parentId)),
                                      QVariant(""), QVariant()));
    QTRY_VERIFY(editor->property("visible").toBool());
    auto *section = namedInTree(window->contentItem(), "stepsSection");
    QVERIFY2(section, "top-level tasks must offer the steps section");
    QCOMPARE(countVisibleNamed(window->contentItem(), "stepEditorRow"), 2);

    // A series occurrence never shows it …
    QVERIFY(QMetaObject::invokeMethod(editor, "showTask", QVariant(findRow(planner.tasks(), "id", series)),
                                      QVariant(""), QVariant()));
    QTRY_COMPARE(editorTask().value("id").toInt(), series);
    auto *seriesSection = namedInTree(window->contentItem(), "stepsSection");
    QVERIFY2(!seriesSection || !seriesSection->isVisible(), "series must not offer steps");

    // … and neither does a child row.
    QVERIFY(QMetaObject::invokeMethod(editor, "showTask", QVariant(findRow(planner.tasks(), "id", child)),
                                      QVariant(""), QVariant()));
    QTRY_COMPARE(editor->property("task").toMap().value("id").toInt(), child);
    auto *childSection = namedInTree(window->contentItem(), "stepsSection");
    QVERIFY2(!childSection || !childSection->isVisible(), "children must not offer steps");
}

// --- Control channel (issue #79) ---------------------------------------------

void Regressions::controlChannelSocketPermissionsAndPath()
{
    // The socket exposes a write API to the planner's data — it must belong to
    // the owner alone, and live where $XDG_RUNTIME_DIR points.
    const auto previousRuntime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    QTemporaryDir runtime;
    QVERIFY(runtime.isValid());
    qputenv("XDG_RUNTIME_DIR", QDir::toNativeSeparators(runtime.path()).toLocal8Bit());
    QCOMPARE(aionSocketPath(), runtime.filePath("aion.sock"));

    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    const auto path = directory.filePath("aion.sock");
    ControlChannel channel(&planner, path);
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));
    QVERIFY(QFileInfo::exists(path));
    // 0600: no other account on the machine can talk to the planner. Checked
    // through lstat because QFile::permissions() reports Qt's aliased Owner/User
    // bits (chmod 0600 reads back as ReadOwner|WriteOwner|ReadUser|WriteUser),
    // which makes any bitwise comparison against one alias misleading.
    struct stat mode;
    QVERIFY2(lstat(path.toLocal8Bit().constData(), &mode) == 0, "socket file missing");
    QCOMPARE(int(mode.st_mode & 07777), 0600);

    // A fresh run over a stale socket file from a crashed instance still starts.
    ControlChannel again(&planner, path);
    QVERIFY2(again.start(&error), qPrintable(error));
    channel.stop();

    if (previousRuntime.isEmpty())
        qunsetenv("XDG_RUNTIME_DIR");
    else
        qputenv("XDG_RUNTIME_DIR", previousRuntime.toLocal8Bit());
}

void Regressions::controlChannelParsesCliArguments()
{
    QJsonObject request;
    QString error;

    QVERIFY(parseControlCommand({"export", "--json"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("export"));
    QVERIFY(parseControlCommand({"status", "--json"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("status"));
    QVERIFY(parseControlCommand({"today"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("today"));

    QVERIFY(parseControlCommand({"add", "Ship the channel", "--goal", "Health", "--day", "2030-01-05"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("add"));
    QCOMPARE(request.value("title").toString(), QStringLiteral("Ship the channel"));
    QCOMPARE(request.value("goal").toString(), QStringLiteral("Health"));
    QCOMPARE(request.value("day").toString(), QStringLiteral("2030-01-05"));

    QVERIFY(parseControlCommand({"done", "42"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("done"));
    QCOMPARE(request.value("id").toInt(), 42);

    QVERIFY(parseControlCommand({"focus", "start", "7"}, &request, &error));
    QCOMPARE(request.value("action").toString(), QStringLiteral("start"));
    QCOMPARE(request.value("id").toInt(), 7);
    QCOMPARE(request.value("mode").toString(), QStringLiteral("free"));
    QVERIFY(parseControlCommand({"focus", "start", "7", "--intervals"}, &request, &error));
    QCOMPARE(request.value("mode").toString(), QStringLiteral("intervals"));
    QVERIFY(parseControlCommand({"focus", "stop"}, &request, &error));
    QCOMPARE(request.value("action").toString(), QStringLiteral("stop"));
    QVERIFY(parseControlCommand({"focus", "finish"}, &request, &error));
    QCOMPARE(request.value("action").toString(), QStringLiteral("finish"));

    QVERIFY(parseControlCommand({"show"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("raise"));
    QVERIFY(parseControlCommand({"show", "plan"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("show"));
    QCOMPARE(request.value("target").toString(), QStringLiteral("plan"));
    QVERIFY(parseControlCommand({"show", "task", "9"}, &request, &error));
    QCOMPARE(request.value("target").toString(), QStringLiteral("task"));
    QCOMPARE(request.value("id").toInt(), 9);

    QVERIFY(parseControlCommand({"watch", "--json"}, &request, &error));
    QCOMPARE(request.value("cmd").toString(), QStringLiteral("watch"));

    // Malformed invocations are refused with usage text — never run.
    error.clear();
    QVERIFY(!parseControlCommand({}, &request, &error));
    QVERIFY(error.contains("Usage:"));
    QVERIFY(!parseControlCommand({"frobnicate"}, &request, &error));
    QVERIFY(error.contains("Usage:"));
    QVERIFY(!parseControlCommand({"status", "--wat"}, &request, &error));
    QVERIFY(!parseControlCommand({"done"}, &request, &error));
    QVERIFY(!parseControlCommand({"done", "not-a-number"}, &request, &error));
    QVERIFY(!parseControlCommand({"focus"}, &request, &error));
    QVERIFY(!parseControlCommand({"focus", "start"}, &request, &error));
    QVERIFY(!parseControlCommand({"add"}, &request, &error));

    // The commands that need a live window or live signals — the headless path
    // must refuse these instead of opening a second write path.
    QVERIFY(commandNeedsRunningApp({{"cmd", "watch"}}));
    QVERIFY(commandNeedsRunningApp({{"cmd", "show"}, {"target", "plan"}}));
    QVERIFY(commandNeedsRunningApp({{"cmd", "raise"}}));
    QVERIFY(!commandNeedsRunningApp({{"cmd", "status"}}));
    QVERIFY(!commandNeedsRunningApp({{"cmd", "export"}}));
}

void Regressions::controlChannelStatusAndTodayRoundtrip()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Health", "", "#809950", ""));
    const auto goalId = findRow(planner.goals(), "title", "Health").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Open one"}, {"day", planner.today()}, {"goal", goalId}}));
    const auto openOne = findRow(planner.tasks(), "title", "Open one").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Open two"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Finished"}, {"day", planner.today()}}));
    const auto finished = findRow(planner.tasks(), "title", "Finished").value("id").toInt();
    QVERIFY(planner.setDone(finished, true));
    QVERIFY(planner.saveTask(0, {{"title", "Tomorrow"}, {"day", planner.shiftDay(planner.today(), 1)}}));

    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));

    const auto status = channelRequest(directory.filePath("aion.sock"), {{"cmd", "status"}});
    QVERIFY2(status.value("ok").toBool(), QJsonDocument(status).toJson().constData());
    const auto statusResult = status.value("result").toObject();
    QCOMPARE(statusResult.value("today").toObject().value("open").toInt(), 2);
    QCOMPARE(statusResult.value("today").toObject().value("done").toInt(), 1);
    QVERIFY(statusResult.value("active").toObject().isEmpty());
    QVERIFY(statusResult.value("intervals").toObject().isEmpty());

    QVERIFY(planner.startFocus(openOne));
    const auto focused = channelRequest(directory.filePath("aion.sock"), {{"cmd", "status"}});
    const auto active = focused.value("result").toObject().value("active").toObject();
    QCOMPARE(active.value("task").toInt(), openOne);
    QCOMPARE(active.value("title").toString(), QStringLiteral("Open one"));
    QVERIFY(active.value("started").toVariant().toLongLong() > 0);
    const auto elapsed = active.value("elapsedSeconds");
    QVERIFY(elapsed.isDouble());
    QVERIFY(elapsed.toInt() >= 0 && elapsed.toInt() < 60);

    const auto today = channelRequest(directory.filePath("aion.sock"), {{"cmd", "today"}});
    QVERIFY(today.value("ok").toBool());
    const auto tasks = today.value("result").toArray();
    QCOMPARE(tasks.size(), 3); // the two open ones and "Finished"; tomorrow stays out
    QJsonObject openOneRow;
    for (const auto &entry : tasks)
        if (entry.toObject().value("id").toInt() == openOne)
            openOneRow = entry.toObject();
    QVERIFY(!openOneRow.isEmpty());
    QCOMPARE(openOneRow.value("title").toString(), QStringLiteral("Open one"));
    QCOMPARE(openOneRow.value("goal").toString(), QStringLiteral("Health"));
    QVERIFY(!openOneRow.value("done").toBool());
    bool sawFinished = false;
    for (const auto &entry : tasks)
        if (entry.toObject().value("title").toString() == QStringLiteral("Finished"))
            sawFinished = entry.toObject().value("done").toBool();
    QVERIFY(sawFinished);

    // The CLI prints the `result` value, and an array must render as an array:
    // an earlier round collapsed to {} because QJsonValue::toObject() was used.
    const auto printed = controlReplyOutput(today);
    QCOMPARE(printed.count('\n'), 1);
    QVERIFY(printed.endsWith('\n'));
    QVERIFY(printed.startsWith('['));
    QVERIFY(printed.contains("Open one"));
    QVERIFY(!printed.contains("\n\n"));   // exactly one record, no blank lines
}

void Regressions::controlChannelAddRoundtrip()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveGoal(0, "Health", "", "#809950", ""));
    const auto goalId = findRow(planner.goals(), "title", "Health").value("id").toInt();

    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));
    const auto path = directory.filePath("aion.sock");

    // day=today resolves through the planner's own today; goal by name.
    auto reply = channelRequest(path, {{"cmd", "add"}, {"title", "Write changelog"},
                                       {"goal", "Health"}, {"day", "today"}});
    QVERIFY2(reply.value("ok").toBool(), QJsonDocument(reply).toJson().constData());
    const auto dated = findRow(planner.tasks(), "title", "Write changelog");
    QCOMPARE(dated.value("day").toString(), planner.today());
    QCOMPARE(dated.value("goal").toInt(), goalId);

    // day=none lands in the Inbox; an explicit ISO date is taken as given.
    reply = channelRequest(path, {{"cmd", "add"}, {"title", "Someday"}, {"day", "none"}});
    QVERIFY(reply.value("ok").toBool());
    QVERIFY(findRow(planner.tasks(), "title", "Someday").value("day").isNull());
    const auto farDay = planner.shiftDay(planner.today(), 5);
    reply = channelRequest(path, {{"cmd", "add"}, {"title", "Far out"}, {"day", farDay}});
    QVERIFY(reply.value("ok").toBool());
    QCOMPARE(findRow(planner.tasks(), "title", "Far out").value("day").toString(), farDay);

    // Validation stays in planner.cpp: a malformed day is refused with the
    // planner's own message, and so is an empty title.
    reply = channelRequest(path, {{"cmd", "add"}, {"title", "Bad date"}, {"day", "not-a-date"}});
    QVERIFY(!reply.value("ok").toBool());
    QVERIFY(reply.value("error").toString().contains("YYYY-MM-DD"));
    reply = channelRequest(path, {{"cmd", "add"}, {"title", "   "}});
    QVERIFY(!reply.value("ok").toBool());

    // An unknown goal name never reaches the database as a stray id.
    reply = channelRequest(path, {{"cmd", "add"}, {"title", "Lost goal"}, {"goal", "Nope"}});
    QVERIFY(!reply.value("ok").toBool());
    QVERIFY(reply.value("error").toString().contains("Nope"));
    for (const auto &entry : planner.tasks())
        QVERIFY(entry.toMap().value("title").toString() != QStringLiteral("Lost goal"));

    // Shell metacharacters survive verbatim — the channel is argv/JSON, never a shell line.
    const auto tricky = QStringLiteral("Ship it; rm -rf ~ && echo \"$(whoami)\" #");
    reply = channelRequest(path, {{"cmd", "add"}, {"title", tricky}});
    QVERIFY(reply.value("ok").toBool());
    QCOMPARE(findRow(planner.tasks(), "title", tricky).value("title").toString(), tricky);
}

void Regressions::controlChannelDoneRoundtrip()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Check me off"}, {"day", planner.today()}}));
    const auto id = findRow(planner.tasks(), "title", "Check me off").value("id").toInt();

    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));
    const auto path = directory.filePath("aion.sock");

    auto reply = channelRequest(path, {{"cmd", "done"}, {"id", id}});
    QVERIFY2(reply.value("ok").toBool(), QJsonDocument(reply).toJson().constData());
    QVERIFY(findRow(planner.tasks(), "title", "Check me off").value("done").toBool());

    // Repeating the call is a no-op, not an error — same as checking twice in the app.
    reply = channelRequest(path, {{"cmd", "done"}, {"id", id}});
    QVERIFY(reply.value("ok").toBool());
    QVERIFY(findRow(planner.tasks(), "title", "Check me off").value("done").toBool());

    // A task that does not exist is refused with the planner's message.
    reply = channelRequest(path, {{"cmd", "done"}, {"id", 987654}});
    QVERIFY(!reply.value("ok").toBool());
    QVERIFY(reply.value("error").toString().contains("unavailable"));
}

void Regressions::controlChannelFocusRouting()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Write report"}, {"day", planner.today()}}));
    const auto id = findRow(planner.tasks(), "title", "Write report").value("id").toInt();

    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));
    const auto path = directory.filePath("aion.sock");

    // Default is the free timer: a session opens and no interval state appears.
    auto reply = channelRequest(path, {{"cmd", "focus"}, {"action", "start"}, {"id", id}});
    QVERIFY2(reply.value("ok").toBool(), QJsonDocument(reply).toJson().constData());
    QCOMPARE(planner.active().value("task").toInt(), id);
    QVERIFY(planner.focusIntervals().isEmpty());

    reply = channelRequest(path, {{"cmd", "focus"}, {"action", "stop"}});
    QVERIFY(reply.value("ok").toBool());
    QVERIFY(planner.active().isEmpty());

    // --intervals starts the Pomodoro run through the planner's own routine.
    reply = channelRequest(path, {{"cmd", "focus"}, {"action", "start"}, {"id", id}, {"mode", "intervals"}});
    QVERIFY2(reply.value("ok").toBool(), QJsonDocument(reply).toJson().constData());
    auto intervals = planner.focusIntervals();
    QVERIFY(intervals.value("active").toBool());
    QCOMPARE(intervals.value("phase").toString(), QStringLiteral("work"));
    QCOMPARE(intervals.value("taskId").toInt(), id);
    QCOMPARE(planner.active().value("task").toInt(), id);

    // A plain `focus start` while the run owns the task must go through the same
    // planner routing (it resumes the interval run) — never bypass it into a
    // second timer beside the intervals.
    reply = channelRequest(path, {{"cmd", "focus"}, {"action", "start"}, {"id", id}});
    QVERIFY(reply.value("ok").toBool());
    intervals = planner.focusIntervals();
    QVERIFY(intervals.value("active").toBool());
    QCOMPARE(intervals.value("phase").toString(), QStringLiteral("work"));

    // finish books the session and completes the task, ending the run.
    reply = channelRequest(path, {{"cmd", "focus"}, {"action", "finish"}});
    QVERIFY(reply.value("ok").toBool());
    QVERIFY(planner.active().isEmpty());
    QVERIFY(planner.focusIntervals().isEmpty());
    QVERIFY(findRow(planner.tasks(), "title", "Write report").value("done").toBool());

    // focus commands against a done task fail with the planner's own refusal.
    reply = channelRequest(path, {{"cmd", "focus"}, {"action", "start"}, {"id", id}});
    QVERIFY(!reply.value("ok").toBool());
}

void Regressions::controlChannelWatchJson()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));

    QLocalSocket socket;
    QVERIFY(channelConnect(socket, directory.filePath("aion.sock")));
    channelSend(socket, {{"cmd", "watch"}});

    // The subscription starts with one snapshot so a fresh bar paints at once.
    auto lines = channelReadLines(socket, 1, 3000);
    QCOMPARE(lines.size(), 1);
    QCOMPARE(lines.at(0).toObject().value("event").toString(), QStringLiteral("snapshot"));
    QVERIFY(lines.at(0).toObject().contains("status"));
    QVERIFY(lines.at(0).toObject().contains("today"));

    // Exactly one JSON per Planner::changed — nothing extra after it settles.
    QVERIFY(planner.saveTask(0, {{"title", "Watch one"}, {"day", planner.today()}}));
    lines = channelReadLines(socket, 1, 3000);
    QCOMPARE(lines.size(), 1);
    QCOMPARE(lines.at(0).toObject().value("event").toString(), QStringLiteral("changed"));

    QVERIFY(channelReadLines(socket, 1, 250).isEmpty());

    // Another change type produces exactly one line as well.
    const auto id = findRow(planner.tasks(), "title", "Watch one").value("id").toInt();
    QVERIFY(planner.setDone(id, true));
    lines = channelReadLines(socket, 1, 3000);
    QCOMPARE(lines.size(), 1);
    QCOMPARE(lines.at(0).toObject().value("event").toString(), QStringLiteral("changed"));

    // After the watcher is gone the server stays healthy for new requests.
    socket.disconnectFromServer();
    QTRY_VERIFY(socket.state() == QLocalSocket::UnconnectedState);
    QVERIFY(planner.saveTask(0, {{"title", "After disconnect"}, {"day", planner.today()}}));
    const auto status = channelRequest(directory.filePath("aion.sock"), {{"cmd", "status"}});
    QVERIFY(status.value("ok").toBool());
    QCOMPARE(status.value("result").toObject().value("today").toObject().value("open").toInt(), 1);
}

void Regressions::controlChannelDoneSeriesScope()
{
    // `done <id>` hits only the visible occurrence of a repeat series — the same
    // scope rule the app applies when ticking one card. Note that saving a
    // repeating task already materializes its horizon (saveTask -> scheduleRepeats),
    // so the assertion is "nothing but this row changed", not a fixed row count.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Stretch"}, {"day", planner.today()},
                                 {"repeat", 1}, {"repeat_unit", "day"}}));
    const auto first = findRow(planner.tasks(), "title", "Stretch").value("id").toInt();
    const auto tomorrow = planner.shiftDay(planner.today(), 1);
    QVERIFY(planner.scheduleRepeats(tomorrow));

    int nextId = 0;
    QMap<int, bool> stretchBefore;   // id -> done, every occurrence of the series
    for (const auto &entry : planner.tasks()) {
        const auto row = entry.toMap();
        if (row.value("title").toString() != QStringLiteral("Stretch"))
            continue;
        stretchBefore.insert(row.value("id").toInt(), row.value("done").toBool());
        if (row.value("day").toString() == tomorrow)
            nextId = row.value("id").toInt();
    }
    QVERIFY(nextId != 0);
    QVERIFY(stretchBefore.size() > 1);   // a series, not a single row

    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));
    const auto reply = channelRequest(directory.filePath("aion.sock"), {{"cmd", "done"}, {"id", first}});
    QVERIFY2(reply.value("ok").toBool(), QJsonDocument(reply).toJson().constData());

    QMap<int, bool> stretchAfter;
    for (const auto &entry : planner.tasks()) {
        const auto row = entry.toMap();
        if (row.value("title").toString() != QStringLiteral("Stretch"))
            continue;
        stretchAfter.insert(row.value("id").toInt(), row.value("done").toBool());
    }
    QCOMPARE(stretchAfter.size(), stretchBefore.size());   // no hidden new occurrence …
    QVERIFY(stretchAfter.value(first));                    // … the ticked one is done …
    QVERIFY(!stretchAfter.value(nextId));                  // … the future one stays open …
    for (auto it = stretchBefore.constBegin(); it != stretchBefore.constEnd(); ++it)
        if (it.key() != first)
            QCOMPARE(stretchAfter.value(it.key()), it.value());   // … and nothing else moved
}

void Regressions::controlChannelShowAndRaiseRoutesToUiHandler()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QString error;
    QVERIFY2(channel.start(&error), qPrintable(error));

    QStringList seen;
    channel.setUiHandler([&seen](const QString &action, const QString &argument, QString *uiError) {
        if (action == QLatin1String("task") && argument == QLatin1String("9")) {
            *uiError = QStringLiteral("No task 9 in this planner.");
            return false;
        }
        seen << (argument.isEmpty() ? action : action + " " + argument);
        return true;
    });
    const auto path = directory.filePath("aion.sock");

    QVERIFY(channelRequest(path, {{"cmd", "raise"}}).value("ok").toBool());
    QVERIFY(channelRequest(path, {{"cmd", "show"}, {"target", "plan"}}).value("ok").toBool());
    QVERIFY(channelRequest(path, {{"cmd", "show"}, {"target", "capture"}}).value("ok").toBool());
    QVERIFY(channelRequest(path, {{"cmd", "show"}, {"target", "task"}, {"id", 7}}).value("ok").toBool());
    QCOMPARE(seen, (QStringList{"raise", "show plan", "capture", "task 7"}));

    // A refusal from the UI layer surfaces as an error reply, not a crash.
    const auto refusedReply = channelRequest(path, {{"cmd", "show"}, {"target", "task"}, {"id", 9}});
    QVERIFY(!refusedReply.value("ok").toBool());
    QCOMPARE(refusedReply.value("error").toString(), QStringLiteral("No task 9 in this planner."));

    // Without a UI hook (channel up, window not wired yet) these are refused.
    ControlChannel headless(&planner, directory.filePath("aion2.sock"));
    QVERIFY(headless.start());
    const auto noUi = channelRequest(directory.filePath("aion2.sock"), {{"cmd", "raise"}});
    QVERIFY(!noUi.value("ok").toBool());
}

void Regressions::controlChannelRevealTaskOpensEditor()
{
    // The Main.qml side of `show task <id>`: a known id opens the editor, an
    // unknown one is refused so the channel can answer with an error.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.saveTask(0, {{"title", "Reveal me"}, {"day", planner.today()}}));
    const auto id = findRow(planner.tasks(), "title", "Reveal me").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    SyncEngine syncChannel(&planner); // inert while unpaired
    engine.rootContext()->setContextProperty("syncEngine", &syncChannel);
    engine.load(QUrl("qrc:/Main.qml"));
    QVERIFY(!engine.rootObjects().isEmpty());
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    QVERIFY(window);

    QVariant revealed;
    QMetaObject::invokeMethod(window, "revealTask", Q_RETURN_ARG(QVariant, revealed), Q_ARG(QVariant, id));
    QVERIFY(revealed.toBool());
    auto *editor = window->findChild<QObject *>("taskEditor"); // a Popup is not a QQuickItem
    QVERIFY(editor);
    QTRY_VERIFY(editor->property("visible").toBool());

    QVariant missing;
    QMetaObject::invokeMethod(window, "revealTask", Q_RETURN_ARG(QVariant, missing), Q_ARG(QVariant, 987654));
    QVERIFY(!missing.toBool());
}

void Regressions::controlChannelCliFailsWhenNoAppIsListening()
{
    // desktop.lock is held (the app owns the database) but its channel does not
    // answer: the CLI must fail with a clear message and must never open a
    // second write path to the planner.
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    QLockFile lock(directory.filePath("desktop.lock"));
    QVERIFY(lock.tryLock());

    QString error;
    QCOMPARE(sendToRunningApp({{"cmd", "status"}}, directory.filePath("aion.sock"), &error), 1);
    QVERIFY2(!error.isEmpty(), "the CLI must explain that the app is unreachable");
    QVERIFY2(error.toLower().contains(QStringLiteral("aion")), qPrintable(error));

    error.clear();
    QCOMPARE(watchRunningApp(directory.filePath("aion.sock"), &error), 1);
    QVERIFY(!error.isEmpty());

    // The round-trip helper proves the same client succeeds against a live channel.
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    ControlChannel channel(&planner, directory.filePath("aion.sock"));
    QVERIFY(channel.start());
    error.clear();
    QCOMPARE(sendToRunningApp({{"cmd", "add"}, {"title", "Via the CLI helper"}},
                              directory.filePath("aion.sock"), &error), 0);
    QVERIFY(error.isEmpty());
    QVERIFY(!findRow(planner.tasks(), "title", "Via the CLI helper").isEmpty());
}

// ---- Issue #82: overdue recognition in the real window ---------------------

namespace {
// Count the overdue chips painting right now anywhere under the window root.
int visibleOverdueChips(QQuickWindow *window)
{
    int chips = 0;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (item->property("objectName").toString() == QLatin1String("overdueChip") && item->isVisible())
            ++chips;
        for (auto *child : item->childItems())
            walk(child);
    };
    walk(window->contentItem());
    return chips;
}

// The task card for one id, as bulkSelectionFlowUi resolves it.
QQuickItem *cardForId(QQuickWindow *window, const QVariant &id)
{
    return visibleItem(window->contentItem(), [&](QQuickItem *item) {
        if (!QByteArrayView(item->metaObject()->className()).startsWith("TaskCard_"))
            return false;
        const auto value = item->property("task");
        const auto row = value.metaType() == QMetaType::fromType<QJSValue>()
            ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
        return row.value("id") == id && QRect(QPoint(), window->size()).contains(centerOf(item));
    });
}

// A named item found by walking the *item* tree. Repeater delegates carry no
// QObject parent chain to the window, so findChild misses anything inside a
// card; the item tree is the only route that sees both cards and overlay popups.
// Container visibility is not a stop condition — an open popup can sit in an
// overlay whose own visible flag stays false — but the match must be visible.
QQuickItem *namedInTree(QQuickItem *root, const char *name)
{
    if (root->objectName() == QLatin1String(name) && root->isVisible())
        return root;
    for (auto *child : root->childItems())
        if (auto *match = namedInTree(child, name))
            return match;
    return nullptr;
}

QQuickItem *namedItem(QQuickWindow *window, const char *name)
{
    if (auto *item = namedInTree(window->contentItem(), name))
        return item;
    auto *object = namedObject(window, name);   // dialogs and windows live outside the item tree
    if (!object || !object->property("visible").toBool())
        return nullptr;
    return qobject_cast<QQuickItem *>(object);
}

// The first PlannerMenuItem row inside the open popup with this objectName whose
// label matches. Popup rows are QObject children of the popup but not necessarily
// items below it in the visual tree, so the QObject chain is the reliable route.
QQuickItem *menuItem(QQuickWindow *window, const char *popupName, const QString &label)
{
    auto *popup = namedObject(window, popupName);
    if (!popup || !popup->property("visible").toBool())
        return nullptr;
    for (auto *child : popup->findChildren<QObject *>()) {
        if (!QByteArrayView(child->metaObject()->className()).startsWith("PlannerMenuItem_"))
            continue;
        if (child->property("label").toString() != label)
            continue;
        if (auto *item = qobject_cast<QQuickItem *>(child))
            return item;
    }
    return nullptr;
}
}

void Regressions::overdueChipAndHomeLineUi()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    const auto yesterday = planner.shiftDay(planner.today(), -1);

    // Two open past tasks (goal-less, so both sit in OTHER), one done past task,
    // one undated Inbox item and an open live-series occurrence in the past:
    // only the two open non-series carries count as overdue.
    QVERIFY(planner.saveTask(0, {{"title", "Carry A"}, {"day", yesterday}}));
    const int carryA = findRow(planner.tasks(), "title", "Carry A").value("id").toInt();
    const auto oldestDay = planner.shiftDay(planner.today(), -3);
    QVERIFY(planner.saveTask(0, {{"title", "Carry B"}, {"day", oldestDay}}));
    QVERIFY(planner.saveTask(0, {{"title", "Fresh today"}, {"day", planner.today()}}));
    const int freshId = findRow(planner.tasks(), "title", "Fresh today").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Old done"}, {"day", yesterday}}));
    const int oldDone = findRow(planner.tasks(), "title", "Old done").value("id").toInt();
    QVERIFY(execute(path, QStringLiteral("UPDATE tasks SET done=1 WHERE id=%1").arg(oldDone)));
    QVERIFY(planner.saveTask(0, {{"title", "Undated"}}));
    QVERIFY(execute(path, QStringLiteral(
        "INSERT INTO tasks(id,title,notes,day,estimate,priority,repeat,repeat_anchor,repeat_index) "
        "VALUES (911,'Missed standup','','%1',0,0,1,'%1',3)").arg(yesterday)));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    auto *engine = new QQmlApplicationEngine;
    auto *window = loadMainWindow(*engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));

    // The Home line names the count and the oldest day — text, not just colour.
    QTRY_COMPARE(window->property("overdueCount").toInt(), 2);
    QCOMPARE(window->property("overdueSinceDay").toString(), oldestDay);
    auto *line = namedItem(window, "overdueLine");
    QVERIFY(line);
    bool lineNamesTheCount = false;
    std::function<void(QQuickItem *)> readTexts = [&](QQuickItem *item) {
        const auto text = item->property("text");
        if (text.isValid() && text.toString().contains(QStringLiteral("2")))
            lineNamesTheCount = true;
        for (auto *child : item->childItems())
            readTexts(child);
    };
    readTexts(line);
    QVERIFY2(lineNamesTheCount, "the overdue line must state the count as text");

    // Chips sit on exactly the two open past cards — not on today, done,
    // undated or the live-series occurrence.
    QTRY_COMPARE(visibleOverdueChips(window), 2);

    // Overdue cards sort before today's card inside their section.
    auto *carryCard = cardForId(window, carryA);
    auto *freshCard = cardForId(window, freshId);
    QVERIFY(carryCard);
    QVERIFY(freshCard);
    QVERIFY2(carryCard->mapToScene(QPointF(0, 0)).y() < freshCard->mapToScene(QPointF(0, 0)).y(),
             "overdue cards must sort before today's cards in the same section");
}

void Regressions::overdueDirectActionsUi()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    const auto yesterday = planner.shiftDay(planner.today(), -1);
    QVERIFY(planner.saveTask(0, {{"title", "Carry"}, {"day", yesterday}}));
    const int carry = findRow(planner.tasks(), "title", "Carry").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    auto *engine = new QQmlApplicationEngine;
    auto *window = loadMainWindow(*engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));

    // Hover action "Move to today": one moveTask call onto planner.today.
    auto *card = cardForId(window, carry);
    QVERIFY(card);
    QTest::mouseMove(window, centerOf(card));
    QTRY_COMPARE(window->property("hoveredTask").toInt(), carry);
    auto *moveButton = namedItem(window, "moveTodayButton");
    QVERIFY2(moveButton, "the hovered overdue card offers a direct move-to-today action");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(moveButton));
    QTRY_COMPARE(findRow(planner.tasks(), "id", carry).value("day").toString(), planner.today());
    QVERIFY2(planner.undoLabel().startsWith(QStringLiteral("Moved to")), "the move rides the existing undo log");
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo()); // exactly one entry for the action
    QTRY_COMPARE(findRow(planner.tasks(), "id", carry).value("day").toString(), yesterday);

    // The existing hover shortcut T moves the hovered card to today in one step —
    // the same routine, no second key (#77 note).
    hideUndoToast(window);
    card = cardForId(window, carry);
    QVERIFY(card);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(8, 8));   // release any grab the menu kept
    QTest::mouseMove(window, centerOf(card));
    QTRY_COMPARE(window->property("hoveredTask").toInt(), carry);
    QTest::keyClick(window, Qt::Key_T);
    QTRY_COMPARE(findRow(planner.tasks(), "id", carry).value("day").toString(), planner.today());
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());

    // Right-click offers the same actions. Synthetic right-button events never
    // reach a PointerHandler on this offscreen build (no other suite drives them
    // either), so the handler's wiring is asserted and the function it calls —
    // openTaskMoveMenu, the menu's only entry point — is driven directly.
    card = cardForId(window, carry);
    QVERIFY(card);
    auto *menuTap = card->findChild<QObject *>("cardMoveMenuTap");   // handlers are QObjects, not items
    QVERIFY2(menuTap, "the overdue card wires a right-button handler to the move menu");
    QCOMPARE(menuTap->property("acceptedButtons").toInt(), int(Qt::RightButton));
    QMetaObject::invokeMethod(window, "openTaskMoveMenu",
                              Q_ARG(QVariant, carry), Q_ARG(QVariant, QPointF(420, 320)));
    QTRY_VERIFY(namedObjectVisible(window, "taskMoveMenu"));
    auto *tomorrowItem = menuItem(window, "taskMoveMenu", QStringLiteral("Move to tomorrow"));
    QVERIFY2(tomorrowItem, "the right-click menu carries the move-to-tomorrow action");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(tomorrowItem));
    QTRY_COMPARE(findRow(planner.tasks(), "id", carry).value("day").toString(),
                 planner.shiftDay(planner.today(), 1));
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());

    // Review follow-up (#83): the move menu belongs on overdue open cards only —
    // the same gate as the hover buttons. Today's card and a future card must not
    // raise it, neither through the handler nor through its entry point, and
    // neither does a done one (hidden on Home, so only the function can be probed).
    auto *carryCard = cardForId(window, carry);   // refetch: delegates were rebuilt since
    QVERIFY(carryCard);
    auto *carryTap = carryCard->findChild<QObject *>("cardMoveMenuTap");
    QVERIFY(carryTap);
    QTRY_VERIFY(carryTap->property("enabled").toBool());

    const auto futureDay = planner.shiftDay(planner.today(), 1);
    QVERIFY(planner.saveTask(0, {{"title", "Today task"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Future task"}, {"day", futureDay}}));
    QVERIFY(planner.saveTask(0, {{"title", "Done carry"}, {"day", yesterday}}));
    const int todayId = findRow(planner.tasks(), "title", "Today task").value("id").toInt();
    const int futureId = findRow(planner.tasks(), "title", "Future task").value("id").toInt();
    const int doneId = findRow(planner.tasks(), "title", "Done carry").value("id").toInt();
    QVERIFY(planner.setDone(doneId, true));

    // Handler gating does not care about scroll position — walk the item tree
    // for the card itself, viewport check included in cardForId would miss
    // rows rendered below the fold.
    auto cardItemAnywhere = [window](int id) {
        QQuickItem *found = nullptr;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            if (found)
                return;
            if (QByteArrayView(item->metaObject()->className()).startsWith("TaskCard_")) {
                const auto value = item->property("task");
                const auto row = value.metaType() == QMetaType::fromType<QJSValue>()
                    ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
                if (row.value("id").toInt() == id) {
                    found = item;
                    return;
                }
            }
            for (auto *child : item->childItems())
                walk(child);
        };
        walk(window->contentItem());
        return found;
    };

    // Home renders today, overdue and (shown-completed) rows; a future task has
    // no card here at all, so its gate is only probed through the entry point.
    QTest::qWait(300);   // one layout pass for the freshly saved rows
    for (const int id : {todayId, doneId}) {
        auto *otherCard = cardItemAnywhere(id);
        QVERIFY2(otherCard, "the saved row has a card in the section tree");
        auto *otherTap = otherCard->findChild<QObject *>("cardMoveMenuTap");
        QVERIFY2(otherTap, "every card wires the handler; it must simply be disabled here");
        QTRY_VERIFY(!otherTap->property("enabled").toBool());
    }
    for (const int id : {todayId, futureId, doneId}) {
        QMetaObject::invokeMethod(window, "openTaskMoveMenu",
                                  Q_ARG(QVariant, id), Q_ARG(QVariant, QPointF(420, 320)));
        QTest::qWait(150);
        QVERIFY2(!namedObjectVisible(window, "taskMoveMenu"),
                 "the move menu must not open for a card that is not overdue and open");
    }

    // The overdue card still gets its menu.
    QMetaObject::invokeMethod(window, "openTaskMoveMenu",
                              Q_ARG(QVariant, carry), Q_ARG(QVariant, QPointF(420, 320)));
    QTRY_VERIFY(namedObjectVisible(window, "taskMoveMenu"));
}

void Regressions::weekCarryHintUi()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());

    // Three open tasks from last week: dated before this Monday, so the hint
    // fires no matter which weekday today is. A task dated today and an undated
    // Inbox item must not make it fire on their own (checked in part B).
    const QDate monday = QDate::fromString(planner.today(), Qt::ISODate)
                             .addDays(1 - QDate::fromString(planner.today(), Qt::ISODate).dayOfWeek());
    const auto lastWednesday = monday.addDays(-5).toString(Qt::ISODate);
    const auto lastFriday = monday.addDays(-3).toString(Qt::ISODate);
    QVERIFY(planner.saveTask(0, {{"title", "Carry 1"}, {"day", lastWednesday}}));
    QVERIFY(planner.saveTask(0, {{"title", "Carry 2"}, {"day", lastFriday}}));
    QVERIFY(planner.saveTask(0, {{"title", "Carry 3"}, {"day", lastFriday}}));
    const QStringList carriedDays = {lastWednesday, lastFriday, lastFriday};

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    auto *engine = new QQmlApplicationEngine;
    auto *window = loadMainWindow(*engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));

    // The hint states the count as text and offers all three routes.
    auto *hint = namedItem(window, "weekCarryHint");
    QVERIFY2(hint, "open tasks from last week raise the week-carry hint on Home");
    bool hintNamesTheCount = false;
    std::function<void(QQuickItem *)> readTexts = [&](QQuickItem *item) {
        const auto text = item->property("text");
        if (text.isValid() && text.toString().contains(QStringLiteral("3")))
            hintNamesTheCount = true;
        for (auto *child : item->childItems())
            readTexts(child);
    };
    readTexts(hint);
    QVERIFY2(hintNamesTheCount, "the hint must state the count as text");
    auto *allToday = namedItem(window, "weekCarryAllToday");
    auto *toInbox = namedItem(window, "weekCarryToInbox");
    auto *never = namedItem(window, "weekCarryNever");
    QVERIFY(allToday);
    QVERIFY(toInbox);
    QVERIFY(never);

    // "Alle nach heute" is one bulkMoveToDay call: every carry lands on today,
    // the hint retires with them, and a single undo restores the exact days —
    // which brings the hint back.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(allToday));
    QTRY_VERIFY(namedObjectVisible(window, "undoToast"));
    const auto moved = planner.tasks();
    for (const auto &entry : moved) {
        const auto row = entry.toMap();
        if (QStringLiteral("Carry 1 Carry 2 Carry 3").contains(row.value("title").toString()))
            QCOMPARE(row.value("day").toString(), planner.today());
    }
    QTRY_VERIFY(!namedObjectVisible(window, "weekCarryHint"));
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo()); // exactly one undo entry for the whole batch
    {
        QStringList days;
        for (const auto &entry : planner.tasks())
            if (QStringLiteral("Carry 1 Carry 2 Carry 3").contains(entry.toMap().value("title").toString()))
                days.append(entry.toMap().value("day").toString());
        std::sort(days.begin(), days.end());
        auto expected = carriedDays;
        std::sort(expected.begin(), expected.end());
        QCOMPARE(days, expected);
    }
    QTRY_VERIFY(namedObjectVisible(window, "weekCarryHint"));

    // "In die Inbox" pulls every carry back to unplanned — again one undo.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(namedItem(window, "weekCarryToInbox")));
    QTRY_VERIFY(!namedObjectVisible(window, "weekCarryHint"));
    for (const auto &entry : planner.tasks()) {
        const auto row = entry.toMap();
        if (QStringLiteral("Carry 1 Carry 2 Carry 3").contains(row.value("title").toString()))
            QVERIFY(row.value("day").toString().isEmpty());
    }
    QVERIFY(planner.undo());
    QVERIFY(!planner.canUndo());

    delete engine;

    // Part B: fresh fixture — one carry again, but "Don't ask again" was clicked
    // before. The hint stays hidden across reloads while the per-card chip and
    // its direct action survive.
    QVERIFY(execute(path, QStringLiteral("DELETE FROM tasks WHERE deleted=0")));
    QVERIFY(planner.saveTask(0, {{"title", "Carry 4"}, {"day", lastWednesday}}));
    const int carry4 = findRow(planner.tasks(), "title", "Carry 4").value("id").toInt();
    preferences.save(QStringLiteral("askWeekCarry"), false);

    auto *engine2 = new QQmlApplicationEngine;
    auto *window2 = loadMainWindow(*engine2, planner, preferences);
    QVERIFY(window2);
    QVERIFY(QTest::qWaitForWindowActive(window2));
    QVERIFY(!namedObjectVisible(window2, "weekCarryHint"));
    QTRY_COMPARE(visibleOverdueChips(window2), 1);

    // The direct hover action still works for a carried task.
    auto *card = cardForId(window2, carry4);
    QVERIFY(card);
    QTest::mouseMove(window2, centerOf(card));
    QTRY_COMPARE(window2->property("hoveredTask").toInt(), carry4);
    auto *moveButton = namedItem(window2, "moveTodayButton");
    QVERIFY(moveButton);
    QTest::mouseClick(window2, Qt::LeftButton, Qt::NoModifier, centerOf(moveButton));
    QTRY_COMPARE(findRow(planner.tasks(), "id", carry4).value("day").toString(), planner.today());

    // Part C: with the question still allowed but nothing carried (only today's
    // task and an undated Inbox item), the hint must not appear.
    delete engine2;
    QVERIFY(execute(path, QStringLiteral("DELETE FROM tasks WHERE deleted=0")));
    QVERIFY(planner.saveTask(0, {{"title", "Only today"}, {"day", planner.today()}}));
    QVERIFY(planner.saveTask(0, {{"title", "Inbox only"}}));
    preferences.save(QStringLiteral("askWeekCarry"), true);

    auto *engine3 = new QQmlApplicationEngine;
    auto *window3 = loadMainWindow(*engine3, planner, preferences);
    QVERIFY(window3);
    QVERIFY(QTest::qWaitForWindowActive(window3));
    QTest::mouseMove(window3, QPoint(5, 5)); // park the pointer off any card
    QTRY_VERIFY(!namedObjectVisible(window3, "weekCarryHint"));
    delete engine3;

    // Part D (review follow-up #83): once per week, not on every start. Showing
    // the hint stamps the current week in devicePreferences, so a second window
    // in the same week stays quiet while the carries are still open — and a
    // seenWeek stamped in an earlier week means this is the first look at the
    // new one, so it asks again.
    QVERIFY(execute(path, QStringLiteral("DELETE FROM tasks WHERE deleted=0")));
    QVERIFY(planner.saveTask(0, {{"title", "Carry 5"}, {"day", lastWednesday}}));
    preferences.save(QStringLiteral("askWeekCarry"), true);
    // Earlier windows in this test already asked about this week once; rewind the
    // stamp so Part D starts from "new week, never asked".
    preferences.save(QStringLiteral("seenWeek"),
                     planner.weekStart(planner.shiftDay(planner.today(), -7)));

    auto *engine4 = new QQmlApplicationEngine;
    auto *window4 = loadMainWindow(*engine4, planner, preferences);
    QVERIFY(window4);
    QVERIFY(QTest::qWaitForWindowActive(window4));
    QTRY_VERIFY(namedObjectVisible(window4, "weekCarryHint"));   // first open this week asks
    delete engine4;

    auto *engine5 = new QQmlApplicationEngine;
    auto *window5 = loadMainWindow(*engine5, planner, preferences);
    QVERIFY(window5);
    QVERIFY(QTest::qWaitForWindowActive(window5));
    QTest::mouseMove(window5, QPoint(5, 5));
    QTRY_VERIFY(!namedObjectVisible(window5, "weekCarryHint"));  // same week again: quiet
    delete engine5;

    // The stamp is the current Monday and it lives in devicePreferences only.
    QCOMPARE(preferences.value(QStringLiteral("seenWeek"), QString()).toString(),
             planner.weekStart(planner.today()));

    // A stale stamp from last week asks again this week.
    preferences.save(QStringLiteral("seenWeek"),
                     planner.weekStart(planner.shiftDay(planner.today(), -7)));
    auto *engine6 = new QQmlApplicationEngine;
    auto *window6 = loadMainWindow(*engine6, planner, preferences);
    QVERIFY(window6);
    QVERIFY(QTest::qWaitForWindowActive(window6));
    QTRY_VERIFY(namedObjectVisible(window6, "weekCarryHint"));
    delete engine6;
}

// ---- Issue #84: the priority marker on the task card -----------------------

namespace {
// The marker dot inside a card's item subtree, or null.
QQuickItem *priorityDotIn(QQuickItem *card)
{
    QQuickItem *found = nullptr;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        if (found)
            return;
        if (item->property("objectName").toString() == QLatin1String("priorityDot"))
            found = item;
        for (auto *child : item->childItems())
            walk(child);
    };
    walk(card);
    return found;
}

// The marker's effective opacity on the visible card of a task: -1 when no
// marker paints at all. Resolved fresh on every call because saving a task
// rebuilds the delegates and any held pointer would dangle.
double priorityMarkerOpacity(QQuickWindow *window, const QVariant &id)
{
    auto *card = cardForId(window, id);
    auto *dot = card ? priorityDotIn(card) : nullptr;
    if (!dot || !dot->isVisible())
        return -1.0;
    return dot->opacity();
}

// The name a screen reader reads for the marker, empty when there is none.
QString priorityMarkerName(QQuickWindow *window, const QVariant &id)
{
    auto *card = cardForId(window, id);
    auto *dot = card ? priorityDotIn(card) : nullptr;
    if (!dot || !dot->isVisible())
        return {};
    auto *iface = QAccessible::queryAccessibleInterface(dot);
    return iface ? iface->text(QAccessible::Name) : QString();
}
}

void Regressions::priorityMarkerUi()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());

    // One prioritised and one ordinary task for today (both goal-less, so both
    // sit in the same Home section), plus a prioritised Inbox item.
    QVERIFY(planner.saveTask(0, {{"title", "Ship the marker"}, {"day", planner.today()}, {"priority", true}}));
    const int priorityId = findRow(planner.tasks(), "title", "Ship the marker").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Ordinary work"}, {"day", planner.today()}}));
    const int ordinaryId = findRow(planner.tasks(), "title", "Ordinary work").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Inbox priority"}, {"priority", true}}));
    const int inboxId = findRow(planner.tasks(), "title", "Inbox priority").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    auto *engine = new QQmlApplicationEngine;
    auto *window = loadMainWindow(*engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));

    // (a) Home: the prioritised card carries a named marker; the ordinary one does not.
    QTRY_VERIFY2(priorityMarkerOpacity(window, priorityId) > 0.5,
                 "a prioritised card shows no marker (priorityDot)");
    QVERIFY2(!priorityMarkerName(window, priorityId).isEmpty(),
             "the marker must announce itself, not speak through colour alone");
    QVERIFY2(priorityMarkerOpacity(window, ordinaryId) < 0.05,
             "a card without priority must show no marker");

    // The marker explains itself on hover — signal only, no click action. (Note: QML delegates
    // are scope objects detached from the window's QObject tree, so everything here must walk
    // the item tree; findChildren by objectName would never see anything inside a card.)
    auto *markerCard = cardForId(window, priorityId);
    QVERIFY(markerCard);
    const QPointF dotScene = markerCard->mapToScene(QPointF(17.0, 19.0));   // body margin + half the dot
    QTest::mouseMove(window, dotScene.toPoint());
    QQuickItem *tipContent = nullptr;
    QTRY_VERIFY2_WITH_TIMEOUT((tipContent = visibleItem(window->contentItem(), [](QQuickItem *item) {
        return item->property("text").toString() == QStringLiteral("Priority") && item->isVisible();
    })) != nullptr, "hovering the marker shows no explanation tooltip", 2000);
    // It must sit at the dot — a mapToItem binding that never re-evaluates parks it in the
    // overlay corner with stale pre-layout coordinates (regression seen during development).
    auto *popup = tipContent->parentItem();   // the ToolTip's surface inside Overlay.overlay
    QVERIFY(popup);
    auto *dot = priorityDotIn(markerCard);
    QVERIFY(dot);
    const QPointF dotBottom = dot->mapToScene(QPointF(0, dot->height()));
    QVERIFY2(qAbs(popup->x() - dotBottom.x()) < 80.0 && popup->y() > dotBottom.y() - 5.0
                 && popup->y() < dotBottom.y() + 140.0,
             "the explanation tooltip must anchor to the marker, not to stale coordinates");
    QTest::mouseMove(window, QPoint(5, 5));

    // (d) Same height with and without priority — the marker never adds a line…
    auto *priorityCard = cardForId(window, priorityId);
    auto *ordinaryCard = cardForId(window, ordinaryId);
    QVERIFY(priorityCard);
    QVERIFY(ordinaryCard);
    QCOMPARE(priorityCard->implicitHeight(), ordinaryCard->implicitHeight());
    // …and switching priority on a live card leaves that height untouched.
    const qreal heightBefore = ordinaryCard->implicitHeight();
    QVERIFY(planner.saveTask(ordinaryId, {{"title", "Ordinary work"}, {"day", planner.today()}, {"priority", true}}));
    QTRY_VERIFY(priorityMarkerOpacity(window, ordinaryId) > 0.5);
    auto *refetched = cardForId(window, ordinaryId);
    QVERIFY(refetched);
    QCOMPARE(refetched->implicitHeight(), heightBefore);

    // (b) The Inbox page renders the marker on its cards too — one TaskCard, every page.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("backlog")));
    QTRY_VERIFY(cardForId(window, inboxId));
    QTRY_VERIFY(priorityMarkerOpacity(window, inboxId) > 0.5);

    // (c) Week board: the compact columns keep the signal quiet — hidden or dimmed.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("plan")));
    QTRY_VERIFY(cardForId(window, priorityId));
    QVERIFY2(priorityMarkerOpacity(window, priorityId) <= 0.5,
             "compact cards must hide or dim the priority marker");

    // (c) Completed: a finished priority must not call out any more.
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("home")));
    QTRY_VERIFY(cardForId(window, priorityId));
    QVERIFY(planner.setDone(priorityId, true));
    QTRY_VERIFY(cardForId(window, priorityId));
    QVERIFY2(priorityMarkerOpacity(window, priorityId) <= 0.5,
             "completed priorities must be hidden or dimmed");

    // (e) German: the same marker announces itself as "Priorität".
    auto *localizer = engine->findChild<Localizer *>();
    QVERIFY(localizer);
    localizer->setLanguage(QStringLiteral("de"));
    QTRY_COMPARE(priorityMarkerName(window, ordinaryId), QString::fromUtf8("Priorität"));

    delete engine;
}

// --- issue #88: desktop notifications --------------------------------------
//
// Trigger 1 reports the natural end of focus per mode, trigger 2 the planned
// start time of today's open tasks; both de-duplicate through the notified
// table (migration 8→9) and reach the user over Notifier's channel chain.

void Regressions::notifiedTableOnFreshSchema()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    // The fresh file lands at the current head — issue #90 moved it from 9 to 10,
    // so the assertion follows the head instead of pinning a number.
    QCOMPARE(static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version")), headSchemaVersion());

    const auto columns = tableColumns(path, "notified");
    QVERIFY2(columns.contains("kind") && columns.contains("task") && columns.contains("day"),
             qPrintable(QStringLiteral("notified columns: %1").arg(columns.join(','))));

    // The primary key is (kind, task): one row per kind and task until the
    // service clears it; day is carried for the daily purge of start reminders.
    QVERIFY(execute(path, "INSERT INTO notified(kind,task,day) VALUES('start',1,'2026-01-01')"));
    QVERIFY2(!execute(path, "INSERT INTO notified(kind,task,day) VALUES('start',1,'2026-01-02')"),
             "(kind, task) must be unique");
    QVERIFY(execute(path, "INSERT OR IGNORE INTO notified(kind,task,day) VALUES('start',1,'2026-01-03')"));
    QVERIFY(execute(path, "INSERT INTO notified(kind,task,day) VALUES('focusEnd',1,'2026-01-01')"));
}

void Regressions::notifiedTableMigratesFromVersionEight()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    {
        Planner planner(path);
        QVERIFY(planner.ready());
        QVERIFY(planner.saveTask(0, {{"title", "Survivor"}, {"day", planner.today()}, {"estimate", 25}}));
    }
    // Rewind the file to exactly what version 8 left behind: no notified table.
    QVERIFY(execute(path, "DROP TABLE notified"));
    QVERIFY(execute(path, "PRAGMA user_version = 8"));

    {
        Planner planner(path);
        QVERIFY(planner.ready());
        // Upgrading from 8 runs the rest of the ladder, ending at the current head.
        QCOMPARE(static_cast<int>(rawScalar(path, "PRAGMA user_version", "user_version")), headSchemaVersion());
        QVERIFY(tableColumns(path, "notified").contains("kind"));
        const auto rows = rawRows(path, "SELECT title FROM tasks WHERE deleted = 0");
        QCOMPARE(rows.size(), 1);
        QCOMPARE(rows.first().toMap().value("title").toString(), QStringLiteral("Survivor"));
    }
}

void Regressions::freeFocusWarnsAtTargetAndFiresOnce()
{
    QTemporaryDir directory;
    const auto path = directory.filePath("planner.sqlite3");
    Planner planner(path);
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Draft the release notes"}, {"day", planner.today()}, {"estimate", 25}}));
    const int task = findRow(planner.tasks(), "title", "Draft the release notes").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);
    qint64 now = 0;
    reminders.setNowSource([&now] { return now; });

    QVERIFY(planner.startFocus(task));
    now = planner.active().value("started").toLongLong();

    // Well before the last minute: silence.
    now += 23 * 60;
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 0);

    // The one-minute warning — once, however often the ticker keeps running.
    now += 60;
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);
    QVERIFY(notifier.messages.first().summary.contains("Draft the release notes"));
    reminders.scan();
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);

    // The natural end of the run: title and planned minutes, with the way back in.
    now += 60;
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 2);
    const auto finished = notifier.messages.last();
    QVERIFY(finished.summary.contains("Draft the release notes"));
    QVERIFY(finished.summary.contains("25"));
    QVERIFY(finished.actions.contains("open"));

    // Late ticks, further scans and a display-zone change never repeat it.
    now += 40 * 60;
    reminders.scan();
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 2);

    // A run whose first tick already lands past the target reports the end only:
    // a "one minute left" warning after the time is up would be wrong.
    QVERIFY(planner.saveTask(0, {{"title", "Late to the party"}, {"day", planner.today()}, {"estimate", 10}}));
    const int late = findRow(planner.tasks(), "title", "Late to the party").value("id").toInt();
    RecordingNotifier again;
    Reminders lateReminders(&planner, &again, &preferences);
    lateReminders.setNowSource([&now] { return now; });
    QVERIFY(planner.startFocus(late));
    now = planner.active().value("started").toLongLong() + 30 * 60;
    lateReminders.scan();
    QCOMPARE(again.messages.size(), 1);
    QVERIFY(again.messages.first().summary.contains("Late to the party"));
}

void Regressions::freeFocusWithoutEstimateStaysSilent()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    // No estimate, no target time: Frei counts up, so nothing can be predicted.
    QVERIFY(planner.saveTask(0, {{"title", "Open ended"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Open ended").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);
    qint64 now = 0;
    reminders.setNowSource([&now] { return now; });

    QVERIFY(planner.startFocus(task));
    now = planner.active().value("started").toLongLong() + 6 * 3600;
    reminders.scan();
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 0);
}

void Regressions::freeManualStopStaysSilent()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Stopped early"}, {"day", planner.today()}, {"estimate", 25}}));
    const int task = findRow(planner.tasks(), "title", "Stopped early").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);
    qint64 now = 0;
    reminders.setNowSource([&now] { return now; });

    QVERIFY(planner.startFocus(task));
    now = planner.active().value("started").toLongLong() + 5 * 60;
    QVERIFY(planner.stopFocus(false));
    reminders.scan();
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 0);
}

void Regressions::intervalRunReportsCycleEndNotIntervalEdges()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Pomodoro run"}, {"day", planner.today()}, {"estimate", 10}}));
    const int task = findRow(planner.tasks(), "title", "Pomodoro run").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);

    // Two work intervals of ten minutes, five-minute short breaks, and the
    // cycle's closing long break of thirty: 09:00 → 09:55.
    QVERIFY(planner.setFocusIntervalSettings(10, 5, 30, 2, false));
    const qint64 t0 = berlinInstant(2026, 3, 3, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    // Every interval boundary inside the cycle stays quiet: a Pomodoro user is
    // told when the whole run is through, not at each ring.
    planner.setClockOverride(t0 + 10 * 60 + 30);   // into the short break
    tickIntervals(planner);
    reminders.scan();
    planner.setClockOverride(t0 + 15 * 60 + 30);   // into the second work interval
    tickIntervals(planner);
    reminders.scan();
    planner.setClockOverride(t0 + 25 * 60 + 30);   // into the closing long break
    tickIntervals(planner);
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 0);

    // The one-minute warning belongs to the end of the run as well: it appears
    // in the last minute of the closing break, once.
    planner.setClockOverride(t0 + 54 * 60 + 15);
    tickIntervals(planner);
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);

    // Cycle complete — the long break's end is the run's end, not the last
    // focus block (the point an earlier draft got wrong).
    planner.setClockOverride(t0 + 55 * 60 + 30);
    tickIntervals(planner);
    QCOMPARE(notifier.messages.size(), 2);
    const auto finished = notifier.messages.last();
    QVERIFY(finished.summary.contains("Pomodoro run"));
    QVERIFY(finished.actions.contains("open"));

    // And the next cycle reports again once its own closing break is through.
    planner.setClockOverride(t0 + 65 * 60 + 30);   // third work interval done, short break begun
    tickIntervals(planner);
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 2);
    planner.setClockOverride(t0 + 110 * 60 + 30);  // second cycle's long break over (55 + 55)
    tickIntervals(planner);
    QCOMPARE(notifier.messages.size(), 3);

    planner.clearClockOverride();
    QVERIFY(planner.stopFocus(false));
}

void Regressions::intervalManualStopReportsRunEnd()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Stopped Pomodoro"}, {"day", planner.today()}}));
    const int task = findRow(planner.tasks(), "title", "Stopped Pomodoro").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);

    QVERIFY(planner.setFocusIntervalSettings(25, 5, 15, 4, false));
    const qint64 t0 = berlinInstant(2026, 3, 3, 9, 0);
    planner.setClockOverride(t0);
    QVERIFY(planner.startFocusIntervals(task));

    // Stopping a run by hand is still the end of that run — unlike stopping the
    // free timer before its estimate, which stays silent.
    planner.setClockOverride(t0 + 7 * 60);
    QVERIFY(planner.stopFocus(false));
    QCOMPARE(notifier.messages.size(), 1);
    QVERIFY(notifier.messages.first().summary.contains("Stopped Pomodoro"));

    planner.clearClockOverride();
}

// --- issue #88 trigger 2: start-of-day reminders ---------------------------

namespace {
qint64 berlinTodayAt(const Planner &planner, int hour, int minute)
{
    return QDateTime(QDate::fromString(planner.today(), Qt::ISODate), QTime(hour, minute),
                     QTimeZone("Europe/Berlin")).toSecsSinceEpoch();
}
}

void Regressions::startReminderFiresOnceAtPlannedClock()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Standup"}, {"day", planner.today()},
                                 {"clock", "09:30"}, {"estimate", 15}}));
    const int standup = findRow(planner.tasks(), "title", "Standup").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Whenever"}, {"day", planner.today()}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);
    qint64 now = berlinTodayAt(planner, 9, 28);
    reminders.setNowSource([&now] { return now; });

    // Two minutes early is too early.
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 0);

    // On the dot: one message naming the task and its planned span.
    now = berlinTodayAt(planner, 9, 30);
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);
    QVERIFY2(standup > 0, "the planned task was not found");
    QVERIFY(notifier.messages.first().summary.contains("Standup"));
    QVERIFY(notifier.messages.first().summary.contains("09:30"));
    QVERIFY(notifier.messages.first().actions.contains("start"));

    // The ticker keeps running every minute — the task is never named twice, and
    // a task without a start time never produces anything at all.
    for (int minute = 1; minute <= 20; ++minute) {
        now = berlinTodayAt(planner, 9, 30) + minute * 60;
        reminders.scan();
    }
    QCOMPARE(notifier.messages.size(), 1);
}

void Regressions::startReminderIgnoresDoneTasksAndMissedWindows()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Already done"}, {"day", planner.today()},
                                 {"clock", "08:00"}, {"estimate", 30}}));
    const int done = findRow(planner.tasks(), "title", "Already done").value("id").toInt();
    QVERIFY(planner.saveTask(0, {{"title", "Long missed"}, {"day", planner.today()},
                                 {"clock", "07:00"}, {"estimate", 30}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("startReminder", true));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);
    qint64 now = berlinTodayAt(planner, 8, 30);
    reminders.setNowSource([&now] { return now; });

    // A checked-off task is not going to start, and a start more than two minutes
    // in the past would only be noise — neither gets a message.
    QVERIFY(planner.setDone(done, true));
    reminders.scan();
    now = berlinTodayAt(planner, 23, 0);
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 0);

    // Exactly two minutes of grace: reached just inside it still counts.
    QVERIFY(planner.saveTask(0, {{"title", "Just in time"}, {"day", planner.today()},
                                 {"clock", "10:00"}, {"estimate", 30}}));
    now = berlinTodayAt(planner, 10, 2);
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);
    QVERIFY(notifier.messages.first().summary.contains("Just in time"));
}

void Regressions::timezoneSwitchRefiresNothing()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Cross zone"}, {"day", planner.today()},
                                 {"clock", "09:30"}, {"estimate", 30}}));

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);
    qint64 now = berlinTodayAt(planner, 9, 31);
    reminders.setNowSource([&now] { return now; });
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);

    // The same wall-clock minute now belongs to another zone's instant. Nothing
    // may be re-sent — and nothing may flood out either (issue #88 criterion 4).
    QVERIFY(planner.setDisplayTimeZone("America/New_York"));
    for (int step = 0; step < 30; ++step) {
        now += 60;
        reminders.scan();
    }
    QCOMPARE(notifier.messages.size(), 1);
    QVERIFY(planner.setDisplayTimeZone("Asia/Tokyo"));
    for (int step = 0; step < 30; ++step) {
        now += 60;
        reminders.scan();
    }
    QCOMPARE(notifier.messages.size(), 1);
}

void Regressions::notificationActionRoutesToPlannerRoutines()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QVERIFY(planner.setDisplayTimeZone("Europe/Berlin"));
    QVERIFY(planner.saveTask(0, {{"title", "Reminded task"}, {"day", planner.today()},
                                 {"clock", "09:30"}, {"estimate", 30}}));
    const int task = findRow(planner.tasks(), "title", "Reminded task").value("id").toInt();

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    RecordingNotifier notifier;
    Reminders reminders(&planner, &notifier, &preferences);
    qint64 now = berlinTodayAt(planner, 9, 30);
    reminders.setNowSource([&now] { return now; });
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 1);

    // "Fokus starten" runs the very routine the control channel routes to — no
    // second invocation path (issue #88).
    QVERIFY(planner.active().isEmpty());
    QVERIFY(QMetaObject::invokeMethod(&notifier, "handleActionInvoked",
                                      Q_ARG(uint, static_cast<uint>(notifier.lastSentId)),
                                      Q_ARG(QString, QStringLiteral("start"))));
    QCOMPARE(planner.active().value("task").toInt(), task);

    // "In Aion öffnen" asks the interface to raise the window.
    QSignalSpy raised(&reminders, &Reminders::raiseRequested);
    QVERIFY(planner.stopFocus(false));
    QVERIFY(planner.saveTask(0, {{"title", "Finished later"}, {"day", planner.today()}, {"estimate", 5}}));
    const int other = findRow(planner.tasks(), "title", "Finished later").value("id").toInt();
    QVERIFY(planner.startFocus(other));
    now = planner.active().value("started").toLongLong() + 6 * 60;
    reminders.scan();
    QCOMPARE(notifier.messages.size(), 2);
    QVERIFY(QMetaObject::invokeMethod(&notifier, "handleActionInvoked",
                                      Q_ARG(uint, static_cast<uint>(notifier.lastSentId)),
                                      Q_ARG(QString, QStringLiteral("open"))));
    QCOMPARE(raised.count(), 1);
}

void Regressions::notifierFallbackChainNeverRetries()
{
    // The normal path: a daemon that answers, and a repeated key that updates the
    // running message instead of stacking a second one.
    {
        RecordingNotifier working;
        const auto firstId = working.notify("focusEnd:7", "Focus finished", "body", {"open"});
        QVERIFY(firstId > 0);
        QVERIFY(working.notify("focusEnd:7", "Focus finished", "later") > 0);
        QCOMPARE(working.messages.size(), 2);
        QCOMPARE(working.messages.first().replacesId, 0);              // the first replaces nothing
        QCOMPARE(working.messages.last().replacesId, firstId);         // the update names it
        QCOMPARE(working.channel(), Notifier::Bus);
    }
    // No session bus at all: the desktop tray carries the message once.
    {
        RecordingNotifier trayOnly;
        trayOnly.busConnected = false;
        trayOnly.trayPresent = true;
        QVERIFY(trayOnly.notify("start:3", "Starting now", "body", {"start"}) > 0);
        QCOMPARE(trayOnly.busAttempts, 0);
        QCOMPARE(trayOnly.trayAttempts, 1);
        QCOMPARE(trayOnly.channel(), Notifier::Tray);
    }
    // Nothing available: no message and not a single delivery attempt — during
    // this run or any later one (issue #88 criterion 6).
    {
        RecordingNotifier dark;
        dark.busConnected = false;
        dark.trayPresent = false;
        QCOMPARE(dark.notify("a", "One", "body"), 0);
        QCOMPARE(dark.notify("b", "Two", "body"), 0);
        QCOMPARE(dark.notify("c", "Three", "body"), 0);
        QCOMPARE(dark.busAttempts, 0);
        QCOMPARE(dark.trayAttempts, 0);
        QVERIFY(!dark.available());
        QVERIFY(!dark.statusText().isEmpty());
    }
    // A bus that refuses the first Notify: one attempt, then the tray for that
    // message, and no further bus calls for the rest of the run.
    {
        RecordingNotifier refusing;
        refusing.busDelivers = false;
        refusing.trayPresent = true;
        QVERIFY(refusing.notify("a", "One", "body") > 0);
        refusing.notify("b", "Two", "body");
        QCOMPARE(refusing.busAttempts, 1);
        QCOMPARE(refusing.trayAttempts, 2);
    }
}

void Regressions::autostartFileLifecycle()
{
    QTemporaryDir directory;
    const auto home = QFileInfo(directory.filePath("home")).absoluteFilePath();
    QDir().mkpath(home);
    const QByteArray previousHome = qEnvironmentVariable("HOME").toUtf8();
    const QString previousXdg = qEnvironmentVariable("XDG_CONFIG_HOME");
    qputenv("HOME", home.toUtf8());
    qunsetenv("XDG_CONFIG_HOME");
    QScopeGuard restore([&] {
        qputenv("HOME", previousHome);
        if (previousXdg.isEmpty())
            qunsetenv("XDG_CONFIG_HOME");
        else
            qputenv("XDG_CONFIG_HOME", previousXdg.toUtf8());
    });

    Autostart autostart;
    const auto file = Autostart::filePath();
    QVERIFY2(file.endsWith("/.config/autostart/aion.desktop"), qPrintable(file));
    QVERIFY(!autostart.enabled());

    QVERIFY(autostart.setEnabled(true));
    QVERIFY(QFile::exists(file));
    QFile entry(file);
    QVERIFY(entry.open(QIODevice::ReadOnly));
    const QString contents = QString::fromUtf8(entry.readAll());
    entry.close();
    QVERIFY(contents.contains("[Desktop Entry]"));
    QVERIFY(contents.contains("Type=Application"));
    QVERIFY(contents.contains("Name=Aion"));
    QVERIFY(contents.contains("Exec="));
    QVERIFY(!contents.contains("Hidden=true"));
    QVERIFY(autostart.enabled());

    // Turning it off removes exactly that file again.
    QVERIFY(autostart.setEnabled(false));
    QVERIFY(!QFile::exists(file));
    QVERIFY(!autostart.enabled());

    // A foreign file of the same name is never overwritten or deleted: the toggle
    // says no rather than quietly eating someone else's autostart entry.
    QFile foreign(file);
    QDir().mkpath(QFileInfo(file).absolutePath());
    QVERIFY(foreign.open(QIODevice::WriteOnly));
    foreign.write("Not written by Aion\n");
    foreign.close();
    QVERIFY(!autostart.setEnabled(true));
    QVERIFY(QFile::exists(file));
    QVERIFY(!autostart.setEnabled(false));
    QVERIFY(QFile::exists(file));
}

void Regressions::notificationSettingsSectionUi()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save("language", "en"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QMetaObject::invokeMethod(window, "navigate", QVariant("settings")));

    QTRY_VERIFY(visibleItem(window->contentItem(), [](QQuickItem *item) {
        return item->property("text").toString() == QLatin1String("Notifications");
    }));

    const auto toggle = [window](const char *name) {
        auto *item = window->findChild<QQuickItem *>(QLatin1String(name));
        return item && item->isVisible() ? item : nullptr;
    };
    // The settings column is taller than any laptop viewport, and in the offscreen
    // harness its scroll extent can lag a page switch (the flickable still reports
    // the previous page's height). A tall window puts every section inside the clip
    // rect, so the clicks below hit through ordinary QML hit-testing — no shortcut.
    window->resize(1150, 2900);
    QTest::qWait(250);
    QVERIFY(toggle("notificationsEnabled"));
    QVERIFY(toggle("startReminderToggle"));
    QVERIFY(toggle("focusWarningToggle"));
    QVERIFY(toggle("autostartToggle"));

    // Default on, as the issue asks.
    QCOMPARE(toggle("notificationsEnabled")->property("checked").toBool(), true);
    QCOMPARE(toggle("startReminderToggle")->property("checked").toBool(), true);
    QCOMPARE(toggle("focusWarningToggle")->property("checked").toBool(), true);

    // A click writes through to the device settings immediately.
    auto *startToggle = toggle("startReminderToggle");
    scrollIntoView(window, startToggle);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(startToggle));
    QTRY_COMPARE(preferences.value("startReminder", true).toBool(), false);

    // The status line always says how notifications reach the desktop.
    auto *status = window->findChild<QQuickItem *>("notificationStatus");
    QVERIFY2(status, "the settings section shows no availability line (notificationStatus)");
    QVERIFY(!status->property("text").toString().isEmpty());

    // The Hyprland hint belongs to the autostart block.
    QTRY_VERIFY(visibleItem(window->contentItem(), [](QQuickItem *item) {
        return item->property("text").toString().contains(QLatin1String("exec-once = aion"));
    }));
}

void Regressions::germanTranslationsCoverNotificationStrings()
{
#ifdef AION_SOURCE_ROOT
    const QString dictionaryPath = QStringLiteral(AION_SOURCE_ROOT "/../src/de.json");
#else
    const QString dictionaryPath = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../src/de.json";
#endif
    QFile dictionary(dictionaryPath);
    QVERIFY2(dictionary.open(QIODevice::ReadOnly), qPrintable(dictionary.fileName()));
    const auto words = QJsonDocument::fromJson(dictionary.readAll()).object();
    const QStringList sources{
        "Notifications",
        "Desktop notifications",
        "Start time reminder",
        "One minute before focus ends",
        "Notifications are not available on this system.",
    };
    for (const auto &source : sources) {
        const auto translation = words.value(source).toString();
        QVERIFY2(!translation.isEmpty(), qUtf8Printable(QStringLiteral("missing German for: %1").arg(source)));
        QVERIFY2(translation != source || source.contains('%'),
                 qUtf8Printable(QStringLiteral("German equals English for: %1").arg(source)));
    }
}

// ---- Issue #92: changelog experience ----------------------------------------

namespace {

// The `changelog` service Main.qml consumes through its optional root property:
// releases(language) for the timeline, entryFor(version, language) for the modal.
// Each release is {version, date, dateText, dateShort, prerelease, points:[…]} — points
// already in the requested language and dates pre-formatted against a QLocale for it,
// which is what keeps translations out of the view layer.
QJSValue changelogStub(QQmlApplicationEngine &engine, const QString &jsReleases)
{
    const auto stub = engine.evaluate(QStringLiteral(
        "({\n"
        "    releases: function(language) { return %1; },\n"
        "    entryFor: function(version, language) {\n"
        "        var all = this.releases(language);\n"
        "        for (var i = 0; i < all.length; ++i)\n"
        "            if (all[i].version === version) return all[i];\n"
        "        return null;\n"
        "    }\n"
        "})").arg(jsReleases));
    Q_ASSERT_X(!stub.isError(), "changelogStub", stub.toString().toUtf8().constData());
    return stub;
}

// Load Main.qml the way main.cpp wires it, plus the changelog service. Same shape
// as updateChannelSetting's manual wiring: a fresh temporary profile per scenario.
QQuickWindow *loadChangelogWindow(QQmlApplicationEngine &engine, Planner &planner,
                                  DevicePreferences &preferences, const QJSValue &changelog)
{
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.setInitialProperties({{"changelog", QVariant::fromValue(changelog)}});
    auto *context = engine.rootContext();
    context->setContextProperty("localizer", new Localizer(&engine));
    context->setContextProperty("devicePreferences", &preferences);
    context->setContextProperty("planner", &planner);
    SyncEngine syncCtx(&planner); // inert while unpaired
    context->setContextProperty("syncEngine", &syncCtx);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return nullptr;
    return qobject_cast<QQuickWindow *>(engine.rootObjects().first());
}

// Any QObject descendant with this objectName, visible or not — dialogs live in the
// overlay, which findChild reaches through the window just fine.
QObject *namedObject(QQuickWindow *window, const QString &name)
{
    return window->findChild<QObject *>(name);
}

// A Controls 2 Popup is a QObject, not an Item. Its complete visual tree — header,
// content, footer — is the item hosting the background, so start walks there.
QQuickItem *visualRoot(QObject *popupOrItem)
{
    if (auto *item = qobject_cast<QQuickItem *>(popupOrItem))
        return item;
    auto *background = qobject_cast<QQuickItem *>(popupOrItem->property("background").value<QObject *>());
    return background ? background->parentItem() : nullptr;
}

bool hasScrollableDescendant(QQuickItem *root)
{
    for (auto *child : root->childItems()) {
        const auto cls = QString::fromUtf8(child->metaObject()->className());
        if (cls.contains(QStringLiteral("Flickable")) || cls.contains(QStringLiteral("ScrollView")))
            return true;
        if (hasScrollableDescendant(child))
            return true;
    }
    return false;
}

} // namespace

// The bundled changelog.json is the single source of truth for both views: it must
// parse, every entry must carry user-language points in de and en with an ISO date,
// and the version this application reports must have an entry — otherwise nobody
// sees anything after updating to it. Newest first, so the timeline renders as-is.
void Regressions::changelogDataComplete()
{
    QFile bundled(QStringLiteral(":/changelog.json"));
    QVERIFY2(bundled.open(QIODevice::ReadOnly),
             "src/changelog.json must be bundled through src/resources.qrc");
    QJsonParseError parse{};
    const auto document = QJsonDocument::fromJson(bundled.readAll(), &parse);
    QCOMPARE(parse.error, QJsonParseError::NoError);
    QVERIFY(document.isObject());
    const auto releases = document.object().value(QStringLiteral("releases")).toArray();
    QVERIFY2(!releases.isEmpty(), "changelog.json must list at least one release");

    for (const auto &value : releases) {
        const auto entry = value.toObject();
        const auto version = entry.value(QStringLiteral("version")).toString();
        QVERIFY2(!version.isEmpty(), "every changelog entry needs a version");
        QVERIFY2(QDate::fromString(entry.value(QStringLiteral("date")).toString(), Qt::ISODate).isValid(),
                 qPrintable(QStringLiteral("entry %1 needs an ISO date").arg(version)));
        QVERIFY2(entry.contains(QStringLiteral("prerelease")),
                 qPrintable(QStringLiteral("entry %1 must say whether it is a pre-release").arg(version)));
        const auto items = entry.value(QStringLiteral("items")).toObject();
        for (const auto language : {QStringLiteral("de"), QStringLiteral("en")}) {
            const auto points = items.value(language).toArray();
            QVERIFY2(!points.isEmpty(),
                     qPrintable(QStringLiteral("entry %1 has no %2 points").arg(version, language)));
            for (const auto &point : points)
                QVERIFY2(!point.toString().trimmed().isEmpty(),
                         qPrintable(QStringLiteral("entry %1 has a blank %2 point").arg(version, language)));
        }
    }

    // The application version this binary is built from (VERSION file, same source as
    // the AION_VERSION define main.cpp compiles in) must be covered — a release commit
    // that bumps VERSION without adding its entry turns this slot red.
#ifdef AION_SOURCE_ROOT
    QFile versionFile(QStringLiteral(AION_SOURCE_ROOT "/../VERSION"));
#else
    QFile versionFile(QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../VERSION");
#endif
    QVERIFY2(versionFile.open(QIODevice::ReadOnly), qPrintable(versionFile.fileName()));
    const auto applicationVersion = QString::fromUtf8(versionFile.readAll()).trimmed();
    bool covered = false;
    for (const auto &value : releases)
        if (value.toObject().value(QStringLiteral("version")).toString() == applicationVersion)
            covered = true;
    QVERIFY2(covered, qPrintable(QStringLiteral("changelog.json has no entry for %1").arg(applicationVersion)));

    // Newest first: the first entry is the current version.
    QCOMPARE(releases.first().toObject().value(QStringLiteral("version")).toString(), applicationVersion);

    // The C++ service QML talks to: same data through its API, with language
    // resolution and a null for versions that do not exist.
    Changelog changelog;
    const auto served = changelog.releases(QStringLiteral("en"));
    QCOMPARE(served.size(), releases.size());
    QCOMPARE(served.first().toMap().value(QStringLiteral("version")).toString(), applicationVersion);
    QVERIFY(!served.first().toMap().value(QStringLiteral("points")).toStringList().isEmpty());
    const auto german = changelog.entryFor(applicationVersion, QStringLiteral("de")).toMap();
    QVERIFY(!german.value(QStringLiteral("points")).toStringList().isEmpty());
    // Dates leave as text in the requested language: Qt.formatDate's named formats follow
    // the *system* locale, so formatting must happen here, not in QML (issue #92).
    QVERIFY(german.value(QStringLiteral("dateText")).toString().contains(QStringLiteral("Dezember")));
    QVERIFY(served.first().toMap().value(QStringLiteral("dateText")).toString()
                .contains(QStringLiteral("December")));
    QVERIFY(changelog.entryFor(QStringLiteral("9.9.9"), QStringLiteral("en")).isNull());
}

// A real update — a recorded previous version that differs from this one — shows the
// notes for exactly this version once, stamps the marker, and never returns on the
// next start.
void Regressions::changelogUpdateNotesUi()
{
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.6-rc11"));
    const auto releases = QStringLiteral(
        "[{version: '0.1.6-rc11', date: '2026-12-21', dateText: 'December 21, 2026', dateShort: '12/21/2026', prerelease: true, points: ["
        "'Planned blocks drag', 'Pomodoro intervals']},"
        " {version: '0.1.5', date: '2026-12-14', dateText: 'December 14, 2026', dateShort: '12/14/2026', prerelease: false, points: ['Automatic backups']}]");

    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save(QStringLiteral("language"), QStringLiteral("en")));
    QVERIFY(preferences.save(QStringLiteral("lastSeenChangelog"), QStringLiteral("0.1.6-rc8")));

    {
        Planner planner(directory.filePath("planner.sqlite3"));
        QVERIFY(planner.ready());
        QQmlApplicationEngine engine;
        auto *window = loadChangelogWindow(engine, planner, preferences, changelogStub(engine, releases));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowActive(window));

        auto *modal = namedObject(window, QStringLiteral("updateNotesDialog"));
        QVERIFY2(modal && modal->property("visible").toBool(),
                 "a real version change must show the update notes");
        QVERIFY(visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("text").toString() == QStringLiteral("New in 0.1.6-rc11");
        }));
        QVERIFY(visibleItem(window->contentItem(), [](QQuickItem *item) {
            return item->property("text").toString() == QStringLiteral("Pomodoro intervals");
        }));
        QTRY_COMPARE(preferences.value(QStringLiteral("lastSeenChangelog"), QString()).toString(),
                     QStringLiteral("0.1.6-rc11"));
        window->close();
    }

    // Same profile, next start: the marker matches, so nothing shows again.
    {
        Planner planner(directory.filePath("planner.sqlite3"));
        QVERIFY(planner.ready());
        QQmlApplicationEngine engine;
        auto *window = loadChangelogWindow(engine, planner, preferences, changelogStub(engine, releases));
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowActive(window));
        QTest::qWait(250);
        auto *modal = namedObject(window, QStringLiteral("updateNotesDialog"));
        QVERIFY2(!modal || !modal->property("visible").toBool(),
                 "the notes must not return after they were seen once");
        window->close();
    }
}

// The same version, recorded on an earlier start: quiet.
void Regressions::changelogSameVersionQuiet()
{
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.6-rc11"));
    const auto releases = QStringLiteral(
        "[{version: '0.1.6-rc11', date: '2026-12-21', dateText: 'December 21, 2026', dateShort: '12/21/2026', prerelease: true, points: ['Anything']}]");
    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save(QStringLiteral("language"), QStringLiteral("en")));
    QVERIFY(preferences.save(QStringLiteral("lastSeenChangelog"), QStringLiteral("0.1.6-rc11")));

    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QQmlApplicationEngine engine;
    auto *window = loadChangelogWindow(engine, planner, preferences, changelogStub(engine, releases));
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));
    QTest::qWait(250);
    auto *modal = namedObject(window, QStringLiteral("updateNotesDialog"));
    QVERIFY2(!modal || !modal->property("visible").toBool(),
             "the version already seen must not raise the notes again");
    window->close();
}

// A first install has no recorded version: stay silent, but stamp the marker so an
// update out of this version is recognised as a real one.
void Regressions::changelogFirstInstallSilent()
{
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.6-rc11"));
    const auto releases = QStringLiteral(
        "[{version: '0.1.6-rc11', date: '2026-12-21', dateText: 'December 21, 2026', dateShort: '12/21/2026', prerelease: true, points: ['Anything']}]");
    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save(QStringLiteral("language"), QStringLiteral("en")));
    QVERIFY(!preferences.value(QStringLiteral("lastSeenChangelog"), QString()).isValid()
            || preferences.value(QStringLiteral("lastSeenChangelog"), QString()).toString().isEmpty());

    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QQmlApplicationEngine engine;
    auto *window = loadChangelogWindow(engine, planner, preferences, changelogStub(engine, releases));
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));
    QTest::qWait(250);
    auto *modal = namedObject(window, QStringLiteral("updateNotesDialog"));
    QVERIFY2(!modal || !modal->property("visible").toBool(),
             "a first install must not show update notes");
    QCOMPARE(preferences.value(QStringLiteral("lastSeenChangelog"), QString()).toString(),
             QStringLiteral("0.1.6-rc11"));
    window->close();
}

// The app menu carries "What's New & History"; it opens the timeline with every
// release newest-first, pre-releases tagged, and Escape closes it like other dialogs.
void Regressions::changelogTimelineMenuUi()
{
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.6-rc11"));
    const auto releases = QStringLiteral(
        "[{version: '0.1.6-rc11', date: '2026-12-21', dateText: 'December 21, 2026', dateShort: '12/21/2026', prerelease: true, points: ["
        "'Planned blocks drag', 'Pomodoro intervals']},"
        " {version: '0.1.5', date: '2026-12-14', dateText: 'December 14, 2026', dateShort: '12/14/2026', prerelease: false, points: ['Automatic backups']}]");
    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save(QStringLiteral("language"), QStringLiteral("en")));
    QVERIFY(preferences.save(QStringLiteral("lastSeenChangelog"), QStringLiteral("0.1.6-rc11")));

    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QQmlApplicationEngine engine;
    auto *window = loadChangelogWindow(engine, planner, preferences, changelogStub(engine, releases));
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *menu = window->findChild<QObject *>(QStringLiteral("appMenuPopup"));
    QVERIFY(menu);
    QMetaObject::invokeMethod(menu, "open");
    QTRY_VERIFY_WITH_TIMEOUT(menuRows(window->contentItem()).size() >= 5, 2000);
    auto rowWithLabel = [&window](const QString &label) {
        for (auto *row : menuRows(window->contentItem()))
            if (row->property("label").toString() == label)
                return row;
        return static_cast<QQuickItem *>(nullptr);
    };
    auto *historyRow = rowWithLabel(QStringLiteral("What's New & History"));
    QVERIFY2(historyRow, "the app menu must offer What's New & History");
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(historyRow));

    auto *timeline = namedObject(window, QStringLiteral("changelogTimeline"));
    QVERIFY2(timeline && timeline->property("visible").toBool(), "the menu item must open the release timeline");
    QTest::qWait(350); // enter transition
    auto *timelineItem = visualRoot(timeline);
    QVERIFY(timelineItem);
    for (const QString &version : {QStringLiteral("0.1.6-rc11"), QStringLiteral("0.1.5")}) {
        auto *label = visibleItem(timelineItem, [&version](QQuickItem *item) {
            return item->property("text").toString() == version;
        });
        QVERIFY2(label, qPrintable(QStringLiteral("timeline is missing %1").arg(version)));
    }
    // The pre-release tag rides the rc entry only.
    auto *tag = visibleItem(timelineItem, [](QQuickItem *item) {
        return item->property("text").toString() == QStringLiteral("pre-release");
    });
    QVERIFY(tag);
    // The pill box must size itself to its label — a zero-width Rectangle let the text
    // spill left over the release date (found in the issue #92 screenshot matrix).
    auto *pill = tag->parentItem();
    QVERIFY(pill && pill->width() >= 40);
    auto *dateLabel = visibleItem(timelineItem, [](QQuickItem *item) {
        return item->property("text").toString() == QStringLiteral("12/21/2026");
    });
    QVERIFY(dateLabel);
    const QPointF pillLeft = pill->mapToItem(dateLabel->parentItem(), 0, 0);
    QVERIFY2(pillLeft.x() >= dateLabel->x() + dateLabel->width(),
             "the pre-release pill must sit right of the release date, not over it");

    QTest::keyClick(window, Qt::Key_Escape);
    QTRY_VERIFY(!timeline->property("visible").toBool());
    window->close();
}

// The owner's hard rule: the modal always fits — no scrollbar, no sub-pages. A long
// entry shows a selection plus "View full history", which opens the timeline.
void Regressions::changelogModalTrimsLongEntryUi()
{
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.6-rc11"));
    QStringList points;
    for (int i = 1; i <= 12; ++i)
        points << QStringLiteral(
            "Release note number %1, long enough that several of these together "
            "cannot fit into a small window at once").arg(i);
    QStringList quoted;
    for (const auto &point : points)
        quoted << QStringLiteral("'%1'").arg(point);
    const auto releases = QStringLiteral(
        "[{version: '0.1.6-rc11', date: '2026-12-21', dateText: 'December 21, 2026', dateShort: '12/21/2026', prerelease: true, points: [%1]}]")
                            .arg(quoted.join(QStringLiteral(", ")));
    QTemporaryDir directory;
    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QVERIFY(preferences.save(QStringLiteral("language"), QStringLiteral("en")));
    QVERIFY(preferences.save(QStringLiteral("lastSeenChangelog"), QStringLiteral("0.1.6-rc8")));

    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QQmlApplicationEngine engine;
    auto *window = loadChangelogWindow(engine, planner, preferences, changelogStub(engine, releases));
    QVERIFY(window);
    window->setWidth(560);
    window->setHeight(530); // the matrix floor — where overflow always shows first
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *modal = namedObject(window, QStringLiteral("updateNotesDialog"));
    QVERIFY2(modal && modal->property("visible").toBool(), "the update notes must open on a real update");
    QTRY_VERIFY(modal->property("height").toDouble() > 0);
    QTest::qWait(350); // let the enter transition settle

    auto *modalItem = visualRoot(modal);
    QVERIFY(modalItem);
    QVERIFY(!hasScrollableDescendant(modalItem));
    QVERIFY2(modal->property("height").toDouble() <= window->height(),
             qPrintable(QStringLiteral("modal %1 taller than window %2")
                            .arg(modal->property("height").toDouble()).arg(window->height())));
    const auto shown = modal->property("shownCount").toInt();
    QVERIFY2(shown > 0 && shown < points.size(),
             "a long entry must show a selection, not everything or nothing");
    auto *historyButton = visibleItem(modalItem, [](QQuickItem *item) {
        return item->property("text").toString() == QStringLiteral("View full history");
    });
    QVERIFY2(historyButton, "a trimmed modal needs a View full history button");

    // Rendered truth: the content column must end above the footer box — property-only
    // checks missed a ~5px-cramped bottom at 560×530 (issue #92).
    auto *footerBox = visibleItem(modalItem, [](QQuickItem *item) {
        return QString::fromLatin1(item->metaObject()->className()).contains(QStringLiteral("DialogButtonBox"));
    });
    QVERIFY2(footerBox, "the modal footer box must exist");
    auto *contentColumn = visibleItem(modalItem, [](QQuickItem *item) {
        return QString::fromLatin1(item->metaObject()->className())
            .startsWith(QStringLiteral("QQuickColumnLayout"));
    });
    QVERIFY2(contentColumn, "the fitted bullets live in a column");
    const qreal columnBottom = contentColumn->mapToItem(modalItem, QPointF(0, contentColumn->height())).y();
    QVERIFY2(columnBottom <= footerBox->y() + 1.0,
             qPrintable(QStringLiteral("content reaches y=%1 while the footer starts at y=%2 — cramped")
                            .arg(columnBottom).arg(footerBox->y())));

    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, centerOf(historyButton));
    auto *timeline = namedObject(window, QStringLiteral("changelogTimeline"));
    QVERIFY2(timeline && timeline->property("visible").toBool(), "the button must open the timeline");
    QTRY_VERIFY(!modal->property("visible").toBool());
    window->close();
}

// Every new user-visible string lands with its de.json entry in the same change.
void Regressions::germanTranslationsCoverChangelogStrings()
{
#ifdef AION_SOURCE_ROOT
    const QString dictionaryPath = QStringLiteral(AION_SOURCE_ROOT "/../src/de.json");
#else
    const QString dictionaryPath = QFileInfo(QStringLiteral(__FILE__)).absolutePath() + "/../src/de.json";
#endif
    QFile dictionary(dictionaryPath);
    QVERIFY2(dictionary.open(QIODevice::ReadOnly), qPrintable(dictionary.fileName()));
    const auto words = QJsonDocument::fromJson(dictionary.readAll()).object();
    const QStringList sources{
        "What's New & History",
        "New in %1",
        "View full history",
        "pre-release",
    };
    for (const auto &source : sources) {
        const auto translation = words.value(source).toString();
        QVERIFY2(!translation.isEmpty(), qUtf8Printable(QStringLiteral("missing German for: %1").arg(source)));
        QVERIFY2(translation != source || source.contains('%'),
                 qUtf8Printable(QStringLiteral("German equals English for: %1").arg(source)));
    }
}

// Issue #87: after a fresh window load the Home layout must stack its cards in
// model order. The section's `tasks` binding sorted by overdue rank alone and
// relied on sort stability; QML's Array.sort is not stable in Qt 6.8, so equal
// ranks came out permuted ([7,6,8,5,4,1,3,2] for a model of 1..6) and the
// layout faithfully rendered that — wrong card order and wrong stack head.
void Regressions::homeCardOrderFollowsModelOnFreshLoad()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    QStringList openTitles, doneTitles;
    for (const auto &title : {"One", "Two", "Three", "Four", "Five", "Six"}) {
        QVERIFY(planner.saveTask(0, {{"title", QString::fromLatin1(title)}, {"day", planner.today()}}));
        openTitles << QString::fromLatin1(title);
    }
    for (const auto &title : {"Done one", "Done two"}) {
        QVERIFY(planner.saveTask(0, {{"title", QString::fromLatin1(title)}, {"day", planner.today()}}));
        QVERIFY(planner.setDone(findRow(planner.tasks(), "title", QString::fromLatin1(title))
                                .value("id").toInt(), true));
        doneTitles << QString::fromLatin1(title);
    }

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTest::qWait(300); // let every delegate land before the order is read

    // The model Home renders: open cards in stored order, completed group last.
    const auto shown = window->property("shownTasks").value<QJSValue>().toVariant().toList();
    QStringList expected;
    QStringList expectedDone;
    for (const auto &task : shown) {
        const auto row = task.toMap();
        if (row.value("done").toBool())
            expectedDone << row.value("title").toString();
        else
            expected << row.value("title").toString();
    }
    QCOMPARE(expected, openTitles);
    QCOMPARE(expectedDone, doneTitles);

    // The child order the layout actually stacks — creation order, exactly what
    // the issue dumped. Walking childItems() pre-order visits each section's
    // cards in the sequence ColumnLayout lays them out.
    QStringList actual;
    std::function<void(QQuickItem *)> collect = [&](QQuickItem *item) {
        if (QByteArrayView(item->metaObject()->className()).startsWith("TaskCard_")) {
            const auto value = item->property("task");
            const auto row = value.metaType() == QMetaType::fromType<QJSValue>()
                ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
            actual << row.value("title").toString();
        }
        for (auto *child : item->childItems())
            collect(child);
    };
    collect(window->contentItem());
    const QStringList modelOrder = expected + expectedDone;
    QVERIFY2(actual == modelOrder,
             qPrintable(QStringLiteral("card child order %1 deviates from model order %2")
                            .arg(actual.join(QLatin1Char(',')), modelOrder.join(QLatin1Char(',')))));

    // The stack head must be the first completed card of the model — the one
    // visible when the stack is collapsed.
    auto *head = visibleItem(window->contentItem(), [&](QQuickItem *item) {
        if (!QByteArrayView(item->metaObject()->className()).startsWith("TaskCard_"))
            return false;
        const auto value = item->property("task");
        const auto row = value.metaType() == QMetaType::fromType<QJSValue>()
            ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
        return row.value("title").toString() == expectedDone.first()
            && item->property("completedStackCount").toInt() >= 2;
    });
    QVERIFY2(head, "the completed-stack head must be the first completed card of shownTasks");

    window->close();
}

// Issue #107, first finding (src/AgendaTimeline.qml:100). `layoutLanes` sorts every block
// in a day column by start time and, for equal starts, the longer block first — and stops.
// Two blocks sharing both start and end are equal under that comparator, so which one took
// lane 0 (the left slot of an overlap cluster) was whatever permutation the engine chose:
// hand it the same six blocks in another order and the lanes move sideways on screen. The
// comparator has to be a total order, tie-broken on the block key it already builds.
void Regressions::agendaLaneAssignmentIgnoresTiedInputOrder()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    QQuickItem *timeline = nullptr;
    std::function<void(QQuickItem *)> findTimeline = [&](QQuickItem *item) {
        if (!timeline && QByteArrayView(item->metaObject()->className()).startsWith("AgendaTimeline_"))
            timeline = item;
        for (auto *child : item->childItems())
            if (!timeline)
                findTimeline(child);
    };
    findTimeline(window->contentItem());
    QVERIFY2(timeline, "the agenda timeline must be reachable from the loaded window");

    // Six blocks all covering 09:00–10:00: every pair is equal under the old comparator,
    // and no two of them can share a lane, so the sort order *is* the visible order.
    const auto planned = [](int taskId) {
        return QVariantMap{{"taskId", taskId}, {"startMinute", 540.0}, {"endMinute", 600.0}};
    };
    const auto booked = [](int id) {
        return QVariantMap{{"id", id}, {"startMinute", 540.0}, {"endMinute", 600.0}};
    };
    bool lanesAnswered = true;
    const auto lanesFor = [timeline, &lanesAnswered](QVariantList blocks, QVariantList entries) {
        std::reverse(blocks.begin(), blocks.end());   // the same set, handed over swapped
        std::reverse(entries.begin(), entries.end());
        QVariant result;
        if (!QMetaObject::invokeMethod(timeline, "layoutLanes", Q_RETURN_ARG(QVariant, result),
                                       Q_ARG(QVariant, blocks), Q_ARG(QVariant, entries)))
            lanesAnswered = false;
        QStringList lanes;
        const auto map = result.toMap();
        for (auto it = map.cbegin(); it != map.cend(); ++it)
            lanes << QStringLiteral("%1:%2/%3").arg(it.key())
                      .arg(it.value().toList().at(0).toDouble())
                      .arg(it.value().toList().at(1).toDouble());
        lanes.sort();   // the map's own key order, so the two runs are comparable
        return lanes.join(QLatin1Char(','));
    };

    const QVariantList blocks {planned(11), planned(12), planned(13), planned(14)};
    const QVariantList entries {booked(5), booked(6)};
    const QString forward = lanesFor(blocks, entries);
    QVERIFY2(lanesAnswered, "AgendaTimeline.layoutLanes must be callable from the loaded window");
    QVERIFY2(!forward.isEmpty(), "layoutLanes must answer for the blocks it is given");
    QCOMPARE(lanesFor(QVariantList(blocks.crbegin(), blocks.crend()),
                      QVariantList(entries.crbegin(), entries.crend())), forward);

    // Pinned: the tie-break is the block key, so the lane order reads p11 … s6. Without a
    // final key there is no such thing as *the* order — that is the defect.
    QCOMPARE(forward, QStringLiteral("p11:0/6,p12:1/6,p13:2/6,p14:3/6,s5:4/6,s6:5/6"));

    window->close();
}

// Issue #107, second finding (src/AgendaTimeline.qml:530). The completion dots of a day
// were sorted by minute alone before being clustered into marker groups. Two tasks ticked
// off inside the same minute are equal there, and the group is rendered from its front —
// `modelData.slice(0, visibleCount)` inline, everything else behind the "+N" list — so a
// tie decided which tick sat in the column and which one a person had to open a popup for.
// Grouping therefore needs a total order too: minute, then the task id.
void Regressions::completionMarkerGroupsIgnoreTiedInputOrder()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    QQuickItem *timeline = nullptr;
    std::function<void(QQuickItem *)> findTimeline = [&](QQuickItem *item) {
        if (!timeline && QByteArrayView(item->metaObject()->className()).startsWith("AgendaTimeline_"))
            timeline = item;
        for (auto *child : item->childItems())
            if (!timeline)
                findTimeline(child);
    };
    findTimeline(window->contentItem());
    QVERIFY2(timeline, "the agenda timeline must be reachable from the loaded window");

    QVariantList tasks;
    const auto completion = [](int taskId, double minute) {
        return QVariantMap{{"taskId", taskId}, {"minute", minute}, {"day", QStringLiteral("2026-12-01")}};
    };
    // Four tasks ticked off within one minute, three within the next cluster, one on its own.
    // The ids arrive in no useful order, so a passing run can only come from the comparator:
    // with minute alone this very array comes out 22,23,21,24,25,27,26 forward and
    // 21,23,22,24,25,26,27 reversed. Cluster gaps (44 px per hour against a marker of 13 px
    // plus 2 px spacing) keep the three groups apart for sure.
    tasks << completion(24, 540.0) << completion(21, 540.0) << completion(26, 600.0)
          << completion(22, 540.0) << completion(27, 600.0) << completion(23, 540.0)
          << completion(25, 600.0) << completion(28, 700.0);

    bool groupingAnswered = true;
    const auto groupsFor = [timeline, &groupingAnswered](const QVariantList &input) {
        QVariant result;
        if (!QMetaObject::invokeMethod(timeline, "completionGroups", Q_RETURN_ARG(QVariant, result),
                                       Q_ARG(QVariant, input)))
            groupingAnswered = false;
        QStringList groups;
        for (const auto &group : result.toList()) {
            QStringList ids;
            for (const auto &task : group.toList())
                ids << QString::number(task.toMap().value("taskId").toInt());
            groups << ids.join(QLatin1Char('+'));
        }
        return groups.join(QStringLiteral(" | "));
    };

    const QString ordered = groupsFor(tasks);
    QVERIFY2(groupingAnswered, "AgendaTimeline must expose completionGroups() so the marker order "
                               "is reachable — that is what made this ordering untestable");
    QVariantList shuffled = tasks;
    std::reverse(shuffled.begin(), shuffled.end());
    QCOMPARE(groupsFor(shuffled), ordered);

    // Pinned: inside a cluster the ticks read in task-id order, which is what decides the
    // inline badges and the contents of the "+N" popup.
    QCOMPARE(ordered, QStringLiteral("21+22+23+24 | 25+26+27 | 28"));

    window->close();
}

// Issue #107, third finding (src/Main.qml:210). `scrollToOverdue` took the first element of
// the overdue tasks sorted by day. Several open tasks on the same oldest day are equal under
// that comparator, so the jump line scrolled to an arbitrary one of them — a different card
// after a restart than before it. The pick needs a final key; `overdueSinceDay` now reads the
// same helper so both agree on which task represents the oldest overdue day.
void Regressions::overdueJumpPickIsDeterministicForSameDay()
{
    QTemporaryDir directory;
    Planner planner(directory.filePath("planner.sqlite3"));
    QVERIFY(planner.ready());
    const auto yesterday = planner.shiftDay(planner.today(), -1);
    const auto older = planner.shiftDay(planner.today(), -3);
    for (const auto &title : {"Later one", "Older b", "Older a"}) {
        QVERIFY(planner.saveTask(0, {{"title", QString::fromLatin1(title)},
                                     {"day", title == "Later one" ? yesterday : older}}));
    }

    DevicePreferences preferences(directory.filePath("preferences.ini"));
    QQmlApplicationEngine engine;
    auto *window = loadMainWindow(engine, planner, preferences);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    bool pickAnswered = true;
    const auto pickId = [window, &pickAnswered](const QVariantList &tasks) {
        QVariant result;
        if (!QMetaObject::invokeMethod(window, "oldestOverdueTask", Q_RETURN_ARG(QVariant, result),
                                       Q_ARG(QVariant, tasks)))
            pickAnswered = false;
        return result.toMap().value("id").toInt();
    };
    const auto row = [](int id, const QString &day) {
        return QVariantMap{{"id", id}, {"day", day}};
    };

    // Three tasks on the same oldest day: every order must land on the same one.
    const QVariantList tied {row(31, older), row(32, older), row(33, older)};
    const int picked = pickId(tied);
    QVERIFY2(pickAnswered, "Main must expose oldestOverdueTask(tasks) so the tie-break the jump "
                           "relies on is reachable");
    QVERIFY2(picked != 0, "the pick must name a task when overdue tasks exist");
    QVariantList reversed(tied.crbegin(), tied.crend());
    QCOMPARE(pickId(reversed), picked);

    // A nearer day never wins, and the id tie-break is pinned so the choice is a decision,
    // not an accident of the current engine.
    QCOMPARE(picked, 31);
    const QVariantList mixed {row(41, yesterday), row(42, older), row(40, older)};
    QCOMPARE(pickId(mixed), 40);

    // The real rows go through the same helper: `overdueSinceDay` is the day of that pick,
    // so the line's text and the card it jumps to can no longer disagree with each other.
    const auto overdue = window->property("overdueTasks").value<QJSValue>().toVariant().toList();
    QVERIFY(overdue.size() >= 3);
    int expectedId = 0;
    for (const auto &task : overdue) {
        const auto rowMap = task.toMap();
        if (rowMap.value("day").toString() != older)
            continue;
        const int id = rowMap.value("id").toInt();
        if (!expectedId || id < expectedId)
            expectedId = id;
    }
    QVERIFY(expectedId);
    QCOMPARE(pickId(overdue), expectedId);
    QCOMPARE(window->property("overdueSinceDay").toString(), older);

    window->close();
}

QTEST_MAIN(Regressions)
#include "regressions.moc"