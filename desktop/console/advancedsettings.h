#pragma once
#include "model.h"
#include <QDialog>
#include <QMap>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

namespace FarLoom {
// Local settings draft. Only accept() commits through the existing store's
// locked expected-record comparison; cancellation never changes preferences.
class AdvancedSettingsDialog final : public QDialog {
    Q_OBJECT
public:
    AdvancedSettingsDialog(const DeviceStore &store, const Device &device, QWidget *parent = nullptr);
public slots:
    void setBusy(bool busy);
    void accept() override;
private:
    DeviceStore m_store;
    Device m_device;
    QMap<QString,QComboBox*> m_choices;
    QMap<QString,QCheckBox*> m_toggles;
    QLabel *m_status;
    QPushButton *m_apply;
    bool m_busy = false;
};
}
