#include "hostapi.h"
#include "model.h"
#include <QFile>
#include <QProcess>
#include <QSignalSpy>
#include <QSslKey>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QtTest>

using namespace FarLoom;
class Server final : public QTcpServer {
public:
    QSslCertificate certificate;
    QSslKey key;
    QByteArray requestBytes;
    QList<QHostAddress> sources;
    QByteArray response = "HTTP/1.1 200 OK\r\nContent-Length: 15\r\nConnection: close\r\n\r\n{\"status\":true}";
    bool silent = false;
protected:
    void incomingConnection(qintptr descriptor) override {
        auto *socket = new QSslSocket(this);
        QVERIFY(socket->setSocketDescriptor(descriptor));
        sources.append(socket->peerAddress());
        socket->setLocalCertificate(certificate); socket->setPrivateKey(key);
        socket->setPeerVerifyMode(QSslSocket::VerifyNone);
        QObject::connect(socket,&QIODevice::readyRead,socket,[this,socket] {
            requestBytes += socket->readAll();
            if (!silent && requestBytes.contains("\r\n\r\n")) {
                socket->write(response); socket->disconnectFromHost();
            }
        });
        QObject::connect(socket,&QAbstractSocket::disconnected,socket,&QObject::deleteLater);
        socket->startServerEncryption();
    }
};

