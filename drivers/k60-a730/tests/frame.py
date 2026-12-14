#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Compare the modeled kernel readback with a Vulkan draw and display the raw grid."""
from pathlib import Path
import hashlib
import struct
import sys
import zlib
import r2d

def check(snapshot,reference):
    generation, = struct.unpack_from('<I',snapshot,16)
    assert generation
    r2d.validate(snapshot,reference,generation)


def png(raw,scale=10):
    # Lossless integer grid of the original samples, no color conversion.
    def chunk(tag,body):
        return struct.pack('>I',len(body))+tag+body+struct.pack('>I',zlib.crc32(tag+body))
    rows = bytearray()
    for start in range(0,len(raw),96):
        rows.extend((b'\0'+b''.join(raw[i:i+4]*scale for i in range(start,start+96,4)))*scale)
    header=struct.pack('>2I5B',24*scale,24*scale,8,6,0,0,0)
    return (b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',header)+
            chunk(b'IDAT',zlib.compress(rows,9))+chunk(b'IEND',b''))


if __name__=='__main__':
    if not __debug__: sys.exit('Assertions required')
    frame,reference,out = map(Path,sys.argv[1:])
    raw = reference.read_bytes()
    snapshot = frame.read_bytes()
    check(snapshot,raw)
    for index in (0,4,8,12,16,20,24,28,32,33,34,35,len(snapshot)-1):
        damaged=bytearray(snapshot)
        damaged[index]^=1
        try: check(damaged,raw)
        except AssertionError: continue
        raise AssertionError('corruption not detected')
    out.write_bytes(png(raw))
    print('Vulkan reference and simulated SYS agree on 576 pixels. 13 corruption checks passed.')
    print('RGBA SHA-256',hashlib.sha256(raw).hexdigest())
