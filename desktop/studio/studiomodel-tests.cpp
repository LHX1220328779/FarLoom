#include "studiomodel.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

namespace {
QByteArray contents(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return file.readAll();
}

void write(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(file.write(bytes), static_cast<qint64>(bytes.size()));
}

QJsonObject fixture() {
    auto settings = FarLoom::Settings::profile("balanced").record;
    settings["width"] = 1600;
    settings["height"] = 900;
    settings["fps"] = 75;
    settings["bitrate_kbps"] = 18500;
    settings["future_quality_field"] = "keep-option";
    const QJsonObject first{{"name", "本地电脑"}, {"address", "10.0.0.1"}, {"native_host_uuid", "fixture-first"},
                            {"settings", settings}, {"future_device_field", "keep-this-private"}};
    const QJsonObject second{{"name", "10.0.0.2"}, {"address", "10.0.0.2"}, {"profile", "fast"}};
    return {{"version", 1}, {"future_root_field", "keep-root"}, {"devices", QJsonArray{first, second}}};
}
}

class StudioModelTests final : public QObject {
    Q_OBJECT
private slots:
    void emptyAndUnreadableNeverBecomeDevices() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("devices.json");
        StudioModel model(path);
        QVERIFY(!model.demo());
        QVERIFY(model.devices().isEmpty() && model.quality().isEmpty() && model.errorText().isEmpty());
        QCOMPARE(model.selectedIndex(), -1);
        QVERIFY(!model.beginEdit() && !model.setFps(30) && !model.saveEdit());
        QVERIFY(!QFile::exists(path) && !QFile::exists(path + ".lock"));
        const QByteArray malformed("malformed-private-fixture");
        write(path, malformed);
        QVERIFY(!model.refresh() && !model.errorText().isEmpty());
        QVERIFY(!model.errorText().contains("private"));
        QVERIFY(model.devices().isEmpty() && !model.beginEdit());
        QCOMPARE(contents(path), malformed);
        QVERIFY(!QFile::exists(path + ".lock"));
    }

    void realDraftAndGuardedSave() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("devices.json");
        auto root = fixture();
        const auto original = QJsonDocument(root).toJson();
        write(path, original);
        StudioModel model(path);
        QCOMPARE(model.devices().size(), 2);
        const QVariantMap first{{"name", "本地电脑"}, {"address", "10.0.0.1"}};
        QCOMPARE(model.devices().first().toMap(), first);
        QCOMPARE(model.devices().at(1).toMap().value("name").toString(), QString("已保存的设备 2"));
        QCOMPARE(model.selectedIndex(), 0);
        QCOMPARE(model.quality().size(), 8);
        QVERIFY(!model.quality().value("hostAudio").toBool());
        QVERIFY(!model.quality().value("autoBitrate").toBool());
        QCOMPARE(model.quality().value("autoBitrateFloorKbps").toInt(), 4000);
        QCOMPARE(model.resolutions().last().toMap().value("width").toInt(), 1600);
        QCOMPARE(model.frameRates().last().toMap().value("value").toInt(), 75);
        QCOMPARE(model.bitrates().last().toMap().value("value").toInt(), 18500);
        QVERIFY(model.beginEdit() && !model.dirty());
        QVERIFY(!model.setResolution(1600, 1080) && !model.setBitrate(12345) && !model.setFps(48));
        QVERIFY(model.setResolution(3840, 2160) && model.setFps(120));
        QCOMPARE(model.quality().value("bitrateKbps").toInt(), 18500);
        QVERIFY(model.dirty() && !model.selectDevice(1) && !model.refresh());
        QVERIFY(model.setResolution(1600, 900) && model.setFps(75) && !model.dirty());
        QVERIFY(model.setBitrate(80000) && model.setHostAudio(true));
        model.cancelEdit();
        QVERIFY(!model.quality().value("hostAudio").toBool());
        QCOMPARE(model.quality().value("bitrateKbps").toInt(), 18500);
        QVERIFY(model.beginEdit() && model.saveEdit() && !model.editing());
        QCOMPARE(contents(path), original);
        QVERIFY(!QFile::exists(path + ".lock"));
        QVERIFY(model.beginEdit() && model.setFps(90) && model.setHostAudio(true) && model.saveEdit());
        QVERIFY(model.currentForSession().settings.arguments().contains("--audio-on-host"));
        root["version"] = 2;
        auto entries = root.value("devices").toArray();
        auto device = entries.at(0).toObject();
        auto settings = device.value("settings").toObject();
        settings["fps"] = 90;
        settings["audio_on_host"] = true;
        device["settings"] = settings;
        entries[0] = device;
        root["devices"] = entries;
        QCOMPARE(FarLoom::jsonObject(contents(path)), root);
        QVERIFY(model.beginEdit() && model.setResolution(2560, 1440));
        device["native_host_uuid"] = "fixture-replacement";
        entries[0] = device;
        root["devices"] = entries;
        const auto replacement = QJsonDocument(root).toJson();
        write(path, replacement);
        QVERIFY(!model.saveEdit() && model.dirty() && !model.errorText().isEmpty());
        QCOMPARE(contents(path), replacement);
        model.cancelEdit();
        QVERIFY(model.refresh() && model.errorText().isEmpty());
        QCOMPARE(model.quality().value("width").toInt(), 1600);
    }

    void publicDeviceSnapshotFollowsRefreshOnly() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("devices.json");
        auto root = fixture();
        write(path, QJsonDocument(root).toJson());
        StudioModel model(path);
        QSignalSpy changed(&model, &StudioModel::devicesChanged);
        const auto snapshot = model.devices();
        QVERIFY(snapshot.constData() == model.devices().constData());
        QVERIFY(model.selectDevice(1) && model.beginEdit() && model.setBitrate(20000));
        QVERIFY(snapshot.constData() == model.devices().constData());
        model.cancelEdit();
        QCOMPARE(changed.size(), 0);
        auto entries = root.value("devices").toArray();
        auto renamed = entries.at(1).toObject();
        renamed["name"] = "外部新名称";
        entries[1] = renamed;
        root["devices"] = entries;
        write(path, QJsonDocument(root).toJson());
        QVERIFY(model.refresh());
        QCOMPARE(model.selectedIndex(), 1);
        const QVariantMap publicRow{{"name", "外部新名称"}, {"address", "10.0.0.2"}};
        QCOMPARE(model.devices().at(1).toMap(), publicRow);
        QCOMPARE(snapshot.at(1).toMap().value("name").toString(), QString("已保存的设备 2"));
        write(path, "invalid");
        QVERIFY(!model.refresh());
        QVERIFY(model.devices().isEmpty() && model.selectedIndex() == -1);
        QVERIFY(QFile::remove(path));
        QVERIFY(model.refresh() && model.devices().isEmpty() && model.errorText().isEmpty());
        QCOMPARE(changed.size(), 3);
    }

    void renameAndRemovePreserveIdentityAndUnknownFields() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("devices.json");
        auto root = fixture();
        write(path, QJsonDocument(root).toJson());
        const auto nativePath = temporary.filePath("Moonlight.conf");
        const QByteArray nativeIdentity("synthetic-native-identity");
        write(nativePath, nativeIdentity);
        StudioModel model(path);
        const auto original = contents(path);
        QVERIFY(!model.renameDevice(0, " ") && !model.errorText().isEmpty());
        QCOMPARE(contents(path), original);
        QVERIFY(model.renameDevice(0, "  办公电脑  "));
        root["version"] = 2;
        auto entries = root["devices"].toArray();
        auto renamed = entries[0].toObject();
        renamed["name"] = "办公电脑";
        entries[0] = renamed;
        root["devices"] = entries;
        QCOMPARE(FarLoom::jsonObject(contents(path)), root);
        QCOMPARE(model.devices()[0].toMap().value("name").toString(), QString("办公电脑"));
        QCOMPARE(model.currentForSession().record["native_host_uuid"].toString(), QString("fixture-first"));
        QCOMPARE(model.selectedIndex(), 0);
        QVERIFY(model.removeDevice(1));
        entries.removeAt(1);
        root["devices"] = entries;
        QCOMPARE(FarLoom::jsonObject(contents(path)), root);
        QCOMPARE(model.selectedIndex(), 0);
        QVERIFY(model.removeDevice(0));
        root["devices"] = QJsonArray{};
        QCOMPARE(FarLoom::jsonObject(contents(path)), root);
        QVERIFY(model.devices().isEmpty() && model.quality().isEmpty());
        QCOMPARE(model.selectedIndex(), -1);
        QCOMPARE(contents(nativePath), nativeIdentity);
    }

    void deviceManagementRejectsLocksAndStaleRecords() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("devices.json");
        auto root = fixture();
        write(path, QJsonDocument(root).toJson());
        StudioModel model(path);
        const auto original = contents(path);
        QVERIFY(!model.renameDevice(-1, "Work") && !model.removeDevice(2));
        QVERIFY(model.beginEdit());
        QVERIFY(!model.renameDevice(0, "Work") && !model.removeDevice(0));
        QCOMPARE(contents(path), original);
        model.cancelEdit();
        model.lockSession(true);
        QVERIFY(!model.renameDevice(0, "Work") && !model.removeDevice(0));
        QCOMPARE(contents(path), original);
        model.lockSession(false);
        auto entries = root["devices"].toArray();
        auto replacement = entries[0].toObject();
        replacement["native_host_uuid"] = "replacement-identity";
        entries[0] = replacement;
        root["devices"] = entries;
        write(path, QJsonDocument(root).toJson());
        const auto external = contents(path);
        QVERIFY(!model.renameDevice(0, "Work") && !model.removeDevice(0));
        QVERIFY(!model.errorText().isEmpty());
        QCOMPARE(contents(path), external);
        QVERIFY(model.refresh() && model.errorText().isEmpty());
        QVERIFY(model.selectDevice(1) && model.removeDevice(0));
        QCOMPARE(model.selectedIndex(), 0);
        QCOMPARE(model.currentForSession().address, QString("10.0.0.2"));
    }

    void automaticBitrateIsAnIndependentPreference() {
        QTemporaryDir temporary;
        const auto path = temporary.filePath("devices.json");
        const auto original = QJsonDocument(fixture()).toJson();
        write(path, original);
        StudioModel model(path);
        QVERIFY(model.beginEdit() && model.setAutoBitrate(true) && model.dirty());
        QVERIFY(model.setAutoBitrate(false) && !model.dirty());
        QVERIFY(model.setAutoBitrate(true));
        model.cancelEdit();
        QCOMPARE(contents(path), original);
        QVERIFY(model.beginEdit());
        auto draft = QJsonObject::fromVariantMap(model.quality());
        draft["autoBitrate"] = true;
        draft["autoBitrateFloorKbps"] = 20000;
        QVERIFY(!model.applyQuality(draft) && !model.dirty());
        draft["autoBitrateFloorKbps"] = 10000;
        draft["width"] = 1920;
        draft["height"] = 1080;
        draft["fps"] = 91;
        QVERIFY(!model.applyQuality(draft) && !model.dirty());
        QCOMPARE(contents(path), original);
        draft["width"] = 1600;
        draft["height"] = 900;
        draft["fps"] = 75;
        QVERIFY(model.applyQuality(draft));
        StudioModel reopened(path);
        QVERIFY(reopened.quality()["autoBitrate"].toBool());
        QCOMPARE(reopened.quality()["width"].toInt(),1600);
        QCOMPARE(reopened.quality()["fps"].toInt(),75);
        QCOMPARE(reopened.quality()["bitrateKbps"].toInt(),18500);
        QCOMPARE(reopened.currentForSession().settings.autoBitrateFloorKbps(),10000);
        QCOMPARE(reopened.quality()["autoBitrateFloorKbps"].toInt(),10000);
        QVERIFY(reopened.beginEdit() && reopened.setAutoBitrate(false) && reopened.saveEdit());
        StudioModel disabled(path);
        QVERIFY(!disabled.quality()["autoBitrate"].toBool());
        QCOMPARE(disabled.quality()["autoBitrateFloorKbps"].toInt(),10000);
        QVERIFY(disabled.beginEdit() && disabled.setBitrate(6000) && disabled.saveEdit());
        QCOMPARE(StudioModel(path).currentForSession().settings.autoBitrateFloorKbps(),6000);

        auto historical = FarLoom::Settings::profile("balanced").record;
        historical["bitrate_kbps"] = 2000;
        QCOMPARE(FarLoom::Settings::fromRecord(historical).autoBitrateFloorKbps(),2000);
    }

    void demoIsIsolatedAndVolatile() {
        QTemporaryDir temporary;
        QVERIFY(temporary.isValid());
        const auto path = temporary.filePath("devices.json");
        const QByteArray untouched("malformed-local-store");
        write(path, untouched);
        StudioModel demo(path, true);
        QVERIFY(demo.demo() && demo.errorText().isEmpty());
        QCOMPARE(demo.devices().size(), 2);
        QCOMPARE(demo.quality().value("bitrateKbps").toInt(), 20000);
        QVERIFY(demo.selectDevice(1) && demo.beginEdit() && demo.setBitrate(4000) && demo.saveEdit());
        QVERIFY(demo.refresh() && demo.selectedIndex() == 1);
        QCOMPARE(demo.quality().value("bitrateKbps").toInt(), 4000);
        StudioModel next(path, true);
        QVERIFY(next.selectDevice(1));
        QCOMPARE(next.quality().value("bitrateKbps").toInt(), 18500);
        QVERIFY(demo.renameDevice(0, "离线设备") && demo.removeDevice(1));
        QCOMPARE(demo.devices().size(), 1);
        QCOMPARE(demo.devices()[0].toMap().value("name").toString(), QString("离线设备"));
        QCOMPARE(contents(path), untouched);
        QVERIFY(!QFile::exists(path + ".lock"));
    }
};

QTEST_APPLESS_MAIN(StudioModelTests)
#include "studiomodel-tests.moc"
