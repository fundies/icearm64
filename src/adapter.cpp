// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include "trace.h"
#include "adapter.h"

#ifndef ICE_DFLT_TRAFFIC_CLASS
#define ICE_DFLT_TRAFFIC_CLASS 0x01
#endif

static const u8 kBroadcastMac[ETH_ALEN] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

static int
IceAddSingleMacFilter(
    _In_ struct ice_hw* hw,
    _In_ const u8* mac)
{
    struct LIST_HEAD_TYPE list;
    struct ice_fltr_list_entry* entry;

    INIT_LIST_HEAD(&list);
    entry = (struct ice_fltr_list_entry*)ice_calloc(hw, 1, sizeof(*entry));
    if (entry == nullptr)
        return ICE_ERR_NO_MEMORY;

    entry->fltr_info.flag = ICE_FLTR_TX;
    entry->fltr_info.src_id = ICE_SRC_ID_VSI;
    entry->fltr_info.lkup_type = ICE_SW_LKUP_MAC;
    entry->fltr_info.fltr_act = ICE_FWD_TO_VSI;
    entry->fltr_info.vsi_handle = ICE_VSI_HANDLE_PF;
    RtlCopyMemory(entry->fltr_info.l_data.mac.mac_addr, mac, ETH_ALEN);

    LIST_ADD(&entry->list_entry, &list);

    int rc = ice_add_mac(hw, &list);
    if (rc == ICE_ERR_ALREADY_EXISTS)
        rc = 0;

    LIST_DEL(&entry->list_entry);
    ice_free(hw, entry);
    return rc;
}

NTSTATUS
IceInitializeAdapterContext(
    _In_ ICE_ADAPTER* adapter,
    _In_ WDFDEVICE device,
    _In_ NETADAPTER netAdapter)
{
    NTSTATUS status = STATUS_SUCCESS;

    adapter->NetAdapter = netAdapter;
    adapter->WdfDevice = device;
    adapter->TxQueue = WDF_NO_HANDLE;
    adapter->RxQueue = WDF_NO_HANDLE;
    adapter->LinkTimer = WDF_NO_HANDLE;
    adapter->LinkWorkItem = WDF_NO_HANDLE;

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = device;

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfSpinLockCreate(&attrs, &adapter->Lock));

Exit:
    return status;
}

