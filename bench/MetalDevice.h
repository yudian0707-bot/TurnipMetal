// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#import <Metal/Metal.h>

inline id<MTLDevice> systemDevice() { return MTLCreateSystemDefaultDevice() ?: MTLCopyAllDevices().firstObject; }
