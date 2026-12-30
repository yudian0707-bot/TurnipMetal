/* SPDX-License-Identifier: MIT */
/* Verified Adreno 740 (SM8550, chip id 0x43050a01) register offsets, PM4 opcodes, and preemption constants.
 * Sources: Mesa 410402205e src/freedreno/registers/adreno/a6xx.xml, Linux drivers/gpu/drm/msm/adreno/adreno_gpu.h,
 * and UniXNU Adreno740 NativeAdrenoPreempt.cpp / NativeAdrenoRing.cpp. */
#ifndef A740_REGS_H
#define A740_REGS_H
#include <stddef.h>
#include <stdint.h>

enum : uint32_t {
    A740_CHIP_ID = 0x43050a01u,

    /* Ring and preemption record geometry (Linux a6xx_preempt.c / NativeAdrenoPreempt.h). */
    A740_RING_BYTES = 32768u,
    A740_RING_BLOCK_BYTES = 32u,
    A740_PREEMPT_RECORD_BYTES = 4192u * 1024u,
    A740_PREEMPT_RECORD_MAGIC = 0xAE399D6Eu,
    A740_PREEMPT_SMMU_INFO_MAGIC = 0x241350D5u,
    A740_PREEMPT_SMMU_INFO_ASID = 0xDECAFBADu,
    A740_POSTAMBLE_WORDS = 9u,

    /* struct msm_rbmemptrs byte offsets. */
    A740_MEMPTRS_RPTR = 0u,
    A740_MEMPTRS_FENCE = 4u,
    A740_MEMPTRS_BV_RPTR = 8u,
    A740_MEMPTRS_BV_FENCE = 12u,

    /* GPU register dword offsets (a6xx.xml). */
    A740_RBBM_STATUS = 0x0210u,
    A740_RBBM_PERFCTR_SRAM_INIT_CMD = 0x050eu,
    A740_RBBM_PERFCTR_SRAM_INIT_STATUS = 0x050fu,
    A740_CP_RB_BASE = 0x0800u,
    A740_CP_RB_CNTL = 0x0802u,
    A740_CP_RB_RPTR_ADDR = 0x0804u,
    A740_CP_RB_RPTR = 0x0806u,
    A740_CP_RB_WPTR = 0x0807u,
    A740_CP_RB_RPTR_ADDR_BV = 0x0a98u,
    A740_CP_SCRATCH_REG2 = 0x0885u,
    A740_CP_CONTEXT_SWITCH_CNTL = 0x08a0u,
    A740_CP_CONTEXT_SWITCH_SMMU_INFO = 0x08a1u,
    A740_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR = 0x08a3u,
    A740_CP_ALWAYS_ON_COUNTER = 0x0980u,
    A740_RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE = 0x8e50u,

    /* GMU register dword offset and AHB fence status bits (a6xx_gmu.xml). */
    A740_GMU_PWR_COL_PREEMPT_KEEPALIVE = 0x1f8c4u,
    A740_AHB_FENCE_STATUS_WRITEDROPPED0 = 1u << 0,
    A740_AHB_FENCE_STATUS_WRITEDROPPED1 = 1u << 1,

    /* CP_CONTEXT_SWITCH_CNTL fields. */
    A740_CP_CONTEXT_SWITCH_CNTL_STOP = 1u << 0,
    A740_CP_CONTEXT_SWITCH_CNTL_LEVEL1 = 1u << 6,
    A740_CP_CONTEXT_SWITCH_CNTL_USES_GMEM = 1u << 8,
    A740_CP_CONTEXT_SWITCH_CNTL_SKIP_SAVE_RESTORE = 1u << 9,
    A740_CP_CONTEXT_SWITCH_CNTL_VALUE = 0x00000341u,

    /* PM4 type-7 opcodes (adreno_pm4.xml). */
    A740_PM4_CP_NOP = 0x10u,
    A740_PM4_CP_WAIT_TIMESTAMP = 0x14u,
    A740_PM4_CP_THREAD_CONTROL = 0x17u,
    A740_PM4_CP_RESET_CONTEXT_STATE = 0x1fu,
    A740_PM4_CP_WAIT_FOR_IDLE = 0x26u,
    A740_PM4_CP_WAIT_REG_MEM = 0x3cu,
    A740_PM4_CP_REG_TO_MEM = 0x3eu,
    A740_PM4_CP_INDIRECT_BUFFER = 0x3fu,
    A740_PM4_CP_EVENT_WRITE7 = 0x46u,
    A740_PM4_CP_SET_AMBLE = 0x55u,
    A740_PM4_CP_SET_PSEUDO_REG = 0x56u,
    A740_PM4_CP_SET_PROTECTED_MODE = 0x5fu,
    A740_PM4_CP_SET_MARKER = 0x65u,
    A740_PM4_CP_CONTEXT_SWITCH_YIELD = 0x6bu,

    /* CP_THREAD_CONTROL payload bits. */
    A740_CP_THREAD_BR = 1u,
    A740_CP_THREAD_BV = 2u,
    A740_CP_THREAD_BOTH = 3u,
    A740_CP_THREAD_SYNC = 1u << 31,

    /* CP_RESET_CONTEXT_STATE payload: CLEAR_ON_CHIP_TS | CLEAR_RESOURCE_TABLE | CLEAR_BV_BR_COUNTER | RESET_GLOBAL_LOCAL_TS. */
    A740_CP_RESET_ALL = 0xfu,

