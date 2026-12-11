// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include "precomp.h"

EVT_WDF_DEVICE_D0_ENTRY EvtDeviceD0Entry;
EVT_WDF_DEVICE_D0_EXIT_PRE_INTERRUPTS_DISABLED EvtDeviceD0ExitPreInterruptsDisabled;
EVT_WDF_DEVICE_D0_EXIT EvtDeviceD0Exit;
VOID IceShutdownHardwareInD0(_In_ struct ICE_ADAPTER* adapter);
