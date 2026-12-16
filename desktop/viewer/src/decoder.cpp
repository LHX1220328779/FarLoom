// SPDX-License-Identifier: GPL-3.0-or-later
#include "decoder.hpp"
#include <chrono>
#include <cstring>
#include <time.h>

namespace viewer {
int64_t monotonicMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
int64_t monotonicUs() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC,&now);
    return int64_t(now.tv_sec)*1000000+now.tv_nsec/1000;
}
Decoder::~Decoder() { cleanup(); }
bool Decoder::open(AVHWDeviceType type) {
    const auto id = format_==VIDEO_FORMAT_H264 ? AV_CODEC_ID_H264 : format_==VIDEO_FORMAT_H265 ? AV_CODEC_ID_HEVC : AV_CODEC_ID_NONE;
    const auto* codec = avcodec_find_decoder(id);
    if (!codec) return false;
    AVBufferRef* device=nullptr;
    hardwareFormat_=AV_PIX_FMT_NONE;
    if(type!=AV_HWDEVICE_TYPE_NONE) {
        for(int i=0;;++i) {
            const auto* config=avcodec_get_hw_config(codec,i);
            if(!config) return false;
            if(config->device_type==type && (config->methods&AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)) {hardwareFormat_=config->pix_fmt; break;}
        }
        if(av_hwdevice_ctx_create(&device,type,nullptr,nullptr,0)<0) return false;
    }
    context_=avcodec_alloc_context3(codec);
    if(!context_) {av_buffer_unref(&device); return false;}
    context_->hw_device_ctx=device;
    context_->opaque=this;
    context_->width=width_; context_->height=height_;
    context_->thread_count=2;
    context_->thread_type=FF_THREAD_SLICE;
    context_->flags |= AV_CODEC_FLAG_LOW_DELAY;
    context_->get_format=[](AVCodecContext* ctx, const AVPixelFormat* formats) {
        const auto* self=static_cast<Decoder*>(ctx->opaque);
        if(self->hardwareFormat_!=AV_PIX_FMT_NONE) {
            for(auto p=formats;*p!=AV_PIX_FMT_NONE;++p) if(*p==self->hardwareFormat_) return *p;
            return AV_PIX_FMT_NONE; // do not mislabel FFmpeg's hidden SW fallback
        }
        for (auto p=formats; *p!=AV_PIX_FMT_NONE; ++p)
            if (*p==AV_PIX_FMT_YUV420P || *p==AV_PIX_FMT_YUVJ420P) return *p;
        return AV_PIX_FMT_NONE;
    };
    if (avcodec_open2(context_,codec,nullptr)<0) {avcodec_free_context(&context_); return false;}
    deviceType_=type;
    return true;
}
int Decoder::setup(int format, int width, int height) {
    if (context_ || format != format_ || width != width_ || height != height_) return -1;
    scratch_=av_frame_alloc(); packet_=av_packet_alloc();
    if(!scratch_ || !packet_) {cleanup(); return -1;}
    bool ok=false;
    if(preference_=="vaapi") ok=open(AV_HWDEVICE_TYPE_VAAPI);
    else if(preference_=="cuda") ok=open(AV_HWDEVICE_TYPE_CUDA);
    else if(preference_=="auto") {
        ok=open(AV_HWDEVICE_TYPE_VAAPI) || open(AV_HWDEVICE_TYPE_CUDA);
        if(!ok) {fellBack_=true; ok=open(AV_HWDEVICE_TYPE_NONE);}
    } else ok=open(AV_HWDEVICE_TYPE_NONE);
    if(!ok) {cleanup(); return -1;}
    accepting_=true;
    return 0;
}
bool Decoder::softwareFallback() {
    if(preference_!="auto" || deviceType_==AV_HWDEVICE_TYPE_NONE) return false;
    avcodec_free_context(&context_); av_frame_unref(scratch_);
    {std::lock_guard<std::mutex> lock(mutex_); av_frame_free(&pending_);}
    fellBack_=true; actualHardware_=false; actualType_=AV_HWDEVICE_TYPE_NONE;
    return open(AV_HWDEVICE_TYPE_NONE);
}
std::string Decoder::backend() const {
    const auto type=AVHWDeviceType(actualType_.load());
    return type==AV_HWDEVICE_TYPE_VAAPI ? "ffmpeg-vaapi" : type==AV_HWDEVICE_TYPE_CUDA ? "ffmpeg-cuda" : "ffmpeg-software";
}
int Decoder::receive() {
    while (true) {
        const int ret=avcodec_receive_frame(context_,scratch_);
        if (ret==AVERROR(EAGAIN) || ret==AVERROR_EOF) return DR_OK;
        if (ret<0) return DR_NEED_IDR;
        const auto receivedUs=traceTiming_?monotonicUs():0;
        if (scratch_->width!=width_ || scratch_->height!=height_) {
            failure=DecodeFailure::SizeMismatch; av_frame_unref(scratch_); return DR_NEED_IDR;
        }
        const bool hardware=scratch_->hw_frames_ctx!=nullptr;
        // The downloaded frame already owns the CPU buffers. Publish it directly
        // instead of moving it into scratch_ and cloning its references again.
        auto* frame=hardware?av_frame_alloc():av_frame_clone(scratch_);
        if(!frame) {av_frame_unref(scratch_); failure=DecodeFailure::Allocation; return DR_NEED_IDR;}
        if(hardware && (av_hwframe_transfer_data(frame,scratch_,0)<0 || av_frame_copy_props(frame,scratch_)<0)) {
            av_frame_free(&frame); av_frame_unref(scratch_); return DR_NEED_IDR;
        }
        av_frame_unref(scratch_);
        if (frame->format!=AV_PIX_FMT_YUV420P && frame->format!=AV_PIX_FMT_YUVJ420P && frame->format!=AV_PIX_FMT_NV12) {
            failure=DecodeFailure::PixelFormat; av_frame_free(&frame); return DR_NEED_IDR;
        }
        const auto decodedSequence=++decoded;
        actualHardware_=hardware; actualType_=hardware?deviceType_:AV_HWDEVICE_TYPE_NONE;
        lastDecodedMs=monotonicMs();
        bool notify=false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            notify=pending_==nullptr;
            if (pending_) { av_frame_free(&pending_); ++superseded; }
            pending_=frame;
            pendingSequence_=decodedSequence;
            if(traceTiming_) pendingTiming_={receivedUs,monotonicUs(),0};
        }
        if (notify && frameReady_) frameReady_(frameReadyContext_);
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
    lastSubmittedStreamFrame=static_cast<uint32_t>(du->frameNumber);
    packet_->pts=int64_t(du->presentationTimeUs);
    int result=avcodec_send_packet(context_,packet_);
    if (result==AVERROR(EAGAIN)) {
        if (receive()!=DR_OK) { av_packet_unref(packet_); avcodec_flush_buffers(context_); return DR_NEED_IDR; }
        result=avcodec_send_packet(context_,packet_);
    }
    av_packet_unref(packet_);
    if (result<0) { if(!softwareFallback()) avcodec_flush_buffers(context_); return DR_NEED_IDR; }
    result=receive();
    if (result!=DR_OK && !softwareFallback()) avcodec_flush_buffers(context_);
    return result;
}
AVFrame* Decoder::take(uint64_t* decodedSequence,DecodeTiming* timing) {
    std::lock_guard<std::mutex> lock(mutex_);
    if(decodedSequence) *decodedSequence=pending_?pendingSequence_:0;
    if(timing) {
        *timing=pending_ && traceTiming_?pendingTiming_:DecodeTiming{};
        if(pending_ && traceTiming_) timing->takenUs=monotonicUs();
    }
    auto* frame=pending_; pending_=nullptr; return frame;
}
bool Decoder::hasPending() {
    std::lock_guard<std::mutex> lock(mutex_);
    return pending_!=nullptr;
}
void Decoder::cleanup() {
    accepting_=false;
    avcodec_free_context(&context_); av_frame_free(&scratch_); av_packet_free(&packet_);
    std::lock_guard<std::mutex> lock(mutex_);
    av_frame_free(&pending_);
}
} // namespace viewer
