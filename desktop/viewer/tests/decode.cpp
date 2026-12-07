// SPDX-License-Identifier: GPL-3.0-or-later
#include "decoder.hpp"
#include "codec-samples.hpp"
#include <iostream>
#include <stdexcept>

using namespace viewer;
void check(bool value,const char* reason) {if(!value) throw std::runtime_error(reason);}
void decode(const uint8_t* data,size_t size,int format) {
    Decoder decoder(1280,720,format);
    check(decoder.setup(format,1280,720)==0,"software decoder setup failed");
    LENTRY entry{}; entry.data=reinterpret_cast<char*>(const_cast<uint8_t*>(data)); entry.length=int(size);
    DECODE_UNIT du{}; du.fullLength=int(size); du.bufferList=&entry; du.frameType=FRAME_TYPE_IDR;
    check(decoder.submit(&du)==DR_OK,"actual fixture decode failed");
    AVFrame* frame=decoder.take();
    check(frame && frame->width==1280 && frame->height==720 && frame->format==AV_PIX_FMT_YUV420P,"actual decoded frame metadata differs");
    av_frame_free(&frame);
    check(decoder.decoded==1 && decoder.lastDecodedMs>0,"decoded progress missing");
    decoder.stop(); decoder.cleanup();
    check(decoder.take()==nullptr,"decoder cleanup retained pending frame");
    // No fake render or SDL display setup: this proves decoding only.
}
int main() {
    try {decode(k_H264TestFrame,sizeof(k_H264TestFrame),VIDEO_FORMAT_H264); decode(k_HEVCMainTestFrame,sizeof(k_HEVCMainTestFrame),VIDEO_FORMAT_H265);
        std::cout<<"{\"passed\":true,\"fixtures\":2,\"scope\":\"actual upstream 720p H264/HEVC CPU decode only; no network, SDL display, audio or GPU\"}\n"; return 0;}
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
}
