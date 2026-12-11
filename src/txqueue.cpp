// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include "trace.h"
#include "adapter.h"
#include "txqueue.h"
#include "interrupt.h"

static EVT_PACKET_QUEUE_START EvtTxQueueStart;
static EVT_PACKET_QUEUE_STOP EvtTxQueueStop;
static EVT_PACKET_QUEUE_ADVANCE EvtTxQueueAdvance;
static EVT_PACKET_QUEUE_SET_NOTIFICATION_ENABLED EvtTxQueueSetNotificationEnabled;
static EVT_PACKET_QUEUE_CANCEL EvtTxQueueCancel;
static EVT_WDF_OBJECT_CONTEXT_DESTROY EvtTxQueueDestroy;

static __inline bool
IceIsTxDescDone(_In_ const struct ice_tx_desc* txd)
{
    u64 qw1 = LE64_TO_CPU(ReadULong64NoFence((volatile ULONG64*)&txd->cmd_type_offset_bsz));
    return ((qw1 & ICE_TXD_QW1_DTYPE_M) >> ICE_TXD_QW1_DTYPE_S) == ICE_TX_DESC_DTYPE_DESC_DONE;
}

static VOID
IceTransmitPackets(_In_ ICE_TXQUEUE* tx)
{
    NET_RING* pr = NetRingCollectionGetPacketRing(tx->Rings);
    NET_RING* fr = NetRingCollectionGetFragmentRing(tx->Rings);
    UINT32 mask = tx->NumDesc - 1;
    bool posted = false;

    while (pr->NextIndex != pr->EndIndex) {
        UINT32 pktIdx = pr->NextIndex;
        NET_PACKET* pkt = NetRingGetPacketAtIndex(pr, pktIdx);

        if (pkt->Ignore || pkt->FragmentCount == 0) {
            pr->NextIndex = NetRingIncrementIndex(pr, pktIdx);
            continue;
        }

        UINT32 avail = tx->NumDesc - 1 - tx->InFlightDescs;
        if (pkt->FragmentCount > avail)
            break;

        UINT32 fragIdx = pkt->FragmentIndex;
        UINT32 fragEnd = NetRingAdvanceIndex(fr, fragIdx, pkt->FragmentCount);
        UINT32 totalLen = 0;
        for (UINT32 f = fragIdx; f != fragEnd; f = NetRingIncrementIndex(fr, f)) {
            totalLen += (UINT32)NetRingGetFragmentAtIndex(fr, f)->ValidLength;
        }

        if (totalLen == 0) {
            fr->NextIndex = fragEnd;
            pr->NextIndex = NetRingIncrementIndex(pr, pktIdx);
            continue;
        }

        ICE_TX_PACKET_CTX* ctx = &tx->PacketCtx[pktIdx];
        ctx->FirstDescIdx = tx->NextToUse;
        ctx->NumDescs = 0;

        /* E810 MDD protection: never submit a frame < 17 bytes or a 0-length fragment */
        if (totalLen < 17) {
            UINT32 padOff = (tx->NextToUse & 15U) * 64U;
            PUCHAR padVa = tx->PadVa + padOff;
            u64 padPa = tx->PadPa + padOff;
            RtlZeroMemory(padVa, 64);
            UINT32 copyOff = 0;
            for (UINT32 f = fragIdx; f != fragEnd; f = NetRingIncrementIndex(fr, f)) {
                NET_FRAGMENT const* frag = NetRingGetFragmentAtIndex(fr, f);
                if (frag->ValidLength > 0 && copyOff + frag->ValidLength <= 60) {
                    NET_FRAGMENT_VIRTUAL_ADDRESS const* va =
                        NetExtensionGetFragmentVirtualAddress(&tx->VirtualAddressExtension, f);
                    RtlCopyMemory(padVa + copyOff,
                        (PUCHAR)va->VirtualAddress + frag->Offset,
                        (size_t)frag->ValidLength);
                    copyOff += (UINT32)frag->ValidLength;
                }
            }
            struct ice_tx_desc* txd = &tx->TxdBase[tx->NextToUse];
            u64 cmd = ICE_TX_DESC_DTYPE_DATA |
                      ((u64)(ICE_TX_DESC_CMD_EOP | ICE_TX_DESC_CMD_RS) << ICE_TXD_QW1_CMD_S) |
                      ((u64)60ULL << ICE_TXD_QW1_TX_BUF_SZ_S);
            WriteULong64NoFence((volatile ULONG64*)&txd->buf_addr, CPU_TO_LE64(padPa));
            WriteULong64NoFence((volatile ULONG64*)&txd->cmd_type_offset_bsz, CPU_TO_LE64(cmd));
            tx->Adapter->TxLastBufAddr = padPa;
            tx->Adapter->TxLastDescQw1 = cmd;
            tx->NextToUse = (tx->NextToUse + 1) & mask;
            tx->InFlightDescs++;
            ctx->NumDescs = 1;
        } else {
            /* Count non-empty fragments first so last descriptor is written in one store */
            UINT32 nonEmpty = 0;
            for (UINT32 f = fragIdx; f != fragEnd; f = NetRingIncrementIndex(fr, f)) {
                if (NetRingGetFragmentAtIndex(fr, f)->ValidLength > 0)
                    nonEmpty++;
            }
            UINT32 written = 0;
            for (UINT32 f = fragIdx; f != fragEnd; f = NetRingIncrementIndex(fr, f)) {
                NET_FRAGMENT const* frag = NetRingGetFragmentAtIndex(fr, f);
                if (frag->ValidLength == 0)
                    continue;
                written++;
                bool isLast = (written == nonEmpty);

                NET_FRAGMENT_LOGICAL_ADDRESS const* la =
                    NetExtensionGetFragmentLogicalAddress(&tx->LogicalAddressExtension, f);
                struct ice_tx_desc* txd = &tx->TxdBase[tx->NextToUse];

                u64 bufAddr = la->LogicalAddress + frag->Offset;
                u64 cmd = ICE_TX_DESC_DTYPE_DATA |
                          ((u64)frag->ValidLength << ICE_TXD_QW1_TX_BUF_SZ_S);
                if (isLast) {
                    cmd |= ((u64)(ICE_TX_DESC_CMD_EOP | ICE_TX_DESC_CMD_RS) << ICE_TXD_QW1_CMD_S);
                }

                WriteULong64NoFence((volatile ULONG64*)&txd->buf_addr, CPU_TO_LE64(bufAddr));
                WriteULong64NoFence((volatile ULONG64*)&txd->cmd_type_offset_bsz, CPU_TO_LE64(cmd));
                tx->Adapter->TxLastBufAddr = bufAddr;
                tx->Adapter->TxLastDescQw1 = cmd;

                tx->NextToUse = (tx->NextToUse + 1) & mask;
                tx->InFlightDescs++;
                ctx->NumDescs++;
            }
        }

        InterlockedIncrement(&tx->Adapter->TxSubmitted);
        tx->Adapter->TxLastPktLen = totalLen;
        tx->Adapter->TxLastFrags = pkt->FragmentCount;
        tx->Adapter->TxLastNextToUse = tx->NextToUse;
        tx->Adapter->TxLastInFlight = tx->InFlightDescs;

        fr->NextIndex = fragEnd;
        pr->NextIndex = NetRingIncrementIndex(pr, pktIdx);
        posted = true;
    }

    if (posted) {
        ICE_DMA_WMB();
        wr32(&tx->Adapter->Hw, QTX_COMM_DBELL(tx->PfQueueId), tx->NextToUse);
    }
}

