/* SPDX-License-Identifier: BSD-3-Clause */
/* Windows KMDF / ARM64 OS compatibility layer for Intel ice shared code */

#ifndef _ICE_OSDEP_H_
#define _ICE_OSDEP_H_

#pragma warning(push)
#pragma warning(disable: 4201 4214 4100 4127 4244 4245 4310 4389 4018)

#include <ntddk.h>
#include <wdf.h>
#include <ntstrsafe.h>
#include <intrin.h>

#ifndef __cplusplus
#ifndef bool
typedef BOOLEAN bool;
#define true TRUE
#define false FALSE
#endif
#endif

typedef UINT8  u8;
typedef UINT16 u16;
typedef UINT32 u32;
typedef UINT64 u64;
typedef INT8   s8;
typedef INT16  s16;
typedef INT32  s32;
typedef INT64  s64;

typedef UINT8  uint8_t;
typedef UINT16 uint16_t;
typedef UINT32 uint32_t;
typedef UINT64 uint64_t;
typedef INT8   int8_t;
typedef INT16  int16_t;
typedef INT32  int32_t;
typedef INT64  int64_t;

#define __le16 u16
#define __le32 u32
#define __le64 u64
#define __be16 u16
#define __be32 u32
#define __be64 u64

#define __unused
#define __invariant_only
#define __ALWAYS_UNUSED
#define STATIC static

#include "ice_alloc.h"

#define ICE_INTEL_VENDOR_ID 0x8086
#define ICE_STR_BUF_LEN 32
#define ICE_POOL_TAG 'E810'

