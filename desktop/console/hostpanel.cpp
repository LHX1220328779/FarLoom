#include "hostpanel.h"
#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHash>
#include <QLineEdit>
#include <QMessageBox>
#include <QRegularExpressionValidator>
#include <QSet>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

namespace FarLoom {
namespace {
QComboBox *deviceChoices(const QJsonArray &rows, const QString &nameField, const QString &idField) {
    auto *choices = new QComboBox;
    QHash<QString, int> names;
    QHash<QString, QHash<QString, int>> endings;
    QSet<QString> labels;
    bool collision = false;
    for (const auto &entry : rows) {
        const auto row = entry.toObject();
        const auto key = row[nameField].toString().toCaseFolded();
        ++names[key];
        ++endings[key][row[idField].toString().right(8).toLower()];
    }
    for (const auto &entry : rows) {
        const auto row = entry.toObject();
        const auto name = row[nameField].toString();
        const auto key = name.toCaseFolded();
        const auto id = row[idField].toString();
        const auto ending = id.right(8).toLower();
        const auto tag = endings[key].value(ending) == 1 ? ending : id;
        const auto label = names.value(key) == 1 ? name : tag + " · " + name;
        collision |= labels.contains(label.toCaseFolded());
        labels.insert(label.toCaseFolded());
        choices->addItem(label, id);
        const auto index = choices->count() - 1;
        choices->setItemData(index, id, Qt::ToolTipRole);
        choices->setItemData(index, id, Qt::AccessibleDescriptionRole);
    }
    if (collision)
        for (int index = 0; index < choices->count(); ++index)
            choices->setItemText(index, choices->itemData(index).toString() + " · " + rows.at(index).toObject()[nameField].toString());
    if (choices->count() > 1) {
        choices->setPlaceholderText("选择设备…");
        choices->setCurrentIndex(-1);
    }
    return choices;
}
} // namespace
void styleConsoleSurface(QWidget *surface) {
    auto colors = surface->palette();
    colors.setColor(QPalette::HighlightedText, Qt::white);
    colors.setColor(QPalette::BrightText, QColor(colors.color(QPalette::Window).lightness() < 128 ? "#ff969d" : "#b32832"));
    surface->setPalette(colors);
    surface->setStyleSheet(QStringLiteral(R"(
        QPushButton {
            padding: 9px 18px; border: 2px solid transparent; border-radius: 17px;
            background: palette(base); color: palette(text);
        }
        QPushButton:hover { border-color: palette(mid); }
        QPushButton:pressed { background: palette(alternate-base); }
        QPushButton:focus { border-color: palette(highlight); }
        QPushButton[primary="true"] { background: palette(highlight); color: palette(highlighted-text); font-weight: 600; }
        QPushButton[primary="true"]:focus { border-color: palette(text); }
        QPushButton[primary="true"]:pressed { background: palette(text); color: palette(base); }
        QPushButton[destructive="true"] { color: palette(bright-text); }
        QPushButton:disabled, QPushButton[primary="true"]:disabled {
            background: transparent; color: palette(mid); border-color: transparent;
        }
        QComboBox, QLineEdit { min-height: 1.5em; padding: 7px 10px; border: 1px solid palette(midlight);
                              border-radius: 10px; background: palette(base); color: palette(text); }
        QComboBox:focus, QLineEdit:focus { border-color: palette(highlight); }
        QComboBox:disabled, QLineEdit:disabled { color: palette(mid); border-color: palette(midlight); }
        QListWidget#deviceList {
            border: 0; padding: 4px; border-radius: 8px; background: palette(base);
        }
        QListWidget#deviceList::item { padding: 8px; border: 2px solid transparent; border-radius: 6px; }
        QListWidget#deviceList::item:selected { background: palette(highlight); color: palette(highlighted-text); }
        QListWidget#deviceList::item:focus { border-color: palette(text); }
        QFrame#connectionCard, QFrame#hostControls, QLabel#confirmedDevice {
            border: 1px solid palette(midlight); border-radius: 16px; background: palette(base);
        }
        QGroupBox { border: 0; margin-top: 1.5em; }
        QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; font-weight: 600; }
        QDialog { background: palette(window); }
        QLabel { background: transparent; }
        QLabel[heading="true"] { font-size: 20px; font-weight: 600; padding-bottom: 4px; }
        QLabel[caption="true"] { color: palette(placeholder-text); }
        QLineEdit#pairPin { min-height: 36px; font-size: 21px; font-weight: 600; }
        QComboBox QAbstractItemView { background: palette(base); border: 1px solid palette(midlight);
                                    padding: 6px; selection-background-color: palette(highlight); }
    )"));
}