NTSTATUS
IceInitializePfVsi(
    _In_ ICE_ADAPTER* adapter)
{
    struct ice_hw* hw = &adapter->Hw;
    struct ice_vsi_ctx ctx;
    RtlZeroMemory(&ctx, sizeof(ctx));

    ctx.flags = ICE_AQ_VSI_TYPE_PF;
    ctx.alloc_from_pool = true;
    ctx.info.sw_id = hw->port_info->sw_id;
    ctx.info.sw_flags = adapter->MacLoopback ? 0 : ICE_AQ_VSI_SW_FLAG_SRC_PRUNE;
    ctx.info.sw_flags2 = ICE_AQ_VSI_SW_FLAG_LAN_ENA;

    /* Allow untagged & tagged packets on TX, strip/show VLAN in RX desc */
    ctx.info.inner_vlan_flags =
        ((ICE_AQ_VSI_INNER_VLAN_TX_MODE_ALL & ICE_AQ_VSI_INNER_VLAN_TX_MODE_M) >>
         ICE_AQ_VSI_INNER_VLAN_TX_MODE_S);
    ctx.info.inner_vlan_flags |=
        ((ICE_AQ_VSI_INNER_VLAN_EMODE_STR_BOTH & ICE_AQ_VSI_INNER_VLAN_EMODE_M) >>
         ICE_AQ_VSI_INNER_VLAN_EMODE_S);

    /* 1:1 UP mapping */
    u32 table = 0;
    for (u32 i = 0; i < 8; i++)
        table |= (i << (i * 3));
    ctx.info.ingress_table = CPU_TO_LE32(table);
    ctx.info.egress_table = CPU_TO_LE32(table);
    ctx.info.outer_up_table = CPU_TO_LE32(table);

    /* Contiguous single RX queue (PF queue 0) in TC 0 */
    ctx.info.mapping_flags = CPU_TO_LE16(ICE_AQ_VSI_Q_MAP_CONTIG);
    ctx.info.q_mapping[0] = CPU_TO_LE16(0);
    ctx.info.q_mapping[1] = CPU_TO_LE16(ICE_MAX_RX_QUEUES);
    ctx.info.tc_mapping[0] = CPU_TO_LE16(0); /* 2^0 = 1 queue */

    int rc = ice_add_vsi(hw, ICE_VSI_HANDLE_PF, &ctx, nullptr);
    if (rc != 0) {
        ICE_ERR("ice_add_vsi failed: rc=%d aq=%d", rc, hw->adminq.sq_last_status);
        return STATUS_ADAPTER_HARDWARE_ERROR;
    }

    adapter->VsiCreated = TRUE;
    adapter->PfVsiHwNum = ice_get_hw_vsi_num(hw, ICE_VSI_HANDLE_PF);
    ICE_LOG("Created PF VSI: handle=%u hw_vsi_num=%u", ICE_VSI_HANDLE_PF, adapter->PfVsiHwNum);

    /* Configure 1 TX queue on TC 0 */
    u16 max_txqs[ICE_MAX_TRAFFIC_CLASS] = { 0 };
    max_txqs[0] = ICE_MAX_TX_QUEUES;
    rc = ice_cfg_vsi_lan(hw->port_info, ICE_VSI_HANDLE_PF, ICE_DFLT_TRAFFIC_CLASS, max_txqs);
    if (rc != 0) {
        ICE_ERR("ice_cfg_vsi_lan failed: rc=%d aq=%d", rc, hw->adminq.sq_last_status);
        IceDeinitPfVsi(adapter);
        return STATUS_ADAPTER_HARDWARE_ERROR;
    }

    /* Program default unicast + broadcast MAC filters */
    rc = IceAddSingleMacFilter(hw, adapter->CurrentAddress.Address);
    adapter->UcastMacRc = rc;
    if (rc != 0)
        ICE_ERR("Failed adding unicast MAC filter: %d", rc);

    rc = IceAddSingleMacFilter(hw, kBroadcastMac);
    adapter->BcastMacRc = rc;
    if (rc != 0)
        ICE_ERR("Failed adding broadcast MAC filter: %d", rc);

    /* Also set PF VSI as default VSI in Safe Mode so DHCP/ARP/unicast always arrives cleanly */
    rc = ice_cfg_dflt_vsi(hw->port_info, ICE_VSI_HANDLE_PF, true, ICE_FLTR_RX);
    adapter->DfltVsiRc = rc;
    if (rc != 0 && rc != ICE_ERR_ALREADY_EXISTS)
        ICE_LOG("ice_cfg_dflt_vsi returned %d (non-fatal)", rc);

    if (adapter->MacLoopback) {
        rc = ice_aq_set_mac_loopback(hw, true, nullptr);
        adapter->LoopbackRc = rc;
        ICE_LOG("MAC loopback enabled: rc=%d (aq=%d)", rc, hw->adminq.sq_last_status);
    } else {
        /* Explicitly clear any firmware-persisted MAC loopback across warm reboots */
        rc = ice_aq_set_mac_loopback(hw, false, nullptr);
        adapter->LoopbackRc = rc;
        if (rc != 0)
            ICE_LOG("ice_aq_set_mac_loopback(false) returned %d (non-fatal)", rc);
    }

    return STATUS_SUCCESS;
}

