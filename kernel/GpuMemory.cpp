/* SPDX-License-Identifier: MIT */
#include "GpuMemory.h"
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <string.h>

/* The span lists come from the shared data range, where the buffers themselves are: the private one also holds RAM disk chunks and
 * can run out. */
#ifndef GPU_HOST_TEST
#define NEW_SPANS(count) IONewDataShareable(GpuSpan,count)
#define DELETE_SPANS(spans,count) IODeleteDataShareable(spans,GpuSpan,count)
#else
#define NEW_SPANS(count) IONewData(GpuSpan,count)
#define DELETE_SPANS(spans,count) IODeleteData(spans,GpuSpan,count)
#endif

static bool sizeFits(size_t bytes,unsigned bits)
{
    return bytes && !(bytes%GpuPageSize) && bytes<=GpuMemoryMaxBytes && bits>=32 && bits<=48;
}

static bool alignUpCpu(size_t bytes,size_t cpu,size_t *out)
{
    if(!cpu || cpu<GpuPageSize || (cpu&(cpu-1)) || (cpu%GpuPageSize) || bytes>SIZE_MAX-(cpu-1))return false;
    *out=(bytes+cpu-1)&~(cpu-1);
    return true;
}

void GpuMemory::forgetSpans()
{
    if(spans_)DELETE_SPANS(spans_,span_capacity_);
    if(backing_spans_)DELETE_SPANS(backing_spans_,backing_span_capacity_);
    spans_=nullptr;span_count_=span_capacity_=0;
    backing_spans_=nullptr;backing_span_count_=backing_span_capacity_=0;
}

IOReturn GpuMemory::lookUpBacking(IOBufferMemoryDescriptor *descriptor,bool contiguous,size_t cpu)
{
    const uint64_t limit=UINT64_C(1)<<bits_;
    backing_span_capacity_=backing_bytes_/cpu;
    backing_spans_=NEW_SPANS(backing_span_capacity_);
    if(!backing_spans_) {backing_span_capacity_=0;return kIOReturnNoMemory;}
    for(size_t offset=0,bytes;offset<backing_bytes_;offset+=bytes) {
        IOByteCount run=0;
        const uint64_t physical=descriptor->getPhysicalSegment(offset,&run,kIOMemoryMapperNone);
        bytes=size_t(run<backing_bytes_-offset?run:backing_bytes_-offset)&~size_t(cpu-1);
        if(!physical || physical%cpu || !bytes || physical>limit-bytes) {forgetSpans();return kIOReturnUnsupported;}
        GpuSpan *last=backing_span_count_?&backing_spans_[backing_span_count_-1]:nullptr;
        if(last && physical==last->physical+last->bytes)last->bytes+=bytes;
        else if(last && contiguous) {forgetSpans();return kIOReturnUnsupported;}
        else backing_spans_[backing_span_count_++]={offset,physical,bytes};
    }
    span_capacity_=backing_span_count_;
    spans_=NEW_SPANS(span_capacity_);
    if(!spans_) {forgetSpans();return kIOReturnNoMemory;}
    size_t left=bytes_;
    for(size_t i=0;i<backing_span_count_ && left;++i) {
        const size_t chunk=backing_spans_[i].bytes<left?size_t(backing_spans_[i].bytes):left;
        spans_[span_count_++]={backing_spans_[i].offset,backing_spans_[i].physical,chunk};
        left-=chunk;
    }
    if(left) {forgetSpans();return kIOReturnUnsupported;}
    return kIOReturnSuccess;
}

IOReturn GpuMemory::lookUp(IOMemoryDescriptor *descriptor,bool contiguous)
{
    const uint64_t limit=UINT64_C(1)<<bits_;
    span_capacity_=bytes_/GpuPageSize;
    spans_=NEW_SPANS(span_capacity_);
    if(!spans_) {span_capacity_=0;return kIOReturnNoMemory;}
    for(size_t offset=0,bytes;offset<bytes_;offset+=bytes) {
        IOByteCount run=0;
        const uint64_t physical=descriptor->getPhysicalSegment(first_+offset,&run,kIOMemoryMapperNone);
        bytes=size_t(run<bytes_-offset?run:bytes_-offset)&~size_t(GpuPageSize-1);
        if(!physical || physical%GpuPageSize || !bytes || physical>limit-bytes) {forgetSpans();return kIOReturnUnsupported;}
        GpuSpan *last=span_count_?&spans_[span_count_-1]:nullptr;
        if(last && physical==last->physical+last->bytes)last->bytes+=bytes;
        else if(last && contiguous) {forgetSpans();return kIOReturnUnsupported;}
        else spans_[span_count_++]={offset,physical,bytes};
    }
    return kIOReturnSuccess;
}

IOReturn GpuMemory::allocate(size_t bytes,unsigned bits,bool contiguous)
{
    if(bytes_)return kIOReturnBusy;
    const size_t cpu=GpuCpuPageSize();
    size_t backing=0;
    if(!sizeFits(bytes,bits) || !GpuCpuPagesFit() || !alignUpCpu(bytes,cpu,&backing))return kIOReturnBadArgument;
    IOOptionBits options=IOOptionBits(kIODirectionInOut)|IOOptionBits(kIOMemoryMapperNone);
    if(contiguous)options|=kIOMemoryPhysicallyContiguous;
    buffer_=IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,options,backing,((UINT64_C(1)<<bits)-1)&~uint64_t(cpu-1));
    if(!buffer_)return kIOReturnNoMemory;
    bytes_=bytes;backing_bytes_=backing;bits_=bits;
    IOReturn status=buffer_->prepare();
    if(status) {release();return status;}
    wired_=true;
    mapping_=buffer_->getBytesNoCopy();
    if(!mapping_ || uintptr_t(mapping_)%cpu) {release();return kIOReturnUnsupported;}
    status=lookUpBacking(buffer_,contiguous,cpu);
    if(!status) {
        memset(mapping_,0,backing_bytes_);
        status=GpuCacheMaintain(mapping_,backing_bytes_,GpuCacheClean);
    }
    if(status)release();
    return status;
}

