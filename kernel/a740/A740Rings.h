/* SPDX-License-Identifier: MIT */
#ifndef A740_RINGS_H
#define A740_RINGS_H
#include "A740Ring.h"
#include "GpuHardware.h"

/* Buffers owned by the board driver for A740Rings. */
struct A740GpuBuffer {
    uint64_t iova;
    uint64_t bytes;
    void *cpu;
};

enum : unsigned {
    A740BufferRing = 0,
    A740BufferMemptrs = A740BufferRing + GpuRings::Count,
    A740BufferRecord = A740BufferMemptrs + GpuRings::Count,
    A740BufferSmmuInfo = A740BufferRecord + GpuRings::Count,
    A740BufferPostamble = A740BufferSmmuInfo + 1,
    A740BufferCount = A740BufferPostamble + 1
};

/* Four-ring fair scheduler for Adreno 740, matching the A830 policy: Desktop preempts application rings (including mid-IB
 * via IB1LIST_START/END brackets) and leaves only between jobs; application rings share GPU time fairly. Optional OOB
 * callbacks stay held across trigger, in-flight switch, and non-Desktop residency, releasing only when cleanly back on
 * Desktop with no switch in flight. */
class A740Rings final : public GpuRings {
public:
    static constexpr uint64_t PatienceNs = 100000000;
    static constexpr uint64_t TurnNs = 2000000;
    static constexpr uint64_t AheadNs = 4000000;
    static constexpr uint64_t InterruptNs = 1000000;
    static constexpr uint64_t SwitchNs = 5000000000;
    static constexpr uint64_t FirstIdleCheckNs = 200000;
    static constexpr uint64_t NudgeIntervalNs = 2000000;
    static constexpr uint32_t MaxSwitchNudges = 16u;

    IOReturn attach(const A740RingIo &, const A740GpuBuffer *buffers, uint64_t ttbr0);
    void restart();
    void stop() override { GpuHeld held(lock_); stopped_ = true; }
    void wipe();
    void look() override;

    IOReturn submit(unsigned ring, uint32_t context, const GpuIb *ibs, unsigned count, uint32_t *seq) override;
    uint32_t completed(unsigned ring) const override {
        return ring_[single_ring_ ? unsigned(Desktop) : ring].completed();
    }
    A740Ring &operator[](unsigned ring) { return ring_[ring]; }
    unsigned current() const override { return __atomic_load_n(&current_, __ATOMIC_ACQUIRE); }
    void enter(unsigned ring, uint64_t used) override;
    uint64_t used(unsigned ring) const override { return __atomic_load_n(&used_[ring], __ATOMIC_RELAXED); }
    uint32_t submitted() const {
        if (single_ring_) return ring_[Desktop].lastSubmitted();
        uint32_t all = 0;
        for (const A740Ring &ring : ring_) all += ring.lastSubmitted();
        return all;
    }
    uint32_t retired() const {
        if (single_ring_) return ring_[Desktop].completed();
        uint32_t all = 0;
        for (const A740Ring &ring : ring_) all += ring.completed();
        return all - __atomic_load_n(&switching_, __ATOMIC_ACQUIRE);
    }
    bool failed() const { return __atomic_load_n(&failed_, __ATOMIC_ACQUIRE); }
    bool switching() const { return __atomic_load_n(&switching_, __ATOMIC_ACQUIRE) != 0u; }
    bool singleRing() const { return single_ring_; }
    uint32_t nudgeCount() const { return __atomic_load_n(&total_nudges_, __ATOMIC_RELAXED); }
    uint32_t switchRetries() const { return __atomic_load_n(&switch_retries_, __ATOMIC_RELAXED); }
    uint32_t staleStopClears() const { return __atomic_load_n(&stale_stop_clears_, __ATOMIC_RELAXED); }
    const A740Ring &ringAt(unsigned ring) const { return ring_[ring]; }
    bool oobHeld() const { GpuHeld held(lock_); return oob_held_; }
    bool overdue(uint64_t now) const {
        return __atomic_load_n(&switching_, __ATOMIC_ACQUIRE) && int64_t(now - asked_) >= int64_t(GpuNsToAbs(SwitchNs));
    }
    GpuTimes &switches() override { return times_; }

private:
    struct Record;
    uint32_t words_[GpuMaxIbs * (4u + A740RingBetweenWords)]{};
    A740Ring ring_[Count];
    A740RingIo io_{};
    Record *record_[Count]{};
    uint64_t record_iova_[Count]{}, smmu_iova_ = 0;
    mutable GpuSpin lock_;
    uint32_t current_ = Desktop, next_ = Desktop, switching_ = 0;
    bool stopped_ = false, failed_ = false, keepalive_ = false, oob_held_ = false, single_ring_ = false;
    uint64_t asked_ = 0, last_nudge_ = 0;
    uint32_t nudges_ = 0, total_nudges_ = 0, switch_retries_ = 0, stale_stop_clears_ = 0;
    uint64_t waiting_ = 0, until_ = 0;
    uint64_t used_[Count]{};
    uint64_t least_ = 0;
    uint64_t charged_ = 0;
    bool working_ = false;
    GpuCall *alarm_ = nullptr;
    uint64_t alarm_at_ = 0;
    GpuTimes times_;

    bool busy(unsigned ring) const { return int32_t(ring_[ring].lastSubmitted() - ring_[ring].completed()) > 0; }
    void charge(uint64_t now);
    unsigned turn(uint64_t *again);
    bool holdOob();
    void releaseOob();
    IOReturn setKeepalive(bool on);
    IOReturn leave(unsigned to);
    bool arrived();
};
#endif
