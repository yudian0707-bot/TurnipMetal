/* SPDX-License-Identifier: MIT */
/* The Adreno 740 as the kernel core's tests need it (tests/kernel/GpuModel.h): four rings sharing one CP register set,
 * preempting between rings (including mid-IB on non-Desktop rings), checking A740 IFPC ordering, 9-word postamble,
 * GMU keepalive, refcounted OOB residency, and AHB fence drop retries. */
#ifndef GPU_MACHINE_H
#define GPU_MACHINE_H
#include "GpuModel.h"
#include "A740Regs.h"
#include "A740Rings.h"

class Machine : public GpuModel {
    enum : uint64_t {
        GpuPoolStart = UINT64_C(1) << 29,
        GpuSmmuInfoIova = UINT64_C(0x2000000),
        GpuPostambleIova = UINT64_C(0x2001000),
        GpuRingIova = UINT64_C(0x2100000),
        GpuMemptrsIova = UINT64_C(0x2180000),
        GpuRecordStride = UINT64_C(0x500000),
        GpuRecordIova = UINT64_C(0x3000000),
        Asid = 1
    };
    enum : uint32_t { RingWords = A740_RING_BYTES / 4u };

    GpuMemory memory_[A740BufferCount];
    GpuRange ranges_[A740BufferCount];
    A740GpuBuffer buffers_[A740BufferCount]{};
    struct Free { void operator()(uint8_t *memory) const { std::free(memory); } };
    std::unique_ptr<uint8_t, Free> records_[GpuRings::Count];

    struct Ring {
        uint32_t at = 0, wptr = 0;
        uint64_t save = 0;
        bool inside = false, ifpc_off = false;
        uint32_t opcode = 0;
        Progress progress;
    };
    Ring rings_[GpuRings::Count];
    unsigned loaded_ = 0;
    uint32_t cntl_ = 0, keepalive_ = 0, dropped_ = 0, gmem_save_restore_ = 0;
    uint64_t smmu_info_ = 0, restore_ = 0;
    int oob_count_ = 0;

    static Machine *self(void *context) { return static_cast<Machine *>(context); }
    static int barrier(void *) { return 0; }
    static int gmuWrite(void *c, uint32_t offset, uint32_t value)
    {
        Machine *r = self(c);
        CHECK(offset == A740_GMU_PWR_COL_PREEMPT_KEEPALIVE);
        r->keepalive_ = value;
        return r->asleep;
    }
    static bool oobAcquire(void *c)
    {
        Machine *r = self(c);
        ++r->oob_count_;
        return true;
    }
    static void oobRelease(void *c)
    {
        Machine *r = self(c);
        CHECK(r->oob_count_ > 0);
        --r->oob_count_;
    }
    static int ringWrite(void *c, uint32_t reg, uint32_t value)
    {
        Machine *r = self(c);
        if (reg == A740_RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE) {
            r->gmem_save_restore_ = value;
            return r->asleep;
        }
        const auto half = [&](uint64_t &to, bool high) {
            to = high ? uint32_t(to) | (uint64_t(value) << 32) : ((to >> 32) << 32) | value;
        };
        if (r->drops && (reg == A740_CP_RB_WPTR ||
                         reg == A740_CP_CONTEXT_SWITCH_SMMU_INFO ||
                         reg == A740_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR ||
                         reg == A740_CP_CONTEXT_SWITCH_CNTL)) {
            --r->drops;
            r->dropped_ = reg == A740_CP_RB_WPTR ? A740_AHB_FENCE_STATUS_WRITEDROPPED0
                                                 : A740_AHB_FENCE_STATUS_WRITEDROPPED1;
            return 0;
        }
        r->dropped_ = 0;
        if (reg == A740_CP_RB_WPTR) {
            const bool idleNudge = r->leaving() && r->keepalive_ == 1u && r->oob_count_ == 1;
            const int want_oob = r->loaded_ == GpuRings::Desktop ? 0 : 1;
            CHECK((idleNudge || (!r->leaving() && !r->keepalive_ && r->oob_count_ == want_oob)) &&
                  value == r->rings[r->loaded_].writeIndex());
            r->rings_[r->loaded_].wptr = value;
        }
        if (reg - A740_CP_CONTEXT_SWITCH_SMMU_INFO < 2u)
            half(r->smmu_info_, reg != A740_CP_CONTEXT_SWITCH_SMMU_INFO);
        if (reg - A740_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR < 2u)
            half(r->restore_, reg != A740_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR);
        if (reg == A740_CP_CONTEXT_SWITCH_CNTL) {
            if (value == 0u) {
                CHECK(r->leaving() && r->keepalive_ == 1u && r->oob_count_ == 1);
                r->cntl_ = 0u;
            } else {
                CHECK(!r->leaving() && value == A740_CP_CONTEXT_SWITCH_CNTL_VALUE &&
                      r->keepalive_ == 1u && r->oob_count_ == 1 &&
                      r->smmu_info_ == GpuSmmuInfoIova && r->gmem_save_restore_ == 1u);
                r->cntl_ = value;
            }
        }
        return r->asleep;
    }
    static int ringRead(void *c, uint32_t reg, uint32_t *value)
    {
        Machine *r = self(c);
        if (reg == A740_CP_CONTEXT_SWITCH_CNTL) *value = r->cntl_;
        else if (reg == A740_CP_RB_BASE) *value = uint32_t(r->buffers_[A740BufferRing + r->loaded_].iova);
        else if (reg == A740_CP_RB_BASE + 1u) *value = uint32_t(r->buffers_[A740BufferRing + r->loaded_].iova >> 32);
        else if (reg == A740_CP_RB_RPTR) *value = r->rings_[r->loaded_].at;
        else if (reg == A740_CP_RB_WPTR) *value = r->rings_[r->loaded_].wptr;
        else if (reg == A740_RBBM_STATUS)
            *value = r->rings_[r->loaded_].at == r->rings_[r->loaded_].wptr ? 0u : 0x80000001u;
        else *value = 0u;
        return r->asleep;
    }
    static int fenceStatus(void *c, int clear, uint32_t *status)
    {
        Machine *r = self(c);
        *status = r->dropped_;
        if (clear) r->dropped_ = 0;
        return 0;
    }

