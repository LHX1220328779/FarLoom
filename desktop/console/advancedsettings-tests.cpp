#include "advancedsettings.h"
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace FarLoom;
class AdvancedSettingsTests final : public QObject {
    Q_OBJECT
    Device seed(const DeviceStore &store) {
        auto settings=Settings::profile("balanced").record;
        settings["fps"]=75;settings["bitrate_kbps"]=28500;settings["future_flag"]="keep";
        auto device=Device::fromRecord({{"name","测试电脑"},{"address","192.168.1.10"},{"profile","balanced"},
            {"settings",settings},{"future_device",QJsonObject{{"keep",true}}}});
        store.add(device);
        return store.devices().first();
    }
    QByteArray bytes(const DeviceStore &store) {
        QFile file(store.path());if(!file.open(QIODevice::ReadOnly))qFatal("fixture read");
        return file.readAll();
    }
    void choices(AdvancedSettingsDialog &dialog) {
        for(const auto &entry:QList<QPair<QString,QString>>{{"codec","HEVC"},{"decoder","hardware"},
                {"display_mode","windowed"},{"system_keys","always"},{"audio_config","5.1-surround"}}) {
            auto *combo=dialog.findChild<QComboBox*>(entry.first);QVERIFY(combo);
            const int index=combo->findData(entry.second);QVERIFY(index>=0);combo->setCurrentIndex(index);
        }
        for(const auto &key:{"frame_pacing","vsync","audio_on_host","stats"}) {
            auto *check=dialog.findChild<QCheckBox*>(key);QVERIFY(check);check->toggle();
        }
    }
private slots:
    void savePreservesLegacyAndUnknownFields() {
        QTemporaryDir temporary;DeviceStore store(temporary.filePath("devices.json"));
        const auto device=seed(store);AdvancedSettingsDialog dialog(store,device);
        QCOMPARE(dialog.findChildren<QComboBox*>().size(),5);QCOMPARE(dialog.findChildren<QCheckBox*>().size(),4);
        choices(dialog);QSignalSpy saved(&dialog,&QDialog::accepted);dialog.accept();QCOMPARE(saved.size(),1);
        const auto after=store.devices().first();
        QCOMPARE(after.settings.number("width"),1920);QCOMPARE(after.settings.number("height"),1080);
        QCOMPARE(after.settings.number("fps"),75);QCOMPARE(after.settings.number("bitrate_kbps"),28500);
        QCOMPARE(after.settings.record["future_flag"],QJsonValue("keep"));
        QCOMPARE(after.record["future_device"],device.record["future_device"]);
        QCOMPARE(after.settings.record["codec"],QJsonValue("HEVC"));
        QCOMPARE(after.settings.record["decoder"],QJsonValue("hardware"));
        QCOMPARE(after.settings.record["display_mode"],QJsonValue("windowed"));
        QCOMPARE(after.settings.record["system_keys"],QJsonValue("always"));
        QCOMPARE(after.settings.record["audio_config"],QJsonValue("5.1-surround"));
        for(const auto &key:{"frame_pacing","vsync","audio_on_host","stats"})
            QCOMPARE(after.settings.record[key].toBool(),!device.settings.record[key].toBool());
        QVERIFY(after.settings.arguments().contains("--video-codec"));
        QVERIFY(after.settings.arguments().contains("HEVC"));
        QVERIFY(after.settings.arguments().contains("--audio-on-host"));
    }
    void cancelDoesNotPersistDraft() {
        QTemporaryDir temporary;DeviceStore store(temporary.filePath("devices.json"));
        const auto device=seed(store);const auto before=bytes(store);
        AdvancedSettingsDialog dialog(store,device);choices(dialog);dialog.reject();
        QCOMPARE(bytes(store),before);
    }
    void busyCannotCommitAndPreservesDraft() {
        QTemporaryDir temporary;DeviceStore store(temporary.filePath("devices.json"));
        const auto device=seed(store);const auto before=bytes(store);
        AdvancedSettingsDialog dialog(store,device);choices(dialog);dialog.setBusy(true);
        for(auto *combo:dialog.findChildren<QComboBox*>())QVERIFY(!combo->isEnabled());
        for(auto *check:dialog.findChildren<QCheckBox*>())QVERIFY(!check->isEnabled());
        QVERIFY(!dialog.findChild<QPushButton*>("saveSettings")->isEnabled());
        dialog.accept();QCOMPARE(bytes(store),before);
        dialog.setBusy(false);QVERIFY(dialog.findChild<QPushButton*>("saveSettings")->isEnabled());
        dialog.accept();QCOMPARE(store.devices().first().settings.record["codec"],QJsonValue("HEVC"));
    }
    void concurrentChangeCannotBeOverwritten() {
        QTemporaryDir temporary;DeviceStore store(temporary.filePath("devices.json"));
        const auto device=seed(store);AdvancedSettingsDialog dialog(store,device);choices(dialog);
        store.rename(device,"另一窗口保存");const auto concurrent=bytes(store);
        QSignalSpy saved(&dialog,&QDialog::accepted);dialog.accept();
        QCOMPARE(saved.size(),0);QCOMPARE(bytes(store),concurrent);
        QVERIFY(!dialog.findChild<QLabel*>("settingsStatus")->text().isEmpty());
    }
    void compactLargeFontKeepsFieldsAndButtonsReachable() {
        QTemporaryDir temporary;DeviceStore store(temporary.filePath("devices.json"));const auto device=seed(store);
        const auto original=QApplication::font();auto large=original;large.setPointSizeF(original.pointSizeF()*1.7);
        QApplication::setFont(large);
        AdvancedSettingsDialog dialog(store,device);dialog.resize(480,520);dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        for(auto *combo:dialog.findChildren<QComboBox*>())QVERIFY(combo->width()>=combo->minimumSizeHint().width());
        for(auto *button:dialog.findChildren<QPushButton*>())QVERIFY(button->width()>=button->minimumSizeHint().width());
        if(!qEnvironmentVariable("FARLOOM_ADVANCED_PREVIEW").isEmpty())
            QVERIFY(dialog.grab().save(qEnvironmentVariable("FARLOOM_ADVANCED_PREVIEW")));
        dialog.reject();QApplication::setFont(original);
    }
};
QTEST_MAIN(AdvancedSettingsTests)
#include "advancedsettings-tests.moc"
