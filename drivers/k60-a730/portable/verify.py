#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Inspect the finished ARM64 program, including every resource, without running it."""
from hashlib import sha256
from pathlib import Path
import sys
import pefile
import zlib
from pack import files, probe


def assets(pe):
    result = {}
    for kind in pe.DIRECTORY_ENTRY_RESOURCE.entries:
        for item in kind.directory.entries:
            langs = item.directory.entries
            if len(langs) != 1:
                raise ValueError('ambiguous resource')
            leaf = langs[0].data.struct
            result[kind.id,item.id] = pe.get_data(leaf.OffsetToData,leaf.Size)
    return result


def verify(work, path):
    pe = pefile.PE(str(path),fast_load=True)
    if (pe.FILE_HEADER.Machine != 0xaa64 or pe.OPTIONAL_HEADER.Subsystem != 2 or
            pe.FILE_HEADER.Characteristics & 0x2000 or not pe.OPTIONAL_HEADER.AddressOfEntryPoint):
        raise ValueError('expected an ARM64 GUI executable')
    pe.parse_data_directories(directories=[1,2,13])
    data = assets(pe)
    for title in ('K60 图形组件','检测图形','导出组件','校验组件'):
        if title.encode('utf-16le') not in data[5,10]:
            raise ValueError('missing localized dialog string: '+title)
    if not data[14,11] or not data[16,1] or b'asInvoker' not in data[24,1]:
        raise ValueError('icon, version or manifest')
    expected = files(work)
    if tuple(expected)[:2] != probe:
        raise ValueError('unexpected detector files')
    ids = {k for (kind,k) in data if kind == 10}
    if ids != set(range(101,101+len(expected))):
        raise ValueError('unexpected resource count')
    raw = path.read_bytes()
    for n,(name,original) in enumerate(expected.items(),101):
        d = zlib.decompressobj()
        output = d.decompress(data[10,n],len(original)+1)
        if output != original or not d.eof or d.unused_data or d.unconsumed_tail:
            raise ValueError('content mismatch: '+name)
        checksum = sha256(output).digest()
        if checksum not in raw or (name.replace('/','\\')+'\0').encode('utf-16le') not in raw:
            raise ValueError('missing index: '+name)
        print(checksum.hex(),name)
    print(f'ARM64 GUI verified. {len(expected)} resource files identical to inputs.')


if __name__ == '__main__':
    verify(*(Path(s) for s in sys.argv[1:]))
