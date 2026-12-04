#include "studiomodel.h"

#include <QDir>
#include <initializer_list>
#include <utility>

using FarLoom::Device;
using FarLoom::Settings;

namespace {
QString storePath(const QString &path) {
    if (!path.isEmpty()) return path;
    auto config = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (!QDir::isAbsolutePath(config)) config = QDir::homePath() + "/.config";
    return config + "/farloom/devices.json";
}

Device example(const QString &name, const QString &address, int width, int height, int fps, int kbps) {
    auto settings = Settings::profile("balanced").record;
    settings["width"] = width;
    settings["height"] = height;
    settings["fps"] = fps;
    settings["bitrate_kbps"] = kbps;
    return Device::fromRecord({{"name", name}, {"address", address}, {"settings", settings}});
}

QVariantList rates(std::initializer_list<int> presets, int saved, bool bitrate) {
    QVariantList choices;
    auto add = [&](int value, bool historical) {
        const auto label = bitrate ? QString("%1 Mbps").arg(value / 1000.0) : QString("%1 fps").arg(value);
        choices.append(QVariantMap{{"label", historical ? label + "（历史）" : label}, {"value", value},
                                   {"historical", historical}});
    };
    bool found = false;
    for (const int value : presets) {
        add(value, false);
        found |= saved == value;
    }
    if (saved && !found) add(saved, true);
    return choices;
}
}

StudioModel::StudioModel(const QString &devicesPath, bool demo, QObject *parent)
    : QObject(parent), m_demo(demo), m_store(demo ? QString() : storePath(devicesPath)) {
    if (demo) {
        m_devices = {example("设计工作站", "studio-demo.local", 1920, 1080, 60, 20000),
                     example("书房电脑", "desk-demo.local", 1600, 900, 75, 18500)};
    }
    refresh();
}

const Device *StudioModel::selected() const {
    return m_selected < 0 || m_selected >= m_devices.size() ? nullptr : &m_devices.at(m_selected);
}

Device StudioModel::currentForSession() const {
    if (m_demo || editing() || !selected()) throw FarLoom::Error("请先选择一台已保存的设备。");
    for (const auto &device : m_store.devices())
        if (device.address == selected()->address && device.record == selected()->record) return device;
    throw FarLoom::Error("设备记录已改变，请关闭连接面板并刷新设备库。");
}

void StudioModel::requireNewAddress(const QString &address) const {
    if (m_demo || editing()) throw FarLoom::Error("当前模式不能添加设备。");
    for (const auto &device : m_store.devices())
        if (device.address == address) throw FarLoom::Error("设备地址已经保存，请从设备库打开。");
}

bool StudioModel::selectSavedAddress(const QString &address) {
    for (int index = 0; index < m_devices.size(); ++index) {
        if (m_devices.at(index).address != address) continue;
        if (!selectDevice(index)) throw FarLoom::Error("当前无法选择设备。");
        currentForSession();
        return true;
    }
    return false;
}

void StudioModel::rememberAuthenticated(const Device &device, const QString &uuid) {
    requireNewAddress(device.address);
    auto record = device.record;
    record["native_host_uuid"] = FarLoom::text(uuid, 128, true);
    m_store.add(Device::fromRecord(record));
    if (!refresh()) throw FarLoom::Error("设备已保存，但列表未能刷新。");
    for (int index = 0; index < m_devices.size(); ++index)
        if (m_devices.at(index).address == device.address) { selectDevice(index); return; }
    throw FarLoom::Error("设备库已改变，请重新刷新。");
}

QVariantMap StudioModel::quality() const {
    if (!selected()) return {};
    const auto &settings = m_draft ? *m_draft : selected()->settings;
    return {{"width", settings.number("width")}, {"height", settings.number("height")},
            {"fps", settings.number("fps")}, {"bitrateKbps", settings.number("bitrate_kbps")},
            {"hostAudio", settings.record.value("audio_on_host").toBool()},
            {"autoBitrate", settings.record.value("auto_bitrate").toBool()},
            {"autoBitrateFloorKbps", settings.autoBitrateFloorKbps()},
            {"summary", settings.summary()}};
}

