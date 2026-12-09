// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "protocol.hpp"
#include <LimelightTransport.h>

namespace viewer {
// Exact native counters/timestamps are decimal strings on the JSON boundary.
// The scheduling clock passed to poll is never subtracted from a Plt time.
Json transportFeedbackJson(int result, const LI_TRANSPORT_FEEDBACK_V1&);
class TransportFeedback {
public:
    TransportFeedback();
    bool poll(int64_t schedulingMs, Json& feedback);
private:
    int64_t lastQueryMs_=-250;
    int64_t lastReportMs_=-1000;
    int lastResult_=LI_TFB_NOT_READY;
    LI_TRANSPORT_FEEDBACK_V1 lastPublished_{};
    bool published_=false, trace_=false;
};
} // namespace viewer
