#pragma once

#include <cstring>
#include <ffnvcodec/dynlink_loader.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}

class JammyCuvid {
public:
    JammyCuvid() = default;
    JammyCuvid(const JammyCuvid&) = delete;
    JammyCuvid& operator=(const JammyCuvid&) = delete;
    ~JammyCuvid() { cuvid_free_functions(&functions); }

    bool prepare(AVCodecContext* context, const AVCodec* codec, const AVDictionary* options) {
        const char* suffix = std::strrchr(codec->name, '_');
        if (avcodec_version() != AV_VERSION_INT(58, 134, 100) || !suffix || std::strcmp(suffix, "_cuvid"))
            return true;
        if (cuvid_load_functions(&functions, nullptr) < 0)
            return false;
        if (context->hw_frames_ctx) {
            auto* frames = reinterpret_cast<AVHWFramesContext*>(context->hw_frames_ctx->data);
            return frames->device_ctx && frames->device_ctx->type == AV_HWDEVICE_TYPE_CUDA;
        }
        if (context->hw_device_ctx)
            return reinterpret_cast<AVHWDeviceContext*>(context->hw_device_ctx->data)->type == AV_HWDEVICE_TYPE_CUDA;
        const auto* gpu = av_dict_get(options, "gpu", nullptr, 0);
        return av_hwdevice_ctx_create(&context->hw_device_ctx, AV_HWDEVICE_TYPE_CUDA,
                                      gpu ? gpu->value : nullptr, nullptr, 0) >= 0;
    }

private:
    CuvidFunctions* functions = nullptr;
};
