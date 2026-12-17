#include "localizer.h"
#include "planner.h"
#include "devicepreferences.h"
#include "releaseupdates.h"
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
#include <QQuickStyle>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTextStream>
#include <QWindow>
#include <memory>

namespace {
int runAion(QCoreApplication &app, bool cli, const QString &directory, bool &restart);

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
    if (cli && app->arguments().mid(1) != QStringList{"export", "--json"}) {
        QTextStream(stderr) << "Usage: aion [export --json]\n";
        return 1;
    }
    if (!cli) {
        QGuiApplication::setApplicationDisplayName("Aion");
        QGuiApplication::setDesktopFileName(qEnvironmentVariable("FLATPAK_ID", "aion"));
        QGuiApplication::setWindowIcon(QIcon(":/aion.png"));
        QQuickStyle::setStyle("Basic");
    }

    const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!QDir().mkpath(directory))
        return startupError(*app, cli, QObject::tr("Could not create %1.").arg(directory));
    QLockFile lock(directory + "/desktop.lock");
    if (!lock.tryLock())
        return startupError(*app, cli, QObject::tr("Close the other Aion process and try again."));
    const auto executable = app->applicationFilePath();
    bool restart = false;
    const int result = runAion(*app, cli, directory, restart);
    if (result != 0 || !restart)
        return result;

    lock.unlock();
    if (QProcess::startDetached(executable, {}))
        return 0;
    qWarning("Aion could not relaunch after installing the update.");
    return 1;
}

namespace {
int runAion(QCoreApplication &app, bool cli, const QString &directory, bool &restart)
{
    Planner planner(directory + "/planner.sqlite3");
    if (!planner.ready())
        return startupError(app, cli, planner.error());
    if (cli) {
        QTextStream(stdout) << QJsonDocument::fromVariant(planner.exportData()).toJson();
        return 0;
    }

    DevicePreferences preferences(directory + "/preferences.ini");
    ReleaseUpdates releaseUpdates(app.applicationVersion());
    SyncEngine syncEngine(&planner);
    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral("qrc:/"));
    engine.setInitialProperties({{"releaseUpdates", QVariant::fromValue(&releaseUpdates)}});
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
    const int result = app.exec();
    restart = window->property("restartingForUpdate").toBool();
    return result;
}
}
