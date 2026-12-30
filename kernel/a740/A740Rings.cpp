/* SPDX-License-Identifier: MIT */
#include "A740Rings.h"
#include <string.h>

/* struct a6xx_preempt_record (a6xx_gpu.h): the CPU-visible head; the rest is owned by the CP. */
struct A740Rings::Record {
    uint32_t magic, info, error, data, cntl, rptr, wptr, reserved;
    uint64_t rptr_addr, rbase, counter, bv_rptr_addr;
};

IOReturn A740Rings::attach(const A740RingIo &io, const A740GpuBuffer *buffers, uint64_t ttbr0)
{
    if (!buffers || !io.write32 || !io.read32 || !io.barrier ||
        (io.oob_acquire != nullptr) != (io.oob_release != nullptr))
        return kIOReturnBadArgument;
    if (!lock_.init() || !(alarm_ = GpuCallAllocate([](void *self, void *) {
            A740Rings *const rings = static_cast<A740Rings *>(self);
            { GpuHeld held(rings->lock_); rings->alarm_at_ = 0; }
            rings->look();
        }, this)))
        return kIOReturnNoMemory;
    least_ = GpuNsToAbs(AheadNs);
    io_ = io;
    single_ring_ = io.single_ring;
    io_.more_cookie = this;
    io_.more = [](void *self) {
        A740Rings *const rings = static_cast<A740Rings *>(self);
        rings->look();
        return rings->failed() ? kIOReturnTimeout : kIOReturnSuccess;
    };

    /* struct a7xx_cp_smmu_info. All clients share one GpuSpace, so ttbr0 (and its ASID) is written once here. */
    const uint32_t asid = uint32_t(ttbr0 >> 48) ? uint32_t(ttbr0 >> 48) : A740_PREEMPT_SMMU_INFO_ASID;
    const struct {
        uint32_t magic, reserved;
        uint64_t ttbr0;
        uint32_t asid, context_idr, context_bank;
    } smmu = {A740_PREEMPT_SMMU_INFO_MAGIC, 0, ttbr0, asid, 0, 0};
    memcpy(buffers[A740BufferSmmuInfo].cpu, &smmu, sizeof smmu);
    smmu_iova_ = buffers[A740BufferSmmuInfo].iova;

    /* A740 has no RBBM_SLICE_PERFCTR_SRAM_INIT_CMD: 9-dword KMD postamble. */
    const uint32_t postamble[A740_POSTAMBLE_WORDS] = {
        a740Pm4Type4(A740_RBBM_PERFCTR_SRAM_INIT_CMD, 1u), 1u,
        a740Pm4Type7(A740_PM4_CP_WAIT_REG_MEM, 6u),
        A740_CP_WAIT_REG_MEM_WRITE_EQ, A740_RBBM_PERFCTR_SRAM_INIT_STATUS, 0u, 1u, 1u, 0u
    };
    memcpy(buffers[A740BufferPostamble].cpu, postamble, sizeof postamble);

    for (unsigned r = 0; r < Count; ++r) {
        const A740GpuBuffer &ring = buffers[A740BufferRing + r];
        const A740GpuBuffer &memptrs = buffers[A740BufferMemptrs + r];
        record_[r] = static_cast<Record *>(buffers[A740BufferRecord + r].cpu);
        record_iova_[r] = buffers[A740BufferRecord + r].iova;
        const IOReturn status = ring_[r].attach(
            &io_, ring.cpu, size_t(ring.bytes), ring.iova,
            memptrs.cpu, size_t(memptrs.bytes), memptrs.iova,
            {record_iova_[r], buffers[A740BufferPostamble].iova, A740_POSTAMBLE_WORDS, r != Desktop, r << 30});
        if (status) return status;
    }
    return kIOReturnSuccess;
}

bool A740Rings::holdOob()
{
    if (oob_held_ || !io_.oob_acquire) return true;
    if (!io_.oob_acquire(io_.oob_cookie)) return false;
    oob_held_ = true;
    return true;
}

void A740Rings::releaseOob()
{
    if (!oob_held_) return;
    oob_held_ = false;
    if (io_.oob_release) io_.oob_release(io_.oob_cookie);
}

