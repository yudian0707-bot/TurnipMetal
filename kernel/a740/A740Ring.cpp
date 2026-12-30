/* SPDX-License-Identifier: MIT */
#include "A740Ring.h"

namespace {
enum : uint32_t {
    RingFenceKernel = 0,
    RingFenceFramed = 1,
    RingFenceNone = 2
};

size_t packet(uint32_t *words, size_t at, uint32_t opcode, const uint32_t *payload, uint32_t count)
{
    if (!a740PackType7(opcode, count, &words[at])) return 0;
    for (uint32_t i = 0; i < count; ++i) words[at + 1u + i] = payload[i];
    return at + 1u + count;
}

size_t yieldPacket(uint32_t *words, size_t at)
{
    static const uint32_t none[4] = {0, 0, 1, 0};
    return packet(words, at, A740_PM4_CP_CONTEXT_SWITCH_YIELD, none, 4);
}

size_t type4(uint32_t *words, size_t at, uint32_t reg, uint32_t value)
{
    if (!a740PackType4(reg, 1u, &words[at])) return 0;
    words[at + 1u] = value;
    return at + 2u;
}
}

IOReturn A740Ring::poison()
{
    __atomic_store_n(&poisoned_, true, __ATOMIC_RELEASE);
    return kIOReturnIOError;
}

IOReturn A740Ring::writeFenced(uint32_t reg, uint64_t value, unsigned words, uint32_t dropped)
{
    ++wptr_.writes;
    if (io_.fence_status) {
        uint32_t stale = 0;
        (void)io_.fence_status(io_.fence_cookie, 1, &stale);
    }
    for (uint32_t tries = 0;; ++tries) {
        for (unsigned i = 0; i < words; ++i)
            if (io_.write32(io_.cookie, reg + i, uint32_t(value >> (32u * i)))) return poison();
        if (!io_.fence_status) return kIOReturnSuccess;
        uint32_t status = 0;
        if (io_.barrier(io_.cookie) || io_.fence_status(io_.fence_cookie, 0, &status)) return poison();
        if (!(status & dropped)) {
            if (tries) ++wptr_.dropped;
            if (tries > A740RingWptrSlowAfter) ++wptr_.slow;
            return kIOReturnSuccess;
        }
        if (tries + 1u >= A740RingWptrRetries) {
            ++wptr_.dropped;
            ++wptr_.failures;
            poison();
            return kIOReturnTimeout;
        }
        (void)io_.fence_status(io_.fence_cookie, 1, &status);
        if (io_.delay_us) io_.delay_us(io_.cookie, A740RingWptrDelayUs);
        ++wptr_.retries;
    }
}

IOReturn A740Ring::catchUp()
{
    const uint32_t to = writeIndex();
    if (to == given_) return kIOReturnSuccess;
    const IOReturn status = writeFenced(A740_CP_RB_WPTR, to, 1, A740_AHB_FENCE_STATUS_WRITEDROPPED0);
    if (!status) given_ = to;
    return status;
}

size_t A740Ring::switchWords(uint32_t *words, size_t at) const
{
    const uint32_t save[12] = {
        A740_PSEUDO_REG_SMMU_INFO, 0, 0,
        A740_PSEUDO_REG_NON_SECURE_SAVE_ADDR, uint32_t(switch_.record), uint32_t(switch_.record >> 32),
        A740_PSEUDO_REG_NON_PRIV_SAVE_ADDR, 0, 0,
        A740_PSEUDO_REG_COUNTER, 0, 0
    };
    const uint32_t amble[3] = {
        uint32_t(switch_.postamble),
        uint32_t(switch_.postamble >> 32),
        a740CpSetAmbleKmd(switch_.postamble_words)
    };
    at = packet(words, at, A740_PM4_CP_SET_PSEUDO_REG, save, 12);
    return at ? packet(words, at, A740_PM4_CP_SET_AMBLE, amble, 3) : 0;
}

