// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Limelight.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace viewer {
int64_t monotonicMs();
int64_t monotonicUs();
enum class DecodeFailure { None, SizeMismatch, PixelFormat, Allocation };
// A hardware frame may still require synchronization and download after receive.
struct DecodeTiming { int64_t receivedUs=0, publishedUs=0, takenUs=0; };

// The common-C decoder thread owns AVCodecContext. The SDL thread owns rendering.
// Only one complete AVFrame may wait for presentation; no pixel bytes use IPC.
class Decoder {
public:
    Decoder(int width, int height, int format,std::string preference="software") : width_(width), height_(height), format_(format),preference_(std::move(preference)) {}
    ~Decoder();
    int setup(int format, int width, int height);
    int submit(PDECODE_UNIT);
    AVFrame* take(uint64_t* decodedSequence=nullptr,DecodeTiming* timing=nullptr); // caller must av_frame_free()
    void setTraceTiming(bool enabled) {traceTiming_=enabled;} // before decoder thread starts
    bool hasPending(); // readiness only; the SDL thread still owns take()
    // Configure before the decoder thread starts; clear only after it joins.
    // Called outside the mailbox lock on an empty -> pending transition.
    void setFrameReadyCallback(void (*callback)(void*),void* context) {
        frameReady_=callback; frameReadyContext_=context;
    }
    void stop() { accepting_=false; }
    void cleanup(); // after common-C decoder thread has joined
    std::string backend() const;
    bool hardware() const {return actualHardware_;}
    bool fellBack() const {return fellBack_;}
    std::atomic<uint64_t> submitted{0}, decoded{0}, superseded{0};
    std::atomic<int64_t> lastDecodedMs{0};
    // Last DU accepted for submission, independently sampled from decode output.
    // This stream number is not an independent capture/content frame ID.
    std::atomic<uint32_t> lastSubmittedStreamFrame{0};
    std::atomic<DecodeFailure> failure{DecodeFailure::None};
private:
    int receive();
    bool open(AVHWDeviceType);
    bool softwareFallback();
    int width_, height_, format_;
    std::string preference_;
    AVPixelFormat hardwareFormat_=AV_PIX_FMT_NONE;
    AVHWDeviceType deviceType_=AV_HWDEVICE_TYPE_NONE;
    std::atomic<bool> actualHardware_{false},fellBack_{false};
    std::atomic<int> actualType_{AV_HWDEVICE_TYPE_NONE};
    AVCodecContext* context_ = nullptr;
    AVFrame* scratch_ = nullptr;
    AVPacket* packet_ = nullptr;
    std::atomic<bool> accepting_{false};
    std::mutex mutex_;
    AVFrame* pending_ = nullptr;
    uint64_t pendingSequence_=0;
    bool traceTiming_=false;
    DecodeTiming pendingTiming_{};
    void (*frameReady_)(void*) = nullptr;
    void* frameReadyContext_ = nullptr;
};
} // namespace viewer
