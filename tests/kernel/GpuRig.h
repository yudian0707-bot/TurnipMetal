/* SPDX-License-Identifier: MIT */
/* The device under test on a modelled machine, whose GPU runs one submission per step(), so a test decides when it gets how far. */
#ifndef GPU_RIG_H
#define GPU_RIG_H
#include "GpuMachine.h"
#include "GpuSurfaceCache.h"
#include "IOSurfaceModel.h"

bool GpuCpuPagesFit() {return true;}
size_t GpuCpuPageSize() {return CpuPage;}
IOReturn GpuCacheMaintain(void *,size_t,GpuCacheOperation) {return kIOReturnSuccess;}
IOReturn GpuCacheSetWriteCombined(const GpuSpan *spans,size_t count,bool)
{
    CHECK(spans && count>0);
    for(size_t i=0;i<count;++i)CHECK(spans[i].bytes>0 && !(spans[i].physical%CpuPage) && !(spans[i].bytes%CpuPage));
    return kIOReturnSuccess;
}

class Rig : public Machine {
    static Rig *self(void *context) {return static_cast<Rig *>(context);}
    static IOReturn acquire(void *c)
    {
        Rig *r=self(c);
        if(r->down)return kIOReturnNotResponding;
        r->asleep=false;++r->holders;
        return kIOReturnSuccess;
    }
    static void releasePower(void *c) {--self(c)->holders;}
    static bool look(void *task,uint32_t id,void **surface,IOMemoryDescriptor **memory,uint64_t *offset,uint64_t *bytes)
    {
        const auto found=surfaces().find(id);
        if(found==surfaces().end() || !found->second->visible.count(task))return false;
        IOSurface &s=*found->second;
        s.retain();
        *surface=static_cast<OSObject *>(&s);*memory=s.memory;*offset=s.offset;*bytes=s.bytes;
        return true;
    }
    /* Whoever locks the surface the moment it is marked must wait for the write it is marked for. */
    inline static void (*mark_)(void *watch);
    static void written(void *watch)
    {
        mark_(watch);
        GpuRun run{};
        CHECK(current()->device.waitSurface(watch,GpuNow(),&run)==kIOReturnTimeout);
    }
    static IOMemoryMap *map(IOMemoryDescriptor *memory,void *,bool,uint64_t *address)
    {
        *address=reinterpret_cast<uint64_t>(memory->pages->bytes);
        return new IOMemoryMap(memory);
    }
public:
    bool down=false,polled=false;
    int ring_failures=0,pages_done=0;
    unsigned placed=0;                                 /* times the governor heard of work */
    std::vector<std::string> lines;
    static std::map<uint32_t,std::unique_ptr<IOSurface>> &surfaces() {static std::map<uint32_t,std::unique_ptr<IOSurface>> all;return all;}
    static Rig *&current() {static Rig *rig;return rig;}

    explicit Rig(uint64_t budget=UINT64_C(1)<<30,uint64_t reserve=0)
    {
        current()=this;
        surfaces().clear();
        restart();
        GpuDeviceConfig config{};
        config.rings=&rings;config.space=&space;config.output_bits=36;config.render_reserve=reserve;
        config.info.budget_bytes=budget;config.info.max_bo_bytes=GpuMemoryMaxBytes;config.info.chip_id=0x43050a01;
        config.power={this,acquire,releasePower,[](void *c) {return !self(c)->asleep;},[](void *c) {++self(c)->placed;},
            [](void *c) {return self(c)->polled;},[](void *c) {++self(c)->ring_failures;},
            [](const char *line) {current()->lines.push_back(line);}};
        config.services={look,nullptr,nullptr,nullptr,map,[](IOMemoryMap *m) {delete m;},
            [](void *page) {std::free(page);++current()->pages_done;}};
        GpuSurfaceCachesStart(&device,this,&config.services);
        mark_=config.services.surface_written;config.services.surface_written=written;
        CHECK(!device.start(config));
    }

    ~Rig() {rings.stop();while(HostRunCalls(true)) {}}   /* no call comes later */

    /* The fence interrupt, its thread and the calls it kicks. */
    void interrupt() {device.completed();device.retired();settle();}
    void settle() {while(HostRunCalls(false)) {}}
    void run() {for(settle();step();)interrupt();}
    void ticks(unsigned n) {while(n--) {device.tick();settle();}}
    /* The system is short of memory until every surface that no job names has given its pages back. */
    void squeeze() {HostMemoryShort(true);ticks(3);HostMemoryShort(false);}
    /* Until the rings are empty, whatever the jobs take, or so many ns went by. */
    void work(uint64_t ns=UINT64_C(20000000000))
    {
        for(const uint64_t end=GpuNow()+ns;onRing() && GpuNow()<end;)if(step())interrupt();else settle();
    }
    uint32_t recover(bool blame)
    {
        uint32_t replayed=0;
        device.halt(true);
        wipe();
        device.rewind(blame,&replayed);
        restart();
        device.halt(false);
        device.retired();
        settle();
        return replayed;
    }
    using Machine::onRing;
    uint32_t onRing() {uint32_t all=0;for(unsigned ring=0;ring<GpuRings::Count;++ring)all+=onRing(ring);return all;}

