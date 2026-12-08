// SPDX-License-Identifier: GPL-3.0-or-later
#include "decoder.hpp"
#include "video-fixture.hpp"
#include <iostream>
#include <stdexcept>

using namespace viewer;
void check(bool value,const char* reason) {if(!value) throw std::runtime_error(reason);}
void decode(const uint8_t* data,size_t size,int format) {
    Decoder decoder(1920,1080,format);
    check(decoder.setup(format,1920,1080)==0,"software decoder setup failed");
    LENTRY entry{}; entry.data=reinterpret_cast<char*>(const_cast<uint8_t*>(data)); entry.length=int(size);
    DECODE_UNIT du{}; du.fullLength=int(size); du.bufferList=&entry; du.frameType=FRAME_TYPE_IDR;
    check(decoder.submit(&du)==DR_OK,"actual fixture decode failed");
    AVFrame* frame=decoder.take();
    check(frame && frame->width==1920 && frame->height==1080 && frame->format==AV_PIX_FMT_YUV420P,"actual decoded frame metadata differs");
    av_frame_free(&frame);
    check(decoder.decoded==1 && decoder.lastDecodedMs>0,"decoded progress missing");
    decoder.stop(); decoder.cleanup();
    check(decoder.take()==nullptr,"decoder cleanup retained pending frame");
    Decoder mismatch(2560,1440,format);
    check(mismatch.setup(format,2560,1440)==0,"2K mismatch setup failed");
    check(mismatch.submit(&du)==DR_NEED_IDR && mismatch.failure==DecodeFailure::SizeMismatch,
          "actual 1080p frame must fail a 2K request");
    check(mismatch.take()==nullptr,"mismatched frame must never reach presentation");
    // No fake render or SDL display setup: this proves decoding only.
}
int main() {
    try {const auto h264=videoFixture(); const auto hevc=videoFixture("libx265"); decode(h264.data(),h264.size(),VIDEO_FORMAT_H264); decode(hevc.data(),hevc.size(),VIDEO_FORMAT_H265);
        std::cout<<"{\"passed\":true,\"fixtures\":2,\"scope\":\"actual generated 1080p H264/HEVC CPU decode only; no network, SDL display, audio or GPU\"}\n"; return 0;}
    catch(const std::exception& e) {std::cerr<<e.what()<<'\n'; return 1;}
}
