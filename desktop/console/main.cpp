#include "controller.h"
#include "process.h"
#include "discovery.h"
#include "hostpanel.h"
#include "advancedsettings.h"
#include <sys/stat.h>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QCommandLineParser>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QJsonArray>
#include <QListWidget>
#include <QMainWindow>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSplitter>
#include <QStyle>
#include <QStandardPaths>
#include <QPointer>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <algorithm>
#include <memory>

using namespace FarLoom;

namespace {
class Console final : public QMainWindow {
public:
    Console(QString store, QString client, bool autoPrepare = false) : m_store(std::move(store)), m_controller(std::move(client), this) {
        setWindowTitle("远岚 · 原生控制台开发版"); resize(960,620); setMinimumSize(480,400);
        auto *central = new QWidget;
        styleConsoleSurface(this);
        auto *layout = new QVBoxLayout(central); layout->setContentsMargins(24,20,24,20); layout->setSpacing(12);
        m_heading = new QBoxLayout(QBoxLayout::LeftToRight);
        auto *title = new QLabel("我的设备"); auto titleFont = font(); titleFont.setPointSizeF(titleFont.pointSizeF()*1.7); titleFont.setBold(true); title->setFont(titleFont);
        m_headingTitle = title; m_heading->addWidget(title);
        m_headerActions = new QBoxLayout(QBoxLayout::LeftToRight);
        m_add = new QPushButton("添加设备"); m_refresh = new QPushButton("刷新列表");
        m_refresh->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
        auto *host = new QPushButton("本机被控"); m_hostButton = host;
        m_headerActions->addWidget(m_add); m_headerActions->addWidget(host); m_headerActions->addStretch(); m_headerActions->addWidget(m_refresh);
        m_heading->addLayout(m_headerActions,1); layout->addLayout(m_heading);
        m_hostStatus = new QLabel(autoPrepare ? "正在准备本机…" : "本机远控未启动");
        m_hostStatus->setObjectName("localHostStatus");m_hostStatus->setTextFormat(Qt::PlainText);
        m_hostStatus->setWordWrap(true);m_hostStatus->setTextInteractionFlags(Qt::TextSelectableByMouse);
        m_hostStatus->setAccessibleName("本机远控状态");layout->addWidget(m_hostStatus);
        connect(host,&QPushButton::clicked,this,[this]{
            ensureHostPanel();
            m_host->show();m_host->raise();m_host->activateWindow();
        });
        m_splitter = new QSplitter; m_splitter->setChildrenCollapsible(false); layout->addWidget(m_splitter,1);
        m_devices = new QListWidget; m_devices->setObjectName("deviceList");m_devices->setMinimumWidth(140); m_devices->setAccessibleName("设备列表"); m_devices->setSpacing(4); m_splitter->addWidget(m_devices);
        auto *scroll = new QScrollArea; m_scroll=scroll;scroll->setObjectName("deviceDetails");scroll->setWidgetResizable(true); scroll->setFrameShape(QFrame::NoFrame);
        scroll->viewport()->installEventFilter(this);
        auto *detail = new QWidget; auto *content = new QVBoxLayout(detail); content->setContentsMargins(16,4,8,8); content->setSpacing(12);
        m_name = new QLabel("选择设备"); auto nameFont = titleFont; nameFont.setPointSizeF(font().pointSizeF()*1.4); m_name->setFont(nameFont); m_name->setWordWrap(true);
        m_address = new QLabel; m_address->setTextInteractionFlags(Qt::TextSelectableByMouse); m_address->setWordWrap(true);
        content->addWidget(m_name); content->addWidget(m_address);
        auto *deviceActions = new QBoxLayout(QBoxLayout::LeftToRight);m_deviceActions=deviceActions;
        m_rename = new QPushButton("重命名"); m_remove = new QPushButton("移除设备");
        deviceActions->addWidget(m_rename); deviceActions->addWidget(m_remove); deviceActions->addStretch();
        connect(m_rename,&QPushButton::clicked,this,[this] { renameDevice(); });
        connect(m_remove,&QPushButton::clicked,this,[this] { removeDevice(); });
        auto *connection = new QFrame;connection->setObjectName("connectionCard");
        auto *connectionLayout=new QVBoxLayout(connection);connectionLayout->setContentsMargins(18,16,18,16);connectionLayout->setSpacing(12);
        m_status = new QLabel("尚未检查连接");m_status->setObjectName("connectionStatus");auto bold = font(); bold.setBold(true); m_status->setFont(bold); m_status->setWordWrap(true);
        m_detail = new QLabel;m_detail->setObjectName("connectionDetail");m_detail->setWordWrap(true);m_detail->setTextInteractionFlags(Qt::TextSelectableByMouse);
        auto *statusLine=new QHBoxLayout;m_noticeIcon=new QLabel;m_noticeIcon->hide();
        m_noticeIcon->setPixmap(style()->standardIcon(QStyle::SP_MessageBoxWarning).pixmap(20,20));
        statusLine->addWidget(m_noticeIcon,0,Qt::AlignTop);statusLine->addWidget(m_status,1);
        connectionLayout->addLayout(statusLine);connectionLayout->addWidget(m_detail);
        m_diagnostics=new QPushButton("诊断详情");m_diagnostics->setObjectName("connectionDiagnostics");m_diagnostics->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);m_diagnostics->hide();
        connectionLayout->addWidget(m_diagnostics);
        connect(m_diagnostics,&QPushButton::clicked,this,[this]{
            if(m_diagnosticDialog){m_diagnosticDialog->raise();return;}
            auto *dialog=new QDialog(this);m_diagnosticDialog=dialog;dialog->setObjectName("connectionDiagnosticDialog");
            dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowModality(Qt::WindowModal);dialog->setWindowTitle("连接诊断");dialog->resize(540,360);
            auto *layout=new QVBoxLayout(dialog);auto *text=new QPlainTextEdit(m_fullError);text->setReadOnly(true);text->setAccessibleName("完整连接错误");layout->addWidget(text);
            auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close);buttons->button(QDialogButtonBox::Close)->setText("关闭");layout->addWidget(buttons);
            connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::reject);dialog->open();
        });
        m_apps=new QComboBox;m_apps->setObjectName("remoteApplications");m_apps->setAccessibleName("远程应用");m_apps->addItem("桌面",0);connectionLayout->addWidget(m_apps);
        auto *actions = new QBoxLayout(QBoxLayout::LeftToRight);m_actions=actions;
        m_connect = new QPushButton("进入桌面"); m_connect->setObjectName("connectAction");m_connect->setDefault(true); m_connect->setMinimumHeight(40);
        m_connect->setProperty("primary",true);
        m_check = new QPushButton("检查连接");m_check->setObjectName("checkAction");m_cancel = new QPushButton("取消连接");m_cancel->setObjectName("cancelAction");m_cancel->hide();
        m_cancel->setToolTip("结束本地尝试，保留远端应用。Esc 可取消。");
        m_check->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);
        m_connect->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);
        actions->addWidget(m_connect); actions->addWidget(m_check); actions->addWidget(m_cancel); actions->addStretch(); connectionLayout->addLayout(actions);
        content->addWidget(connection);content->addLayout(deviceActions);
        m_displays = new QPushButton("显示器"); m_displays->setSizePolicy(QSizePolicy::Maximum,QSizePolicy::Fixed);m_displays->hide();content->addWidget(m_displays);
        auto *quality = new QGroupBox("连接画质"); auto *form = new QFormLayout(quality); form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows); form->setVerticalSpacing(12);
        m_resolution = new QComboBox; m_resolution->setAccessibleName("分辨率");
        for (const auto &choice : QVector<QPair<QString,QSize>>{{"720P",{1280,720}},{"1080P",{1920,1080}},{"2K",{2560,1440}},{"4K",{3840,2160}}}) m_resolution->addItem(choice.first,choice.second);
        m_fps = new QComboBox; m_fps->setAccessibleName("帧率"); for (int value : {30,60,90,120}) m_fps->addItem(QString::number(value)+" fps",value);
        m_bitrate = new QComboBox; m_bitrate->setAccessibleName("码率"); for (int value : {4,6,10,15,20,30,40,60,80}) m_bitrate->addItem(QString::number(value)+" Mbps",value*1000);
        form->addRow("分辨率",m_resolution); form->addRow("帧率",m_fps); form->addRow("码率",m_bitrate);
        m_summary = new QLabel; m_summary->setWordWrap(true); form->addRow(m_summary);
        m_save = new QPushButton("保存画质"); form->addRow(m_save);
        m_advancedButton=new QPushButton("高级连接设置");form->addRow(m_advancedButton);content->addWidget(quality);
        for(auto *label:QVector<QLabel*>{m_name,m_address,m_summary,m_status,m_detail})label->setTextFormat(Qt::PlainText);
        content->addStretch(1);
        scroll->setWidget(detail); m_splitter->addWidget(scroll); m_splitter->setStretchFactor(0,1);m_splitter->setStretchFactor(1,3);
        setCentralWidget(central);
        QWidget::setTabOrder(m_devices,m_apps);QWidget::setTabOrder(m_apps,m_connect);
        QWidget::setTabOrder(m_connect,m_check);QWidget::setTabOrder(m_check,m_cancel);
        QWidget::setTabOrder(m_cancel,m_diagnostics);QWidget::setTabOrder(m_diagnostics,m_rename);
        QWidget::setTabOrder(m_rename,m_remove);QWidget::setTabOrder(m_remove,m_displays);
        QWidget::setTabOrder(m_displays,m_resolution);QWidget::setTabOrder(m_resolution,m_fps);
        QWidget::setTabOrder(m_fps,m_bitrate);QWidget::setTabOrder(m_bitrate,m_save);
        QWidget::setTabOrder(m_save,m_advancedButton);
        connect(m_refresh,&QPushButton::clicked,this,[this] { reload(); });
        connect(m_add,&QPushButton::clicked,this,[this] { addDevice(); });
        connect(m_devices,&QListWidget::currentRowChanged,this,[this](int row) { selected(row); });
        connect(m_devices,&QListWidget::itemActivated,this,[this](QListWidgetItem*) { if(m_connect->isEnabled()){m_scroll->ensureWidgetVisible(m_connect);m_connect->setFocus(Qt::TabFocusReason);} });
        connect(m_check,&QPushButton::clicked,this,[this] { if (current()) {m_connectAttempt=false;m_controller.inspect(*current());} });
        connect(m_connect,&QPushButton::clicked,this,[this] {
            if(!current()||m_controller.busy())return;
            m_connectAttempt=true;
            if(m_apps->currentData().toInt())m_controller.connectApplication(*current(),{m_apps->currentData().toInt(),m_apps->currentText()});
            else m_controller.connectDesktop(*current());
        });
        connect(m_cancel,&QPushButton::clicked,this,[this]{m_stopping=true;m_cancel->setEnabled(false);m_cancel->setText("正在结束…");m_controller.cancel();});
        auto *escape=new QShortcut(QKeySequence(Qt::Key_Escape),this);
        connect(escape,&QShortcut::activated,this,[this]{if(!QApplication::activeModalWidget()&&m_cancel->isVisible()&&m_cancel->isEnabled())m_cancel->click();});
        connect(m_apps,qOverload<int>(&QComboBox::currentIndexChanged),this,[this]{updateConnectLabel();});
        connect(m_displays,&QPushButton::clicked,this,[this] { m_controller.displays("open_displays"); });
        connect(m_save,&QPushButton::clicked,this,[this] { save(); });
        connect(m_advancedButton,&QPushButton::clicked,this,[this] { openAdvancedSettings(); });
        connect(&m_controller,&Controller::notice,this,[this](const QString &title,const QString &detail,bool error) {
            m_status->setText(title);
            const bool detailed=error&&(detail.size()>100||detail.contains('\n'));
            m_detail->setText(detailed?"未能完成连接。可重试，或打开诊断详情查看原因。":detail);
            m_fullError=error?detail:QString();m_diagnostics->setVisible(detailed);
            m_status->setAccessibleDescription(error ? "连接错误" : "连接状态");
            m_operationError=error;m_noticeIcon->setVisible(error);
        });
        connect(&m_controller,&Controller::busyChanged,this,[this](bool busy) {
            if(busy){m_operationError=false;m_retryConnect=false;m_stopping=false;}
            sensitivity();
            if(busy&&!QApplication::activeModalWidget()){m_scroll->verticalScrollBar()->setValue(0);m_cancel->setFocus(Qt::OtherFocusReason);}
        });
        connect(&m_controller,&Controller::hostInspected,this,[this](const QString &address,const Snapshot &snapshot){
            if(current() && current()->address==address){
                const auto previous=m_apps->currentData().toInt();m_apps->clear();
                for(const auto &app:snapshot.apps)m_apps->addItem(app.name,app.id);
                int index=m_apps->findData(previous);if(index<0){try{index=m_apps->findData(snapshot.desktop().id);}catch(const Error&) {}}
                m_apps->setCurrentIndex(index<0?0:index);
            }
        });
        connect(&m_controller,&Controller::completed,this,[this] {
            m_retryConnect=m_connectAttempt&&m_operationError;updateConnectLabel();
            if (m_closing) close();
            else if(current()&&!QApplication::activeModalWidget())m_connect->setFocus(Qt::OtherFocusReason);
        });
        connect(&m_controller,&Controller::renderedChanged,this,[this](bool rendered) {m_rendered=rendered;sensitivity();m_displays->setVisible(rendered);if(!rendered&&m_picker)m_picker->close();});
        connect(&m_controller,&Controller::displayPickerRequested,this,[this] { openDisplays(); });
        connect(&m_controller,&Controller::displayResult,this,[this](const QJsonArray &outputs,int status) {
            if(!m_picker)return;
            m_outputs->clear();
            for(const auto &entry:outputs) {
                const auto output=entry.toObject();
                auto *item=new QListWidgetItem(QString("%1%2  ·  %3 × %4").arg(output["current"].toBool()?"✓  ":"",output["name"].toString()).arg(output["width"].toInt()).arg(output["height"].toInt()),m_outputs);
                item->setData(Qt::UserRole,output["id"].toString());
            }
            m_outputs->setEnabled(true);m_pickerStatus->setText(status==200?"选择要控制的屏幕。":"未能确认屏幕，请刷新后重试。");
        });
        connect(&m_controller,&Controller::resumeRequired,this,[this](const QString &host,const QString &app) {
            auto *dialog = new QMessageBox(QMessageBox::Question,"继续会话",QString("%1 正在运行 %2。是否继续同一会话？").arg(host,app), QMessageBox::Yes|QMessageBox::Cancel,this);
            dialog->setTextFormat(Qt::PlainText);
            dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->setDefaultButton(QMessageBox::Cancel);
            dialog->button(QMessageBox::Yes)->setText("继续会话"); dialog->button(QMessageBox::Cancel)->setText("取消");
            connect(dialog,&QDialog::finished,this,[this](int answer) { m_controller.answerResume(answer == QMessageBox::Yes); });
            connect(&m_controller,&Controller::completed,dialog,&QDialog::reject);dialog->open();
        });
        reload();
        if (autoPrepare) QTimer::singleShot(0, this, [this] {
            if (m_exitAccepted) return;
            ensureHostPanel();m_host->prepareAutomatically();
        });
    }