    /* ---- the system */

    static IOSurface *surface(uint32_t id,uint64_t bytes,std::set<void *> visible,uint64_t offset=0)
    {
        auto pages=std::make_shared<Pages>((offset+bytes+Page-1)/Page*Page);
        auto &made=surfaces()[id];
        made=std::make_unique<IOSurface>(new IOMemoryDescriptor(std::move(pages),kIODirectionInOut),offset,bytes,std::move(visible));
        return made.get();
    }
};

/* A program: its task, its connection and the calls it makes. */
struct Client {
    Rig &rig;
    Task task;
    GpuPage *page;
    GpuConnection *c;
    explicit Client(Rig &r,const char *name="test",bool render_server=false,int pid=100):rig(r)
    {
        page=static_cast<GpuPage *>(std::aligned_alloc(GpuPageBytes,GpuPageBytes));
        std::memset(static_cast<void *>(page),0,GpuPageBytes);
        c=rig.device.open(page,page,pid,name,render_server);
    }
    ~Client() {quit();}
    /* The program exits. */
    void quit()
    {
        if(!c)return;
        rig.device.close(c);
        rig.device.forget(c);
        c=nullptr;
        rig.settle();
    }
    IOReturn create(GpuBoCreated *out,GpuBoCreate request) {return rig.device.createBo(c,&task,request,out);}
    GpuBoCreated bo(uint64_t bytes=Page,uint32_t flags=GpuBoCached)
    {
        GpuBoCreated out{};
        CHECK(!create(&out,{0,bytes,GpuBoNew,flags}));
        return out;
    }
    GpuBoCreated import(uint32_t id)
    {
        GpuBoCreated out{};
        CHECK(!create(&out,{id,0,GpuBoSurface,0}));
        return out;
    }
    /* An IB whose first dword is tag. */
    GpuIb ib(uint32_t tag)
    {
        const GpuBoCreated b=bo();
        *reinterpret_cast<uint32_t *>(b.cpu)=tag;
        return {b.iova,16,tag&Rig::Continued?0:uint32_t(GpuIbBegins)};
    }
    GpuQueueCreated queue() {GpuQueueCreated q{};CHECK(!rig.device.createQueue(c,&q));return q;}
    GpuEventCreated event(uint64_t initial=0,GpuTimeline *shared=nullptr)
    {
        GpuEventCreated e{};
        CHECK(!rig.device.createEvent(c,shared,initial,&e));
        return e;
    }
    struct Job {
        std::vector<GpuIb> ibs;
        std::vector<GpuSurfaceUse> surfaces={};
        std::vector<GpuPoint> waits={},signals={};
    };
    IOReturn submit(uint64_t queue,const Job &job,uint64_t *value)
    {
        const GpuSubmit head={queue,uint16_t(job.ibs.size()),uint16_t(job.surfaces.size()),uint16_t(job.waits.size()),uint16_t(job.signals.size())};
        std::vector<uint8_t> bytes(sizeof head);
        std::memcpy(bytes.data(),&head,sizeof head);
        const auto add=[&](const auto &array) {
            const auto *from=reinterpret_cast<const uint8_t *>(array.data());
            bytes.insert(bytes.end(),from,from+array.size()*sizeof array[0]);
        };
        add(job.ibs);add(job.surfaces);add(job.waits);add(job.signals);
        return rig.device.submit(c,bytes.data(),bytes.size(),value);
    }
    uint64_t submit(uint64_t queue,const Job &job) {uint64_t value=0;CHECK(!submit(queue,job,&value));return value;}
    struct Binding {
        uint64_t sparse,memory;                        /* handles */
        std::vector<GpuBindRange> ranges;
        std::vector<GpuPoint> waits={},signals={};
    };
    IOReturn bind(uint64_t queue,const Binding &b,uint64_t *value)
    {
        const GpuBind head={queue,b.sparse,b.memory,uint16_t(b.waits.size()),uint16_t(b.signals.size()),uint16_t(b.ranges.size()),0};
        std::vector<uint8_t> bytes(sizeof head);
        std::memcpy(bytes.data(),&head,sizeof head);
        const auto add=[&](const auto &array) {
            const auto *from=reinterpret_cast<const uint8_t *>(array.data());
            bytes.insert(bytes.end(),from,from+array.size()*sizeof array[0]);
        };
        add(b.waits);add(b.signals);add(b.ranges);
        return rig.device.bind(c,bytes.data(),bytes.size(),value);
    }
    uint64_t bind(uint64_t queue,const Binding &b) {uint64_t value=0;CHECK(!bind(queue,b,&value));return value;}
    IOReturn wait(std::vector<GpuPoint> points,uint64_t deadline,uint32_t flags=0)
    {
        const GpuWait head={deadline,uint32_t(points.size()),flags};
        std::vector<uint8_t> bytes(sizeof head+points.size()*sizeof(GpuPoint));
        std::memcpy(bytes.data(),&head,sizeof head);
        if(!points.empty())std::memcpy(bytes.data()+sizeof head,points.data(),points.size()*sizeof(GpuPoint));
        return rig.device.wait(c,bytes.data(),bytes.size());
    }
    uint64_t slot(uint32_t n) const {return page->slots[n];}
};
#endif