VOID
IceDeinitPfVsi(
    _In_ ICE_ADAPTER* adapter)
{
    if (!adapter->VsiCreated)
        return;

    struct ice_hw* hw = &adapter->Hw;
    if (adapter->MacLoopback)
        (void)ice_aq_set_mac_loopback(hw, false, nullptr);
    (void)ice_cfg_dflt_vsi(hw->port_info, ICE_VSI_HANDLE_PF, false, ICE_FLTR_RX);
    ice_remove_vsi_fltr(hw, ICE_VSI_HANDLE_PF);

    struct ice_vsi_ctx ctx;
    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.vsi_num = adapter->PfVsiHwNum;
    ctx.info.sw_id = hw->port_info->sw_id;
    (void)ice_free_vsi(hw, ICE_VSI_HANDLE_PF, &ctx, false, nullptr);

    adapter->VsiCreated = FALSE;
}

VOID
IceUpdateReceiveFilters(
    _In_ ICE_ADAPTER* adapter)
{
    if (!adapter->VsiCreated)
        return;

    struct ice_hw* hw = &adapter->Hw;
    NET_PACKET_FILTER_FLAGS flags = adapter->PacketFilterFlags;
    BOOLEAN wantPromisc = (flags & NetPacketFilterFlagPromiscuous) != 0;
    BOOLEAN wantAllMulti = (flags & NetPacketFilterFlagAllMulticast) != 0;

    ice_declare_bitmap(promiscMask, ICE_PROMISC_MAX);
    ice_zero_bitmap(promiscMask, ICE_PROMISC_MAX);
    ice_set_bit(ICE_PROMISC_UCAST_RX, promiscMask);
    ice_set_bit(ICE_PROMISC_UCAST_TX, promiscMask);
    ice_set_bit(ICE_PROMISC_MCAST_RX, promiscMask);
    ice_set_bit(ICE_PROMISC_MCAST_TX, promiscMask);
    ice_set_bit(ICE_PROMISC_BCAST_RX, promiscMask);
    ice_set_bit(ICE_PROMISC_BCAST_TX, promiscMask);

    if (wantPromisc && !adapter->PromiscEnabled) {
        int rc = ice_set_vsi_promisc(hw, ICE_VSI_HANDLE_PF, promiscMask, 0);
        if (rc == 0 || rc == ICE_ERR_ALREADY_EXISTS)
            adapter->PromiscEnabled = TRUE;
    } else if (!wantPromisc && adapter->PromiscEnabled) {
        (void)ice_clear_vsi_promisc(hw, ICE_VSI_HANDLE_PF, promiscMask, 0);
        adapter->PromiscEnabled = FALSE;
    }

    ice_declare_bitmap(mcastMask, ICE_PROMISC_MAX);
    ice_zero_bitmap(mcastMask, ICE_PROMISC_MAX);
    ice_set_bit(ICE_PROMISC_MCAST_RX, mcastMask);
    ice_set_bit(ICE_PROMISC_MCAST_TX, mcastMask);

    if (!wantPromisc) {
        if (wantAllMulti && !adapter->AllMultiEnabled) {
            int rc = ice_set_vsi_promisc(hw, ICE_VSI_HANDLE_PF, mcastMask, 0);
            if (rc == 0 || rc == ICE_ERR_ALREADY_EXISTS)
                adapter->AllMultiEnabled = TRUE;
        } else if (!wantAllMulti && adapter->AllMultiEnabled) {
            (void)ice_clear_vsi_promisc(hw, ICE_VSI_HANDLE_PF, mcastMask, 0);
            adapter->AllMultiEnabled = FALSE;
        }
    }

    if ((flags & NetPacketFilterFlagMulticast) != 0) {
        for (ULONG i = 0; i < adapter->McAddrCount; i++) {
            (void)IceAddSingleMacFilter(hw, adapter->McAddrList[i]);
        }
    }
}

