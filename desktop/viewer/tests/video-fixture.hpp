// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "decoder.hpp"
#include <stdexcept>
#include <vector>

// Generate an actual >=1080p coded frame using the existing CPU codec library.
// UI viewport dimensions and input reference coordinates are independent.
inline std::vector<uint8_t> videoFixture(const char* encoder = "libx264") {
    const auto require=[](bool ok, const char* why) { if (!ok) throw std::runtime_error(why); };
    const auto* codec=avcodec_find_encoder_by_name(encoder);require(codec,"CPU fixture encoder unavailable");
    auto* context=avcodec_alloc_context3(codec);require(context,"encoder allocation failed");
    context->width=1920;context->height=1080;context->time_base={1,30};context->framerate={30,1};
    context->pix_fmt=AV_PIX_FMT_YUV420P;context->thread_count=1;context->gop_size=1;
    context->colorspace=AVCOL_SPC_SMPTE170M;context->color_range=AVCOL_RANGE_MPEG;
    AVDictionary* options=nullptr;av_dict_set(&options,"preset","ultrafast",0);av_dict_set(&options,"tune","zerolatency",0);av_dict_set(&options,"crf","10",0);
    if (std::string(encoder)=="libx265") av_dict_set(&options,"x265-params","pools=none:frame-threads=1:log-level=error",0);
    const int opened=avcodec_open2(context,codec,&options);av_dict_free(&options);require(opened==0,"CPU fixture encoder open failed");
    AVFrame* source=av_frame_alloc();source->width=1920;source->height=1080;source->format=AV_PIX_FMT_YUV420P;source->pts=0;
    require(av_frame_get_buffer(source,32)==0,"color frame allocation failed");
    const uint8_t colors[3][4]={{81,145,41,200},{90,54,240,128},{240,34,110,128}};
    for(int plane=0;plane<3;++plane){const int w=1920>>(plane!=0),h=1080>>(plane!=0);
        for(int y=0;y<h;++y)for(int x=0;x<w;++x)source->data[plane][y*source->linesize[plane]+x]=colors[plane][(y>=h/2)*2+(x>=w/2)];}
    require(avcodec_send_frame(context,source)==0,"CPU fixture encode send failed");AVPacket* packet=av_packet_alloc();
    require(packet && avcodec_receive_packet(context,packet)==0,"CPU fixture encode output failed");
    std::vector<uint8_t> bytes(packet->data,packet->data+packet->size);av_packet_free(&packet);av_frame_free(&source);avcodec_free_context(&context);return bytes;
}