bool StudioModel::dirty() const {
    return m_draft && selected() && m_draft->record != selected()->settings.record;
}

QVariantList StudioModel::resolutions() const {
    QVariantList choices;
    bool found = false;
    auto add = [&](const QString &label, int width, int height, bool historical = false) {
        choices.append(QVariantMap{{"label", label}, {"width", width}, {"height", height}, {"historical", historical}});
        if (selected() && width == selected()->settings.number("width") && height == selected()->settings.number("height"))
            found = true;
    };
    add("720P", 1280, 720);
    add("1080P", 1920, 1080);
    add("2K", 2560, 1440);
    add("4K", 3840, 2160);
    if (selected() && !found) {
        const int width = selected()->settings.number("width"), height = selected()->settings.number("height");
        add(QString("%1 × %2（历史）").arg(width).arg(height), width, height, true);
    }
    return choices;
}

QVariantList StudioModel::frameRates() const {
    return rates({30, 60, 90, 120}, selected() ? selected()->settings.number("fps") : 0, false);
}

QVariantList StudioModel::bitrates() const {
    return rates({4000, 6000, 10000, 15000, 20000, 30000, 40000, 60000, 80000},
                 selected() ? selected()->settings.number("bitrate_kbps") : 0, true);
}

void StudioModel::setError(const QString &message) {
    if (m_error == message) return;
    m_error = message;
    emit errorChanged();
}

void StudioModel::notifySelection() {
    emit selectionChanged();
    emit choicesChanged();
    emit qualityChanged();
}

bool StudioModel::refresh() {
    if (editing() || m_sessionLocked) return false;
    const QString previous = selected() ? selected()->address : QString();
    try {
        if (!m_demo) m_devices = m_store.devices();
    } catch (const FarLoom::Error &error) {
        m_devices.clear();
        m_publicDevices.clear();
        m_selected = -1;
        setError(QString::fromUtf8(error.what()));
        emit devicesChanged();
        notifySelection();
        return false;
    }
    m_selected = m_devices.isEmpty() ? -1 : 0;
    QVariantList rows;
    rows.reserve(m_devices.size());
    for (int index = 0; index < m_devices.size(); ++index) {
        const auto &device = m_devices.at(index);
        if (device.address == previous) m_selected = index;
        auto name = device.name.simplified();
        if (name.compare(device.address, Qt::CaseInsensitive) == 0)
            name = QString("已保存的设备 %1").arg(index + 1);
        rows.append(QVariantMap{{"name", name}, {"address", device.address}});
    }
    m_publicDevices = std::move(rows);
    setError({});
    emit devicesChanged();
    notifySelection();
    return true;
}

bool StudioModel::selectDevice(int index) {
    if (editing() || m_sessionLocked || index < 0 || index >= m_devices.size()) return false;
    if (m_selected != index) {
        m_selected = index;
        setError({});
        notifySelection();
    }
    return true;
}

bool StudioModel::renameDevice(int index, const QString &name) { return changeDevice(index, name); }
bool StudioModel::removeDevice(int index) { return changeDevice(index, std::nullopt); }

bool StudioModel::changeDevice(int index, const std::optional<QString> &name) {
    if (editing() || m_sessionLocked) {
        setError("请先结束当前连接操作或画质修改，再管理设备。");
        return false;
    }
    if (index < 0 || index >= m_devices.size()) {
        setError("设备列表已改变，请刷新后重试。");
        return false;
    }
    const auto expected = m_devices.at(index);
    try {
        if (m_demo) {
            if (name) {
                auto record = expected.record;
                record["name"] = name->trimmed();
                m_devices[index] = Device::fromRecord(record);
            } else {
                m_devices.removeAt(index);
                if (m_selected > index) --m_selected;
                else if (m_selected == index) m_selected = -1;
            }
        } else if (name) m_store.rename(expected, *name);
        else m_store.remove(expected);
        return refresh();
    } catch (const FarLoom::Error &error) {
        setError(QString::fromUtf8(error.what()));
        return false;
    }
}

