// SPDX-License-Identifier: GPL-3.0-or-later
// The real Session::control/sdlEvent/stop and Input methods execute here. Linker
// wrappers observe their queued output and SDL fences; no SDL device is opened.
#include "session.hpp"
#include <array>
#include <cstdio>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <unistd.h>

namespace {
struct Wire { int kind, value, action, modifiers, flags; };
std::vector<Wire> wire;
std::vector<viewer::Json> expectedEvents;
std::array<Uint8,SDL_NUM_SCANCODES> physical{};
Uint32 physicalButtons=0;
int checks=0, pumps=0, flushes=0;
bool captured=false, rejectBitrate=false, rejectRelease=false;
void check(bool value,const char* reason) {++checks;if(!value)throw std::runtime_error(reason);}
void reset() {wire.clear();expectedEvents.clear();physical.fill(0);physicalButtons=0;pumps=flushes=0;captured=rejectBitrate=rejectRelease=false;}
viewer::Json bootstrap() {
    return {{"protocol","farloom-noqt-viewer"},{"protocol_version",1},{"command","start"},{"request_id","input-contract"},{"generation",7},
        {"authorization",{{"host_uuid","fixture-host"},{"app_id",-7},{"consent_generation",31},{"paired",true},{"tls_pin_verified",true}}},
        {"server",{{"address","192.0.2.1"},{"app_version","7.1.431.0"},{"gfe_version",""},{"rtsp_session_url","rtsp://192.0.2.1:48010"},{"codec_support",257}}},
        {"stream",{{"width",1920},{"height",1080},{"fps",60},{"bitrate_kbps",20000},{"codec","h264"},{"packet_size",1024},{"local_audio",true},
            {"remote_input_key","0102030405060708090a0b0c0d0e0f10"},{"remote_input_iv","12345678000000000000000000000000"}}},
        {"host_capabilities",{{"display_slots",{0,1}},{"host_audio",true},{"bitrate",true}}}};
}
SDL_Event key(SDL_Scancode scan,bool down) {
    SDL_Event e{};e.type=down?SDL_KEYDOWN:SDL_KEYUP;e.key.windowID=123;e.key.keysym.scancode=scan;
    e.key.keysym.sym=scan==SDL_SCANCODE_C?SDLK_c:0;
    e.key.keysym.mod=physical[SDL_SCANCODE_LCTRL]?KMOD_CTRL:0;
    physical[size_t(scan)]=down;
    return e;
}
SDL_Event button(bool down,Uint8 which=SDL_BUTTON_LEFT,int x=400,int y=300) {
    SDL_Event e{};e.type=down?SDL_MOUSEBUTTONDOWN:SDL_MOUSEBUTTONUP;
    e.button.windowID=123;e.button.button=which;e.button.x=x;e.button.y=y;
    if(down)physicalButtons|=SDL_BUTTON(which);else physicalButtons&=~SDL_BUTTON(which);
    return e;
}
SDL_Event focus(bool value) {SDL_Event e{};e.type=SDL_WINDOWEVENT;e.window.windowID=123;e.window.event=value?SDL_WINDOWEVENT_FOCUS_GAINED:SDL_WINDOWEVENT_FOCUS_LOST;return e;}
bool isRelease(const Wire& w) {return (w.kind==1&&w.action==KEY_ACTION_UP)||(w.kind==2&&w.action==BUTTON_ACTION_RELEASE);}
}

extern "C" {
int __wrap_LiSendKeyboardEvent2(short k,char a,char m,char f) {
    wire.push_back({1,uint16_t(k),a,m,f});
    return (rejectBitrate&&f==0x40&&uint16_t(k)>=0x5201&&uint16_t(k)<=0x5264)||(rejectRelease&&a==KEY_ACTION_UP)?-1:0;
}
int __wrap_LiSendMouseButtonEvent(char a,int b) {wire.push_back({2,b,a,0,0});return rejectRelease&&a==BUTTON_ACTION_RELEASE?-1:0;}
int __wrap_LiSendMousePositionEvent(short x,short y,short w,short h) {wire.push_back({3,x,y,w,h});return 0;}
int __wrap_LiSendHighResScrollEvent(short n) {wire.push_back({4,n,0,0,0});return 0;}
int __wrap_LiSendHighResHScrollEvent(short n) {wire.push_back({4,n,1,0,0});return 0;}
void __wrap_SDL_PumpEvents() {++pumps;}
const Uint8* __wrap_SDL_GetKeyboardState(int* n) {if(n)*n=int(physical.size());return physical.data();}
Uint32 __wrap_SDL_GetMouseState(int*,int*) {return physicalButtons;}
int __wrap_SDL_CaptureMouse(SDL_bool enabled) {captured=enabled==SDL_TRUE;return 0;}
void __wrap_SDL_FlushEvents(Uint32 first,Uint32 last) {check(first==SDL_KEYDOWN&&(last==SDL_MOUSEWHEEL||last==SDL_TEXTINPUT),"fence discarded lifecycle records");++flushes;}
void __wrap_SDL_GetWindowSize(SDL_Window*,int* w,int* h) {*w=1920;*h=1080;}
void __wrap_SDL_StartTextInput() {}
void __wrap_SDL_StopTextInput() {}
void __wrap_SDL_SetTextInputRect(const SDL_Rect*) {}
}

