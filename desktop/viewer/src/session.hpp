// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "decoder.hpp"
#include "input.hpp"
#include "ipc.hpp"
#include <csignal>
#include <opus_multistream.h>
#include <vector>

namespace viewer {
extern volatile sig_atomic_t interrupted;
class Audio {
public:
    explicit Audio(bool enabled) : enabled_(enabled) {}
    ~Audio() { cleanup(); }
    int init(const OPUS_MULTISTREAM_CONFIGURATION&);
    void sample(const char*, int);
    bool setEnabled(bool);
    void cleanup();
    std::atomic<bool> failed{false};
private:
    bool openDevice();
    std::mutex mutex_;
    bool enabled_;
    OPUS_MULTISTREAM_CONFIGURATION config_{};
    OpusMSDecoder* decoder_=nullptr;
    SDL_AudioDeviceID device_=0;
    std::vector<float> pcm_;
};

class Session {
public:
    Session(const StartConfig&, PipeReader&, EventWriter&);
    ~Session();
    int run();
private:
    void event(std::string_view, Json fields=Json::object());
    void control(const Control&);
    void sdlEvent(const SDL_Event&);
    void fenceInput();
    void stop(std::string reason, bool failure=false);
    void cleanup();
    bool present(AVFrame*);
    Viewport viewport() const;
    Json negotiated() const;
    static Session* active_;
    static int setupVideo(int,int,int,int,void*,int);
    static int submitVideo(PDECODE_UNIT);
    static void stopVideo();
    static void cleanupVideo();
    static int initAudio(int,const POPUS_MULTISTREAM_CONFIGURATION,void*,int);
    static void sampleAudio(char*,int);
    static void cleanupAudio();
    static void stageStarting(int);
    static void stageFailed(int,int);
    static void discardLog(const char*,...);
    static void connectionStarted();
    static void connectionTerminated(int);
    const StartConfig& config_;
    PipeReader& reader_;
    EventWriter& writer_;
    Decoder decoder_;
    Audio audio_;
    MoonlightInputSink sink_;
    Input input_;
    SDL_Window* window_=nullptr;
    SDL_Renderer* renderer_=nullptr;
    SDL_Texture* texture_=nullptr;
    bool sdlInitialized_=false, connectedEvent_=false, rendered_=false, closePending_=false;
    bool failed_=false, cleaned_=false;
    std::string reason_, rendererName_;
    uint64_t sequence_=0, renderedFrames_=0, sampleSequence_=0;
    int64_t lastStatsMs_=0, connectedAtMs_=0;
    uint64_t lastRendered_=0, lastDecoded_=0, lastSubmitted_=0, lastSuperseded_=0;
    std::thread connection_;
    std::atomic<bool> stopping_{false}, startDone_{false}, connected_{false}, terminated_{false};
    std::atomic<int> startResult_{-1}, terminationCode_{0}, stageError_{0};
};
} // namespace viewer
