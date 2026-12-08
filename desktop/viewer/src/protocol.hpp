// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Limelight.h>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace viewer {
using Json = nlohmann::json;
constexpr size_t MaxStartBytes = 16384;
constexpr size_t MaxControlBytes = 131072;
constexpr size_t MaxEventBytes = 131072;
constexpr uint64_t MaxGeneration = 9007199254740991ULL;

// Native-parent-only boundary. This module performs RTSP/media/input, NOT
// pairing or HTTPS launch. The parent must bind the saved TLS leaf and UUID,
// verify pairing and app identity, obtain consent, and perform launch/resume.
// Never pass this object or AES material to a WebView, argv, file, or log.
struct HostCapabilities {
    std::vector<int> displaySlots;
    bool hostAudio=false, bitrate=false;
    static HostCapabilities parse(const Json&);
};
struct StartConfig {
    std::string requestId, hostUuid, address, appVersion, gfeVersion, rtspUrl;
    uint64_t generation = 0, consentGeneration = 0;
    int appId = 0;
    int serverCodecModes = 0;
    bool resume = false, localAudio = true;
    std::string decoder="software";
    HostCapabilities hostCapabilities;
    STREAM_CONFIGURATION stream{};
    ~StartConfig();
    static StartConfig parse(std::string_view line);
    Json requested() const;
};

struct Control {
    std::string id, command;
    uint64_t sequence = 0;
    bool value = false;
    int number=0;
    std::string text, permissionId;
    HostCapabilities hostCapabilities;
    static Control parse(std::string_view line, const StartConfig&, uint64_t lastSequence);
};

Json envelope(const StartConfig&, std::string_view event, Json fields = Json::object());
Json capabilities();
void eraseSecret(void*, size_t);
} // namespace viewer
