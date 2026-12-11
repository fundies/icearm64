// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#include "precomp.h"
#include "trace.h"
#include "adapter.h"
#include "link.h"

#define MBIT_PER_SEC 1000000ULL

static UINT64
IceDecodeLinkSpeedBps(u16 aqSpeed)
{
    if (aqSpeed & ICE_AQ_LINK_SPEED_100GB)   return 100000ULL * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_50GB)    return 50000ULL  * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_40GB)    return 40000ULL  * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_25GB)    return 25000ULL  * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_20GB)    return 20000ULL  * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_10GB)    return 10000ULL  * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_5GB)     return 5000ULL   * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_2500MB)  return 2500ULL   * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_1000MB)  return 1000ULL   * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_100MB)   return 100ULL    * MBIT_PER_SEC;
    if (aqSpeed & ICE_AQ_LINK_SPEED_10MB)    return 10ULL     * MBIT_PER_SEC;
    return 1000ULL * MBIT_PER_SEC;
}

static VOID
IceDrainAdminQueueEvents(
    _In_ ICE_ADAPTER* adapter)
{
    struct ice_hw* hw = &adapter->Hw;
    struct ice_rq_event_info event;
    u16 pending = 0;

    event.buf_len = ICE_AQ_MAX_BUF_LEN;
    event.msg_buf = (u8*)ice_malloc(hw, event.buf_len);
    if (event.msg_buf == nullptr)
        return;

    for (int i = 0; i < 16; i++) {
        int status = ice_clean_rq_elem(hw, &hw->adminq, &event, &pending);
        if (status == ICE_ERR_AQ_NO_WORK || status != 0)
            break;
        u16 opcode = LE16_TO_CPU(event.desc.opcode);
        if (opcode == ice_aqc_opc_get_link_status) {
            ICE_LOG("AdminQ link status event received");
        }
        if (pending == 0)
            break;
    }

    ice_free(hw, event.msg_buf);
}

