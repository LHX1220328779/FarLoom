#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Desktop common-C extension. This is a copy-out C ABI, not a wire format.
 * Pass version and allocation size separately: no caller-owned prefix is read.
 * V1 requires the full V1 size; larger buffers are accepted but their tail is
 * untouched. An error leaves ALL output bytes untouched. Future incompatible
 * layouts require another version. No packing or pointers in the result. */
#define LI_TRANSPORT_FEEDBACK_VERSION 1u
#define LI_TFB_OK                 0
#define LI_TFB_BAD_ARGUMENT      -1
#define LI_TFB_BUSY              -2
#define LI_TFB_INACTIVE          -3
#define LI_TFB_NOT_READY         -4

#define LI_TFB_SUPPORT_RECEIVE       0x01u
#define LI_TFB_SUPPORT_BLOCK_SUBSET  0x02u
#define LI_TFB_SUPPORT_CONTROL_RTT   0x04u
#define LI_TFB_SUPPORT_MONOTONIC_TIME 0x08u /* Actual platform selection */
/* Deliberately no whole-stream loss, capacity, headroom or encoder ACK bit. */

#define LI_TFB_VALID_VIDEO_WINDOW   0x01u
#define LI_TFB_VALID_COUNTS         0x02u
#define LI_TFB_VALID_SETTLED_SUBSET 0x04u
#define LI_TFB_VALID_RTT            0x08u
#define LI_TFB_VALID_VIDEO_AGE      0x10u
#define LI_TFB_VALID_RTT_AGE        0x20u

#define LI_TFB_FLAG_GLOBAL_COVERAGE_UNKNOWN 0x01u /* Always set in V1 */
#define LI_TFB_FLAG_COUNTER_SATURATED       0x02u /* Sticky for this epoch */
#define LI_TFB_FLAG_CLOCK_INVALID           0x04u /* Sticky per producer */
#define LI_TFB_FLAG_VIDEO_STOPPED           0x08u
#define LI_TFB_FLAG_CLOCK_UNVERIFIED        0x10u /* No valid duration/ages */

typedef struct _LI_TFB_COUNTS {
    /* recvfrom() delivered datagrams/bytes, including zero-length, duplicates,
     * runts and unauthenticated rejects. Bytes exclude UDP/IP/link headers;
     * if the socket truncated a datagram, only copied bytes are counted. */
    uint64_t received_datagrams;
    uint64_t received_socket_bytes;
    /* Originals admitted by the RTP queue after its deduplication checks.
     * Recovery never adds to these or to receive counters. */
    uint64_t admitted_data_packets;
    uint64_t admitted_parity_packets;
    uint64_t admitted_rtp_bytes;
    uint64_t reconstructed_data_packets;
    uint64_t rejected_datagrams;
    /* Events are attributed to the interval of block CLOSURE, not arrival.
     * expected = original + missing; missing = reconstructed + unrecovered.
     * These describe observed, consistent blocks at media closure, not
     * permanent network loss: an original can still arrive after closure. */
    uint64_t settled_blocks;
    uint64_t settled_expected_data;
    uint64_t settled_original_data;
    uint64_t settled_missing_original_data;
    uint64_t settled_reconstructed_data;
    uint64_t settled_unrecovered_data;
    uint64_t settled_expected_parity;
    uint64_t settled_original_parity;
    uint64_t abandoned_blocks; /* Subset of settled_blocks */
    uint64_t invalid_blocks;   /* Excluded from settlement equations */
    uint64_t aborted_blocks;   /* Stop/cleanup; excluded from settlement */
    uint64_t discontinuities; /* Detected frame/block gaps, NOT lost packets */
} LI_TFB_COUNTS;

typedef struct _LI_TRANSPORT_FEEDBACK_V1 {
    uint32_t version;
    uint32_t size;
    uint32_t supported;
    uint32_t valid;
    uint64_t counter_epoch; /* Nonzero, never reused during process lifetime */
    uint64_t queried_at_us; /* PltGetMicroseconds domain; NOT steady_clock */
    uint32_t flags;
    uint32_t reserved;
    uint64_t video_sequence;
    uint64_t window_start_us;
    uint64_t window_end_us;
    uint64_t window_duration_us;
    uint64_t video_age_us; /* query - window_end, only if AGE valid */
    uint64_t video_publish_misses;
    uint64_t pending_blocks; /* 0/1; excluded from settled denominator */
    LI_TFB_COUNTS total;     /* Cumulative as of window_end */
    LI_TFB_COUNTS interval;  /* Actual interval, can be longer than 1 second */
    uint64_t rtt_sequence;   /* Actual ACK updates, can skip on contention */
    uint64_t rtt_sample_us;  /* Actual update time, never refreshed by getter */
    uint64_t rtt_age_us;
    uint64_t rtt_publish_misses;
    uint32_t rtt_sample_ms;  /* ENet raw ACK sample, minimum 1 ms */
    uint32_t rtt_smoothed_ms;
    uint32_t rtt_variance_ms;
    uint32_t rtt_flags;
} LI_TRANSPORT_FEEDBACK_V1;

/* Nonblocking, no socket/peer/queue pointer escapes. Safe before start, during
 * stop and after stop. Before the first begin or after end: INACTIVE.
 * Active epoch without its snapshot yet: NOT_READY. All errors leave output
 * untouched and mean no usable new snapshot.
 * RTT validity means a real sample exists, not that it is fresh: consumers
 * must impose an age bound (and video freshness) before using any feedback.
 * A zero settled denominator is unknown, never a measured 0% loss. */
int LiGetTransportFeedback(uint32_t version, void* output, size_t outputSize);

#ifdef __cplusplus
}
#endif
