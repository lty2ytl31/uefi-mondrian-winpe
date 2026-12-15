// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#ifndef DXGKDDI_INTERFACE_VERSION
#define DXGKDDI_INTERFACE_VERSION DXGKDDI_INTERFACE_VERSION_WDDM2_7
#endif
#include <ntifs.h>
#include <dispmprt.h>
#include <d3dkmddi.h>
#include "a730.h"
#include "../caps.h"

NTSTATUS A730AdapterCaps(const struct a730_state *backend, const struct k60_caps *caps,
                         const DXGKARG_QUERYADAPTERINFO *query);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730Resources(const DXGKRNL_INTERFACE *dx, uint32_t *missing);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730Firmware(const struct a730_blob *pinned, struct a730_fw *fw);

_IRQL_requires_(PASSIVE_LEVEL)
NTSTATUS A730Escape(const struct a730_state *backend, const DXGKARG_ESCAPE *args);

// Top-left physical scanout. Caller owns a disjoint, mapped linear BGRA
// buffer and serializes modesets. Source is the current complete desktop.
typedef struct {
    volatile UINT32 *pixels;
    SIZE_T bytes;
    UINT32 width, height, stride;
    D3DKMDT_VIDPN_PRESENT_PATH_ROTATION rotation;
} A730_SCANOUT;

NTSTATUS A730DesktopPresent(const A730_SCANOUT *screen,
                            const DXGKARG_PRESENT_DISPLAYONLY *present);

typedef struct {
    A730_SCANOUT screen;
    DXGK_DISPLAY_INFORMATION info;
    HANDLE handle;
    DXGKCB_UNMAP_MEMORY unmap;
    BOOLEAN quarantined;
} A730_POST;

// Private resident BO mappings. Submit must enforce the domain, wait for
// write completion and quarantine both mappings on ambiguous failure.
typedef struct {
    volatile UINT32 *upload;
    SIZE_T bytes;
    UINT64 src, dst;
    void *cookie;
    NTSTATUS (*submit)(void *,const UINT32 *,UINT32);
    BOOLEAN poisoned;
} A730_COPY;

NTSTATUS A730PostAcquireChecked(A730_POST *,const DXGKRNL_INTERFACE *,
                                 const CM_PARTIAL_RESOURCE_LIST *);
NTSTATUS A730PostAcquire(A730_POST *,const DXGKRNL_INTERFACE *);
NTSTATUS A730PostRelease(A730_POST *,DXGK_DISPLAY_INFORMATION *);
NTSTATUS A730PostPresent(A730_POST *,const DXGKARG_PRESENT_DISPLAYONLY *,A730_COPY *);
