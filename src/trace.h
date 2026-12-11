// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 Greg Williamson

#pragma once

#define ICE_LOG(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_INFO_LEVEL, "[icearm64] " fmt "\n", ##__VA_ARGS__)

#define ICE_ERR(fmt, ...) \
    DbgPrintEx(DPFLTR_IHVNETWORK_ID, DPFLTR_ERROR_LEVEL, "[icearm64:ERR] " fmt "\n", ##__VA_ARGS__)

#define GOTO_IF_NOT_NT_SUCCESS(label, status, expr) \
    do {                                            \
        (status) = (expr);                          \
        if (!NT_SUCCESS(status)) {                  \
            ICE_ERR("%s failed: 0x%08X", #expr, (status)); \
            goto label;                             \
        }                                           \
    } while (0)

#define GOTO_WITH_INSUFFICIENT_RESOURCES_IF_NULL(label, status, ptr) \
    do {                                                             \
        if ((ptr) == nullptr) {                                      \
            (status) = STATUS_INSUFFICIENT_RESOURCES;                \
            ICE_ERR("%s returned NULL", #ptr);                       \
            goto label;                                              \
        }                                                            \
    } while (0)
