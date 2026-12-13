// SPDX-License-Identifier: GPL-2.0-only
// Private WDDM adapter descriptor v1. Only an initialized backend may fill it.
#ifndef K60_DDI_CAPS_H
#define K60_DDI_CAPS_H
#include <stdint.h>
#define K60_CAPS_TAG 0x3036474bu
#define K60_CAP_D3D11 1u
#define K60_CAP_D3D12 2u
struct k60_caps {
    uint32_t tag, version, chip, api;
    uint64_t gmem, max_hz, va_start, va_size;
};
static inline int k60_has_caps(const struct k60_caps *c, unsigned api)
{
    return c && c->tag == K60_CAPS_TAG && c->version == 1 && c->chip == 0x07030002 &&
        c->gmem == 2097152 && (c->api & api) == api && c->max_hz &&
        c->va_start && c->va_size && !((c->va_start | c->va_size) & 4095) &&
        c->va_start + c->va_size > c->va_start;
}
#ifdef K60_USER_MODE
static inline int k60_open(const D3DDDI_ADAPTERCALLBACKS *cb, HANDLE handle,
                            unsigned api, struct k60_caps *caps)
{
    D3DDDICB_QUERYADAPTERINFO q = {caps, sizeof(*caps)};
    return cb && cb->pfnQueryAdapterInfoCb && handle &&
        SUCCEEDED(cb->pfnQueryAdapterInfoCb(handle, &q)) && k60_has_caps(caps, api);
}
#endif
#endif