IOReturn GpuMemory::makeWriteCombined()
{
    if(!buffer_ || !wired_ || write_combined_)return kIOReturnNotReady;
    IOReturn status=GpuCacheMaintain(mapping_,backing_bytes_,GpuCacheCleanInvalidate);
    if(!status)status=GpuCacheSetWriteCombined(backing_spans_,backing_span_count_,true);
    if(!status)write_combined_=true;
    return status;
}

IOReturn GpuMemory::create(size_t bytes,unsigned bits,bool cached)
{
    if(bytes_)return kIOReturnBusy;
    const size_t cpu=GpuCpuPageSize();
    size_t backing=0;
    if(!sizeFits(bytes,bits) || !GpuCpuPagesFit() || !alignUpCpu(bytes,cpu,&backing))return kIOReturnBadArgument;
    const IOOptionBits options=IOOptionBits(kIODirectionInOut)|IOOptionBits(kIOMemoryMapperNone)|kIOMemoryPageable|kIOMemoryPurgeable|
        (cached?0:kIOMapWriteCombineCache);
    shared_=IOBufferMemoryDescriptor::inTaskWithOptions(nullptr,options,backing,cpu);
    if(!shared_)return kIOReturnNoMemory;
    bytes_=bytes;backing_bytes_=backing;bits_=bits;
    return kIOReturnSuccess;
}

IOReturn GpuMemory::importTask(void *task,uint64_t address,size_t bytes,unsigned bits)
{
    if(bytes_)return kIOReturnBusy;
    if(!task || !address || address%GpuPageSize || !sizeFits(bytes,bits) || address>UINT64_MAX-bytes)return kIOReturnBadArgument;
    /* Memory the owner may only read (a mapped file, constant data) cannot be wired for writing. */
    static constexpr IODirection directions[]={kIODirectionInOut,kIODirectionOut};
    IOReturn status=kIOReturnNoMemory;
    for(const IODirection direction:directions) {
        /* Persistent: the descriptor holds the memory object itself, so the owner may unmap or replace the range. */
        IOMemoryDescriptor *pages=IOMemoryDescriptor::withAddressRange(address,bytes,
            IOOptionBits(direction)|IOOptionBits(kIOMemoryMapperNone)|kIOMemoryPersistent,static_cast<task_t>(task));
        if(!pages)continue;
        status=import(pages,0,bytes,bits);
        pages->release();
        if(!status)status=wire();
        if(!status) {read_only_=read_only_ || direction==kIODirectionOut;return kIOReturnSuccess;}
        release();
    }
    return status;
}

IOReturn GpuMemory::import(IOMemoryDescriptor *descriptor,size_t offset,size_t bytes,unsigned bits)
{
    if(bytes_)return kIOReturnBusy;
    if(!descriptor || offset%GpuPageSize || !sizeFits(bytes,bits) || offset>descriptor->getLength() ||
        bytes>descriptor->getLength()-offset)return kIOReturnBadArgument;
    descriptor->retain();
    shared_=descriptor;first_=offset;bytes_=bytes;bits_=bits;
    return kIOReturnSuccess;
}

IOReturn GpuMemory::wire()
{
    if(!shared_ || wired_)return kIOReturnNotReady;
    /* Direction None is the descriptor's own. Memory another holder prepared for reading only refuses a prepare that may write. */
    IOReturn status=read_only_?kIOReturnNotWritable:shared_->prepare(kIODirectionNone);
    if(status && shared_->prepare(kIODirectionOut)==kIOReturnSuccess) {read_only_=true;status=kIOReturnSuccess;}
    if(status)return status;
    status=lookUp(shared_,false);
    if(status) {shared_->complete(kIODirectionNone);return status;}
    wired_=true;
    return kIOReturnSuccess;
}

void GpuMemory::unwire()
{
    if(!wired_)return;
    wired_=false;
    forgetSpans();
    if(shared_)shared_->complete(kIODirectionNone);
    else buffer_->complete(kIODirectionNone);
}

GpuPurge GpuMemory::purge(GpuPurge state)
{
    IOOptionBits before=kIOMemoryPurgeableNonVolatile;
    shared_->setPurgeable(state==GpuPurge::Keep?kIOMemoryPurgeableNonVolatile:state==GpuPurge::Volatile?kIOMemoryPurgeableVolatile:
        kIOMemoryPurgeableEmpty,&before);
    return before==kIOMemoryPurgeableEmpty?GpuPurge::Empty:before==kIOMemoryPurgeableVolatile?GpuPurge::Volatile:GpuPurge::Keep;
}

void GpuMemory::settlePurge()
{
    IOOptionBits state=0;
    if(shared_->setPurgeable(kIOMemoryPurgeableKeepCurrent,&state)==kIOReturnSuccess && state==kIOMemoryPurgeableEmpty)
        shared_->setPurgeable(kIOMemoryPurgeableEmpty,&state);
}

void GpuMemory::release()
{
    if(write_combined_)GpuCacheSetWriteCombined(backing_spans_,backing_span_count_,false);
    unwire();
    if(buffer_)buffer_->release();
    if(shared_)shared_->release();
    buffer_=nullptr;shared_=nullptr;mapping_=nullptr;
    bytes_=backing_bytes_=first_=0;bits_=0;read_only_=write_combined_=false;
}
