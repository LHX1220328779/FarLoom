#pragma once
#include <QHostAddress>
#include <QJsonObject>
#include <QObject>
#include <QSslCertificate>
#include <QSslSocket>
#include <QTimer>

namespace FarLoom {
// Only our local server is eligible; credentials are sent after exact TLS pin
// verification, through a socket whose source is explicitly loopback.
class HostApi final : public QObject {
    Q_OBJECT
public:
    enum class StartupStatus { Unavailable, Authorized, NeedsSetup };
    Q_ENUM(StartupStatus)
    explicit HostApi(QObject *parent = nullptr);
    void configure(const QHostAddress &address, const QSslCertificate &certificate,
                   const QString &username, const QString &password, quint16 port = 47990);
    bool busy() const { return m_busy; }
    void request(const QString &method, const QString &path, const QJsonObject &body = {},
                 const QString &token = {}, bool authenticate = true, int timeoutMs = 5000);
    void probeStartup();
    void cancel();
signals:
    void completed(const QJsonObject &result, const QString &error);
    void startupProbed(StartupStatus status);
private:
    void send(const QString &method, const QString &path, const QJsonObject &body,
              const QString &token, bool authenticate, int timeoutMs, bool startupProbe);
    void receive();
    void finish(const QJsonObject &result, const QString &error, bool needsSetup = false);
    QSslSocket m_socket;
    QTimer m_timeout;
    QHostAddress m_address;
    QSslCertificate m_certificate;
    QByteArray m_auth, m_request, m_buffer;
    quint16 m_port = 47990;
    qint64 m_length = -1;
    int m_headerEnd = -1;
    bool m_busy = false, m_verified = false;
    bool m_startupProbe = false, m_setupResponse = false;
};
}
