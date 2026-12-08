#include "Limelight-internal.h"
#include "TransportFeedback.h"

#include <limits.h>
#include <stdatomic.h>

/* A try-lock is used instead of a seqlock over non-atomic C objects (which
 * would be a data race). Every caller tries ONCE. No spin, wait or allocation.
 * Getter never acquires enetMutex. An ENet owner can only try this guard and
 * discard publication, so there is no reverse lock edge or control wait. */
static atomic_flag snapshotGuard = ATOMIC_FLAG_INIT;
static atomic_uint activeEpoch = ATOMIC_VAR_INIT(0);
static atomic_uint supportBits = ATOMIC_VAR_INIT(0);
static unsigned nextEpoch; /* Only the serialized lifecycle writes this */
static LI_TRANSPORT_FEEDBACK_V1 snapshot;

_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "Feedback requires lock-free epoch atomics");

static bool lockSnapshot(void) {
    return !atomic_flag_test_and_set_explicit(&snapshotGuard, memory_order_acquire);
}

static void unlockSnapshot(void) {
    atomic_flag_clear_explicit(&snapshotGuard, memory_order_release);
}

static void initializeSnapshot(uint64_t epoch) {
    if (snapshot.counter_epoch != epoch) {
        memset(&snapshot, 0, sizeof(snapshot));
        snapshot.version = LI_TRANSPORT_FEEDBACK_VERSION;
        snapshot.size = sizeof(snapshot);
        snapshot.counter_epoch = epoch;
        snapshot.supported = atomic_load_explicit(&supportBits, memory_order_relaxed);
        snapshot.flags = LI_TFB_FLAG_GLOBAL_COVERAGE_UNKNOWN;
    }
}

uint64_t TfbBeginConnection(bool enetRttSupported) {
    /* Never wrap to a previously used epoch. Feedback becomes unavailable
     * after UINT_MAX sessions; media operation itself remains unaffected. */
    atomic_store_explicit(&activeEpoch, 0, memory_order_release);
    if (nextEpoch == UINT_MAX) {
        return 0;
    }
    unsigned epoch = ++nextEpoch;
    atomic_store_explicit(&supportBits,
        LI_TFB_SUPPORT_RECEIVE | LI_TFB_SUPPORT_BLOCK_SUBSET |
        (enetRttSupported ? LI_TFB_SUPPORT_CONTROL_RTT : 0) |
        (PltTimeIsMonotonic() ? LI_TFB_SUPPORT_MONOTONIC_TIME : 0), memory_order_relaxed);
    atomic_store_explicit(&activeEpoch, epoch, memory_order_release);
    if (lockSnapshot()) {
        initializeSnapshot(epoch);
        unlockSnapshot();
    }
    return epoch;
}

void TfbEndConnection(uint64_t epoch) {
    unsigned expected = (unsigned)epoch;
    if (epoch != 0 && epoch <= UINT_MAX) {
        atomic_compare_exchange_strong_explicit(&activeEpoch, &expected, 0,
                                                memory_order_acq_rel, memory_order_acquire);
    }
}

static void addCount(uint64_t* count, uint64_t amount, uint32_t* flags) {
    if (UINT64_MAX - *count < amount) {
        *count = UINT64_MAX;
        *flags |= LI_TFB_FLAG_COUNTER_SATURATED;
    }
    else {
        *count += amount;
    }
}

#define ADD(s, field, n) do { \
    addCount(&(s)->total.field, (n), &(s)->flags); \
    addCount(&(s)->interval.field, (n), &(s)->flags); \
} while (0)

void TfbVideoInit(TFB_VIDEO_STATE* state) {
    memset(state, 0, sizeof(*state));
    state->epoch = atomic_load_explicit(&activeEpoch, memory_order_acquire);
    if (!(atomic_load_explicit(&supportBits, memory_order_relaxed) & LI_TFB_SUPPORT_MONOTONIC_TIME)) {
        state->flags |= LI_TFB_FLAG_CLOCK_UNVERIFIED;
    }
}

