#include "devicepreferences.h"
#include "localizer.h"
#include "planner.h"
#include "releaseupdates.h"

#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>
#include <algorithm>
#include <functional>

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

QPoint centerOf(QQuickItem *item)
{
    return item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint();
}

// Load Main.qml the way main.cpp wires it, so a slot can drive the real window.
QQuickWindow *loadMainWindow(QQmlApplicationEngine &engine, Planner &planner, DevicePreferences &preferences)
{
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.rootContext()->setContextProperty("localizer", new Localizer(&engine));
    engine.rootContext()->setContextProperty("devicePreferences", &preferences);
    engine.rootContext()->setContextProperty("planner", &planner);
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return nullptr;
    return qobject_cast<QQuickWindow *>(engine.rootObjects().first());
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
    void inboxTriage();
    void inboxCaptureFlow();
    void captureSuggestionSingleHighlight();
    void captureSuggestionScrollUnderRestingCursor();
    void naturalDateCaptureFlow();
    void dateChipTabChain();
    void germanTranslationsCoverNewDateString();
    void startPagePreference();
    void taskEditorStacksWhenNarrow();
    void taskEditorChoiceTipTracksRow();
    void weekHeaderDonePillRemoved();
    void scheduledBlockApi();
    void scheduledBookingBooksAndUndoes();
    void scheduledBookingIdempotent();
    void scheduledBookingAdjustedOnEdit();
    void scheduledBookingMoveToPastUndoes();
    void scheduledBookingUndoRemovesOccurrence();
    void scheduledBlocksRender();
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
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(package)}), tag, "x86_64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(package), asset(package + ".sig", "starter")}),
        tag, "x86_64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(release({asset(package), asset(package + ".sig", "uploaded", 0)}),
        tag, "x86_64").isEmpty());
    const auto signedRelease = release({asset(package), asset(package + ".sig")});
    QCOMPARE(ReleaseUpdates::signedPackageUrl(signedRelease, tag, "x86_64"),
        QUrl("https://github.com/maajix/Aion/releases/download/" + tag + "/" + package));
    QVERIFY(ReleaseUpdates::signedPackageUrl(signedRelease, tag, "arm64").isEmpty());
    QVERIFY(ReleaseUpdates::signedPackageUrl(signedRelease, "../other", "x86_64").isEmpty());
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
    QCOMPARE(ReleaseUpdates::signedPackageUrl(rcRelease, rcTag, "x86_64"),
        QUrl("https://github.com/maajix/Aion/releases/download/" + rcTag + "/" + package));
    QVERIFY(ReleaseUpdates::signedPackageUrl(rcRelease, "v0.1.6-rc0", "x86_64").isEmpty());  // malformed tag never resolves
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
    QVERIFY(execute(path, "ALTER TABLE tasks DROP COLUMN repeat_schedule"));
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

QTEST_MAIN(Regressions)
#include "regressions.moc"