class HostApiTests : public QObject {
    Q_OBJECT
    QTemporaryDir temporary;
    QSslCertificate certificate,other;
    QSslKey key;
    void start(Server &server,HostApi &api) {
        server.certificate = certificate; server.key = key;
        QVERIFY(server.listen(QHostAddress::LocalHost));
        api.configure(QHostAddress::LocalHost,certificate,"fixture-user","fixture-secret",server.serverPort());
    }
private slots:
    void initTestCase() {
        QVERIFY(temporary.isValid());
        for (int i = 0; i < 2; ++i) {
            const auto prefix = temporary.filePath(QString::number(i));
            QProcess command;
            command.start("/usr/bin/openssl",{"req","-x509","-newkey","rsa:2048","-nodes","-keyout",prefix+".key","-out",prefix+".pem","-days","1","-subj","/CN=Local fixture"});
            QVERIFY(command.waitForFinished(10000)); QCOMPARE(command.exitCode(),0);
            QFile cert(prefix+".pem"); QVERIFY(cert.open(QIODevice::ReadOnly));
            if (i == 0) {
                certificate = QSslCertificate(cert.readAll());
                QFile privateKey(prefix+".key"); QVERIFY(privateKey.open(QIODevice::ReadOnly));
                key = QSslKey(privateKey.readAll(),QSsl::Rsa,QSsl::Pem,QSsl::PrivateKey);
            } else other = QSslCertificate(cert.readAll());
        }
        QVERIFY(!certificate.isNull()); QVERIFY(!key.isNull()); QVERIFY(!other.isNull());
    }
    void verifiedLeafAndLoopbackBeforeCredentials() {
        Server server; HostApi api; start(server,api);
        QSignalSpy done(&api,&HostApi::completed);
        api.request("GET","/api/pin");
        QTRY_COMPARE(done.size(),1);
        QCOMPARE(done[0][1].toString(),QString());
        QVERIFY(done[0][0].toJsonObject()["status"].toBool());
        QCOMPARE(server.sources,QList<QHostAddress>{QHostAddress::LocalHost});
        QVERIFY(server.requestBytes.contains("Authorization: Basic "+QByteArray("fixture-user:fixture-secret").toBase64()));
    }
    void replacementLeafGetsNoRequest() {
        Server server; HostApi api; start(server,api);
        api.configure(QHostAddress::LocalHost,other,"fixture-user","fixture-secret",server.serverPort());
        QSignalSpy done(&api,&HostApi::completed);
        api.request("GET","/api/pin");
        QTRY_COMPARE(done.size(),1); QVERIFY(!done[0][1].toString().isEmpty());
        QVERIFY(server.requestBytes.isEmpty());
    }
    void startupProbeSurvivesDelayedListen() {
        Server server;
        server.certificate = certificate; server.key = key;
        QTcpServer reservation;
        QVERIFY(reservation.listen(QHostAddress::LocalHost));
        const auto port = reservation.serverPort();
        reservation.close();
        HostApi api;
        api.configure(QHostAddress::LocalHost,certificate,"fixture-user","fixture-secret",port);
        QSignalSpy probed(&api,&HostApi::startupProbed);
        QSignalSpy done(&api,&HostApi::completed);
        QVERIFY(probed.isValid());
        api.probeStartup();
        QTRY_COMPARE(probed.size(),1);
        QCOMPARE(probed.takeFirst().at(0).value<HostApi::StartupStatus>(),HostApi::StartupStatus::Unavailable);
        QVERIFY(server.requestBytes.isEmpty());

        QVERIFY(server.listen(QHostAddress::LocalHost,port));
        const auto authorized = server.response;
        server.response = "HTTP/1.1 307 Temporary Redirect\r\nLocation: /welcome\r\nContent-Length: 0\r\n\r\n";
        api.probeStartup();
        QTRY_COMPARE(probed.size(),1);
        QCOMPARE(probed.takeFirst().at(0).value<HostApi::StartupStatus>(),HostApi::StartupStatus::NeedsSetup);
        QCOMPARE(server.sources,QList<QHostAddress>{QHostAddress::LocalHost});
        QVERIFY(server.requestBytes.startsWith("GET /api/pin HTTP/1.1\r\n"));
        QVERIFY(!server.requestBytes.contains("GET /welcome"));

        api.request("GET","/api/pin");
        QTRY_COMPARE(done.size(),1);
        QVERIFY(!done[0][1].toString().isEmpty());
        QVERIFY(probed.isEmpty());

        server.response = authorized;
        api.probeStartup();
        QTRY_COMPARE(probed.size(),1);
        QCOMPARE(probed.takeFirst().at(0).value<HostApi::StartupStatus>(),HostApi::StartupStatus::Authorized);
    }
    void startupProbeRejectsUnverifiedSetupResponse() {
        const QByteArray welcome = "HTTP/1.1 307 Temporary Redirect\r\nLocation: /welcome\r\nContent-Length: 0\r\n\r\n";
        const QList<QByteArray> otherResponses{
            "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n",
            "HTTP/1.1 302 Found\r\nLocation: /welcome\r\nContent-Length: 0\r\n\r\n",
            "HTTP/1.1 307 Temporary Redirect\r\nContent-Length: 0\r\n\r\n",
            "HTTP/1.1 307 Temporary Redirect\r\nLocation: https://localhost/welcome\r\nContent-Length: 0\r\n\r\n",
            "HTTP/1.1 307 Temporary Redirect\r\nLocation: /welcome\r\nLocation: /welcome\r\nContent-Length: 0\r\n\r\n",
            "HTTP/1.1 307 Temporary Redirect\r\nLocation: /welcome\r\nContent-Length: 1\r\n\r\n",
            "HTTP/1.1 307 Temporary Redirect\r\nLocation: /welcome\r\nContent-Length: 0\r\n"};
        Server server;
        HostApi api;
        start(server,api);
        QSignalSpy probed(&api,&HostApi::startupProbed);
        for (const auto &response : otherResponses) {
            server.response = response;
            api.probeStartup();
            QTRY_COMPARE(probed.size(),1);
            QCOMPARE(probed.takeFirst().at(0).value<HostApi::StartupStatus>(),HostApi::StartupStatus::Unavailable);
        }
        server.response = welcome; server.requestBytes.clear();
        api.configure(QHostAddress::LocalHost,other,"fixture-user","fixture-secret",server.serverPort());
        api.probeStartup();
        QTRY_COMPARE(probed.size(),1);
        QCOMPARE(probed.takeFirst().at(0).value<HostApi::StartupStatus>(),HostApi::StartupStatus::Unavailable);
        QVERIFY(server.requestBytes.isEmpty());
    }
    void rejectsAmbiguousAndTruncatedResponses() {
        for (const auto &body : QList<QByteArray>{
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nContent-Length: 2\r\n\r\n{}",
            "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\n{}",
            "HTTP/1.1 200 OK\r\nContent-Length: 65537\r\n\r\n",
            "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n2\r\n{}\r\n0\r\n\r\n",
            "HTTP/1.1 200 OK\r\nContent-Length: 2\r\nTransfer-Encoding : chunked\r\n\r\n{}",
            QByteArray("HTTP/1.1 200 OK\r\nX-Padding: ") + QByteArray(16384,'x') + "\r\nContent-Length: 2\r\n\r\n{}",
            "HTTP/1.1 302 Found\r\nContent-Length: 2\r\nLocation: https://example.org\r\n\r\n{}",
            "HTTP/1.1 200 OK\r\nContent-Length: 13\r\n\r\n{\"a\":1,\"a\":2}"}) {
            Server server; HostApi api; start(server,api); server.response = body;
            QSignalSpy done(&api,&HostApi::completed); api.request("GET","/api/pin");
            QTRY_COMPARE(done.size(),1); QVERIFY(!done[0][1].toString().isEmpty());
        }
    }
    void cancellationDeadlineAndSetupAuth() {
        Server server; HostApi api; start(server,api); server.silent = true;
        QSignalSpy done(&api,&HostApi::completed);
        api.request("GET","/api/pin",{}, {}, true,30);
        QTRY_COMPARE(done.size(),1); QVERIFY(!done[0][1].toString().isEmpty());
        api.request("GET","/api/pin"); api.cancel(); QCOMPARE(done.size(),2);
        QVERIFY(!api.busy());
        server.silent = false; server.requestBytes.clear();
        api.request("POST","/api/password",{{"newUsername","fixture"}}, {}, false);
        QTRY_COMPARE(done.size(),3); QVERIFY(done[2][1].toString().isEmpty());
        QVERIFY(!server.requestBytes.contains("Authorization:"));
    }
    void refusesExternalTargetsAndHeaderInjection() {
        HostApi api;
        QVERIFY_EXCEPTION_THROWN(api.configure(QHostAddress("203.0.113.10"),certificate,"user","secret"),Error);
        api.configure(QHostAddress::LocalHost,certificate,"user","secret");
        QVERIFY_EXCEPTION_THROWN(api.request("POST","/api/pin",{},"x\r\nInjected: yes"),Error);
        QVERIFY_EXCEPTION_THROWN(api.request("GET","/api/clients/list",{}, {}, false),Error);
        QVERIFY_EXCEPTION_THROWN(api.request("POST","/api/apps/close",{},"token"),Error);
    }
};
QTEST_GUILESS_MAIN(HostApiTests)
#include "hostapi-tests.moc"
