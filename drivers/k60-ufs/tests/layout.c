// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <Library/K60UfsLayout.h>

int probe(k60_reader read_blocks, k60_byte *memory, k60_u64 blocks, unsigned size)
{
    return k60_validate((void *)0, read_blocks, memory, blocks, size);
}

int translate(k60_u64 start, k60_u32 count, int write, k60_u32 *physical)
{
    return k60_translate(start, count, write, physical);
}
