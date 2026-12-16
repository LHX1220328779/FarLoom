// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "input.hpp"
#include "decoder.hpp"

namespace viewer {
inline bool uploadFrame(SDL_Renderer* renderer,SDL_Texture*& texture,int& textureFormat,const AVFrame* frame) {
    SDL_YUV_CONVERSION_MODE conversion;
    if(frame->color_range==AVCOL_RANGE_JPEG || frame->format==AV_PIX_FMT_YUVJ420P)conversion=SDL_YUV_CONVERSION_JPEG;
    else if(frame->colorspace==AVCOL_SPC_BT709 || frame->colorspace==AVCOL_SPC_UNSPECIFIED)conversion=SDL_YUV_CONVERSION_BT709;
    else if(frame->colorspace==AVCOL_SPC_SMPTE170M || frame->colorspace==AVCOL_SPC_BT470BG)conversion=SDL_YUV_CONVERSION_BT601;
    else return false;
    // SDL 2's OpenGL renderer selects its YUV shader at texture creation.
    const bool conversionChanged=SDL_GetYUVConversionMode()!=conversion;
    if(conversionChanged)SDL_SetYUVConversionMode(conversion);
    if(texture && (textureFormat!=frame->format || conversionChanged)) {SDL_DestroyTexture(texture);texture=nullptr;}
    if(!texture) {
        texture=SDL_CreateTexture(renderer,frame->format==AV_PIX_FMT_NV12?SDL_PIXELFORMAT_NV12:SDL_PIXELFORMAT_IYUV,
                                  SDL_TEXTUREACCESS_STREAMING,frame->width,frame->height);
        if(!texture)return false;
        textureFormat=frame->format;
    }
    if(frame->format==AV_PIX_FMT_NV12)
        return SDL_UpdateNVTexture(texture,nullptr,frame->data[0],frame->linesize[0],frame->data[1],frame->linesize[1])==0;
    return SDL_UpdateYUVTexture(texture,nullptr,frame->data[0],frame->linesize[0],frame->data[1],frame->linesize[1],frame->data[2],frame->linesize[2])==0;
}
inline bool paintFrame(SDL_Renderer* renderer,SDL_Texture* texture,int width,int height,int64_t* presentBeginUs=nullptr) {
    int w=0,h=0;
    if(!texture || SDL_GetRendererOutputSize(renderer,&w,&h)!=0)return false;
    const auto v=fitViewport(w,h,width,height);const SDL_Rect target{v.x,v.y,v.w,v.h};
    const auto desired=v.w<width || v.h<height ? SDL_ScaleModeLinear : SDL_ScaleModeNearest;
    SDL_ScaleMode current;
    if(SDL_GetTextureScaleMode(texture,&current)==0 && current!=desired) {
        SDL_SetTextureScaleMode(texture,desired);
        // SDL 2.32.10 OpenGL leaves a chroma plane bound on unit 0 after
        // changing the filter. Invalidate its binding cache for resize-only redraws.
        SDL_RendererInfo info{};
        if(SDL_GetRendererInfo(renderer,&info)==0 && info.name && SDL_strcmp(info.name,"opengl")==0)
            SDL_GL_UnbindTexture(texture);
    }
    SDL_SetRenderDrawColor(renderer,0,0,0,255);
    if(SDL_RenderClear(renderer)!=0 || SDL_RenderCopy(renderer,texture,nullptr,&target)!=0)return false;
    if(presentBeginUs)*presentBeginUs=monotonicUs();
    SDL_RenderPresent(renderer);return true;
}
}
