// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include "trace.h"
#include "adapter.h"
#include "interrupt.h"
#include "link.h"

NTSTATUS
IceInterruptCreate(
    _In_ WDFDEVICE wdfDevice,
    _In_ ICE_ADAPTER* adapter,
    _In_ ULONG vectorIndex,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR rawDescriptor,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR translatedDescriptor,
    _Out_ ICE_INTERRUPT** interruptOut)
{
    NTSTATUS status = STATUS_SUCCESS;
    *interruptOut = nullptr;

    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, ICE_INTERRUPT);

    WDF_INTERRUPT_CONFIG config;
    WDF_INTERRUPT_CONFIG_INIT(&config, EvtInterruptIsr, EvtInterruptDpc);
    config.InterruptRaw = rawDescriptor;
    config.InterruptTranslated = translatedDescriptor;

    WDFINTERRUPT wdfInterrupt = WDF_NO_HANDLE;
    ICE_INTERRUPT* ctx = nullptr;
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfInterruptCreate(wdfDevice, &config, &attributes, &wdfInterrupt));

    ctx = IceGetInterruptContext(wdfInterrupt);
    ctx->Adapter = adapter;
    ctx->Handle = wdfInterrupt;
    ctx->VectorIndex = vectorIndex;
    ctx->PendingEvents = 0;
    *interruptOut = ctx;

Exit:
    return status;
}

VOID
IceEnableIntr(
    _In_ struct ice_hw* hw,
    _In_ ULONG vector)
{
    u32 dyn_ctl = GLINT_DYN_CTL_INTENA_M | GLINT_DYN_CTL_CLEARPBA_M |
                  (ICE_ITR_NONE << GLINT_DYN_CTL_ITR_INDX_S);
    wr32(hw, GLINT_DYN_CTL(vector), dyn_ctl);
}

VOID
IceDisableIntr(
    _In_ struct ice_hw* hw,
    _In_ ULONG vector)
{
    u32 dyn_ctl = (ICE_ITR_NONE << GLINT_DYN_CTL_ITR_INDX_S);
    wr32(hw, GLINT_DYN_CTL(vector), dyn_ctl);
}

VOID
IceInterruptConfigureMisc(
    _In_ ICE_ADAPTER* adapter)
{
    struct ice_hw* hw = &adapter->Hw;

    /* Clear pending OICR causes */
    (void)rd32(hw, PFINT_OICR);

    u32 oicr_ena = PFINT_OICR_ECC_ERR_M |
                   PFINT_OICR_MAL_DETECT_M |
                   PFINT_OICR_GRST_M |
                   PFINT_OICR_PCI_EXCEPTION_M |
                   PFINT_OICR_HMC_ERR_M |
                   PFINT_OICR_PE_CRITERR_M;
    wr32(hw, PFINT_OICR_ENA, oicr_ena);

    u32 vec = adapter->MiscVector;
    wr32(hw, PFINT_OICR_CTL, PFINT_OICR_CTL_CAUSE_ENA_M | (vec << PFINT_OICR_CTL_MSIX_INDX_S));
    wr32(hw, PFINT_MBX_CTL, PFINT_MBX_CTL_CAUSE_ENA_M | (vec << PFINT_MBX_CTL_MSIX_INDX_S));
    wr32(hw, PFINT_SB_CTL, PFINT_SB_CTL_CAUSE_ENA_M | (vec << PFINT_SB_CTL_MSIX_INDX_S));
    wr32(hw, PFINT_FW_CTL, PFINT_FW_CTL_CAUSE_ENA_M | (vec << PFINT_FW_CTL_MSIX_INDX_S));
    ice_flush(hw);
}

