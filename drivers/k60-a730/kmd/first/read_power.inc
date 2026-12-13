// SPDX-License-Identifier: GPL-2.0-only
// WDK 10.0.28000 wdm.h:29599-29617. Provider 'ACPI', little-endian
// table ID '7MEO'. Refuse ambiguous OEM signatures on a foreign platform.
struct snapshot {
    union { ULONG ids[A730_OEM_BYTES/4]; uint8_t table[A730_OEM_BYTES]; } data;
    uint8_t db[A730_DB_BYTES];
};
static NTSTATUS read_power(struct snapshot *s)
{
    const ULONG provider = 0x41435049;
    ULONG n = 0, hits = 0;
    NTSTATUS st = ExEnumerateSystemFirmwareTables(provider,s->data.ids,sizeof(s->data),&n);
    if (!NT_SUCCESS(st)) return st;
    if (n > sizeof(s->data) || n % sizeof(ULONG)) return STATUS_DEVICE_CONFIGURATION_ERROR;
    for (ULONG i = 0; i < n / sizeof(ULONG); i++)
        if (s->data.ids[i] == A730_OEM_ID) hits++;
    if (hits != 1) return STATUS_DEVICE_CONFIGURATION_ERROR;
    n = 0;
    st = ExGetSystemFirmwareTable(provider,A730_OEM_ID,s->data.table,sizeof(s->data),&n);
    if (!NT_SUCCESS(st)) return st;
    return a730_import_power(s->data.table,n,s->db,sizeof(s->db)) ?
           STATUS_SUCCESS : STATUS_DEVICE_CONFIGURATION_ERROR;
}
