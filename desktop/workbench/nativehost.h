#pragma once
#include "../console/hostmanager.h"

class WorkbenchHost final : public QObject {
    Q_OBJECT
public:
    WorkbenchHost();
    QJsonObject state() const;
    bool active() const { return manager.active(); }
    FarLoom::HostManager &engine() { return manager; }
    bool dispatch(const QString &action, const QJsonObject &packet);
    void requestExit();
signals:
    void changed();
    void safeToQuit();
private:
    void leavePage();
    FarLoom::HostManager manager;
    QTimer poll;
    QString page, detail;
    QJsonArray requests, clients;
    bool error = false, approving = false, confirmExit = false, exiting = false;
};