IOReturn A740Rings::setKeepalive(bool on)
{
    if (!on && !keepalive_) return kIOReturnSuccess;
    if (io_.gmu_write32 && io_.gmu_write32(io_.gmu_cookie, A740_GMU_PWR_COL_PREEMPT_KEEPALIVE, on ? 1u : 0u))
        return kIOReturnIOError;
    keepalive_ = on;
    return io_.barrier(io_.cookie) ? kIOReturnIOError : kIOReturnSuccess;
}

void A740Rings::restart()
{
    for (unsigned r = 0; r < Count; ++r) {
        (void)ring_[r].recover();
        const uint64_t memptrs = ring_[r].memptrsIova();
        *record_[r] = {
            A740_PREEMPT_RECORD_MAGIC, 0, 0, 0,
            a740RbCntl(ring_[r].ringBytes()), 0, 0, 0,
            memptrs + A740_MEMPTRS_RPTR, ring_[r].ringIova(), 0,
            memptrs + A740_MEMPTRS_BV_RPTR
        };
    }
    /* a6xx_preempt_hw_init: enable GMEM save/restore and clear any stale switch SMMU info. */
    (void)io_.write32(io_.cookie, A740_RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE, 1u);
    (void)io_.write32(io_.cookie, A740_CP_CONTEXT_SWITCH_SMMU_INFO, 0u);
    (void)io_.write32(io_.cookie, A740_CP_CONTEXT_SWITCH_SMMU_INFO + 1u, 0u);
    (void)io_.barrier(io_.cookie);
    if (io_.gmu_write32) (void)io_.gmu_write32(io_.gmu_cookie, A740_GMU_PWR_COL_PREEMPT_KEEPALIVE, 0u);
    GpuHeld held(lock_);
    keepalive_ = false;
    releaseOob();
    __atomic_store_n(&current_, uint32_t(Desktop), __ATOMIC_RELEASE);
    __atomic_store_n(&switching_, 0u, __ATOMIC_RELEASE);
    __atomic_store_n(&failed_, false, __ATOMIC_RELEASE);
    stopped_ = working_ = false;
    waiting_ = until_ = asked_ = last_nudge_ = 0;
    nudges_ = 0;
}

void A740Rings::wipe()
{
    for (Record *record : record_) memset(static_cast<void *>(record), 0, A740_PREEMPT_RECORD_BYTES);
}

IOReturn A740Rings::submit(unsigned on, uint32_t context, const GpuIb *ibs, unsigned count, uint32_t *seq)
{
    A740Ring &ring = ring_[single_ring_ ? unsigned(Desktop) : on];
    size_t words = 0;
    const auto packet = [&](uint32_t opcode, uint32_t payload) {
        words_[words++] = a740Pm4Type7(opcode, payload);
    };
    for (unsigned i = 0; i < count; ++i) {
        if (i && (ibs[i].flags & GpuIbBegins)) words += ring.between(words_ + words);
        packet(A740_PM4_CP_INDIRECT_BUFFER, 3u);
        words_[words++] = uint32_t(ibs[i].iova);
        words_[words++] = uint32_t(ibs[i].iova >> 32);
        words_[words++] = ibs[i].dwords;
    }
    if (count) ring.useContext(context);
    else {
        packet(A740_PM4_CP_NOP, 1u);
        words_[words++] = 0u;
    }
    return ring.submitFramed(words_, words, seq);
}

void A740Rings::enter(unsigned ring, uint64_t used)
{
    GpuHeld held(lock_);
    if (ring == current_) working_ = false;
    const uint64_t start = least_ - GpuNsToAbs(AheadNs);
    __atomic_store_n(&used_[ring], used > start ? used : start, __ATOMIC_RELAXED);
}

void A740Rings::look()
{
    GpuHeld held(lock_);
    if (stopped_) return;
    if (single_ring_) {
        if (ring_[Desktop].catchUp()) {
            stopped_ = true;
            __atomic_store_n(&failed_, true, __ATOMIC_RELEASE);
        }
        return;
    }
    if (switching_ && !arrived()) return;
    uint64_t again = 0;
    IOReturn status = ring_[current_].catchUp();
    if (!status) if (const unsigned to = turn(&again); to != current_) status = leave(to);
    if (status) {
        stopped_ = true;
        __atomic_store_n(&failed_, true, __ATOMIC_RELEASE);
    } else if (again && (!alarm_at_ || again < alarm_at_)) {
        alarm_at_ = again;
        GpuCallEnterDelayed(alarm_, again);
    }
}

