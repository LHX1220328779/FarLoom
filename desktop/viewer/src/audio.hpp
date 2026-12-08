// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <SDL.h>
#include <Limelight.h>
#include <opus_multistream.h>
#include <atomic>
#include <mutex>
#include <vector>
#include <string>
namespace viewer {
class Audio {
public:
    explicit Audio(bool enabled) : enabled_(enabled) {}
    ~Audio() { cleanup(); }
    int init(const OPUS_MULTISTREAM_CONFIGURATION&);
    void sample(const char*, int);
    bool setEnabled(bool);
    void deviceRemoved(SDL_AudioDeviceID);
    void maintain();
    std::string state();
    uint64_t queuedFrames() const {return queuedFrames_;}
    void cleanup();
    std::atomic<bool> failed{false};
private:
    bool openDevice();
    std::mutex mutex_;
    bool enabled_;
    bool recovering_=false;
    int64_t lastAttempt_=0;
    std::atomic<uint64_t> queuedFrames_{0};
    OPUS_MULTISTREAM_CONFIGURATION config_{};
    OpusMSDecoder* decoder_=nullptr;
    SDL_AudioDeviceID device_=0;
    std::vector<float> pcm_;
};

}
