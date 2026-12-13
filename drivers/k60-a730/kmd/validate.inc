// SPDX-License-Identifier: GPL-2.0-only
#include <bcrypt.h>
#include "digests.inc"

NTSTATUS A730Firmware(const struct a730_blob *pinned, struct a730_fw *fw)
{
    if (!fw) return STATUS_INVALID_PARAMETER;
    RtlZeroMemory(fw, sizeof(*fw));
    if (!pinned) return STATUS_INVALID_PARAMETER;
    // Kernel-owned read-only buffers must outlive fw. Verify the exact set
    // before constructing views. This does not replace PAS authentication.
    for (unsigned i = 0; i < IMAGE_COUNT; i++) {
        UCHAR digest[32];
        if (!pinned[i].p || !pinned[i].len || pinned[i].len > 1024 * 1024)
            return STATUS_INVALID_BUFFER_SIZE;
        NTSTATUS status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, NULL, 0,
            (PUCHAR)pinned[i].p, (ULONG)pinned[i].len, digest, sizeof(digest));
        if (!NT_SUCCESS(status)) return status;
        if (RtlCompareMemory(digest, digests[i], sizeof(digest)) != sizeof(digest))
            return STATUS_INVALID_IMAGE_HASH;
    }
    return a730_parse_fw(pinned, fw) ? STATUS_SUCCESS : STATUS_INVALID_IMAGE_FORMAT;
}
