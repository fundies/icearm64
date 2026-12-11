// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include <initguid.h>
#include <wdmguid.h>
#include "trace.h"
#include "osdep_bridge.h"
#include "adapter.h"
#include "device.h"
#include "interrupt.h"
#include "link.h"

extern "C" WDFDMAENABLER
IceOsdepGetDmaEnabler(struct ice_hw *hw)
{
    if (hw == nullptr || hw->back == nullptr)
        return nullptr;
    return static_cast<ICE_ADAPTER*>(hw->back)->DmaEnabler;
}

static NTSTATUS
IceGetResources(
    _In_ ICE_ADAPTER* adapter,
    _In_ WDFCMRESLIST resourcesRaw,
    _In_ WDFCMRESLIST resourcesTranslated)
{
    NTSTATUS status = STATUS_SUCCESS;
    ULONG memCount = 0;
    ULONG intCount = 0;
    ULONG rawCount = WdfCmResourceListGetCount(resourcesRaw);

    ICE_LOG("IceGetResources: count=%lu", rawCount);

    for (ULONG i = 0; i < rawCount; i++) {
        PCM_PARTIAL_RESOURCE_DESCRIPTOR raw = WdfCmResourceListGetDescriptor(resourcesRaw, i);
        PCM_PARTIAL_RESOURCE_DESCRIPTOR trans = WdfCmResourceListGetDescriptor(resourcesTranslated, i);

        if (raw->Type == CmResourceTypeMemory) {
            ICE_LOG("  BAR%lu: phys=0x%llX len=0x%lX", memCount,
                (unsigned long long)trans->u.Memory.Start.QuadPart,
                trans->u.Memory.Length);
            if (memCount == 0) {
                adapter->MmioBase = MmMapIoSpaceEx(
                    trans->u.Memory.Start,
                    trans->u.Memory.Length,
                    PAGE_READWRITE | PAGE_NOCACHE);
                adapter->MmioSize = trans->u.Memory.Length;
            }
            memCount++;
        } else if (raw->Type == CmResourceTypeInterrupt) {
            if (intCount < ICE_MAX_INTERRUPTS) {
                GOTO_IF_NOT_NT_SUCCESS(Exit, status,
                    IceInterruptCreate(adapter->WdfDevice, adapter, intCount, raw, trans,
                        &adapter->Interrupts[intCount]));
                if (trans->Flags & CM_RESOURCE_INTERRUPT_MESSAGE)
                    adapter->MsiInterruptCount++;
                intCount++;
            }
        }
    }

    adapter->InterruptCount = intCount;
    adapter->MiscVector = 0;
    if (adapter->MsiInterruptCount >= 3) {
        adapter->RxVector = 1;
        adapter->TxVector = 2;
    } else if (adapter->MsiInterruptCount >= 2) {
        adapter->RxVector = 1;
        adapter->TxVector = 1;
    } else {
        adapter->RxVector = 0;
        adapter->TxVector = 0;
    }

    ICE_LOG("Mapped BAR0=%p (size=0x%IX), interrupts=%lu (msi=%lu, miscVec=%lu, rxVec=%lu, txVec=%lu)",
        adapter->MmioBase, adapter->MmioSize,
        adapter->InterruptCount, adapter->MsiInterruptCount,
        adapter->MiscVector, adapter->RxVector, adapter->TxVector);

    if (adapter->MmioBase == nullptr || adapter->InterruptCount == 0) {
        status = STATUS_RESOURCE_TYPE_NOT_FOUND;
        goto Exit;
    }

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfFdoQueryForInterface(
            adapter->WdfDevice,
            &GUID_BUS_INTERFACE_STANDARD,
            (PINTERFACE)&adapter->PciConfig,
            sizeof(BUS_INTERFACE_STANDARD),
            1,
            nullptr));

Exit:
    return status;
}

static NTSTATUS
IceRegisterDma(
    _In_ ICE_ADAPTER* adapter)
{
    WDF_DMA_ENABLER_CONFIG dmaConfig;
    WDF_DMA_ENABLER_CONFIG_INIT(&dmaConfig, WdfDmaProfileScatterGather64, 16384);
    dmaConfig.Flags |= WDF_DMA_ENABLER_CONFIG_REQUIRE_SINGLE_TRANSFER;
    dmaConfig.WdmDmaVersionOverride = 3;

    NTSTATUS status = WdfDmaEnablerCreate(
        adapter->WdfDevice,
        &dmaConfig,
        WDF_NO_OBJECT_ATTRIBUTES,
        &adapter->DmaEnabler);
    if (!NT_SUCCESS(status))
        ICE_ERR("WdfDmaEnablerCreate failed: 0x%08X", status);
    return status;
}

