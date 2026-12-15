// SPDX-License-Identifier: GPL-2.0-only
// Full WDDM 2.0 render + display miniport internal structures (Adreno 730 / K60).
#pragma once
#include "wddm.h"

#define K60_WDDM_TAG        0x5730364b /* 'K60W' */
#define K60_WDDM_NODES      2u         /* Node 0: 3D, Node 1: Copy */
#define K60_WDDM_SEGMENTS   2u         /* Seg 1: Shared Aperture, Seg 2: GOP Linear */
#define K60_SEG_APERTURE    1u
#define K60_SEG_GOP         2u
#define K60_APERTURE_BYTES  (1024ULL * 1024ULL * 1024ULL) /* 1 GB shared aperture */
#define K60_GOP_SEG_BASE    0xb8000000ULL
#define K60_GOP_SEG_BYTES   (40ULL * 1024ULL * 1024ULL)   /* 40 MB GOP window */
#define K60_DMA_BUF_SIZE    (64u * 1024u)
#define K60_PAGING_BUF_SIZE (64u * 1024u)
#define K60_ALLOC_LIST_MAX  64u
#define K60_PATCH_LIST_MAX  64u
#define K60_ALLOC_MAGIC     0x4130364b /* 'K60A' */
#define K60_CMD_MAGIC       0x4330364b /* 'K60C' */

typedef struct {
    UINT32 magic;
    UINT32 kind;       /* D3DKMDT_STANDARDALLOCATION_TYPE or 0 for private */
    UINT32 width;
    UINT32 height;
    UINT32 pitch;
    D3DDDIFORMAT format;
    UINT32 primary;
    UINT32 reserved;
} K60_ALLOC_DESC;

typedef struct {
    UINT32 magic;
    UINT32 opcode;     /* 1=map, 2=unmap, 3=transfer, 4=fill, 5=render, 6=present, 7=PTE, 8=TLB */
    UINT32 arg0;
    UINT32 arg1;
    UINT64 addr0;
    UINT64 addr1;
} K60_CMD_HEADER;

typedef struct {
    UINT32 magic;
    UINT32 openCount;
    K60_ALLOC_DESC desc;
    SIZE_T size;
    UINT32 segmentId;
    PHYSICAL_ADDRESS physAddr;
} K60_ALLOC;

typedef struct {
    UINT32 magic;
    UINT32 allocCount;
} K60_RESOURCE;

typedef struct {
    VOID *adapter;
    struct K60_PROCESS *process;
    UINT32 contextCount;
    UINT32 openAllocCount;
    BOOLEAN systemDevice;
} K60_DEVICE;

typedef struct K60_PROCESS {
    struct K60_PROCESS *next;
    HANDLE runtime;
    UINT64 root;
    UINT devices;
} K60_PROCESS;

typedef struct K60_CONTEXT {
    struct K60_CONTEXT *next;
    K60_DEVICE *device;
    UINT32 nodeOrdinal;
    UINT32 engineOrdinal;
    BOOLEAN systemContext;
} K60_CONTEXT;

typedef struct {
    UINT32 magic;
    D3DKMT_HANDLE kmtHandle;
    K60_DEVICE *device;
} K60_OPEN_ALLOC;