VOID
IceInterruptDisableAll(
    _In_ ICE_ADAPTER* adapter)
{
    struct ice_hw* hw = &adapter->Hw;
    if (hw->hw_addr == nullptr)
        return;

    wr32(hw, PFINT_OICR_ENA, 0);
    wr32(hw, PFINT_OICR_CTL, 0);
    wr32(hw, PFINT_MBX_CTL, 0);
    wr32(hw, PFINT_SB_CTL, 0);
    wr32(hw, PFINT_FW_CTL, 0);
    IceDisableIntr(hw, adapter->MiscVector);
    if (adapter->RxVector != adapter->MiscVector)
        IceDisableIntr(hw, adapter->RxVector);
    if (adapter->TxVector != adapter->MiscVector && adapter->TxVector != adapter->RxVector)
        IceDisableIntr(hw, adapter->TxVector);
    (void)rd32(hw, PFINT_OICR);
    ice_flush(hw);
}

VOID
IceConfigureRxqInterrupt(
    _In_ struct ice_hw* hw,
    _In_ u16 pfQ,
    _In_ u16 vector)
{
    u32 val = QINT_RQCTL_CAUSE_ENA_M |
              (ICE_RX_ITR << QINT_RQCTL_ITR_INDX_S) |
              ((u32)vector << QINT_RQCTL_MSIX_INDX_S);
    wr32(hw, QINT_RQCTL(pfQ), val);
    /* Modest 50 us coalescing (25 * 2us) */
    wr32(hw, GLINT_ITR(ICE_RX_ITR, vector), 25);
    ice_flush(hw);
}

VOID
IceConfigureTxqInterrupt(
    _In_ struct ice_hw* hw,
    _In_ u16 pfQ,
    _In_ u16 vector)
{
    u32 val = QINT_TQCTL_CAUSE_ENA_M |
              (ICE_TX_ITR << QINT_TQCTL_ITR_INDX_S) |
              ((u32)vector << QINT_TQCTL_MSIX_INDX_S);
    wr32(hw, QINT_TQCTL(pfQ), val);
    wr32(hw, GLINT_ITR(ICE_TX_ITR, vector), 25);
    ice_flush(hw);
}

VOID
IceFlushRxqInterrupt(
    _In_ struct ice_hw* hw,
    _In_ u16 pfQ,
    _In_ u16 vector)
{
    UNREFERENCED_PARAMETER(vector);
    u32 val = rd32(hw, QINT_RQCTL(pfQ));
    val &= ~QINT_RQCTL_CAUSE_ENA_M;
    wr32(hw, QINT_RQCTL(pfQ), val);
    ice_flush(hw);
}

VOID
IceFlushTxqInterrupt(
    _In_ struct ice_hw* hw,
    _In_ u16 pfQ,
    _In_ u16 vector)
{
    UNREFERENCED_PARAMETER(vector);
    u32 val = rd32(hw, QINT_TQCTL(pfQ));
    val &= ~QINT_TQCTL_CAUSE_ENA_M;
    wr32(hw, QINT_TQCTL(pfQ), val);
    ice_flush(hw);
}

_Use_decl_annotations_
BOOLEAN
EvtInterruptIsr(
    _In_ WDFINTERRUPT wdfInterrupt,
    _In_ ULONG messageId)
{
    UNREFERENCED_PARAMETER(messageId);
    ICE_INTERRUPT* intr = IceGetInterruptContext(wdfInterrupt);
    ICE_ADAPTER* adapter = intr->Adapter;
    struct ice_hw* hw = &adapter->Hw;

    if (adapter->MmioBase == nullptr || adapter->AdapterStopping || !adapter->InD0)
        return FALSE;

    LONG events = 0;

    if (intr->VectorIndex == adapter->MiscVector) {
        u32 oicr = rd32(hw, PFINT_OICR);
        if (oicr == 0xFFFFFFFFU)
            return FALSE;
        if (oicr != 0)
            InterlockedExchange(&adapter->LastOicr, (LONG)oicr);
        if (oicr != 0 || adapter->MsiInterruptCount > 0) {
            InterlockedIncrement(&adapter->IrqMiscCount);
            events |= ICE_INTR_EVENT_MISC;
        }
    }

    if (intr->VectorIndex == adapter->RxVector) {
        InterlockedIncrement(&adapter->IrqRxCount);
        if (InterlockedCompareExchange(&adapter->RxNotifyEnabled, 0, 0) != 0)
            events |= ICE_INTR_EVENT_RX;
    }

    if (intr->VectorIndex == adapter->TxVector) {
        InterlockedIncrement(&adapter->IrqTxCount);
        if (InterlockedCompareExchange(&adapter->TxNotifyEnabled, 0, 0) != 0)
            events |= ICE_INTR_EVENT_TX;
    }

    if (events != 0) {
        /* E810 auto-masks vector in GLINT_DYN_CTL on interrupt fire; DPC re-arms as needed */
        InterlockedOr(&intr->PendingEvents, events);
        WdfInterruptQueueDpcForIsr(wdfInterrupt);
        return TRUE;
    }

    /* If we have MSI-X and took an interrupt with notifications disabled, claim it cleanly */
    if (adapter->MsiInterruptCount > 0)
        return TRUE;

    return FALSE;
}

