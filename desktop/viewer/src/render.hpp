// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "input.hpp"
#include "decoder.hpp"

namespace viewer {
inline bool uploadFrame(SDL_Renderer* renderer,SDL_Texture*& texture,int& textureFormat,const AVFrame* frame) {
    if(texture && textureFormat!=frame->format) {SDL_DestroyTexture(texture);texture=nullptr;}
    if(!texture) {
        texture=SDL_CreateTexture(renderer,frame->format==AV_PIX_FMT_NV12?SDL_PIXELFORMAT_NV12:SDL_PIXELFORMAT_IYUV,
                                  SDL_TEXTUREACCESS_STREAMING,frame->width,frame->height);
        if(!texture)return false;
        textureFormat=frame->format;
    }
    if(frame->color_range==AVCOL_RANGE_JPEG || frame->format==AV_PIX_FMT_YUVJ420P)SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_JPEG);
    else if(frame->colorspace==AVCOL_SPC_BT709 || frame->colorspace==AVCOL_SPC_UNSPECIFIED)SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_BT709);
    else if(frame->colorspace==AVCOL_SPC_SMPTE170M || frame->colorspace==AVCOL_SPC_BT470BG)SDL_SetYUVConversionMode(SDL_YUV_CONVERSION_BT601);
    else return false;
    if(frame->format==AV_PIX_FMT_NV12)
        return SDL_UpdateNVTexture(texture,nullptr,frame->data[0],frame->linesize[0],frame->data[1],frame->linesize[1])==0;
    return SDL_UpdateYUVTexture(texture,nullptr,frame->data[0],frame->linesize[0],frame->data[1],frame->linesize[1],frame->data[2],frame->linesize[2])==0;
}
inline bool paintFrame(SDL_Renderer* renderer,SDL_Texture* texture,int width,int height) {
    int w=0,h=0;
    if(!texture || SDL_GetRendererOutputSize(renderer,&w,&h)!=0)return false;
    const auto v=fitViewport(w,h,width,height);const SDL_Rect target{v.x,v.y,v.w,v.h};
    SDL_SetRenderDrawColor(renderer,0,0,0,255);
    if(SDL_RenderClear(renderer)!=0 || SDL_RenderCopy(renderer,texture,nullptr,&target)!=0)return false;
    SDL_RenderPresent(renderer);return true;
}
}
