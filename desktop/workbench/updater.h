#pragma once
#include <QCryptographicHash>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSaveFile>
#include <QTimer>
#include <memory>

class DesktopUpdater final : public QObject {
    Q_OBJECT
public:
    explicit DesktopUpdater(QObject *parent = nullptr);
    ~DesktopUpdater() override;
    QJsonObject state() const;
    void startAutomaticChecks();
    void check();
    void download();
    void cancel();
    void install();
    bool installing() const { return m_phase == "installing"; }
signals:
    void changed();
private slots:
    void installError(uint code, const QString &details);
    void installFinished(uint exit, uint seconds);
private:
    void status(const QString &phase, const QString &message);
    void fail(const QString &message);
    void readDownload();
    void inspectPackage();
    QNetworkReply *get(const QUrl &url);
    QJsonObject m_release, m_candidate;
    QString m_phase = "idle", m_message, m_path, m_transaction;
    QNetworkAccessManager m_network;
    QTimer m_automaticCheck;
    QPointer<QNetworkReply> m_reply;
    QProcess m_inspect;
    std::unique_ptr<QSaveFile> m_file;
    QCryptographicHash m_hash{QCryptographicHash::Sha256};
    qint64 m_received = 0;
};
