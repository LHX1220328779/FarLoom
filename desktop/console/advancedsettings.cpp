#include "advancedsettings.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace FarLoom {
AdvancedSettingsDialog::AdvancedSettingsDialog(const DeviceStore &store,const Device &device,QWidget *parent)
    : QDialog(parent),m_store(store),m_device(device) {
    setWindowTitle("高级连接设置");
    setWindowModality(Qt::WindowModal);
    resize(520,580);
    setMinimumWidth(320);
    auto *layout=new QVBoxLayout(this);
    layout->setContentsMargins(20,16,20,16);
    auto *description=new QLabel(device.name+" · 保存后在下次连接时使用。");
    description->setTextFormat(Qt::PlainText);description->setWordWrap(true);
    layout->addWidget(description);
    auto *scroll=new QScrollArea;scroll->setWidgetResizable(true);scroll->setFrameShape(QFrame::NoFrame);
    auto *contents=new QWidget;auto *groups=new QVBoxLayout(contents);
    groups->setContentsMargins(0,0,4,0);groups->setSpacing(16);
    const auto form=[groups](const QString &title) {
        auto *group=new QGroupBox(title);auto *layout=new QFormLayout(group);
        layout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        layout->setRowWrapPolicy(QFormLayout::WrapLongRows);layout->setVerticalSpacing(10);
        groups->addWidget(group);return layout;
    };
    const auto choice=[this](QFormLayout *form,const QString &field,const QString &caption,
                            const QList<QPair<QString,QString>> &values) {
        auto *combo=new QComboBox;combo->setObjectName(field);combo->setAccessibleName(caption);
        for(const auto &value:values)combo->addItem(value.second,value.first);
        combo->setCurrentIndex(combo->findData(m_device.settings.record[field].toString()));
        m_choices.insert(field,combo);form->addRow(caption,combo);
    };
    auto *video=form("画质与显示");
    choice(video,"codec","视频编码",{{"auto","自动"},{"H.264","H.264"},{"HEVC","HEVC"},{"AV1","AV1"}});
    choice(video,"decoder","解码方式",{{"auto","自动"},{"hardware","硬件解码"},{"software","软件解码"}});
    choice(video,"display_mode","窗口模式",{{"fullscreen","全屏"},{"windowed","窗口"},{"borderless","无边框窗口"}});
    auto *input=form("键盘与声音");
    choice(input,"system_keys","系统快捷键",{{"never","始终留给本机"},{"fullscreen","仅全屏传给主机"},{"always","始终传给主机"}});
    choice(input,"audio_config","音频声道",{{"stereo","立体声"},{"5.1-surround","5.1 环绕声"},{"7.1-surround","7.1 环绕声"}});
    auto *playback=new QGroupBox("播放与统计");auto *checks=new QVBoxLayout(playback);
    for(const auto &entry:QList<QPair<QString,QString>>{{"frame_pacing","均匀呈现视频帧"},{"vsync","垂直同步"},
            {"audio_on_host","主机同时播放声音"},{"stats","显示实际串流统计"}}) {
        auto *check=new QCheckBox(entry.second);check->setObjectName(entry.first);check->setAccessibleName(entry.second);
        check->setChecked(m_device.settings.record[entry.first].toBool());checks->addWidget(check);m_toggles.insert(entry.first,check);
    }
    groups->addWidget(playback);groups->addStretch();
    scroll->setWidget(contents);layout->addWidget(scroll,1);
    m_status=new QLabel;m_status->setObjectName("settingsStatus");m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);m_status->setAccessibleName("设置保存状态");m_status->hide();layout->addWidget(m_status);
    auto *buttons=new QDialogButtonBox(QDialogButtonBox::Save|QDialogButtonBox::Cancel);
    m_apply=buttons->button(QDialogButtonBox::Save);m_apply->setText("保存");m_apply->setObjectName("saveSettings");
    buttons->button(QDialogButtonBox::Cancel)->setText("取消");layout->addWidget(buttons);
    connect(buttons,&QDialogButtonBox::accepted,this,&AdvancedSettingsDialog::accept);
    connect(buttons,&QDialogButtonBox::rejected,this,&AdvancedSettingsDialog::reject);
}

void AdvancedSettingsDialog::setBusy(bool busy) {
    m_busy=busy;
    for(auto *control:m_choices)control->setEnabled(!busy);
    for(auto *control:m_toggles)control->setEnabled(!busy);
    m_apply->setEnabled(!busy);
    if(busy){m_status->setText("连接操作进行中，结束后可保存设置。");m_status->show();}
    else{m_status->clear();m_status->hide();}
}

void AdvancedSettingsDialog::accept() {
    if(m_busy)return;
    try {
        auto draft=m_device.settings.record;
        for(auto entry=m_choices.cbegin();entry!=m_choices.cend();++entry) {
            if(entry.value()->currentIndex()<0)throw Error("请选择有效的连接选项。");
            draft[entry.key()]=entry.value()->currentData().toString();
        }
        for(auto entry=m_toggles.cbegin();entry!=m_toggles.cend();++entry)
            draft[entry.key()]=entry.value()->isChecked();
        m_store.saveSettings(m_device,Settings::fromRecord(draft));
        QDialog::accept();
    }catch(const std::exception &error){m_status->setText(QString::fromUtf8(error.what()));m_status->show();}
}
}
