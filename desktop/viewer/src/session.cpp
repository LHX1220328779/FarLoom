// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.hpp"
#include "text.hpp"
#include "render.hpp"
#include "x11_surface.hpp"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace viewer {
volatile sig_atomic_t interrupted=0;
Session* Session::active_=nullptr;
Session::Session(const StartConfig& c, PipeReader& reader, EventWriter& writer)
    : config_(c),reader_(reader),writer_(writer),decoder_(c.stream.width,c.stream.height,c.stream.supportedVideoFormats,c.decoder),
      audio_(c.localAudio),input_(sink_,c.stream.width,c.stream.height),hostCapabilities_(c.hostCapabilities) {}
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
void Session::stageFailed(int stage,int error) {active_->failedStage_=stage; active_->stageError_=error;}
void Session::discardLog(const char*,...) {} // Never expose RTSP authorization material.
void Session::connectionStarted() {active_->connected_=true;}
void Session::connectionTerminated(int error) {active_->terminationCode_=error; active_->terminated_=true;}

void Session::wakeForFrame(void* context) {
    auto* self=static_cast<Session*>(context);
    if (self->stopping_ || self->frameReadyEvent_==Uint32(-1) || self->frameWakeQueued_.exchange(true)) return;
    // A coalesced marker, never a frame or Session pointer in SDL's queue.
    // SDL_PushEvent is thread-safe; window/render/input calls stay on SDL's thread.
    SDL_Event event{};
    event.type=self->frameReadyEvent_; event.user.windowID=self->frameReadyWindow_;
    if (SDL_PushEvent(&event)!=1) self->frameWakeQueued_=false;
    // A full/filtered queue does not lose the frame: hasPending() plus the
    // existing bounded wait remains the fallback, without retrying here.
}

