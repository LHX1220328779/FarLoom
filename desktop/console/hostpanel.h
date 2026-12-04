#pragma once
#include "hostmanager.h"
#include <QComboBox>
#include <QDialog>
#include <QLabel>
#include <QPushButton>
#include <QPointer>

namespace FarLoom {
void styleConsoleSurface(QWidget *surface);

class HostPanel final : public QDialog {
    Q_OBJECT
  public:
    HostPanel(QString profile, QString runtime, QWidget *parent = nullptr);
    ~HostPanel() override;
    bool serviceActive() const { return m_manager.active(); }
    void prepareAutomatically();
    void stopForExit();

  signals:
    void statusChanged(const QString &message, bool error);
    void revokeRequested(const QString &uuid);
    void accessRequested(const QString &uuid, const QString &name, bool expectedEnabled, const QString &leaf);

  private:
    void startPreparation(const QString &network);
    void reportStatus(const QString &message, bool error);
    void updateControls();
    void askStop();
    void waitForPairing();
    void pairingDialog(const QJsonArray &rows);
    void clientsDialog(const QJsonArray &rows);
    HostManager m_manager;
    QLabel *m_status, *m_address;
    QComboBox *m_network;
    QPushButton *m_start, *m_stop, *m_pair, *m_clients, *m_copyAddress;
    QPointer<QDialog> m_child;
    QPointer<QDialog> m_waiting;
    bool m_failed = false;
};
} // namespace FarLoom