    struct Record {
        uint32_t magic, info, error, data, cntl, rptr, wptr, pad;
        uint64_t rptr_addr, rbase, counter, bv_rptr_addr;
    };
    uint32_t *memptrs(unsigned ring) { return static_cast<uint32_t *>(memory_[A740BufferMemptrs + ring].mapping()); }
    uint8_t &lastByte(unsigned ring) { return records_[ring].get()[A740_PREEMPT_RECORD_BYTES - 1u]; }
    bool leaving() const { return (cntl_ & A740_CP_CONTEXT_SWITCH_CNTL_STOP) != 0; }

    bool mayLeave(const Ring &r, const uint32_t *words)
    {
        if (r.at == r.wptr || !r.inside) return r.at == r.wptr;
        for (uint32_t at = r.at;;) {
            at = (at + 1u + ((words[at] >> 28) == 4u ? (words[at] & 0x7fu) : (words[at] & 0x3fffu))) % RingWords;
            const uint32_t opcode = (words[at] >> 28) == 7u ? ((words[at] >> 16) & 0x7fu) : 0u;
            if (at == r.wptr || opcode == A740_PM4_CP_THREAD_CONTROL) return true;
            uint32_t tag = 0;
            if (opcode == A740_PM4_CP_INDIRECT_BUFFER)
                std::memcpy(&tag, cpu(words[(at + 1u) % RingWords] | (uint64_t(words[(at + 2u) % RingWords]) << 32)), 4);
            if (opcode == A740_PM4_CP_INDIRECT_BUFFER && !(tag & Continued)) return false;
        }
    }

    void change()
    {
        unsigned next = 0;
        while (next < GpuRings::Count - 1u && buffers_[A740BufferRecord + next].iova != restore_) ++next;
        Ring &from = rings_[loaded_], &to = rings_[next];
        auto *left = reinterpret_cast<Record *>(records_[loaded_].get());
        auto *taken = reinterpret_cast<Record *>(records_[next].get());
        CHECK(next != loaded_ && from.save == buffers_[A740BufferRecord + loaded_].iova &&
              restore_ == buffers_[A740BufferRecord + next].iova);
        CHECK(left->magic == A740_PREEMPT_RECORD_MAGIC);
        left->rptr = from.at;
        left->wptr = from.wptr;
        lastByte(loaded_) = 1;
        loaded_ = next;
        to.progress.since = 0;
        CHECK(taken->magic == A740_PREEMPT_RECORD_MAGIC &&
              taken->cntl == a740RbCntl(A740_RING_BYTES) &&
              taken->rbase == buffers_[A740BufferRing + loaded_].iova &&
              taken->rptr_addr == buffers_[A740BufferMemptrs + loaded_].iova &&
              taken->bv_rptr_addr == taken->rptr_addr + 8u);
        CHECK(taken->rptr == to.at);
        to.wptr = taken->wptr;
        cntl_ = 0x340u;
        ++changes;
        device.completed();
    }

public:
    A740Rings rings;
    bool slow_switch = false;
    unsigned drops = 0, changes = 0;

