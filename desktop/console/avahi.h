#pragma once
#include <QDBusConnection>
#include <QObject>
#include <memory>

namespace FarLoom {
// A dedicated bus connection owns the entry group, so even cancellation during
// creation or object destruction cannot leave a publication on the shared bus.
class Advertisement final : public QObject {
    Q_OBJECT
public:
    explicit Advertisement(QObject *parent = nullptr);
    explicit Advertisement(const QString &privateBusAddress, QObject *parent = nullptr);
    ~Advertisement() override;
    void start(int ifindex);
    void stop();
    bool busy() const { return m_starting; }
    bool active() const { return m_active; }
signals:
    void ready();
    void error(const QString &message);
private slots:
    void groupState(int state, const QString &detail);
private:
    void fail(const QString &message);
    QString m_address, m_connectionName, m_group;
    std::unique_ptr<QDBusConnection> m_bus;
    quint64 m_generation = 0;
    bool m_starting = false, m_active = false;
    bool m_committed = false, m_established = false;
    bool m_creating = false;
};
}
