<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Changelog

[中文](CHANGELOG.md)

## 1.1.0

2026-12-30

The shader compiler accepts more code, large shaders compile faster, and bfloat results are rounded in their own format.

- **Compiler**: LLVM's own atomic instructions, memory fills whose length is an argument of the function, and texture samples that end at the LOD or the bias. For a function it does not support, the system's log says which one and why.
- **Compile time**: large shaders with many branches, loops and values compile faster and in less memory. A shader with 5,000 branches went from 79 to 10 seconds in ir3 on a computer, and large shaders that run out of registers take up to 42% less memory there. By @wuyi-levard.
- **bfloat and half**: bfloat arithmetic and comparisons are no longer done as half, and the remainder of two halves is rounded only once it is exact, by @Celestite-lu; `round` keeps negative zero, by @John962-65.
- **Picture**: the compositor's frames have ten bits a colour, for smoother gradients, by @stmtc233; the display driver in the kernel has to support it. A frame is presented by the queue's thread after its command buffer is committed, and the committing thread no longer waits for it.
- **Tests**: thanks to @John962-65 for better checks of the compiler and the backend.

## 1.0.0

2026-12-28

The first version: a complete driver that runs Apple's Metal natively on Qualcomm Adreno GPUs, with the user-space driver, the shader compiler and the scheduling core for the kernel.

- **Metal 3 and Metal 4**: hardware ray tracing, mesh shaders, tile shaders, sparse resources, function pointers and the machine learning encoder; 99.87% of the shaders that come with the system compile.
- **Performance**: about 4,500 in MotionMark 1.3.1; 32 microseconds to submit a job and wait for it to finish.
- **Graphics and compute**: OpenGL, OpenCL, WebGPU, PyTorch, MLX and llama.cpp all work.
- **Porting**: every Snapdragon 8 Elite device uses the same driver bundle, and a new one only needs its firmware and glue code; see the [porting guide](docs/PORTING.en.md).