void A740Rings::charge(uint64_t now)
{
    if (working_) __atomic_store_n(&used_[current_], used_[current_] + (now - charged_), __ATOMIC_RELAXED);
    charged_ = now;
}

unsigned A740Rings::turn(uint64_t *again)
{
    const uint64_t now = GpuNow(), ahead = GpuNsToAbs(AheadNs);
    charge(now);
    const bool desktop = busy(Desktop), here = busy(current_);
    working_ = current_ != Desktop && here;
    unsigned other = current_;
    for (unsigned r = 1; r < Count; ++r)
        if (r != current_ && busy(r) && (other == current_ || used_[r] < used_[other])) other = r;
    if (other != current_ || working_) {
        const uint64_t least = working_ && used_[current_] < used_[other] ? used_[current_] : used_[other];
        if (least > least_) least_ = least;
    }
    if (current_ == Desktop) {
        if (!here || other == current_) { waiting_ = 0; return other; }
        if (!waiting_) waiting_ = now;
        *again = waiting_ + GpuNsToAbs(PatienceNs);
        return now >= *again ? other : current_;
    }
    if (!here) return desktop ? unsigned(Desktop) : other;
    if (desktop) {
        *again = until_;
        return now >= until_ ? unsigned(Desktop) : current_;
    }
    if (other == current_) return other;
    if (used_[current_] >= used_[other] + ahead) return other;
    *again = now + (used_[other] + ahead - used_[current_]);
    return current_;
}

IOReturn A740Rings::leave(unsigned to)
{
    A740Ring &ring = ring_[current_];
    const bool wasIdle = !busy(current_);
    next_ = to;
    if (working_ && to != Desktop)
        __atomic_store_n(&used_[to], used_[to] + GpuNsToAbs(InterruptNs), __ATOMIC_RELAXED);
    record_[to]->wptr = ring_[to].give();
    if (!holdOob()) return kIOReturnIOError;
    if (io_.barrier(io_.cookie) || setKeepalive(true)) {
        (void)setKeepalive(false);
        if (current_ == Desktop) releaseOob();
        return kIOReturnIOError;
    }
    IOReturn status = ring.writeFenced(A740_CP_CONTEXT_SWITCH_SMMU_INFO, smmu_iova_, 2,
                                       A740_AHB_FENCE_STATUS_WRITEDROPPED1);
    if (!status)
        status = ring.writeFenced(A740_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR, record_iova_[to], 2,
                                  A740_AHB_FENCE_STATUS_WRITEDROPPED1);
    if (status) {
        (void)setKeepalive(false);
        if (current_ == Desktop) releaseOob();
        return status;
    }
    asked_ = last_nudge_ = GpuNow();
    nudges_ = 0u;
    __atomic_store_n(&switching_, 1u, __ATOMIC_RELEASE);
    /* Write CP_CONTEXT_SWITCH_CNTL=0x341 with a base-aware fenced loop: clear any stale
     * WRITEDROPPED1 before Try #0, and if a retry sees CP_RB_BASE already moved to next_,
     * stop immediately instead of re-arming STOP=1 on top of next_. */
    if (io_.fence_status) {
        uint32_t stale = 0;
        (void)io_.fence_status(io_.fence_cookie, 1, &stale);
    }
    status = kIOReturnSuccess;
    for (uint32_t tries = 0;; ++tries) {
        if (io_.write32(io_.cookie, A740_CP_CONTEXT_SWITCH_CNTL, A740_CP_CONTEXT_SWITCH_CNTL_VALUE)) {
            status = kIOReturnIOError;
            break;
        }
        if (!io_.fence_status) break;
        uint32_t fstat = 0;
        if (io_.barrier(io_.cookie) || io_.fence_status(io_.fence_cookie, 0, &fstat)) {
            status = kIOReturnIOError;
            break;
        }
        if (!(fstat & A740_AHB_FENCE_STATUS_WRITEDROPPED1)) break;
        uint32_t bLo = 0, bHi = 0;
        if (!io_.read32(io_.cookie, A740_CP_RB_BASE, &bLo) &&
            !io_.read32(io_.cookie, A740_CP_RB_BASE + 1u, &bHi) &&
            ((uint64_t(bHi) << 32) | bLo) == ring_[to].ringIova()) {
            /* Hardware already accepted Try #0 and switched CP_RB_BASE to next_. */
            (void)io_.fence_status(io_.fence_cookie, 1, &fstat);
            break;
        }
        if (tries + 1u >= A740RingWptrRetries) {
            status = kIOReturnTimeout;
            break;
        }
        (void)io_.fence_status(io_.fence_cookie, 1, &fstat);
        if (io_.delay_us) io_.delay_us(io_.cookie, A740RingWptrDelayUs);
        __atomic_fetch_add(&switch_retries_, 1u, __ATOMIC_RELAXED);
    }
    /* Never call ring.nudgeYield() inline right after writing CP_CONTEXT_SWITCH_CNTL=STOP:
     * emitFramedFence() fires CP_EVENT_WRITE7(IRQ) 9 dwords before CP_CONTEXT_SWITCH_YIELD, so
     * !busy(current_) is already true while SQE is about to hit YIELD and switch CP_RB_BASE to
     * next_. Writing current_'s CP_RB_WPTR concurrently would smash next_'s live WPTR register.
     * Instead arm a short alarm (200 us when idle, 2 ms otherwise) and only nudge in arrived()
     * after confirming CP_RB_BASE == current_, RBBM_STATUS idle, and RPTR == WPTR == given_. */
    if (!status) {
        const uint64_t checkAt = asked_ + GpuNsToAbs(wasIdle ? FirstIdleCheckNs : NudgeIntervalNs);
        if (!alarm_at_ || checkAt < alarm_at_) {
            alarm_at_ = checkAt;
            GpuCallEnterDelayed(alarm_, checkAt);
        }
    }
    return status;
}

