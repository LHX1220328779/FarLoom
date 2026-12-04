#pragma once

#include <QObject>
#include <QProcess>
#include <QTimer>
#include <QVector>

namespace FarLoom {
struct DiscoveredDevice {
    QString name;
    QString address;
};

// Discovery is a hint only. Pairing and authenticated inspection still decide
// whether a device can be saved or controlled.
class Discovery final : public QObject {
    Q_OBJECT
public:
    explicit Discovery(QObject *parent = nullptr);
    ~Discovery() override;
    bool busy() const { return m_busy; }
    void start(const QString &program = QStringLiteral("/usr/bin/avahi-browse"), int timeoutMs = 8000);
    void cancel();
    static QVector<DiscoveredDevice> parse(const QByteArray &output);

signals:
    void completed(const QVector<FarLoom::DiscoveredDevice> &devices, const QString &error);

private:
    void read();
    void finish(int code, QProcess::ExitStatus status);
    void complete(const QVector<DiscoveredDevice> &devices, const QString &error);
    QProcess m_process;
    QTimer m_timeout;
    QByteArray m_output;
    QString m_error;
    bool m_busy = false;
    bool m_cancelled = false;
};
}