static VOID
EvtSetReceiveFilter(
    _In_ NETADAPTER netAdapter,
    _In_ NETRECEIVEFILTER handle)
{
    ICE_ADAPTER* adapter = IceGetAdapterContext(netAdapter);
    adapter->PacketFilterFlags = NetReceiveFilterGetPacketFilter(handle);

    SIZE_T mcCount = NetReceiveFilterGetMulticastAddressCount(handle);
    NET_ADAPTER_LINK_LAYER_ADDRESS const* list = NetReceiveFilterGetMulticastAddressList(handle);
    adapter->McAddrCount = 0;
    for (SIZE_T i = 0; i < mcCount && adapter->McAddrCount < ICE_MAX_MC_ADDRS; i++) {
        if (list[i].Length == ETH_ALEN) {
            RtlCopyMemory(adapter->McAddrList[adapter->McAddrCount], list[i].Address, ETH_ALEN);
            adapter->McAddrCount++;
        }
    }

    ICE_LOG("EvtSetReceiveFilter: flags=0x%X mcCount=%lu", adapter->PacketFilterFlags, adapter->McAddrCount);
    IceUpdateReceiveFilters(adapter);
}

NTSTATUS
IceAdapterStart(
    _In_ ICE_ADAPTER* adapter)
{
    ICE_LOG("IceAdapterStart");

    /* Link layer capabilities: up to 25 Gbps */
    NET_ADAPTER_LINK_LAYER_CAPABILITIES linkCaps;
    NET_ADAPTER_LINK_LAYER_CAPABILITIES_INIT(&linkCaps, 25000000000ULL, 25000000000ULL);
    NetAdapterSetLinkLayerCapabilities(adapter->NetAdapter, &linkCaps);
    NetAdapterSetLinkLayerMtuSize(adapter->NetAdapter, 1500);
    NetAdapterSetPermanentLinkLayerAddress(adapter->NetAdapter, &adapter->PermanentAddress);
    NetAdapterSetCurrentLinkLayerAddress(adapter->NetAdapter, &adapter->CurrentAddress);

    /* Receive filter capabilities */
    NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES rxFilterCaps;
    NET_ADAPTER_RECEIVE_FILTER_CAPABILITIES_INIT(&rxFilterCaps, EvtSetReceiveFilter);
    rxFilterCaps.SupportedPacketFilters =
        NetPacketFilterFlagDirected |
        NetPacketFilterFlagMulticast |
        NetPacketFilterFlagAllMulticast |
        NetPacketFilterFlagBroadcast |
        NetPacketFilterFlagPromiscuous;
    rxFilterCaps.MaximumMulticastAddresses = ICE_MAX_MC_ADDRS;
    NetAdapterSetReceiveFilterCapabilities(adapter->NetAdapter, &rxFilterCaps);

    /* Datapath capabilities: 1 TX queue, 1 RX queue (Safe Mode), DMA */
    NET_ADAPTER_DMA_CAPABILITIES txDma;
    NET_ADAPTER_DMA_CAPABILITIES_INIT(&txDma, adapter->DmaEnabler);
    NET_ADAPTER_TX_CAPABILITIES txCaps;
    NET_ADAPTER_TX_CAPABILITIES_INIT_FOR_DMA(&txCaps, &txDma, ICE_MAX_TX_QUEUES);
    txCaps.FragmentRingNumberOfElementsHint = ICE_TX_RING_SIZE;
    txCaps.MaximumNumberOfFragments = ICE_MAX_TX_FRAGS;

    NET_ADAPTER_DMA_CAPABILITIES rxDma;
    NET_ADAPTER_DMA_CAPABILITIES_INIT(&rxDma, adapter->DmaEnabler);
    NET_ADAPTER_RX_CAPABILITIES rxCaps;
    NET_ADAPTER_RX_CAPABILITIES_INIT_SYSTEM_MANAGED_DMA(
        &rxCaps, &rxDma, ICE_RX_BUF_SIZE, ICE_MAX_RX_QUEUES);
    rxCaps.FragmentBufferAlignment = 128;
    rxCaps.FragmentRingNumberOfElementsHint = ICE_RX_RING_SIZE;

    NetAdapterSetDataPathCapabilities(adapter->NetAdapter, &txCaps, &rxCaps);

    NTSTATUS status = NetAdapterStart(adapter->NetAdapter);
    ICE_LOG("NetAdapterStart -> 0x%08X", status);
    return status;
}
