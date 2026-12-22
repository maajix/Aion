#include "controlchannel.h"
#include "appdata.h"
#include "autostart.h"
#include "changelog.h"
#include "localizer.h"
#include "notifier.h"
#include "planner.h"
#include "devicepreferences.h"
#include "releaseupdates.h"
#include "reminders.h"
#include "syncengine.h"

#include <QApplication>
#include <QDir>
#include <QIcon>
#include <QJsonDocument>
#include <QLockFile>
#include <QMenu>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QTimer>
#include <QWindow>
#include <memory>

namespace {
int runAion(QCoreApplication &app, bool cli, const QJsonObject &request, const QString &directory, bool &restart);

int startupError(QCoreApplication &app, bool cli, const QString &message)
{
    if (cli) {
        QTextStream(stderr) << message << '\n';
        return 1;
    }
    QQmlApplicationEngine engine;
    auto *localizer = new Localizer(&engine);
    localizer->setLanguage("en");
    engine.setInitialProperties({{"message", message}});
    engine.load(QUrl("qrc:/StartupError.qml"));
    if (!engine.rootObjects().isEmpty())
        app.exec();
    return 1;
}
}

int main(int argc, char **argv)
{
    const bool cli = argc > 1;
    const std::unique_ptr<QCoreApplication> app(cli
        ? new QCoreApplication(argc, argv) : new QApplication(argc, argv));
    app->setApplicationName("aion");
    app->setApplicationVersion(QStringLiteral(AION_VERSION));
    QJsonObject request;
    if (cli) {
        QString usageError;
        if (!parseControlCommand(app->arguments().mid(1), &request, &usageError)) {
            QTextStream(stderr) << usageError << '\n';
            return 1;
        }
    }
    if (!cli) {
        QGuiApplication::setApplicationDisplayName("Aion");
        QGuiApplication::setDesktopFileName(qEnvironmentVariable("FLATPAK_ID", "aion"));
        QGuiApplication::setWindowIcon(QIcon(":/aion.png"));
        QQuickStyle::setStyle("Basic");
    }

    // Everything Aion creates below its data directory — lock file, database
    // with SQLite's sidecars, preferences and backups — must be born owner-
    // only whatever the shell's umask was (issues #5 and #81). Files that an
    // older start left open are repaired every time the database opens.
    const OwnerOnlyUmask ownerOnlyFiles;

    const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!QDir().mkpath(directory))
        return startupError(*app, cli, QObject::tr("Could not create %1.").arg(directory));
    QLockFile lock(directory + "/desktop.lock");
    if (!lock.tryLock()) {
        // Another instance owns the database. Never open a second write path:
        // forward over its control channel instead — with arguments that is the
        // command, without them a plain raise of the running window (issue #79).
        const auto path = aionSocketPath();
        QString channelError;
        const bool watching = cli && request.value("cmd").toString() == QLatin1String("watch");
        const int result = watching ? watchRunningApp(path, &channelError)
                                    : sendToRunningApp(cli ? request : QJsonObject{{"cmd", "raise"}},
                                                      path, &channelError);
        if (!channelError.isEmpty())
            QTextStream(stderr) << channelError << '\n';
        return result;
    }
    const auto executable = app->applicationFilePath();
    bool restart = false;
    const int result = runAion(*app, cli, request, directory, restart);
    if (result != 0 || !restart)
        return result;

    lock.unlock();
    if (QProcess::startDetached(executable, {}))
        return 0;
    qWarning("Aion could not relaunch after installing the update.");
    return 1;
}

