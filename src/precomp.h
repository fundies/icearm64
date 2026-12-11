// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <ntintsafe.h>
#include <ntstrsafe.h>
#include <netadaptercx.h>
#include <net/logicaladdress.h>
#include <net/virtualaddress.h>
#include <net/packet.h>
#include <net/ring.h>
#include <net/ringcollection.h>

#ifdef __cplusplus
extern "C" {
#endif

#pragma warning(push)
#pragma warning(disable: 4201 4214 4100 4127 4244 4245 4310 4389 4018)
#include "shared/ice_type.h"
#include "shared/ice_hw_autogen.h"
#include "shared/ice_common.h"
#include "shared/ice_controlq.h"
#include "shared/ice_switch.h"
#include "shared/ice_sched.h"
#include "shared/ice_vlan_mode.h"
#include "shared/ice_dcb.h"
#include "shared/ice_lan_tx_rx.h"
#pragma warning(pop)

#ifdef __cplusplus
}
#endif

#if defined(_M_ARM64)
#define ICE_DMA_WMB() __dmb(_ARM64_BARRIER_OSHST)
#define ICE_DMA_RMB() __dmb(_ARM64_BARRIER_OSHLD)
#define ICE_DMA_MB()  __dmb(_ARM64_BARRIER_SY)
#else
#define ICE_DMA_WMB() MemoryBarrier()
#define ICE_DMA_RMB() MemoryBarrier()
#define ICE_DMA_MB()  MemoryBarrier()
#endif
