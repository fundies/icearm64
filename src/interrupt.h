// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include "precomp.h"
#include "adapter.h"

typedef struct ICE_INTERRUPT {
    ICE_ADAPTER* Adapter;
    WDFINTERRUPT Handle;
    ULONG VectorIndex;
    volatile LONG PendingEvents;
} ICE_INTERRUPT, *PICE_INTERRUPT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(ICE_INTERRUPT, IceGetInterruptContext);

#define ICE_INTR_EVENT_MISC   0x01
#define ICE_INTR_EVENT_RX     0x02
#define ICE_INTR_EVENT_TX     0x04

NTSTATUS IceInterruptCreate(
    _In_ WDFDEVICE wdfDevice,
    _In_ ICE_ADAPTER* adapter,
    _In_ ULONG vectorIndex,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR rawDescriptor,
    _In_ PCM_PARTIAL_RESOURCE_DESCRIPTOR translatedDescriptor,
    _Out_ ICE_INTERRUPT** interruptOut);

VOID IceInterruptConfigureMisc(_In_ ICE_ADAPTER* adapter);
VOID IceInterruptDisableAll(_In_ ICE_ADAPTER* adapter);
VOID IceEnableIntr(_In_ struct ice_hw* hw, _In_ ULONG vector);
VOID IceDisableIntr(_In_ struct ice_hw* hw, _In_ ULONG vector);
VOID IceConfigureRxqInterrupt(_In_ struct ice_hw* hw, _In_ u16 pfQ, _In_ u16 vector);
VOID IceConfigureTxqInterrupt(_In_ struct ice_hw* hw, _In_ u16 pfQ, _In_ u16 vector);
VOID IceFlushRxqInterrupt(_In_ struct ice_hw* hw, _In_ u16 pfQ, _In_ u16 vector);
VOID IceFlushTxqInterrupt(_In_ struct ice_hw* hw, _In_ u16 pfQ, _In_ u16 vector);

EVT_WDF_INTERRUPT_ISR EvtInterruptIsr;
EVT_WDF_INTERRUPT_DPC EvtInterruptDpc;