static VOID
IceCompleteTransmitPackets(_In_ ICE_TXQUEUE* tx)
{
    NET_RING* pr = NetRingCollectionGetPacketRing(tx->Rings);
    NET_RING* fr = NetRingCollectionGetFragmentRing(tx->Rings);
    UINT32 mask = tx->NumDesc - 1;

    while (pr->BeginIndex != pr->NextIndex) {
        UINT32 pktIdx = pr->BeginIndex;
        NET_PACKET* pkt = NetRingGetPacketAtIndex(pr, pktIdx);

        if (!pkt->Ignore && pkt->FragmentCount > 0) {
            ICE_TX_PACKET_CTX* ctx = &tx->PacketCtx[pktIdx];
            if (ctx->NumDescs > 0) {
                UINT32 lastIdx = (ctx->FirstDescIdx + ctx->NumDescs - 1) & mask;
                if (!IceIsTxDescDone(&tx->TxdBase[lastIdx]))
                    break;
                ICE_DMA_RMB();
                tx->InFlightDescs -= ctx->NumDescs;
                tx->Adapter->TxLastInFlight = tx->InFlightDescs;
                ctx->NumDescs = 0;
                InterlockedIncrement(&tx->Adapter->TxCompleted);
            }
            fr->BeginIndex = NetRingAdvanceIndex(fr, fr->BeginIndex, pkt->FragmentCount);
        }

        pr->BeginIndex = NetRingIncrementIndex(pr, pktIdx);
    }
}

