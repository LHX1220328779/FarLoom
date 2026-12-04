#pragma once
#include "hostapi.h"
#include "avahi.h"
#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QObject>
#include <QProcess>
#include <QTimer>
#include <functional>

namespace FarLoom {
struct HostInterface {
    int index;
    QString name, address;
};
struct HostOutput {
    QString name;
    bool primary;
};

class HostManager final : public QObject {
    Q_OBJECT
  public:
    HostManager(QString profile, QString runtime, QObject *parent = nullptr);
    ~HostManager() override;
    bool active() const { return m_lock >= 0; }
    bool ready() const { return m_ready; }
    bool busy() const { return m_preparing || m_api.busy() || m_stopping; }
    QString address() const { return m_address; }
    QString network() const { return m_network; }
    QJsonObject accountHost() const;
    void setAccountLeases(const QJsonArray &certificates, std::function<void(bool)> completed);
    void start(const QString &network = {});
    void stop();
    void refreshPairings();
    void refreshClients();
    void approve(const QString &id, const QString &pin, const QString &alias = {});
    void revoke(const QString &uuid);
    void setClientAccess(const QString &uuid, const QString &name, bool expectedEnabled, const QString &leaf);
    static QVector<HostOutput> parseOutputs(const QByteArray &raw);
    static HostInterface selectInterface(const QVector<HostInterface> &available, const QByteArray &routes);
    static QString configuredOutput(const QByteArray &config);
    static QJsonObject identity(const QString &profile);
    static QJsonArray parsePairings(const QJsonObject &record);
    static QJsonArray parseClients(const QJsonObject &record);
    static QJsonArray bindClientCertificates(QJsonArray rows, const QJsonObject &state);
    static QJsonObject clientBindingState(const QString &profile);
    static bool matchesClientAccess(const QJsonArray &rows, const QString &uuid, const QString &name, bool enabled, const QString &leaf);
    static bool validAlias(const QString &alias);

  signals:
    void changed();
    void notice(const QString &message, bool error);
    void pairings(const QJsonArray &rows);
    void clients(const QJsonArray &rows);
    void stopped();

  private:
    QJsonArray localClients(const QJsonObject &record) const;
    void command(const QString &program, const QStringList &arguments,
                 std::function<void(const QByteArray &)> callback);
    void prepareProfile(const QVector<HostOutput> &outputs);
    void launch(const QString &address);
    void probe();
    void startupProbed(HostApi::StartupStatus status);
    void becameReady();
    void query(const QString &method, const QString &path, const QJsonObject &body, const QString &token,
               bool authenticate, std::function<void(const QJsonObject &, const QString &)> callback);
    void fail(const QString &message);
    void release();
    bool adminReady() const;
    QString m_profile, m_runtime, m_address, m_network, m_bound, m_output, m_accountUuid;
    int m_lock = -1;
    int m_interface = 0;
    QProcess m_process, m_command;
    QTimer m_commandTimeout, m_probeTimer;
    QElapsedTimer m_startDeadline;
    QByteArray m_commandOutput;
    QJsonObject m_identity;
    QSslCertificate m_certificate;
    HostApi m_api;
    Advertisement m_advertisement;
    QFileSystemWatcher m_files;
    std::function<void(const QByteArray &)> m_commandCallback;
    std::function<void(const QJsonObject &, const QString &)> m_reply;
    bool m_preparing = false, m_stopping = false, m_ready = false, m_restart = false;
    bool m_explicitNetwork = false, m_passwordAttempted = false;
};
} // namespace FarLoom