bool A740Rings::arrived()
{
    uint32_t cntl = 0, baseLo = 0u, baseHi = 0u;
    if (io_.read32(io_.cookie, A740_CP_CONTEXT_SWITCH_CNTL, &cntl) ||
        io_.read32(io_.cookie, A740_CP_RB_BASE, &baseLo) ||
        io_.read32(io_.cookie, A740_CP_RB_BASE + 1u, &baseHi)) {
        const uint64_t checkAt = GpuNow() + GpuNsToAbs(NudgeIntervalNs);
        if (!alarm_at_ || checkAt < alarm_at_) {
            alarm_at_ = checkAt;
            GpuCallEnterDelayed(alarm_, checkAt);
        }
        return false;
    }
    const uint64_t hwBase = (uint64_t(baseHi) << 32) | baseLo;
    if (cntl & A740_CP_CONTEXT_SWITCH_CNTL_STOP) {
        const uint64_t now = GpuNow();
        /* If hardware has already loaded ring_[next_] (CP_RB_BASE == ring_[next_].ringIova())
         * and STOP=1 is still latched past FirstIdleCheckNs while RBBM is idle (or past 2 ms),
         * clear the stale STOP=1 on next_ and complete the switch instead of deadlocking sw=1. */
        if (hwBase == ring_[next_].ringIova()) {
            const uint64_t elapsed = now > asked_ ? (now - asked_) : 0u;
            uint32_t rbbm = 0u;
            const bool hwIdle = !io_.read32(io_.cookie, A740_RBBM_STATUS, &rbbm) && !(rbbm & ~1u);
            if ((hwIdle && elapsed >= GpuNsToAbs(FirstIdleCheckNs)) ||
                elapsed >= GpuNsToAbs(NudgeIntervalNs)) {
                if (!ring_[next_].writeFenced(A740_CP_CONTEXT_SWITCH_CNTL, 0u, 1,
                                              A740_AHB_FENCE_STATUS_WRITEDROPPED1)) {
                    __atomic_fetch_add(&stale_stop_clears_, 1u, __ATOMIC_RELAXED);
                    cntl = 0u;
                }
            }
        }
    }
    if (cntl & A740_CP_CONTEXT_SWITCH_CNTL_STOP) {
        const uint64_t now = GpuNow();
        A740Ring &ring = ring_[current_];
        const uint64_t waitNs = nudges_ == 0u ? FirstIdleCheckNs : NudgeIntervalNs;
        /* Only nudge when hardware is provably parked in waitin on current_ (matching
         * NativeAdrenoPreempt::idleStuck): CP_RB_BASE == current_, RBBM_STATUS idle (<= 1),
         * CP_RB_RPTR == CP_RB_WPTR == ring.given(), and STOP still set on re-read. Never touch
         * CP_CONTEXT_SWITCH_CNTL or CP_RB_WPTR while hardware is busy or already on next_. */
        if (hwBase == ring.ringIova() && nudges_ < MaxSwitchNudges &&
            now > last_nudge_ && (now - last_nudge_) >= GpuNsToAbs(waitNs)) {
            uint32_t rbbm = 0u, hwRptr = 0u, hwWptr = 0u, cntl2 = 0u, baseLo2 = 0u, baseHi2 = 0u;
            const bool parked =
                !io_.read32(io_.cookie, A740_RBBM_STATUS, &rbbm) && !(rbbm & ~1u) &&
                !io_.read32(io_.cookie, A740_CP_RB_RPTR, &hwRptr) &&
                !io_.read32(io_.cookie, A740_CP_RB_WPTR, &hwWptr) &&
                hwRptr == hwWptr && hwRptr == ring.given() &&
                !io_.read32(io_.cookie, A740_CP_RB_BASE, &baseLo2) &&
                !io_.read32(io_.cookie, A740_CP_RB_BASE + 1u, &baseHi2) &&
                ((uint64_t(baseHi2) << 32) | baseLo2) == ring.ringIova() &&
                !io_.read32(io_.cookie, A740_CP_CONTEXT_SWITCH_CNTL, &cntl2) &&
                (cntl2 & A740_CP_CONTEXT_SWITCH_CNTL_STOP);
            if (parked) {
                const IOReturn kick =
                    !ring.writeFenced(A740_CP_CONTEXT_SWITCH_CNTL, 0u, 1, A740_AHB_FENCE_STATUS_WRITEDROPPED1) &&
                    !ring.writeFenced(A740_CP_CONTEXT_SWITCH_SMMU_INFO, smmu_iova_, 2,
                                      A740_AHB_FENCE_STATUS_WRITEDROPPED1) &&
                    !ring.writeFenced(A740_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR, record_iova_[next_], 2,
                                      A740_AHB_FENCE_STATUS_WRITEDROPPED1) &&
                    !ring.writeFenced(A740_CP_CONTEXT_SWITCH_CNTL, A740_CP_CONTEXT_SWITCH_CNTL_VALUE, 1,
                                      A740_AHB_FENCE_STATUS_WRITEDROPPED1)
                    ? (ring.writeIndex() != ring.given() ? ring.catchUp() : ring.nudgeYield())
                    : kIOReturnIOError;
                if (!kick) {
                    last_nudge_ = now;
                    ++nudges_;
                    __atomic_fetch_add(&total_nudges_, 1u, __ATOMIC_RELAXED);
                }
            }
        }
        if (nudges_ < MaxSwitchNudges) {
            const uint64_t checkAt = now + GpuNsToAbs(nudges_ == 0u ? FirstIdleCheckNs : NudgeIntervalNs);
            if (!alarm_at_ || checkAt < alarm_at_) {
                alarm_at_ = checkAt;
                GpuCallEnterDelayed(alarm_, checkAt);
            }
        }
        return false;
    }
    if (hwBase != ring_[next_].ringIova()) {
        /* Switch did not take in hardware (e.g. GX power-collapsed and reset CP_CONTEXT_SWITCH_CNTL
         * while still on current_). Never desync current_ from CP_RB_BASE; clear switching_ so look()
         * retries cleanly from the real hardware ring. */
        (void)setKeepalive(false);
        __atomic_store_n(&switching_, 0u, __ATOMIC_RELEASE);
        if (current_ == Desktop) releaseOob();
        return true;
    }
    (void)setKeepalive(false);
    const uint64_t now = GpuNow();
    charge(now);
    working_ = false;
    __atomic_store_n(&current_, next_, __ATOMIC_RELEASE);
    __atomic_store_n(&switching_, 0u, __ATOMIC_RELEASE);
    if (current_ == Desktop) releaseOob();
    until_ = waiting_ ? now + GpuNsToAbs(TurnNs) : 0;
    waiting_ = 0;
    const uint32_t us = uint32_t(GpuAbsToNs(now - asked_) / 1000u);
    if (times_.add(us)) times_.longest = us;
    return true;
}