static NTSTATUS
IceEnableHwTxQueue(_In_ ICE_TXQUEUE* tx)
{
    ICE_ADAPTER* adapter = tx->Adapter;
    struct ice_hw* hw = &adapter->Hw;

    u16 qgSize = (u16)ice_struct_size((struct ice_aqc_add_tx_qgrp*)nullptr, txqs, 1);
    struct ice_aqc_add_tx_qgrp* qg = (struct ice_aqc_add_tx_qgrp*)ice_calloc(hw, 1, qgSize);
    if (qg == nullptr)
        return STATUS_INSUFFICIENT_RESOURCES;

    qg->num_txqs = 1;
    qg->txqs[0].txq_id = CPU_TO_LE16(tx->PfQueueId);

    struct ice_tlan_ctx tlan;
    RtlZeroMemory(&tlan, sizeof(tlan));
    tlan.port_num = hw->port_info->lport;
    tlan.qlen = (u16)tx->NumDesc;
    tlan.base = tx->TxdPa >> 7;
    tlan.pf_num = hw->pf_id;
    tlan.vmvf_type = ICE_TLAN_CTX_VMVF_TYPE_PF;
    tlan.src_vsi = adapter->PfVsiHwNum;
    tlan.tso_ena = 1;
    tlan.internal_usage_flag = 1;
    tlan.tso_qnum = tx->PfQueueId;
    tlan.legacy_int = 1;
    tlan.wb_mode = 0;

    ice_set_ctx(hw, (u8*)&tlan, qg->txqs[0].txq_ctx, ice_tlan_ctx_info);

    int rc = ice_ena_vsi_txq(hw->port_info, ICE_VSI_HANDLE_PF, 0, 0, 1, qg, qgSize, nullptr);
    if (rc != 0) {
        ICE_ERR("ice_ena_vsi_txq failed: rc=%d aq=%d", rc, hw->adminq.sq_last_status);
        ice_free(hw, qg);
        return STATUS_ADAPTER_HARDWARE_ERROR;
    }

    tx->QueueTeid = LE32_TO_CPU(qg->txqs[0].q_teid);
    ice_free(hw, qg);

    ICE_LOG("TXQ %u enabled: pa=0x%llX len=%u teid=0x%08X",
        tx->PfQueueId, (unsigned long long)tx->TxdPa, tx->NumDesc, tx->QueueTeid);
    return STATUS_SUCCESS;
}

static VOID
IceDisableHwTxQueue(_In_ ICE_TXQUEUE* tx)
{
    if (!tx->Started)
        return;

    ICE_ADAPTER* adapter = tx->Adapter;
    struct ice_hw* hw = &adapter->Hw;

    IceFlushTxqInterrupt(hw, tx->PfQueueId, (u16)adapter->TxVector);

    u16 q_id = tx->PfQueueId;
    u16 q_handle = 0;
    u32 q_teid = tx->QueueTeid;
    int rc = ice_dis_vsi_txq(hw->port_info, ICE_VSI_HANDLE_PF, 0, 1,
                             &q_handle, &q_id, &q_teid, ICE_NO_RESET, 0, nullptr);
    if (rc != 0)
        ICE_ERR("ice_dis_vsi_txq failed: rc=%d aq=%d", rc, hw->adminq.sq_last_status);

    tx->Started = FALSE;
}

_Use_decl_annotations_
static VOID
EvtTxQueueStart(NETPACKETQUEUE txQueue)
{
    ICE_TXQUEUE* tx = IceGetTxQueueContext(txQueue);
    ICE_ADAPTER* adapter = tx->Adapter;

    ICE_LOG("EvtTxQueueStart");

    RtlZeroMemory(tx->TxdBase, tx->TxdBytes);
    tx->NextToUse = 0;
    tx->InFlightDescs = 0;

    if (NT_SUCCESS(IceEnableHwTxQueue(tx))) {
        tx->Started = TRUE;
        IceConfigureTxqInterrupt(&adapter->Hw, tx->PfQueueId, (u16)adapter->TxVector);
        InterlockedExchangePointer((PVOID*)&adapter->TxQueue, txQueue);
    }
}

_Use_decl_annotations_
static VOID
EvtTxQueueStop(NETPACKETQUEUE txQueue)
{
    ICE_TXQUEUE* tx = IceGetTxQueueContext(txQueue);
    ICE_ADAPTER* adapter = tx->Adapter;

    ICE_LOG("EvtTxQueueStop");
    InterlockedExchange(&adapter->TxNotifyEnabled, 0);
    InterlockedExchangePointer((PVOID*)&adapter->TxQueue, WDF_NO_HANDLE);
    IceDisableHwTxQueue(tx);
}

