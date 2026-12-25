// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "../power.h"

// Private ACPI OEM7, OEM table ID K60A730. One ACPI header, chip,
// CRC32, version, then a compact seven-record command DB. No MMIO.
#define A730_OEM_BYTES 2048u
#define A730_OEM_ID 0x374d454fu
int a730_export_power(const uint8_t *db, size_t n, uint8_t *out, size_t cap);
int a730_import_power(const uint8_t *table, size_t n, uint8_t *db, size_t cap);