_Use_decl_annotations_
VOID
EvtInterruptDpc(
    _In_ WDFINTERRUPT wdfInterrupt,
    _In_ WDFOBJECT associatedObject)
{
    UNREFERENCED_PARAMETER(associatedObject);
    ICE_INTERRUPT* intr = IceGetInterruptContext(wdfInterrupt);
    ICE_ADAPTER* adapter = intr->Adapter;

    LONG events = InterlockedExchange(&intr->PendingEvents, 0);
    if (adapter->AdapterStopping || !adapter->InD0)
        return;

    if ((events & ICE_INTR_EVENT_RX) != 0) {
        NETPACKETQUEUE rxQ = (NETPACKETQUEUE)InterlockedCompareExchangePointer(
            (PVOID*)&adapter->RxQueue, nullptr, nullptr);
        if (rxQ != WDF_NO_HANDLE && InterlockedExchange(&adapter->RxNotifyEnabled, 0) != 0) {
            NetRxQueueNotifyMoreReceivedPacketsAvailable(rxQ);
        }
    }

    if ((events & ICE_INTR_EVENT_TX) != 0) {
        NETPACKETQUEUE txQ = (NETPACKETQUEUE)InterlockedCompareExchangePointer(
            (PVOID*)&adapter->TxQueue, nullptr, nullptr);
        if (txQ != WDF_NO_HANDLE && InterlockedExchange(&adapter->TxNotifyEnabled, 0) != 0) {
            NetTxQueueNotifyMoreCompletedPacketsAvailable(txQ);
        }
    }

    if ((events & ICE_INTR_EVENT_MISC) != 0) {
        IceLinkScheduleCheck(adapter);
        IceEnableIntr(&adapter->Hw, adapter->MiscVector);
        ice_flush(&adapter->Hw);
    }

    /* Re-arm dedicated/shared queue vectors only if their consumer still wants notifications */
    if (intr->VectorIndex == adapter->RxVector && intr->VectorIndex != adapter->MiscVector) {
        BOOLEAN wantRx = InterlockedCompareExchange(&adapter->RxNotifyEnabled, 0, 0) != 0;
        BOOLEAN wantSharedTx = (adapter->RxVector == adapter->TxVector) &&
            (InterlockedCompareExchange(&adapter->TxNotifyEnabled, 0, 0) != 0);
        if (wantRx || wantSharedTx) {
            IceEnableIntr(&adapter->Hw, adapter->RxVector);
            ice_flush(&adapter->Hw);
        }
    } else if (intr->VectorIndex == adapter->TxVector &&
               intr->VectorIndex != adapter->MiscVector &&
               intr->VectorIndex != adapter->RxVector) {
        if (InterlockedCompareExchange(&adapter->TxNotifyEnabled, 0, 0) != 0) {
            IceEnableIntr(&adapter->Hw, adapter->TxVector);
            ice_flush(&adapter->Hw);
        }
    }
}
