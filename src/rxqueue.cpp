// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include "trace.h"
#include "adapter.h"
#include "rxqueue.h"
#include "interrupt.h"

static EVT_PACKET_QUEUE_START EvtRxQueueStart;
static EVT_PACKET_QUEUE_STOP EvtRxQueueStop;
static EVT_PACKET_QUEUE_ADVANCE EvtRxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED EvtRxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL EvtRxQueueCancel;
static EVT_WDF_OBJECT_CONTEXT_DESTROY EvtRxQueueDestroy;

static NTSTATUS
IceWaitRxqReady(
    _In_ struct ice_hw* hw,
    _In_ u16 pfQ,
    _Out_ u32* regOut)
{
    for (int i = 0; i < 200; i++) {
        u32 val = rd32(hw, QRX_CTRL(pfQ));
        u32 req = (val >> QRX_CTRL_QENA_REQ_S) & 1U;
        u32 stat = (val >> QRX_CTRL_QENA_STAT_S) & 1U;
        if (req == stat) {
            *regOut = val;
            return STATUS_SUCCESS;
        }
        KeStallExecutionProcessor(20);
    }
    return STATUS_IO_TIMEOUT;
}

static NTSTATUS
IceControlRxQueue(
    _In_ ICE_RXQUEUE* rx,
    _In_ BOOLEAN enable)
{
    struct ice_hw* hw = &rx->Adapter->Hw;
    u32 val = 0;

    NTSTATUS status = IceWaitRxqReady(hw, rx->PfQueueId, &val);
    if (!NT_SUCCESS(status)) {
        ICE_ERR("RXQ %u not ready before %s", rx->PfQueueId, enable ? "enable" : "disable");
        return status;
    }

    BOOLEAN isEnabled = (val & QRX_CTRL_QENA_STAT_M) != 0;
    if (isEnabled == enable)
        return STATUS_SUCCESS;

    if (enable)
        val |= QRX_CTRL_QENA_REQ_M;
    else
        val &= ~QRX_CTRL_QENA_REQ_M;

    wr32(hw, QRX_CTRL(rx->PfQueueId), val);
    ice_flush(hw);

    status = IceWaitRxqReady(hw, rx->PfQueueId, &val);
    if (!NT_SUCCESS(status)) {
        ICE_ERR("RXQ %u %s timeout (QRX_CTRL=0x%08X)", rx->PfQueueId, enable ? "enable" : "disable", val);
        return status;
    }

    if (((val & QRX_CTRL_QENA_STAT_M) != 0) != enable) {
        ICE_ERR("RXQ %u invalid state after %s (QRX_CTRL=0x%08X)", rx->PfQueueId, enable ? "enable" : "disable", val);
        return STATUS_ADAPTER_HARDWARE_ERROR;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
IceSetupRxContext(_In_ ICE_RXQUEUE* rx)
{
    struct ice_hw* hw = &rx->Adapter->Hw;
    struct ice_rlan_ctx rlan;
    RtlZeroMemory(&rlan, sizeof(rlan));

    rlan.base = rx->RxdPa >> 7;
    rlan.qlen = (u16)rx->NumDesc;
    rlan.dbuf = ICE_RX_BUF_SIZE >> ICE_RLAN_CTX_DBUF_S;
    rlan.dsize = 1; /* 32-byte descriptors */
    rlan.crcstrip = 1;
    rlan.l2tsel = 1;
    rlan.dtype = 0; /* ICE_RX_DTYPE_NO_SPLIT */
    rlan.hsplit_0 = ICE_RLAN_RX_HSPLIT_0_NO_SPLIT;
    rlan.hsplit_1 = ICE_RLAN_RX_HSPLIT_1_NO_SPLIT;
    rlan.showiv = 1;
    rlan.rxmax = ICE_MAX_FRAME_SIZE;
    rlan.lrxqthresh = 1;

    /* Program flex descriptor profile ICE_RXDID_FLEX_NIC (22) */
    u32 flxp = rd32(hw, QRXFLXP_CNTXT(rx->PfQueueId));
    flxp &= ~(QRXFLXP_CNTXT_RXDID_IDX_M | QRXFLXP_CNTXT_RXDID_PRIO_M);
    flxp |= ((u32)ICE_RXDID_FLEX_NIC << QRXFLXP_CNTXT_RXDID_IDX_S) & QRXFLXP_CNTXT_RXDID_IDX_M;
    flxp |= (3U << QRXFLXP_CNTXT_RXDID_PRIO_S) & QRXFLXP_CNTXT_RXDID_PRIO_M;
    wr32(hw, QRXFLXP_CNTXT(rx->PfQueueId), flxp);

    int rc = ice_write_rxq_ctx(hw, &rlan, rx->PfQueueId);
    if (rc != 0) {
        ICE_ERR("ice_write_rxq_ctx failed: rc=%d aq=%d", rc, hw->adminq.sq_last_status);
        return STATUS_ADAPTER_HARDWARE_ERROR;
    }

    wr32(hw, QRX_TAIL(rx->PfQueueId), 0);
    ice_flush(hw);
    ICE_LOG("RXQ %u ctx programmed: pa=0x%llX len=%u dbuf=%u",
        rx->PfQueueId, (unsigned long long)rx->RxdPa, rx->NumDesc, ICE_RX_BUF_SIZE);
    return STATUS_SUCCESS;
}

static VOID
IceRxIndicateReceives(_In_ ICE_RXQUEUE* rx)
{
    NET_RING* pr = NetRingCollectionGetPacketRing(rx->Rings);
    NET_RING* fr = NetRingCollectionGetFragmentRing(rx->Rings);

    while (fr->BeginIndex != fr->NextIndex) {
        if (pr->BeginIndex == pr->EndIndex)
            break;

        UINT32 fragIdx = fr->BeginIndex;
        union ice_32b_rx_flex_desc* rxd = &rx->RxdBase[fragIdx];
        u16 status0 = LE16_TO_CPU(ReadUShortNoFence((volatile USHORT*)&rxd->wb.status_error0));

        if ((status0 & BIT(ICE_RX_FLEX_DESC_STATUS0_DD_S)) == 0)
            break;

        /* Ensure descriptor writeback and DMA payload writes are visible before reading */
        ICE_DMA_RMB();

        u16 pktLen = LE16_TO_CPU(ReadUShortNoFence((volatile USHORT*)&rxd->wb.pkt_len)) & ICE_RX_FLX_DESC_PKT_LEN_M;
        u16 l2tag1 = LE16_TO_CPU(ReadUShortNoFence((volatile USHORT*)&rxd->wb.l2tag1));
        bool isEof = (status0 & BIT(ICE_RX_FLEX_DESC_STATUS0_EOF_S)) != 0;
        bool hasErr = (status0 & BIT(ICE_RX_FLEX_DESC_STATUS0_RXE_S)) != 0;

        InterlockedExchange(&rx->Adapter->RxLastStatus0, (LONG)status0);
        InterlockedExchange(&rx->Adapter->RxLastL2Tag1, (LONG)l2tag1);

        WriteUShortNoFence((volatile USHORT*)&rxd->wb.status_error0, 0);

        UINT32 pktIdx = pr->BeginIndex;
        NET_PACKET* pkt = NetRingGetPacketAtIndex(pr, pktIdx);
        NET_FRAGMENT* frag = NetRingGetFragmentAtIndex(fr, fragIdx);

        RtlZeroMemory(&pkt->Layout, sizeof(pkt->Layout));

        if (!isEof || hasErr || pktLen == 0 || pktLen > ICE_RX_BUF_SIZE) {
            pkt->Ignore = 1;
            pkt->FragmentIndex = fragIdx;
            pkt->FragmentCount = 1;
            frag->ValidLength = 0;
            frag->Offset = 0;
            InterlockedIncrement(&rx->Adapter->RxDroppedCount);
        } else {
            frag->ValidLength = pktLen;
            frag->Offset = 0;
            pkt->Ignore = 0;
            pkt->FragmentIndex = fragIdx;
            pkt->FragmentCount = 1;
            pkt->Layout.Layer2Type = NetPacketLayer2TypeEthernet;
            InterlockedIncrement(&rx->Adapter->RxIndicated);
        }

        pr->BeginIndex = NetRingIncrementIndex(pr, pktIdx);
        fr->BeginIndex = NetRingIncrementIndex(fr, fragIdx);
    }
}

static VOID
IceRxPostBuffers(_In_ ICE_RXQUEUE* rx)
{
    NET_RING* fr = NetRingCollectionGetFragmentRing(rx->Rings);
    bool posted = false;

    while (fr->NextIndex != fr->EndIndex) {
        UINT32 idx = fr->NextIndex;
        NET_FRAGMENT_LOGICAL_ADDRESS const* la =
            NetExtensionGetFragmentLogicalAddress(&rx->LogicalAddressExtension, idx);

        union ice_32b_rx_flex_desc* rxd = &rx->RxdBase[idx];
        WriteULong64NoFence((volatile ULONG64*)&rxd->read.pkt_addr, CPU_TO_LE64(la->LogicalAddress));
        WriteULong64NoFence((volatile ULONG64*)&rxd->read.hdr_addr, 0);

        fr->NextIndex = NetRingIncrementIndex(fr, idx);
        posted = true;
    }

    if (posted) {
        ICE_DMA_WMB();
        /* E810 QRX_TAIL points to the next-to-use index (one past the last filled descriptor) */
        wr32(&rx->Adapter->Hw, QRX_TAIL(rx->PfQueueId), fr->NextIndex);
    }
}

_Use_decl_annotations_
static VOID
EvtRxQueueStart(NETPACKETQUEUE rxQueue)
{
    ICE_RXQUEUE* rx = IceGetRxQueueContext(rxQueue);
    ICE_ADAPTER* adapter = rx->Adapter;

    ICE_LOG("EvtRxQueueStart");

    RtlZeroMemory(rx->RxdBase, rx->RxdBytes);

    if (NT_SUCCESS(IceSetupRxContext(rx)) && NT_SUCCESS(IceControlRxQueue(rx, TRUE))) {
        rx->Started = TRUE;
        IceConfigureRxqInterrupt(&adapter->Hw, rx->PfQueueId, (u16)adapter->RxVector);
        InterlockedExchangePointer((PVOID*)&adapter->RxQueue, rxQueue);
    }
}

_Use_decl_annotations_
static VOID
EvtRxQueueStop(NETPACKETQUEUE rxQueue)
{
    ICE_RXQUEUE* rx = IceGetRxQueueContext(rxQueue);
    ICE_ADAPTER* adapter = rx->Adapter;

    ICE_LOG("EvtRxQueueStop");
    InterlockedExchange(&adapter->RxNotifyEnabled, 0);
    InterlockedExchangePointer((PVOID*)&adapter->RxQueue, WDF_NO_HANDLE);

    if (rx->Started) {
        IceFlushRxqInterrupt(&adapter->Hw, rx->PfQueueId, (u16)adapter->RxVector);
        (void)IceControlRxQueue(rx, FALSE);
        rx->Started = FALSE;
    }
}

_Use_decl_annotations_
static VOID
EvtRxQueueAdvance(NETPACKETQUEUE rxQueue)
{
    ICE_RXQUEUE* rx = IceGetRxQueueContext(rxQueue);
    if (!rx->Started)
        return;

    IceRxIndicateReceives(rx);
    IceRxPostBuffers(rx);
}

_Use_decl_annotations_
static VOID
EvtRxQueueSetNotificationEnabled(
    NETPACKETQUEUE rxQueue,
    BOOLEAN notificationEnabled)
{
    ICE_RXQUEUE* rx = IceGetRxQueueContext(rxQueue);
    ICE_ADAPTER* adapter = rx->Adapter;

    InterlockedExchange(&adapter->RxNotifyEnabled, notificationEnabled ? 1 : 0);
    if (notificationEnabled) {
        NET_RING* fr = NetRingCollectionGetFragmentRing(rx->Rings);
        if (fr->BeginIndex != fr->NextIndex) {
            u16 status0 = LE16_TO_CPU(ReadUShortNoFence(
                (volatile USHORT*)&rx->RxdBase[fr->BeginIndex].wb.status_error0));
            if ((status0 & BIT(ICE_RX_FLEX_DESC_STATUS0_DD_S)) != 0) {
                if (InterlockedExchange(&adapter->RxNotifyEnabled, 0) != 0)
                    NetRxQueueNotifyMoreReceivedPacketsAvailable(rxQueue);
                return;
            }
        }
        IceEnableIntr(&adapter->Hw, adapter->RxVector);
        ice_flush(&adapter->Hw);
    } else {
        if (adapter->RxVector != adapter->MiscVector &&
            (adapter->RxVector != adapter->TxVector ||
             InterlockedCompareExchange(&adapter->TxNotifyEnabled, 0, 0) == 0)) {
            IceDisableIntr(&adapter->Hw, adapter->RxVector);
            ice_flush(&adapter->Hw);
        }
    }
}

_Use_decl_annotations_
static VOID
EvtRxQueueCancel(NETPACKETQUEUE rxQueue)
{
    ICE_RXQUEUE* rx = IceGetRxQueueContext(rxQueue);
    ICE_LOG("EvtRxQueueCancel");

    if (rx->Started) {
        IceRxIndicateReceives(rx);
    }

    NET_RING* pr = NetRingCollectionGetPacketRing(rx->Rings);
    NET_RING* fr = NetRingCollectionGetFragmentRing(rx->Rings);
    while (pr->BeginIndex != pr->EndIndex) {
        NET_PACKET* pkt = NetRingGetPacketAtIndex(pr, pr->BeginIndex);
        pkt->Ignore = 1;
        pkt->FragmentCount = 0;
        pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
    }
    pr->NextIndex = pr->EndIndex;
    fr->BeginIndex = fr->EndIndex;
    fr->NextIndex = fr->EndIndex;
}

_Use_decl_annotations_
static VOID
EvtRxQueueDestroy(WDFOBJECT rxQueue)
{
    ICE_RXQUEUE* rx = IceGetRxQueueContext(rxQueue);
    ICE_LOG("EvtRxQueueDestroy");

    if (rx->RxdBuffer != WDF_NO_HANDLE) {
        WdfObjectDelete(rx->RxdBuffer);
        rx->RxdBuffer = WDF_NO_HANDLE;
    }
}

_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateRxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETRXQUEUE_INIT* rxQueueInit)
{
    NTSTATUS status = STATUS_SUCCESS;
    ICE_ADAPTER* adapter = IceGetAdapterContext(netAdapter);

    ICE_LOG("EvtAdapterCreateRxQueue");

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, ICE_RXQUEUE);
    attrs.EvtDestroyCallback = EvtRxQueueDestroy;

    NET_PACKET_QUEUE_CONFIG config;
    NET_PACKET_QUEUE_CONFIG_INIT(
        &config,
        EvtRxQueueAdvance,
        EvtRxQueueSetNotificationEnabled,
        EvtRxQueueCancel);
    config.EvtStart = EvtRxQueueStart;
    config.EvtStop = EvtRxQueueStop;

    ULONG qid = NetRxQueueInitGetQueueId(rxQueueInit);
    NETPACKETQUEUE rxQueue = WDF_NO_HANDLE;
    ICE_RXQUEUE* rx = nullptr;
    NET_RING* fr = nullptr;
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        NetRxQueueCreate(rxQueueInit, &attrs, &config, &rxQueue));

    rx = IceGetRxQueueContext(rxQueue);
    rx->Adapter = adapter;
    rx->Queue = rxQueue;
    rx->QueueId = qid;
    rx->PfQueueId = (u16)qid;
    rx->Rings = NetRxQueueGetRingCollection(rxQueue);

    NET_EXTENSION_QUERY ext;
    NET_EXTENSION_QUERY_INIT(
        &ext,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_NAME,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_VERSION_1,
        NetExtensionTypeFragment);
    NetRxQueueGetExtension(rxQueue, &ext, &rx->LogicalAddressExtension);

    fr = NetRingCollectionGetFragmentRing(rx->Rings);
    /* RX descriptor array MUST match NetAdapterCx fragment ring NumberOfElements (power of 2) */
    rx->NumDesc = fr->NumberOfElements;
    rx->RxdBytes = rx->NumDesc * sizeof(union ice_32b_rx_flex_desc);

    WDF_COMMON_BUFFER_CONFIG cbCfg;
    WDF_COMMON_BUFFER_CONFIG_INIT(&cbCfg, FILE_256_BYTE_ALIGNMENT);
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfCommonBufferCreateWithConfig(adapter->DmaEnabler, rx->RxdBytes, &cbCfg,
            WDF_NO_OBJECT_ATTRIBUTES, &rx->RxdBuffer));
    rx->RxdBase = (union ice_32b_rx_flex_desc*)WdfCommonBufferGetAlignedVirtualAddress(rx->RxdBuffer);
    rx->RxdPa = (u64)WdfCommonBufferGetAlignedLogicalAddress(rx->RxdBuffer).QuadPart;

Exit:
    ICE_LOG("EvtAdapterCreateRxQueue -> 0x%08X", status);
    return status;
}
