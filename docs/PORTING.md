<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# 移植

[English](PORTING.en.md)

要改什么，取决于换的是设备、芯片还是系统；其余部分保持不变。

## 另一台骁龙 8 至尊版设备

这个仓库不用改。GPU 相同，驱动包和硬件驱动也就相同；硬件驱动在 [onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) 的 `drivers/soc/gpu`，设备提供 GPU 固件、供电和中断。

## 另一颗 Adreno

### 内核部分

`kernel/` 里的核心管理内存、时间线、先后和公平，只通过 [`kernel/GpuHardware.h`](../kernel/GpuHardware.h) 看 GPU。硬件驱动负责上电、加载固件、配置 SMMU，再实现：

| | 核心要求什么 |
| --- | --- |
| `GpuRings` | 四个硬件命令环：接收任务，报告哪些已完成，轮到另一个环时切换过去 |
| `GpuWalker` | 按核心的页表走查的 SMMU 上下文：清除一段地址、全部清除、禁止一切访问 |
| `GpuPower` | 有任务时让 GPU 保持唤醒 |

顺序如下：

1. `GpuSpace::prepare()` 建立地址空间，给出根页表的地址。用它配置 SMMU，再把 `GpuWalker` 交给 `GpuSpace::attach()`。硬件驱动自己要用的 GPU 内存由 `reserveAt()` 和 `map()` 安排；
2. 填写 `GpuDeviceConfig`：命令环、地址空间、供电、物理地址的位数、程序最多能用多少内存，以及其中给渲染服务保留多少。`GpuInfo` 说明这是什么 GPU：芯片编号、片上内存和压缩格式；
3. `GpuStart()` 为一个 IOKit 服务启动核心，这个服务的 `newUserClient` 转给 `GpuNewUserClient()`。加速器服务带上 `MetalPluginName` = `TurnipMetal` 和 `MetalPluginClassName` = `TurnipMetalDevice`，Metal 就会加载驱动包；
4. 把 GPU 和 CPU 的计数器在同一时刻的值交给 `GpuDevice::setClock()`；GPU 的计数器每次重新开始都要再交一次；
5. 此后把发生的事告诉核心：任务完成的中断里调用 `completed()`，随后在线程里调用 `retired()`，每秒调用一次 `tick()`，页错误时把地址交给 `faulted()`；
6. 恢复时依次是：`halt(true)`、停下 GPU、`rewind()`、让 GPU 带着空的命令环启动、`halt(false)` 和 `retired()`。无法再启动时调用 `lose()`。

核心通过 [`kernel/GpuPlatform.h`](../kernel/GpuPlatform.h) 使用内核的锁、时钟和线程；定义 `GPU_HOST_TEST` 后可以在 Linux 主机上编译。

### 用户态部分

[`shader_abi.h`](../shader_abi.h) 里的 `chipID` 是着色器唯一面向的芯片。内核在 `GpuInfo` 里报告的编号必须与它相同，否则驱动拒绝这个设备。同一代芯片之间的差别由 Mesa 处理；`tools/metal_backend.py` 的 `GENERATION` 选用 Turnip 里第八代的代码。

### 怎样知道做对了

`tests/kernel/gpu-device.cpp` 写的是程序可以依赖的行为，不涉及任何硬件。让它在你的命令环上再跑一遍：按 [`tests/kernel/GpuModel.h`](../tests/kernel/GpuModel.h) 的说明写一个 `GpuMachine.h`，用命令处理器的模型驱动你的 `GpuRings` 实现；编译时把它所在的目录放在头文件搜索路径里 `tests/kernel` 的前面。最小的例子是 `tests/kernel/fake/GpuMachine.h`，命令见 `tests/host-tests.toml` 的 `kernel`。onepluspad-2pro-macos 就是这样用 Adreno 830 的命令环再跑一遍的。

然后在设备上运行一致性程序，见[测试](TESTING.md#在设备上)。

## 另一个 Apple 系统

用户态部分需要一个实现 [`gpu_abi.h`](../gpu_abi.h) 的内核：十二个方法，涉及内存、时间线和任务。`kernel/` 就是一份实现，可以直接使用。程序打开设备时会带上 `GpuAbiVersion`，版本不同的内核和驱动不会混用。

驱动包面向 arm64e macOS，目标和系统版本写在三个 `tools/metal_*.py` 里。Metal.framework 的私有基类随系统版本变化：`driver/MetalSPI.h` 声明了驱动用到的部分，测试 `driver-contract` 会找出新增、消失或改变的方法。
