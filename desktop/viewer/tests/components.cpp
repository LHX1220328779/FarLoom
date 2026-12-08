// SPDX-License-Identifier: GPL-3.0-or-later
// Runs only inside the explicit private X11/Pulse sandbox, never regular ctest.
#include "decoder.hpp"
#include "render.hpp"
#include "audio.hpp"
#include "clipboard_x11.h"
#include "video-fixture.hpp"
#include <opus.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <unistd.h>
using namespace viewer;
void check(bool value,const char* why){if(!value)throw std::runtime_error(why);}
AVFrame* sample(Decoder& decoder) {
    static const auto bytes=videoFixture();
    LENTRY part{};part.data=reinterpret_cast<char*>(const_cast<uint8_t*>(bytes.data()));part.length=int(bytes.size());
    DECODE_UNIT frame{};frame.frameType=FRAME_TYPE_IDR;frame.fullLength=part.length;frame.bufferList=&part;
    check(decoder.submit(&frame)==DR_OK,"CPU decode failed");auto* out=decoder.take();check(out,"CPU decode returned no actual frame");return out;
}
void render() {
    Decoder decoder(1920,1080,VIDEO_FORMAT_H264);
    check(decoder.setup(VIDEO_FORMAT_H264,1920,1080)==0,"decode setup failed");
    AVFrame* frame=sample(decoder);
    check(SDL_Init(SDL_INIT_VIDEO|SDL_INIT_EVENTS)==0,"private SDL init failed");
    auto* window=SDL_CreateWindow("FarLoom private decode presentation",50,50,800,600,SDL_WINDOW_SHOWN|SDL_WINDOW_RESIZABLE);
    check(window,"private SDL window failed");auto* renderer=SDL_CreateRenderer(window,-1,SDL_RENDERER_SOFTWARE);
    check(renderer,"software renderer failed");SDL_Texture* texture=nullptr;int format=AV_PIX_FMT_NONE;
    check(uploadFrame(renderer,texture,format,frame) && paintFrame(renderer,texture,frame->width,frame->height),"actual frame presentation failed");
    auto* pixels=SDL_CreateRGBSurfaceWithFormat(0,800,600,32,SDL_PIXELFORMAT_ARGB8888);
    check(pixels && SDL_RenderReadPixels(renderer,nullptr,pixels->format->format,pixels->pixels,pixels->pitch)==0,"SDL presentation readback failed");
    const auto center=*reinterpret_cast<Uint32*>(static_cast<Uint8*>(pixels->pixels)+300*pixels->pitch+400*4);
    const auto corner=*reinterpret_cast<Uint32*>(static_cast<Uint8*>(pixels->pixels)+20*pixels->pitch+20*4);
    Uint8 cr,cg,cb,br,bg,bb;SDL_GetRGB(center,pixels->format,&cr,&cg,&cb);SDL_GetRGB(corner,pixels->format,&br,&bg,&bb);
    check(br<3 && bg<3 && bb<3,"letterbox was not black");
    check(int(cr)+cg+cb>30,"decoded fixture was not visibly presented");
    auto color=[&](int x,int y,int channel){Uint8 r,g,b;const auto pixel=*reinterpret_cast<Uint32*>(static_cast<Uint8*>(pixels->pixels)+y*pixels->pitch+x*4);
        SDL_GetRGB(pixel,pixels->format,&r,&g,&b);const int c[]={r,g,b};return c[channel];};
    check(color(200,180,0)>color(200,180,1)+80 && color(200,180,0)>color(200,180,2)+80,"red quadrant corrupted");
    check(color(600,180,1)>color(600,180,0)+80 && color(600,180,1)>color(600,180,2)+80,"green quadrant corrupted");
    check(color(200,400,2)>color(200,400,0)+80 && color(200,400,2)>color(200,400,1)+80,"blue quadrant corrupted");
    check(SDL_SaveBMP(pixels,"/evidence/software-present.bmp")==0,"readback artifact failed");
    SDL_FreeSurface(pixels);
    SDL_SetWindowSize(window,960,540);SDL_PumpEvents();
    check(paintFrame(renderer,texture,frame->width,frame->height),"resize repaint lost last video frame");
    SDL_DestroyTexture(texture);SDL_DestroyRenderer(renderer);SDL_DestroyWindow(window);av_frame_free(&frame);decoder.cleanup();
    std::cout<<"{\"component\":\"software_decode_sdl_present\",\"passed\":true,\"center_rgb\":["<<int(cr)<<","<<int(cg)<<","<<int(cb)<<"],\"physical_scanout\":false}\n";
}
void clipboard() {
    farloom_clipboard::X11Clipboard left,right;
    const auto fence=[](const std::function<void()>& work){work();};
    check(left.available() && right.available(),"private clipboard unavailable");
    const std::string a="主控中文 → 被控\nemoji 😀\n",b="被控剪贴板 → 主控\n第二行";
    check(left.request(true,a,fence).ok,"left clipboard write failed");
    auto got=right.request(false,"",fence);check(got.ok && got.text==a,"actual X11 left-to-right content mismatch");
    check(right.request(true,b,fence).ok,"right clipboard write failed");
    got=left.request(false,"",fence);check(got.ok && got.text==b,"actual X11 right-to-left content mismatch");
    const std::string maximum(16384,'x');
    check(left.request(true,maximum,fence).ok,"maximum clipboard rejected");
    got=right.request(false,"",fence);check(got.ok && got.text==maximum,"maximum clipboard truncated");
    check(!right.request(true,std::string(16385,'x'),fence).ok,"oversize clipboard was written");
    const auto denied=[](const std::function<void()>&){throw std::runtime_error("expired");};
    check(!right.request(true,"forbidden",denied).ok,"expired authorization wrote clipboard");
    got=right.request(false,"",fence);check(got.ok && got.text==maximum,"rejected clipboard write altered content");
    check(left.request(true,"",fence).ok,"empty clipboard failed");
    got=right.request(false,"",fence);check(got.ok && got.text.empty(),"clipboard clear mismatch");
    right.stop();left.stop();
    std::cout<<"{\"component\":\"x11_clipboard_actual_bidirectional_selection\",\"passed\":true,\"max_bytes\":16384,\"tls_session_test\":false}\n";
}
void audio() {
    OPUS_MULTISTREAM_CONFIGURATION c{};c.sampleRate=48000;c.channelCount=2;c.streams=1;c.coupledStreams=1;c.samplesPerFrame=480;c.mapping[0]=0;c.mapping[1]=1;
    Audio audio(true);check(audio.init(c)==0 && audio.state()=="playing","private Pulse audio setup failed");
    int err=0;auto* encoder=opus_encoder_create(48000,2,OPUS_APPLICATION_AUDIO,&err);check(encoder && err==OPUS_OK,"Opus encoder fixture failed");
    float pcm[960];unsigned char encoded[4000];
    auto play=[&](int frames) {
        for(int i=0;i<frames;++i) {
            for(int j=0;j<480;++j){const auto value=float(std::sin(2*3.141592653589793*440*(i*480+j)/48000.0)*0.25);pcm[j*2]=pcm[j*2+1]=value;}
            const auto n=opus_encode_float(encoder,pcm,480,encoded,sizeof(encoded));check(n>0,"Opus encoding failed");
            audio.sample(reinterpret_cast<char*>(encoded),n);SDL_Delay(10);
        }
    };
    SDL_Delay(200);play(100);const auto before=audio.queuedFrames();
    check(audio.setEnabled(false) && audio.state()=="muted","audio mute failed");play(50);
    check(audio.queuedFrames()==before,"muted audio still queued output");
    check(audio.setEnabled(true) && audio.state()=="playing","audio unmute failed");play(100);
    check(audio.queuedFrames()>before,"audio did not resume");
    audio.cleanup();opus_encoder_destroy(encoder);
    std::cout<<"{\"component\":\"opus_sdl_private_pulse\",\"passed\":true,\"queued_frames\":"<<audio.queuedFrames()<<",\"capture_requires_pcm_check\":true}\n";
}
int main(int argc,char** argv) {
    try {
        check(std::getenv("FARLOOM_PRIVATE_MEDIA_TEST") && access("/dev/dri",F_OK)!=0 && access("/dev/nvidia0",F_OK)!=0,"private no-GPU test environment required");
        render();if (argc < 2 || std::string(argv[1]) != "--video-only") {clipboard();audio();}
        Decoder automatic(1920,1080,VIDEO_FORMAT_H264,"auto");
        check(automatic.setup(VIDEO_FORMAT_H264,1920,1080)==0,"auto did not safely fall back with no GPU");
        AVFrame* frame=sample(automatic);check(!automatic.hardware() && automatic.fellBack(),"no-GPU fallback mislabeled");av_frame_free(&frame);automatic.cleanup();
        Decoder explicitHw(1920,1080,VIDEO_FORMAT_H264,"vaapi");check(explicitHw.setup(VIDEO_FORMAT_H264,1920,1080)!=0,"explicit unavailable hardware silently downgraded");
        SDL_Quit();std::cout<<"{\"passed\":true,\"scope\":\"private software components; no network or physical GPU\"}\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';SDL_Quit();return 1;}
}