_Use_decl_annotations_
static VOID
EvtTxQueueAdvance(NETPACKETQUEUE txQueue)
{
    ICE_TXQUEUE* tx = IceGetTxQueueContext(txQueue);
    if (!tx->Started)
        return;

    IceCompleteTransmitPackets(tx);
    IceTransmitPackets(tx);
}

_Use_decl_annotations_
static VOID
EvtTxQueueSetNotificationEnabled(
    NETPACKETQUEUE txQueue,
    BOOLEAN notificationEnabled)
{
    ICE_TXQUEUE* tx = IceGetTxQueueContext(txQueue);
    ICE_ADAPTER* adapter = tx->Adapter;

    InterlockedExchange(&adapter->TxNotifyEnabled, notificationEnabled ? 1 : 0);
    if (notificationEnabled) {
        /* Avoid losing completions that fired before TxNotifyEnabled was armed */
        NET_RING* pr = NetRingCollectionGetPacketRing(tx->Rings);
        if (pr->BeginIndex != pr->NextIndex) {
            UINT32 pktIdx = pr->BeginIndex;
            NET_PACKET* pkt = NetRingGetPacketAtIndex(pr, pktIdx);
            ICE_TX_PACKET_CTX* ctx = &tx->PacketCtx[pktIdx];
            if (pkt->Ignore || pkt->FragmentCount == 0 || ctx->NumDescs == 0) {
                if (InterlockedExchange(&adapter->TxNotifyEnabled, 0) != 0)
                    NetTxQueueNotifyMoreCompletedPacketsAvailable(txQueue);
                return;
            }
            UINT32 lastIdx = (ctx->FirstDescIdx + ctx->NumDescs - 1) & (tx->NumDesc - 1);
            if (IceIsTxDescDone(&tx->TxdBase[lastIdx])) {
                if (InterlockedExchange(&adapter->TxNotifyEnabled, 0) != 0)
                    NetTxQueueNotifyMoreCompletedPacketsAvailable(txQueue);
                return;
            }
        }
        IceEnableIntr(&adapter->Hw, adapter->TxVector);
        ice_flush(&adapter->Hw);
    } else {
        if (adapter->TxVector != adapter->MiscVector &&
            (adapter->TxVector != adapter->RxVector ||
             InterlockedCompareExchange(&adapter->RxNotifyEnabled, 0, 0) == 0)) {
            IceDisableIntr(&adapter->Hw, adapter->TxVector);
            ice_flush(&adapter->Hw);
        }
    }
}

_Use_decl_annotations_
static VOID
EvtTxQueueCancel(NETPACKETQUEUE txQueue)
{
    ICE_TXQUEUE* tx = IceGetTxQueueContext(txQueue);
    ICE_LOG("EvtTxQueueCancel");

    IceCompleteTransmitPackets(tx);

    NET_RING* pr = NetRingCollectionGetPacketRing(tx->Rings);
    NET_RING* fr = NetRingCollectionGetFragmentRing(tx->Rings);
    while (pr->BeginIndex != pr->EndIndex) {
        NetRingGetPacketAtIndex(pr, pr->BeginIndex)->Ignore = 1;
        pr->BeginIndex = NetRingIncrementIndex(pr, pr->BeginIndex);
    }
    pr->NextIndex = pr->EndIndex;
    fr->BeginIndex = fr->EndIndex;
    fr->NextIndex = fr->EndIndex;
    tx->InFlightDescs = 0;
}

_Use_decl_annotations_
static VOID
EvtTxQueueDestroy(WDFOBJECT txQueue)
{
    ICE_TXQUEUE* tx = IceGetTxQueueContext(txQueue);
    ICE_LOG("EvtTxQueueDestroy");

    if (tx->TxdBuffer != WDF_NO_HANDLE) {
        WdfObjectDelete(tx->TxdBuffer);
        tx->TxdBuffer = WDF_NO_HANDLE;
    }
    if (tx->PadBuffer != WDF_NO_HANDLE) {
        WdfObjectDelete(tx->PadBuffer);
        tx->PadBuffer = WDF_NO_HANDLE;
    }
}

