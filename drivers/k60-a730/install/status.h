// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <stdint.h>

// Versioned read-only interface. Only scalars, never addresses or payloads.
static const GUID K60_INTERFACE =
    {0x16b8fa0e,0xf857,0x4a85,{0x90,0x60,0x46,0xa9,0x25,0xd7,0xec,0x56}};
#define K60_STATUS_IOCTL CTL_CODE(FILE_DEVICE_UNKNOWN,0x730+0x100,METHOD_BUFFERED,FILE_READ_ACCESS)
#define K60_ABI 0x07300003u
#define K60_MODEL 0x07030002u /* board target, not a live GPU register */
#define K60_BYTES (51u * 4096u)
#define K60_HWID L"ACPI\\K60G0730"
#define K60_SERVICE L"K60A730"
enum k60_state {
    K60_STAGED, K60_RESOURCES, K60_TABLE, K60_NO_OWNER,
    K60_REFUSED, K60_FAILED, K60_INITIALIZED, K60_QUARANTINE
};
struct k60_status {
    uint32_t abi, model, missing, memory_count, irq_count;
    uint32_t sqe_version, gmu_version, staged_bytes, power_status, prepared;
    uint32_t state, start_status, rail_step, rail_fault, rail_writes;
    uint32_t phase, fault, accepted, engine_writes, passed_fence;
};
_Static_assert(sizeof(struct k60_status) == 80, "wire layout");

#define K60_DIAG_IOCTL CTL_CODE(FILE_DEVICE_UNKNOWN,0x730+0x104,METHOD_BUFFERED,FILE_READ_ACCESS)
struct k60_diag {
    uint32_t abi, clock_phase, window, reg, observed, retain, rail_step, rail_fault;
    uint32_t scr0, id0, global_fault, verified;
};
#define K60_DIAG_V1_BYTES 32u
_Static_assert(sizeof(struct k60_diag) == 48, "diag layout");
