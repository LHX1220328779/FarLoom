// SPDX-License-Identifier: GPL-3.0-or-later
#include "decoder.hpp"
#include <chrono>
#include <cstring>

namespace viewer {
int64_t monotonicMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
Decoder::~Decoder() { cleanup(); }
int Decoder::setup(int format, int width, int height) {
    if (context_ || format != format_ || width != width_ || height != height_) return -1;
    const auto id = format==VIDEO_FORMAT_H264 ? AV_CODEC_ID_H264 : format==VIDEO_FORMAT_H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_NONE;
    const auto* codec = avcodec_find_decoder(id);
    if (!codec) return -1;
    context_=avcodec_alloc_context3(codec);
    scratch_=av_frame_alloc();
    packet_=av_packet_alloc();
    if (!context_ || !scratch_ || !packet_) { cleanup(); return -1; }
    context_->width=width_; context_->height=height_;
    context_->thread_count=2;
    context_->thread_type=FF_THREAD_SLICE;
    context_->flags |= AV_CODEC_FLAG_LOW_DELAY;
    context_->get_format=[](AVCodecContext*, const AVPixelFormat* formats) {
        for (auto p=formats; *p!=AV_PIX_FMT_NONE; ++p)
            if (*p==AV_PIX_FMT_YUV420P || *p==AV_PIX_FMT_YUVJ420P) return *p;
        return AV_PIX_FMT_NONE;
    };
    if (avcodec_open2(context_,codec,nullptr)<0) { cleanup(); return -1; }
    accepting_=true;
    return 0;
}
int Decoder::receive() {
    while (true) {
        const int ret=avcodec_receive_frame(context_,scratch_);
        if (ret==AVERROR(EAGAIN) || ret==AVERROR_EOF) return DR_OK;
        if (ret<0) return DR_NEED_IDR;
        if (scratch_->width!=width_ || scratch_->height!=height_) {
            failure=DecodeFailure::SizeMismatch; av_frame_unref(scratch_); return DR_NEED_IDR;
        }
        if (scratch_->format!=AV_PIX_FMT_YUV420P && scratch_->format!=AV_PIX_FMT_YUVJ420P) {
            failure=DecodeFailure::PixelFormat; av_frame_unref(scratch_); return DR_NEED_IDR;
        }
        auto* frame=av_frame_clone(scratch_);
        av_frame_unref(scratch_);
        if (!frame) { failure=DecodeFailure::Allocation; return DR_NEED_IDR; }
        ++decoded;
        lastDecodedMs=monotonicMs();
        std::lock_guard<std::mutex> lock(mutex_);
        if (pending_) { av_frame_free(&pending_); ++superseded; }
        pending_=frame;
    }
}
int Decoder::submit(PDECODE_UNIT du) {
    if (!accepting_) return DR_OK;
    if (!context_ || !du || du->fullLength<=0 || du->fullLength>16*1024*1024) return DR_NEED_IDR;
    av_packet_unref(packet_);
    // av_new_packet supplies AV_INPUT_BUFFER_PADDING_SIZE zero bytes.
    if (av_new_packet(packet_,du->fullLength)<0) { failure=DecodeFailure::Allocation; return DR_NEED_IDR; }
    size_t offset=0;
    for (auto* part=du->bufferList; part; part=part->next) {
        if (!part->data || part->length<=0 || size_t(part->length)>size_t(du->fullLength)-offset) {
            av_packet_unref(packet_); return DR_NEED_IDR;
        }
        std::memcpy(packet_->data+offset,part->data,size_t(part->length)); offset+=size_t(part->length);
    }
    if (offset!=size_t(du->fullLength)) { av_packet_unref(packet_); return DR_NEED_IDR; }
    ++submitted;
    packet_->pts=int64_t(du->presentationTimeUs);
    int result=avcodec_send_packet(context_,packet_);
    if (result==AVERROR(EAGAIN)) {
        if (receive()!=DR_OK) { av_packet_unref(packet_); avcodec_flush_buffers(context_); return DR_NEED_IDR; }
        result=avcodec_send_packet(context_,packet_);
    }
    av_packet_unref(packet_);
    if (result<0) { avcodec_flush_buffers(context_); return DR_NEED_IDR; }
    result=receive();
    if (result!=DR_OK) avcodec_flush_buffers(context_);
    return result;
}
AVFrame* Decoder::take() {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* frame=pending_; pending_=nullptr; return frame;
}
void Decoder::cleanup() {
    accepting_=false;
    avcodec_free_context(&context_); av_frame_free(&scratch_); av_packet_free(&packet_);
    std::lock_guard<std::mutex> lock(mutex_);
    av_frame_free(&pending_);
}
} // namespace viewer