IOReturn A740Ring::emitPrologue(uint32_t at, bool reset, uint32_t waitFor, uint32_t *end)
{
    const uint32_t mask = uint32_t(ring_bytes_ / 4u - 1u);
    uint32_t words[A740RingPrologueWords + A740RingResetWords + A740RingMarkerWords] = {};
    const uint32_t br = A740_CP_THREAD_SYNC | A740_CP_THREAD_BR;
    const uint32_t syncBoth = A740_CP_THREAD_SYNC | A740_CP_THREAD_BOTH;
    const uint32_t both = A740_CP_THREAD_BOTH;
    const uint32_t ifpcOff = A740_CP_SET_MARKER_IFPC_DISABLE;
    const uint32_t start = A740_CP_SET_MARKER_IB1LIST_START;
    const uint32_t count = A740RingPrologueWords +
                           (reset ? uint32_t(A740RingResetWords) : 0u) +
                           (switch_.anywhere ? uint32_t(A740RingMarkerWords) : 0u);

    /* Disable IFPC first so the GMU cannot collapse GX mid-prologue (A740 NativeAdrenoRing / Linux a7xx_submit). */
    size_t n = packet(words, 0, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    if (n) n = packet(words, n, A740_PM4_CP_SET_MARKER, &ifpcOff, 1);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &br, 1);
    if (reset) {
        const uint64_t at4 = fence_iova_ + A740_MEMPTRS_FENCE;
        const uint32_t wait[4] = {0, uint32_t(at4), uint32_t(at4 >> 32), waitFor};
        const uint32_t all = A740_CP_RESET_ALL;
        const uint32_t lrz = A740_EVENT_LRZ_CACHE_FLUSH;
        const uint32_t invalidate = A740_EVENT_CACHE_CLEAN;
        const uint32_t sram[6] = {A740_CP_WAIT_REG_MEM_WRITE_EQ, A740_RBBM_PERFCTR_SRAM_INIT_STATUS, 0, 1, 1, 0};
        if (n) n = packet(words, n, A740_PM4_CP_WAIT_TIMESTAMP, wait, 4);
        if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &syncBoth, 1);
        if (n) n = packet(words, n, A740_PM4_CP_RESET_CONTEXT_STATE, &all, 1);
        if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &syncBoth, 1);
        if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, &lrz, 1);
        if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &br, 1);
        if (n) n = type4(words, n, A740_RBBM_PERFCTR_SRAM_INIT_CMD, 1u);
        if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, &invalidate, 1);
        if (n) n = packet(words, n, A740_PM4_CP_WAIT_REG_MEM, sram, 6);
    }
    const uint32_t flush = A740_EVENT_CACHE_FLUSH7;
    const uint32_t invalidate7 = A740_EVENT_CACHE_INVALIDATE7;
    if (n) n = switchWords(words, n);
    if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, &flush, 1);
    if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, &invalidate7, 1);
    if (n) n = packet(words, n, A740_PM4_CP_WAIT_FOR_IDLE, nullptr, 0);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    if (n && switch_.anywhere) n = packet(words, n, A740_PM4_CP_SET_MARKER, &start, 1);
    if (n != count) return poison();
    for (uint32_t i = 0; i < count; ++i) ring_[(at + i) & mask] = words[i];
    *end = (at + count) & mask;
    return kIOReturnSuccess;
}

IOReturn A740Ring::emitFence(uint32_t at, uint32_t seqno, uint32_t *end)
{
    const uint32_t mask = uint32_t(ring_bytes_ / 4u - 1u);
    uint32_t words[A740RingFenceWords] = {};
    const uint64_t at4 = fence_iova_ + A740_MEMPTRS_FENCE;
    const uint32_t event[4] = {
        A740_EVENT_CACHE_CLEAN | A740_CP_EVENT_WRITE7_WRITE_ENABLED | A740_CP_EVENT_WRITE7_IRQ,
        uint32_t(at4), uint32_t(at4 >> 32), seqno
    };
    if (!a740PackType4(A740_CP_SCRATCH_REG2, 1u, &words[0])) return poison();
    words[1] = seqno;
    if (packet(words, 2, A740_PM4_CP_EVENT_WRITE7, event, 4) != A740RingFenceWords) return poison();
    for (uint32_t i = 0; i < A740RingFenceWords; ++i) ring_[(at + i) & mask] = words[i];
    *end = (at + A740RingFenceWords) & mask;
    return kIOReturnSuccess;
}

