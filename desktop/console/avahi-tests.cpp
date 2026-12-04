#include "avahi.h"
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusVirtualObject>
#include <QProcess>
#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

using namespace FarLoom;
class FakeAvahi final : public QDBusVirtualObject {
public:
    QStringList calls;
    QList<QVariant> addArguments;
    QString owner;
    bool failAdd = false, collision = false, delayCreate = false, establish = true;
    QString introspect(const QString &) const override { return {}; }
    bool handleMessage(const QDBusMessage &message,const QDBusConnection &connection) override {
        calls << message.member();
        if (message.member()=="EntryGroupNew") {
            owner=message.service();
            auto reply=message.createReply(QVariant::fromValue(QDBusObjectPath("/Client1/EntryGroup1")));
            if(delayCreate) QTimer::singleShot(100,this,[connection,reply]{connection.send(reply);});
            else connection.send(reply);
        } else if(message.member()=="AddService") {
            addArguments=message.arguments();
            if(failAdd) connection.send(message.createErrorReply("org.freedesktop.Avahi.Failure","secret untrusted error"));
            else connection.send(message.createReply());
        } else if(message.member()=="Commit") {
            connection.send(message.createReply());
            if(establish) {
                auto state=QDBusMessage::createSignal("/Client1/EntryGroup1","org.freedesktop.Avahi.EntryGroup","StateChanged");
                state.setArguments({collision?3:2,QString("secret untrusted state")});connection.send(state);
            }
        } else if(message.member()=="Free") connection.send(message.createReply());
        else return false;
        return true;
    }
    void reset() {
        calls.clear();addArguments.clear();owner.clear();
        failAdd=collision=delayCreate=false;establish=true;
    }
};

class AdvertisementTests : public QObject {
    Q_OBJECT
    QProcess daemon;
    QString address;
    std::unique_ptr<QDBusConnection> bus;
    FakeAvahi fake;
private slots:
    void initTestCase() {
        daemon.start("/usr/bin/dbus-daemon",{"--session","--nofork","--print-address=1"});
        QVERIFY(daemon.waitForStarted());QVERIFY(daemon.waitForReadyRead());
        address=QString::fromUtf8(daemon.readLine()).trimmed();
        QVERIFY(address.startsWith("unix:"));
        bus=std::make_unique<QDBusConnection>(QDBusConnection::connectToBus(address,"avahi-test-server"));
        QVERIFY(bus->isConnected());
        QVERIFY(bus->registerService("org.freedesktop.Avahi"));
        QVERIFY(bus->registerVirtualObject("/",&fake,QDBusConnection::SubPath));
    }
    void init() { fake.reset(); }
    void onlySelectedInterfaceAndIPv4() {
        Advertisement publication(address);
        QSignalSpy ready(&publication,&Advertisement::ready),error(&publication,&Advertisement::error);
        publication.start(17);
        QTRY_COMPARE(ready.size(),1);QCOMPARE(error.size(),0);
        QVERIFY(publication.active());QVERIFY(!publication.busy());
        QCOMPARE(fake.calls,QStringList({"EntryGroupNew","AddService","Commit"}));
        QCOMPARE(fake.addArguments.size(),9);QCOMPARE(fake.addArguments[0].toInt(),17);
        QCOMPARE(fake.addArguments[1].toInt(),0);QCOMPARE(fake.addArguments[2].toUInt(),uint(0));
        QCOMPARE(fake.addArguments[4].toString(),QString("_nvstream._tcp"));
        QCOMPARE(fake.addArguments[5].toString(),QString());QCOMPARE(fake.addArguments[6].toString(),QString());
        QCOMPARE(fake.addArguments[7].value<quint16>(),quint16(47989));
        publication.stop();QTRY_VERIFY(fake.calls.contains("Free"));
        QTRY_VERIFY(!bus->interface()->isServiceRegistered(fake.owner));
        QVERIFY(!publication.active());
    }
    void refusesAllInterfaces() {
        Advertisement publication(address);
        QSignalSpy errors(&publication,&Advertisement::error);
        publication.start(-1);publication.start(0);
        QCOMPARE(errors.size(),2);QVERIFY(fake.calls.isEmpty());
    }
    void failureReleasesGroupAndSanitizesDetail() {
        fake.failAdd=true;
        Advertisement publication(address);QSignalSpy errors(&publication,&Advertisement::error);
        publication.start(2);QTRY_COMPARE(errors.size(),1);QTRY_VERIFY(fake.calls.contains("Free"));
        QVERIFY(!errors[0][0].toString().contains("secret"));QVERIFY(!publication.active());
        QTRY_VERIFY(!bus->interface()->isServiceRegistered(fake.owner));
    }
    void collisionNeverBecomesReady() {
        fake.collision=true;
        Advertisement publication(address);QSignalSpy ready(&publication,&Advertisement::ready),errors(&publication,&Advertisement::error);
        publication.start(2);QTRY_COMPARE(errors.size(),1);QCOMPARE(ready.size(),0);
        QTRY_VERIFY(fake.calls.contains("Free"));
    }
    void cancellationWhileCreatePendingClosesBusOwnership() {
        fake.delayCreate=true;
        Advertisement publication(address);QSignalSpy ready(&publication,&Advertisement::ready);
        publication.start(2);QTRY_VERIFY(fake.calls.contains("EntryGroupNew"));
        const auto owner=fake.owner;publication.stop();
        QTRY_VERIFY(!bus->interface()->isServiceRegistered(owner));
        QTest::qWait(150);QCOMPARE(ready.size(),0);QVERIFY(!fake.calls.contains("AddService"));
    }
    void destructionDuringCreationAndRestartRejectsLateReply() {
        fake.delayCreate=true;
        { Advertisement publication(address); publication.start(2);
          QTRY_VERIFY(fake.calls.contains("EntryGroupNew")); }
        QTRY_VERIFY(fake.calls.contains("Free"));QVERIFY(!fake.calls.contains("AddService"));
        QTRY_VERIFY(!bus->interface()->isServiceRegistered(fake.owner));
        fake.reset();fake.delayCreate=true;
        Advertisement publication(address);QSignalSpy ready(&publication,&Advertisement::ready);
        publication.start(2);QTRY_VERIFY(fake.calls.contains("EntryGroupNew"));
        publication.stop();fake.delayCreate=false;publication.start(3);
        QTRY_COMPARE(ready.size(),1);QCOMPARE(fake.addArguments[0].toInt(),3);
        QTest::qWait(150);QCOMPARE(ready.size(),1);QVERIFY(publication.active());
    }
    void destructionFreesAndServiceExitFails() {
        {
            Advertisement publication(address);QSignalSpy ready(&publication,&Advertisement::ready);
            publication.start(2);QTRY_COMPARE(ready.size(),1);
        }
        QTRY_VERIFY(fake.calls.contains("Free"));
        fake.reset();
        Advertisement publication(address);QSignalSpy ready(&publication,&Advertisement::ready),errors(&publication,&Advertisement::error);
        publication.start(3);QTRY_COMPARE(ready.size(),1);
        QVERIFY(bus->unregisterService("org.freedesktop.Avahi"));
        QTRY_COMPARE(errors.size(),1);QVERIFY(!publication.active());
        QVERIFY(bus->registerService("org.freedesktop.Avahi"));
    }
    void cleanupTestCase() {
        bus.reset();QDBusConnection::disconnectFromBus("avahi-test-server");
        daemon.terminate();if(!daemon.waitForFinished(2000)){daemon.kill();daemon.waitForFinished();}
    }
};
QTEST_GUILESS_MAIN(AdvertisementTests)
#include "avahi-tests.moc"
