#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t frame;
    uint64_t observedUs;
    bool seen;
    bool complete;
} BridgeVideoReception;

static inline bool bridgeVideoAdvance(BridgeVideoReception* reception, uint32_t frame,
                                      uint64_t nowUs, uint32_t maxAdvance,
                                      uint16_t* received, uint16_t* missing) {
    const uint32_t advance = frame - reception->frame;
    if (reception->seen && (advance == 0 || advance >= UINT32_C(0x80000000))) return false;

    const bool usable = reception->seen && advance <= maxAdvance && advance <= UINT16_MAX &&
                        nowUs - reception->observedUs <= UINT64_C(2000000);
    if (usable) {
        *received = reception->complete ? 1 : 0;
        *missing = (uint16_t)(advance - *received);
    }
    *reception = (BridgeVideoReception){.frame = frame, .observedUs = nowUs, .seen = true};
    return usable;
}

static inline void bridgeVideoComplete(BridgeVideoReception* reception, uint32_t frame) {
    if (reception->seen && reception->frame == frame) reception->complete = true;
}
