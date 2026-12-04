#include "discovery.h"
#include <QCoreApplication>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace FarLoom;
class DiscoveryTests : public QObject {
    Q_OBJECT
private slots:
    void validHintsAndUntrustedNames() {
        const QByteArray input =
            "+;wlan;IPv4;unresolved;_nvstream._tcp;local\n"
            "=;wlan;IPv4;Desk\\059 Office;_nvstream._tcp;local;desk.local;192.168.4.2;47989;\n"
            "=;eth;IPv4;duplicate;_nvstream._tcp;local;desk.local;192.168.4.2;47989;\n"
            "=;eth;IPv4;\\232\\191\\156\\229\\178\\154;_nvstream._tcp;local;x;192.168.4.3;47989;\n"
            "=;eth;IPv4;wrong service;_other._tcp;local;x;192.168.4.4;47989;\n"
            "=;eth;IPv4;wrong port;_nvstream._tcp;local;x;192.168.4.5;47990;\n"
            "=;eth;IPv4;control\\010name;_nvstream._tcp;local;x;192.168.4.6;47989;\n"
            "=;eth;IPv4;bad\\999;_nvstream._tcp;local;x;192.168.4.7;47989;\n"
            "=;eth;IPv4;bad\\255;_nvstream._tcp;local;x;192.168.4.8;47989;\n"
            "=;eth;IPv4;local;_nvstream._tcp;local;x;127.0.0.1;47989;\n"
            "=;eth;IPv4;multicast;_nvstream._tcp;local;x;224.0.0.1;47989;\n";
        const auto rows = Discovery::parse(input);
        QCOMPARE(rows.size(),2);
        QCOMPARE(rows[0].name,QStringLiteral("Desk; Office"));
        QCOMPARE(rows[0].address,QStringLiteral("192.168.4.2"));
        QCOMPARE(rows[1].name,QStringLiteral("远岚"));
        QVERIFY(Discovery::parse(QByteArray(128*1024+1,'x')).isEmpty());
    }
    void actualProcessCompletesAndCanRestart() {
        Discovery discovery;
        int count = 0;
        connect(&discovery,&Discovery::completed,this,[&](const QVector<DiscoveredDevice> &rows,const QString &error) {
            QVERIFY(error.isEmpty()); QCOMPARE(rows.size(),1); ++count;
        });
        discovery.start(QCoreApplication::applicationFilePath());
        QTRY_COMPARE(count,1);
        QVERIFY(!discovery.busy());
        discovery.start(QCoreApplication::applicationFilePath());
        QTRY_COMPARE(count,2);
    }
    void cancellationAndDeadlineReapChild() {
        qputenv("FARLOOM_DISCOVERY_TEST_MODE","wait");
        Discovery discovery;
        int count = 0;
        QString lastError;
        connect(&discovery,&Discovery::completed,this,[&](const QVector<DiscoveredDevice> &rows,const QString &error) {
            QVERIFY(rows.isEmpty()); lastError = error; ++count;
        });
        discovery.start(QCoreApplication::applicationFilePath());
        discovery.cancel();
        QTRY_COMPARE(count,1);
        QVERIFY(lastError.isEmpty());
        discovery.start(QCoreApplication::applicationFilePath(),30);
        QTRY_COMPARE(count,2);
        QVERIFY(!lastError.isEmpty());
        QVERIFY(!discovery.busy());
        qunsetenv("FARLOOM_DISCOVERY_TEST_MODE");
    }
    void excessiveOutputAndFailedStart() {
        qputenv("FARLOOM_DISCOVERY_TEST_MODE","large");
        Discovery discovery;
        int count = 0;
        connect(&discovery,&Discovery::completed,this,[&](const QVector<DiscoveredDevice> &rows,const QString &error) {
            QVERIFY(rows.isEmpty()); QVERIFY(!error.isEmpty()); ++count;
        });
        discovery.start(QCoreApplication::applicationFilePath());
        QTRY_COMPARE(count,1);
        discovery.start("/not/a/discovery/program");
        QCOMPARE(count,2);
        qunsetenv("FARLOOM_DISCOVERY_TEST_MODE");
    }
};
int main(int argc,char **argv) {
    QCoreApplication application(argc,argv);
    if (argc == 3 && QByteArray(argv[1]) == "-rtplk") {
        const auto mode = qgetenv("FARLOOM_DISCOVERY_TEST_MODE");
        if (mode == "wait") return application.exec();
        QFile out;
        if (!out.open(stdout,QIODevice::WriteOnly)) return 2;
        const QByteArray bytes = mode == "large" ? QByteArray(200*1024,'x') :
            QByteArray("=;eth;IPv4;desk;_nvstream._tcp;local;host.local;192.168.9.4;47989;\n");
        out.write(bytes); out.flush(); return 0;
    }
    DiscoveryTests test;
    return QTest::qExec(&test,argc,argv);
}
#include "discovery-tests.moc"
