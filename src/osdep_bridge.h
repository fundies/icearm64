// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#include <ntddk.h>
#include <wdf.h>

#ifdef __cplusplus
extern "C" {
#endif

struct ice_hw;
WDFDMAENABLER IceOsdepGetDmaEnabler(struct ice_hw *hw);

#ifdef __cplusplus
}
#endif
