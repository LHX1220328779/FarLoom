// SPDX-License-Identifier: GPL-3.0-or-later
#include "transport_feedback.hpp"
#include <cstdlib>
#include <string>
#include <time.h>

namespace viewer {
namespace {
Json exact(uint64_t value) { return std::to_string(value); }
Json known(bool valid, uint64_t value) { return valid ? exact(value) : Json(nullptr); }
Json counts(const LI_TFB_COUNTS& c) {
    return {
        {"received_datagrams",exact(c.received_datagrams)},
        {"received_socket_bytes",exact(c.received_socket_bytes)},
        {"admitted_data_packets",exact(c.admitted_data_packets)},
        {"admitted_parity_packets",exact(c.admitted_parity_packets)},
        {"admitted_rtp_bytes",exact(c.admitted_rtp_bytes)},
        {"reconstructed_data_packets",exact(c.reconstructed_data_packets)},
        {"rejected_datagrams",exact(c.rejected_datagrams)},
        {"settled_blocks",exact(c.settled_blocks)},
        {"settled_expected_data",exact(c.settled_expected_data)},
        {"settled_original_data",exact(c.settled_original_data)},
        {"settled_missing_original_data",exact(c.settled_missing_original_data)},
        {"settled_reconstructed_data",exact(c.settled_reconstructed_data)},
        {"settled_unrecovered_data",exact(c.settled_unrecovered_data)},
        {"settled_expected_parity",exact(c.settled_expected_parity)},
        {"settled_original_parity",exact(c.settled_original_parity)},
        {"abandoned_blocks",exact(c.abandoned_blocks)},
        {"invalid_blocks",exact(c.invalid_blocks)},
        {"aborted_blocks",exact(c.aborted_blocks)},
        {"discontinuities",exact(c.discontinuities)}
    };
}
const char* status(int result) {
    switch (result) {
    case LI_TFB_OK: return "ok";
    case LI_TFB_BUSY: return "busy";
    case LI_TFB_INACTIVE: return "inactive";
    case LI_TFB_NOT_READY: return "not_ready";
    default: return "unavailable";
    }
}
int64_t monotonicUs() {
    timespec stamp{};
    if(clock_gettime(CLOCK_MONOTONIC,&stamp)!=0) return 0;
    return int64_t(stamp.tv_sec)*1000000+stamp.tv_nsec/1000;
}
bool samePublication(const LI_TRANSPORT_FEEDBACK_V1& a,const LI_TRANSPORT_FEEDBACK_V1& b) {
    // Native sequences identify actual publications. Ages/query timestamps are
    // refreshed by LiGet; they are not new ACKs or newly settled video windows.
    return a.counter_epoch==b.counter_epoch && a.video_sequence==b.video_sequence &&
        a.rtt_sequence==b.rtt_sequence && a.supported==b.supported && a.valid==b.valid &&
        a.flags==b.flags && a.rtt_flags==b.rtt_flags &&
        a.video_publish_misses==b.video_publish_misses && a.rtt_publish_misses==b.rtt_publish_misses;
}
}

Json transportFeedbackJson(int result, const LI_TRANSPORT_FEEDBACK_V1& s) {
    Json out={{"feedback_version",1},{"status",status(result)},
        {"clock_domain","common_c_plt_process_origin"},
        {"uint64_encoding","decimal_string"},
        {"network_loss_pct",nullptr},{"available_capacity_bps",nullptr},
        {"safe_encoder_budget_kbps",nullptr},
        {"global_loss_reason","incomplete_global_coverage"},
        {"capacity_reason","not_estimated"},
        {"counter_epoch",nullptr},{"queried_at_us",nullptr},
        {"supported_bits",0},{"valid_bits",0},{"flags",0},
        {"video",nullptr},{"control_rtt",nullptr}};
    // Native errors leave the caller's buffer untouched. Never reuse an older
    // sample or turn an unavailable read into a measured zero.
    if (result!=LI_TFB_OK) return out;
    const bool window=(s.valid & LI_TFB_VALID_VIDEO_WINDOW)!=0;
    const bool count=(s.valid & LI_TFB_VALID_COUNTS)!=0;
    const bool subset=(s.valid & LI_TFB_VALID_SETTLED_SUBSET)!=0;
    const bool videoAge=(s.valid & LI_TFB_VALID_VIDEO_AGE)!=0;
    const bool rtt=(s.valid & LI_TFB_VALID_RTT)!=0;
    const bool rttAge=(s.valid & LI_TFB_VALID_RTT_AGE)!=0;
    out["counter_epoch"]=exact(s.counter_epoch);
    out["queried_at_us"]=exact(s.queried_at_us);
    out["supported_bits"]=s.supported;
    out["valid_bits"]=s.valid;
    out["flags"]=s.flags;
    out["video"]={
        {"sequence",exact(s.video_sequence)},
        {"window_valid",window},{"counts_valid",count},{"settled_subset_valid",subset},
        {"age_valid",videoAge},{"window_start_us",known(window,s.window_start_us)},
        {"window_end_us",known(window,s.window_end_us)},
        {"window_duration_us",known(window,s.window_duration_us)},
        {"age_us",known(videoAge,s.video_age_us)},
        {"publish_misses",exact(s.video_publish_misses)},
        {"pending_blocks",known(count,s.pending_blocks)},
        {"stopped",(s.flags & LI_TFB_FLAG_VIDEO_STOPPED)!=0},
        {"global_coverage","unknown"},
        {"settlement_scope","observed_consistent_blocks_at_media_closure"},
        {"receive_scope","socket_copied_udp_payload_including_rejected_and_duplicate"},
        {"total",count ? counts(s.total) : Json(nullptr)},
        {"interval",count ? counts(s.interval) : Json(nullptr)},
        {"received_socket_bps",nullptr}};
    if (window && count && s.window_duration_us!=0) {
        // A derived rate, not an integer counter and never available capacity.
        out["video"]["received_socket_bps"]=double(
            static_cast<long double>(s.interval.received_socket_bytes)*8000000.0L/
            static_cast<long double>(s.window_duration_us));
    }
    out["control_rtt"]={
        {"supported",(s.supported & LI_TFB_SUPPORT_CONTROL_RTT)!=0},
        {"sample_valid",rtt},{"age_valid",rttAge},
        {"sequence",exact(s.rtt_sequence)},
        {"sample_at_us",known(rtt,s.rtt_sample_us)},
        {"age_us",known(rttAge,s.rtt_age_us)},
        {"sample_ms",rtt ? Json(s.rtt_sample_ms) : Json(nullptr)},
        {"smoothed_ms",rtt ? Json(s.rtt_smoothed_ms) : Json(nullptr)},
        {"variance_ms",rtt ? Json(s.rtt_variance_ms) : Json(nullptr)},
        {"publish_misses",exact(s.rtt_publish_misses)},
        {"flags",s.rtt_flags}};
    return out;
}

TransportFeedback::TransportFeedback() {
    const auto* trace=std::getenv("FARLOOM_TRANSPORT_TRACE");
    trace_=trace && std::string_view(trace)=="1";
}

bool TransportFeedback::poll(int64_t schedulingMs, Json& feedback) {
    // Match the existing Core monitor's 250ms cadence. This only reads the
    // native snapshot: no extra network probes, ACKs, or video windows.
    if (schedulingMs-lastQueryMs_<250) return false;
    lastQueryMs_=schedulingMs;
    LI_TRANSPORT_FEEDBACK_V1 snapshot{};
    const auto queryBegin=trace_?monotonicUs():0;
    const int result=LiGetTransportFeedback(LI_TRANSPORT_FEEDBACK_VERSION,&snapshot,sizeof(snapshot));
    const auto queryEnd=trace_?monotonicUs():0;
    const bool changed=!published_ || result!=lastResult_ ||
        (result==LI_TFB_OK && !samePublication(snapshot,lastPublished_));
    // No-change/error heartbeats remain at 1Hz. Always serialize this fresh
    // read's ages, never reuse an old snapshot as a newly received sample.
    if (!changed && schedulingMs-lastReportMs_<1000) return false;
    lastReportMs_=schedulingMs;lastResult_=result;published_=true;
    if(result==LI_TFB_OK)lastPublished_=snapshot;
    feedback=transportFeedbackJson(result,snapshot);
    if(trace_) feedback["bridge_observation"]={{"clock","CLOCK_MONOTONIC_us"},
        {"query_begin_us",exact(queryBegin)},{"query_end_us",exact(queryEnd)},
        {"local_query_period_ms",250},{"reason",changed?"native_publication_or_state_change":"unchanged_heartbeat"}};
    return true;
}
} // namespace viewer
