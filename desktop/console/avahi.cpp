#include "avahi.h"
#include <QCoreApplication>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusMetaType>
#include <QHostInfo>
#include <QPointer>
#include <QTimer>
#include <QUuid>

namespace FarLoom {
namespace {
constexpr auto service = "org.freedesktop.Avahi";
constexpr auto groupInterface = "org.freedesktop.Avahi.EntryGroup";
constexpr int timeoutMs = 4000;
QDBusMessage call(const QString &path, const QString &interface, const QString &method) {
    return QDBusMessage::createMethodCall(service,path,interface,method);
}
void disconnectLater(const QString &name) {
    // Closing a Qt 6.2 connection from inside its pending-reply delivery can
    // invalidate DBus internals still on the stack. Release on the next turn.
    QTimer::singleShot(0,QCoreApplication::instance(),[name]{QDBusConnection::disconnectFromBus(name);});
}
void releaseGroup(const QDBusConnection &bus,const QString &path) {
    const auto name=bus.name();
    if(path.isEmpty()||!bus.isConnected()){disconnectLater(name);return;}
    auto *watcher=new QDBusPendingCallWatcher(bus.asyncCall(call(path,groupInterface,"Free"),timeoutMs));
    QObject::connect(watcher,&QDBusPendingCallWatcher::finished,watcher,[watcher,name] {
        disconnectLater(name);watcher->deleteLater();
    });
}
}

Advertisement::Advertisement(QObject *parent) : QObject(parent) { qDBusRegisterMetaType<QList<QByteArray>>(); }
Advertisement::Advertisement(const QString &address,QObject *parent) : Advertisement(parent) { m_address=address; }
Advertisement::~Advertisement() { stop(); }

void Advertisement::start(int ifindex) {
    if (m_starting || m_active) { emit error("本机设备公告已经启动。"); return; }
    if (ifindex <= 0) { emit error("设备公告需要明确的本机网络接口。"); return; }
    stop();
    const auto generation = ++m_generation;
    m_starting = true;
    m_connectionName = "farloom-advertisement-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_bus = std::make_unique<QDBusConnection>(m_address.isEmpty()
        ? QDBusConnection::connectToBus(QDBusConnection::SystemBus,m_connectionName)
        : QDBusConnection::connectToBus(m_address,m_connectionName));
    if (!m_bus->isConnected()) { fail("无法连接本机设备发现服务。"); return; }
    auto *serviceWatch = new QDBusServiceWatcher(service,*m_bus,
        QDBusServiceWatcher::WatchForUnregistration,this);
    connect(serviceWatch,&QDBusServiceWatcher::serviceUnregistered,this,[this,generation] {
        if (generation == m_generation) fail("本机设备发现服务已退出。");
    });
    m_creating=true;
    const auto bus=*m_bus;
    QPointer<Advertisement> owner(this);
    auto *watcher = new QDBusPendingCallWatcher(m_bus->asyncCall(
        call("/","org.freedesktop.Avahi.Server","EntryGroupNew"),timeoutMs));
    connect(watcher,&QDBusPendingCallWatcher::finished,watcher,[this,owner,bus,watcher,generation,ifindex] {
        QDBusPendingReply<QDBusObjectPath> result = *watcher; watcher->deleteLater();
        if (!owner || generation != m_generation) {
            releaseGroup(bus,result.isError()?QString():result.value().path());return;
        }
        m_creating=false;
        if (result.isError() || !result.value().path().startsWith("/Client")) {
            fail("无法创建本机设备公告。"); return;
        }
        m_group = result.value().path();
        m_bus->connect(service,m_group,groupInterface,"StateChanged",this,SLOT(groupState(int,QString)));
        QString hostname = QHostInfo::localHostName().left(48);
        hostname.remove(QChar('\n')); hostname.remove(QChar('\r'));
        auto add = call(m_group,groupInterface,"AddService");
        // AVAHI_PROTO_INET=0, explicit selected interface, no flags or TXT.
        add.setArguments({ifindex,0,uint(0),"远岚 · " + hostname,"_nvstream._tcp","","",
                          QVariant::fromValue(quint16(47989)),QVariant::fromValue(QList<QByteArray>{})});
        auto *adding = new QDBusPendingCallWatcher(m_bus->asyncCall(add,timeoutMs),this);
        connect(adding,&QDBusPendingCallWatcher::finished,this,[this,adding,generation] {
            QDBusPendingReply<> result = *adding; adding->deleteLater();
            if (generation != m_generation) return;
            if (result.isError()) { fail("无法在所选网络发布本机设备。"); return; }
            auto *commit = new QDBusPendingCallWatcher(m_bus->asyncCall(
                call(m_group,groupInterface,"Commit"),timeoutMs),this);
            connect(commit,&QDBusPendingCallWatcher::finished,this,[this,commit,generation] {
                QDBusPendingReply<> result = *commit; commit->deleteLater();
                if (generation != m_generation) return;
                if (result.isError()) { fail("无法完成本机设备公告。"); return; }
                m_committed = true;
                if (m_established) { m_starting = false; m_active = true; emit ready(); }
                else QTimer::singleShot(timeoutMs,this,[this,generation] {
                    if (generation == m_generation && !m_active) fail("本机设备公告确认超时。");
                });
            });
        });
    });
}

void Advertisement::groupState(int state,const QString &) {
    // Avahi collision/failure signals are untrusted display text.
    if (m_bus && (state == 3 || state == 4)) fail("本机设备公告发生冲突或发布失败。");
    else if (m_bus && state == 2) {
        m_established = true;
        if (m_committed && !m_active) { m_starting = false; m_active = true; emit ready(); }
    }
}

void Advertisement::fail(const QString &message) { stop(); emit error(message); }

void Advertisement::stop() {
    ++m_generation; m_starting = m_active = false;
    m_committed = m_established = false;
    for (auto *watcher : findChildren<QDBusServiceWatcher*>()) watcher->deleteLater();
    if (!m_bus) return;
    if (!m_group.isEmpty() && m_bus->isConnected()) {
        m_bus->disconnect(service,m_group,groupInterface,"StateChanged",this,SLOT(groupState(int,QString)));
        // Let Free finish asynchronously; closing our dedicated connection is
        // also the server-side ownership fallback if Free fails or times out.
        releaseGroup(*m_bus,m_group);
    } else if (!m_creating) disconnectLater(m_connectionName);
    m_creating=false;
    m_bus.reset(); m_connectionName.clear(); m_group.clear();
}
}
