#include "model.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <algorithm>
#include <cmath>
#include <climits>
#include <limits>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FarLoom {
namespace {
constexpr auto Limit = 512 * 1024;
void require(bool condition, const char *message) { if (!condition) throw Error(QString::fromUtf8(message)); }
bool flag(const QJsonValue &value, bool expected) { return value.isBool() && value.toBool() == expected; }

// QJsonDocument validates syntax; this bounded walk additionally rejects duplicate
// object keys, including escaped spellings, before any value can drive an action.
class UniqueKeys {
public:
    explicit UniqueKeys(const QByteArray &bytes) : data(bytes) {}
    void check() { value(0); }
private:
    const QByteArray &data;
    qsizetype pos = 0;
    void spaces() { while (pos < data.size() && QByteArray(" \t\r\n").contains(data[pos])) ++pos; }
    QString string() {
        const auto start = pos++;
        while (pos < data.size()) {
            if (data[pos] == '\\') { pos += 2; continue; }
            if (data[pos++] == '"') break;
        }
        return QJsonDocument::fromJson("[" + data.mid(start, pos - start) + "]").array()[0].toString();
    }
    void value(int depth) {
        require(depth < 32, "JSON 嵌套过深");
        spaces();
        const char first = data[pos];
        if (first == '"') { string(); return; }
        if (first == '{' || first == '[') {
            ++pos; spaces();
            const char close = first == '{' ? '}' : ']';
            QSet<QString> keys;
            while (data[pos] != close) {
                if (first == '{') {
                    const auto key = string();
                    require(!keys.contains(key), "JSON 包含重复字段");
                    keys.insert(key); spaces(); ++pos;
                }
                value(depth + 1); spaces();
                if (data[pos] == ',') { ++pos; spaces(); }
            }
            ++pos;
        } else {
            while (pos < data.size() && !QByteArray(",]} \t\r\n").contains(data[pos])) ++pos;
        }
    }
};
struct Descriptor {
    int value;
    ~Descriptor() { if (value >= 0) ::close(value); }
};
QJsonObject defaults() {
    return {{"width", 1920}, {"height", 1080}, {"fps", 60}, {"bitrate_kbps", 18000},
            {"codec", "H.264"}, {"decoder", "auto"}, {"display_mode", "fullscreen"},
            {"audio_config", "stereo"}, {"system_keys", "fullscreen"}, {"frame_pacing", true},
            {"vsync", true}, {"audio_on_host", false}, {"stats", false}};
}
}

QJsonObject jsonObject(const QByteArray &data) {
    require(!data.isEmpty() && data.size() <= Limit, "JSON 记录为空或过大");
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(data, &error);
    require(error.error == QJsonParseError::NoError && document.isObject(), "JSON 记录格式无效");
    UniqueKeys(data).check();
    return document.object();
}
QString text(const QJsonValue &value, int maximum, bool token) {
    require(value.isString(), "文本字段类型无效");
    const auto result = value.toString();
    require(!result.trimmed().isEmpty() && result.toUtf8().size() <= maximum, "文本字段为空或过长");
    for (const auto character : result) {
        require(character.category() != QChar::Other_Control && character.category() != QChar::Other_Format &&
                character.category() != QChar::Other_NotAssigned, "文本字段含控制字符");
    }
    if (token) require(QRegularExpression("^[A-Za-z0-9_.:-]{1,128}$").match(result).hasMatch(), "请求或主机身份无效");
    return result;
}
int integer(const QJsonValue &value, int minimum, int maximum) {
    const double number = value.toDouble(std::numeric_limits<double>::quiet_NaN());
    require(value.isDouble() && std::isfinite(number) && std::floor(number) == number && number >= minimum && number <= maximum,
            "整数字段无效");
    return static_cast<int>(number);
}
QString requestId() { return "fl-" + QUuid::createUuid().toString(QUuid::Id128); }
QString normalizedAddress(const QString &value) {
    auto address = value.trimmed().toLower();
    if (address.endsWith('.')) address.chop(1);
    QHostAddress parsed;
    if (parsed.setAddress(address)) {
        require(parsed.protocol() == QAbstractSocket::IPv4Protocol, "当前设备库仅支持已知私网 IPv4 或名称");
        const auto ip = parsed.toIPv4Address();
        require((ip >> 24) == 10 || (ip >> 24) == 127 || (ip >> 20) == 0xac1 || (ip >> 16) == 0xc0a8 ||
                (ip >> 22) == 0x191, "请输入已知私网地址");
        return parsed.toString();
    }
    const auto labels = address.split('.');
    require(address.size() <= 253 && (labels.size() == 1 || address.endsWith(".local") || address.endsWith(".ts.net")), "请输入已知私网名称");
    bool allDigits = true;
    for (const auto &label : labels) {
        require(QRegularExpression("^[a-z0-9](?:[a-z0-9-]{0,61}[a-z0-9])?$").match(label).hasMatch(), "设备地址无效");
        allDigits &= QRegularExpression("^[0-9]+$").match(label).hasMatch();
    }
    require(!allDigits, "设备地址无效");
    return address;
}