VOID
IceCheckLinkStatus(
    _In_ ICE_ADAPTER* adapter)
{
    if (adapter->AdapterStopping || !adapter->InD0 || !adapter->HwInitialized || adapter->Hw.port_info == nullptr)
        return;

    struct ice_hw* hw = &adapter->Hw;
    IceDrainAdminQueueEvents(adapter);

    int status = ice_aq_get_link_info(hw->port_info, true, nullptr, nullptr);
    if (status != 0) {
        ICE_ERR("ice_aq_get_link_info failed: %d (aq=%d)", status, hw->adminq.sq_last_status);
        return;
    }

    struct ice_link_status* li = &hw->port_info->phy.link_info;
    BOOLEAN linkUp = (li->link_info & ICE_AQ_LINK_UP) != 0;
    UINT64 speedBps = linkUp ? IceDecodeLinkSpeedBps(li->link_speed) : 0;

    if (linkUp != adapter->LinkUp || speedBps != adapter->LinkSpeedBps) {
        if (adapter->AdapterStopping)
            return;

        adapter->LinkUp = linkUp;
        adapter->LinkSpeedBps = speedBps;

        if (linkUp) {
            ICE_LOG("LINK UP: %llu Mbps (aq_speed=0x%04X, link_info=0x%02X)",
                speedBps / MBIT_PER_SEC, li->link_speed, li->link_info);

            NET_ADAPTER_LINK_STATE linkState;
            NET_ADAPTER_LINK_STATE_INIT(
                &linkState,
                speedBps,
                MediaConnectStateConnected,
                MediaDuplexStateFull,
                NetAdapterPauseFunctionTypeUnsupported,
                NetAdapterAutoNegotiationFlagXmitLinkSpeedAutoNegotiated |
                NetAdapterAutoNegotiationFlagRcvLinkSpeedautoNegotiated |
                NetAdapterAutoNegotiationFlagDuplexAutoNegotiated);
            NetAdapterSetLinkState(adapter->NetAdapter, &linkState);
        } else {
            ICE_LOG("LINK DOWN (link_info=0x%02X)", li->link_info);

            NET_ADAPTER_LINK_STATE linkState;
            NET_ADAPTER_LINK_STATE_INIT_DISCONNECTED(&linkState);
            NetAdapterSetLinkState(adapter->NetAdapter, &linkState);
        }
    }

    /* Publish live HW & ring diagnostics to adapter registry key (IceDiag / IceMacDiag) */
    if (!adapter->AdapterStopping && adapter->InD0 && adapter->NetConfiguration != WDF_NO_HANDLE && KeGetCurrentIrql() == PASSIVE_LEVEL) {
        u32 txHead = rd32(hw, QTX_COMM_HEAD(0));
        u32 rxTail = rd32(hw, QRX_TAIL(0));
        u32 mdetPqm = rd32(hw, GL_MDET_TX_PQM);
        u32 mdetTclan = rd32(hw, GL_MDET_TX_TCLAN);
        u32 mdetTdpu = rd32(hw, GL_MDET_TX_TDPU);
        WCHAR diagBuf[340];
        if (NT_SUCCESS(RtlStringCbPrintfW(
                diagBuf, sizeof(diagBuf),
                L"v8.1 pf=%u vsi=%u link=%u txSub=%ld txCmp=%ld ntu=%lu head=0x%X inflt=%lu len=%lu frags=%lu rx=%ld rxT=%lu vec=%lu/%lu/%lu irq=%ld/%ld/%ld mdet=%X/%X/%X",
                hw->pf_id, adapter->PfVsiHwNum, adapter->LinkUp ? 1U : 0U,
                adapter->TxSubmitted, adapter->TxCompleted,
                adapter->TxLastNextToUse, txHead, adapter->TxLastInFlight,
                adapter->TxLastPktLen, adapter->TxLastFrags,
                adapter->RxIndicated, rxTail,
                adapter->MiscVector, adapter->RxVector, adapter->TxVector,
                adapter->IrqMiscCount, adapter->IrqRxCount, adapter->IrqTxCount,
                mdetPqm, mdetTclan, mdetTdpu))) {
            UNICODE_STRING valName, valStr;
            RtlInitUnicodeString(&valName, L"IceDiag");
            RtlInitUnicodeString(&valStr, diagBuf);
            (void)NetConfigurationAssignUnicodeString(adapter->NetConfiguration, &valName, &valStr);
        }

        u8 lp = hw->port_info->lport;
        u16 vn = adapter->PfVsiHwNum;
        u32 macTxB = rd32(hw, GLPRT_GOTCL(lp));
        u32 macTxU = rd32(hw, GLPRT_UPTCL(lp));
        u32 macTxM = rd32(hw, GLPRT_MPTCL(lp));
        u32 macTxBr = rd32(hw, GLPRT_BPTCL(lp));
        u32 macRxB = rd32(hw, GLPRT_GORCL(lp));
        u32 macRxU = rd32(hw, GLPRT_UPRCL(lp));
        u32 macRxM = rd32(hw, GLPRT_MPRCL(lp));
        u32 macRxBr = rd32(hw, GLPRT_BPRCL(lp));
        u32 macTdold = rd32(hw, GLPRT_TDOLD(lp));
        u32 macCrc = rd32(hw, GLPRT_CRCERRS(lp));
        u32 prtRdpc = rd32(hw, PRTRPB_RDPC);
        u32 vsiTxU = (vn <= GLV_UPTCL_MAX_INDEX) ? rd32(hw, GLV_UPTCL(vn)) : 0;
        u32 vsiTxM = (vn <= GLV_MPTCL_MAX_INDEX) ? rd32(hw, GLV_MPTCL(vn)) : 0;
        u32 vsiTxB = (vn <= GLV_BPTCL_MAX_INDEX) ? rd32(hw, GLV_BPTCL(vn)) : 0;
        u32 vsiTepc = (vn <= GLV_TEPC_MAX_INDEX) ? rd32(hw, GLV_TEPC(vn)) : 0;
        u32 vsiRxU = (vn <= GLV_UPRCL_MAX_INDEX) ? rd32(hw, GLV_UPRCL(vn)) : 0;
        u32 vsiRxM = (vn <= GLV_MPRCL_MAX_INDEX) ? rd32(hw, GLV_MPRCL(vn)) : 0;
        u32 vsiRxB = (vn <= GLV_BPRCL_MAX_INDEX) ? rd32(hw, GLV_BPRCL(vn)) : 0;
        u32 vsiRdpc = (vn <= GLV_RDPC_MAX_INDEX) ? rd32(hw, GLV_RDPC(vn)) : 0;

        WCHAR macBuf[416];
        if (NT_SUCCESS(RtlStringCbPrintfW(
                macBuf, sizeof(macBuf),
                L"lp=%u fltr=%d/%d/%d/%d lb=%u(%d) txB=%u txP=%u/%u/%u rxB=%u rxP=%u/%u/%u err=%u/%u/%u vTx=%u/%u/%u/%u vRx=%u/%u/%u/%u rxD=%ld tag=0x%X st0=0x%X",
                lp,
                adapter->VlanModeRc, adapter->UcastMacRc, adapter->BcastMacRc,
                adapter->DfltVsiRc,
                adapter->MacLoopback ? 1U : 0U, adapter->LoopbackRc,
                macTxB, macTxU, macTxM, macTxBr,
                macRxB, macRxU, macRxM, macRxBr,
                macTdold, macCrc, prtRdpc,
                vsiTxU, vsiTxM, vsiTxB, vsiTepc,
                vsiRxU, vsiRxM, vsiRxB, vsiRdpc,
                adapter->RxDroppedCount,
                (u32)adapter->RxLastL2Tag1,
                (u32)adapter->RxLastStatus0))) {
            UNICODE_STRING valName, valStr;
            RtlInitUnicodeString(&valName, L"IceMacDiag");
            RtlInitUnicodeString(&valStr, macBuf);
            (void)NetConfigurationAssignUnicodeString(adapter->NetConfiguration, &valName, &valStr);
        }
    }
}

