// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include "precomp.h"

#define ICE_MAX_INTERRUPTS    4
#define ICE_MAX_TX_QUEUES     1
#define ICE_MAX_RX_QUEUES     1
#define ICE_TX_RING_SIZE      512
#define ICE_RX_RING_SIZE      512
#define ICE_RX_BUF_SIZE       2048
#define ICE_MAX_FRAME_SIZE    1522
#define ICE_MAX_TX_FRAGS      8
#define ICE_MAX_MC_ADDRS      64

#define ICE_RX_ITR            0
#define ICE_TX_ITR            1
#define ICE_ITR_NONE          3

#define ICE_VSI_HANDLE_PF     0

struct ICE_ADAPTER;
struct ICE_INTERRUPT;

typedef struct _ICE_DEVICE {
    ICE_ADAPTER* Adapter;
} ICE_DEVICE, *PICE_DEVICE;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(ICE_DEVICE, IceGetDeviceContext);

typedef struct ICE_ADAPTER {
    NETADAPTER NetAdapter;
    WDFDEVICE WdfDevice;
    NETCONFIGURATION NetConfiguration;
    WDFSPINLOCK Lock;
    WDFDMAENABLER DmaEnabler;
    BUS_INTERFACE_STANDARD PciConfig;

    PVOID MmioBase;
    SIZE_T MmioSize;

    struct ice_hw Hw;
    BOOLEAN HwInitialized;
    BOOLEAN VsiCreated;
    u16 PfVsiHwNum;

    ICE_INTERRUPT* Interrupts[ICE_MAX_INTERRUPTS];
    ULONG InterruptCount;
    ULONG MsiInterruptCount;
    ULONG MiscVector;
    ULONG RxVector;
    ULONG TxVector;

    NETPACKETQUEUE TxQueue;
    NETPACKETQUEUE RxQueue;
    volatile LONG TxNotifyEnabled;
    volatile LONG RxNotifyEnabled;

    NET_ADAPTER_LINK_LAYER_ADDRESS PermanentAddress;
    NET_ADAPTER_LINK_LAYER_ADDRESS CurrentAddress;
    NET_PACKET_FILTER_FLAGS PacketFilterFlags;
    BOOLEAN PromiscEnabled;
    BOOLEAN AllMultiEnabled;
    UCHAR McAddrList[ICE_MAX_MC_ADDRS][ETH_ALEN];
    ULONG McAddrCount;

    WDFTIMER LinkTimer;
    WDFWORKITEM LinkWorkItem;
    BOOLEAN LinkUp;
    UINT64 LinkSpeedBps;
    volatile BOOLEAN AdapterStopping;
    volatile BOOLEAN InD0;

    /* Live diagnostics (updated by datapath/ISR, published every 2s to IceDiag/IceMacDiag) */
    volatile LONG TxSubmitted;
    volatile LONG TxCompleted;
    volatile LONG RxIndicated;
    volatile LONG RxDroppedCount;
    volatile LONG RxLastStatus0;
    volatile LONG RxLastL2Tag1;
    volatile LONG IrqRxCount;
    volatile LONG IrqTxCount;
    volatile LONG IrqMiscCount;
    volatile LONG LastOicr;
    UINT32 TxLastNextToUse;
    UINT32 TxLastInFlight;
    UINT32 TxLastPktLen;
    UINT32 TxLastFrags;
    UINT64 TxLastDescQw1;
    UINT64 TxLastBufAddr;
    int VlanModeRc;
    int UcastMacRc;
    int BcastMacRc;
    int DfltVsiRc;
    int LoopbackRc;
    BOOLEAN MacLoopback;
} ICE_ADAPTER, *PICE_ADAPTER;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(ICE_ADAPTER, IceGetAdapterContext);

NTSTATUS IceInitializeAdapterContext(
    _In_ ICE_ADAPTER* adapter,
    _In_ WDFDEVICE device,
    _In_ NETADAPTER netAdapter);

NTSTATUS IceAdapterStart(_In_ ICE_ADAPTER* adapter);
NTSTATUS IceInitializePfVsi(_In_ ICE_ADAPTER* adapter);
VOID IceDeinitPfVsi(_In_ ICE_ADAPTER* adapter);
VOID IceUpdateReceiveFilters(_In_ ICE_ADAPTER* adapter);