namespace {
int runAion(QCoreApplication &app, bool cli, const QJsonObject &request, const QString &directory, bool &restart)
{
    Planner planner(directory + "/planner.sqlite3");
    if (!planner.ready())
        return startupError(app, cli, planner.error());
    if (cli) {
        // Commands that need a live window or the live change stream: a clear
        // refusal — headless mode never pretends to serve them.
        if (commandNeedsRunningApp(request)) {
            QTextStream(stderr) << QObject::tr("Aion is not running — start it first.") << '\n';
            return 1;
        }
        if (request.value("cmd").toString() == QLatin1String("export")) {
            // The exact output `aion export --json` has always produced.
            QTextStream(stdout) << QJsonDocument::fromVariant(planner.exportData()).toJson();
            return 0;
        }
        return printControlReply(controlChannelReply(planner, request));
    }

    DevicePreferences preferences(directory + "/preferences.ini");
    ReleaseUpdates releaseUpdates(app.applicationVersion());
    // Issue #92: bundled release notes for the update modal and the history timeline.
    Changelog changelog;
    SyncEngine syncEngine(&planner);
    // Issue #88: desktop reminders. The channel decides where a message goes, the
    // service decides whether one is due; both are handed to QML for the settings
    // section and driven by a minute ticker below.
    Notifier notifier;
    Autostart autostart;
    Reminders reminders(&planner, &notifier, &preferences);
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.setInitialProperties({{"releaseUpdates", QVariant::fromValue(&releaseUpdates)},
                                 {"notificationChannel", QVariant::fromValue(&notifier)},
                                 {"autostartEntry", QVariant::fromValue(&autostart)},
                                 {"changelog", QVariant::fromValue(&changelog)}});
    auto *context = engine.rootContext();
    context->setContextProperty("planner", &planner);
    context->setContextProperty("syncEngine", &syncEngine);
    auto *localizer = new Localizer(&engine);
    context->setContextProperty("localizer", localizer);
    context->setContextProperty("devicePreferences", &preferences);
    localizer->setLanguage(preferences.value("language", "en").toString());
    engine.load(QUrl("qrc:/Main.qml"));
    if (engine.rootObjects().isEmpty())
        return 1;

    auto *window = qobject_cast<QWindow *>(engine.rootObjects().constFirst());
    auto *focusTimer = window->findChild<QWindow *>("focusTimer");
    const auto showWindow = [window] { QMetaObject::invokeMethod(window, "restoreMainWindow"); };
    QMenu trayMenu;
    trayMenu.addAction(QObject::tr("Open Aion"), window, showWindow);
    QSystemTrayIcon tray(QGuiApplication::windowIcon());
    tray.setToolTip(QGuiApplication::applicationDisplayName());
    tray.setContextMenu(&trayMenu);
    QObject::connect(&tray, &QSystemTrayIcon::activated, window, [showWindow](auto reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::DoubleClick)
            showWindow();
    });
    QObject::connect(focusTimer, &QWindow::visibleChanged, &tray, &QSystemTrayIcon::setVisible);
    tray.setVisible(focusTimer->isVisible());

    // Issue #88: the fallback path uses this very icon rather than a second one,
    // and a button in a message raises the window through the same route as the
    // tray menu. The ticker is what notices a planned start time or a free run
    // that has reached its estimate; interval runs report themselves.
    notifier.setTrayIcon(&tray);
    QObject::connect(&reminders, &Reminders::raiseRequested, window, showWindow);
    QTimer reminderTicker;
    reminderTicker.setInterval(60 * 1000);
    reminderTicker.setTimerType(Qt::CoarseTimer);
    QObject::connect(&reminderTicker, &QTimer::timeout, &reminders, [&reminders] { reminders.scan(); });
    reminderTicker.start();
    reminders.scan();

    // Control channel for `aion <command>` while this instance holds the lock.
    // Declared after the window so it is torn down before the QML engine; a
    // failure to listen only costs the channel, never the app itself.
    ControlChannel channel(&planner, aionSocketPath());
    channel.setUiHandler([window](const QString &action, const QString &argument, QString *error) {
        if (action == QLatin1String("raise")) {
            QMetaObject::invokeMethod(window, "restoreMainWindow");
            return true;
        }
        if (action == QLatin1String("capture")) {
            QMetaObject::invokeMethod(window, "navigate", QVariant(QStringLiteral("home")));
            auto *field = qvariant_cast<QQuickItem *>(window->property("goalCaptureField"));
            if (field)
                QMetaObject::invokeMethod(field, "forceActiveFocus");
            return true;
        }
        if (action == QLatin1String("task")) {
            QVariant revealed;
            // The QML comparison is strict (`===`), so hand over a number, not the string.
            QMetaObject::invokeMethod(window, "revealTask", Q_RETURN_ARG(QVariant, revealed), Q_ARG(QVariant, argument.toInt()));
            if (!revealed.toBool()) {
                *error = QObject::tr("No task %1.").arg(argument);
                return false;
            }
            return true;
        }
        static const QStringList pages{"home", "backlog", "plan", "focus", "calendar", "settings"};
        if (!pages.contains(argument)) {
            *error = QObject::tr("Unknown page \"%1\".").arg(argument);
            return false;
        }
        QMetaObject::invokeMethod(window, "navigate", QVariant(argument));
        return true;
    });
    QString channelError;
    if (!channel.start(&channelError))
        qWarning("Aion control channel unavailable: %s", qPrintable(channelError));

    const int result = app.exec();
    restart = window->property("restartingForUpdate").toBool();
    return result;
}
}