protected:
    void closeEvent(QCloseEvent *event) override {
        if(m_host&&m_host->serviceActive()&&!m_closing){
            event->ignore();if(m_closeDialog){m_closeDialog->raise();return;}
            auto *dialog=new QMessageBox(QMessageBox::Question,"关闭远岚","关闭会停止由本窗口管理的本机远控，并结束本地连接。是否继续？",QMessageBox::Yes|QMessageBox::Cancel,this);m_closeDialog=dialog;
            dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setDefaultButton(QMessageBox::Cancel);dialog->button(QMessageBox::Yes)->setText("停止并关闭");dialog->button(QMessageBox::Cancel)->setText("保留服务");
            connect(dialog,&QDialog::finished,this,[this](int answer){m_closeDialog=nullptr;if(answer==QMessageBox::Yes){m_closing=true;m_host->stopForExit();if(m_controller.busy())m_controller.cancel();else close();}});dialog->open();return;
        }
        if (!m_controller.busy()) { m_exitAccepted=true;event->accept(); return; }
        event->ignore(); if (m_closing) return;
        if(m_closeDialog){m_closeDialog->raise();return;}
        auto *dialog = new QMessageBox(QMessageBox::Question,"关闭远岚","结束本次本地连接并关闭？远端应用会继续运行。",QMessageBox::Yes|QMessageBox::Cancel,this);m_closeDialog=dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setDefaultButton(QMessageBox::Cancel);
        connect(dialog,&QDialog::finished,this,[this](int answer) { m_closeDialog=nullptr;if (answer == QMessageBox::Yes) { m_closing=true;if(m_controller.busy())m_controller.cancel();else close(); } });dialog->open();
    }
    void resizeEvent(QResizeEvent *event) override {
        QMainWindow::resizeEvent(event);
        const int actionsWidth = m_add->minimumSizeHint().width() + m_hostButton->minimumSizeHint().width() +
            m_refresh->minimumSizeHint().width() + 3 * std::max(0,m_headerActions->spacing());
        const int available = std::max(0,width()-48);
        m_heading->setDirection(available < actionsWidth + m_headingTitle->sizeHint().width() + 24 ?
            QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        m_headerActions->setDirection(available < actionsWidth ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        const bool compact=width()<std::max(700,fontMetrics().height()*36);
        m_splitter->setOrientation(compact ? Qt::Vertical : Qt::Horizontal);
        m_devices->setMaximumHeight(compact ? std::max(96,fontMetrics().height()*3) : QWIDGETSIZE_MAX);
        adaptActions();
    }
    bool eventFilter(QObject *watched,QEvent *event) override {
        if(watched==m_scroll->viewport()&&event->type()==QEvent::Resize)adaptActions();
        return QMainWindow::eventFilter(watched,event);
    }
private:
    void adaptActions() {
        if(!m_actions)return;
        const int available=std::max(0,m_scroll->viewport()->width()-60);
        const int connectionWidth=m_connect->minimumSizeHint().width()+m_check->minimumSizeHint().width()+24;
        m_actions->setDirection(available<connectionWidth?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);
        const int deviceWidth=m_rename->minimumSizeHint().width()+m_remove->minimumSizeHint().width()+24;
        m_deviceActions->setDirection(available<deviceWidth?QBoxLayout::TopToBottom:QBoxLayout::LeftToRight);
    }
    void updateConnectLabel() {
        if(!m_connect)return;
        const auto app=m_apps->currentText();
        const bool desktop=!m_apps->currentData().toInt()||app.compare("Desktop",Qt::CaseInsensitive)==0||app=="桌面";
        m_connect->setText(m_retryConnect?"重新连接":desktop?"进入桌面":"打开应用");
        m_connect->setAccessibleDescription(desktop?"连接所选电脑的桌面":("连接所选应用："+app));
        adaptActions();
    }
    void ensureHostPanel() {
        if (m_host) return;
        auto config=qEnvironmentVariable("XDG_CONFIG_HOME");
        if(config.isEmpty()||!QDir::isAbsolutePath(config))config=QDir::homePath()+"/.config";
        m_host=new HostPanel(config+"/farloom/host",qEnvironmentVariable("FARLOOM_RUNTIME","/opt/farloom"),this);
        connect(m_host,&HostPanel::statusChanged,this,[this](const QString &message,bool error){
            m_hostStatus->setText(error ? "本机准备或管理未完成："+message+" 可打开“本机被控”重试。" : message);
            m_hostStatus->setAccessibleDescription(error ? "本机远控错误" : "本机远控状态");
        });
    }
    const Device *current() const { const int row=m_devices->currentRow(); return row>=0 && row<m_rows.size() ? &m_rows[row] : nullptr; }
    void sensitivity() {
        const bool busy=m_controller.busy(), available=current()!=nullptr;
        for (auto *widget : QVector<QWidget*>{m_refresh,m_devices,m_add}) widget->setEnabled(!busy);
        for (auto *widget : QVector<QWidget*>{m_check,m_connect,m_save,m_resolution,m_fps,m_bitrate,m_apps,m_rename,m_remove,m_advancedButton}) widget->setEnabled(!busy&&available);
        m_connect->setVisible(!busy);m_check->setVisible(!busy);
        m_cancel->setVisible(busy);m_cancel->setEnabled(busy&&!m_stopping);
        m_cancel->setText(m_stopping?"正在结束…":m_rendered?"断开连接":m_connectAttempt?"取消连接":"取消检查");
        adaptActions();
    }
    void reload() {
        const auto previous=current() ? current()->address : QString();
        try {
            m_rows=m_store.devices();m_devices->clear();
            int index=0;
            for (int i=0;i<m_rows.size();++i) {const auto &device=m_rows[i];m_devices->addItem(device.name);if(device.address==previous) index=i;}
            m_devices->setCurrentRow(m_rows.isEmpty() ? -1 : index); selected(m_devices->currentRow());
            if(m_rows.isEmpty()) {m_status->setText("暂无设备");m_detail->setText("添加要控制的电脑，并在那台电脑上确认配对。");}
        } catch(const std::exception &error) {m_rows.clear();m_devices->clear();m_status->setText("无法读取设备");m_detail->setText(QString::fromUtf8(error.what()));}
        sensitivity();
    }
    void selected(int) {
        m_retryConnect=false;m_connectAttempt=false;m_operationError=false;m_noticeIcon->hide();m_fullError.clear();m_diagnostics->hide();
        m_apps->clear();m_apps->addItem("桌面",0);
        if(const auto *device=current()) {
            m_name->setText(device->name);m_address->setText(device->address);const auto &settings=device->settings;
            m_resolution->setCurrentIndex(m_resolution->findData(QSize(settings.number("width"),settings.number("height"))));
            m_fps->setCurrentIndex(m_fps->findData(settings.number("fps")));m_bitrate->setCurrentIndex(m_bitrate->findData(settings.number("bitrate_kbps")));
            m_resolution->setPlaceholderText(QString("当前 %1 × %2").arg(settings.number("width")).arg(settings.number("height")));
            m_fps->setPlaceholderText(QString("当前 %1 fps").arg(settings.number("fps")));
            m_bitrate->setPlaceholderText(QString("当前 %1 Mbps").arg(settings.number("bitrate_kbps")/1000.0));
            m_summary->setText(settings.summary());m_status->setText("尚未检查连接");m_detail->setText("连接时会核对电脑身份与当前会话。");
        }else {m_name->setText("选择设备");m_address->clear();m_summary->clear();}
        sensitivity();
        m_scroll->verticalScrollBar()->setValue(0);updateConnectLabel();
    }
    void save() {
        if(!current()||m_controller.busy())return;
        try {
            auto settings=current()->settings;
            auto &record=settings.record;
            if(m_resolution->currentIndex()>=0){const auto size=m_resolution->currentData().toSize();record["width"]=size.width();record["height"]=size.height();}
            if(m_fps->currentIndex()>=0)record["fps"]=m_fps->currentData().toInt();
            if(m_bitrate->currentIndex()>=0)settings.setBitrateKbps(m_bitrate->currentData().toInt());
            m_store.saveSettings(*current(),settings);reload();m_status->setText("画质已保存");m_detail->setText("下次连接使用这些设置。");
        }catch(const std::exception &error){m_status->setText("未保存");m_detail->setText(QString::fromUtf8(error.what()));}
    }
    void openAdvancedSettings() {
        if (!current() || m_controller.busy()) return;
        if (m_advanced) {m_advanced->raise();m_advanced->activateWindow();return;}
        auto *dialog=new AdvancedSettingsDialog(m_store,*current(),this);m_advanced=dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(&m_controller,&Controller::busyChanged,dialog,&AdvancedSettingsDialog::setBusy);
        connect(dialog,&QDialog::accepted,this,[this]{reload();m_status->setText("连接设置已保存");m_detail->setText("下次连接使用这些设置。");});
        dialog->open();
    }
    void renameDevice() {
        if (!current() || m_controller.busy()) return;
        const auto expected = *current();
        auto *dialog = new QInputDialog(this);
        dialog->setAttribute(Qt::WA_DeleteOnClose); dialog->setWindowTitle("重命名设备");
        dialog->setLabelText("设备名称"); dialog->setTextValue(expected.name);
        dialog->setOkButtonText("保存"); dialog->setCancelButtonText("取消");
        dialog->setWindowModality(Qt::WindowModal);
        connect(dialog,&QInputDialog::textValueSelected,this,[this,expected](const QString &name) {
            try { m_store.rename(expected,name); reload(); }
            catch (const std::exception &error) { m_status->setText("未保存名称"); m_detail->setText(QString::fromUtf8(error.what())); }
        });
        dialog->open();
    }
    void removeDevice() {
        if (!current() || m_controller.busy()) return;
        const auto expected = *current();
        auto *dialog = new QMessageBox(QMessageBox::Question,"移除设备",
            QString("从本机列表移除“%1”？已保存的原生配对仍保留，可再次验证并添加。要撤销连接授权，请在被控电脑解除配对。").arg(expected.name),
            QMessageBox::Yes|QMessageBox::Cancel,this);
        dialog->setTextFormat(Qt::PlainText); dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setDefaultButton(QMessageBox::Cancel); dialog->button(QMessageBox::Yes)->setText("移除设备");
        dialog->button(QMessageBox::Cancel)->setText("保留设备");
        connect(dialog,&QDialog::finished,this,[this,expected](int result) {
            if (result != QMessageBox::Yes) return;
            try { m_store.remove(expected); reload(); }
            catch (const std::exception &error) { m_status->setText("未移除设备"); m_detail->setText(QString::fromUtf8(error.what())); }
        });
        dialog->open();
    }
    void addDevice() {
        if(m_controller.busy())return;
        if(m_addDialog){m_addDialog->raise();m_addDialog->activateWindow();return;}
        auto *dialog=new QDialog(this);dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowTitle("添加设备");dialog->resize(460,400);
        m_addDialog=dialog;dialog->setWindowModality(Qt::WindowModal);
        auto *layout=new QVBoxLayout(dialog);auto *form=new QFormLayout;
        auto *name=new QLineEdit;name->setMaxLength(64);auto *address=new QLineEdit;address->setMaxLength(253);address->setPlaceholderText("电脑名称或私网地址");
        form->addRow("名称",name);form->addRow("地址",address);layout->addLayout(form);
        auto *nearby=new QPushButton("查找附近电脑");layout->addWidget(nearby);
        auto *found=new QListWidget;found->setAccessibleName("附近电脑");found->setMaximumHeight(120);found->hide();layout->addWidget(found);
        auto *description=new QLabel("选择新设备后开始配对，在被控电脑的授权界面输入本机显示的四位码。已有配对可直接验证并添加。");description->setTextFormat(Qt::PlainText);description->setWordWrap(true);layout->addWidget(description);
        auto *pin=new QLabel;pin->hide();pin->setTextFormat(Qt::PlainText);auto pinFont=font();pinFont.setPointSizeF(pinFont.pointSizeF()*2.2);pin->setFont(pinFont);pin->setAlignment(Qt::AlignCenter);pin->setAccessibleName("本次配对码");layout->addWidget(pin);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Cancel)->setText("取消");
        auto *pair=buttons->addButton("开始配对",QDialogButtonBox::ActionRole);auto *verify=buttons->addButton("验证已有配对",QDialogButtonBox::ActionRole);layout->addWidget(buttons);
        auto *discovery=new Discovery(dialog);
        auto pending=std::make_shared<Device>();auto active=std::make_shared<bool>(false);
        connect(nearby,&QPushButton::clicked,dialog,[=]{nearby->setEnabled(false);found->clear();description->setText("正在查找附近电脑…");discovery->start();});
        connect(discovery,&Discovery::completed,dialog,[=](const QVector<DiscoveredDevice> &devices,const QString &error){
            nearby->setEnabled(!*active);found->clear();for(const auto &device:devices){auto *item=new QListWidgetItem(device.name+" · "+device.address,found);item->setData(Qt::UserRole,device.address);item->setData(Qt::UserRole+1,device.name);}found->setVisible(!devices.isEmpty());
            if(!*active)description->setText(!error.isEmpty()?error:devices.isEmpty()?"未发现附近电脑。可填写已知地址。":"选择一台电脑后核对名称与地址；仍需配对授权。");
        });
        connect(found,&QListWidget::itemClicked,dialog,[=](QListWidgetItem *item){name->setText(item->data(Qt::UserRole+1).toString());address->setText(item->data(Qt::UserRole).toString());});
        const auto run=[=](bool firstPair){
            try{
                auto initial=Settings::profile("balanced").record;initial["bitrate_kbps"]=20000;
                *pending=Device::fromRecord({{"name",name->text()},{"address",address->text()},{"profile","balanced"},{"settings",initial}});
                for(const auto &existing:m_store.devices())if(existing.address==pending->address)throw Error("设备地址已经存在。");
                discovery->cancel();*active=true;pin->clear();pin->hide();
                for(auto *control:QVector<QWidget*>{name,address,pair,verify,nearby,found})control->setEnabled(false);
                if(firstPair)m_controller.pair(*pending);else m_controller.inspect(*pending);
            }catch(const std::exception &error){description->setText(QString::fromUtf8(error.what()));}
        };
        connect(pair,&QPushButton::clicked,dialog,[=]{run(true);});connect(verify,&QPushButton::clicked,dialog,[=]{run(false);});
        connect(&m_controller,&Controller::pairingPin,dialog,[=](const QString &value){if(*active){pin->setText(value);pin->show();description->setText("在被控电脑的授权界面输入此码。仅在确认是你要连接的电脑时批准。");}});
        connect(&m_controller,&Controller::notice,dialog,[=](const QString &title,const QString &detail,bool){if(*active)description->setText(title+"\n"+detail);});
        connect(&m_controller,&Controller::hostInspected,dialog,[=](const QString &peer,const Snapshot &snapshot){
            if(!*active||peer!=pending->address)return;
            try{auto record=pending->record;record["native_host_uuid"]=snapshot.uuid;m_store.add(Device::fromRecord(record));*active=false;dialog->accept();reload();}
            catch(const std::exception &error){description->setText(QString::fromUtf8(error.what()));}
        });
        connect(&m_controller,&Controller::completed,dialog,[=]{
            if(!*active)return;
            *active=false;pin->clear();pin->hide();
            for(auto *control:QVector<QWidget*>{name,address,pair,verify,nearby,found})control->setEnabled(true);
        });
        connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::reject);
        connect(dialog,&QDialog::finished,this,[=]{m_addDialog=nullptr;discovery->cancel();pin->clear();if(*active){*active=false;m_controller.cancel();}});
        dialog->open();name->setFocus();
    }
    void openDisplays() {
        if(m_picker){m_picker->raise();return;}
        auto *dialog=new QDialog(this);m_picker=dialog;dialog->setAttribute(Qt::WA_DeleteOnClose);dialog->setWindowTitle("显示器");dialog->resize(440,340);
        auto *layout=new QVBoxLayout(dialog);m_pickerStatus=new QLabel("正在读取主机屏幕…");m_pickerStatus->setTextFormat(Qt::PlainText);m_pickerStatus->setWordWrap(true);layout->addWidget(m_pickerStatus);
        m_outputs=new QListWidget; m_outputs->setAccessibleName("远程显示器");layout->addWidget(m_outputs);
        auto *buttons=new QDialogButtonBox(QDialogButtonBox::Close);auto *refresh=buttons->addButton("刷新",QDialogButtonBox::ActionRole);layout->addWidget(buttons);
        connect(refresh,&QPushButton::clicked,this,[this]{m_controller.displays("read_displays");});
        connect(buttons,&QDialogButtonBox::rejected,dialog,&QDialog::reject);
        const auto choose=[this](QListWidgetItem *item){if(!m_outputs->isEnabled())return;m_outputs->setEnabled(false);m_pickerStatus->setText("等待主机确认…");m_controller.displays("switch_display",item->data(Qt::UserRole).toString());};
        connect(m_outputs,&QListWidget::itemActivated,this,choose);
        connect(m_outputs,&QListWidget::itemClicked,this,choose);
        connect(dialog,&QDialog::finished,this,[this]{m_picker=nullptr;m_controller.displays("close_displays");});
        dialog->open();m_controller.displays("read_displays");
    }
    DeviceStore m_store;Controller m_controller;QVector<Device> m_rows;
    QListWidget *m_devices;QSplitter *m_splitter;
    QBoxLayout *m_heading,*m_headerActions;
    QBoxLayout *m_actions=nullptr,*m_deviceActions=nullptr;
    QScrollArea *m_scroll=nullptr;QLabel *m_noticeIcon=nullptr;
    QLabel *m_headingTitle,*m_hostStatus;
    QPushButton *m_hostButton;
    QLabel *m_name,*m_address,*m_summary,*m_status,*m_detail;
    QPushButton *m_refresh,*m_connect,*m_check,*m_cancel,*m_save,*m_displays,*m_add,*m_rename,*m_remove,*m_advancedButton,*m_diagnostics;
    QComboBox *m_resolution,*m_fps,*m_bitrate,*m_apps;
    QPointer<QDialog> m_picker;QListWidget *m_outputs=nullptr;QLabel *m_pickerStatus=nullptr;
    QPointer<QDialog> m_closeDialog;
    QPointer<QDialog> m_addDialog;
    QPointer<AdvancedSettingsDialog> m_advanced;
    QPointer<QDialog> m_diagnosticDialog;QString m_fullError;
    HostPanel *m_host=nullptr;
    bool m_closing=false;
    bool m_exitAccepted=false;
    bool m_connectAttempt=false,m_retryConnect=false,m_operationError=false,m_stopping=false,m_rendered=false;
};
}
int main(int argc,char **argv) {
    if(argc>1 && QByteArray(argv[1])=="--native-host-child"){::umask(0077);return superviseNative(argc-2,argv+2);}
    if(argc>1 && QByteArray(argv[1])=="--native-child")return superviseNative(argc-2,argv+2);
    QApplication application(argc,argv);QApplication::setApplicationName("farloom");
    QApplication::setApplicationDisplayName("远岚");QGuiApplication::setDesktopFileName("farloom");
    QCommandLineParser parser;parser.setApplicationDescription("远岚原生控制台开发版本");parser.addHelpOption();
    auto config=qEnvironmentVariable("XDG_CONFIG_HOME");if(config.isEmpty()||!QDir::isAbsolutePath(config))config=QDir::homePath()+"/.config";
    parser.addOption({"devices","设备库文件","path",config+"/farloom/devices.json"});
    parser.addOption({"no-host","仅作为控制端启动，不自动准备本机被控服务（也适用于隔离界面诊断）"});
    auto runtime=qEnvironmentVariable("FARLOOM_RUNTIME","/opt/farloom");
    parser.addOption({"client","经过核实的原生桥启动器","path",runtime+"/bin/client"});parser.process(application);
    Console window(parser.value("devices"),parser.value("client"),!parser.isSet("no-host"));window.show();return application.exec();
}