HostPanel::HostPanel(QString profile, QString runtime, QWidget *parent)
    : QDialog(parent), m_manager(std::move(profile), std::move(runtime), this) {
    setWindowTitle("本机被控");
    if (!parent || parent->window()->styleSheet().isEmpty())
        styleConsoleSurface(this);
    resize(490, 380);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(14);
    auto *title = new QLabel("允许远程连接");
    title->setProperty("heading", true);
    title->setWordWrap(true);
    layout->addWidget(title);
    auto *controls = new QFrame;
    controls->setObjectName("hostControls");
    auto *service = new QVBoxLayout(controls);
    service->setContentsMargins(16, 12, 16, 12);
    service->setSpacing(12);
    m_status = new QLabel("未启动");
    m_status->setWordWrap(true);
    m_status->setTextFormat(Qt::PlainText);
    m_status->setTextInteractionFlags(Qt::TextSelectableByMouse);
    service->addWidget(m_status);
    auto *addressRow = new QHBoxLayout;
    m_address = new QLabel("本机地址");
    m_address->setTextFormat(Qt::PlainText);
    m_address->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_address->setWordWrap(true);
    m_copyAddress = new QPushButton("复制地址");
    addressRow->addWidget(m_address, 1);
    addressRow->addWidget(m_copyAddress);
    service->addLayout(addressRow);
    connect(m_copyAddress, &QPushButton::clicked, this, [this] {
        QApplication::clipboard()->setText(m_manager.address());
        m_copyAddress->setText("已复制");
        QTimer::singleShot(1500, m_copyAddress, [this] { m_copyAddress->setText("复制地址"); });
    });
    m_network = new QComboBox;
    m_network->addItem("沿用已保存的网络", QString());
    m_network->addItem("局域网", "lan");
    m_network->addItem("Tailscale 私网", "tailnet");
    auto *form = new QFormLayout;
    form->addRow("网络", m_network);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    service->addLayout(form);
    auto *actions = new QHBoxLayout;
    m_start = new QPushButton("开启远控");
    m_start->setProperty("primary", true);
    m_stop = new QPushButton("停止");
    actions->addStretch();
    actions->addWidget(m_start);
    actions->addWidget(m_stop);
    service->addLayout(actions);
    layout->addWidget(controls);
    auto *pairing = new QHBoxLayout;
    m_pair = new QPushButton("配对设备");
    m_pair->setProperty("primary", true);
    m_clients = new QPushButton("已配对设备");
    pairing->addWidget(m_pair);
    pairing->addWidget(m_clients);
    layout->addLayout(pairing);
    layout->addStretch();
    auto *close = new QPushButton("完成");
    layout->addWidget(close, 0, Qt::AlignRight);
    connect(close, &QPushButton::clicked, this, &QDialog::hide);
    connect(m_start, &QPushButton::clicked, this,
            [this] { startPreparation(m_network->currentData().toString()); });
    connect(m_stop, &QPushButton::clicked, this, &HostPanel::askStop);
    connect(m_pair, &QPushButton::clicked, this, &HostPanel::waitForPairing);
    connect(m_clients, &QPushButton::clicked, &m_manager, &HostManager::refreshClients);
    connect(&m_manager, &HostManager::notice, this, &HostPanel::reportStatus);
    connect(&m_manager, &HostManager::changed, this, &HostPanel::updateControls);
    connect(&m_manager, &HostManager::pairings, this, &HostPanel::pairingDialog);
    connect(&m_manager, &HostManager::clients, this, &HostPanel::clientsDialog);
    connect(this, &HostPanel::revokeRequested, &m_manager, &HostManager::revoke);
    connect(this, &HostPanel::accessRequested, &m_manager, &HostManager::setClientAccess);
    connect(&m_manager, &HostManager::stopped, this, [this] {
        if (m_child)
            m_child->reject();
        if (!m_failed)
            reportStatus("本机远控已停止。", false);
    });
    updateControls();
}
HostPanel::~HostPanel(){
    disconnect(&m_manager,nullptr,this,nullptr);
    if(m_child){m_child->disconnect(this);m_child->reject();}
    m_manager.stop();
}
void HostPanel::reportStatus(const QString &message, bool error) {
    m_failed = error;
    m_status->setText(message);
    if (error && m_waiting) m_waiting->reject();
    emit statusChanged(message, error);
}
void HostPanel::startPreparation(const QString &network) {
    if (m_manager.active() || m_manager.busy()) return;
    reportStatus("正在准备本机…", false);
    m_manager.start(network);
}
void HostPanel::prepareAutomatically() { startPreparation({}); }
void HostPanel::updateControls() {
    m_address->setVisible(m_manager.ready());
    m_copyAddress->setVisible(m_manager.ready());
    m_copyAddress->setEnabled(m_manager.ready() && !m_manager.address().isEmpty());
    m_address->setText(m_manager.address());
    m_start->setVisible(!m_manager.active());
    m_stop->setVisible(m_manager.active());
    m_start->setEnabled(!m_manager.active() && !m_manager.busy());
    m_network->setEnabled(!m_manager.active() && !m_manager.busy());
    m_stop->setEnabled(m_manager.active());
    m_pair->setEnabled(m_manager.ready() && !m_manager.busy());
    m_clients->setEnabled(m_manager.ready() && !m_manager.busy());
}
void HostPanel::stopForExit() { m_manager.stop(); }
void HostPanel::waitForPairing() {
    if (m_child || !m_manager.ready() || m_manager.busy()) return;
    auto *dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("配对设备");
    dialog->setMinimumWidth(380);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(24, 22, 24, 20);
    layout->setSpacing(14);
    auto *heading = new QLabel("等待配对请求");
    heading->setProperty("heading", true);
    layout->addWidget(heading);
    auto *address = new QLabel(m_manager.address());
    address->setTextFormat(Qt::PlainText);
    address->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(address);
    auto *cancel = new QPushButton("取消");
    layout->addWidget(cancel, 0, Qt::AlignRight);
    connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    auto *poll = new QTimer(dialog);
    poll->setInterval(1500);
    connect(poll, &QTimer::timeout, &m_manager, &HostManager::refreshPairings);
    connect(dialog, &QDialog::finished, this, [this, dialog, poll] {
        poll->stop();
        if (m_waiting == dialog) m_waiting.clear();
        if (m_child == dialog) m_child.clear();
        m_pair->setFocus();
    });
    m_waiting = m_child = dialog;
    dialog->open();
    poll->start();
    m_manager.refreshPairings();
}
void HostPanel::askStop() {
    if (m_child) {
        m_child->raise();
        return;
    }
    auto *dialog = new QMessageBox(QMessageBox::Question, "停止本机远控",
                                   "已连接的设备将断开。",
                                   QMessageBox::Yes | QMessageBox::Cancel, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_child = dialog;
    dialog->setDefaultButton(QMessageBox::Cancel);
    dialog->button(QMessageBox::Yes)->setText("停止服务");
    dialog->button(QMessageBox::Yes)->setProperty("destructive", true);
    dialog->button(QMessageBox::Cancel)->setText("保留服务");
    connect(dialog, &QDialog::finished, this, [this](int value) {
        if (value == QMessageBox::Yes)
            m_manager.stop();
    });
    dialog->open();
}
void HostPanel::pairingDialog(const QJsonArray &rows) {
    if (!m_waiting || rows.isEmpty()) return;
    m_waiting->accept();
    auto *dialog = new QDialog(this);
    m_child = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("配对设备");
    dialog->setMinimumWidth(400);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(12);
    auto *heading = new QLabel("配对设备");
    heading->setProperty("heading", true);
    layout->addWidget(heading);
    auto *form = new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    auto *devices = deviceChoices(rows, "display_name", "id");
    devices->setAccessibleName("请求设备");
    auto *pin = new QLineEdit;
    pin->setObjectName("pairPin");
    pin->setAccessibleName("配对码");
    pin->setPlaceholderText("四位配对码");
    pin->setMaxLength(4);
    pin->setEchoMode(QLineEdit::Password);
    pin->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{4}"), pin));
    if (rows.size() == 1) {
        devices->setParent(dialog);
        devices->hide();
        auto *requester = new QLabel(devices->currentText());
        requester->setTextFormat(Qt::PlainText);
        requester->setWordWrap(true);
        form->addRow("请求设备", requester);
    } else form->addRow("请求设备", devices);
    form->addRow("配对码", pin);
    auto *alias = new QLineEdit;
    alias->setAccessibleName("本机备注");
    alias->setPlaceholderText("例如：书房电脑");
    layout->addLayout(form);
    auto *nameToggle = new QPushButton("添加备注");
    nameToggle->setCheckable(true);
    nameToggle->setAutoDefault(false);
    layout->addWidget(nameToggle, 0, Qt::AlignLeft);
    layout->addWidget(alias);
    alias->hide();
    connect(nameToggle, &QPushButton::toggled, dialog, [alias, nameToggle](bool shown) {
        alias->setVisible(shown);
        nameToggle->setText(shown ? "收起备注" : "添加备注");
        if (shown) alias->setFocus();
        else alias->clear();
    });
    auto *aliasError = new QLabel("备注最多 32 字，使用汉字、字母或数字。");
    aliasError->setWordWrap(true);
    layout->addWidget(aliasError);
    auto *ambiguous = new QLabel("请求同名。请在其他控制端取消配对，再重新打开此列表。");
    ambiguous->setWordWrap(true);
    layout->addWidget(ambiguous);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *approve = buttons->addButton("配对", QDialogButtonBox::ActionRole);
    approve->setProperty("primary", true);
    approve->setAutoDefault(false);
    auto *cancel = buttons->button(QDialogButtonBox::Cancel);
    cancel->setText("取消");
    cancel->setAutoDefault(false);
    cancel->setDefault(false);
    layout->addWidget(buttons);
    const auto canApprove = [=] {
        const int index = devices->currentIndex();
        return index >= 0 && !rows.at(index).toObject()["ambiguous_name"].toBool(true);
    };
    const auto updateApproval = [=] {
        const bool valid = HostManager::validAlias(alias->text());
        aliasError->setVisible(!valid);
        approve->setEnabled(canApprove() && pin->hasAcceptableInput() && valid);
    };
    const auto changeDevice = [=] {
        pin->clear();
        alias->clear();
        const bool usable = canApprove();
        ambiguous->setVisible(devices->currentIndex() >= 0 && !usable);
        pin->setEnabled(usable);
        alias->setEnabled(usable);
        nameToggle->setEnabled(usable);
        updateApproval();
    };
    changeDevice();
    connect(devices, &QComboBox::currentIndexChanged, dialog, changeDevice);
    connect(pin, &QLineEdit::textChanged, dialog, updateApproval);
    connect(alias, &QLineEdit::textChanged, dialog, updateApproval);
    connect(approve, &QPushButton::clicked, dialog, [=] {
        if (!canApprove() || !pin->hasAcceptableInput() || !HostManager::validAlias(alias->text()))
            return;
        m_manager.approve(devices->currentData().toString(), pin->text(), alias->text());
        dialog->accept();
    });
    connect(pin, &QLineEdit::returnPressed, approve, &QPushButton::click);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(dialog, &QDialog::finished, pin, &QLineEdit::clear);
    connect(dialog, &QDialog::finished, alias, &QLineEdit::clear);
    dialog->open();
    if (pin->isEnabled())
        pin->setFocus();
    else
        devices->setFocus();
}
void HostPanel::clientsDialog(const QJsonArray &rows) {
    if (m_child) {
        m_child->raise();
        return;
    }
    if (rows.isEmpty()) {
        m_status->setText("本机尚无已配对设备。");
        return;
    }
    auto *dialog = new QDialog(this);
    m_child = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("已配对设备");
    dialog->setMinimumWidth(400);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(20, 16, 20, 16);
    layout->setSpacing(12);
    auto *heading = new QLabel("已配对设备");
    heading->setProperty("heading", true);
    layout->addWidget(heading);
    auto *choices = deviceChoices(rows, "name", "uuid");
    choices->setAccessibleName("已配对设备");
    layout->addWidget(choices);
    auto *accessState = new QLabel;
    accessState->setWordWrap(true);
    layout->addWidget(accessState);
    auto *access = new QPushButton;
    access->setAutoDefault(false);
    layout->addWidget(access);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *revoke = buttons->addButton("解除配对", QDialogButtonBox::DestructiveRole);
    revoke->setProperty("destructive", true);
    auto *cancel = buttons->button(QDialogButtonBox::Cancel);
    revoke->setAutoDefault(false);
    revoke->setEnabled(choices->currentIndex() >= 0);
    cancel->setText("取消");
    cancel->setAutoDefault(false);
    cancel->setDefault(true);
    layout->addWidget(buttons);
    const auto updateChoice = [=](int index) {
        revoke->setEnabled(index >= 0);
        const auto row = index < 0 ? QJsonObject() : rows.at(index).toObject();
        const bool known = row["enabled"].isBool();
        access->setText(known && !row["enabled"].toBool() ? "恢复连接" : "暂停连接");
        access->setEnabled(known && row["distinct_name"] == true && row["access_leaf"].toString().size() == 64);
        if (index < 0) accessState->setText("选择设备");
        else if (!known) accessState->setText("授权状态暂不可用");
        else if (row["distinct_name"] != true) accessState->setText("存在同名设备，请先确认设备身份");
        else if (!row["access_leaf"].isString()) accessState->setText("未能确认设备身份");
        else accessState->setText(row["enabled"].toBool() ? "当前权限：允许连接" : "当前权限：已暂停");
    };
    updateChoice(choices->currentIndex());
    connect(choices, &QComboBox::currentIndexChanged, dialog, updateChoice);
    const auto confirmAction = [=](bool permanent) {
        const int index = choices->currentIndex();
        auto *trigger = permanent ? revoke : access;
        if (index < 0 || !trigger->isEnabled() ||
            dialog->findChild<QDialog *>(QString(), Qt::FindDirectChildrenOnly)) return;
        const auto row = rows.at(index).toObject();
        const bool enabled = row["enabled"].toBool();
        const auto uuid = row["uuid"].toString();
        auto *confirm = new QDialog(dialog);
        confirm->setAttribute(Qt::WA_DeleteOnClose);
        confirm->setWindowTitle(permanent ? "解除设备配对" : enabled ? "暂停设备连接" : "恢复设备连接");
        auto *body = new QVBoxLayout(confirm);
        body->setContentsMargins(20, 16, 20, 16);
        body->setSpacing(12);
        auto *heading = new QLabel(confirm->windowTitle());
        heading->setProperty("heading", true);
        body->addWidget(heading);
        auto *identity = new QLabel;
        identity->setObjectName("confirmedDevice");
        identity->setContentsMargins(14, 12, 14, 12);
        identity->setTextFormat(Qt::PlainText);
        identity->setText(row["name"].toString() + "\n" + uuid);
        identity->setWordWrap(true);
        identity->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
        body->addWidget(identity);
        auto *effect = new QLabel(permanent ? "这台设备需要重新配对才能连接。" :
                                  enabled ? "断开这台设备并暂停连接，保留配对。" : "允许这台设备连接。");
        effect->setWordWrap(true);
        body->addWidget(effect);
        auto *actions = new QDialogButtonBox(QDialogButtonBox::Cancel);
        auto *apply = actions->addButton(permanent ? "确认解除配对" : enabled ? "确认暂停" : "确认恢复",
                                         permanent ? QDialogButtonBox::DestructiveRole : QDialogButtonBox::ActionRole);
        apply->setAutoDefault(false);
        apply->setProperty(permanent || enabled ? "destructive" : "primary", true);
        auto *back = actions->button(QDialogButtonBox::Cancel);
        back->setText("取消");
        back->setAutoDefault(false);
        back->setDefault(true);
        body->addWidget(actions);
        connect(actions, &QDialogButtonBox::rejected, confirm, &QDialog::reject);
        connect(dialog, &QDialog::finished, confirm, [confirm] { if (confirm->isVisible()) confirm->reject(); });
        connect(confirm, &QDialog::rejected, dialog, [=] {
            if (dialog->isVisible()) trigger->setFocus(Qt::OtherFocusReason);
        });
        connect(apply, &QPushButton::clicked, confirm, &QDialog::accept);
        connect(confirm, &QDialog::accepted, dialog, [=] {
            if (!dialog->isVisible() || choices->currentData().toString() != uuid || !trigger->isEnabled()) return;
            dialog->accept();
            if (permanent) emit revokeRequested(uuid);
            else emit accessRequested(uuid, row["source_name"].toString(), enabled, row["access_leaf"].toString());
        });
        confirm->open();
        back->setFocus();
    };
    connect(access, &QPushButton::clicked, dialog, [=] { confirmAction(false); });
    connect(revoke, &QPushButton::clicked, dialog, [=] { confirmAction(true); });
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    dialog->open();
    cancel->setFocus();
}
} // namespace FarLoom
