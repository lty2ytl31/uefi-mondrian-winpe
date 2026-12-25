"""Render actual linked ARM64 boot menu, check pixel bounds against independent font layout."""
from pathlib import Path
import runpy,sys,struct,re,zlib
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_X30 as LR, UC_ARM64_REG_X0 as X0
work=Path(sys.argv[1]);c=work/'checks'
emu=runpy.run_path('scripts/test-winpe-ddr16.py')
Arm,END=emu['Arm'],emu['END']
root=Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
src=Path('scripts/test-win11-wifi.py').read_text()
exec(src[src.index('def menu_frame('):src.index('plain=menu_frame(')])
a=Arm(next(root.rglob('DEBUG/BootManagerMenuApp.dll')))
for pages in (0,1,2,8):
    a.ptr(a.addr['mInventoryPages'],pages)
    pos=0
    for inc in [False,True]+[True]*9+[False]*9:
        a.uc.reg_write(LR,END)
        a.run(a.addr['InventoryScroll'],END,int(inc))
        pos=(pos+(1 if inc else -1))%max(1,pages)
        assert int.from_bytes(a.read(a.addr['mInventoryPage'],8),'little')==pos
    assert pos==0
print('PASS linked InventoryScroll 80 transitions')
msg='Wi-Fi M32/1/32- X- B64:00000004 P0 D0 C0002'
extra=['GIC D016B001F L1 M1 N31 ITS C80000000','ID 47000070 P30 T000000150003E731 D32 E8',
       'MBI 800-831 EN:00000000 PD:00000000 AC:00000000','CFG 800:00000000 816:00000000 BUSY:0000/0000']
font=Path('Mu_Basecore/MdeModulePkg/Application/BootManagerMenuApp/K60ModernMenu.h').read_text().split('mK60Font[95][5] = {')[1].split('};')[0]
cols=[int(x) for x in re.findall(r'\d+',font)]
assert len(cols)==475
def png(name,frame):
    def chunk(k,b):return struct.pack('>I',len(b))+k+b+struct.pack('>I',zlib.crc32(k+b))
    def line(row):
        rgb=bytearray(4320);rgb[::3]=row[2::4];rgb[1::3]=row[1::4];rgb[2::3]=row[::4]
        return b'\0'+rgb
    data=b''.join(line(frame[y*5760:(y+1)*5760]) for y in range(3200))
    (c/name).write_bytes(bytes.fromhex('89504e470d0a1a0a')+chunk(b'IHDR',struct.pack('>2I5B',1440,3200,8,2,0,0,0))+chunk(b'IDAT',zlib.compress(data))+chunk(b'IEND',b''))
base=menu_frame(msg,extra)
def footer(multi):
    buf=bytearray(base[2912*5760:])
    if multi:
        # Exact glyph raster of only the two altered labels. The rest must match.
        for x,n,text in ((600,4,'Page'),(912,6,'Menu')):
            for y in range(28):
                for dx in range(24*n):
                    i,j=divmod(dx,24)
                    bit=i<len(text) and j<20 and cols[(ord(text[i])-32)*5+j//4]>>(y//4)&1
                    k=(3042-2912+y)*5760+(x+dx)*4
                    buf[k:k+4]=bytes((158,148,139,0) if bit else (20,14,11,0))
    return bytes(buf)
for name in ('real','dense','broad','changed','fault','badcb','no-live','missing','wifi-bypass','wrong-bank'):
    data=(c/f'inventory-{name}.bin').read_bytes()
    count=int.from_bytes(data[:4],'little')
    lines=[data[4+i*104:4+(i+1)*104].decode('utf16').split(chr(0))[0] for i in range(139)]
    for page in range(count):
        frame=menu_frame(msg,extra,data,page)
        assert frame[:546*5760]==base[:546*5760] and frame[2912*5760:]==footer(count>1)
        expected=bytearray()
        def rgb(r,g,b):return bytes([b,g,r,0])
        accent=rgb(34,211,238)
        def row(text,color):
            assert len(text)<=51 and text.isascii()
            layer=bytearray(rgb(11,14,20)*(1440*44))
            for i,ch in enumerate(text):
                for j in range(5):
                    for k in range(7):
                        if cols[5*(ord(ch)-32)+j]>>k&1:
                            for dy in range(4):
                                off=5760*(4*k+dy)+4*(100+24*i+4*j)
                                layer[off:off+16]=color*4
            expected.extend(layer)
        row(lines[page],accent)
        for t in lines[8:11]:row(t,rgb(230,237,243))
        expected+=rgb(11,14,20)*(12*1440)
        row('IDX UDRW SID  MASK TYPE CBAR     CBA2R    SCTLR',rgb(139,148,158))
        for s in lines[11+16*page:27+16*page]:
            if not s:break
            ink=rgb(255,184,92) if s[4]=='?' else rgb(113,235,176) if s[4]=='U' else rgb(194,178,255) if s[5]=='D' else accent if s[6]=='R' or s[7]=='W' else rgb(255,255,255)
            row(s,ink)
        y=554+len(expected)//5760
        assert frame[554*5760:y*5760]==expected
        assert frame[y*5760+400:y*5760+5360]==rgb(33,38,45)*1240
        start=(y+44)*5760
        assert frame[start:start+240*5760]==base[546*5760:786*5760]
        print('PASS',name,page+1,'of',count,'exact panel pixels, untouched header, shifted card, exact mode footer')
        if name in ('real','dense','fault') and page==0:png('menu-'+name+'.png',frame)
# Drive the very same linked menu using a realistic list and a long list.
# HII string IDs are UINT16 and SelectItem is at byte 32 on this ABI.
drawer=src[src.index('def menu_frame('):src.index('plain=menu_frame(')]
drawer=drawer.replace('a.ptr(menu+8,1)','a.ptr(menu+8,len(labels));a.ptr(menu+32,selected)')
drawer=drawer.replace('    a.ptr(menu+256,1)',"""    for i,text in enumerate(labels):
        a.write(menu+256+i*2,struct.pack('<H',i+1))
        a.write(label+i*128,(text+chr(0)).encode('utf-16le'))""")
drawer=drawer.replace('label if pc==','label+(a.arg(1)-1)*128 if pc==')
drawer=drawer.replace("    a.write(label,'USB boot: K60'.encode('utf-16le'))", '')
exec(drawer)
for case,selected,n in [('real',0,4),('dense',0,4),('dense',9,10),('changed',1,4),('fault',2,4)]:
    labels=['Windows Boot Manager','Fastboot','Restart','Power off']+['UFS EFI Boot']*(n-4)
    snap=(c/f'inventory-{case}.bin').read_bytes()
    frame=menu_frame(msg,extra,snap,0)
    nrows=sum(snap[4+104*(11+i)]!=0 for i in range(16))
    y=554+12+44*(6+nrows)
    visible=min(n,(2816-y+40)//280)
    assert visible>=4 and frame[2912*5760:]==footer(case=="dense")
    for i in range(visible):
        off=(y+i*280+90)*5760+4*1240
        assert frame[off:off+4]==(rgb(29,78,216) if i==min(selected,visible-1) else rgb(22,27,34))
    print('PASS linked card viewport',case,'count',n,'selected',selected,'visible',visible)
    if case in ('real','dense') and not selected:png('preview-'+('sample' if case=='real' else 'maximum')+'.png',frame)
