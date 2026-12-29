// Scenario tests for the ephemeral LAN sync relay (issue #35, phase 2).
// Counterpart of the prototype's 12/12 scenario run: purge only after every
// device has acked, ops table empty after a complete sync, duplicate pushes
// recognised at op_id, blocking device plus immediate release on removal, lag
// per device, cursor_below_floor, token duty, id-range permanence, protocol
// handshake and TLS with a throwaway certificate.
#include "../src/syncserver/relayserver.h"

#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QUuid>
#include <QtTest>
#include <algorithm>

namespace {

struct Reply
{
    int status = 0;
    QJsonObject json;
};

} // namespace

class SyncServerTests : public QObject
{
    Q_OBJECT

public slots:

private:
    QNetworkAccessManager http;
    QTemporaryDir tlsDir;
    QString tlsCert, tlsKey;
    QSslCertificate tlsCertificate;

    // One request against the relay; always waits for the response. With an
    // ssl configuration the scheme switches to https (TLS scenarios).
    Reply call(quint16 port, const QByteArray &method, const QString &path,
               const QJsonObject &body = {}, const QString &token = {},
               const QByteArray &protocolHeader = {}, const QSslConfiguration *ssl = nullptr)
    {
        const QString scheme = ssl ? "https" : "http";
        QNetworkRequest request{QUrl(QStringLiteral("%1://127.0.0.1:%2%3").arg(scheme).arg(port).arg(path))};
        request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
        if (ssl)
            request.setSslConfiguration(*ssl);
        if (!token.isEmpty())
            request.setRawHeader("Authorization", QByteArray("Bearer ") + token.toUtf8());
        if (!protocolHeader.isEmpty())
            request.setRawHeader("X-Aion-Sync-Protocol", protocolHeader);
        QNetworkReply *reply = http.sendCustomRequest(request, method,
                                                      body.isEmpty() ? QByteArray()
                                                                     : QJsonDocument(body).toJson(QJsonDocument::Compact));
        QSignalSpy done(reply, &QNetworkReply::finished);
        const bool finished = reply->isFinished() || done.wait(5000);
        if (!finished) {
            reply->abort();
            delete reply;
            return {};
        }
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        delete reply;
        return {status, doc.isObject() ? doc.object() : QJsonObject{}};
    }

    // Pairs a device with the server's current one-time code.
    Reply pairDevice(RelayServer &relay, const QString &name)
    {
        return call(relay.port(), "POST", "/pair", {{"name", name}, {"code", relay.pairingCode()}});
    }

    // Reads the raw ops table through a second connection — the tests must see
    // what the server actually stores, not only what it reports.
    static qint64 storedOps(const QString &dataDir)
    {
        const auto name = QUuid::createUuid().toString();
        qint64 count = -1;
        {
            auto db = QSqlDatabase::addDatabase("QSQLITE", name);
            db.setDatabaseName(dataDir + "/relay.db");
            db.setConnectOptions("QSQLITE_BUSY_TIMEOUT=5000");
            if (db.open()) {
                QSqlQuery q(db);
                if (q.exec("SELECT COUNT(*) FROM ops") && q.next())
                    count = q.value(0).toLongLong();
            }
        }
        QSqlDatabase::removeDatabase(name);
        return count;
    }

    static QJsonObject makeOp(const QString &opId, const QString &tbl, const QString &rowId)
    {
        return {{"op_id", opId}, {"tbl", tbl}, {"row_id", rowId},
                {"payload", {{"title", QStringLiteral("task %1").arg(rowId)}}}};
    }

private slots:
    void initTestCase()
    {
        // Throwaway self-signed certificate for the TLS scenario — generated
        // fresh per run, never committed (public repo!).
        QVERIFY(tlsDir.isValid());
        if (!QSslSocket::supportsSsl()) {
            qWarning() << "no TLS backend available — TLS scenario will be skipped";
            return;
        }
        QProcess gen;
        // Strip the Qt sysroot from the child environment: its library paths
        // shadow the system OpenSSL and crash the openssl CLI.
        auto env = QProcessEnvironment::systemEnvironment();
        env.remove("LD_LIBRARY_PATH");
        env.remove("LIBRARY_PATH");
        gen.setProcessEnvironment(env);
        // SAN IP:127.0.0.1 so the TLS peer-name check passes for loopback tests.
        gen.start("openssl", {"req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:P-256",
                              "-addext", "subjectAltName=IP:127.0.0.1",
                              "-nodes", "-days", "1", "-subj", "/CN=aion-test",
                              "-keyout", tlsDir.filePath("key.pem"), "-out", tlsDir.filePath("cert.pem")});
        QVERIFY2(gen.waitForFinished(15000), qPrintable(gen.errorString()));
        QVERIFY2(gen.exitStatus() == QProcess::NormalExit && gen.exitCode() == 0,
                 qPrintable(QStringLiteral("exit=%1 err=%2").arg(gen.exitCode())
                                .arg(QString::fromUtf8(gen.readAllStandardError()).simplified())));
        tlsCert = tlsDir.filePath("cert.pem");
        tlsKey = tlsDir.filePath("key.pem");
        QFile f(tlsCert);
        QVERIFY(f.open(QIODevice::ReadOnly));
        tlsCertificate = QSslCertificate::fromDevice(&f, QSsl::Pem).value(0);
        QVERIFY(!tlsCertificate.isNull());
    }

