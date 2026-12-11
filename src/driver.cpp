// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include "trace.h"
#include "adapter.h"
#include "device.h"
#include "power.h"
#include "txqueue.h"
#include "rxqueue.h"

EXTERN_C __declspec(code_seg("INIT")) DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_UNLOAD EvtDriverUnload;
EVT_WDF_DRIVER_DEVICE_ADD EvtDriverDeviceAdd;

_Use_decl_annotations_
__declspec(code_seg("INIT"))
NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT driverObject,
    _In_ PUNICODE_STRING registryPath)
{
    NTSTATUS status = STATUS_SUCCESS;

    ICE_LOG("DriverEntry (icearm64 E810 Safe Mode v0.8.1)");

    WDF_DRIVER_CONFIG driverConfig;
    WDF_DRIVER_CONFIG_INIT(&driverConfig, EvtDriverDeviceAdd);
    driverConfig.DriverPoolTag = ICE_POOL_TAG;
    driverConfig.EvtDriverUnload = EvtDriverUnload;

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfDriverCreate(driverObject, registryPath, WDF_NO_OBJECT_ATTRIBUTES, &driverConfig, WDF_NO_HANDLE));

Exit:
    ICE_LOG("DriverEntry -> 0x%08X", status);
    return status;
}

_Use_decl_annotations_
NTSTATUS
EvtDriverDeviceAdd(
    _In_ WDFDRIVER driver,
    _Inout_ PWDFDEVICE_INIT deviceInit)
{
    UNREFERENCED_PARAMETER(driver);

    ICE_LOG("EvtDriverDeviceAdd");

    NTSTATUS status = STATUS_SUCCESS;
    NETADAPTER_INIT* adapterInit = nullptr;
    WDFDEVICE wdfDevice = WDF_NO_HANDLE;
    NETADAPTER netAdapter = WDF_NO_HANDLE;
    PICE_ADAPTER adapter = nullptr;
    PICE_DEVICE device = nullptr;

    GOTO_IF_NOT_NT_SUCCESS(Exit, status, NetDeviceInitConfig(deviceInit));

    WDF_OBJECT_ATTRIBUTES deviceAttributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&deviceAttributes, ICE_DEVICE);

    {
        WDF_PNPPOWER_EVENT_CALLBACKS pnpPowerCallbacks;
        WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpPowerCallbacks);
        pnpPowerCallbacks.EvtDevicePrepareHardware = EvtDevicePrepareHardware;
        pnpPowerCallbacks.EvtDeviceReleaseHardware = EvtDeviceReleaseHardware;
        pnpPowerCallbacks.EvtDeviceD0Entry = EvtDeviceD0Entry;
        pnpPowerCallbacks.EvtDeviceD0ExitPreInterruptsDisabled = EvtDeviceD0ExitPreInterruptsDisabled;
        pnpPowerCallbacks.EvtDeviceD0Exit = EvtDeviceD0Exit;

        WdfDeviceInitSetPnpPowerEventCallbacks(deviceInit, &pnpPowerCallbacks);
    }

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfDeviceCreate(&deviceInit, &deviceAttributes, &wdfDevice));

    WdfDeviceSetAlignmentRequirement(wdfDevice, FILE_256_BYTE_ALIGNMENT);

    adapterInit = NetAdapterInitAllocate(wdfDevice);
    GOTO_WITH_INSUFFICIENT_RESOURCES_IF_NULL(Exit, status, adapterInit);

    NET_ADAPTER_DATAPATH_CALLBACKS datapathCallbacks;
    NET_ADAPTER_DATAPATH_CALLBACKS_INIT(
        &datapathCallbacks,
        EvtAdapterCreateTxQueue,
        EvtAdapterCreateRxQueue);
    NetAdapterInitSetDatapathCallbacks(adapterInit, &datapathCallbacks);

    WDF_OBJECT_ATTRIBUTES adapterAttributes;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&adapterAttributes, ICE_ADAPTER);

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        NetAdapterCreate(adapterInit, &adapterAttributes, &netAdapter));

    adapter = IceGetAdapterContext(netAdapter);
    device = IceGetDeviceContext(wdfDevice);
    device->Adapter = adapter;

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        IceInitializeAdapterContext(adapter, wdfDevice, netAdapter));

Exit:
    if (adapterInit != nullptr)
        NetAdapterInitFree(adapterInit);

    ICE_LOG("EvtDriverDeviceAdd -> 0x%08X", status);
    return status;
}

_Use_decl_annotations_
VOID
EvtDriverUnload(
    _In_ WDFDRIVER driver)
{
    UNREFERENCED_PARAMETER(driver);
    ICE_LOG("EvtDriverUnload");
}
