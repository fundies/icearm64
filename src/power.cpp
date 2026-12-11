// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include "trace.h"
#include "adapter.h"
#include "power.h"
#include "interrupt.h"
#include "link.h"

_Use_decl_annotations_
NTSTATUS
EvtDeviceD0Entry(
    _In_ WDFDEVICE device,
    _In_ WDF_POWER_DEVICE_STATE previousState)
{
    UNREFERENCED_PARAMETER(previousState);
    ICE_ADAPTER* adapter = IceGetDeviceContext(device)->Adapter;

    ICE_LOG("EvtDeviceD0Entry (prev=%d)", previousState);
    adapter->AdapterStopping = FALSE;
    adapter->InD0 = TRUE;

    IceInterruptConfigureMisc(adapter);
    IceEnableIntr(&adapter->Hw, adapter->MiscVector);
    if (adapter->RxVector != adapter->MiscVector)
        IceEnableIntr(&adapter->Hw, adapter->RxVector);
    if (adapter->TxVector != adapter->MiscVector && adapter->TxVector != adapter->RxVector)
        IceEnableIntr(&adapter->Hw, adapter->TxVector);
    ice_flush(&adapter->Hw);

    IceLinkStart(adapter);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
EvtDeviceD0ExitPreInterruptsDisabled(
    _In_ WDFDEVICE device,
    _In_ WDF_POWER_DEVICE_STATE targetState)
{
    UNREFERENCED_PARAMETER(targetState);
    ICE_ADAPTER* adapter = IceGetDeviceContext(device)->Adapter;

    ICE_LOG("EvtDeviceD0ExitPreInterruptsDisabled (target=%d)", targetState);
    adapter->AdapterStopping = TRUE;
    adapter->InD0 = FALSE;

    /* Silence all E810 hardware interrupts BEFORE WDF disconnects OS interrupts */
    IceInterruptDisableAll(adapter);
    return STATUS_SUCCESS;
}

_Use_decl_annotations_
NTSTATUS
EvtDeviceD0Exit(
    _In_ WDFDEVICE device,
    _In_ WDF_POWER_DEVICE_STATE targetState)
{
    ICE_ADAPTER* adapter = IceGetDeviceContext(device)->Adapter;

    ICE_LOG("EvtDeviceD0Exit (target=%d)", targetState);
    adapter->AdapterStopping = TRUE;
    adapter->InD0 = FALSE;

    /* Flush any in-flight interrupt DPCs and synchronously stop LinkTimer + LinkWorkItem
       BEFORE PCIe transitions to D3hot (prevents ARM64 D3 BAR0 read -> 0x101 CLOCK_WATCHDOG_TIMEOUT) */
    KeFlushQueuedDpcs();
    IceLinkStop(adapter, TRUE);

    /* On S5 shutdown or final PnP stop (D3Final), shut down VSI and AdminQ/ControlQs WHILE still in D0 */
    if (targetState == WdfPowerDeviceD3Final) {
        IceShutdownHardwareInD0(adapter);
    }

    return STATUS_SUCCESS;
}
