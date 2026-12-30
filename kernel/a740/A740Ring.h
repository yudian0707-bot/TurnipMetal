/* SPDX-License-Identifier: MIT */
#ifndef A740_RING_H
#define A740_RING_H
#include "A740Regs.h"
#include <IOKit/IOTypes.h>
#include <stddef.h>
#include <stdint.h>

/* One Adreno 740 command processor ring and its timestamp fence, matching the A830 multi-ring model adapted to A7XX.
 * Ring and memptrs CPU addresses are write-combined views of the same IOVAs mapped in the GPU context, so publication is
 * a barrier before the fenced WPTR write. The memptrs page follows struct msm_rbmemptrs: +0 BR RPTR, +4 fence, +8 BV RPTR,
 * +12 BV fence.
 *
 * A740 ordering differences from A830:
 *   - IFPC is disabled FIRST in emitPrologue() (CP_THREAD_CONTROL(BOTH) + CP_SET_MARKER(IFPC_DISABLE)) before SYNC|BR,
 *     context reset, SET_PSEUDO_REG/SET_AMBLE, and cache flush/invalidate/WFI.
 *   - No RBBM_SLICE_PERFCTR_SRAM_INIT_CMD exists on A740: the context reset is 26 words and the KMD postamble is 9 words.
 *   - writeFenced() clears the dropped AHB fence bit before each retry (matching Adreno740 NativeAdrenoRing.cpp). */
struct A740RingIo {
    void *cookie;
    /* Return zero only on a completed access. */
    int (*write32)(void *, uint32_t reg, uint32_t value);
    int (*read32)(void *, uint32_t reg, uint32_t *value);
    int (*barrier)(void *);
    /* Optional GMU window writer for GMU_PWR_COL_PREEMPT_KEEPALIVE (dword offset 0x1f8c4). */
    void *gmu_cookie;
    int (*gmu_write32)(void *, uint32_t dword_offset, uint32_t value);
    /* Optional GMU AHB fence status; clear != 0 clears the dropped status bit. */
    void *fence_cookie;
    int (*fence_status)(void *, int clear, uint32_t *status);
    /* Optional busy-wait between fenced retries. */
    void (*delay_us)(void *, uint32_t us);
    /* Optional refcounted OOB hold across preemption trigger, in-flight switch, and non-Desktop residency. */
    void *oob_cookie;
    bool (*oob_acquire)(void *);
    void (*oob_release)(void *);
    /* Called when more words are placed in the ring; an error prevents reaching the CP until recovery. */
    IOReturn (*more)(void *);
    void *more_cookie;
    /* Route all logical scheduler rings onto hardware ring 0 (no CP_CONTEXT_SWITCH_CNTL preemption). */
    bool single_ring = false;
};

struct A740RingSwitch {
    uint64_t record, postamble;
    uint32_t postamble_words;
    bool anywhere;
    uint32_t first;
};

struct A740RingWptrStats {
    uint32_t writes;
    uint32_t dropped;
    uint32_t retries;
    uint32_t slow;
    uint32_t failures;
};

enum : uint32_t {
    A740RingSwitchWords = 17u,
    A740RingYieldWords = 5u,
    A740RingMarkerWords = 2u,
    A740RingBetweenWords = 8u,
    A740RingBeginWords = 32u,
    A740RingNudgeWords = 32u,
    A740RingPrologueWords = 13u + A740RingSwitchWords,
    A740RingResetWords = 26u,
    A740RingFenceWords = 7u,
    A740RingFramedFenceWords = 31u + A740RingYieldWords,
    A740RingGapWords = 64u,
    A740RingWptrRetries = 200u,
    A740RingWptrSlowAfter = 100u,
    A740RingWptrDelayUs = 10u
};

class A740Ring final {
    A740RingIo io_{};
    A740RingWptrStats wptr_{};
    volatile uint32_t *ring_ = nullptr, *fence_ = nullptr;
    size_t ring_bytes_ = 0, fence_bytes_ = 0;
    uint64_t ring_iova_ = 0, fence_iova_ = 0;
    A740RingSwitch switch_{};
    uint32_t next_ = 0, given_ = 0, issued_ = 0;
    bool attached_ = false, poisoned_ = false, reset_pending_ = false;
    uint32_t context_ = 0;

    IOReturn poison();
    size_t switchWords(uint32_t *words, size_t at) const;
    IOReturn emitPrologue(uint32_t at, bool reset, uint32_t waitFor, uint32_t *end);
    IOReturn emitFence(uint32_t at, uint32_t seqno, uint32_t *end);
    IOReturn emitFramedFence(uint32_t at, uint32_t seqno, uint32_t *end);
    IOReturn submitWords(const uint32_t *words, size_t word_count, uint32_t *fence, int kind);
public:
    A740Ring() = default;
    A740Ring(const A740Ring &) = delete;
    A740Ring &operator=(const A740Ring &) = delete;

    IOReturn attach(const A740RingIo *, void *ring, size_t ring_bytes, uint64_t ring_iova,
                    void *fence, size_t fence_bytes, uint64_t fence_iova, const A740RingSwitch &);
    IOReturn submit(const uint32_t *words, size_t word_count, uint32_t *fence);
    IOReturn submitFramed(const uint32_t *words, size_t word_count, uint32_t *fence);
    IOReturn submitRaw(const uint32_t *words, size_t word_count, uint32_t *wptr);
    size_t between(uint32_t *words) const;
    IOReturn begin();
    IOReturn nudgeYield();
    IOReturn rest();
    IOReturn writeFenced(uint32_t reg, uint64_t value, unsigned words, uint32_t dropped);
    IOReturn catchUp();
    uint32_t give() { return given_ = writeIndex(); }
    void useContext(uint32_t context) { if (context != context_) { context_ = context; reset_pending_ = true; } }
    IOReturn recover();

    bool attached() const { return attached_; }
    bool poisoned() const { return __atomic_load_n(&poisoned_, __ATOMIC_ACQUIRE); }
    uint32_t lastSubmitted() const { return __atomic_load_n(&issued_, __ATOMIC_ACQUIRE); }
    uint32_t completed() const { return __atomic_load_n(&fence_[A740_MEMPTRS_FENCE / 4u], __ATOMIC_ACQUIRE); }
    uint32_t writeIndex() const { return __atomic_load_n(&next_, __ATOMIC_ACQUIRE); }
    uint32_t given() const { return given_; }
    uint32_t rptrShadow() const { return __atomic_load_n(&fence_[A740_MEMPTRS_RPTR / 4u], __ATOMIC_ACQUIRE); }
    size_t ringBytes() const { return ring_bytes_; }
    uint64_t ringIova() const { return ring_iova_; }
    uint64_t memptrsIova() const { return fence_iova_; }
    const volatile uint32_t *memptrs() const { return fence_; }
    const A740RingWptrStats &wptrStats() const { return wptr_; }
};
#endif
