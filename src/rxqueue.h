// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include "precomp.h"
#include "adapter.h"

typedef struct ICE_RXQUEUE {
    ICE_ADAPTER* Adapter;
    NETPACKETQUEUE Queue;
    ULONG QueueId;
    u16 PfQueueId;

    NET_RING_COLLECTION const* Rings;
    NET_EXTENSION LogicalAddressExtension;

    WDFCOMMONBUFFER RxdBuffer;
    union ice_32b_rx_flex_desc* RxdBase;
    u64 RxdPa;
    UINT32 NumDesc;
    ULONG RxdBytes;
    BOOLEAN Started;
} ICE_RXQUEUE, *PICE_RXQUEUE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(ICE_RXQUEUE, IceGetRxQueueContext);

EVT_NET_ADAPTER_CREATE_RXQUEUE EvtAdapterCreateRxQueue;