Settings Settings::fromRecord(const QJsonObject &record) {
    const auto expected = defaults();
    for (auto it = expected.begin(); it != expected.end(); ++it) require(record.contains(it.key()), "连接设置不完整");
    for (const auto &key : {"width", "height"}) integer(record[key], 256, 8192);
    integer(record["fps"], 10, 480);
    const int bitrate = integer(record["bitrate_kbps"], 500, 500000);
    const QMap<QString, QStringList> choices = {{"codec", {"auto", "H.264", "HEVC", "AV1"}},
        {"decoder", {"auto", "hardware", "software"}}, {"display_mode", {"fullscreen", "windowed", "borderless"}},
        {"audio_config", {"stereo", "5.1-surround", "7.1-surround"}}, {"system_keys", {"never", "fullscreen", "always"}}};
    for (auto it = choices.begin(); it != choices.end(); ++it) require(record[it.key()].isString() && it.value().contains(record[it.key()].toString()), "连接选项无效");
    for (const auto &key : {"frame_pacing", "vsync", "audio_on_host", "stats"}) require(record[key].isBool(), "连接开关无效");
    require(!record.contains("auto_bitrate") || record["auto_bitrate"].isBool(), "自动码率开关无效");
    parseAutoBitrateFloor(record["auto_bitrate_floor_kbps"], bitrate);
    return {record};
}
int Settings::parseAutoBitrateFloor(const QJsonValue &value, int ceilingKbps) {
    return value.isUndefined() ? std::min(4000, ceilingKbps) : integer(value, 1, ceilingKbps);
}
int Settings::autoBitrateFloorKbps() const {
    return parseAutoBitrateFloor(record["auto_bitrate_floor_kbps"], number("bitrate_kbps"));
}
void Settings::setBitrateKbps(int kbps) {
    record["bitrate_kbps"] = kbps;
    if (record.value("auto_bitrate_floor_kbps").toInt() > kbps)
        record["auto_bitrate_floor_kbps"] = kbps;
}
Settings Settings::profile(const QString &profile) {
    auto record = defaults();
    const QMap<QString, QVector<int>> values = {{"balanced", {1920,1080,60,18000}}, {"fast", {1920,1080,120,32000}},
        {"quality", {2560,1440,60,35000}}, {"ultra", {2560,1440,120,50000}}, {"uhd", {3840,2160,60,80000}}, {"relay", {1280,720,30,4000}}};
    require(values.contains(profile), "未知历史画质档位");
    const auto value = values[profile];
    const QStringList keys = {"width", "height", "fps", "bitrate_kbps"};
    for (int i = 0; i < keys.size(); ++i) record[keys[i]] = value[i];
    if (profile != "balanced" && profile != "relay") record["codec"] = "auto";
    return {record};
}
QStringList Settings::arguments() const {
    QStringList result = {"--resolution", QString::number(number("width")) + "x" + QString::number(number("height")),
        "--fps", QString::number(number("fps")), "--bitrate", QString::number(number("bitrate_kbps")),
        "--video-codec", record["codec"].toString(), "--video-decoder", record["decoder"].toString(),
        "--display-mode", record["display_mode"].toString(), "--audio-config", record["audio_config"].toString(),
        "--capture-system-keys", record["system_keys"].toString()};
    for (const auto &pair : QVector<QPair<QString,QString>>{{"frame_pacing","frame-pacing"}, {"vsync","vsync"},
            {"audio_on_host","audio-on-host"}, {"stats","performance-overlay"}})
        result << "--" + QString(record[pair.first].toBool() ? "" : "no-") + pair.second;
    return result << "--absolute-mouse" << "--no-quit-after";
}
QString Settings::summary() const { return QString("%1 × %2  ·  %3 fps  ·  %4 Mbps").arg(number("width")).arg(number("height")).arg(number("fps")).arg(number("bitrate_kbps") / 1000.0); }
Device Device::fromRecord(const QJsonObject &record) {
    if(record.contains("native_host_uuid"))text(record["native_host_uuid"],128,true);
    const auto name = text(record["name"], 256).trimmed();
    require(name.size() <= 64, "设备名称过长");
    const auto address = normalizedAddress(text(record["address"]));
    const auto profile = record["profile"].isUndefined() ? QString("balanced") : text(record["profile"]);
    auto settings = Settings::profile(profile);
    if (record.contains("settings")) { require(record["settings"].isObject(), "连接设置无效"); settings = Settings::fromRecord(record["settings"].toObject()); }
    return {record, name, address, settings};
}
DeviceStore::DeviceStore(QString path) : m_path(std::move(path)) {}
QJsonObject DeviceStore::read() const {
    QFile file(m_path);
    if (!file.exists()) return {{"version",1},{"devices",QJsonArray{}}};
    require(file.open(QIODevice::ReadOnly), "无法读取设备库");
    const auto root = jsonObject(file.read(Limit + 1));
    integer(root["version"], 1, 2);
    require(root["devices"].isArray(), "设备库格式无效");
    QSet<QString> addresses;
    for (const auto &entry : root["devices"].toArray()) {
        require(entry.isObject(), "设备库条目无效");
        const auto device = Device::fromRecord(entry.toObject());
        require(!addresses.contains(device.address), "设备库含重复地址"); addresses.insert(device.address);
    }
    return root;
}
QVector<Device> DeviceStore::devices() const {
    QVector<Device> result;
    for (const auto &entry : read()["devices"].toArray()) result << Device::fromRecord(entry.toObject());
    return result;
}
void DeviceStore::saveSettings(const Device &expected, const Settings &settings) const {
    Settings::fromRecord(settings.record);
    mutate([&](QJsonObject &root){
        auto entries=root["devices"].toArray();bool found=false;
        for(qsizetype i=0;i<entries.size();++i){
            const auto current=Device::fromRecord(entries[i].toObject());
            if(current.address!=expected.address)continue;
            require(current.record==expected.record,"设备已在其他窗口改变，请刷新后重试");
            auto record=current.record;record["settings"]=settings.record;entries[i]=record;found=true;
        }
        require(found,"设备已被移除，请刷新列表");root["devices"]=entries;
    });
}
void DeviceStore::add(const Device &device) const {
    const auto valid=Device::fromRecord(device.record);
    mutate([&](QJsonObject &root){
        auto entries=root["devices"].toArray();
        for(const auto &entry:entries)require(Device::fromRecord(entry.toObject()).address!=valid.address,"设备地址已存在，请刷新列表");
        entries.append(valid.record);root["devices"]=entries;
    });
}
void DeviceStore::rename(const Device &expected, const QString &name) const {
    auto renamed = expected.record;
    renamed["name"] = name.trimmed();
    const auto valid = Device::fromRecord(renamed);
    mutate([&](QJsonObject &root) {
        auto entries = root["devices"].toArray();
        bool found = false;
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto current = Device::fromRecord(entries[i].toObject());
            if (current.address != expected.address) continue;
            require(current.record == expected.record,"设备已在其他窗口改变，请刷新后重试");
            entries[i] = valid.record; found = true;
        }
        require(found,"设备已被移除，请刷新列表");
        root["devices"] = entries;
    });
}
void DeviceStore::remove(const Device &expected) const {
    mutate([&](QJsonObject &root) {
        const auto entries = root["devices"].toArray();
        QJsonArray kept;
        bool found = false;
        for (const auto &entry : entries) {
            const auto current = Device::fromRecord(entry.toObject());
            if (current.address != expected.address) { kept.append(entry); continue; }
            require(current.record == expected.record,"设备已在其他窗口改变，请刷新后重试");
            found = true;
        }
        require(found,"设备已被移除，请刷新列表");
        root["devices"] = kept;
    });
}
void DeviceStore::mutate(const std::function<void(QJsonObject &)> &change) const {
    const auto directory = QFileInfo(m_path).absolutePath();
    const bool existed = QDir(directory).exists();
    require(QDir().mkpath(directory), "无法创建配置目录");
    if (!existed) require(QFile::setPermissions(directory,QFile::ReadOwner|QFile::WriteOwner|QFile::ExeOwner), "无法保护配置目录权限");
    Descriptor lock{::open(QFile::encodeName(m_path + ".lock"), O_CREAT | O_RDWR | O_NOFOLLOW | O_CLOEXEC, 0600)};
    require(lock.value >= 0 && ::flock(lock.value, LOCK_EX | LOCK_NB) == 0, "设备库正在由其他窗口更新，请刷新后重试");
    auto root=read();change(root);root["version"]=2;
    QSaveFile output(m_path); output.setDirectWriteFallback(false);
    require(output.open(QIODevice::WriteOnly), "无法保存设备设置");
    require(output.setPermissions(QFile::ReadOwner | QFile::WriteOwner), "无法保护配置文件权限");
    const auto bytes = QJsonDocument(root).toJson();
    require(output.write(bytes) == bytes.size() && output.flush() && ::fsync(output.handle()) == 0, "设备设置写入失败");
    require(output.commit(), "设备设置替换失败");
    Descriptor dir{::open(QFile::encodeName(directory), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    require(dir.value >= 0 && ::fsync(dir.value) == 0, "设置已写入，但目录同步失败，请重新读取确认");
}

Snapshot Snapshot::fromEvent(const QJsonObject &event, const QString &expectedUuid) {
    Snapshot result; result.uuid = text(event["host_uuid"], 128, true); result.name = text(event["name"], 512);
    require(expectedUuid.isEmpty() || result.uuid.compare(expectedUuid, Qt::CaseInsensitive) == 0, "主机身份改变，未继续连接");
    result.current = integer(event["current_app_id"], INT_MIN, INT_MAX);
    require(event["state"] == "inspected" && flag(event["paired"], true) && flag(event["tls_pin_verified"], true) &&
            event["host_state"] == (result.current ? "busy" : "ready") &&
            event["hidden_source"] == "saved_native_client_preferences" && event["direct_launch_source"] == "saved_native_client_preferences" &&
            event["server_codec_modes_known"].isBool(), "主机认证状态不完整");
    if (event["server_codec_modes_known"].toBool()) integer(event["server_codec_modes"], INT_MIN, INT_MAX);
    else require(event["server_codec_modes"].isNull(), "主机编码能力来源不明确");
    require(event["application_catalog"].isArray() && event["application_catalog"].toArray().size() <= 2048, "应用目录无效或过大");
    QSet<int> identifiers;
    for (const auto &entry : event["application_catalog"].toArray()) {
        require(entry.isObject(), "应用目录条目无效"); const auto object = entry.toObject();
        require(object.size() == 5 && object["hdr"].isBool() && object["hidden"].isBool() && object["direct_launch"].isBool(), "应用状态不完整");
        const int id = integer(object["id"], INT_MIN, INT_MAX);
        require(id && !identifiers.contains(id), "应用 ID 无效或重复"); identifiers.insert(id);
        result.apps << App{id, text(object["name"], 512)};
    }
    return result;
}
App Snapshot::desktop() const {
    QVector<App> matches; for (const auto &app : apps) if (app.name.toLower() == "desktop" || app.name == "桌面") matches << app;
    require(matches.size() == 1, "未找到唯一桌面应用，请在现有产品的应用目录中选择"); return matches[0];
}
App Snapshot::active() const { for (const auto &app : apps) if (app.id == current) return app; throw Error("当前活动应用不在目录中，未继续连接"); }
bool Snapshot::contains(const App &selected) const { for (const auto &app : apps) if (app.id == selected.id && app.name == selected.name) return true; return false; }
QJsonObject eventRecord(const QByteArray &line, const QString &token) {
    const auto event = jsonObject(line);
    require(event["protocol"] == "farloom-native" && integer(event["protocol_version"],1,1) == 1 && event["request_id"] == token,
            "原生状态的协议或请求身份不匹配");
    text(event["request_id"],128,true); text(event["state"],128,true); return event;
}
void validateCapabilities(const QJsonObject &event) {
    require(event["state"] == "capabilities" && event["native_version"] == "6.2.0" &&
            event["commands"] == QJsonArray{"capabilities","inspect","start","resume"} &&
            event["controls"] == QJsonArray{"cancel","disconnect"} &&
            event["app_id_domain"] == "signed-int32-nonzero" && event["control_transport"] == "private-stdin-pipe-jsonl" &&
            event["streaming_evidence"] == "native-render-statistics", "原生客户端能力不匹配");
    for (const auto &name : {"start_by_id","app_name_guard","resume_only","authenticated_inspect"}) require(flag(event[name],true), "原生身份保护能力缺失");
    for (const auto &name : {"atomic_session_compare","remote_quit"}) require(flag(event[name],false), "原生会话语义不匹配");
}
void validateVideo(const QJsonObject &event, const Settings &settings, bool alreadyRendered, bool resume) {
    require(event["negotiated"].isObject(), "缺少原生视频证据"); const auto video = event["negotiated"].toObject();
    require(video["fps"].isNull() && video["fps_source"] == "not_reported_by_protocol" && video["codec_source"] == "rtsp_negotiation" &&
            QStringList{"h264","hevc","av1"}.contains(video["codec"].toString()) && video["hardware_decoder"].isBool(), "视频协商格式无效");
    integer(video["video_format"],1,INT_MAX);
    const QMap<QString,QString> codecs = {{"auto","auto"},{"H.264","h264"},{"HEVC","hevc"},{"AV1","av1"}};
    const auto codec = codecs[settings.record["codec"].toString()];
    require(codec == "auto" || video["codec"] == codec, "实际编码与请求不符");
    require(settings.record["decoder"] == "auto" || video["hardware_decoder"].toBool() == (settings.record["decoder"] == "hardware"), "实际解码器与请求不符");
    const auto state = event["state"].toString();
    if (state == "video_ready") {
        require(video["width"].isNull() && video["height"].isNull() && video["dimensions_source"] == "not_yet_observed", "视频准备不能代替实际解码"); return;
    }
    require(video["dimensions_source"] == "decoded_avframe" && integer(video["width"],256,8192) == settings.number("width") &&
            integer(video["height"],256,8192) == settings.number("height"), "实际解码尺寸与请求不符");
    const QJsonObject requested{{"width",settings.number("width")},{"height",settings.number("height")},{"fps",settings.number("fps")},
        {"bitrate_kbps",settings.number("bitrate_kbps")},{"video_codec",codec}};
    require(event["requested"].isObject() && event["requested"].toObject() == requested, "原生请求参数不匹配");
    const int frames = integer(event["rendered_frames"],0,INT_MAX);
    require(state == "statistics" ? alreadyRendered : state == (resume ? "resumed" : "streaming"), "首次渲染或恢复证据缺失");
    require(frames > 0 || state == "statistics", "缺少已渲染帧");
    for (const auto &key : {"render_fps","received_fps","network_drop_pct","sample_duration_us"}) {
        const auto value = event[key]; const auto number = value.toDouble(-1);
        const double maximum = QByteArray(key) == "network_drop_pct" ? 100 : QByteArray(key) == "sample_duration_us" ? 1e12 : 10000;
        require(value.isDouble() && std::isfinite(number) && number >= 0 && number <= maximum, "原生统计数值无效");
    }
    require(event["sample_duration_us"].toDouble() > 0 && (frames == 0) == (event["render_fps"].toDouble() == 0), "原生统计窗口无效");
}
QJsonObject videoPipeline(const QJsonObject &event) {
    const auto pipeline = event["pipeline"].toObject();
    const auto numeric = [](const QJsonValue &value, double minimum, double maximum, bool whole = false) {
        const auto number = value.toDouble(-1);
        return value.isDouble() && std::isfinite(number) && minimum <= number && number <= maximum &&
               (!whole || std::trunc(number) == number);
    };
    constexpr double countMax = 4294967295.0;
    const auto count = [&](const QJsonValue &value) { return numeric(value, 0, countMax, true); };
    if (pipeline["schema_version"] != 1 || pipeline["scope"] != "native_event_window_not_end_to_end_or_scanout" ||
        !numeric(pipeline["sample_sequence"], 1, INT_MAX, true) ||
        !numeric(event["sample_duration_us"], 1, 59999999, true) ||
        pipeline["rendered_frames"] != event["rendered_frames"]) return {};
    QJsonObject safe{{"schema_version",1},{"scope",pipeline["scope"]},{"sample_sequence",pipeline["sample_sequence"]}};
    for (const auto *key : {"received_frames","decoded_frames","rendered_frames","expected_frames","network_dropped_frames","pacer_dropped_frames"}) {
        if (!count(pipeline[key])) return {};
        safe[key] = pipeline[key];
    }
    for (const auto *key : {"decode_latency_samples","host_processing_samples"})
        if (count(pipeline[key])) safe[key] = pipeline[key];
    for (const auto *key : {"reassembly_mean_ms","decode_queue_and_decode_mean_ms","pacer_queue_mean_ms","render_call_mean_ms",
                           "host_processing_mean_ms","host_processing_min_ms","host_processing_max_ms","rtt_ms","rtt_variance_ms"})
        if (pipeline[key].isNull() || numeric(pipeline[key], 0, 59999.999)) safe[key] = pipeline[key];
    const auto intervals = pipeline["render_return_intervals"].toObject();
    const auto buckets = intervals["buckets"].toArray();
    if (intervals["scope"] == "renderer_return_not_scanout_or_unique_content" &&
        intervals["bucket_width_us"] == 500 && intervals["overflow_from_us"] == 128000 &&
        buckets.size() == 256 && count(intervals["overflow_samples"]) && count(intervals["samples"])) {
        double total = intervals["overflow_samples"].toDouble();
        bool valid = true;
        for (const auto &bucket : buckets) {
            if (!count(bucket)) { valid = false; break; }
            total += bucket.toDouble();
        }
        if (valid && total == intervals["samples"].toDouble()) {
            QJsonObject histogram{{"scope",intervals["scope"]},{"bucket_width_us",500},{"buckets",buckets},
                {"overflow_from_us",128000},{"overflow_samples",intervals["overflow_samples"]},{"samples",intervals["samples"]}};
            for (const auto *key : {"max_ms","p95_upper_ms","p99_upper_ms"})
                if (intervals[key].isNull() || numeric(intervals[key], 0, 59999.999)) histogram[key] = intervals[key];
            safe["render_return_intervals"] = histogram;
        }
    }
    return safe;
}
}