bool StudioModel::beginEdit() {
    if (editing() || m_sessionLocked || !selected()) return false;
    m_draft = selected()->settings;
    setError({});
    emit qualityChanged();
    return true;
}

bool StudioModel::setResolution(int width, int height) {
    if (!editing()) return false;
    const auto choices = resolutions();
    for (const auto &choice : choices) {
        const auto row = choice.toMap();
        if (row.value("width").toInt() != width || row.value("height").toInt() != height) continue;
        if (m_draft->number("width") != width || m_draft->number("height") != height) {
            m_draft->record["width"] = width;
            m_draft->record["height"] = height;
            emit qualityChanged();
        }
        return true;
    }
    return false;
}

bool StudioModel::setRate(const char *key, int value, const QVariantList &choices) {
    if (!editing()) return false;
    for (const auto &choice : choices) {
        if (choice.toMap().value("value").toInt() != value) continue;
        if (m_draft->number(key) != value) {
            if (QLatin1String(key) == QLatin1String("bitrate_kbps")) m_draft->setBitrateKbps(value);
            else m_draft->record[QLatin1String(key)] = value;
            emit qualityChanged();
        }
        return true;
    }
    return false;
}

bool StudioModel::setFps(int fps) { return setRate("fps", fps, frameRates()); }
bool StudioModel::setBitrate(int kbps) { return setRate("bitrate_kbps", kbps, bitrates()); }

bool StudioModel::setHostAudio(bool enabled) {
    if (!editing()) return false;
    if (m_draft->record.value("audio_on_host").toBool() != enabled) {
        m_draft->record["audio_on_host"] = enabled;
        emit qualityChanged();
    }
    return true;
}

bool StudioModel::setAutoBitrate(bool enabled) {
    if (!editing()) return false;
    if (m_draft->record.value("auto_bitrate").toBool() != enabled) {
        if (enabled || selected()->settings.record.contains("auto_bitrate"))
            m_draft->record["auto_bitrate"] = enabled;
        else
            m_draft->record.remove("auto_bitrate");
        emit qualityChanged();
    }
    return true;
}

bool StudioModel::applyQuality(const QJsonObject &draft) {
    const auto automatic = draft["autoBitrate"];
    if (!editing() || !draft["hostAudio"].isBool() || (!automatic.isUndefined() && !automatic.isBool())) return false;
    const int rate = draft["bitrateKbps"].toInt();
    const auto floor = draft["autoBitrateFloorKbps"];
    int floorKbps = 0;
    if (!floor.isUndefined()) {
        try {
            floorKbps = Settings::parseAutoBitrateFloor(floor, rate);
        } catch (const FarLoom::Error &) {
            return false;
        }
    }

    const auto before = *m_draft;
    if (setResolution(draft["width"].toInt(), draft["height"].toInt()) && setFps(draft["fps"].toInt()) &&
        setBitrate(rate) && setHostAudio(draft["hostAudio"].toBool()) &&
        (automatic.isUndefined() || setAutoBitrate(automatic.toBool()))) {
        if (!floor.isUndefined() && floorKbps != m_draft->autoBitrateFloorKbps())
            m_draft->record["auto_bitrate_floor_kbps"] = floorKbps;
        if (saveEdit()) return true;
    }
    *m_draft = before;
    emit qualityChanged();
    return false;
}

void StudioModel::cancelEdit() {
    if (!editing()) return;
    m_draft.reset();
    setError({});
    emit qualityChanged();
}

bool StudioModel::saveEdit() {
    if (!editing() || !selected()) return false;
    if (dirty()) {
        auto &device = m_devices[m_selected];
        try {
            if (!m_demo) m_store.saveSettings(device, *m_draft);
        } catch (const FarLoom::Error &error) {
            setError(QString::fromUtf8(error.what()));
            return false;
        }
        device.settings = *m_draft;
        device.record["settings"] = m_draft->record;
    }
    m_draft.reset();
    setError({});
    emit choicesChanged();
    emit qualityChanged();
    return true;
}
