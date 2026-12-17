// aion-syncserver — the ephemeral LAN sync relay of issue #35, phase 2.
//
// Runs on any machine in the network (systemd unit or Docker container with a
// volume for --data). It only buffers ops until every paired device has
// acknowledged them; plan data does not persist here.
//
//   aion-syncserver [--bind 127.0.0.1] [--port 8456] [--data <dir>]
//                   [--cert <pem>] [--key <pem>]
//
// TLS: pass a self-signed certificate and key with --cert/--key; the Aion
// client pins that certificate during pairing. Without them the relay serves
// plain HTTP, which is only acceptable on loopback. The default bind address
// is 127.0.0.1 — LAN operation needs an explicit --bind 0.0.0.0.
#include "relayserver.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QDebug>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("aion-syncserver");
    QCoreApplication::setApplicationVersion(QT_VERSION_STR);

    QCommandLineParser parser;
    parser.setApplicationDescription("Aion LAN sync relay (ephemeral buffer)");
    parser.addHelpOption();
    parser.addPositionalArgument("data", "Directory holding the relay database", "[data]");
    const QCommandLineOption bind({"b", "bind"}, "Address to listen on (default 127.0.0.1; use 0.0.0.0 for LAN)",
                                  "address", "127.0.0.1");
    const QCommandLineOption port({"p", "port"}, "Port to listen on", "port", "8456");
    const QCommandLineOption cert({"c", "cert"}, "PEM certificate for TLS (self-signed; clients pin it at pairing)",
                                  "path");
    const QCommandLineOption key({"k", "key"}, "PEM private key matching --cert", "path");
    parser.addOptions({bind, port, cert, key});
    parser.process(app);

    const QString dataDir = parser.positionalArguments().value(0, QDir::currentPath() + "/aion-sync-data");
    RelayServer relay;
    if (!relay.start(dataDir, parser.value(bind), static_cast<quint16>(parser.value(port).toUInt()),
                     parser.value(cert), parser.value(key))) {
        qCritical("aion-syncserver: could not start (see messages above)");
        return 1;
    }
    qInfo().noquote() << "listening on" << parser.value(bind) << relay.port()
                      << (parser.isSet(cert) ? "(TLS)" : "(plain HTTP — loopback only!)");
    qInfo().noquote() << "pairing code (one-time):" << relay.pairingCode();
    return app.exec();
}