namespace viewer {
struct SessionInputContract {
    static void dispatch(Session& s, SDL_Event e) {
        Session::observeFocusBoundary(&s,&e);
        s.sdlEvent(e);
    }
    static void scenario(const std::function<void(Session&)>& run) {
        reset();int input[2];check(pipe(input)==0,"input pipe creation failed");
        FILE* output=std::tmpfile();check(output!=nullptr,"event temporary file failed");
        {
            auto config=StartConfig::parse(bootstrap().dump());
            PipeReader reader(input[0]);EventWriter writer(fileno(output));
            {
                Session session(config,reader,writer);
                // Unit-test setup only; no connection, decoder, window or
                // product process is started and this is not GUI acceptance.
                session.connectedEvent_=session.rendered_=true;
                session.frameReadyWindow_=123;session.inputThread_=SDL_ThreadID();
                session.input_.setConnected(true);session.input_.setReady(true);
                session.input_.setFocused(true);session.input_.setTextMode(true);
                run(session);
            }
            writer.finish();check(!writer.failed(),"test event drain failed");
            std::rewind(output);std::array<char,65536> line{};std::vector<Json> events;
            while(std::fgets(line.data(),int(line.size()),output)) events.push_back(Json::parse(line.data()));
            for(const auto& expected:expectedEvents) {
                bool found=false;
                for(const auto& actual:events) {
                    bool matches=true;
                    for(auto it=expected.begin();it!=expected.end();++it)
                        if(!actual.contains(it.key()) || actual.at(it.key())!=it.value()) matches=false;
                    if(matches) found=true;
                }
                check(found,"actual Session result event did not report send rejection accurately");
            }
        }
        close(input[0]);close(input[1]);std::fclose(output);
    }
    static void command(Session& s,const char* action,Json extra=Json::object()) {
        auto c=Json{{"protocol","farloom-noqt-viewer"},{"protocol_version",1},{"request_id","input-contract"},
            {"generation",7},{"consent_generation",31},{"sequence",s.sequence_+1},{"control_id","input-order"},{"command",action}};
        c.update(extra);s.control(Control::parse(c.dump(),s.config_,s.sequence_));
    }
    static void hold(Session& s) {
        dispatch(s,key(SDL_SCANCODE_LCTRL,true));dispatch(s,key(SDL_SCANCODE_C,true));dispatch(s,button(true));
        check(s.input_.heldCount()==3&&captured,"ordinary drag/chord did not become held");
    }
    static void all() {
        scenario([](Session& s) {
            dispatch(s,focus(false));
            auto gain=focus(true);
            Session::observeFocusBoundary(&s,&gain);
            // A fresh key arrives in the same SDL pump after focus. Its global
            // state is already down when the queued focus event is dispatched.
            auto first=key(SDL_SCANCODE_RETURN,true);
            const auto oldFlushes=flushes;
            s.sdlEvent(gain);
            s.sdlEvent(first);
            check(flushes==oldFlushes,"focus regain discarded the first queued key/text commit");
            check(s.input_.heldCount()==1&&wire.back().value==0x800d&&wire.back().action==KEY_ACTION_DOWN,
                  "focus regain quarantined fresh input using future SDL state");
            dispatch(s,key(SDL_SCANCODE_RETURN,false));
            check(s.input_.heldCount()==0,"first resumed key did not release");
        });
        scenario([](Session& s) {
            hold(s);auto mark=wire.size();const auto oldPumps=pumps,oldFlushes=flushes;
            for(int percent:{60,80,100}) {
                command(s,"set_bitrate",{{"percent",percent}});
                check(s.input_.heldCount()==3&&captured,"bitrate prematurely released an active drag/chord");
                check(pumps==oldPumps&&flushes==oldFlushes,"bitrate discarded queued input");
                const auto& sent=wire.back();check(sent.kind==1&&sent.value==0x5200+percent&&sent.action==KEY_ACTION_DOWN&&sent.modifiers==0&&sent.flags==0x40,
                    "bitrate wire command or modifier isolation changed");
            }
            check(wire.size()==mark+3,"bitrate emitted synthetic release events");
            SDL_Event motion{};motion.type=SDL_MOUSEMOTION;motion.motion.windowID=123;motion.motion.x=2200;motion.motion.y=600;dispatch(s,motion);
            check(wire.back().kind==3&&wire.back().value==1919&&wire.back().action==600,"drag motion no longer clamps outside video");
            dispatch(s,button(false,SDL_BUTTON_LEFT,2200,600));
            check(!captured&&s.input_.heldCount()==2&&wire.back().kind==2&&wire.back().action==BUTTON_ACTION_RELEASE,"physical drag release lost");
            dispatch(s,key(SDL_SCANCODE_C,false));dispatch(s,key(SDL_SCANCODE_LCTRL,false));
            check(s.input_.heldCount()==0,"physical chord release lost");
        });
        scenario([](Session& s) {
            hold(s);auto n=wire.size();s.hostCapabilities_.bitrate=false;
            command(s,"set_bitrate",{{"percent",75}});
            check(wire.size()==n&&s.input_.heldCount()==3&&captured,"unsupported bitrate changed input authority");
            s.hostCapabilities_.bitrate=true;rejectBitrate=true;
            command(s,"set_bitrate",{{"percent",75}});
            check(wire.size()==n+1&&s.input_.heldCount()==3&&captured,"rejected bitrate send released ordinary input");
            expectedEvents.push_back({{"event","media_control_sent"},{"command","set_bitrate"},{"queued",false},{"host_confirmed",false}});
            rejectBitrate=false;command(s,"disconnect");
            check(s.stopping_&&s.input_.heldCount()==0&&!captured,"disconnect stopped preserving release after bitrate rejection");
        });
        scenario([](Session& s) {
            hold(s);const auto n=wire.size();const auto sequence=s.sequence_;
            for(const auto& invalid:std::vector<Json>{
                    {{"percent",75},{"generation",6}},
                    {{"percent",75},{"consent_generation",30}},
                    {{"percent",75},{"sequence",0}}}) {
                bool rejected=false;
                try {command(s,"set_bitrate",invalid);} catch(const std::runtime_error&) {rejected=true;}
                check(rejected&&s.sequence_==sequence&&wire.size()==n&&s.input_.heldCount()==3,
                    "bitrate bypassed stale session, consent or sequence validation");
            }
            s.rendered_=false;command(s,"set_bitrate",{{"percent",75}});
            check(wire.size()==n&&s.input_.heldCount()==3,"unpresented session accepted bitrate");
            s.rendered_=true;s.connectedEvent_=false;command(s,"set_bitrate",{{"percent",75}});
            check(wire.size()==n&&s.input_.heldCount()==3,"unconnected session accepted bitrate");
        });
        scenario([](Session& s) {
            hold(s);command(s,"set_bitrate",{{"percent",65}});auto n=wire.size();
            command(s,"switch_display",{{"slot",1}});
            check(s.input_.heldCount()==0&&!captured&&flushes==1,"display change lost its input fence");
            check(wire.size()==n+4&&isRelease(wire[n])&&isRelease(wire[n+1])&&isRelease(wire[n+2])&&wire.back().value==0x4601,
                "display switch no longer queues releases before media control");
            check(wire[n].value==0x8043&&wire[n+1].value==0x80a2,"modifier release ordering changed");
        });
        scenario([](Session& s) {
            hold(s);command(s,"set_bitrate",{{"percent",70}});dispatch(s,focus(false));
            check(s.input_.heldCount()==0&&!captured&&!s.input_.enabled(),"blur did not release and gate input");
            dispatch(s,focus(true));auto n=wire.size();dispatch(s,button(true));dispatch(s,key(SDL_SCANCODE_C,true));
            check(wire.size()==n,"focus regain replayed physically held input");
            dispatch(s,button(false));dispatch(s,key(SDL_SCANCODE_C,false));dispatch(s,key(SDL_SCANCODE_LCTRL,false));
            dispatch(s,button(true));check(s.input_.pointerHeld(),"fresh drag remained quarantined after release");
            command(s,"set_input_inhibited",{{"value",true}});
            check(!s.input_.enabled()&&!s.input_.pointerHeld()&&!captured,"modal did not release/inhibit");
            command(s,"set_bitrate",{{"percent",90}});
            check(!s.input_.enabled(),"bitrate enabled inhibited input");
            command(s,"set_input_inhibited",{{"value",false}});n=wire.size();dispatch(s,button(true));
            check(wire.size()==n,"unpause replayed the old held button");
            dispatch(s,button(false));dispatch(s,button(true));command(s,"release_input");
            check(!s.input_.pointerHeld()&&!captured,"explicit release lost its fence");
        });
        scenario([](Session& s) {
            hold(s);command(s,"set_bitrate",{{"percent",50}});rejectRelease=true;
            s.stop("network terminated",true);
            check(s.stopping_&&s.input_.heldCount()==0&&s.input_.releaseFailed()&&!captured,"failed network release was silently claimed successful");
            check(isRelease(wire.back()),"network stop omitted best-effort release attempt");
        });
    }
};
}
int main() {
    try {viewer::SessionInputContract::all();std::cout<<"{\"passed\":true,\"checks\":"<<checks<<",\"scope\":\"actual Session input ordering; fake send/SDL boundary; no network, display, media or latency measurement\"}\n";return 0;}
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}
