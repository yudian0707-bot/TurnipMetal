/* SPDX-License-Identifier: MIT */
#include "GpuMemory.h"
#include <kern/cpu_data.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <vm/vm_map.h>
extern "C" boolean_t pmap_valid_address(uint64_t physical);
extern "C" void pmap_set_cache_attributes(ppnum_t pn,unsigned int cacheattr);

size_t GpuCpuPageSize() {return PAGE_SIZE;}

bool GpuCpuPagesFit()
{
    uint64_t tcr;
    __asm__ volatile("mrs %0, tcr_el1" : "=r"(tcr));
    const unsigned tg0=(tcr>>14)&3u,tg1=(tcr>>30)&3u;
    const bool fit4k=(PAGE_SIZE==4096 && tg0==0u && tg1==2u);
    const bool fit16k=(PAGE_SIZE==16384 && tg0==2u && tg1==1u);
    return (fit4k || fit16k) && vm_map_page_size(kernel_map)==int(PAGE_SIZE);
}

IOReturn GpuCacheMaintain(void *mapping,size_t bytes,GpuCacheOperation op)
{
    const uintptr_t end=uintptr_t(mapping)+bytes;
    if(!mapping || !bytes || (uintptr_t(mapping)|bytes)%GpuPageSize)return kIOReturnBadArgument;
    /* 64 pages at a time with the CPU pinned: the closing barrier completes the operations of the core that issued them, and preemption
     * stays off for a bounded time. */
    for(uintptr_t at=uintptr_t(mapping);at<end;) {
        disable_preemption();
        uint64_t ctr;
        __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
        const size_t line=size_t(4)<<((ctr>>16)&15);
        const uintptr_t stop=end-at>64*GpuPageSize?at+64*GpuPageSize:end;
        __asm__ volatile("dsb sy" ::: "memory");
        for(;at<stop;at+=line) {
            if(op==GpuCacheClean)__asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
            else if(op==GpuCacheCleanInvalidate)__asm__ volatile("dc civac, %0" :: "r"(at) : "memory");
            else __asm__ volatile("dc ivac, %0" :: "r"(at) : "memory");
        }
        __asm__ volatile("dsb sy" ::: "memory");
        enable_preemption();
    }
    return kIOReturnSuccess;
}

IOReturn GpuCacheSetWriteCombined(const GpuSpan *spans,size_t count,bool write_combined)
{
    const size_t cpu=PAGE_SIZE;
    /* All of them first: a physically contiguous run can cross a hole in DRAM. */
    for(size_t i=0;i<count;++i) {
        if(!spans[i].bytes || ((spans[i].physical|spans[i].bytes)%cpu))return kIOReturnBadArgument;
        for(uint64_t at=0;at<spans[i].bytes;at+=cpu)if(!pmap_valid_address(spans[i].physical+at))return kIOReturnBadArgument;
    }
    for(size_t i=0;i<count;++i)
        for(uint64_t at=0;at<spans[i].bytes;at+=cpu)
            pmap_set_cache_attributes(ppnum_t((spans[i].physical+at)/cpu),write_combined?VM_WIMG_WCOMB:VM_WIMG_USE_DEFAULT);
    return kIOReturnSuccess;
}