IOReturn A740Ring::emitFramedFence(uint32_t at, uint32_t seqno, uint32_t *end)
{
    const uint32_t mask = uint32_t(ring_bytes_ / 4u - 1u);
    uint32_t words[A740RingMarkerWords + A740RingFramedFenceWords] = {};
    const uint32_t stop = A740_CP_SET_MARKER_IB1LIST_END;
    size_t n = switch_.anywhere ? packet(words, 0, A740_PM4_CP_SET_MARKER, &stop, 1) : 0;
    const uint32_t count = uint32_t(n) + A740RingFramedFenceWords;
    if (!a740PackType4(A740_CP_SCRATCH_REG2, 1u, &words[n])) return poison();
    words[n + 1u] = seqno;
    const uint64_t at4 = fence_iova_ + A740_MEMPTRS_FENCE;
    const uint64_t bv = fence_iova_ + A740_MEMPTRS_BV_FENCE;
    const uint32_t br = A740_CP_THREAD_BR, bvThread = A740_CP_THREAD_BV, both = A740_CP_THREAD_BOTH;
    const uint32_t depth = A740_EVENT_CCU_INVALIDATE_DEPTH, color = A740_EVENT_CCU_INVALIDATE_COLOR;
    const uint32_t ifpcOn = A740_CP_SET_MARKER_IFPC_ENABLE;
    const uint32_t bvWrite[4] = {
        A740_EVENT_CACHE_CLEAN | A740_CP_EVENT_WRITE7_WRITE_ENABLED,
        uint32_t(bv), uint32_t(bv >> 32), seqno
    };
    const uint32_t bvWait[4] = {0, uint32_t(bv), uint32_t(bv >> 32), seqno};
    const uint32_t fence[4] = {
        A740_EVENT_CACHE_CLEAN | A740_CP_EVENT_WRITE7_WRITE_ENABLED | A740_CP_EVENT_WRITE7_IRQ,
        uint32_t(at4), uint32_t(at4 >> 32), seqno
    };
    n = packet(words, n + 2u, A740_PM4_CP_THREAD_CONTROL, &br, 1);
    if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, &depth, 1);
    if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, &color, 1);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &bvThread, 1);
    if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, bvWrite, 4);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &br, 1);
    if (n) n = packet(words, n, A740_PM4_CP_WAIT_TIMESTAMP, bvWait, 4);
    if (n) n = packet(words, n, A740_PM4_CP_EVENT_WRITE7, fence, 4);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    if (n) n = packet(words, n, A740_PM4_CP_SET_MARKER, &ifpcOn, 1);
    if (n) n = yieldPacket(words, n);
    if (n != count) return poison();
    for (uint32_t i = 0; i < count; ++i) ring_[(at + i) & mask] = words[i];
    *end = (at + count) & mask;
    return kIOReturnSuccess;
}

IOReturn A740Ring::attach(const A740RingIo *io, void *ring, size_t ring_bytes, uint64_t ring_iova,
                          void *fence, size_t fence_bytes, uint64_t fence_iova, const A740RingSwitch &switching)
{
    if (attached_) return kIOReturnBusy;
    if (!io || !io->write32 || !io->read32 || !io->barrier || !io->more || !ring || !fence ||
        ring_bytes < 8192u || ring_bytes > (1u << 20) || (ring_bytes & (ring_bytes - 1u)) ||
        (ring_iova & (ring_bytes - 1u)) || fence_bytes < 64u || (fence_iova & 7u) ||
        fence_bytes >= (1u << 24) || !switching.record || !switching.postamble || !switching.postamble_words)
        return kIOReturnBadArgument;
    io_ = *io;
    switch_ = switching;
    issued_ = switching.first;
    ring_ = static_cast<volatile uint32_t *>(ring);
    ring_bytes_ = ring_bytes;
    ring_iova_ = ring_iova;
    fence_ = static_cast<volatile uint32_t *>(fence);
    fence_bytes_ = fence_bytes;
    fence_iova_ = fence_iova;
    for (size_t i = 0; i < fence_bytes_ / 4u; ++i) fence_[i] = 0;
    attached_ = true;
    return recover();
}

IOReturn A740Ring::submit(const uint32_t *words, size_t word_count, uint32_t *fence)
{
    return submitWords(words, word_count, fence, RingFenceKernel);
}

