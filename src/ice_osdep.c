/* SPDX-License-Identifier: BSD-3-Clause */
/* Windows KMDF / ARM64 OS compatibility layer implementation for Intel ice shared code */

#include "shared/ice_type.h"
#include "shared/ice_hw_autogen.h"
#include "osdep_bridge.h"

u32
rd32(struct ice_hw *hw, u32 reg)
{
    PUCHAR base = (PUCHAR)hw->hw_addr;
    if (base == NULL)
        return 0xFFFFFFFFU;
    return READ_REGISTER_ULONG((PULONG)(base + reg));
}

u64
rd64(struct ice_hw *hw, u32 reg)
{
    PUCHAR base = (PUCHAR)hw->hw_addr;
    if (base == NULL)
        return 0xFFFFFFFFFFFFFFFFULL;
#if defined(_M_ARM64) || defined(_M_AMD64)
    return READ_REGISTER_ULONG64((PULONG64)(base + reg));
#else
    u64 lo = READ_REGISTER_ULONG((PULONG)(base + reg));
    u64 hi = READ_REGISTER_ULONG((PULONG)(base + reg + 4));
    return lo | (hi << 32);
#endif
}

void
wr32(struct ice_hw *hw, u32 reg, u32 val)
{
    PUCHAR base = (PUCHAR)hw->hw_addr;
    if (base == NULL)
        return;
    WRITE_REGISTER_ULONG((PULONG)(base + reg), val);
}

void
wr64(struct ice_hw *hw, u32 reg, u64 val)
{
    PUCHAR base = (PUCHAR)hw->hw_addr;
    if (base == NULL)
        return;
#if defined(_M_ARM64) || defined(_M_AMD64)
    WRITE_REGISTER_ULONG64((PULONG64)(base + reg), val);
#else
    WRITE_REGISTER_ULONG((PULONG)(base + reg), (u32)(val & 0xFFFFFFFFU));
    WRITE_REGISTER_ULONG((PULONG)(base + reg + 4), (u32)(val >> 32));
#endif
}

void
ice_usec_delay(u32 time, bool sleep)
{
    if (sleep && KeGetCurrentIrql() == PASSIVE_LEVEL && time >= 1000) {
        LARGE_INTEGER interval;
        interval.QuadPart = -((LONGLONG)time * 10LL);
        KeDelayExecutionThread(KernelMode, FALSE, &interval);
    } else {
        while (time > 50) {
            KeStallExecutionProcessor(50);
            time -= 50;
        }
        if (time > 0)
            KeStallExecutionProcessor(time);
    }
}

void
ice_msec_delay(u32 time, bool sleep)
{
    if (sleep && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        LARGE_INTEGER interval;
        interval.QuadPart = -((LONGLONG)time * 10000LL);
        KeDelayExecutionThread(KernelMode, FALSE, &interval);
    } else {
        for (u32 i = 0; i < time; i++) {
            for (int j = 0; j < 20; j++)
                KeStallExecutionProcessor(50);
        }
    }
}

void
ice_msec_pause(u32 time)
{
    ice_msec_delay(time, TRUE);
}

void
ice_msec_spin(u32 time)
{
    ice_msec_delay(time, FALSE);
}

void *
ice_alloc_dma_mem(struct ice_hw *hw, struct ice_dma_mem *mem, u64 size)
{
    WDFDMAENABLER dmaEnabler;
    WDFCOMMONBUFFER commonBuf = NULL;
    WDF_COMMON_BUFFER_CONFIG cfg;
    NTSTATUS status;
    PHYSICAL_ADDRESS la;

    if (mem == NULL || size == 0)
        return NULL;

    RtlZeroMemory(mem, sizeof(*mem));
    dmaEnabler = IceOsdepGetDmaEnabler(hw);
    if (dmaEnabler == NULL) {
        DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "[icearm64] ice_alloc_dma_mem: DmaEnabler is NULL!\n");
        return NULL;
    }

    WDF_COMMON_BUFFER_CONFIG_INIT(&cfg, FILE_256_BYTE_ALIGNMENT);
    status = WdfCommonBufferCreateWithConfig(
        dmaEnabler,
        (size_t)size,
        &cfg,
        WDF_NO_OBJECT_ATTRIBUTES,
        &commonBuf);
    if (!NT_SUCCESS(status)) {
        DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL,
            "[icearm64] WdfCommonBufferCreateWithConfig(%llu) failed: 0x%08X\n",
            size, status);
        return NULL;
    }

    mem->common_buf = commonBuf;
    mem->va = WdfCommonBufferGetAlignedVirtualAddress(commonBuf);
    la = WdfCommonBufferGetAlignedLogicalAddress(commonBuf);
    mem->pa = (u64)la.QuadPart;
    mem->size = (size_t)size;
    RtlZeroMemory(mem->va, mem->size);
    return mem->va;
}

void
ice_free_dma_mem(struct ice_hw *hw, struct ice_dma_mem *mem)
{
    UNREFERENCED_PARAMETER(hw);
    if (mem == NULL)
        return;
    if (mem->common_buf != NULL) {
        WdfObjectDelete(mem->common_buf);
        mem->common_buf = NULL;
    }
    mem->va = NULL;
    mem->pa = 0;
    mem->size = 0;
}

void
ice_debug(struct ice_hw *hw, u64 mask, const char *fmt, ...)
{
    char buf[512];
    va_list args;

    if (hw == NULL || !(mask & hw->debug_mask))
        return;

    va_start(args, fmt);
    RtlStringCbVPrintfA(buf, sizeof(buf), fmt, args);
    va_end(args);

    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL, "[icearm64:hw] %s", buf);
}

void
ice_debug_array(struct ice_hw *hw, u64 mask, u32 rowsize,
                u32 groupsize, u8 *buf, size_t len)
{
    UNREFERENCED_PARAMETER(hw);
    UNREFERENCED_PARAMETER(mask);
    UNREFERENCED_PARAMETER(rowsize);
    UNREFERENCED_PARAMETER(groupsize);
    UNREFERENCED_PARAMETER(buf);
    UNREFERENCED_PARAMETER(len);
}

void
ice_info_fwlog(struct ice_hw *hw, u32 rowsize, u32 groupsize,
               u8 *buf, size_t len)
{
    UNREFERENCED_PARAMETER(hw);
    UNREFERENCED_PARAMETER(rowsize);
    UNREFERENCED_PARAMETER(groupsize);
    UNREFERENCED_PARAMETER(buf);
    UNREFERENCED_PARAMETER(len);
}

void
ice_log_msg(struct ice_hw *hw, const char *level, const char *fmt, ...)
{
    char buf[512];
    va_list args;
    UNREFERENCED_PARAMETER(hw);

    va_start(args, fmt);
    RtlStringCbVPrintfA(buf, sizeof(buf), fmt, args);
    va_end(args);

    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL, "[icearm64:%s] %s", level, buf);
}
