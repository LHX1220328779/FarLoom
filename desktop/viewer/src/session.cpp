// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.hpp"
#include <algorithm>
#include <stdexcept>

namespace viewer {
volatile sig_atomic_t interrupted=0;
Session* Session::active_=nullptr;
bool Audio::openDevice() {
    if (device_) return true;
    if (!(SDL_WasInit(SDL_INIT_AUDIO)&SDL_INIT_AUDIO) && SDL_InitSubSystem(SDL_INIT_AUDIO)!=0) return false;
    SDL_AudioSpec want{},have{};
    want.freq=config_.sampleRate; want.channels=Uint8(config_.channelCount); want.format=AUDIO_F32SYS;
    want.samples=Uint16(std::max(480,config_.samplesPerFrame*3));
    device_=SDL_OpenAudioDevice(nullptr,0,&want,&have,0);
    if (!device_) return false;
    SDL_PauseAudioDevice(device_,0);
    return true;
}
int Audio::init(const OPUS_MULTISTREAM_CONFIGURATION& c) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (decoder_ || c.channelCount!=2 || c.sampleRate!=48000 || c.samplesPerFrame<=0 || c.samplesPerFrame>5760) return -1;
    config_=c;
    int error=0;
    decoder_=opus_multistream_decoder_create(c.sampleRate,c.channelCount,c.streams,c.coupledStreams,c.mapping,&error);
    if (!decoder_ || error!=OPUS_OK) return -1;
    pcm_.resize(5760*2);
    if (enabled_ && !openDevice()) return -1;
    return 0;
}
void Audio::sample(const char* data,int bytes) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!decoder_ || bytes<=0) return;
    const int samples=opus_multistream_decode_float(decoder_,reinterpret_cast<const unsigned char*>(data),bytes,pcm_.data(),5760,0);
    if (samples<0) {failed=true; return;}
    if (!enabled_ || !device_) return;
    if (SDL_GetAudioDeviceStatus(device_)==SDL_AUDIO_STOPPED) {failed=true; return;}
    // No blocking sleep on the receive path and no unbounded output queue.
    const auto count=Uint32(samples*config_.channelCount*sizeof(float));
    const auto cap=Uint32(config_.sampleRate*config_.channelCount*sizeof(float)/20);
    if (SDL_GetQueuedAudioSize(device_)+count>cap) return;
    if (SDL_QueueAudio(device_,pcm_.data(),count)!=0) failed=true;
}
bool Audio::setEnabled(bool value) {
    std::lock_guard<std::mutex> lock(mutex_);
    enabled_=value;
    if (!value) {if(device_) SDL_ClearQueuedAudio(device_); return true;}
    return !decoder_ || openDevice();
}
void Audio::cleanup() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_) {SDL_ClearQueuedAudio(device_); SDL_CloseAudioDevice(device_); device_=0;}
    if (decoder_) {opus_multistream_decoder_destroy(decoder_); decoder_=nullptr;}
    pcm_.clear();
}
Session::Session(const StartConfig& c, PipeReader& reader, EventWriter& writer)
    : config_(c),reader_(reader),writer_(writer),decoder_(c.stream.width,c.stream.height,c.stream.supportedVideoFormats),
      audio_(c.localAudio),input_(sink_,c.stream.width,c.stream.height) {}
Session::~Session() { cleanup(); }
void Session::event(std::string_view kind, Json fields) {writer_.send(envelope(config_,kind,std::move(fields)));}
int Session::setupVideo(int format,int width,int height,int,void*,int) {return active_->decoder_.setup(format,width,height);}
int Session::submitVideo(PDECODE_UNIT du) {return active_->decoder_.submit(du);}
void Session::stopVideo() {active_->decoder_.stop();}
void Session::cleanupVideo() {active_->decoder_.cleanup();}
int Session::initAudio(int,const POPUS_MULTISTREAM_CONFIGURATION c,void*,int) {
    try {return active_->audio_.init(*c);} catch (...) {return -1;}
}
void Session::sampleAudio(char* data,int n) {active_->audio_.sample(data,n);}
void Session::cleanupAudio() {active_->audio_.cleanup();}
void Session::stageStarting(int stage) {
    if (active_->stopping_) {LiInterruptConnection(); return;}
    active_->event("stage",{{"stage",LiGetStageName(stage)}});
}
void Session::stageFailed(int,int error) {active_->stageError_=error;}
void Session::discardLog(const char*,...) {} // Never expose RTSP authorization material.
void Session::connectionStarted() {active_->connected_=true;}
void Session::connectionTerminated(int error) {active_->terminationCode_=error; active_->terminated_=true;}

