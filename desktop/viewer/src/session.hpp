// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "decoder.hpp"
#include "audio.hpp"
#include "clipboard_x11.h"
#include "input.hpp"
#include "ipc.hpp"
#include "transport_feedback.hpp"
#include "content_marker.hpp"
#include <csignal>
#include <opus_multistream.h>
#include <vector>
#include <set>
#include <future>
#include <array>

namespace viewer {
extern volatile sig_atomic_t interrupted;
class X11Surface;
class Session {
public:
    Session(const StartConfig&, PipeReader&, EventWriter&);
    ~Session();
    int run();
private:
#ifdef VIEWER_SESSION_INPUT_TESTS
    friend struct SessionInputContract;
#endif
    void event(std::string_view, Json fields=Json::object());
    void control(const Control&);
    void sdlEvent(const SDL_Event&);
    void fenceInput();
    void updateTextInput();
    void updateCursor();
    void updatePresentation();
    void collectClipboard();
    bool paint(uint64_t decodedSequence=0,int64_t pts=AV_NOPTS_VALUE);
    void statistics(int64_t nowMs,bool final=false);
    void stop(std::string reason, bool failure=false);
    void cleanup();
    bool present(AVFrame*,uint64_t decodedSequence,X11Surface&);
    Viewport viewport() const;
    Json negotiated() const;
    static void wakeForFrame(void*);
    static int SDLCALL observeFocusBoundary(void*, SDL_Event*);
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
    TransportFeedback transportFeedback_;
    SDL_Window* window_=nullptr;
    SDL_Renderer* renderer_=nullptr;
    SDL_Texture* texture_=nullptr;
    bool repaintPending_=false;
    int displayRefresh_=0;
    bool vsyncRequested_=false,vsyncRequestAccepted_=false;
    int textureFormat_=AV_PIX_FMT_NONE;
    Uint32 frameReadyEvent_=Uint32(-1), frameReadyWindow_=0;
    std::atomic<bool> frameWakeQueued_{false};
    SDL_threadID inputThread_=0;
    bool focusObserverInstalled_=false;
    Sint32 inputBoundary_=1;
    HostCapabilities hostCapabilities_;
    std::set<std::string> clipboardActions_;
    farloom_clipboard::X11Clipboard clipboard_;
    std::future<Json> clipboardResult_;
    std::atomic<bool> clipboardAllowed_{true};
    std::string lastAudioState_,lastDecoderState_;
    bool textInputEnabled_=false;
    bool localCursorHidden_=false;
    bool sdlInitialized_=false, connectedEvent_=false, rendered_=false, closePending_=false;
    bool failed_=false, cleaned_=false;
    std::string reason_, rendererName_;
    uint64_t sequence_=0, renderedFrames_=0, sampleSequence_=0;
    int64_t lastStatsMs_=0, connectedAtMs_=0;
    uint64_t lastRendered_=0, lastDecoded_=0, lastSubmitted_=0, lastSuperseded_=0;
    struct PresentObservation {
        uint64_t decodedSequence;
        int64_t pts,beginUs,endUs;
        bool redraw;
        ContentMarker marker;
        DecodeTiming timing;
        int64_t uploadBeginUs,presentBeginUs;
    };
    DecodeTiming currentTiming_{};
    int64_t uploadBeginUs_=0;
    std::array<PresentObservation,512> presents_{};
    size_t presentCount_=0;
    uint64_t traceOmitted_=0,paintCalls_=0,lastPaintCalls_=0,currentDecodedSequence_=0;
    int64_t currentPts_=AV_NOPTS_VALUE,lastStatsUs_=0,lastPresentUs_=0;
    ContentMarker currentMarker_{};
    std::thread connection_;
    std::atomic<bool> stopping_{false}, startDone_{false}, connected_{false}, terminated_{false};
    std::atomic<int> startResult_{-1}, terminationCode_{0}, stageError_{0}, failedStage_{STAGE_NONE};
};
} // namespace viewer
