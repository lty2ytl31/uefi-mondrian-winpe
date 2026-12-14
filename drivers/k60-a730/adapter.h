// SPDX-License-Identifier: GPL-2.0-only
// K60 validation at the Mesa MSM/WDDM boundary. This file does not issue GPU commands.
#ifndef MONDRIAN_ADAPTER_H
#define MONDRIAN_ADAPTER_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <wchar.h>

#define K60_CHIP_ID    UINT64_C(0x07030002)
#define K60_GMEM_BYTES UINT64_C(0x200000)

// D3DKMT returns a registry path on some builds and an instance ID on others.
// Require complete enumerator and device tokens. Reject partial IDs and truncation.
static inline bool k60_pnp_match(const wchar_t *s, size_t cap)
{
    static const wchar_t id[] = L"ACPI\\K60G0730";
    size_t n = 0, len = sizeof(id) / sizeof(id[0]) - 1;
    if (!s) return false;
    while (n < cap && s[n]) ++n;
    if (n == cap) return false;
    for (size_t i = 0; i + len <= n; i++) {
        if (i && s[i-1] != L'\\') continue;
        size_t j = 0;
        for (; j < len; j++) {
            wchar_t c = s[i+j];
            if (c >= L'a' && c <= L'z') c -= L'a' - L'A';
            if (c != id[j]) break;
        }
        if (j == len && (i+j == n || s[i+j] == L'\\')) return true;
    }
    return false;
}

static inline bool k60_chip_id(uint64_t chip)
{
    // Mesa freedreno_devices.py also recognizes the no-speedbin form.
    return chip == K60_CHIP_ID || chip == (UINT64_C(0xffff00000000) | K60_CHIP_ID);
}

static inline bool k60_chip_match(uint64_t chip, uint64_t gmem)
{
    return k60_chip_id(chip) && gmem == K60_GMEM_BYTES;
}
#endif