    Machine()
    {
        CHECK(!space.prepare({39, 36, UINT64_C(1) << 39, GpuPoolStart, UINT64_C(1) << 39}, &root_));
        CHECK(!space.attach({this, root_,
            [](void *c, uint64_t iova, uint64_t bytes) {
                if (self(c)->asleep || self(c)->recovering) return kIOReturnNotReady;
                for (uint64_t page = iova; page < iova + bytes; page += Page) self(c)->flushPage(page);
                return kIOReturnSuccess;
            },
            [](void *c) {
                if (self(c)->recovering) std::exchange(self(c)->recovering, nullptr)();
                return self(c)->asleep;
            },
            [](void *c) { self(c)->tlb_.clear(); return kIOReturnSuccess; },
            [](void *c) { self(c)->root_ = 0; },
            [](void *c, uint64_t physical) { return self(c)->discard(physical); }}));

        struct Made { unsigned buffer; uint64_t iova, bytes; };
        std::vector<Made> made = {
            {A740BufferSmmuInfo, GpuSmmuInfoIova, Page},
            {A740BufferPostamble, GpuPostambleIova, Page}
        };
        for (unsigned ring = 0; ring < GpuRings::Count; ++ring) {
            made.push_back({A740BufferRing + ring, GpuRingIova + ring * A740_RING_BYTES, A740_RING_BYTES});
            made.push_back({A740BufferMemptrs + ring, GpuMemptrsIova + ring * Page, Page});
            records_[ring].reset(static_cast<uint8_t *>(std::calloc(1, A740_PREEMPT_RECORD_BYTES)));
            buffers_[A740BufferRecord + ring] = {GpuRecordIova + ring * GpuRecordStride,
                                                 A740_PREEMPT_RECORD_BYTES, records_[ring].get()};
        }
        for (const auto &m : made) {
            CHECK(!memory_[m.buffer].allocate(m.bytes, 36, true) &&
                  !space.reserveAt(&ranges_[m.buffer], m.iova, m.bytes) &&
                  !space.map(&ranges_[m.buffer], memory_[m.buffer],
                             {ArmSmmu4KRead | ArmSmmu4KWrite | ArmSmmu4KPrivileged, false}));
            buffers_[m.buffer] = {m.iova, m.bytes, memory_[m.buffer].mapping()};
        }
        const uint64_t ttbr0 = root_ | (uint64_t(Asid) << 48);
        const A740RingIo io = {this, ringWrite, ringRead, barrier, this, gmuWrite,
                               this, fenceStatus, nullptr, this, oobAcquire, oobRelease, nullptr, nullptr, false};
        CHECK(!rings.attach(io, buffers_, ttbr0));

        const auto *info = static_cast<const uint32_t *>(memory_[A740BufferSmmuInfo].mapping());
        CHECK(info[0] == A740_PREEMPT_SMMU_INFO_MAGIC &&
              (info[2] | (uint64_t(info[3]) << 32)) == ttbr0 &&
              info[4] == Asid);

        const auto *post = static_cast<const uint32_t *>(memory_[A740BufferPostamble].mapping());
        CHECK(post[0] == a740Pm4Type4(A740_RBBM_PERFCTR_SRAM_INIT_CMD, 1u) && post[1] == 1u &&
              post[2] == a740Pm4Type7(A740_PM4_CP_WAIT_REG_MEM, 6u) &&
              post[3] == A740_CP_WAIT_REG_MEM_WRITE_EQ &&
              post[4] == A740_RBBM_PERFCTR_SRAM_INIT_STATUS &&
              post[5] == 0u && post[6] == 1u && post[7] == 1u && post[8] == 0u);
    }

    uint32_t onRing(unsigned ring) { return rings[ring].lastSubmitted() - rings[ring].completed(); }

