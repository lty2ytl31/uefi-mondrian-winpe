"""Capture synthetic status rows from the linked GOP renderer for offline inspection."""
from pathlib import Path
import struct, sys, runpy, zlib
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_X30 as LR, UC_ARM64_REG_X0 as X0
emu = runpy.run_path('scripts/test-winpe-ddr16.py')
Arm, END = emu['Arm'], emu['END']
work=Path(sys.argv[1])
root=Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
src=Path('scripts/test-win11-wifi.py').read_text()
exec(src[src.index('def menu_frame('):src.index("plain=menu_frame(")])
def chunk(name,b):
    return struct.pack('>I',len(b))+name+b+struct.pack('>I',zlib.crc32(name+b))
rows=[]
for name in ('cap_photo','cap_long','abortcap50'):
    line=next(t for t in (work/'checks/wifi.log').read_text().splitlines() if t.startswith(name+' '))
    msg=line.split(' ',1)[1].split(' writes ')[0]
    print(name,msg)
    frame=menu_frame(msg)
    for y in range(368,424):
        raw=frame[y*5760:y*5760+5760]
        rgb=bytearray(4320)
        rgb[::3]=raw[2::4]
        rgb[1::3]=raw[1::4]
        rgb[2::3]=raw[::4]
        rows.append(bytes(1)+rgb)
(work/'checks/simulated-lines.png').write_bytes(bytes.fromhex('89504e470d0a1a0a')+chunk(b'IHDR',struct.pack('>2I5B',1440,len(rows),8,2,0,0,0))+chunk(b'IDAT',zlib.compress(b''.join(rows)))+chunk(b'IEND',b''))
