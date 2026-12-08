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
    bool poll(int64_t schedulingMs, Json& feedback);
private:
    int64_t lastReportMs_=-1000;
};
} // namespace viewer
