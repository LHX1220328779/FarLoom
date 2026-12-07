// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <Limelight.h>
extern "C" {
#include <libavcodec/avcodec.h>
}
#include <atomic>
#include <cstdint>
#include <mutex>

namespace viewer {
int64_t monotonicMs();
enum class DecodeFailure { None, SizeMismatch, PixelFormat, Allocation };

// The common-C decoder thread owns AVCodecContext. The SDL thread owns rendering.
// Only one complete AVFrame may wait for presentation; no pixel bytes use IPC.
class Decoder {
public:
    Decoder(int width, int height, int format) : width_(width), height_(height), format_(format) {}
    ~Decoder();
    int setup(int format, int width, int height);
    int submit(PDECODE_UNIT);
    AVFrame* take(); // caller must av_frame_free()
    void stop() { accepting_=false; }
    void cleanup(); // after common-C decoder thread has joined
    std::atomic<uint64_t> submitted{0}, decoded{0}, superseded{0};
    std::atomic<int64_t> lastDecodedMs{0};
    std::atomic<DecodeFailure> failure{DecodeFailure::None};
private:
    int receive();
    int width_, height_, format_;
    AVCodecContext* context_ = nullptr;
    AVFrame* scratch_ = nullptr;
    AVPacket* packet_ = nullptr;
    std::atomic<bool> accepting_{false};
    std::mutex mutex_;
    AVFrame* pending_ = nullptr;
};
} // namespace viewer
