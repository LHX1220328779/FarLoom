#pragma once
#include "../console/hostmanager.h"
#include "../studio/studiosession.h"
#include <QNetworkAccessManager>
#include <QTemporaryDir>
#include <QUrl>
#include <functional>
#include <memory>

class DesktopAccount final : public QObject {
    Q_OBJECT
public:
    DesktopAccount(FarLoom::HostManager &host, StudioSession &session, bool demo);
    QJsonObject state() const;
    bool dispatch(const QString &action, const QJsonObject &packet);
signals:
    void changed();
private:
    using Result = std::function<void(int,const QJsonObject &)>;
    void post(const QString &route, const QJsonObject &body, Result done);
    void registerDevice(std::function<void(const QString &)> done);
    bool connectDevice(const QJsonObject &packet);
    bool requestGrant(const QJsonValue &password);
    void tick();
    void presence();
    void pollGrant();
    void endGrant();
    void clearCode();
    void clearLogin();
    void resetAccount();
    bool save();
    bool prepareKey();
    bool startViewer(const QJsonObject &remote);
    FarLoom::HostManager &host;
    StudioSession &session;
    QNetworkAccessManager net;
    QTimer timer;
    QUrl origin;
    QString path, id, credential, token, poll, qr, grant, code, codeGeneration, error, target;
    QByteArray ca, pem;
    QJsonArray devices, applied;
    QJsonObject profiles, assistanceQuality, connectionQuality;
    QString completed;
    int revision = 0;
    std::unique_ptr<QTemporaryDir> profile;
    qint64 codeUntil = 0, loginUntil = 0, grantUntil = 0, nextPresence = 0;
    int generation = 0, connection = 0, scan = 0;
    bool signing = false, watching = false, grantPoll = false, pulse = false,
        applying = false, access = true, permanent = false, busyAction = false, hosted = false, fresh = false;
    bool connectionWithCode = false;
};
