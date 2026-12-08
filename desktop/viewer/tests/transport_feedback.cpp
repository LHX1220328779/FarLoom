// SPDX-License-Identifier: GPL-3.0-or-later
#include "transport_feedback.hpp"
#include <iostream>
#include <stdexcept>

static void require(bool ok) { if (!ok) throw std::runtime_error("transport conversion mismatch"); }
int main() {
    LI_TRANSPORT_FEEDBACK_V1 sample{};
    auto waiting=viewer::transportFeedbackJson(LI_TFB_NOT_READY,sample);
    require(waiting["status"]=="not_ready" && waiting["video"].is_null());
    sample.counter_epoch=7;
    sample.video_sequence=12;
    sample.window_start_us=11000000;
    sample.window_end_us=12000000;
    sample.window_duration_us=1000000;
    sample.video_age_us=5000;
    sample.valid=LI_TFB_VALID_COUNTS|LI_TFB_VALID_VIDEO_WINDOW|LI_TFB_VALID_VIDEO_AGE;
    sample.interval.received_socket_bytes=1000000;
    sample.total.received_socket_bytes=24000000;
    auto current=viewer::transportFeedbackJson(LI_TFB_OK,sample);
    require(current["counter_epoch"]=="7" && current["video"]["sequence"]=="12");
    require(current["video"]["total"]["received_socket_bytes"]=="24000000");
    require(current["video"]["received_socket_bps"]==8000000.0);
    require(current["video"]["age_us"]=="5000");
    require(current["control_rtt"]["sample_ms"].is_null());
    require(current["network_loss_pct"].is_null() && current["available_capacity_bps"].is_null());
    sample.valid|=LI_TFB_VALID_RTT|LI_TFB_VALID_RTT_AGE;
    sample.rtt_sequence=38; sample.rtt_sample_ms=14; sample.rtt_age_us=3000;
    current=viewer::transportFeedbackJson(LI_TFB_OK,sample);
    require(current["control_rtt"]["sequence"]=="38" && current["control_rtt"]["sample_ms"]==14);
    require(current["control_rtt"]["age_us"]=="3000");
    std::cout<<"PASS normal waiting, received-throughput and ACK conversion; exact counters retained\n";
}