    bool step()
    {
        for (;;) {
            Ring &r = rings_[loaded_];
            uint32_t *const shadow = memptrs(loaded_);
            const auto *words = static_cast<const uint32_t *>(memory_[A740BufferRing + loaded_].mapping());
            __atomic_store_n(&shadow[0], r.at, __ATOMIC_RELEASE);
            if (leaving() && mayLeave(r, words)) {
                if (slow_switch) return false;
                change();
                continue;
            }
            if (r.at == r.wptr) return false;
            uint32_t at = r.at;
            const auto next = [&] { const uint32_t w = words[at]; at = (at + 1u) % RingWords; return w; };
            const uint32_t header = next(), opcode = (header >> 16) & 0x7fu;
            if ((header >> 28) == 4u) {
                for (uint32_t n = header & 0x7fu; n; --n) next();
                r.at = at;
                continue;
            }
            uint32_t payload[12] = {}, n = header & 0x3fffu;
            for (uint32_t i = 0; i < n; ++i) {
                const uint32_t w = next();
                if (i < 12u) payload[i] = w;
            }
            const auto address = [&](unsigned i) { return payload[i] | (uint64_t(payload[i + 1u]) << 32); };
            if (opcode == A740_PM4_CP_INDIRECT_BUFFER) {
                const size_t before = ran.size();
                const Ran end = runIb(address(0), payload[2], r.progress);
                if (end == Ran::Hung) r.inside = false;
                if (end != Ran::All) return false;
                CHECK(!(ran[before] & Continued) || r.opcode == opcode);
            }
            r.at = at;
            r.opcode = opcode;
            if (opcode == A740_PM4_CP_RESET_CONTEXT_STATE) {
                CHECK(r.ifpc_off);
                r.save = 0;
            }
            if (opcode == A740_PM4_CP_SET_PSEUDO_REG) {
                CHECK(n == 12u && payload[3] == A740_PSEUDO_REG_NON_SECURE_SAVE_ADDR);
                r.save = address(4);
            }
            if (opcode == A740_PM4_CP_SET_AMBLE)
                CHECK(address(0) == GpuPostambleIova && payload[2] == a740CpSetAmbleKmd(A740_POSTAMBLE_WORDS));
            if (opcode == A740_PM4_CP_SET_MARKER) {
                if (payload[0] == A740_CP_SET_MARKER_IFPC_DISABLE) r.ifpc_off = true;
                else if (payload[0] == A740_CP_SET_MARKER_IFPC_ENABLE) r.ifpc_off = false;
                else if (payload[0] == A740_CP_SET_MARKER_IB1LIST_START ||
                         payload[0] == A740_CP_SET_MARKER_IB1LIST_END) {
                    CHECK(loaded_ != GpuRings::Desktop);
                    r.inside = payload[0] == A740_CP_SET_MARKER_IB1LIST_START;
                }
            }
            if (opcode == A740_PM4_CP_CONTEXT_SWITCH_YIELD) {
                CHECK(!r.ifpc_off);
                if (leaving() && !slow_switch) change();
            }
            if (opcode == A740_PM4_CP_REG_TO_MEM) {
                CHECK(payload[0] == (A740_CP_ALWAYS_ON_COUNTER | (2u << 18) | (1u << 30)));
                const uint64_t count = counter(GpuNow());
                std::memcpy(cpu(address(1), true), &count, 8);
            }
            if (opcode == A740_PM4_CP_EVENT_WRITE7 && (payload[0] & A740_CP_EVENT_WRITE7_IRQ)) {
                CHECK(address(1) == buffers_[A740BufferMemptrs + loaded_].iova + A740_MEMPTRS_FENCE);
                __atomic_store_n(&shadow[0], at, __ATOMIC_RELEASE);
                __atomic_store_n(&shadow[1], payload[3], __ATOMIC_RELEASE);
                return true;
            }
        }
    }

    void restart()
    {
        for (Ring &r : rings_) r = {};
        loaded_ = 0;
        cntl_ = 0;
        tlb_.clear();
        rings.restart();
        const uint32_t dropped_before = rings[GpuRings::Desktop].wptrStats().dropped;
        drops = 1;
        CHECK(!rings[GpuRings::Desktop].begin() && !step() && !keepalive_ && !oob_count_);
        CHECK(rings[GpuRings::Desktop].wptrStats().dropped == dropped_before + 1u);
        drops = 0;
    }

    void wipe()
    {
        rings.wipe();
        for (unsigned ring = 0; ring < GpuRings::Count; ++ring) CHECK(!lastByte(ring));
    }
};
#endif