static EVT_WDF_WORKITEM EvtLinkWorkItem;
static EVT_WDF_TIMER EvtLinkTimer;

_Use_decl_annotations_
static VOID
EvtLinkWorkItem(
    _In_ WDFWORKITEM workItem)
{
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(workItem);
    ICE_ADAPTER* adapter = IceGetDeviceContext(device)->Adapter;
    if (adapter != nullptr)
        IceCheckLinkStatus(adapter);
}

_Use_decl_annotations_
static VOID
EvtLinkTimer(
    _In_ WDFTIMER timer)
{
    WDFDEVICE device = (WDFDEVICE)WdfTimerGetParentObject(timer);
    ICE_ADAPTER* adapter = IceGetDeviceContext(device)->Adapter;
    if (adapter != nullptr && !adapter->AdapterStopping)
        IceLinkScheduleCheck(adapter);
}

NTSTATUS
IceLinkInitialize(
    _In_ ICE_ADAPTER* adapter)
{
    NTSTATUS status = STATUS_SUCCESS;

    WDF_OBJECT_ATTRIBUTES attrs;
    WDF_OBJECT_ATTRIBUTES_INIT(&attrs);
    attrs.ParentObject = adapter->WdfDevice;

    WDF_WORKITEM_CONFIG wiConfig;
    WDF_WORKITEM_CONFIG_INIT(&wiConfig, EvtLinkWorkItem);
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfWorkItemCreate(&wiConfig, &attrs, &adapter->LinkWorkItem));

    WDF_TIMER_CONFIG timerConfig;
    WDF_TIMER_CONFIG_INIT_PERIODIC(&timerConfig, EvtLinkTimer, 2000);
    GOTO_IF_NOT_NT_SUCCESS(Exit, status,
        WdfTimerCreate(&timerConfig, &attrs, &adapter->LinkTimer));

Exit:
    return status;
}

VOID
IceLinkScheduleCheck(
    _In_ ICE_ADAPTER* adapter)
{
    if (adapter->LinkWorkItem != WDF_NO_HANDLE && !adapter->AdapterStopping)
        WdfWorkItemEnqueue(adapter->LinkWorkItem);
}

VOID
IceLinkStart(
    _In_ ICE_ADAPTER* adapter)
{
    IceCheckLinkStatus(adapter);
    if (!adapter->LinkUp && adapter->HwInitialized && adapter->Hw.port_info != nullptr) {
        struct ice_link_status* li = &adapter->Hw.port_info->phy.link_info;
        if ((li->link_info & ICE_AQ_MEDIA_AVAILABLE) != 0) {
            int rc = ice_aq_set_link_restart_an(adapter->Hw.port_info, true, nullptr);
            ICE_LOG("ice_aq_set_link_restart_an(true) -> rc=%d (aq=%d)",
                rc, adapter->Hw.adminq.sq_last_status);
        }
    }
    if (adapter->LinkTimer != WDF_NO_HANDLE)
        WdfTimerStart(adapter->LinkTimer, WDF_REL_TIMEOUT_IN_MS(2000));
}

VOID
IceLinkStop(
    _In_ ICE_ADAPTER* adapter,
    _In_ BOOLEAN flushWorkItem)
{
    if (adapter->LinkTimer != WDF_NO_HANDLE)
        WdfTimerStop(adapter->LinkTimer, flushWorkItem);
    if (flushWorkItem && adapter->LinkWorkItem != WDF_NO_HANDLE)
        WdfWorkItemFlush(adapter->LinkWorkItem);
}