_Use_decl_annotations_
NTSTATUS
EvtAdapterCreateTxQueue(
    _In_ NETADAPTER netAdapter,
    _Inout_ NETTXQUEUE_INIT* txQueueInit)
{
    NTSTATUS status = STATUS_SUCCESS;
    ICE_ADAPTER* adapter = IceGetAdapterContext(netAdapter);

    ICE_LOG("EvtAdapterCreateTxQueue");

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attrs, ICE_TXQUEUE);
    attrs.EvtDestroyCallback = EvtTxQueueDestroy;

    NET_PACKET_QUEUE_CONFIG config;
    NET_PACKET_QUEUE_CONFIG_INIT(
        &config,
        EvtTxQueueAdvance,
        EvtTxQueueSetNotificationEnabled,
        EvtTxQueueCancel);
    config.EvtStart = EvtTxQueueStart;
    config.EvtStop = EvtTxQueueStop;

    ULONG qid = NetTxQueueInitGetQueueId(txQueueInit);
    NETPACKETQUEUE txQueue = WDF_NO_HANDLE;
    ICE_TXQUEUE* tx = nullptr;
    NET_RING* pr = nullptr;
    NET_RING* fr = nullptr;
    UINT32 numDesc = 0;
    UINT32 p2 = 64;
    WDFMEMORY ctxMem = WDF_NO_HANDLE;
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        NetTxQueueCreate(txQueueInit, &attrs, &config, &txQueue));

    tx = IceGetTxQueueContext(txQueue);
    tx->Adapter = adapter;
    tx->Queue = txQueue;
    tx->QueueId = qid;
    tx->PfQueueId = (u16)qid;
    tx->Rings = NetTxQueueGetRingCollection(txQueue);

    NET_EXTENSION_QUERY ext;
    NET_EXTENSION_QUERY_INIT(
        &ext,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_NAME,
        NET_FRAGMENT_EXTENSION_LOGICAL_ADDRESS_VERSION_1,
        NetExtensionTypeFragment);
    NetTxQueueGetExtension(txQueue, &ext, &tx->LogicalAddressExtension);

    NET_EXTENSION_QUERY_INIT(
        &ext,
        NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_NAME,
        NET_FRAGMENT_EXTENSION_VIRTUAL_ADDRESS_VERSION_1,
        NetExtensionTypeFragment);
    NetTxQueueGetExtension(txQueue, &ext, &tx->VirtualAddressExtension);

    pr = NetRingCollectionGetPacketRing(tx->Rings);
    fr = NetRingCollectionGetFragmentRing(tx->Rings);
    numDesc = fr->NumberOfElements;
    if (numDesc < 64) numDesc = 64;
    if (numDesc > 4096) numDesc = 4096;
    /* Round down to power-of-2 multiple of 32 */
    p2 = 64;
    while ((p2 << 1) <= numDesc) p2 <<= 1;
    tx->NumDesc = p2;
    tx->TxdBytes = tx->NumDesc * sizeof(struct ice_tx_desc);

    WDF_OBJECT_ATTRIBUTES memAttrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&memAttrs);
    memAttrs.ParentObject = txQueue;
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfMemoryCreate(&memAttrs, NonPagedPoolNx, ICE_POOL_TAG,
            sizeof(ICE_TX_PACKET_CTX) * pr->NumberOfElements, &ctxMem, (PVOID*)&tx->PacketCtx));
    RtlZeroMemory(tx->PacketCtx, sizeof(ICE_TX_PACKET_CTX) * pr->NumberOfElements);

    WDF_COMMON_BUFFER_CONFIG cbCfg;
    WDF_COMMON_BUFFER_CONFIG_INIT(&cbCfg, FILE_256_BYTE_ALIGNMENT);
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfCommonBufferCreateWithConfig(adapter->DmaEnabler, tx->TxdBytes, &cbCfg,
            WDF_NO_OBJECT_ATTRIBUTES, &tx->TxdBuffer));
    tx->TxdBase = (struct ice_tx_desc*)WdfCommonBufferGetAlignedVirtualAddress(tx->TxdBuffer);
    tx->TxdPa = (u64)WdfCommonBufferGetAlignedLogicalAddress(tx->TxdBuffer).QuadPart;

    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfCommonBufferCreateWithConfig(adapter->DmaEnabler, 1024, &cbCfg,
            WDF_NO_OBJECT_ATTRIBUTES, &tx->PadBuffer));
    tx->PadVa = (PUCHAR)WdfCommonBufferGetAlignedVirtualAddress(tx->PadBuffer);
    tx->PadPa = (u64)WdfCommonBufferGetAlignedLogicalAddress(tx->PadBuffer).QuadPart;

Exit:
    ICE_LOG("EvtAdapterCreateTxQueue -> 0x%08X", status);
    return status;
}