IOReturn A740Ring::submitFramed(const uint32_t *words, size_t word_count, uint32_t *fence)
{
    return submitWords(words, word_count, fence, RingFenceFramed);
}

IOReturn A740Ring::submitRaw(const uint32_t *words, size_t word_count, uint32_t *wptr)
{
    return submitWords(words, word_count, wptr, RingFenceNone);
}

IOReturn A740Ring::submitWords(const uint32_t *words, size_t word_count, uint32_t *fence, int kind)
{
    if (!fence || !words || !word_count) return kIOReturnBadArgument;
    *fence = 0;
    if (!attached_ || poisoned()) return kIOReturnNotReady;
    const uint32_t size_words = uint32_t(ring_bytes_ / 4u), mask = size_words - 1u;
    const uint32_t seq = issued_ == UINT32_MAX ? 1u : issued_ + 1u;
    const bool framed = kind == RingFenceFramed, reset = framed && reset_pending_;
    const uint32_t extra = kind == RingFenceNone ? 0u :
                           !framed ? uint32_t(A740RingFenceWords) :
                           A740RingPrologueWords +
                           (reset ? uint32_t(A740RingResetWords) : 0u) +
                           A740RingFramedFenceWords +
                           (switch_.anywhere ? 2u * uint32_t(A740RingMarkerWords) : 0u);
    if (word_count > size_words - A740RingGapWords - extra) return kIOReturnNoResources;
    const uint32_t rptr = __atomic_load_n(&fence_[A740_MEMPTRS_RPTR / 4u], __ATOMIC_ACQUIRE);
    if (rptr >= size_words) return poison();
    const uint32_t used = (next_ - rptr) & mask;
    if (word_count + extra + A740RingGapWords > size_words - used) return kIOReturnBusy;
    uint32_t at = next_;
    IOReturn status = framed ? emitPrologue(at, reset, issued_, &at) : kIOReturnSuccess;
    if (status) return status;
    for (size_t i = 0; i < word_count; ++i) ring_[(at + i) & mask] = words[i];
    uint32_t end = at = (at + uint32_t(word_count)) & mask;
    if (kind == RingFenceKernel) status = emitFence(at, seq, &end);
    else if (framed) status = emitFramedFence(at, seq, &end);
    if (status) return status;
    if (io_.barrier(io_.cookie)) return poison();
    if (reset) reset_pending_ = false;
    __atomic_store_n(&next_, end, __ATOMIC_RELEASE);
    if (kind != RingFenceNone) __atomic_store_n(&issued_, seq, __ATOMIC_RELEASE);
    *fence = kind == RingFenceNone ? end : seq;
    return io_.more(io_.more_cookie);
}

size_t A740Ring::between(uint32_t *words) const
{
    if (!switch_.anywhere) return 0;
    const uint32_t stop = A740_CP_SET_MARKER_IB1LIST_END;
    const uint32_t br = A740_CP_THREAD_SYNC | A740_CP_THREAD_BR;
    const uint32_t both = A740_CP_THREAD_BOTH;
    const uint32_t start = A740_CP_SET_MARKER_IB1LIST_START;
    size_t n = packet(words, 0, A740_PM4_CP_SET_MARKER, &stop, 1);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &br, 1);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    return n ? packet(words, n, A740_PM4_CP_SET_MARKER, &start, 1) : 0;
}

IOReturn A740Ring::begin()
{
    /* 32 dwords (128 bytes = 4 * A740_RING_BLOCK_BYTES): match verified A740 restorePreemptState()
     * so CP_SET_PSEUDO_REG / CP_SET_AMBLE execute on SYNC|BR and CP_CONTEXT_SWITCH_YIELD executes
     * on BOTH with balanced IFPC markers, without dropping CP_PROTECT_CNTL via CP_SET_PROTECTED_MODE(0). */
    uint32_t words[A740RingBeginWords] = {}, wptr = 0;
    const uint32_t both = A740_CP_THREAD_BOTH;
    const uint32_t br = A740_CP_THREAD_SYNC | A740_CP_THREAD_BR;
    const uint32_t ifpcOff = A740_CP_SET_MARKER_IFPC_DISABLE;
    const uint32_t ifpcOn = A740_CP_SET_MARKER_IFPC_ENABLE;
    size_t n = packet(words, 0, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    if (n) n = packet(words, n, A740_PM4_CP_SET_MARKER, &ifpcOff, 1);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &br, 1);
    if (n) n = switchWords(words, n);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    if (n) n = packet(words, n, A740_PM4_CP_SET_MARKER, &ifpcOn, 1);
    if (n) n = yieldPacket(words, n);
    return n == A740RingBeginWords ? submitRaw(words, n, &wptr) : poison();
}