static VOID
IceSetCtrlqLen(struct ice_hw* hw)
{
    hw->adminq.num_rq_entries = 64;
    hw->adminq.num_sq_entries = 64;
    hw->adminq.rq_buf_size = ICE_AQ_MAX_BUF_LEN;
    hw->adminq.sq_buf_size = ICE_AQ_MAX_BUF_LEN;

    hw->mailboxq.num_rq_entries = 64;
    hw->mailboxq.num_sq_entries = 64;
    hw->mailboxq.rq_buf_size = ICE_AQ_MAX_BUF_LEN;
    hw->mailboxq.sq_buf_size = ICE_AQ_MAX_BUF_LEN;

    hw->sbq.num_rq_entries = 32;
    hw->sbq.num_sq_entries = 32;
    hw->sbq.rq_buf_size = 1024;
    hw->sbq.sq_buf_size = 1024;
}

static VOID
IceSendDriverVersion(struct ice_hw* hw)
{
    struct ice_driver_ver dv;
    RtlZeroMemory(&dv, sizeof(dv));
    dv.major_ver = 0;
    dv.minor_ver = 1;
    dv.build_ver = 0;
    dv.subbuild_ver = 0;
    RtlCopyMemory(dv.driver_string, "icearm64-safemode", 17);

    int rc = ice_aq_send_driver_ver(hw, &dv, nullptr);
    if (rc != 0)
        ICE_ERR("ice_aq_send_driver_ver failed: %d (aq=%d)", rc, hw->adminq.sq_last_status);
}

VOID
IceShutdownHardwareInD0(
    _In_ ICE_ADAPTER* adapter)
{
    if (adapter->VsiCreated)
        IceDeinitPfVsi(adapter);

    if (adapter->HwInitialized) {
        ice_deinit_hw(&adapter->Hw);
        adapter->HwInitialized = FALSE;
    }

    /* Hard barrier so any stray rd32/wr32 after D0Exit becomes an immediate no-op */
    adapter->Hw.hw_addr = nullptr;
}

static VOID
IceReleaseHardware(
    _In_ ICE_ADAPTER* adapter)
{
    adapter->AdapterStopping = TRUE;
    adapter->InD0 = FALSE;
    KeFlushQueuedDpcs();
    IceLinkStop(adapter, TRUE);

    IceShutdownHardwareInD0(adapter);

    if (adapter->NetConfiguration != WDF_NO_HANDLE) {
        NetConfigurationClose(adapter->NetConfiguration);
        adapter->NetConfiguration = WDF_NO_HANDLE;
    }

    if (adapter->MmioBase != nullptr) {
        MmUnmapIoSpace(adapter->MmioBase, adapter->MmioSize);
        adapter->MmioBase = nullptr;
        adapter->MmioSize = 0;
    }
}

