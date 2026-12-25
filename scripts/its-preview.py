"""Pixel comparison of the compiled 1440x3200 menu, including reads which stopped early."""
from pathlib import Path
import re,json,sys,struct,zlib,runpy
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_X30 as LR, UC_ARM64_REG_X0 as X0
work=Path(sys.argv[1])
emu=runpy.run_path('scripts/test-winpe-ddr16.py')
Arm,END=emu['Arm'],emu['END']
root=Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
src=Path('scripts/test-win11-wifi.py').read_text()
exec(src[src.index('def menu_frame('):src.index("plain=menu_frame(")])
def chunk(name,b):
    return struct.pack('>I',len(b))+name+b+struct.pack('>I',zlib.crc32(name+b))
def render(frame):
    rows=[]
    for y in range(150,780):
        raw=frame[y*5760:y*5760+5760]
        rgb=bytearray(4320)
        rgb[::3]=raw[2::4]
        rgb[1::3]=raw[1::4]
        rgb[2::3]=raw[::4]
        rows.append(bytes(1)+rgb)
    (work/'checks/simulated-header.png').write_bytes(bytes.fromhex('89504e470d0a1a0a')+chunk(b'IHDR',struct.pack('>2I5B',1440,len(rows),8,2,0,0,0))+chunk(b'IDAT',zlib.compress(b''.join(rows)))+chunk(b'IEND',b''))
font=Path('Mu_Basecore/MdeModulePkg/Application/BootManagerMenuApp/K60ModernMenu.h').read_text().split('mK60Font[95][5] = {')[1].split('};')[0]
cols=[int(x) for x in re.findall(r'\d+',font)]
assert len(cols)==475
cases=json.loads((work/'checks/its-rows.json').read_text())
plain=menu_frame('')
names=['hw','max','active','lateactive','owned','badpid','raz','abort','ones','wrongel','unmapped']
if 'quiet' in cases:
    names.extend(['quiet','mixed','overlap','no_mbis','short_gic','last_block','intid815','intid816'])
    names.extend([f'{kind}{n}' for kind in ('abort','ones') for n in range(33,38)])
for name in names:
    msg,*extra=cases[name]
    frame=menu_frame(msg,extra)
    expected=bytearray(plain)
    for y0,s in zip([382,310,346,442,482],[msg,*extra]):
        assert len(s)<=51
        color=bytes([238,211,34,0] if y0==382 else [243,237,230,0])
        for i,ch in enumerate(s):
            for j in range(5):
                val=cols[5*(ord(ch)-32)+j]
                for k in range(7):
                    if val>>k&1:
                        for row in range(4):
                            off=5760*(y0+4*k+row)+4*(100+24*i+4*j)
                            expected[off:off+16]=color*4
    assert frame==expected,(name,next((i//4%1440,i//5760,e,v) for i,(e,v) in enumerate(zip(expected,frame)) if e!=v))
    if name=='hw':render(frame)
    print('PASS',name,'5 rows exact, no extraneous pixels')
