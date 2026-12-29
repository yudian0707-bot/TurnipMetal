<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Porting

[中文](PORTING.md)

What changes depends on what is new: the device, the chip or the system. Everything else stays as it is.

## Another Snapdragon 8 Elite device

No change here. The GPU is the same, and so are the driver bundle and the hardware driver, which is in [onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) under `drivers/soc/gpu`. The device gives it its GPU firmware, its power and its interrupts.

## Another Adreno

### In the kernel

The core in `kernel/` does memory, timelines, order and fairness. It sees the GPU through [`kernel/GpuHardware.h`](../kernel/GpuHardware.h) and nothing else. A hardware driver powers the GPU up, loads its firmware, programs its SMMU, and then implements:

| | What the core asks |
| --- | --- |
| `GpuRings` | Four hardware rings: take a job, say which are done, go to another ring when its turn has come |
| `GpuWalker` | The SMMU context that walks the core's page tables: flush a range, flush everything, let nobody through |
| `GpuPower` | Keep the GPU awake while jobs run |

In this order:

1. `GpuSpace::prepare()` makes the address space and gives the address of its root table. Program the SMMU with it, then call `GpuSpace::attach()` with the `GpuWalker`. What the hardware driver needs in the GPU's memory gets its place from `reserveAt()` and `map()`;
2. fill `GpuDeviceConfig`: the rings, the space, the power, the width of physical addresses, how much memory programs may have and how much of that is kept for the render server. `GpuInfo` says what the GPU is: the chip's number, its tile memory and its compression;
3. `GpuStart()` starts the core for an IOKit service, whose `newUserClient` passes on to `GpuNewUserClient()`. An accelerator service with `MetalPluginName` = `TurnipMetal` and `MetalPluginClassName` = `TurnipMetalDevice` has Metal load the bundle;
4. `GpuDevice::setClock()` with the GPU's counter and the CPU's at one instant, now and whenever the counter started again;
5. from then on, tell the core what happens: `completed()` from the interrupt of a finished job, `retired()` soon after it on a thread, `tick()` once a second, `faulted()` with the address of a page fault;
6. for a recovery: `halt(true)`, stop the GPU, `rewind()`, start the GPU with empty rings, `halt(false)` and `retired()`. When it cannot be started again, `lose()`.

The core calls the kernel's locks, clocks and threads through [`kernel/GpuPlatform.h`](../kernel/GpuPlatform.h). With `GPU_HOST_TEST` it builds for a Linux host.

### In user space

`chipID` in [`shader_abi.h`](../shader_abi.h) is the one chip that shaders are compiled for. The kernel has to report the same number in `GpuInfo`, or the driver refuses the device. Mesa knows the differences between chips of a generation; `GENERATION` in `tools/metal_backend.py` chooses Turnip's code for the eighth.

### Whether it is right

`tests/kernel/gpu-device.cpp` states what programs may rely on, and knows no hardware. Run it on your rings: write a `GpuMachine.h` that drives your implementation of `GpuRings` with a model of the command processor, as [`tests/kernel/GpuModel.h`](../tests/kernel/GpuModel.h) describes, and compile the cases with its directory in the include path before `tests/kernel`. `tests/kernel/fake/GpuMachine.h` is the smallest example; the test `kernel` in `tests/host-tests.toml` has the commands. onepluspad-2pro-macos does this with the rings of the Adreno 830.

On the device the conformance program follows: [Testing](TESTING.en.md#on-a-device).

## Another Apple system

The user-space parts need a kernel that implements [`gpu_abi.h`](../gpu_abi.h): twelve methods on memory, timelines and jobs. `kernel/` is one, and can be used as it is. `GpuAbiVersion` is part of how a program opens the device, so a kernel and a driver of different versions do not meet.

The bundle is built for arm64e macOS: the target and the version of the system are in the three `tools/metal_*.py`. Metal.framework's private base classes change between versions of the system. `driver/MetalSPI.h` declares those the driver uses, and the test `driver-contract` finds the methods that are new, gone or different.