    void pairIssuesTokenAndPermanentIdRange()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));

        // Wrong code is refused, the device gets nothing.
        const auto wrong = call(relay.port(), "POST", "/pair", {{"name", "laptop"}, {"code", "000000"}});
        QCOMPARE(wrong.status, 403);

        const QString firstCode = relay.pairingCode();
        const auto first = pairDevice(relay, "desktop");
        QCOMPARE(first.status, 200);
        QVERIFY(!first.json.value("token").toString().isEmpty());
        // Id ranges step by 2^40 and the first device gets range 1.
        QCOMPARE(first.json.value("id_base").toDouble(), double(1LL << 40));

        // The code is one-time: it rotated after the successful pairing.
        QVERIFY(relay.pairingCode() != firstCode);
        const auto reuse = call(relay.port(), "POST", "/pair", {{"name", "ghost"}, {"code", firstCode}});
        QCOMPARE(reuse.status, 403);

        // A removed device never gets its old range back: the counter only moves forward.
        const auto second = pairDevice(relay, "laptop");
        QCOMPARE(second.json.value("id_base").toDouble(), double(2LL << 40));
        const auto remove = call(relay.port(), "POST", "/devices/remove",
                                 {{"id", first.json.value("device_id").toString()}},
                                 second.json.value("token").toString());
        QCOMPARE(remove.status, 200);
        const auto third = pairDevice(relay, "laptop-again");
        QCOMPARE(third.json.value("id_base").toDouble(), double(3LL << 40));
    }

    void allEndpointsRequireToken()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));

        // Unauthenticated probes of every endpoint after pairing.
        QCOMPARE(call(relay.port(), "GET", "/status").status, 401);
        QCOMPARE(call(relay.port(), "GET", "/pull?since=0").status, 401);
        QCOMPARE(call(relay.port(), "POST", "/ack", {{"cursor", 1}}).status, 401);
        QCOMPARE(call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "1")}}}).status, 401);
        QCOMPARE(call(relay.port(), "POST", "/running", {{"task", 7}}).status, 401);
        QCOMPARE(call(relay.port(), "POST", "/devices/remove", {{"id", "x"}}).status, 401);

        const auto dev = pairDevice(relay, "desktop");
        const QString token = dev.json.value("token").toString();
        // A wrong token is just as unauthorised as none.
        QCOMPARE(call(relay.port(), "GET", "/status", {}, "deadbeef").status, 401);
        // The real token works.
        QCOMPARE(call(relay.port(), "GET", "/status", {}, token).status, 200);
    }

    void pushPullAckEmptiesTheBuffer()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop");
        const auto b = pairDevice(relay, "laptop");
        const QString ta = a.json.value("token").toString();
        const QString tb = b.json.value("token").toString();

        // A pushes two ops; the push itself is an implicit ack for the sender.
        const QJsonArray ops{makeOp("a:1", "tasks", "1"), makeOp("a:2", "goals", "7")};
        const auto pushed = call(relay.port(), "POST", "/push", {{"ops", ops}}, ta);
        QCOMPARE(pushed.status, 200);
        QCOMPARE(pushed.json.value("applied").toArray().size(), 2);
        QCOMPARE(pushed.json.value("head").toDouble(), 2.0);

        // B pulls: repeatable at-least-once — pulling twice yields the same feed.
        const auto first = call(relay.port(), "GET", "/pull?since=0", {}, tb);
        const auto again = call(relay.port(), "GET", "/pull?since=0", {}, tb);
        QCOMPARE(first.json.value("ops").toArray().size(), 2);
        QCOMPARE(again.json.value("ops").toArray().size(), 2);
        QCOMPARE(first.json.value("ops").toArray()[0].toObject().value("seq").toDouble(), 1.0);

        // B acks → every registered device has seen everything → the buffer is purged.
        const auto ackB = call(relay.port(), "POST", "/ack", {{"cursor", 2}}, tb);
        QCOMPARE(ackB.status, 200);
        QCOMPARE(storedOps(dir.path()), 0LL);

        // A full sync is reported complete with nothing pending.
        const auto status = call(relay.port(), "GET", "/status", {}, ta);
        QVERIFY(status.json.value("complete").toBool());
        QCOMPARE(status.json.value("oldest_pending_age_ms").toDouble(), 0.0);
    }

    void purgeWaitsForEveryDevice()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop").json.value("token").toString();
        const auto b = pairDevice(relay, "laptop").json.value("token").toString();
        const auto c = pairDevice(relay, "tablet").json.value("token").toString();

        QCOMPARE(call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "1")}}}, a).status, 200);

        // B has caught up, C never pulled — the op must stay on the server.
        call(relay.port(), "POST", "/ack", {{"cursor", 1}}, b);
        QCOMPARE(storedOps(dir.path()), 1LL);
        QVERIFY(!call(relay.port(), "GET", "/status", {}, a).json.value("complete").toBool());

        // Once C pulls and acks, the buffer drains.
        call(relay.port(), "GET", "/pull?since=0", {}, c);
        call(relay.port(), "POST", "/ack", {{"cursor", 1}}, c);
        QCOMPARE(storedOps(dir.path()), 0LL);
        QVERIFY(call(relay.port(), "GET", "/status", {}, a).json.value("complete").toBool());
    }

    void blockingDeviceReleasedByRemoval()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop").json.value("token").toString();
        const auto b = pairDevice(relay, "laptop").json.value("token").toString();
        const auto offline = pairDevice(relay, "phone");

        call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "1")}}}, a);
        call(relay.port(), "POST", "/ack", {{"cursor", 1}}, b);
        // The offline device holds the buffer — and is never removed automatically.
        QCOMPARE(storedOps(dir.path()), 1LL);
        const auto before = call(relay.port(), "GET", "/status", {}, a).json;
        QVERIFY(!before.value("complete").toBool());
        QCOMPARE(before.value("devices").toArray().size(), 3);

        // Explicit removal releases the purge bound immediately.
        QCOMPARE(call(relay.port(), "POST", "/devices/remove",
                       {{"id", offline.json.value("device_id").toString()}}, a).status, 200);
        QCOMPARE(storedOps(dir.path()), 0LL);
        QVERIFY(call(relay.port(), "GET", "/status", {}, a).json.value("complete").toBool());

        // The removed device's token is dead.
        QCOMPARE(call(relay.port(), "GET", "/status", {}, offline.json.value("token").toString()).status, 401);
    }

    void removalLeavingOneDeviceKeepsTheLog()
    {
        // Issue #65 (doc precision): explicit removal releases the purge bound
        // only while at least two devices remain. Removing one of exactly two
        // leaves a lone device — single-device retention (issue #60) keeps the
        // log for whichever device joins next, so nothing is purged.
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const QString a = pairDevice(relay, "desktop").json.value("token").toString();
        const auto b = pairDevice(relay, "laptop");

        call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "1")}}}, a);
        // B never pulls or acks — it holds the buffer.
        QCOMPARE(storedOps(dir.path()), 1LL);

        // Removing B leaves exactly one device: retention keeps the log intact.
        QCOMPARE(call(relay.port(), "POST", "/devices/remove",
                       {{"id", b.json.value("device_id").toString()}}, a).status, 200);
        QCOMPARE(storedOps(dir.path()), 1LL);

        // That is the point of retention: a late joiner rebuilds from ops pushed
        // before it existed, and once it has caught up the buffer drains again.
        const QString c = pairDevice(relay, "phone").json.value("token").toString();
        QCOMPARE(call(relay.port(), "GET", "/pull?since=0", {}, c).json.value("ops").toArray().size(), 1);
        call(relay.port(), "POST", "/ack", {{"cursor", 1}}, c);
        QCOMPARE(storedOps(dir.path()), 0LL);
    }

    void lagPerDeviceAndPendingAge()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop").json.value("token").toString();
        const auto b = pairDevice(relay, "laptop").json.value("token").toString();

        call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "1"),
                                                                makeOp("a:2", "tasks", "2")}}}, a);
        // B caught up to seq 1 only.
        call(relay.port(), "POST", "/ack", {{"cursor", 1}}, b);

        const auto status = relay.statusJson();
        QCOMPARE(status.value("head").toDouble(), 2.0);
        QList<qint64> behind;
        for (const auto &entry : status.value("devices").toArray())
            behind.append(entry.toObject().value("behind").toInteger());
        QCOMPARE(behind.size(), 2);
        // The sender acked itself at push time: zero lag. The other is one behind.
        QVERIFY(std::find(behind.begin(), behind.end(), 0) != behind.end());
        QVERIFY(std::find(behind.begin(), behind.end(), 1) != behind.end());
        QVERIFY(status.value("oldest_pending_age_ms").toDouble() >= 0.0);
    }

    void runningSessionsUseTheInfoChannel()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop").json.value("token").toString();
        const auto b = pairDevice(relay, "laptop").json.value("token").toString();

        // Desktop reports a running session; the info must land in the registry.
        QCOMPARE(call(relay.port(), "POST", "/running", {{"task", 7}, {"since", 1234}}, a).status, 200);
        const auto status = relay.statusJson();
        QJsonObject desktopRow, laptopRow;
        for (const auto &entry : status.value("devices").toArray()) {
            const auto row = entry.toObject();
            if (row.value("name").toString() == "desktop")
                desktopRow = row;
            else
                laptopRow = row;
        }
        QCOMPARE(desktopRow.value("running_task").toDouble(), 7.0);
        QCOMPARE(desktopRow.value("running_since_ms").toDouble(), 1234.0);
        QVERIFY(!laptopRow.contains("running_task"));

        // The info channel never becomes an op: nothing to sync, nothing to purge.
        QCOMPARE(storedOps(dir.path()), 0LL);
        QCOMPARE(status.value("head").toDouble(), 0.0);
        QCOMPARE(call(relay.port(), "GET", "/pull?since=0", {}, b).json.value("ops").toArray().size(), 0);

        // Stopping the session clears it again.
        QCOMPARE(call(relay.port(), "POST", "/running", {{"task", QJsonValue::Null}}, a).status, 200);
        for (const auto &entry : relay.statusJson().value("devices").toArray()) {
            const auto row = entry.toObject();
            if (row.value("name").toString() == "desktop")
                QVERIFY2(!row.contains("running_task"), "cleared running session must disappear");
        }
    }

    void duplicatePushRecognisedAtOpId()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop").json.value("token").toString();
        // A second device holds the buffer: with only the sender itself, its
        // implicit ack would purge the op right away (correct per model).
        pairDevice(relay, "laptop");

        const QJsonArray one{makeOp("a:dup", "tasks", "42")};
        QCOMPARE(call(relay.port(), "POST", "/push", {{"ops", one}}, a).json.value("applied").toArray().size(), 1);
        // A resend after a lost response is recognised by op_id — not stored twice.
        const auto twice = call(relay.port(), "POST", "/push", {{"ops", one}}, a);
        QCOMPARE(twice.json.value("duplicates").toArray().size(), 1);
        QCOMPARE(twice.json.value("applied").toArray().size(), 0);
        QCOMPARE(storedOps(dir.path()), 1LL);
        QCOMPARE(call(relay.port(), "GET", "/pull?since=0", {}, a).json.value("ops").toArray().size(), 1);
    }

    void interleavedPushesNeverSkipUndeliveredOps()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop").json.value("token").toString();
        const auto b = pairDevice(relay, "laptop").json.value("token").toString();

        // B pushes while caught up — its implicit ack may raise its cursor.
        call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("b:1", "tasks", "1")}}}, b);
        // A never pulled, then pushes too: an unconditional implicit ack would
        // jump A's cursor past seq 1 and let the purge drop B's op undelivered.
        const auto pushA = call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "2")}}}, a);
        QCOMPARE(storedOps(dir.path()), 2LL);
        // A's ack was skipped — both ops are still there for it to pull.
        QVERIFY(pushA.json.value("cursor").toDouble() < pushA.json.value("head").toDouble());
        const auto pulled = call(relay.port(), "GET", "/pull?since=0", {}, a).json.value("ops").toArray();
        QCOMPARE(pulled.size(), 2);
    }

    void cursorBelowFloorIsAnExplicitError()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto a = pairDevice(relay, "desktop").json.value("token").toString();
        const auto b = pairDevice(relay, "laptop").json.value("token").toString();

        call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "1")}}}, a);
        call(relay.port(), "POST", "/ack", {{"cursor", 1}}, b);
        QCOMPARE(storedOps(dir.path()), 0LL); // the purge floor is now 1

        // A device restored from an old snapshot asks for the purged range:
        // explicit error, never a silent partial answer.
        const auto stale = call(relay.port(), "GET", "/pull?since=0", {}, b);
        QCOMPARE(stale.status, 409);
        QCOMPARE(stale.json.value("error").toString(), QStringLiteral("cursor_below_floor"));

        // Its current cursor still pulls fine (empty until head moves).
        const auto ok = call(relay.port(), "GET", "/pull?since=1", {}, b);
        QCOMPARE(ok.status, 200);
        QCOMPARE(ok.json.value("ops").toArray().size(), 0);
    }

    void protocolHandshakeBlocksMismatch()
    {
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
        const auto token = pairDevice(relay, "desktop").json.value("token").toString();

        // A client announcing another protocol version is refused with a clear message.
        const auto mismatch = call(relay.port(), "GET", "/status", {}, token, QByteArray("99"));
        QCOMPARE(mismatch.status, 426);
        QCOMPARE(mismatch.json.value("error").toString(), QStringLiteral("protocol_mismatch"));
        // The matching version passes.
        QCOMPARE(call(relay.port(), "GET", "/status", {}, token, QByteArray("1")).status, 200);
    }

    void stateSurvivesRestart()
    {
        QTemporaryDir dir;
        QString token;
        {
            RelayServer relay;
            QVERIFY(relay.start(dir.path(), "127.0.0.1", 0));
            const auto dev = pairDevice(relay, "desktop");
            token = dev.json.value("token").toString();
            call(relay.port(), "POST", "/push", {{"ops", QJsonArray{makeOp("a:1", "tasks", "1")}}}, token);
        }
        // Same data dir, fresh instance: registry and head are intact.
        RelayServer reopened;
        QVERIFY(reopened.start(dir.path(), "127.0.0.1", 0));
        QCOMPARE(reopened.head(), 1LL);
        const auto status = call(reopened.port(), "GET", "/status", {}, token);
        QCOMPARE(status.status, 200);
        QCOMPARE(status.json.value("devices").toArray().size(), 1);
        // Id ranges keep counting forward across restarts.
        const auto next = pairDevice(reopened, "laptop");
        QCOMPARE(next.json.value("id_base").toDouble(), double(2LL << 40));
    }

    void tlsRoundTripWithThrowawayCertificate()
    {
        if (tlsCertificate.isNull())
            QSKIP("no TLS backend or openssl available");
        QTemporaryDir dir;
        RelayServer relay;
        QVERIFY(relay.start(dir.path(), "127.0.0.1", 0, tlsCert, tlsKey));

        QSslConfiguration pinned = QSslConfiguration::defaultConfiguration();
        pinned.addCaCertificate(tlsCertificate);

        // With the certificate trusted (as it is after pinning at pairing),
        // the full flow works over TLS.
        const auto paired = call(relay.port(), "POST", "/pair", {{"name", "desktop"}, {"code", relay.pairingCode()}},
                                 {}, {}, &pinned);
        QCOMPARE(paired.status, 200);
        const QString token = paired.json.value("token").toString();
        QCOMPARE(call(relay.port(), "GET", "/status", {}, token, {}, &pinned).status, 200);

        // Without the pinned certificate the handshake fails — an
        // unauthenticated device can neither read nor write.
        QNetworkReply *unpinned = http.get(QNetworkRequest{QUrl(QStringLiteral("https://127.0.0.1:%1/status").arg(relay.port()))});
        QSignalSpy spyUnpinned(unpinned, &QNetworkReply::finished);
        QVERIFY(spyUnpinned.wait(5000));
        // Qt reports an untrusted self-signed certificate either as handshake
        // failure or as authentication required — what matters: no data access.
        QVERIFY2(unpinned->error() != QNetworkReply::NoError, "unpinned client must not get through");
        delete unpinned;

        // Plain HTTP against the TLS socket produces no JSON answer either.
        const auto plain = call(relay.port(), "GET", "/status");
        QVERIFY2(plain.status != 200 && plain.json.isEmpty(),
                 "plain HTTP must not receive a JSON answer from the TLS relay");
    }
};

QTEST_GUILESS_MAIN(SyncServerTests)
#include "syncserver.moc"
