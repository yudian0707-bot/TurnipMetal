// SPDX-License-Identifier: BSD-2-Clause-Patent
#import "ResidencySet.h"
#include "StagedSet.h"

namespace {

struct Identity {
    size_t operator()(id object) const { return std::hash<void *>()((__bridge void *)object); }
};

}  // namespace

@implementation AdrenoResidencySet {
    AdrenoDevice *__unsafe_unretained _device;
    StagedSet<id<MTLAllocation>, Identity> _allocations;
    NSCountedSet<AdrenoMemory *> *_surfaces;           // of the committed ones, which may share them
}

- (instancetype)initWithDevice:(AdrenoDevice *)device descriptor:(MTLResidencySetDescriptor *)descriptor {
    if (!(self = [super init])) return nil;
    _device = device;
    _surfaces = [NSCountedSet set];
    self.label = descriptor.label;
    return self;
}

- (id<MTLDevice>)device { return _device; }

- (void)addAllocation:(id<MTLAllocation>)allocation {
    @synchronized(self) { _allocations.add(allocation); }
}
- (void)addAllocations:(const id<MTLAllocation> __unsafe_unretained [])allocations count:(NSUInteger)count {
    @synchronized(self) {
        for (NSUInteger i = 0; i < count; i++) _allocations.add(allocations[i]);
    }
}
- (void)removeAllocation:(id<MTLAllocation>)allocation {
    @synchronized(self) { _allocations.remove(allocation); }
}
- (void)removeAllocations:(const id<MTLAllocation> __unsafe_unretained [])allocations count:(NSUInteger)count {
    @synchronized(self) {
        for (NSUInteger i = 0; i < count; i++) _allocations.remove(allocations[i]);
    }
}
- (void)removeAllAllocations {
    @synchronized(self) { _allocations.removeAll(); }
}
// The resource keeps the memory of its surface, so that both calls find the same.
- (nullable AdrenoMemory *)surfaceOf:(id)allocation {
    IOSurfaceRef surface = [allocation isKindOfClass:AdrenoResource.class] ? ((AdrenoResource *)allocation).iosurface : nullptr;
    return surface ? [_device memoryOfSurface:surface] : nil;
}
- (void)commit {
    @synchronized(self) {
        _allocations.commit(
            [&](id added) {
                if (AdrenoMemory *surface = [self surfaceOf:added]) [_surfaces addObject:surface];
            },
            [&](id removed) {
                if (AdrenoMemory *surface = [self surfaceOf:removed]) [_surfaces removeObject:surface];
            });
    }
}
- (BOOL)containsAllocation:(id<MTLAllocation>)allocation {
    @synchronized(self) { return _allocations.wanted().contains(allocation); }
}
- (NSArray<id<MTLAllocation>> *)allAllocations {
    @synchronized(self) {
        NSMutableArray<id<MTLAllocation>> *all = [NSMutableArray array];
        for (id<MTLAllocation> allocation : _allocations.wanted()) [all addObject:allocation];
        return all;
    }
}
- (NSArray<id<MTLAllocation>> *)allCommittedAllocations {
    @synchronized(self) {
        NSMutableArray<id<MTLAllocation>> *all = [NSMutableArray array];
        _allocations.forEachCommitted([&](id<MTLAllocation> allocation) { [all addObject:allocation]; });
        return all;
    }
}
- (NSUInteger)allocationCount {
    @synchronized(self) { return _allocations.wanted().size(); }
}
- (uint64_t)allocatedSize {
    @synchronized(self) {
        uint64_t bytes = 0;
        _allocations.forEachCommitted([&](id<MTLAllocation> allocation) { bytes += allocation.allocatedSize; });
        return bytes;
    }
}

- (void)requestResidency {}
- (void)endResidency {}

- (void)forEachSurface:(NS_NOESCAPE void (^)(AdrenoMemory *memory))visit {
    @synchronized(self) {
        for (AdrenoMemory *surface in _surfaces) visit(surface);
    }
}

@end
