# SPDX-License-Identifier: BSD-2-Clause-Patent
# Synthetic block fixtures only. No real file systems, no physical disks.
from miniport import Mini, m, P, transfer, BUF, READ, WRITE, PAGE
from pathlib import Path
import sys, pefile
assert __debug__
dest = Path(sys.argv[1])
for v in (1,2):
    file = dest/f'model{v}.lun'
    with file.open('xb') as f:
        f.truncate(m.BS*m.LU)
        for block,data in m.outer().items(): m.put(f,block,data)
        if v==1:
            for l,data in m.tables(m.BOOT,m.BOOT_ID,[m.entry(m.ESP,m.EFI_ID,m.GAP,
                    m.BOOT-m.GAP-1,'K60BOOT')]).items(): m.put(f,m.USER+l,data)
        for l,data in (m.inner() if v==1 else m.system_tables()).items():
            m.put(f,m.WINDOW+l,data)
        start,count=(m.START,m.COUNT) if v==1 else (m.V2_START,m.V2_COUNT)
        for fat in [True,False]:
            s=bytearray(PAGE)
            s[11:14]=bytes([0,16,1]);s[510:512]=bytes([85,170])
            if fat:
                s[82:90]=b'FAT32   ';s[32:36]=P('<I',m.FAT_BLOCKS)
                m.put(f,(m.USER if v==1 else m.WINDOW)+m.GAP,s)
            else:
                s[3:11]=b'NTFS    ';s[40:48]=P('<Q',count-1)
                m.put(f,m.WINDOW+start,s)
        m.put(f,m.WINDOW-1,m.seal() if v==1 else m.system_seal())
pe=pefile.PE(sys.argv[2])
with file.open('r+b') as disk:
    def claim():
        a=Mini(pe,disk)
        a.v2=True
        return a
    a=claim()
    assert a.attach()
    assert a.io(bytes([37])+bytes(9),8,READ)==1
    assert bytes(a.u.mem_read(BUF,8))==P('>II',m.V2_DISK-1,PAGE)
    for lo,hi in [(m.GAP,m.BOOT-m.GAP),(m.V2_START,m.V2_START+m.V2_COUNT)]:
        for start,n,ok in [(lo,1,1),(hi-1,1,1),(lo-1,2,0),(hi-1,2,0),(hi,1,0),
                           (0,1,0),(m.V2_DISK-1,1,0),(0xffffffff,2,0)]:
            before=len(a.req)
            assert (a.io(transfer(42,start,n),n*PAGE,WRITE)==1)==bool(ok)
            if ok: assert a.req[-1][1]==start+m.WINDOW
            else: assert len(a.req)==before
    for block in (1,m.LU-1,m.WINDOW-1,m.WINDOW+1,m.WINDOW+2,m.WINDOW+m.V2_DISK-5,
                  m.WINDOW+m.V2_DISK-1,m.WINDOW+m.GAP+0,m.WINDOW+m.V2_START):
        pos=block*PAGE+(82 if block==m.WINDOW+m.GAP else 3)
        disk.seek(pos);x=disk.read(1)
        disk.seek(pos);disk.write(bytes([x[0]^1]));disk.flush()
        assert not claim().attach(),block
        disk.seek(pos);disk.write(x);disk.flush()
    assert claim().attach()
print('PASS v2 signed ARM64 128 GiB NTFS + ESP, MSR/GPT protection, 16 boundary cases, 9 corruptions')
