// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include "precomp.h"
#include "adapter.h"

typedef struct ICE_TX_PACKET_CTX {
    UINT32 FirstDescIdx;
    UINT32 NumDescs;
} ICE_TX_PACKET_CTX;

typedef struct ICE_TXQUEUE {
    ICE_ADAPTER* Adapter;
    NETPACKETQUEUE Queue;
    ULONG QueueId;
    u16 PfQueueId;
    u32 QueueTeid;

    NET_RING_COLLECTION const* Rings;
    NET_EXTENSION LogicalAddressExtension;
    NET_EXTENSION VirtualAddressExtension;

    WDFCOMMONBUFFER TxdBuffer;
    struct ice_tx_desc* TxdBase;
    u64 TxdPa;
    UINT32 NumDesc;
    ULONG TxdBytes;

    /* Dedicated zero-padded bounce buffer for tiny (< 17 byte) fragments if ever seen */
    WDFCOMMONBUFFER PadBuffer;
    PUCHAR PadVa;
    u64 PadPa;

    ICE_TX_PACKET_CTX* PacketCtx;
    UINT32 NextToUse;
    UINT32 InFlightDescs;
    BOOLEAN Started;
} ICE_TXQUEUE, *PICE_TXQUEUE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(ICE_TXQUEUE, IceGetTxQueueContext);

EVT_NET_ADAPTER_CREATE_TXQUEUE EvtAdapterCreateTxQueue;
