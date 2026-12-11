// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include "precomp.h"
#include "adapter.h"

NTSTATUS IceLinkInitialize(_In_ ICE_ADAPTER* adapter);
VOID IceLinkStart(_In_ ICE_ADAPTER* adapter);
VOID IceLinkStop(_In_ ICE_ADAPTER* adapter, _In_ BOOLEAN flushWorkItem);
VOID IceLinkScheduleCheck(_In_ ICE_ADAPTER* adapter);
VOID IceCheckLinkStatus(_In_ ICE_ADAPTER* adapter);
