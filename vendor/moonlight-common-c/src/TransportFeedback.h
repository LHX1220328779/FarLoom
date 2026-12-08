#pragma once

#include "LimelightTransport.h"
#include <stdbool.h>

typedef struct _TFB_VIDEO_STATE {
    uint64_t epoch;
    uint64_t start_us;
    uint64_t last_us;
    uint64_t sequence;
    uint64_t publish_misses;
    uint32_t flags;
    bool started;
    bool block_open;
    bool block_valid;
    uint32_t recovered_in_block;
    LI_TFB_COUNTS total;
    LI_TFB_COUNTS interval;
} TFB_VIDEO_STATE;

typedef struct _TFB_RTT_STATE {
    uint64_t epoch;
    uint64_t sequence;
    uint64_t last_us;
    uint64_t publish_misses;
    uint32_t flags;
} TFB_RTT_STATE;

/* Start/stop remain serialized by the existing connection lifecycle. */
uint64_t TfbBeginConnection(bool enetRttSupported);
void TfbEndConnection(uint64_t epoch);
void TfbVideoInit(TFB_VIDEO_STATE* state);
void TfbVideoTick(TFB_VIDEO_STATE* state, uint64_t now, bool final);
void TfbVideoReceive(TFB_VIDEO_STATE* state, unsigned bytes);
void TfbVideoAdmit(TFB_VIDEO_STATE* state, unsigned bytes, bool parity, bool recovered);
void TfbVideoReject(TFB_VIDEO_STATE* state);
void TfbVideoDiscontinuity(TFB_VIDEO_STATE* state);
void TfbVideoBeginBlock(TFB_VIDEO_STATE* state, bool valid);
void TfbVideoCloseBlock(TFB_VIDEO_STATE* state, unsigned expectedData,
                       unsigned originalData, unsigned expectedParity,
                       unsigned originalParity, bool abandoned, bool aborted);
struct _ENetHost;
void TfbAttachEnetRtt(struct _ENetHost* host, TFB_RTT_STATE* state);

#ifdef LC_TRANSPORT_FEEDBACK_TEST
/* Only compiled into the native fixture; never part of the product ABI. */
void TfbTestHoldSnapshot(bool hold);
#endif
