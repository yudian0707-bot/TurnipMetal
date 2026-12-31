/* SPDX-License-Identifier: MIT */
/* What every modelled GPU does the same: it walks the tables of the one space, keeps what it found in a TLB until that is flushed, and runs
 * IBs. The rest of a GPU is its GpuMachine.h, found by the include path: a class Machine on top of GpuModel with
 *   rings        its GpuRings
 *   onRing(ring) how many submissions are on it
 *   step()       runs the next submission up to its fence; false when there is none, or it stopped before that
 *   restart()    the GPU starts, its rings empty
 *   wipe()       it stopped for a recovery */
#ifndef GPU_MODEL_H
#define GPU_MODEL_H
#include "GpuHost.h"
#include <atomic>
#include "HostSched.h"
#include "GpuDevice.h"

inline int failures;
#define CHECK(x) do {if(!(x)) {std::printf("%s:%d: %s\n",__FILE__,__LINE__,#x);++failures;}} while(0)

class GpuModel {
protected:
    struct Leaf {uint64_t physical=0;bool writable=false;};
    std::map<uint64_t,Leaf> tlb_;                      /* by page */
    uint64_t root_=0,discarded_=0;                     /* discarded_: the page the SMMU keeps writes from */
    Leaf walk(uint64_t iova) const
    {
        const uint64_t *at=leaf(iova);
        return at && (*at&3)==3?Leaf{*at&UINT64_C(0xfffffff000),!(*at&0x80)}:Leaf{};
    }
    void flushPage(uint64_t page) {tlb_.erase(page);if(walk(page).physical)flushed_mapped.push_back(page);}
    IOReturn discard(uint64_t physical)
    {
        CHECK(!asleep && !discarded_);
        if(discards)discarded_=physical;
        return discards?kIOReturnSuccess:kIOReturnUnsupported;
    }
    struct Progress {uint64_t since=0,spent=0;};       /* in the IB a ring is in */
    enum class Ran {All,Paused,Hung};
    Ran runIb(uint64_t iova,uint32_t dwords,Progress &progress)
    {
        uint32_t first=0;
        std::vector<uint64_t> missed;
        for(uint64_t end=iova+dwords*UINT64_C(4),p=iova;p<end;p+=Page)
            if(const uint8_t *ib=cpu(p)) {if(p==iova)std::memcpy(&first,ib,4);} else missed.push_back(p);
        if(hang_at && first==hang_at)return Ran::Hung;   /* a shader without an end */
        if(pause_at && first==pause_at) {pause_at=0;return Ran::Paused;}
        if(const auto it=lasts.find(first);it!=lasts.end()) {
            const uint64_t t=GpuNow();
            progress.spent+=progress.since?t-progress.since:0;progress.since=t;
            if(progress.spent<it->second)return Ran::Paused;
            progress={};
        }
        faults.insert(faults.end(),missed.begin(),missed.end());
        ran.push_back(first);
        return Ran::All;
    }
public:
    enum : uint32_t {Continued=1u<<31};                /* in a tag: not the first IB of its command buffer */
    GpuSpace space;
    GpuDevice device;
    bool asleep=false;
    std::atomic<int> holders=0;
    std::function<void()> recovering;                  /* set: a recovery has the GPU, which still runs until this was called */
    uint64_t cp_ahead=0;                               /* the GPU's counter at 0 of the CPU's clock */
    uint64_t counter(uint64_t at) const {return at*GpuClockTicks/GpuClockNs+cp_ahead;}   /* this host's clock counts nanoseconds */
    uint32_t hang_at=0;                                /* the GPU stops in a submission that runs an IB at this address */
    uint32_t pause_at=0;                               /* a step ends in this IB, and the next one goes on from there */
    std::map<uint32_t,uint64_t> lasts;                 /* ns on the GPU that the IBs with these tags take; the steps end in them */
    std::vector<uint32_t> ran;                         /* the first dword of every IB, in the order the GPU ran them */
    std::vector<uint64_t> faults,flushed_mapped;       /* flushed_mapped: pages the tables still had when they left the TLB */
    bool discards=true;                                /* the SMMU can keep writes from a page */
    GpuModel() {HostManualCalls(true);}
    void wipe() {}

    /* Where the tables have the page of iova, or null. */
    uint64_t *leaf(uint64_t iova) const
    {
        uint64_t table=root_,*entry=nullptr;
        for(unsigned level=1;level<=3;++level) {
            auto *cpu=reinterpret_cast<uint64_t *>(ram.at(table));
            if(!cpu)return nullptr;
            entry=cpu+(iova>>(39-9*level)&511);
            if(level<3 && (*entry&3)!=3)return nullptr;
            table=*entry&UINT64_C(0xfffffff000);
        }
        return entry;
    }
    /* The physical address the GPU reaches at iova: from the TLB, else the walk; 0 for a fault. */
    uint64_t reach(uint64_t iova,bool write=false)
    {
        const uint64_t page=iova&~uint64_t(Page-1);
        auto hit=tlb_.find(page);
        if(hit==tlb_.end()) {
            const Leaf leaf=walk(page);
            if(!leaf.physical)return 0;
            hit=tlb_.emplace(page,leaf).first;
        }
        return write && !hit->second.writable?0:hit->second.physical+iova%Page;
    }
    /* As a shader does: a fault reads zeros and writes nothing. */
    uint32_t load(uint64_t iova)
    {
        const uint8_t *at=cpu(iova);
        uint32_t value=0;
        if(at)std::memcpy(&value,at,4);else faults.push_back(iova);
        return value;
    }
    void store(uint64_t iova,uint32_t value)
    {
        const uint64_t physical=reach(iova,true);
        if(!physical)faults.push_back(iova);
        else if((physical&~uint64_t(Page-1))!=discarded_)std::memcpy(ram.at(physical),&value,4);
    }
    uint8_t *cpu(uint64_t iova,bool write=false) {const uint64_t p=reach(iova,write);return p?ram.at(p):nullptr;}
};
#endif