void TfbVideoTick(TFB_VIDEO_STATE* state, uint64_t now, bool final) {
    if (!state->started) {
        state->start_us = state->last_us = now;
        state->started = true;
    }
    if (now < state->last_us) {
        state->flags |= LI_TFB_FLAG_CLOCK_INVALID;
    }
    state->last_us = now;
    if (final) {
        state->flags |= LI_TFB_FLAG_VIDEO_STOPPED;
    }
    if (!final && now >= state->start_us && now - state->start_us < 1000000) {
        return;
    }

    addCount(&state->sequence, 1, &state->flags);
    if (state->epoch != 0 &&
        state->epoch == atomic_load_explicit(&activeEpoch, memory_order_acquire)) {
        if (lockSnapshot()) {
            initializeSnapshot(state->epoch);
            snapshot.video_sequence = state->sequence;
            snapshot.window_start_us = state->start_us;
            snapshot.window_end_us = now;
            snapshot.window_duration_us = now >= state->start_us ? now - state->start_us : 0;
            snapshot.video_publish_misses = state->publish_misses;
            snapshot.pending_blocks = state->block_open ? 1 : 0;
            snapshot.total = state->total;
            snapshot.interval = state->interval;
            snapshot.flags = LI_TFB_FLAG_GLOBAL_COVERAGE_UNKNOWN | state->flags;
            snapshot.valid &= ~(LI_TFB_VALID_VIDEO_WINDOW | LI_TFB_VALID_COUNTS |
                                LI_TFB_VALID_SETTLED_SUBSET);
            if (!(state->flags & (LI_TFB_FLAG_CLOCK_INVALID | LI_TFB_FLAG_CLOCK_UNVERIFIED)) &&
                snapshot.window_duration_us != 0) {
                snapshot.valid |= LI_TFB_VALID_VIDEO_WINDOW;
            }
            if (!(state->flags & LI_TFB_FLAG_COUNTER_SATURATED)) {
                snapshot.valid |= LI_TFB_VALID_COUNTS;
                if (state->interval.settled_blocks != 0) {
                    snapshot.valid |= LI_TFB_VALID_SETTLED_SUBSET;
                }
            }
            unlockSnapshot();
        }
        else {
            addCount(&state->publish_misses, 1, &state->flags);
        }
    }
    /* A late tick closes ONE real interval. No invented catch-up windows.
     * Even on contention the interval closes and sequence advances. Total
     * counters retain the data; gaps/misses expose unpublished intervals. */
    memset(&state->interval, 0, sizeof(state->interval));
    state->start_us = now;
}

void TfbVideoReceive(TFB_VIDEO_STATE* state, unsigned bytes) {
    ADD(state, received_datagrams, 1);
    ADD(state, received_socket_bytes, bytes);
}

void TfbVideoAdmit(TFB_VIDEO_STATE* state, unsigned bytes, bool parity, bool recovered) {
    if (recovered) {
        ADD(state, reconstructed_data_packets, 1);
        if (state->recovered_in_block == UINT32_MAX) {
            state->block_valid = false;
        }
        else {
            state->recovered_in_block++;
        }
    }
    else {
        ADD(state, admitted_rtp_bytes, bytes);
        if (parity) {
            ADD(state, admitted_parity_packets, 1);
        }
        else {
            ADD(state, admitted_data_packets, 1);
        }
    }
}

void TfbVideoReject(TFB_VIDEO_STATE* state) {
    ADD(state, rejected_datagrams, 1);
}

void TfbVideoDiscontinuity(TFB_VIDEO_STATE* state) {
    ADD(state, discontinuities, 1);
}

void TfbVideoBeginBlock(TFB_VIDEO_STATE* state, bool valid) {
    state->block_open = true;
    state->block_valid = valid;
    state->recovered_in_block = 0;
}

void TfbVideoCloseBlock(TFB_VIDEO_STATE* state, unsigned expectedData,
                       unsigned originalData, unsigned expectedParity,
                       unsigned originalParity, bool abandoned, bool aborted) {
    if (!state->block_open) {
        return;
    }
    state->block_open = false;
    if (aborted) {
        ADD(state, aborted_blocks, 1);
        return;
    }
    if (!state->block_valid || expectedData == 0 || originalData > expectedData ||
        originalParity > expectedParity || state->recovered_in_block > expectedData - originalData) {
        ADD(state, invalid_blocks, 1);
        return;
    }
    ADD(state, settled_blocks, 1);
    ADD(state, settled_expected_data, expectedData);
    ADD(state, settled_original_data, originalData);
    ADD(state, settled_missing_original_data, expectedData - originalData);
    ADD(state, settled_reconstructed_data, state->recovered_in_block);
    ADD(state, settled_unrecovered_data, expectedData - originalData - state->recovered_in_block);
    ADD(state, settled_expected_parity, expectedParity);
    ADD(state, settled_original_parity, originalParity);
    if (abandoned) {
        ADD(state, abandoned_blocks, 1);
    }
}