_Use_decl_annotations_
NTSTATUS
EvtDevicePrepareHardware(
    _In_ WDFDEVICE device,
    _In_ WDFCMRESLIST resourcesRaw,
    _In_ WDFCMRESLIST resourcesTranslated)
{
    ICE_ADAPTER* adapter = IceGetDeviceContext(device)->Adapter;
    struct ice_hw* hw = &adapter->Hw;
    NTSTATUS status = STATUS_SUCCESS;
    NTSTATUS addrStatus = STATUS_UNSUCCESSFUL;
    ULONG addrProp = 0;
    ULONG retLen = 0;
    int rc = 0;

    ICE_LOG("EvtDevicePrepareHardware");

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        NetAdapterOpenConfiguration(adapter->NetAdapter, WDF_NO_OBJECT_ATTRIBUTES, &adapter->NetConfiguration));

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        IceGetResources(adapter, resourcesRaw, resourcesTranslated));

    /* Create DMA enabler BEFORE ice_init_hw so AdminQ allocations use SMMU-safe common buffers */
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        IceRegisterDma(adapter));

    RtlZeroMemory(hw, sizeof(*hw));
    hw->back = adapter;
    hw->hw_addr = static_cast<u8*>(adapter->MmioBase);
    hw->debug_mask = ICE_DBG_INIT | ICE_DBG_LINK | ICE_DBG_AQ_MSG;

    DECLSPEC_ALIGN(MEMORY_ALLOCATION_ALIGNMENT) PCI_COMMON_CONFIG pciCfg;
    RtlZeroMemory(&pciCfg, sizeof(pciCfg));
    adapter->PciConfig.GetBusData(
        adapter->PciConfig.Context,
        PCI_WHICHSPACE_CONFIG,
        &pciCfg,
        FIELD_OFFSET(PCI_COMMON_CONFIG, VendorID),
        sizeof(PCI_COMMON_CONFIG));

    hw->vendor_id = pciCfg.VendorID;
    hw->device_id = pciCfg.DeviceID;
    hw->revision_id = pciCfg.RevisionID;
    hw->subsystem_vendor_id = pciCfg.u.type0.SubVendorID;
    hw->subsystem_device_id = pciCfg.u.type0.SubSystemID;

    /* Query PCI device/function number for PF identification */
    if (NT_SUCCESS(WdfDeviceQueryProperty(
            device, DevicePropertyAddress, sizeof(addrProp), &addrProp, &retLen))) {
        hw->bus.device = (u16)((addrProp >> 16) & 0xFFFF);
        hw->bus.func = (u16)(addrProp & 0xFFFF);
    }

    ICE_LOG("PCI VID=0x%04X DID=0x%04X SUBVID=0x%04X SUBDID=0x%04X REV=0x%02X DEV=%u FUNC=%u",
        hw->vendor_id, hw->device_id, hw->subsystem_vendor_id, hw->subsystem_device_id,
        hw->revision_id, hw->bus.device, hw->bus.func);

    IceSetCtrlqLen(hw);

    rc = ice_init_hw(hw);
    if (rc != 0) {
        ICE_ERR("ice_init_hw failed: rc=%d aq_err=%d", rc, hw->adminq.sq_last_status);
        status = STATUS_ADAPTER_HARDWARE_ERROR;
        goto Exit;
    }
    adapter->HwInitialized = TRUE;

    ICE_LOG("ice_init_hw OK: pf_id=%u lport=%u mac_type=%d fw=%u.%u.%u api=%u.%u",
        hw->pf_id,
        hw->port_info ? hw->port_info->lport : 0,
        hw->mac_type,
        hw->fw_maj_ver, hw->fw_min_ver, hw->fw_patch,
        hw->api_maj_ver, hw->api_min_ver);

    /* Milestone 1: run in E810 Safe Mode (1 TX + 1 RX queue, no external DDP package required) */
    ice_set_safe_mode_caps(hw);

    IceSendDriverVersion(hw);

    /* Initialize single VLAN mode */
    rc = ice_set_vlan_mode(hw);
    adapter->VlanModeRc = rc;
    if (rc != 0) {
        ICE_ERR("ice_set_vlan_mode returned %d (continuing in safe mode)", rc);
    }

    /* Enable link status events */
    if (hw->port_info != nullptr) {
        u16 wanted = ICE_AQ_LINK_EVENT_UPDOWN | ICE_AQ_LINK_EVENT_MEDIA_NA | ICE_AQ_LINK_EVENT_MODULE_QUAL_FAIL;
        (void)ice_aq_set_event_mask(hw, hw->port_info->lport, (u16)~wanted, nullptr);
        (void)ice_aq_get_link_info(hw->port_info, true, nullptr, nullptr);
    }

    /* Read permanent MAC from port_info */
    adapter->PermanentAddress.Length = ETH_ALEN;
    if (hw->port_info != nullptr) {
        RtlCopyMemory(adapter->PermanentAddress.Address, hw->port_info->mac.lan_addr, ETH_ALEN);
    }

    ICE_LOG("Permanent MAC = %02X:%02X:%02X:%02X:%02X:%02X",
        adapter->PermanentAddress.Address[0], adapter->PermanentAddress.Address[1],
        adapter->PermanentAddress.Address[2], adapter->PermanentAddress.Address[3],
        adapter->PermanentAddress.Address[4], adapter->PermanentAddress.Address[5]);

    addrStatus = NetConfigurationQueryLinkLayerAddress(adapter->NetConfiguration, &adapter->CurrentAddress);
    if (!NT_SUCCESS(addrStatus) ||
        adapter->CurrentAddress.Length != ETH_ALEN ||
        (adapter->CurrentAddress.Address[0] & 0x01) != 0) {
        RtlCopyMemory(&adapter->CurrentAddress, &adapter->PermanentAddress, sizeof(adapter->PermanentAddress));
    }

    /* Optional opt-in HW MAC loopback for offline self-test (default 0) */
    {
        UNICODE_STRING lbName;
        ULONG lbVal = 0;
        RtlInitUnicodeString(&lbName, L"IceMacLoopback");
        if (NT_SUCCESS(NetConfigurationQueryUlong(
                adapter->NetConfiguration, NET_CONFIGURATION_QUERY_ULONG_NO_FLAGS, &lbName, &lbVal)) &&
            lbVal != 0) {
            adapter->MacLoopback = TRUE;
        } else {
            adapter->MacLoopback = FALSE;
        }
    }

    GOTO_IF_NOT_NT_SUCCESS(Exit, status, IceInitializePfVsi(adapter));
    GOTO_IF_NOT_NT_SUCCESS(Exit, status, IceLinkInitialize(adapter));

    NET_ADAPTER_LINK_STATE initLink;
    NET_ADAPTER_LINK_STATE_INIT_DISCONNECTED(&initLink);
    NetAdapterSetLinkState(adapter->NetAdapter, &initLink);

    GOTO_IF_NOT_NT_SUCCESS(Exit, status, IceAdapterStart(adapter));

Exit:
    if (!NT_SUCCESS(status)) {
        ICE_ERR("EvtDevicePrepareHardware failed: 0x%08X", status);
        IceReleaseHardware(adapter);
    }
    return status;
}

_Use_decl_annotations_
NTSTATUS
EvtDeviceReleaseHardware(
    _In_ WDFDEVICE device,
    _In_ WDFCMRESLIST resourcesTranslated)
{
    UNREFERENCED_PARAMETER(resourcesTranslated);
    ICE_ADAPTER* adapter = IceGetDeviceContext(device)->Adapter;

    ICE_LOG("EvtDeviceReleaseHardware");
    IceReleaseHardware(adapter);
    return STATUS_SUCCESS;
}