int SDLCALL Session::observeFocusBoundary(void* context, SDL_Event* e) {
    // SDL copies this record after the watch returns. Capture the pointer
    // state at FOCUS_GAINED's queue position, before a later fresh DOWN in
    // the same pump changes it. Never call Input or send from an SDL watch.
    if (e->type!=SDL_WINDOWEVENT) return 1;
    auto* self=static_cast<Session*>(context);
    if (SDL_ThreadID()!=self->inputThread_ || e->window.windowID!=self->frameReadyWindow_) return 1;
    if (e->window.event==SDL_WINDOWEVENT_FOCUS_GAINED) {
        e->window.data1=static_cast<Sint32>(SDL_GetMouseState(nullptr,nullptr));
        e->window.data2=self->inputBoundary_;
    } else if (e->window.event==SDL_WINDOWEVENT_FOCUS_LOST ||
               e->window.event==SDL_WINDOWEVENT_HIDDEN || e->window.event==SDL_WINDOWEVENT_MINIMIZED) {
        // Default click-to-activate protection resumes at native ingestion,
        // not when an old queued FOCUS_LOST is eventually consumed.
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH,"0");
    }
    return 1;
}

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
    // A lifecycle event already in the queue may predate this stronger
    // control fence. It must not overwrite this fence's newer held snapshot.
    if (inputBoundary_==std::numeric_limits<Sint32>::max()) stop("Input boundary exhausted",true);
    else ++inputBoundary_;
}
void Session::updateTextInput() {
    updateCursor();
    const bool active=input_.enabled() && input_.textMode();
    if(active==textInputEnabled_) return;
    if(active) {SDL_StartTextInput(); SDL_Rect rect{0,0,1,24}; SDL_SetTextInputRect(&rect);}
    else {SDL_StopTextInput(); input_.setComposing(false);}
    textInputEnabled_=active;
}
void Session::updateCursor() {
    if (!sdlInitialized_) return;
    bool hide=false;
    if (window_ && rendered_ && input_.enabled() && SDL_GetMouseFocus()==window_) {
        int x=0,y=0; SDL_GetMouseState(&x,&y);
        const auto v=viewport();
        hide=x>=v.x && y>=v.y && x<v.x+v.w && y<v.y+v.h;
    }
    // The Host composites its cursor into the video. Hide only this extra
    // local pointer over active video; menus, letterboxing and blur retain it.
    // This changes cursor ownership, not network or video response latency.
    if (hide!=localCursorHidden_ && SDL_ShowCursor(hide?SDL_DISABLE:SDL_ENABLE)>=0)
        localCursorHidden_=hide;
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
        if (rendered_) {
            // Seal input from before the explicit Return command, while the
            // Workbench still owns its activation click. The later window
            // event is an ordered boundary, not another queue-wide flush.
            fenceInput();
            if (stopping_) return;
            if (input_.releaseFailed()) {stop("Remote input release could not be queued",true); return;}
            // SDL X11's default 10ms focus-click heuristic can discard a new
            // click after a programmatic raise. This explicit return permits
            // new Viewer edges immediately; foreign-window events and held
            // state are still gated below. Native blur restores the default.
            SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH,"1");
            SDL_RaiseWindow(window_); event("focus_requested",{{"control_id",c.id}});
        }
        else event("control_rejected",{{"control_id",c.id},{"reason","No presented video window"}});
    } else if (c.command=="set_local_audio") {
        audio_.setEnabled(c.value);
        event("audio_state",{{"control_id",c.id},{"local_audio",c.value},{"state",audio_.state()},{"host_audio_changed",false}});
    } else if(c.command=="set_text_input") {
        fenceInput(); input_.setTextMode(c.value); updateTextInput();
        event("text_input_state",{{"control_id",c.id},{"enabled",c.value}});
    } else if(c.command=="text_input") {
        const bool ok=input_.text(c.text);
        event("text_result",{{"control_id",c.id},{"ok",ok},{"bytes",ok?c.text.size():0},{"delivery_confirmed",false}});
    } else if(c.command=="clipboard_read" || c.command=="clipboard_write") {
        Json result={{"control_id",c.id},{"permission_id",c.permissionId},{"operation",c.command=="clipboard_read"?"read":"write"},{"ok",false}};
        const auto action=c.command+":"+c.permissionId;
        const auto* driver=SDL_GetCurrentVideoDriver();
        if(!rendered_ || stopping_ || clipboardResult_.valid() || !driver || std::strcmp(driver,"x11") ||
           clipboardActions_.size()>=1024 || !clipboardActions_.insert(action).second) {
            result["error"]="clipboard_action_expired";
            event("clipboard_result",std::move(result));
        } else {
            // X11 selection transfers can wait for another application. Keep
            // those waits off the SDL/video/input thread, with one bounded job.
            clipboardResult_=std::async(std::launch::async,[this,c,result=std::move(result)]() mutable {
                farloom_clipboard::Result value;
                try {value=clipboard_.request(c.command=="clipboard_write",c.text,[this](const auto& work) {
                        if(!clipboardAllowed_) throw std::runtime_error("expired");work();
                    });
                } catch(...) {value={false,"","clipboard_unavailable"};}
                result["ok"]=value.ok;
                if(value.ok) {
                    result["bytes"]=c.command=="clipboard_write"?c.text.size():value.text.size();
                    if(c.command=="clipboard_read") result["text"]=std::move(value.text);
                } else result["error"]=value.error;
                return result;
            });
        }
    } else if(c.command=="update_host_capabilities") {
        hostCapabilities_=c.hostCapabilities;
        event("host_capabilities_updated",{{"control_id",c.id}});
    } else if(c.command=="switch_display" || c.command=="set_host_audio" || c.command=="set_bitrate") {
        const bool supported=c.command=="switch_display" ? std::find(hostCapabilities_.displaySlots.begin(),hostCapabilities_.displaySlots.end(),c.number)!=hostCapabilities_.displaySlots.end() :
            c.command=="set_host_audio" ? hostCapabilities_.hostAudio : hostCapabilities_.bitrate;
        if(!connectedEvent_ || !rendered_ || !supported) event("control_rejected",{{"control_id",c.id},{"reason","Host capability unavailable"}});
        else {
            // Bitrate is an in-session media adjustment: it neither changes
            // input coordinates nor grants input authority. Keep a held drag
            // and queued edges intact; lifecycle/display fences still apply.
            if(c.command!="set_bitrate") fenceInput();
            const int code=c.command=="switch_display" ? 0x4600+c.number : c.command=="set_host_audio" ? (c.value?0x4611:0x4610) : 0x5200+c.number;
            const bool queued=LiSendKeyboardEvent2(short(code),KEY_ACTION_DOWN,0,0x40)==0;
            event("media_control_sent",{{"control_id",c.id},{"command",c.command},{"queued",queued},{"host_confirmed",false}});
        }
    }
    updateTextInput();
}
void Session::collectClipboard() {
    if(clipboardResult_.valid() && clipboardResult_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        auto result=clipboardResult_.get();
        if(!stopping_) event("clipboard_result",std::move(result));
    }
}
Viewport Session::viewport() const {
    int w=0,h=0; SDL_GetWindowSize(window_,&w,&h);
    return fitViewport(w,h,config_.stream.width,config_.stream.height);
}
void Session::updatePresentation() {
    if (!window_ || !renderer_) return;
    SDL_DisplayMode mode{};
    const int display=SDL_GetWindowDisplayIndex(window_);
    displayRefresh_=display>=0 && SDL_GetCurrentDisplayMode(display,&mode)==0 ? mode.refresh_rate : 0;
    // Match a 60/60 (or 120/120) stream to the display's refresh boundary.
    // Independent arrival timing can otherwise replace one frame twice inside
    // a refresh and leave the next refresh unchanged. Keep immediate presents
    // for unmatched rates, including the existing 120 FPS / 165 Hz path.
    vsyncRequested_=displayRefresh_>0 && std::abs(displayRefresh_-config_.stream.fps)<=1;
    vsyncRequestAccepted_=SDL_RenderSetVSync(renderer_,vsyncRequested_?1:0)==0;
}
void Session::sdlEvent(const SDL_Event& e) {
    if (frameReadyEvent_!=Uint32(-1) && e.type==frameReadyEvent_) {
        if (e.user.windowID==frameReadyWindow_) frameWakeQueued_=false;
        return; // only wake; preserve the normal control/event-before-video order
    }
    if (stopping_) return;
    // SDL input carries the destination window. A Workbench/other-window
    // activation, including its UP, must not change this window's quarantine.
    Uint32 target=0;
    switch(e.type) {
    case SDL_WINDOWEVENT: target=e.window.windowID; break;
    case SDL_KEYDOWN: case SDL_KEYUP: target=e.key.windowID; break;
    case SDL_TEXTEDITING: target=e.edit.windowID; break;
    case SDL_TEXTINPUT: target=e.text.windowID; break;
    case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: target=e.button.windowID; break;
    case SDL_MOUSEMOTION: target=e.motion.windowID; break;
    case SDL_MOUSEWHEEL: target=e.wheel.windowID; break;
    default: break;
    }
    if ((e.type==SDL_WINDOWEVENT || (e.type>=SDL_KEYDOWN && e.type<=SDL_MOUSEWHEEL)) &&
        (!target || target!=frameReadyWindow_)) return;
    if (e.type==SDL_QUIT || (e.type==SDL_WINDOWEVENT && e.window.event==SDL_WINDOWEVENT_CLOSE)) {
        input_.setInhibited(true); SDL_CaptureMouse(SDL_FALSE); fenceInput();
        updateTextInput();
        if (!closePending_) {closePending_=true; event("close_requested",{{"input_inhibited",true},{"held",input_.heldCount()}});}
        return;
    }
    bool sent=true;
    if (e.type==SDL_WINDOWEVENT) {
        if (e.window.event==SDL_WINDOWEVENT_FOCUS_LOST || e.window.event==SDL_WINDOWEVENT_MINIMIZED || e.window.event==SDL_WINDOWEVENT_HIDDEN) {
            input_.setFocused(false);
            // Release immediately, then consume subsequent records in order.
            // Pumping/flushing here could erase a later gain+fresh click.
            SDL_CaptureMouse(SDL_FALSE);
            event("input_state",{{"focused",false},{"enabled",false},{"held",input_.heldCount()}});
        } else if (e.window.event==SDL_WINDOWEVENT_FOCUS_GAINED) {
            if (e.window.data2<=0 || e.window.data2>inputBoundary_) {
                stop("Input focus boundary was not observed",true); return;
            }
            // Keep the keyboard quarantine established by blur/control fences.
            // A later key may already be down in SDL's end-of-pump state.
            // Reading it here or flushing the queue would swallow fresh input.
            // Process following key/text edges in order, as Moonlight does.
            // Pointer quarantine still uses the state at focus enqueue.
            if (e.window.data2==inputBoundary_) {
                input_.quarantine(nullptr,0,static_cast<Uint32>(e.window.data1));
                SDL_CaptureMouse(SDL_FALSE);
            }
            input_.setFocused(true);
            event("input_state",{{"focused",true},{"enabled",input_.enabled()}});
        } else if(e.window.event==SDL_WINDOWEVENT_DISPLAY_CHANGED) {
            updatePresentation();
            repaintPending_=true;
        } else if(e.window.event==SDL_WINDOWEVENT_EXPOSED || e.window.event==SDL_WINDOWEVENT_SIZE_CHANGED || e.window.event==SDL_WINDOWEVENT_RESTORED) {
            // Resize and expose can arrive together. Finish dispatching input
            // before presenting once, preferring a fresh decoded frame.
            repaintPending_=true;
        }
        updateTextInput();
    } else if(e.type==SDL_TEXTEDITING) {
        if(textInputEnabled_ && input_.enabled()) input_.setComposing(e.edit.text[0]!=0);
    } else if(e.type==SDL_TEXTINPUT) {
        if(textInputEnabled_ && input_.enabled()) {input_.setComposing(false); sent=input_.text(e.text.text);}
    } else if(e.type==SDL_AUDIODEVICEREMOVED && !e.adevice.iscapture) {
        audio_.deviceRemoved(e.adevice.which);
    } else if(e.type==SDL_RENDER_TARGETS_RESET || e.type==SDL_RENDER_DEVICE_RESET) {
        if(texture_) SDL_DestroyTexture(texture_);
        texture_=nullptr; textureFormat_=AV_PIX_FMT_NONE;
    } else if (e.type==SDL_KEYDOWN || e.type==SDL_KEYUP) sent=input_.key(e.key);
    else if (e.type==SDL_MOUSEBUTTONDOWN || e.type==SDL_MOUSEBUTTONUP) {
        sent=input_.button(e.button,viewport());
        // Permit a drag's release outside the client area; focus/modal paths
        // still release and the process never grabs the system keyboard.
        SDL_CaptureMouse(input_.pointerHeld() ? SDL_TRUE : SDL_FALSE);
    } else if (e.type==SDL_MOUSEMOTION) sent=input_.motion(e.motion,viewport());
    else if (e.type==SDL_MOUSEWHEEL) sent=input_.wheel(e.wheel);
    updateCursor();
    if (!sent || input_.releaseFailed()) stop("Remote input queue rejected an event",true);
}
Json Session::negotiated() const {
    return {{"codec",config_.stream.supportedVideoFormats==VIDEO_FORMAT_H264 ? "h264" : "hevc"},
            {"codec_source","rtsp_decoder_setup"},{"hardware_decoder",decoder_.hardware()},{"decoder",decoder_.backend()},
            {"hardware_frame_transfer",decoder_.hardware()?"download":"none"},{"zero_copy",false},{"software_fallback",decoder_.fellBack()},
            {"width",config_.stream.width},{"height",config_.stream.height},{"dimensions_source","decoded_avframe"},
            {"fps",nullptr},{"fps_source","not_reported_by_protocol"},{"hdr",false},{"chroma","420"}};
}
bool Session::present(AVFrame* frame,uint64_t decodedSequence,X11Surface& surface) {
    if(writer_.videoTraceEnabled())uploadBeginUs_=monotonicUs();
    if(!uploadFrame(renderer_,texture_,textureFormat_,frame))return false;
    if(writer_.videoTraceEnabled()) {
        const auto begin=monotonicUs();
        currentMarker_=sampleContentMarker(frame);
        currentMarker_.beginUs=begin;
        currentMarker_.endUs=monotonicUs();
    }
    if (!rendered_) {
        event("video_ready",{{"negotiated",negotiated()},{"decoded_frames",decoder_.decoded.load()}});
        surface.show();
    }
    if(!paint(decodedSequence,frame->pts)) return false;
    ++renderedFrames_;
    if (!rendered_) {
        rendered_=true; input_.setReady(true);
        updateTextInput();
        // SDL present returned; explicitly not a claim of physical scanout.
        event(config_.resume?"resumed":"streaming",{{"negotiated",negotiated()},{"rendered_frames",renderedFrames_},
              {"presentation_evidence","SDL_RenderPresent_returned"},{"physical_scanout_verified",false},{"renderer",rendererName_}});
    }
    return true;
}
bool Session::paint(uint64_t decodedSequence,int64_t pts) {
    const bool trace=writer_.videoTraceEnabled();
    const auto begin=trace?monotonicUs():0;
    int64_t presentBeginUs=0;
    if(!paintFrame(renderer_,texture_,config_.stream.width,config_.stream.height,trace?&presentBeginUs:nullptr))return false;
    ++paintCalls_;
    if(decodedSequence) {currentDecodedSequence_=decodedSequence;currentPts_=pts;}
    if(trace) {
        const auto end=monotonicUs();
        if(decodedSequence)lastPresentUs_=end;
        if(presentCount_<presents_.size())
            presents_[presentCount_++]={currentDecodedSequence_,currentPts_,begin,end,!decodedSequence,currentMarker_,
                                       currentTiming_,uploadBeginUs_,presentBeginUs};
        else ++traceOmitted_;
    }
    return true;
}
void Session::statistics(int64_t now,bool final) {
    if(!rendered_ || (!final && now<=lastStatsMs_))return;
    const auto lastDecodedMs=decoder_.lastDecodedMs.load();
    const auto ageObservedMs=monotonicMs();
    const auto endUs=monotonicUs();
    const double seconds=double(now-lastStatsMs_)/1000.0;
    const auto decoded=decoder_.decoded.load(),submitted=decoder_.submitted.load(),superseded=decoder_.superseded.load();
    Json fields={{"sample_sequence",++sampleSequence_},{"sample_duration_ms",now-lastStatsMs_},
        {"render_fps",seconds>0?Json(double(renderedFrames_-lastRendered_)/seconds):Json(nullptr)},
        {"decoded_fps",seconds>0?Json(double(decoded-lastDecoded_)/seconds):Json(nullptr)},
        {"submitted_decode_units",submitted-lastSubmitted_},{"rendered_frames",renderedFrames_-lastRendered_},
        {"mailbox_dropped_frames",superseded-lastSuperseded_},{"network_drop_pct",nullptr},{"negotiated",negotiated()},
        {"display_refresh_hz",displayRefresh_>0?Json(displayRefresh_):Json(nullptr)},
        {"vsync_requested",vsyncRequested_},{"vsync_request_accepted",vsyncRequestAccepted_},
        {"sample_final",final},{"sample_start_us",std::to_string(lastStatsUs_)},{"sample_end_us",std::to_string(endUs)},
        {"clock","CLOCK_MONOTONIC_us"},{"presentation_evidence","SDL_RenderPresent_returned"},
        {"physical_scanout_fps",nullptr},{"unique_content_fps",nullptr},{"capture_frame_id",nullptr},
        {"last_decoded_age_ms",lastDecodedMs && ageObservedMs>=lastDecodedMs?Json(ageObservedMs-lastDecodedMs):Json(nullptr)},
        {"paint_calls",paintCalls_-lastPaintCalls_},{"texture_redraws",(paintCalls_-lastPaintCalls_)-(renderedFrames_-lastRendered_)},
        {"total",{{"submitted",std::to_string(submitted)},{"decoded",std::to_string(decoded)},
                  {"new_frame_present_returns",std::to_string(renderedFrames_)},{"mailbox_superseded",std::to_string(superseded)}}},
        {"counter_snapshot","independently_sampled_atomics_not_a_frame_conservation_snapshot"},
        {"last_submitted_stream_frame_number",submitted?Json(decoder_.lastSubmittedStreamFrame.load()):Json(nullptr)}};
    if(writer_.videoTraceEnabled()) {
        Json points=Json::array(),markers=Json::array(),stages=Json::array();
        for(size_t i=0;i<presentCount_;++i) {
            const auto& p=presents_[i];
            // Keep v1 point columns intact. The existing marker begins immediately
            // after upload. Redraws reuse a texture, with no decode or upload.
            const auto& t=p.timing;
            if(p.redraw) stages.push_back(nullptr);
            else stages.push_back(Json::array({t.publishedUs-t.receivedUs,t.takenUs-t.publishedUs,
                p.uploadBeginUs-t.takenUs,p.marker.beginUs-p.uploadBeginUs,p.endUs-p.presentBeginUs}));
            points.push_back(Json::array({std::to_string(p.decodedSequence),p.pts==AV_NOPTS_VALUE?Json(nullptr):Json(std::to_string(p.pts)),
                std::to_string(p.beginUs),std::to_string(p.endUs),p.redraw}));
            markers.push_back(Json::array({std::to_string(p.decodedSequence),p.pts==AV_NOPTS_VALUE?Json(nullptr):Json(std::to_string(p.pts)),
                std::to_string(p.marker.beginUs),std::to_string(p.marker.endUs),p.marker.valid,p.marker.error,
                p.marker.valid?Json(p.marker.id):Json(nullptr)}));
        }
        fields["video_trace"]={{"version",1},{"points",std::move(points)},{"omitted",traceOmitted_},
            {"write_failed",writer_.videoTraceWriteFailed()},{"last_new_present_return_us",lastPresentUs_?Json(std::to_string(lastPresentUs_)):Json(nullptr)},
            {"renderer",rendererName_},{"pts_domain","common_c_presentation_time_us_rtp_or_receive_synthesized"},
            {"pts_origin",nullptr},
            {"stages_us",{{"version",1},{"points",std::move(stages)},
                {"alignment","video_trace_points_null_on_redraw"},
                {"columns",{"receive_frame_to_publish","mailbox_wait","take_to_upload","upload","present_call"}}}},
            {"content_marker",{{"version",1},{"points",std::move(markers)},
                {"columns",{"decoded_sequence","pts","sample_begin_us","sample_end_us","valid","error","marker_id"}},
                {"alignment","same_index_as_video_trace_points_redraw_reuses_texture_marker"},
                {"roi",{32,32,content_counter::width,content_counter::height}},
                {"sampling","60_cell_centers_4x4_CPU_luma_960_bytes"},{"clock","CLOCK_MONOTONIC_us"},
                {"scope","known_marker_in_presented_AVFrame_not_physical_scanout_or_window_observation"}}}};
    }
    event("statistics",std::move(fields));
    lastStatsMs_=now;lastStatsUs_=endUs;lastRendered_=renderedFrames_;lastDecoded_=decoded;
    lastSubmitted_=submitted;lastSuperseded_=superseded;lastPaintCalls_=paintCalls_;
    presentCount_=0;traceOmitted_=0;
}
void Session::stop(std::string reason,bool failure) {
    if (stopping_.exchange(true)) return;
    reason_=std::move(reason); failed_=failure;
    clipboardAllowed_=false;
    const bool released=input_.releaseAll();
    input_.setInhibited(true);
    updateTextInput();
    SDL_CaptureMouse(SDL_FALSE);
    event("stopping",{{"reason",reason_},{"termination_code",terminationCode_.load()},
          {"connection_stage",failedStage_.load()},{"connection_error",stageError_.load()},
          {"held",input_.heldCount()},{"release_queued",released},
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
    // All possible publishers have joined while SDL and Session are still alive.
    decoder_.setFrameReadyCallback(nullptr,nullptr);
    if (sdlInitialized_ && frameReadyEvent_!=Uint32(-1)) SDL_FlushEvent(frameReadyEvent_);
    frameWakeQueued_=false;
    if (focusObserverInstalled_) {
        SDL_DelEventWatch(observeFocusBoundary,this); focusObserverInstalled_=false;
    }
    input_.setConnected(false);
    clipboardAllowed_=false;
    clipboard_.stop();
    if(clipboardResult_.valid()) {clipboardResult_.wait();clipboardResult_.get();}
    decoder_.cleanup(); audio_.cleanup();
    if (sdlInitialized_ && localCursorHidden_) {SDL_ShowCursor(SDL_ENABLE);localCursorHidden_=false;}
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
        // Keep office text at 1:1 when the display that launched the viewer
        // can fit the stream. Allow for window decorations on a smaller desktop.
        int display = 0;
        SDL_Rect usable{0, 0, 1296, 784};
        if (!SDL_getenv("FARLOOM_VIEWER_X11_PARENT")) {
            SDL_Point cursor{};
            SDL_GetGlobalMouseState(&cursor.x, &cursor.y);
            SDL_Rect bounds{};
            const int count = SDL_GetNumVideoDisplays();
            for (int index = 0; index < count; ++index) {
                if (SDL_GetDisplayBounds(index, &bounds) == 0 && SDL_PointInRect(&cursor, &bounds)) {
                    display = index;
                    break;
                }
            }
            if (SDL_GetDisplayUsableBounds(display, &bounds) == 0) usable = bounds;
        }
        const int width = config_.stream.width, height = config_.stream.height;
        const auto size = fitViewport(std::min(width, std::max(320, usable.w - 16)),
                                      std::min(height, std::max(180, usable.h - 64)), width, height);
        const int centered = SDL_WINDOWPOS_CENTERED_DISPLAY(display);
        window_=SDL_CreateWindow("远岚", centered, centered, size.w, size.h,
            SDL_WINDOW_HIDDEN|SDL_WINDOW_RESIZABLE|SDL_WINDOW_ALLOW_HIGHDPI);
        if (!window_) throw std::runtime_error("Video window could not be created");
        SDL_SetWindowMinimumSize(window_,320,180);
        renderer_=SDL_CreateRenderer(window_,-1,SDL_RENDERER_ACCELERATED);
        if (!renderer_) renderer_=SDL_CreateRenderer(window_,-1,SDL_RENDERER_SOFTWARE);
        if (!renderer_) throw std::runtime_error("SDL renderer could not be created");
        // An SDL renderer can recreate the X11 window for its graphics visual.
        X11Surface surface(window_);
        SDL_RendererInfo info{};
        if (SDL_GetRendererInfo(renderer_,&info)==0 && info.name) rendererName_=info.name;
        updatePresentation();
        SDL_StopTextInput();
        input_.setTextMode(true); // Desktop text uses the user's system IME by default.
        event("text_input_state",{{"enabled",true}});
        fenceInput();
        frameReadyEvent_=SDL_RegisterEvents(1);
        frameReadyWindow_=SDL_GetWindowID(window_);
        inputThread_=SDL_ThreadID();
        SDL_AddEventWatch(observeFocusBoundary,this); focusObserverInstalled_=true;
        decoder_.setFrameReadyCallback(wakeForFrame,this);
        decoder_.setTraceTiming(writer_.videoTraceEnabled());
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
            if (!surface.refresh()) {stop("Video container closed"); break;}
            if (interrupted) {stop("local_signal"); break;}
            if (writer_.failed()) {stop("Event channel failed",true); break;}
            if (startDone_ && startResult_!=0) {stop("Media connection failed",true); break;}
            if (terminated_) {stop(terminationCode_==0?"host_ended_session":"Media connection terminated",terminationCode_!=0); break;}
            if (startDone_ && connected_ && !connectedEvent_) {
                connectedEvent_=true; connectedAtMs_=lastStatsMs_=monotonicMs();lastStatsUs_=monotonicUs(); input_.setConnected(true);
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
            // Never deliberately sleep with a frame already waiting. A frame
            // published after this check wakes SDL via the coalesced marker.
            const int waitMs=connectedEvent_ && decoder_.hasPending() ? 0 : 8;
            if (SDL_WaitEventTimeout(&e,waitMs)) {
                int budget=128;
                do {
                    if (rendered_ &&
                        ((e.type == SDL_WINDOWEVENT && e.window.windowID == frameReadyWindow_
                            && e.window.event == SDL_WINDOWEVENT_ENTER) ||
                         (e.type == SDL_MOUSEBUTTONDOWN && e.button.windowID == frameReadyWindow_
                            && SDL_GetKeyboardFocus() != window_))) {
                        surface.focus_from_pointer();
                    }
                    sdlEvent(e);
                } while (!stopping_ && --budget>0 && SDL_PollEvent(&e));
            }
            if (stopping_) break;
            collectClipboard();
            if (decoder_.failure!=DecodeFailure::None) {stop("Decoded frame does not match the requested format or dimensions",true); break;}
            audio_.maintain();
            const auto audioState=audio_.state();
            if(audioState!=lastAudioState_) {lastAudioState_=audioState; event("audio_state",{{"state",audioState},{"local_audio",audioState!="muted"},{"host_audio_changed",false}});}
            if (connectedEvent_) {
                uint64_t decodedSequence=0;
                auto* frame=decoder_.take(&decodedSequence,writer_.videoTraceEnabled()?&currentTiming_:nullptr);
                if (frame) {const bool ok=present(frame,decodedSequence,surface); av_frame_free(&frame); if(!ok) {stop("Video presentation failed",true); break;}}
                else if(repaintPending_ && texture_ && !paint()) {stop("Video repaint failed",true); break;}
                repaintPending_=false;
                if(rendered_ && lastDecoderState_!=decoder_.backend()) {
                    lastDecoderState_=decoder_.backend();
                    event("decoder_state",{{"decoder",lastDecoderState_},{"hardware_decoder",decoder_.hardware()},{"zero_copy",false},{"software_fallback",decoder_.fellBack()}});
                }
            }
            const auto now=monotonicMs(), last=decoder_.lastDecodedMs.load();
            // Low-frequency transport heartbeat is independent of decoded progress.
            Json feedback;
            if (transportFeedback_.poll(now,feedback)) event("transport_feedback",{{"feedback",std::move(feedback)}});
            if ((!connectedEvent_ && now-startedAt>30000) || (connectedEvent_ && !rendered_ && now-connectedAtMs_>15000) ||
                (rendered_ && now-last>5000)) {stop("Video progress timed out",true); break;}
            // Diagnostic heartbeat retains observed zero-progress windows.
            // Default cadence is unchanged; auto consumes transport, not this.
            if (rendered_ && now-lastStatsMs_>=1000 && (writer_.videoTraceEnabled() || decoder_.decoded.load()!=lastDecoded_))
                statistics(now);
        }
    } catch (const std::exception&) {stop("Viewer initialization or control transport failed",true);}
    if(writer_.videoTraceEnabled())statistics(monotonicMs(),true);
    cleanup();
    const bool cancelled=!failed_ && (!rendered_ || reason_=="cancelled");
    event(failed_?"failed":cancelled?"cancelled":"disconnected",{{"reason",reason_},{"code",failed_?3:cancelled?4:0},
          {"connection_stage",failedStage_.load()},{"connection_error",stageError_.load()},{"termination_code",terminationCode_.load()},
          {"rendered_frames",renderedFrames_},{"held",input_.heldCount()},{"resources_released",true},{"remote_app_quit_requested",false}});
    writer_.finish();
    return writer_.failed()?5:failed_?3:cancelled?4:0;
}
} // namespace viewer