static void ENET_CALLBACK observeRtt(ENetHost* host, ENetPeer* peer, enet_uint32 rawRtt) {
    TFB_RTT_STATE* state = host->rttUpdateContext;
    uint64_t now = PltGetMicroseconds();
    if (now < state->last_us) {
        state->flags |= LI_TFB_FLAG_CLOCK_INVALID;
    }
    state->last_us = now;
    addCount(&state->sequence, 1, &state->flags);
    if (state->epoch == 0 ||
        state->epoch != atomic_load_explicit(&activeEpoch, memory_order_acquire)) {
        return;
    }
    if (!lockSnapshot()) {
        addCount(&state->publish_misses, 1, &state->flags);
        return;
    }
    initializeSnapshot(state->epoch);
    snapshot.rtt_sequence = state->sequence;
    snapshot.rtt_sample_us = now;
    snapshot.rtt_sample_ms = rawRtt;
    snapshot.rtt_smoothed_ms = peer->roundTripTime;
    snapshot.rtt_variance_ms = peer->roundTripTimeVariance;
    snapshot.rtt_publish_misses = state->publish_misses;
    snapshot.rtt_flags = state->flags;
    snapshot.valid &= ~LI_TFB_VALID_RTT;
    if (!state->flags && (snapshot.supported & LI_TFB_SUPPORT_CONTROL_RTT)) {
        snapshot.valid |= LI_TFB_VALID_RTT;
    }
    unlockSnapshot();
}

void TfbAttachEnetRtt(ENetHost* host, TFB_RTT_STATE* state) {
    memset(state, 0, sizeof(*state));
    state->epoch = atomic_load_explicit(&activeEpoch, memory_order_acquire);
    host->rttUpdateContext = state;
    host->rttUpdate = observeRtt;
}

int LiGetTransportFeedback(uint32_t version, void* output, size_t outputSize) {
    LI_TRANSPORT_FEEDBACK_V1 result;
    unsigned epoch;
    if (version != LI_TRANSPORT_FEEDBACK_VERSION || output == NULL || outputSize < sizeof(result)) {
        return LI_TFB_BAD_ARGUMENT;
    }
    epoch = atomic_load_explicit(&activeEpoch, memory_order_acquire);
    if (epoch == 0) {
        return LI_TFB_INACTIVE;
    }
    if (!lockSnapshot()) {
        return LI_TFB_BUSY;
    }
    result = snapshot;
    unlockSnapshot();
    if (result.counter_epoch != epoch) {
        return LI_TFB_NOT_READY;
    }
    /* The platform tick origin is initialized before activeEpoch is published
     * and never reset during this process. No peer or connection memory read. */
    result.queried_at_us = PltGetMicroseconds();
    result.valid &= ~(LI_TFB_VALID_VIDEO_AGE | LI_TFB_VALID_RTT_AGE);
    if ((result.supported & LI_TFB_SUPPORT_MONOTONIC_TIME) &&
        (result.valid & LI_TFB_VALID_VIDEO_WINDOW) && result.queried_at_us >= result.window_end_us) {
        result.video_age_us = result.queried_at_us - result.window_end_us;
        result.valid |= LI_TFB_VALID_VIDEO_AGE;
    }
    if ((result.supported & LI_TFB_SUPPORT_MONOTONIC_TIME) &&
        (result.valid & LI_TFB_VALID_RTT) && result.queried_at_us >= result.rtt_sample_us) {
        result.rtt_age_us = result.queried_at_us - result.rtt_sample_us;
        result.valid |= LI_TFB_VALID_RTT_AGE;
    }
    if (epoch != atomic_load_explicit(&activeEpoch, memory_order_acquire)) {
        return LI_TFB_INACTIVE;
    }
    memcpy(output, &result, sizeof(result));
    return LI_TFB_OK;
}

#ifdef LC_TRANSPORT_FEEDBACK_TEST
void TfbTestHoldSnapshot(bool hold) {
    if (hold) {
        bool acquired = lockSnapshot();
        if (!acquired) {
            abort();
        }
    }
    else {
        unlockSnapshot();
    }
}
#endif
