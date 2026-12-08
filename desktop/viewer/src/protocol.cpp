// SPDX-License-Identifier: GPL-3.0-or-later
#include "protocol.hpp"
#include "text.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <limits>
#include <stdexcept>

namespace viewer {
void eraseSecret(void* data, size_t size) {
    volatile unsigned char* p = static_cast<volatile unsigned char*>(data);
    while (size--) *p++ = 0;
}
namespace {
[[noreturn]] void invalid() { throw std::runtime_error("Invalid or unsupported viewer request"); }
Json parseObject(std::string_view line, size_t limit) {
    if (line.empty() || line.size() > limit) invalid();
    // Reject duplicate keys and pathological nesting before consuming values.
    std::array<std::vector<std::string>, 10> names;
    bool bad = false;
    auto cb = [&](int depth, Json::parse_event_t event, Json& value) {
        if (depth < 0 || depth >= 9) { bad = true; return false; }
        if (event == Json::parse_event_t::object_start) names[size_t(depth + 1)].clear();
        if (event == Json::parse_event_t::key) {
            auto& keys = names[size_t(depth)];
            const auto key = value.get<std::string>();
            if (std::find(keys.begin(), keys.end(), key) != keys.end()) bad = true;
            keys.push_back(key);
        }
        return true;
    };
    auto j = Json::parse(line.begin(), line.end(), cb, false);
    if (bad || j.is_discarded() || !j.is_object()) invalid();
    return j;
}
void keys(const Json& j, std::initializer_list<const char*> allowed) {
    if (!j.is_object() || j.size() != allowed.size()) invalid();
    for (const auto* key : allowed) if (!j.contains(key)) invalid();
}
void optionalKeys(const Json& j,std::initializer_list<const char*> required,std::initializer_list<const char*> optional) {
    if(!j.is_object()) invalid();
    for(const auto* key:required) if(!j.contains(key)) invalid();
    for(auto it=j.begin();it!=j.end();++it)
        if(std::find(required.begin(),required.end(),it.key())==required.end() &&
           std::find(optional.begin(),optional.end(),it.key())==optional.end()) invalid();
}
std::string fieldText(const Json& j, const char* key, size_t max, bool empty = false) {
    if (!j.contains(key) || !j.at(key).is_string()) invalid();
    auto v = j.at(key).get<std::string>();
    if ((!empty && v.empty()) || v.size() > max ||
        std::any_of(v.begin(), v.end(), [](unsigned char c) { return c < 32 || c == 127; })) invalid();
    return v;
}
int64_t integer(const Json& j, const char* key, int64_t low, int64_t high) {
    if (!j.contains(key) || !j.at(key).is_number_integer()) invalid();
    if (j.at(key).is_number_unsigned() && j.at(key).get<uint64_t>() > uint64_t(INT64_MAX)) invalid();
    auto v = j.at(key).get<int64_t>();
    if (v < low || v > high) invalid();
    return v;
}
bool boolean(const Json& j, const char* key) {
    if (!j.contains(key) || !j.at(key).is_boolean()) invalid();
    return j.at(key).get<bool>();
}
void hex16(const Json& j, const char* key, char* out) {
    auto v = fieldText(j, key, 32);
    if (v.size() != 32) invalid();
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        invalid();
    };
    for (size_t i = 0; i < 16; ++i) out[i] = char(nibble(v[2*i]) * 16 + nibble(v[2*i+1]));
    eraseSecret(v.data(), v.size());
}
void checkVersion(const Json& j) {
    if (fieldText(j, "protocol", 64) != "farloom-noqt-viewer" || integer(j, "protocol_version", 1, 1) != 1) invalid();
}
} // namespace
HostCapabilities HostCapabilities::parse(const Json& j) {
    keys(j,{"display_slots","host_audio","bitrate"});
    HostCapabilities caps;
    caps.hostAudio=boolean(j,"host_audio"); caps.bitrate=boolean(j,"bitrate");
    if(!j.at("display_slots").is_array() || j.at("display_slots").size()>12) invalid();
    for(const auto& v:j.at("display_slots")) {
        if(!v.is_number_integer() || v<0 || v>11) invalid();
        const int slot=v.get<int>();
        if(std::find(caps.displaySlots.begin(),caps.displaySlots.end(),slot)!=caps.displaySlots.end()) invalid();
        caps.displaySlots.push_back(slot);
    }
    return caps;
}
StartConfig::~StartConfig() {
    eraseSecret(stream.remoteInputAesKey, 16);
    eraseSecret(stream.remoteInputAesIv, 16);
}
StartConfig StartConfig::parse(std::string_view line) {
    auto j = parseObject(line, MaxStartBytes);
    optionalKeys(j, {"protocol", "protocol_version", "command", "request_id", "generation", "authorization", "server", "stream"},{"host_capabilities"});
    checkVersion(j);
    StartConfig c;
    const auto command = fieldText(j, "command", 16);
    if (command != "start" && command != "resume") invalid();
    c.resume = command == "resume";
    c.requestId = fieldText(j, "request_id", 128);
    c.generation = uint64_t(integer(j, "generation", 1, MaxGeneration));
    if(j.contains("host_capabilities")) c.hostCapabilities=HostCapabilities::parse(j.at("host_capabilities"));
    const auto& a = j.at("authorization");
    keys(a, {"host_uuid", "app_id", "consent_generation", "paired", "tls_pin_verified"});
    c.hostUuid = fieldText(a, "host_uuid", 128);
    c.appId = int(integer(a, "app_id", INT32_MIN, INT32_MAX));
    if (c.appId == 0 || !boolean(a, "paired") || !boolean(a, "tls_pin_verified")) invalid();
    c.consentGeneration = uint64_t(integer(a, "consent_generation", 1, MaxGeneration));
    const auto& s = j.at("server");
    keys(s, {"address", "app_version", "gfe_version", "rtsp_session_url", "codec_support"});
    c.address = fieldText(s, "address", 253);
    if (c.address.find_first_of(" /\\?#@") != std::string::npos) invalid();
    c.appVersion = fieldText(s, "app_version", 64);
    // Sunshine advertises 7.1.431.-1. Preserve its signed build component;
    // common-C consumes that exact value with strtol, not a fabricated zero.
    size_t begin = 0;
    for (int component = 0; component < 4; ++component) {
        const auto dot = c.appVersion.find('.', begin);
        const auto end = dot == std::string::npos ? c.appVersion.size() : dot;
        if ((component < 3) != (dot != std::string::npos) || end == begin) invalid();
        int value = 0;
        const auto parsed = std::from_chars(c.appVersion.data() + begin, c.appVersion.data() + end, value);
        if (parsed.ec != std::errc() || parsed.ptr != c.appVersion.data() + end || (component < 3 && value < 0)) invalid();
        begin = end + 1;
    }
    c.gfeVersion = fieldText(s, "gfe_version", 64, true);
    c.rtspUrl = fieldText(s, "rtsp_session_url", 2048);
    if (c.rtspUrl.rfind("rtsp://", 0) != 0 && c.rtspUrl.rfind("rtspenc://", 0) != 0) invalid();
    c.serverCodecModes = int(integer(s, "codec_support", 1, INT32_MAX));
    auto& p = j.at("stream");
    optionalKeys(p, {"width", "height", "fps", "bitrate_kbps", "codec", "packet_size", "local_audio", "remote_input_key", "remote_input_iv"},{"decoder"});
    if(p.contains("decoder")) {
        c.decoder=fieldText(p,"decoder",16);
        if(c.decoder!="auto" && c.decoder!="software" && c.decoder!="vaapi" && c.decoder!="cuda") invalid();
    }
    LiInitializeStreamConfiguration(&c.stream);
    c.stream.width = int(integer(p, "width", 2, 7680));
    c.stream.height = int(integer(p, "height", 2, 4320));
    if (!((c.stream.width == 1920 && c.stream.height == 1080) ||
          (c.stream.width == 2560 && c.stream.height == 1440) ||
          (c.stream.width == 3840 && c.stream.height == 2160)))
        throw std::runtime_error("Select 1080P, 2K or 4K in quality settings and apply before connecting");
    if ((c.stream.width | c.stream.height) & 1) invalid();
    c.stream.fps = int(integer(p, "fps", 1, 120));
    c.stream.bitrate = int(integer(p, "bitrate_kbps", 1000, 150000));
    c.stream.packetSize = int(integer(p, "packet_size", 512, 1024));
    c.stream.streamingRemotely = STREAM_CFG_REMOTE;
    c.stream.audioConfiguration = AUDIO_CONFIGURATION_STEREO;
    c.stream.encryptionFlags = ENCFLG_ALL;
    c.stream.colorSpace = COLORSPACE_REC_709;
    c.stream.colorRange = COLOR_RANGE_LIMITED;
    const auto codec = fieldText(p, "codec", 16);
    if (codec == "h264" && (c.serverCodecModes & SCM_H264)) c.stream.supportedVideoFormats = VIDEO_FORMAT_H264;
    else if (codec == "hevc" && (c.serverCodecModes & SCM_HEVC)) c.stream.supportedVideoFormats = VIDEO_FORMAT_H265;
    else invalid();
    c.localAudio = boolean(p, "local_audio");
    hex16(p, "remote_input_key", c.stream.remoteInputAesKey);
    hex16(p, "remote_input_iv", c.stream.remoteInputAesIv);
    // The protocol defines rikeyid as the first four IV bytes, big-endian.
    for (size_t i = 4; i < 16; ++i) if (c.stream.remoteInputAesIv[i] != 0) invalid();
    for (const auto* key : {"remote_input_key", "remote_input_iv"}) {
        auto& secret = p.at(key).get_ref<std::string&>();
        eraseSecret(secret.data(), secret.size());
    }
    return c;
}
Json StartConfig::requested() const {
    return {{"width", stream.width}, {"height", stream.height}, {"fps", stream.fps},
            {"bitrate_kbps", stream.bitrate}, {"codec", stream.supportedVideoFormats == VIDEO_FORMAT_H264 ? "h264" : "hevc"},
            {"decoder_preference", decoder}, {"hdr", false}, {"chroma", "420"}, {"local_audio", localAudio}};
}
Control Control::parse(std::string_view line, const StartConfig& c, uint64_t last) {
    const auto j = parseObject(line, MaxControlBytes);
    checkVersion(j);
    Control result;
    result.command = fieldText(j, "command", 64);
    const bool hasValue = result.command == "set_input_inhibited" || result.command == "set_local_audio" || result.command=="set_text_input" || result.command=="set_host_audio";
    const bool clipboard=result.command=="clipboard_read" || result.command=="clipboard_write";
    const bool hasText=result.command=="text_input" || result.command=="clipboard_write";
    optionalKeys(j,{"protocol","protocol_version","request_id","generation","consent_generation","sequence","control_id","command"},
        {"value","text","permission_id","slot","percent","host_capabilities"});
    const bool hasSlot=result.command=="switch_display", hasPercent=result.command=="set_bitrate", hasCaps=result.command=="update_host_capabilities";
    if(j.contains("value")!=hasValue || j.contains("text")!=hasText || j.contains("permission_id")!=clipboard ||
       j.contains("slot")!=hasSlot || j.contains("percent")!=hasPercent || j.contains("host_capabilities")!=hasCaps) invalid();
    if (fieldText(j, "request_id", 128) != c.requestId || uint64_t(integer(j, "generation", 1, MaxGeneration)) != c.generation ||
        uint64_t(integer(j, "consent_generation", 1, MaxGeneration)) != c.consentGeneration) invalid();
    result.id = fieldText(j, "control_id", 128);
    result.sequence = uint64_t(integer(j, "sequence", 1, MaxGeneration));
    if (result.sequence <= last) invalid();
    if (hasValue) result.value = boolean(j, "value");
    if(hasText) {
        if(!j.at("text").is_string()) invalid();
        result.text=j.at("text").get<std::string>();
        if(!farloom_text::valid(result.text,clipboard?farloom_text::clipboard_limit:4096,clipboard)) invalid();
    }
    if(clipboard) {result.permissionId=fieldText(j,"permission_id",128); if(!farloom_text::token(result.permissionId)) invalid();}
    if(hasSlot) result.number=int(integer(j,"slot",0,11));
    if(hasPercent) result.number=int(integer(j,"percent",1,100));
    if(hasCaps) result.hostCapabilities=HostCapabilities::parse(j.at("host_capabilities"));
    static const std::array<std::string_view, 15> allowed = {"cancel", "disconnect", "release_input", "set_input_inhibited", "set_local_audio", "focus", "confirm_close",
        "set_text_input","text_input","clipboard_read","clipboard_write","switch_display","set_host_audio","set_bitrate","update_host_capabilities"};
    if (std::find(allowed.begin(), allowed.end(), result.command) == allowed.end())
        throw std::runtime_error("Viewer command is not implemented");
    return result;
}
Json envelope(const StartConfig& c, std::string_view event, Json fields) {
    fields["protocol"] = "farloom-native";
    fields["protocol_version"] = 1;
    fields["request_id"] = c.requestId;
    fields["generation"] = c.generation;
    fields["consent_generation"] = c.consentGeneration;
    fields["event"] = event;
    fields["host_uuid"] = c.hostUuid;
    fields["app_id"] = c.appId;
    return fields;
}
Json capabilities() {
    return {{"protocol", "farloom-native"}, {"protocol_version", 1}, {"event", "capabilities"},
            {"backend", "farloom-noqt-viewer"}, {"viewer_protocol", 1}, {"development", true},
            {"requires_native_authorized_launch", true}, {"authenticated_inspect", false}, {"pair_host", false},
            {"launch_url_query_parameters", LiGetLaunchUrlQueryParameters()},
            {"codecs", {"h264", "hevc"}}, {"decoder", "ffmpeg"}, {"decoder_modes", {"software","auto","vaapi","cuda"}}, {"audio", "opus-stereo-sdl"},
            {"input", "sdl-keyboard-absolute-mouse"}, {"remote_quit", false}, {"embedded_video", false},
            {"hardware_decoder", "runtime-probed"}, {"zero_copy",false}, {"hdr", false}, {"yuv444", false}, {"av1", false},
            {"display_picker", true}, {"live_quality", true}, {"clipboard", true}, {"ime", true},
            {"host_audio_control", true}, {"host_capabilities_required",true}, {"system_shortcut_capture", false},
            {"text_limit",4096},{"clipboard_limit",farloom_text::clipboard_limit},{"native_record_limit",MaxControlBytes},
            {"clipboard_platforms",{"x11"}},{"clipboard_sync",false},
            {"controls", {"cancel", "disconnect", "release_input", "set_input_inhibited", "set_local_audio", "focus", "confirm_close",
                          "set_text_input","text_input","clipboard_read","clipboard_write","switch_display","set_host_audio","set_bitrate","update_host_capabilities"}}};
}
} // namespace viewer
