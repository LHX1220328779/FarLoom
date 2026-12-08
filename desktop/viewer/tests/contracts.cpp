// SPDX-License-Identifier: GPL-3.0-or-later
#include "protocol.hpp"
#include "input.hpp"
#include "ipc.hpp"
#include "text.hpp"
#include <iostream>
#include <stdexcept>
#include <tuple>
#include <unistd.h>

using namespace viewer;
extern "C" int extractVersionQuadFromString(const char*, int*);
namespace {
int checks=0;
void check(bool condition,const char* reason) {++checks; if(!condition) throw std::runtime_error(reason);}
template<class F> void rejects(F f,const char* reason) {bool caught=false; try {f();} catch(const std::exception&) {caught=true;} check(caught,reason);}
struct Sink : InputSink {
    std::vector<std::tuple<int,int,int,int>> records;
    std::string committed;
    int key(short k,char a,char m,char) override {records.emplace_back(1,uint16_t(k),a,m); return 0;}
    int button(char a,int b) override {records.emplace_back(2,b,a,0); return 0;}
    int position(short x,short y,short w,short h) override {records.emplace_back(3,x,y,w+h); return 0;}
    int scroll(short v,bool h) override {records.emplace_back(4,v,h,0); return 0;}
    int text(std::string_view s) override {committed+=s; return 0;}
};
SDL_KeyboardEvent key(SDL_Scancode sc,bool down,bool repeat=false,Uint16 mods=0) {
    SDL_KeyboardEvent e{}; e.type=down?SDL_KEYDOWN:SDL_KEYUP; e.repeat=repeat; e.keysym.scancode=sc; e.keysym.mod=mods; return e;
}
Json bootstrap() {
    // Synthetic material; no fixture opens a network connection or SDL device.
    return {{"protocol","farloom-noqt-viewer"},{"protocol_version",1},{"command","start"},{"request_id","test"},{"generation",7},
      {"authorization",{{"host_uuid","fixture-host"},{"app_id",-7},{"consent_generation",31},{"paired",true},{"tls_pin_verified",true}}},
      {"server",{{"address","192.0.2.1"},{"app_version","7.1.431.0"},{"gfe_version",""},{"rtsp_session_url","rtsp://192.0.2.1:48010"},{"codec_support",257}}},
      {"stream",{{"width",1920},{"height",1080},{"fps",60},{"bitrate_kbps",20000},{"codec","h264"},{"packet_size",1024},{"local_audio",true},
        {"remote_input_key","0102030405060708090a0b0c0d0e0f10"},{"remote_input_iv","12345678000000000000000000000000"}}}};
}
void protocol() {
    const auto j=bootstrap(); auto c=StartConfig::parse(j.dump());
    auto sunshine=j; sunshine["server"]["app_version"]="7.1.431.-1";
    const auto realVersion=StartConfig::parse(sunshine.dump()); int quad[4]{};
    check(realVersion.appVersion=="7.1.431.-1" && extractVersionQuadFromString(realVersion.appVersion.c_str(),quad)==0 &&
          quad[0]==7 && quad[1]==1 && quad[2]==431 && quad[3]==-1,"real Sunshine appversion changed or rejected by common-C");
    check(c.appId==-7 && c.stream.width==1920 && c.stream.streamingRemotely==STREAM_CFG_REMOTE,"wire configuration was not retained");
    check(uint8_t(c.stream.remoteInputAesKey[15])==16 && uint8_t(c.stream.remoteInputAesIv[0])==0x12,"AES bytes changed");
    auto bad=j; bad["authorization"]["tls_pin_verified"]=false;
    rejects([&]{StartConfig::parse(bad.dump());},"unverified launch accepted");
    bad=j; bad["stream"]["codec"]="av1";
    rejects([&]{StartConfig::parse(bad.dump());},"unsupported codec silently substituted");
    bad=j; bad["stream"]["width"]=1921;
    rejects([&]{StartConfig::parse(bad.dump());},"invalid 420 dimensions accepted");
    for(const auto& size:std::vector<std::pair<int,int>>{{1280,720},{1600,900},{1920,1200},{2560,1080}}) {
        bad=j;bad["stream"]["width"]=size.first;bad["stream"]["height"]=size.second;
        rejects([&]{StartConfig::parse(bad.dump());},"unsupported legacy size accepted");
    }
    for(const auto& size:std::vector<std::pair<int,int>>{{1920,1080},{2560,1440},{3840,2160}}) {
        auto tier=j;tier["stream"]["width"]=size.first;tier["stream"]["height"]=size.second;
        const auto parsed=StartConfig::parse(tier.dump());
        check(parsed.stream.width==size.first && parsed.stream.height==size.second && parsed.stream.bitrate==20000,"supported tier changed independent request");
    }
    bad=j; bad["stream"]["remote_input_iv"]="12345678000000010000000000000000";
    rejects([&]{StartConfig::parse(bad.dump());},"invalid rikey IV accepted");
    auto duplicate=j.dump(); duplicate.insert(1,"\"generation\":999,");
    rejects([&]{StartConfig::parse(duplicate);},"duplicate keys accepted");
    Json ctrl={{"protocol","farloom-noqt-viewer"},{"protocol_version",1},{"request_id","test"},{"generation",7},{"consent_generation",31},
               {"sequence",1},{"control_id","modal"},{"command","set_input_inhibited"},{"value",true}};
    check(Control::parse(ctrl.dump(),c,0).value,"valid inhibition rejected");
    rejects([&]{Control::parse(ctrl.dump(),c,1);},"replayed control accepted");
    ctrl["generation"]=6; rejects([&]{Control::parse(ctrl.dump(),c,0);},"stale session generation accepted");
    ctrl["generation"]=7; ctrl["consent_generation"]=30; rejects([&]{Control::parse(ctrl.dump(),c,0);},"stale consent generation accepted");
    ctrl["consent_generation"]=31; ctrl["command"]="clipboard"; ctrl.erase("value");
    rejects([&]{Control::parse(ctrl.dump(),c,0);},"unsupported action accepted");
    const auto event=envelope(c,"connecting",{{"requested",c.requested()}}).dump();
    check(event.find("01020304")==std::string::npos && event.find("12345678")==std::string::npos,"event exposed AES bytes");
    check(capabilities().at("hardware_decoder")=="runtime-probed" && capabilities().at("zero_copy")==false,"hardware capability falsely promised active/zero-copy decoder");
    auto next=j; next["stream"]["decoder"]="auto";
    next["host_capabilities"]={{"display_slots",{0,3}},{"host_audio",true},{"bitrate",false}};
    const auto hc=StartConfig::parse(next.dump()); check(hc.decoder=="auto" && hc.hostCapabilities.displaySlots.size()==2,"new optional bootstrap rejected");
    next["host_capabilities"]["display_slots"]={0,0}; rejects([&]{StartConfig::parse(next.dump());},"duplicate display slots accepted");
    ctrl["command"]="text_input"; ctrl["text"]="中文已提交😀";
    check(Control::parse(ctrl.dump(),c,0).text=="中文已提交😀","Unicode committed payload changed");
    ctrl["text"]=std::string("a\0b",3); rejects([&]{Control::parse(ctrl.dump(),c,0);},"embedded NUL accepted");
    check(!farloom_text::valid(std::string("\xc0\x80",2),32),"overlong UTF8 accepted");
    check(!farloom_text::valid(std::string("\xed\xa0\x80",3),32),"surrogate UTF8 accepted");
    ctrl["command"]="clipboard_write";ctrl["text"]="";ctrl["permission_id"]="explicit-1";
    check(Control::parse(ctrl.dump(),c,0).text.empty(),"explicit clipboard clear rejected");
    ctrl["text"]=std::string(16385,'x');rejects([&]{Control::parse(ctrl.dump(),c,0);},"oversized clipboard accepted");
}
void input() {
    Sink sink; Input in(sink,1920,1080); in.setConnected(true); in.setReady(true); in.setFocused(true);
    in.key(key(SDL_SCANCODE_LCTRL,true)); in.key(key(SDL_SCANCODE_C,true));
    check(in.heldCount()==2,"held chord not tracked");
    check((std::get<3>(sink.records.back())&MODIFIER_CTRL)!=0,"sent Ctrl not applied to chord");
    in.setInhibited(true);
    check(in.heldCount()==0 && !in.enabled(),"modal did not release and inhibit");
    check(std::get<1>(sink.records[2])==0x8043 && std::get<2>(sink.records[2])==KEY_ACTION_UP &&
          std::get<1>(sink.records[3])==0x80a2 && std::get<3>(sink.records[3])==0,"chord release order or modifiers wrong");
    const auto boundary=sink.records.size();
    in.setFocused(false); in.setFocused(true);
    in.key(key(SDL_SCANCODE_A,true));
    check(sink.records.size()==boundary,"focus gain cleared modality");
    in.setInhibited(false);
    in.key(key(SDL_SCANCODE_C,true,true)); in.key(key(SDL_SCANCODE_LCTRL,true));
    check(sink.records.size()==boundary,"held key replayed after cancelling modal");
    in.key(key(SDL_SCANCODE_C,false)); in.key(key(SDL_SCANCODE_LCTRL,false));
    in.key(key(SDL_SCANCODE_A,true,false,KMOD_CTRL));
    check(in.heldCount()==1 && std::get<3>(sink.records.back())==0,"local SDL Ctrl leaked into remote state");
    in.key(key(SDL_SCANCODE_A,false));
    check(in.enabled() && in.heldCount()==0,"cancelled modal did not permit fresh input");
    const Viewport viewport{0,100,1920,1080};
    SDL_MouseButtonEvent button{}; button.type=SDL_MOUSEBUTTONDOWN; button.button=SDL_BUTTON_LEFT; button.x=50; button.y=50;
    auto n=sink.records.size(); in.button(button,viewport);
    check(sink.records.size()==n,"letterbox press reached remote");
    button.y=150; in.button(button,viewport);
    check(in.pointerHeld(),"drag press not tracked");
    button.type=SDL_MOUSEBUTTONUP; button.y=2000; in.button(button,viewport);
    check(!in.pointerHeld() && std::get<2>(sink.records.back())==BUTTON_ACTION_RELEASE,"release outside video lost");
    button.type=SDL_MOUSEBUTTONDOWN; button.y=150; in.button(button,viewport); in.setFocused(false);
    check(!in.pointerHeld() && in.heldCount()==0,"blur retained mouse button");
    in.setFocused(true); in.setInhibited(true);
    std::array<Uint8,SDL_NUM_SCANCODES> physical{}; physical[SDL_SCANCODE_A]=1;
    in.quarantine(physical.data(),physical.size(),0); physical[SDL_SCANCODE_A]=0;
    in.quarantine(physical.data(),physical.size(),0); in.setInhibited(false);
    n=sink.records.size(); in.key(key(SDL_SCANCODE_A,true));
    check(sink.records.size()==n+1,"release during modal left permanent quarantine");
    in.quarantine(physical.data(),physical.size(),0);
    check(in.heldCount()==0 && std::get<2>(sink.records.back())==KEY_ACTION_UP,"redundant unpause barrier discarded the only key release");
    in.setConnected(false); check(in.heldCount()==0,"disconnect retained key");
    Sink nextSink; Input next(nextSink,1920,1080); next.setConnected(true); next.setReady(true); next.setFocused(true);
    next.key(key(SDL_SCANCODE_A,true)); check(next.heldCount()==1,"fresh session inherited stale inhibition");
    const auto v=fitViewport(1000,1000,1920,1080);
    check(v.w==1000 && v.h==562 && v.y==219,"aspect-preserving viewport changed");
    Sink imeSink; Input ime(imeSink,1920,1080); ime.setConnected(true); ime.setReady(true); ime.setFocused(true); ime.setTextMode(true);
    auto printable=key(SDL_SCANCODE_A,true);printable.keysym.sym=SDLK_a;ime.key(printable);
    check(imeSink.records.empty(),"text input also sent printable physical key");
    ime.setComposing(true);ime.key(key(SDL_SCANCODE_RETURN,true));
    check(imeSink.records.empty(),"IME candidate Return leaked to remote");
    ime.setComposing(false);check(ime.text("你好😀"),"Unicode commit failed");check(imeSink.committed=="你好😀","Unicode commit changed");
    ime.setInhibited(true);check(!ime.text("late"),"modal admitted late text commit");
}
void pipes() {
    int fds[2]; check(pipe(fds)==0,"pipe failed");
    { PipeReader reader(fds[0]); const std::string first="{\"command\":\"";
      check(write(fds[1],first.data(),first.size())==ssize_t(first.size()),"partial fixture write failed"); std::string line;
      check(!reader.next(line,128),"partial control treated as whole record");
      const std::string rest="cancel\"}\n"; check(write(fds[1],rest.data(),rest.size())==ssize_t(rest.size()),"fixture continuation write failed");
      check(reader.next(line,128) && line=="{\"command\":\"cancel\"}","split private pipe record changed");
      close(fds[1]); check(!reader.next(line,128) && reader.eof(),"parent EOF not observed"); }
    close(fds[0]);
    check(pipe(fds)==0,"event pipe failed");
    { EventWriter writer(fds[1]); writer.send({{"event","stopping"}}); writer.send({{"event","cancelled"}}); writer.finish(); check(!writer.failed(),"event drain failed"); }
    close(fds[1]); char buf[256]; const auto n=read(fds[0],buf,sizeof(buf));
    check(n>0 && std::string(buf,size_t(n))=="{\"event\":\"stopping\"}\n{\"event\":\"cancelled\"}\n","terminal event ordering changed"); close(fds[0]);
}
}
int main() {
    try {protocol(); input(); pipes(); std::cout<<"{\"passed\":true,\"checks\":"<<checks<<",\"scope\":\"protocol and input lifecycle; no network, display or GPU\"}\n"; return 0;}
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
}