#ifdef __cplusplus
extern "C" {
#endif

struct ice_hw;

/* Debug / logging */
void ice_debug(struct ice_hw *hw, u64 mask, const char *fmt, ...);
void ice_debug_array(struct ice_hw *hw, u64 mask, u32 rowsize,
                     u32 groupsize, u8 *buf, size_t len);
void ice_info_fwlog(struct ice_hw *hw, u32 rowsize, u32 groupsize,
                    u8 *buf, size_t len);
void ice_log_msg(struct ice_hw *hw, const char *level, const char *fmt, ...);

#define ice_info(_hw, _fmt, ...) ice_log_msg((_hw), "INFO", (_fmt), ##__VA_ARGS__)
#define ice_warn(_hw, _fmt, ...) ice_log_msg((_hw), "WARN", (_fmt), ##__VA_ARGS__)

#define DIVIDE_AND_ROUND_UP(n, d) (((n) + (d) - 1) / (d))
#define ROUND_UP(x, y) ((((x) + ((y) - 1)) / (y)) * (y))

/* MMIO accessors */
u32 rd32(struct ice_hw *hw, u32 reg);
u64 rd64(struct ice_hw *hw, u32 reg);
void wr32(struct ice_hw *hw, u32 reg, u32 val);
void wr64(struct ice_hw *hw, u32 reg, u64 val);

#define ice_flush(_hw) rd32((_hw), GLGEN_STAT)

/* Heap allocations (always zeroed, non-paged NX pool) */
static __inline void *
ice_malloc(struct ice_hw *hw, size_t size)
{
    void *ptr;
    UNREFERENCED_PARAMETER(hw);
    if (size == 0)
        size = 1;
    ptr = ExAllocatePool2(POOL_FLAG_NON_PAGED, size, ICE_POOL_TAG);
    return ptr;
}

static __inline void *
ice_calloc(struct ice_hw *hw, size_t count, size_t size)
{
    size_t total = count * size;
    if (count != 0 && total / count != size)
        return NULL;
    return ice_malloc(hw, total);
}

static __inline void *
ice_memdup(struct ice_hw *hw, const void *src, size_t size,
           enum ice_memcpy_type dir)
{
    void *dst;
    UNREFERENCED_PARAMETER(dir);
    dst = ice_malloc(hw, size);
    if (dst != NULL && src != NULL && size > 0)
        RtlCopyMemory(dst, src, size);
    return dst;
}

static __inline void
ice_free(struct ice_hw *hw, void *mem)
{
    UNREFERENCED_PARAMETER(hw);
    if (mem != NULL)
        ExFreePoolWithTag(mem, ICE_POOL_TAG);
}

#define ice_memset(addr, c, len, unused) memset((addr), (c), (len))
#define ice_memcpy(dst, src, len, unused) memcpy((dst), (src), (len))

/* Delays */
void ice_usec_delay(u32 time, bool sleep);
void ice_msec_delay(u32 time, bool sleep);
void ice_msec_pause(u32 time);
void ice_msec_spin(u32 time);

#ifndef UNREFERENCED_1PARAMETER
#define UNREFERENCED_1PARAMETER(_p) UNREFERENCED_PARAMETER(_p)
#define UNREFERENCED_2PARAMETER(_p, _q) do { UNREFERENCED_PARAMETER(_p); UNREFERENCED_PARAMETER(_q); } while (0)
#define UNREFERENCED_3PARAMETER(_p, _q, _r) do { UNREFERENCED_PARAMETER(_p); UNREFERENCED_PARAMETER(_q); UNREFERENCED_PARAMETER(_r); } while (0)
#define UNREFERENCED_4PARAMETER(_p, _q, _r, _s) do { UNREFERENCED_PARAMETER(_p); UNREFERENCED_PARAMETER(_q); UNREFERENCED_PARAMETER(_r); UNREFERENCED_PARAMETER(_s); } while (0)
#define UNREFERENCED_5PARAMETER(_p, _q, _r, _s, _t) do { UNREFERENCED_PARAMETER(_p); UNREFERENCED_PARAMETER(_q); UNREFERENCED_PARAMETER(_r); UNREFERENCED_PARAMETER(_s); UNREFERENCED_PARAMETER(_t); } while (0)
#endif

#define FIELD_SIZEOF(t, f) (sizeof(((t *)0)->f))
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#endif
#define MAKEMASK(_m, _s) ((_m) << (_s))

/* Standard circular doubly-linked list using Windows LIST_ENTRY */
#define LIST_HEAD_TYPE _LIST_ENTRY
#define LIST_ENTRY_TYPE _LIST_ENTRY

#define INIT_LIST_HEAD(head) InitializeListHead(head)
#define LIST_EMPTY(head) IsListEmpty(head)
#define LIST_ADD(entry, head) InsertHeadList((head), (entry))
#define LIST_ADD_TAIL(entry, head) InsertTailList((head), (entry))
#define LIST_DEL(entry) RemoveEntryList(entry)
#define LIST_ADD_AFTER(entry, elem) InsertHeadList((elem), (entry))

#define LIST_FIRST_ENTRY(head, type, member) \
    CONTAINING_RECORD((head)->Flink, type, member)
#define LIST_LAST_ENTRY(head, type, member) \
    CONTAINING_RECORD((head)->Blink, type, member)
#define LIST_NEXT_ENTRY(ptr, type, member) \
    CONTAINING_RECORD((ptr)->member.Flink, type, member)

static __inline void
ice_list_replace_init(PLIST_ENTRY old_head, PLIST_ENTRY new_head)
{
    if (IsListEmpty(old_head)) {
        InitializeListHead(new_head);
    } else {
        new_head->Flink = old_head->Flink;
        new_head->Blink = old_head->Blink;
        new_head->Flink->Blink = new_head;
        new_head->Blink->Flink = new_head;
        InitializeListHead(old_head);
    }
}
#define LIST_REPLACE_INIT(old_head, new_head) ice_list_replace_init((old_head), (new_head))

#define LIST_FOR_EACH_ENTRY(pos, head, type, member) \
    for ((pos) = CONTAINING_RECORD((head)->Flink, struct type, member); \
         &(pos)->member != (head); \
         (pos) = CONTAINING_RECORD((pos)->member.Flink, struct type, member))

#define LIST_FOR_EACH_ENTRY_SAFE(pos, n, head, type, member) \
    for ((pos) = CONTAINING_RECORD((head)->Flink, struct type, member), \
         (n) = CONTAINING_RECORD((pos)->member.Flink, struct type, member); \
         &(pos)->member != (head); \
         (pos) = (n), \
         (n) = CONTAINING_RECORD((n)->member.Flink, struct type, member))

/* Endianness (Windows ARM64 & x64 are always little-endian) */
#define NTOHS(x) RtlUshortByteSwap(x)
#define NTOHL(x) RtlUlongByteSwap(x)
#define HTONS(x) RtlUshortByteSwap(x)
#define HTONL(x) RtlUlongByteSwap(x)
#define LE16_TO_CPU(x) ((u16)(x))
#define LE32_TO_CPU(x) ((u32)(x))
#define LE64_TO_CPU(x) ((u64)(x))
#define CPU_TO_LE16(x) ((u16)(x))
#define CPU_TO_LE32(x) ((u32)(x))
#define CPU_TO_LE64(x) ((u64)(x))
#define CPU_TO_BE16(x) RtlUshortByteSwap(x)
#define CPU_TO_BE32(x) RtlUlongByteSwap(x)
#define htole16(x) ((u16)(x))
#define htole32(x) ((u32)(x))
#define htole64(x) ((u64)(x))
#define le16toh(x) ((u16)(x))
#define le32toh(x) ((u32)(x))
#define le64toh(x) ((u64)(x))

#define SNPRINTF _snprintf

/* Bit counting and log2 helpers */
static __inline int
ice_fls(u32 n)
{
    unsigned long idx;
    if (_BitScanReverse(&idx, n))
        return (int)(idx + 1);
    return 0;
}

static __inline int
ice_ilog2(u64 n)
{
    unsigned long idx;
    if (n == 0)
        return 0;
    if (_BitScanReverse64(&idx, n))
        return (int)idx;
    return 0;
}

static __inline bool
ice_is_pow2(u64 n)
{
    return (n != 0) && ((n & (n - 1)) == 0);
}

static __inline u32
ice_hweight32(u32 x)
{
    x = x - ((x >> 1) & 0x55555555U);
    x = (x & 0x33333333U) + ((x >> 2) & 0x33333333U);
    return (((x + (x >> 4)) & 0x0F0F0F0FU) * 0x01010101U) >> 24;
}

static __inline u32
ice_hweight64(u64 x)
{
    return ice_hweight32((u32)x) + ice_hweight32((u32)(x >> 32));
}

#define ice_hweight8(x)  ice_hweight32((u8)(x))
#define ice_hweight16(x) ice_hweight32((u16)(x))

/* DMA memory allocation backed by WDFCOMMONBUFFER (SMMU/IOMMU safe on ARM64) */
struct ice_dma_mem {
    void *va;
    u64 pa;
    size_t size;
    WDFCOMMONBUFFER common_buf;
};

void *ice_alloc_dma_mem(struct ice_hw *hw, struct ice_dma_mem *mem, u64 size);
void ice_free_dma_mem(struct ice_hw *hw, struct ice_dma_mem *mem);

/* Lock API: KMUTEX / spinlock hybrid — shared code can sleep while holding locks */
struct ice_lock {
    KMUTEX mutex;
    BOOLEAN initialized;
};

static __inline void
ice_init_lock(struct ice_lock *lock)
{
    KeInitializeMutex(&lock->mutex, 0);
    lock->initialized = TRUE;
}

static __inline void
ice_acquire_lock(struct ice_lock *lock)
{
    if (lock->initialized)
        KeWaitForSingleObject(&lock->mutex, Executive, KernelMode, FALSE, NULL);
}

static __inline void
ice_release_lock(struct ice_lock *lock)
{
    if (lock->initialized)
        KeReleaseMutex(&lock->mutex, FALSE);
}

static __inline void
ice_destroy_lock(struct ice_lock *lock)
{
    lock->initialized = FALSE;
}

#ifdef __cplusplus
}
#endif

#pragma warning(pop)

#endif /* _ICE_OSDEP_H_ */