IOReturn A740Ring::nudgeYield()
{
    /* A740 SQE will not clear CP_CONTEXT_SWITCH_CNTL.STOP on an idle ring (RPTR == WPTR) that
     * already passed IB1LIST_END/IFPC_ENABLE without a fresh bracketed YIELD (Adreno740 verified).
     * Called directly from A740Rings::leave()/arrived() under lock_, so advance WPTR without io_.more. */
    if (!attached_ || poisoned()) return kIOReturnNotReady;
    const uint32_t size_words = uint32_t(ring_bytes_ / 4u), mask = size_words - 1u;
    const uint32_t rptr = __atomic_load_n(&fence_[A740_MEMPTRS_RPTR / 4u], __ATOMIC_ACQUIRE);
    if (rptr >= size_words) return poison();
    const uint32_t used = (next_ - rptr) & mask;
    if (A740RingNudgeWords + A740RingGapWords > size_words - used) return kIOReturnBusy;
    uint32_t words[A740RingNudgeWords] = {};
    const uint32_t br = A740_CP_THREAD_SYNC | A740_CP_THREAD_BR;
    const uint32_t both = A740_CP_THREAD_BOTH;
    const uint32_t mDirect = A740_CP_SET_MARKER_DIRECT_RENDER;
    const uint32_t ifpcOff = A740_CP_SET_MARKER_IFPC_DISABLE;
    const uint32_t ifpcOn = A740_CP_SET_MARKER_IFPC_ENABLE;
    size_t n = packet(words, 0, A740_PM4_CP_THREAD_CONTROL, &br, 1);
    if (n) n = switchWords(words, n);
    if (n) n = packet(words, n, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    if (n) n = packet(words, n, A740_PM4_CP_SET_MARKER, &mDirect, 1);
    if (n) n = packet(words, n, A740_PM4_CP_SET_MARKER, &ifpcOff, 1);
    if (n) n = packet(words, n, A740_PM4_CP_SET_MARKER, &ifpcOn, 1);
    if (n) n = yieldPacket(words, n);
    if (n != A740RingNudgeWords) return poison();
    for (uint32_t i = 0; i < A740RingNudgeWords; ++i) ring_[(next_ + i) & mask] = words[i];
    if (io_.barrier(io_.cookie)) return poison();
    __atomic_store_n(&next_, (next_ + A740RingNudgeWords) & mask, __ATOMIC_RELEASE);
    return catchUp();
}

IOReturn A740Ring::rest()
{
    uint32_t words[2u + A740RingYieldWords], wptr = 0;
    const uint32_t both = A740_CP_THREAD_BOTH;
    size_t n = packet(words, 0, A740_PM4_CP_THREAD_CONTROL, &both, 1);
    if (n) n = yieldPacket(words, n);
    return n ? submitRaw(words, n, &wptr) : poison();
}

IOReturn A740Ring::recover()
{
    if (!attached_) return kIOReturnNotReady;
    for (size_t i = 0; i < ring_bytes_ / 4u; ++i) ring_[i] = 0;
    if (io_.barrier(io_.cookie)) return poison();
    __atomic_store_n(&fence_[A740_MEMPTRS_RPTR / 4u], 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&fence_[A740_MEMPTRS_BV_RPTR / 4u], 0u, __ATOMIC_RELAXED);
    __atomic_store_n(&fence_[A740_MEMPTRS_BV_FENCE / 4u], issued_, __ATOMIC_RELAXED);
    __atomic_store_n(&fence_[A740_MEMPTRS_FENCE / 4u], issued_, __ATOMIC_RELEASE);
    next_ = given_ = 0;
    reset_pending_ = true;
    __atomic_store_n(&poisoned_, false, __ATOMIC_RELEASE);
    return kIOReturnSuccess;
}
