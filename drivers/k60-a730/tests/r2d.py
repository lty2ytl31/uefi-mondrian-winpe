# SPDX-License-Identifier: GPL-2.0-only
"""Strict packet decoder for the private 24x24 A7xx offscreen test."""
from struct import pack,unpack

COUNT = 32
END = 51+COUNT*16
BELLS = [10,12,23,END]
FRAME_BYTES = 32+24*24*4


def completion(seq):
    assert 0<seq<=0xffffffff
    return 1 if seq==0xffffffff else seq+1


def blit(m,data,seq):
    assert m.hold and len(data)==END-23
    assert data[:10]==(0x70268000,0x70460001,33,0x70460001,25,
                       0x408e0701,0x68,0x4088e501,0x80000000,0x70268000)
    assert data[10:20]==(0x488c0101,0,0x408c0001,0xf03080,0x48840001,0xf03080,
                         0x48b2d201,0x20000000,0x40a9bf01,0xf180)
    assert data[-8:]==(0x70460001,33,0x70268000,0x70460004,0x08000031,0x300040,0,completion(seq))
    scratch = m.translate(0,0x302000,write=True)
    assert m.translate(0,0x302fff,write=True)==scratch+4095
    assert all(m.word(scratch+4*i)==0x4b600000^i for i in range(1,1024))
    # Interpret the actual commands. No dependency on the scene or CPU verifier.
    for i in range(COUNT):
        w = data[20+16*i:36+16*i]
        assert (w[0],w[5],w[8])==(0x488c2c04,0x48840502,0x408c1704)
        assert w[9:]==(48,0x302100,0,2,0x702c0001,3,0x70268000)
        assert max(w[1:5])<=255 and w[4]==255
        left,top,right,bottom = w[6]&65535,w[6]>>16,w[7]&65535,w[7]>>16
        assert left<=right<24 and top<=bottom<24
        if m.case=='no-blit' or (m.case=='partial-image' and i==COUNT-1): continue
        for y in range(top,bottom+1):
            dst=m.translate(0,w[10]+y*(w[12]<<6)+left*4,write=True)
            m.u.mem_write(dst,bytes(w[1:5])*(right-left+1))
    m.packets = pack('<%dI'%len(data),*data)
    m.pixels = b''.join(bytes(m.u.mem_read(scratch+256+y*128,96)) for y in range(24))
    if m.case in ('hdr','padding','tail','pixel'):
        offset={'hdr':252,'padding':256+96,'tail':256+24*128,'pixel':256+4}[m.case]
        m.set(scratch+offset,0)
    if m.case=='image-gx': m.set(0x3d00000+4*0x1f8d0,3)
    if m.case=='image-cp': m.set(0x3d00000+4*0x821,1)
    if m.case=='image-smmu': m.set(m.alloc[10][0]+8,3)
    if m.case=='old-tag': m.set(scratch,0)
    if m.case!='image-timeout':
        m.set(m.translate(0,data[-3],write=True),seq if m.case=='image-stale' else data[-1])


def validate(raw,pixels,seq):
    assert len(raw)==FRAME_BYTES and raw[32:]==pixels
    h = 2166136261
    for c in pixels: h = ((h^c)*16777619)&0xffffffff
    assert unpack('<8I',raw[:32])==(1,24,24,37,seq,completion(seq),COUNT,h)
    assert len(set(pixels[i:i+4] for i in range(0,len(pixels),4)))>=16