void Session::fenceInput() {
    // A control-channel unpause must not admit SDL events queued while paused.
    // Pump once, quarantine physically held inputs, discard only input records;
    // keep window/focus/device lifecycle events in their original order.
    SDL_PumpEvents();
    int n=0; const auto* keys=SDL_GetKeyboardState(&n);
    input_.quarantine(keys,n,SDL_GetMouseState(nullptr,nullptr));
    // quarantine releases remote buttons; release the matching local capture
    // even if this is a redundant unpause that discards the physical button-up.
    SDL_CaptureMouse(SDL_FALSE);
    SDL_FlushEvents(SDL_KEYDOWN,SDL_MOUSEWHEEL);
}
void Session::control(const Control& c) {
    sequence_=c.sequence;
    if (c.command=="cancel" || c.command=="disconnect" || c.command=="confirm_close") {
        event("disconnect_requested",{{"control_id",c.id},{"remote_app_quit_requested",false}});
        stop(c.command=="cancel" ? "cancelled" : "local_disconnect");
        return;
    }
    if (c.command=="release_input") {
        const bool queued=input_.releaseAll(); SDL_CaptureMouse(SDL_FALSE); fenceInput();
        event("input_released",{{"control_id",c.id},{"held",input_.heldCount()},{"release_queued",queued},{"delivery_confirmed",false}});
    } else if (c.command=="set_input_inhibited") {
        input_.setInhibited(c.value);
        if (c.value) SDL_CaptureMouse(SDL_FALSE);
        fenceInput();
        if (!c.value) closePending_=false;
        event("input_state",{{"control_id",c.id},{"inhibited",c.value},{"enabled",input_.enabled()},{"held",input_.heldCount()},
              {"release_queued",!input_.releaseFailed()},{"delivery_confirmed",false}});
    } else if (c.command=="focus") {
        // Raising does not invent focus: only SDL_WINDOWEVENT_FOCUS_GAINED
        // changes the focus gate, and cannot clear the independent modal gate.
        if (rendered_) {SDL_RaiseWindow(window_); event("focus_requested",{{"control_id",c.id}});}
        else event("control_rejected",{{"control_id",c.id},{"reason","No presented video window"}});
    } else if (c.command=="set_local_audio") {
        if (!audio_.setEnabled(c.value)) stop("Local audio device could not be opened",true);
        else event("audio_state",{{"control_id",c.id},{"local_audio",c.value},{"host_audio_changed",false}});
    }
}
Viewport Session::viewport() const {
    int w=0,h=0; SDL_GetWindowSize(window_,&w,&h);
    return fitViewport(w,h,config_.stream.width,config_.stream.height);
}
void Session::sdlEvent(const SDL_Event& e) {
    if (e.type==SDL_QUIT || (e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_CLOSE)) {
        input_.setInhibited(true); SDL_CaptureMouse(SDL_FALSE); fenceInput();
        if (!closePending_) {closePending_=true; event("close_requested",{{"input_inhibited",true},{"held",input_.heldCount()}});}
        return;
    }
    bool sent=true;
    if (e.type==SDL_WINDOWEVENT) {
        if (e.window.event==SDL_WINDOWEVENT_FOCUS_LOST || e.window.event==SDL_WINDOWEVENT_MINIMIZED || e.window.event==SDL_WINDOWEVENT_HIDDEN) {
            input_.setFocused(false);
            SDL_CaptureMouse(SDL_FALSE); fenceInput();
            event("input_state",{{"focused",false},{"enabled",false},{"held",input_.heldCount()}});
        } else if (e.window.event==SDL_WINDOWEVENT_FOCUS_GAINED) {
            fenceInput();
            input_.setFocused(true);
            event("input_state",{{"focused",true},{"enabled",input_.enabled()}});
        }
    } else if (e.type==SDL_KEYDOWN || e.type==SDL_KEYUP) sent=input_.key(e.key);
    else if (e.type==SDL_MOUSEBUTTONDOWN || e.type==SDL_MOUSEBUTTONUP) {
        sent=input_.button(e.button,viewport());
        // Permit a drag's release outside the client area; focus/modal paths
        // still release and the process never grabs the system keyboard.
        SDL_CaptureMouse(input_.pointerHeld() ? SDL_TRUE : SDL_FALSE);
    } else if (e.type==SDL_MOUSEMOTION) sent=input_.motion(e.motion,viewport());
    else if (e.type==SDL_MOUSEWHEEL) sent=input_.wheel(e.wheel);
    if (!sent || input_.releaseFailed()) stop("Remote input queue rejected an event",true);
}
Json Session::negotiated() const {
    return {{"codec",config_.stream.supportedVideoFormats==VIDEO_FORMAT_H264 ? "h264" : "hevc"},
            {"codec_source","rtsp_decoder_setup"},{"hardware_decoder",false},{"decoder","ffmpeg-software"},
            {"width",config_.stream.width},{"height",config_.stream.height},{"dimensions_source","decoded_avframe"},
            {"fps",nullptr},{"fps_source","not_reported_by_protocol"},{"hdr",false},{"chroma","420"}};
}
bool Session::present(AVFrame* frame) {
    if (!texture_) {
        texture_=SDL_CreateTexture(renderer_,SDL_PIXELFORMAT_IYUV,SDL_TEXTUREACCESS_STREAMING,frame->width,frame->height);
        if (!texture_) return false;
    }
    if (frame->color_range==AVCOL_RANGE_JPEG || frame->format==AV_PIX_FMT_YUVJ420P)
        SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_JPEG);
    else if (frame->colorspace==AVCOL_SPC_BT709 || frame->colorspace==AVCOL_SPC_UNSPECIFIED)
        SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_BT709);
    else if (frame->colorspace==AVCOL_SPC_SMPTE170M || frame->colorspace==AVCOL_SPC_BT470BG)
        SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_BT601);
    else return false; // no silent BT.2020/HDR-to-SDR color conversion
    if (SDL_UpdateYUVTexture(texture_,nullptr,frame->data[0],frame->linesize[0],frame->data[1],frame->linesize[1],frame->data[2],frame->linesize[2])!=0) return false;
    if (!rendered_) {
        event("video_ready",{{"negotiated",negotiated()},{"decoded_frames",decoder_.decoded.load()}});
        SDL_ShowWindow(window_);
    }
    int w=0,h=0;
    if (SDL_GetRendererOutputSize(renderer_,&w,&h)!=0) return false;
    const auto v=fitViewport(w,h,frame->width,frame->height);
    const SDL_Rect target{v.x,v.y,v.w,v.h};
    SDL_SetRenderDrawColor(renderer_,0,0,0,255);
    if (SDL_RenderClear(renderer_)!=0 || SDL_RenderCopy(renderer_,texture_,nullptr,&target)!=0) return false;
    SDL_RenderPresent(renderer_);
    ++renderedFrames_;
    if (!rendered_) {
        rendered_=true; input_.setReady(true);
        // SDL present returned; explicitly not a claim of physical scanout.
        event(config_.resume?"resumed":"streaming",{{"negotiated",negotiated()},{"rendered_frames",renderedFrames_},
              {"presentation_evidence","SDL_RenderPresent_returned"},{"physical_scanout_verified",false},{"renderer",rendererName_}});
    }
    return true;
}
void Session::stop(std::string reason,bool failure) {
    if (stopping_.exchange(true)) return;
    reason_=std::move(reason); failed_=failure;
    const bool released=input_.releaseAll();
    input_.setInhibited(true);
    SDL_CaptureMouse(SDL_FALSE);
    event("stopping",{{"reason",reason_},{"held",input_.heldCount()},{"release_queued",released},
          {"delivery_confirmed",false},{"remote_app_quit_requested",false}});
    // Releases are enqueued first; common-C drains its input queue at stop.
    decoder_.stop();
    if (connection_.joinable() && !startDone_) LiInterruptConnection();
}
void Session::cleanup() {
    if (cleaned_) return;
    if (connection_.joinable()) {
        if (!stopping_) stop("local_disconnect");
        connection_.join();
        // Failed LiStartConnection already performs its own rollback.
        if (startResult_==0) LiStopConnection();
    }
    input_.setConnected(false);
    decoder_.cleanup(); audio_.cleanup();
    if (texture_) {SDL_DestroyTexture(texture_); texture_=nullptr;}
    if (renderer_) {SDL_DestroyRenderer(renderer_); renderer_=nullptr;}
    if (window_) {SDL_DestroyWindow(window_); window_=nullptr;}
    if (sdlInitialized_) {SDL_Quit(); sdlInitialized_=false;}
    active_=nullptr; cleaned_=true;
}
int Session::run() {
    if (active_) throw std::runtime_error("Only one media session per viewer process is supported");
    active_=this;
    event("connecting",{{"requested",config_.requested()},{"authorization_source","native_parent"},
          {"authentication_performed_by_viewer",false}});
    try {
        // SDL_Quit also rolls back a partially initialized subsystem on failure.
        sdlInitialized_=true;
        if (SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)!=0) throw std::runtime_error("SDL video initialization failed");
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH,"0");
        window_=SDL_CreateWindow("远岚",SDL_WINDOWPOS_CENTERED,SDL_WINDOWPOS_CENTERED,
            std::min(1280,config_.stream.width),std::min(720,config_.stream.height),SDL_WINDOW_HIDDEN|SDL_WINDOW_RESIZABLE|SDL_WINDOW_ALLOW_HIGHDPI);
        if (!window_) throw std::runtime_error("Video window could not be created");
        SDL_SetWindowMinimumSize(window_,320,180);
        renderer_=SDL_CreateRenderer(window_,-1,SDL_RENDERER_ACCELERATED);
        if (!renderer_) renderer_=SDL_CreateRenderer(window_,-1,SDL_RENDERER_SOFTWARE);
        if (!renderer_) throw std::runtime_error("SDL renderer could not be created");
        SDL_RendererInfo info{};
        if (SDL_GetRendererInfo(renderer_,&info)==0 && info.name) rendererName_=info.name;
        SDL_StopTextInput(); // IME needs separate composition/commit ownership; reported unsupported.
        fenceInput();
        connection_=std::thread([this] {
            if (stopping_) {startDone_=true; return;}
            SERVER_INFORMATION server{}; LiInitializeServerInformation(&server);
            server.address=config_.address.c_str(); server.serverInfoAppVersion=config_.appVersion.c_str();
            server.serverInfoGfeVersion=config_.gfeVersion.empty()?nullptr:config_.gfeVersion.c_str();
            server.rtspSessionUrl=config_.rtspUrl.c_str(); server.serverCodecModeSupport=config_.serverCodecModes;
            auto stream=config_.stream;
            CONNECTION_LISTENER_CALLBACKS listener{}; LiInitializeConnectionCallbacks(&listener);
            listener.stageStarting=stageStarting; listener.stageFailed=stageFailed;
            listener.connectionStarted=connectionStarted; listener.connectionTerminated=connectionTerminated;
            listener.logMessage=discardLog;
            DECODER_RENDERER_CALLBACKS video{}; LiInitializeVideoCallbacks(&video);
            video.setup=setupVideo; video.submitDecodeUnit=submitVideo; video.stop=stopVideo; video.cleanup=cleanupVideo;
            // No DIRECT_SUBMIT: CPU decoding runs on common-C's decoder thread.
            video.capabilities=CAPABILITY_SLICES_PER_FRAME(2);
            AUDIO_RENDERER_CALLBACKS audio{}; LiInitializeAudioCallbacks(&audio);
            audio.init=initAudio; audio.decodeAndPlaySample=sampleAudio; audio.cleanup=cleanupAudio;
            audio.capabilities=CAPABILITY_SUPPORTS_ARBITRARY_AUDIO_DURATION;
            startResult_=LiStartConnection(&server,&stream,&listener,&video,&audio,nullptr,0,nullptr,0);
            eraseSecret(stream.remoteInputAesKey,16); eraseSecret(stream.remoteInputAesIv,16);
            startDone_=true;
        });
        const auto startedAt=monotonicMs();
        while (!stopping_) {
            if (interrupted) {stop("local_signal"); break;}
            if (writer_.failed()) {stop("Event channel failed",true); break;}
            if (startDone_ && startResult_!=0) {stop("Media connection failed",true); break;}
            if (terminated_) {stop(terminationCode_==0?"host_ended_session":"Media connection terminated",terminationCode_!=0); break;}
            if (startDone_ && connected_ && !connectedEvent_) {
                connectedEvent_=true; connectedAtMs_=lastStatsMs_=monotonicMs(); input_.setConnected(true);
                event("connected",{{"rendered",false}});
            }
            std::string line;
            for (int i=0;i<16 && !stopping_ && reader_.next(line,MaxControlBytes);++i) {
                try {control(Control::parse(line,config_,sequence_));}
                catch (const std::exception&) {event("control_rejected",{{"reason","Invalid, stale or unsupported control record"}});}
                eraseSecret(line.data(),line.size()); line.clear();
            }
            if (reader_.eof()) {stop("parent_eof"); break;}
            if (input_.releaseFailed()) {stop("Remote input release could not be queued",true); break;}
            if (stopping_) break;
            SDL_Event e{};
            if (SDL_WaitEventTimeout(&e,8)) {
                int budget=128;
                do {sdlEvent(e);} while (!stopping_ && --budget>0 && SDL_PollEvent(&e));
            }
            if (stopping_) break;
            if (decoder_.failure!=DecodeFailure::None) {stop("Decoded frame does not match the requested format or dimensions",true); break;}
            if (audio_.failed) {stop("Local audio playback failed",true); break;}
            if (connectedEvent_) {
                auto* frame=decoder_.take();
                if (frame) {const bool ok=present(frame); av_frame_free(&frame); if(!ok) {stop("Video presentation failed",true); break;}}
            }
            const auto now=monotonicMs(), last=decoder_.lastDecodedMs.load();
            if ((!connectedEvent_ && now-startedAt>30000) || (connectedEvent_ && !rendered_ && now-connectedAtMs_>15000) ||
                (rendered_ && now-last>5000)) {stop("Video progress timed out",true); break;}
            // Statistics are emitted only when actual decoder samples advance.
            if (rendered_ && now-lastStatsMs_>=1000 && decoder_.decoded.load()!=lastDecoded_) {
                const double seconds=double(now-lastStatsMs_)/1000.0;
                const auto decoded=decoder_.decoded.load(), submitted=decoder_.submitted.load(), superseded=decoder_.superseded.load();
                event("statistics",{{"sample_sequence",++sampleSequence_},{"sample_duration_ms",now-lastStatsMs_},
                      {"render_fps",double(renderedFrames_-lastRendered_)/seconds},{"decoded_fps",double(decoded-lastDecoded_)/seconds},
                      {"submitted_decode_units",submitted-lastSubmitted_},{"rendered_frames",renderedFrames_-lastRendered_},
                      {"mailbox_dropped_frames",superseded-lastSuperseded_},{"network_drop_pct",nullptr},{"negotiated",negotiated()}});
                lastStatsMs_=now; lastRendered_=renderedFrames_; lastDecoded_=decoded; lastSubmitted_=submitted; lastSuperseded_=superseded;
            }
        }
    } catch (const std::exception&) {stop("Viewer initialization or control transport failed",true);}
    cleanup();
    const bool cancelled=!failed_ && (!rendered_ || reason_=="cancelled");
    event(failed_?"failed":cancelled?"cancelled":"disconnected",{{"reason",reason_},{"code",failed_?3:cancelled?4:0},
          {"connection_error",stageError_.load()},{"termination_code",terminationCode_.load()},
          {"rendered_frames",renderedFrames_},{"held",input_.heldCount()},{"resources_released",true},{"remote_app_quit_requested",false}});
    writer_.finish();
    return writer_.failed()?5:failed_?3:cancelled?4:0;
}
} // namespace viewer
