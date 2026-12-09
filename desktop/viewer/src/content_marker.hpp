// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../../../lab/content-counter/counter.h"
extern "C" {
#include <libavutil/frame.h>
#include <libavutil/pixfmt.h>
}
#include <cstddef>

namespace viewer {
// Diagnostic contract shared with lab/content-counter/probe.cpp::centers.
// Only the 60 central 4x4 luma samples are read, from an already CPU-backed
// AVFrame. This never transfers, clones, retains or changes a frame.
struct ContentMarker {
    bool valid=false;
    const char* error="not_sampled";
    uint32_t id=0;
    int64_t beginUs=0,endUs=0;
};
inline ContentMarker sampleContentMarker(const AVFrame* frame) {
    ContentMarker out;
    if(frame->format!=AV_PIX_FMT_NV12 && frame->format!=AV_PIX_FMT_YUV420P && frame->format!=AV_PIX_FMT_YUVJ420P) {
        out.error="unsupported_format";return out;
    }
    namespace cc=content_counter;
    constexpr unsigned x=32,y=32;
    if(frame->hw_frames_ctx || !frame->data[0] || frame->width<int(x+cc::width) ||
       frame->height<int(y+cc::height) || std::abs(int64_t(frame->linesize[0]))<int64_t(x+cc::width)) {
        out.error="roi_unavailable";return out;
    }
    cc::Cells cells{};
    for(unsigned row=0;row<2;++row) {
        for(unsigned column=0;column<cc::columns;++column) {
            const unsigned left=x+cc::border+column*cc::cell_size+(cc::cell_size-cc::sample_side)/2;
            const unsigned top=y+cc::border+row*cc::cell_size+(cc::cell_size-cc::sample_side)/2;
            unsigned sum=0;
            for(unsigned dy=0;dy<cc::sample_side;++dy) {
                const auto* line=frame->data[0]+std::ptrdiff_t(top+dy)*frame->linesize[0]+left;
                for(unsigned dx=0;dx<cc::sample_side;++dx)sum+=line[dx];
            }
            cells[row*cc::columns+column]=sum/(cc::sample_side*cc::sample_side);
        }
    }
    const auto decoded=cc::decode(cells);
    out.valid=decoded.valid();
    if(out.valid)out.id=decoded.sequence;
    switch(decoded.error) {
    case cc::Error::none:out.error="none";break;
    case cc::Error::calibration:out.error="calibration";break;
    case cc::Error::ambiguous:out.error="ambiguous";break;
    case cc::Error::complement:out.error="complement";break;
    case cc::Error::checksum:out.error="checksum";break;
    }
    return out;
}
} // namespace viewer