    /* CP_SET_MARKER payload values. */
    A740_CP_SET_MARKER_DIRECT_RENDER = 1u,
    A740_CP_SET_MARKER_IB1LIST_START = 0xdu,
    A740_CP_SET_MARKER_IB1LIST_END = 0xeu,
    A740_CP_SET_MARKER_IFPC_ENABLE = 0x100u,
    A740_CP_SET_MARKER_IFPC_DISABLE = 0x101u,

    /* CP_SET_PSEUDO_REG identifiers. */
    A740_PSEUDO_REG_SMMU_INFO = 0u,
    A740_PSEUDO_REG_NON_SECURE_SAVE_ADDR = 1u,
    A740_PSEUDO_REG_NON_PRIV_SAVE_ADDR = 3u,
    A740_PSEUDO_REG_COUNTER = 4u,

    /* CP_EVENT_WRITE7 events and flags. */
    A740_EVENT_CCU_INVALIDATE_DEPTH = 0x18u,
    A740_EVENT_CCU_INVALIDATE_COLOR = 0x19u,
    A740_EVENT_LRZ_CACHE_FLUSH = 0x26u,
    A740_EVENT_CACHE_CLEAN = 0x31u,
    A740_EVENT_CACHE_FLUSH7 = 0x32u,
    A740_EVENT_CACHE_INVALIDATE7 = 0x33u,
    A740_CP_EVENT_WRITE7_WRITE_ENABLED = 1u << 27,
    A740_CP_EVENT_WRITE7_IRQ = 1u << 31,

    /* CP_WAIT_REG_MEM comparison function. */
    A740_CP_WAIT_REG_MEM_WRITE_EQ = 3u,

    /* CP_SET_AMBLE mode field for KMD postamble (3 << 20). */
    A740_CP_SET_AMBLE_MODE_KMD = 3u << 20
};

static inline constexpr uint32_t a740CpSetAmbleKmd(uint32_t words)
{
    return (words & 0xfffffu) | A740_CP_SET_AMBLE_MODE_KMD;
}

static inline constexpr uint32_t a740Log2Pow2(uint64_t value)
{
    uint32_t result = 0;
    while (value > 1u) {
        value >>= 1;
        ++result;
    }
    return result;
}

/* CP_RB_CNTL: BUFSZ = log2(ring_bytes / 8), BLKSZ = log2(block_bytes / 8). */
static inline constexpr uint32_t a740RbCntl(size_t ring_bytes)
{
    return (a740Log2Pow2(ring_bytes / 8u) & 0x3fu) | ((a740Log2Pow2(A740_RING_BLOCK_BYTES / 8u) & 0x3fu) << 8);
}

static inline constexpr uint32_t a740Pm4Parity(uint32_t val)
{
    return (0x9669u >> (0xfu & (val ^ (val >> 4) ^ (val >> 8) ^ (val >> 12) ^
                                (val >> 16) ^ (val >> 20) ^ (val >> 24) ^ (val >> 28)))) & 1u;
}

static inline constexpr uint32_t a740Pm4Type4(uint32_t reg, uint32_t count)
{
    return (4u << 28) | (count & 0x7fu) | (a740Pm4Parity(count) << 7) |
           ((reg & 0x3ffffu) << 8) | (a740Pm4Parity(reg) << 27);
}

static inline constexpr uint32_t a740Pm4Type7(uint32_t opcode, uint32_t count)
{
    return (7u << 28) | (count & 0x3fffu) | (a740Pm4Parity(count) << 15) |
           ((opcode & 0x7fu) << 16) | (a740Pm4Parity(opcode) << 23);
}

static inline bool a740PackType4(uint32_t reg, uint32_t count, uint32_t *out)
{
    if (!out || reg > 0x3ffffu || count > 0x7fu) return false;
    *out = a740Pm4Type4(reg, count);
    return true;
}

static inline bool a740PackType7(uint32_t opcode, uint32_t count, uint32_t *out)
{
    if (!out || opcode > 0x7fu || count > 0x3fffu) return false;
    *out = a740Pm4Type7(opcode, count);
    return true;
}

#ifdef __cplusplus
static_assert(a740Pm4Type7(0x10u, 1u) == 0x70100001u, "TYPE7 NOP(1) parity");
static_assert(a740Pm4Type4(0u, 1u) == 0x48000001u, "TYPE4 reg=0 cnt=1 parity");
static_assert(a740Pm4Type7(0x26u, 0u) == 0x70268000u, "TYPE7 WFI(0) parity");
static_assert(a740RbCntl(A740_RING_BYTES) == 0x0000020Cu, "CP_RB_CNTL 0x20C for 32 KiB");
static_assert(A740_CP_CONTEXT_SWITCH_CNTL_VALUE ==
              (A740_CP_CONTEXT_SWITCH_CNTL_STOP | A740_CP_CONTEXT_SWITCH_CNTL_LEVEL1 |
               A740_CP_CONTEXT_SWITCH_CNTL_USES_GMEM | A740_CP_CONTEXT_SWITCH_CNTL_SKIP_SAVE_RESTORE),
              "CP_CONTEXT_SWITCH_CNTL trigger value");
#endif
#endif
