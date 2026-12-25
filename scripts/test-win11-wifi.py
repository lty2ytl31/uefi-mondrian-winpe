#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Run linked CpuDxe + MondrianWifiDxe in Unicorn. Model only platform inputs."""
import runpy, sys, struct, subprocess, re
from pathlib import Path
import unicorn as uc
from unicorn.arm64_const import UC_ARM64_REG_PC as PC, UC_ARM64_REG_X30 as LR, UC_ARM64_REG_X0 as X0
import pefile

if not __debug__:
    raise RuntimeError("Enable assertions")
work = Path(sys.argv[1]).resolve()
root = Path('Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/AARCH64')
emu = runpy.run_path('scripts/test-winpe-ddr16.py')
hw = runpy.run_path('scripts/verify-winpe-hw.py')
Arm, BASE, END = emu['Arm'], emu['BASE'], emu['END']
cpu, wifi = [next(root.rglob('DEBUG/'+x+'.dll')) for x in ['ArmCpuDxe','MondrianWifiDxe']]
CB = 0x500000
sym = {k:v-BASE+CB for k,v in Arm(cpu).addr.items()}
cv = pefile.PE(str(cpu)).get_memory_mapped_image(ImageBase=CB)
ssdt = (root/'mondrian/Win11WifiAcpi/OUTPUT/Win11Wifi.aml').read_bytes()
_,fv = hw['payload'](work/'K60-Win11-USB-Install-boot_b.img')
for driver in ('MondrianWifiDxe','BdsDxe','BootManagerMenuApp','ArmCpuDxe','DxeCore'):
    pe=pefile.PE(str(next(root.rglob('DEBUG/'+driver+'.dll'))))
    code=next(s for s in pe.sections if s.Name.startswith(b'.text'))
    assert code.Misc_VirtualSize>0 and fv.count(code.get_data()[:code.Misc_VirtualSize])==1,driver
print("PASS packed ARM64 .text matches all five linked modules under test")
assert fv.count(ssdt)==1 and not sum(ssdt)%256 and b'PNP0A08' not in ssdt
phase2 = '--phase2' in sys.argv
hold = '--hold' in sys.argv
ep_only = '--bus1' in sys.argv
diag = '--caps' in sys.argv
ep_iort = '--ep-iort' in sys.argv
assert not diag or (ep_only and phase2 and not hold)
assert not ep_iort or (diag and '--no-iort' not in sys.argv)
no_iort = '--no-iort' in sys.argv or (ep_only and not ep_iort)
assert not hold or phase2
assert not no_iort or (phase2 and not hold)
if phase2:
    pci=(root/'mondrian/Win11PciAcpi/OUTPUT/Win11Pci.aml').read_bytes()
    assert fv.count(pci)==1 and not sum(pci)%256
    if not hold:(work/'acpi/PCI0.aml').write_bytes(pci)
acpi = work/'acpi'
(acpi/'WRC0.aml').write_bytes(ssdt)
cmd=r'evaluate \_SB.WRC0._HID;evaluate \_SB.WRC0._STA;evaluate \_SB.WRC0._CRS'
out=subprocess.check_output(['acpiexec','-b',cmd,*[x.name for x in sorted(acpi.glob('*.aml'))
    if x.name!='PCI0.aml' and x.read_bytes()[:4] in [b'DSDT',b'SSDT']]],cwd=acpi,stderr=subprocess.STDOUT,text=True)
(work/'checks/wifi-acpi.log').write_text(out)
assert 'ACPI Error' not in out and 'failed' not in out.lower() and '000000000000000F' in out
resources=[(0x1c00000,0x3000),(0x1c06000,8192),(0x60000000,8192),
           (0x60100000,1<<20),(0x60200000,1<<20),(0x60300000,0x3d00000)]
assert b''.join(struct.pack('<BHBII',134,9,1,x,y) for x,y in resources)+b'\x79\0' in ssdt
other=[(0xa600000,0x8000),(0x1d84000,0x15000),(0xf110000,0x6000),(0xf147000,4096),(0x17a20000,8192)]
regions=sorted(resources+other+list(struct.iter_unpack('<QQ',b''.join(
    (acpi/'SRAT.aml').read_bytes()[o+8:o+24] for o in range(204,804,40)))))
assert all(x+n<=y for (x,n),(y,_) in zip(regions,regions[1:]))
print("PASS packed WRC0 SSDT: motherboard reservations only, ACPI namespace and resource separation")
phy=Path('Platforms/Xiaomi/mondrianPkg/Drivers/MondrianWifiDxe/Qmp.h').read_text()
expect=[(0x1c06000+int(x,16),int(y,16)) for x,y in re.findall(r'\{(0x\w+), (0x\w+)\}',phy)]
assert len(expect)==79
if (work/'reference/phy-qcom-qmp-pcie.c').exists():
    assert subprocess.check_output([sys.executable,'scripts/wifi-qmp.py',work/'reference']).decode()==phy
G,P,Q,D,A,F,S,R,T=0x17b000,0x1c00000,0x1c06000,0x60000000,0x60001000,0x60100000,0x15000000,0x17a20000,0x17a21240
# An endpoint may ignore the device field in a received Type 0 request.
# Model the range comparator separately from the target's function decoder.
def type0_id(addr,limit):
    if addr > limit:return 0xffffffff  # successful miss, also test faults below
    return 0xffffffff if (addr>>12)&7 else 0x110317cb

if phase2:
    ids=range(F,F+0x100000,4096)
    assert [p for p in ids if type0_id(p,F+0xfffff)!=0xffffffff]==list(range(F,F+0x100000,32768))
    assert type0_id(0x60108000,F+0xfffff)==0x110317cb
    print('PASS reproduced 56bcf679 full CFG0 window: 60108000=110317CB, 32 mirrored Fn0 IDs')
def pin(n):return 0xf100000+4096*n
# GPIO number, original CFG, original IO, expected stage. A relinquished
# TLMM may retain FUNC_SEL and a stale OUT latch while the pad is low.
pins={
    'xo-egpio':(204,0x800,0,0),
    'xo-stale':(204,0xe04,2,0),
    'xo-idx9':(204,0x824,0,0),
    'xo-ap':(204,0x1800,0,0),
    'xo-noegpio':(204,0x400,0,0),
    'xo-qdss':(204,0x1804,0,3),
    'xo-unknown':(204,0x24,0,3),
    'xo-owner-failed':(204,0x800,0,4),
    'xo-race':(204,0x800,0,4),
    'xo-pad-race':(204,0x800,0,4),
    'abortxo':(204,0x800,0,4),
    'xo-high':(204,0xa00,1,3),
    'wlan-high':(80,0x200,2,3),
    'bt-high':(81,0x200,2,3),
    'perst-high':(94,0x201,2,3),
    'perst-input-high':(94,1,1,3),
    'bt-owned':(81,0x800,0,3),
    'clkreq-conflict':(95,8,0,3),
}
# Captured on 0bb80179 at 0x15080000. Other banks are synthetic.
IDLE=0x0a9f00e0
sctl_cases=dict(hw0bb=0,sctl0=0,sctl_other=0,sctl_shared=0,sctl_active=0,
                sctl_ttbr1=0,sctl_tcr=0,sctl_cbar=0,sctl_allbusy=19,sctl_ff=19,
                sctl_race=19,sctl_toggle=19,sctl_reject=19,sctl_rollback=20,
                sctl_ro=20,sctl_disable=20,sctl_restore=20,sctl_takeover=20,
                abortidle=19,abortenable=19,abortrestore=20)
# 11a4bc1e reported 0x400 at CB0. Model other banks separately.
fsr_bits={f'fsr_bit{i}':1<<i for i in (*range(9),11,29,30,31)}
fsr_bits.update(fsr_all=0xc00001fe,fsr_ff=0xffffffff)
quarantine=('fsr_sync','fsr_route','fsr_late','fsr_drain','fsr_postsync','abortfsrlate')
fsr_cases=dict(hw11a=0,fsr0=0,fmt32=0,fmt32long=0,fmt11=0,fmt_skip=0,fmt_shared=0,
               fmt_rollback=20,fmt_restore32=20,fmt_race=19,abortfsr=19,
               fsr_sync=19,fsr_route=19,fsr_late=20,fsr_drain=20,fsr_postsync=20,
               abortfsrlate=20,fmt_hyp=19,fmt_monc=19,fmt_irq=0,fmt_sbop=0,
               fmt_irqleak=19,fmt_badva=19,fmt_badwalk=19,fmt_badmair=19,fmt_stuckmair=19)
fsr_cases.update(dict.fromkeys(fsr_bits,19))
# Phase 2 read-back audit. Model the implementation-defined normalization
# of reserved TG1=00, inactive SCTLR fields, and callback-time changes.
TCR64=(2<<30)|(1<<23)|(32<<16)|(3<<12)|(1<<10)|(1<<8)|32
review=dict(tg1_4k=0,tg1_16k=0,tg1_64k=0,tg1_32=19,tg1_restore=20,
            tg1_wrong=19,tg0_wrong=19,t1sz_wrong=19,asid_wrong=19,pa_wrong=19,
            sep_wrong=19,cbar_vm=19,cbar_fb=19,cbar_bpsh=19,ttbr_asid=19,
            idle_attr=0,idle_restore=20,idle_irq=19,slow_sync=0,pci_status=0,
            cb_mse=20,cb_bme=20,cb_link=20,cb_window=20,cb_sid=20,cb_bus=20,
            cb_block=20,cb_drop=20,cb_status=0)
# 903195b2 captured CB5+0x10=0x38070. UBS, initial register
# contents and the states of other banks are synthetic.
tbi_ubs={f'tbi_ubs{i}':i for i in range(16)}
tbi_bad={f'tbi_bit{i}':1<<i for i in range(32) if i not in (5,6)}
tbi_cases=dict(hw903=0,tbi_rw=0,tbi64_rw=0,tbi_one=19,tbi_other=19,
               tbi_resize=19,tbi_tcr=19,tbi_sync=19,tbi_bound=19,tbi_acpi=20,
               tbi_restore=20,tbi_norm=20,tbi_oldbad=20,tbi_oldlate=20,
               aborttbi=19,aborttbiold=20)
tbi_cases.update({name:0 if i<=5 else 19 for name,i in tbi_ubs.items()})
tbi_cases.update(dict.fromkeys(tbi_bad,19))
tbi_stop=('tbi_oldbad','tbi_oldlate','aborttbiold')
# bc975e71: CB5+0x00 read 0x27 after requesting 0x1027.
# Keep the CB5 TBI, FORMAT, UFS/MDP and relocated ECAM model together.
hint_bad={f'hint_bit{i}':1<<i for i in (0,3,4,5,6,7,8,9,10,11,13,21,30,31)}
hint_cases=dict(hwbc=0,hint_sbop=0,hint_bypass=0,hint_rw=0,hint_oldone=19,
                hint_sync=19,hint_sync_rw=19,hint_bound=19,hint_acpi=20,
                hint_restore=20,hint_restore_rw=20,hint_restore_bad=20,
                hint_s2bypass=19,hint_s2index=19,hint_smr=19,hint_timeout=19,
                hint_s2_acpi=20,hint_tlbstatus=0,aborthint=19)
hint_cases.update(dict.fromkeys(hint_bad,19))
hint_rw=('hint_rw','hint_sync_rw','hint_restore_rw')
hint_stop=('hint_restore_bad','hint_timeout','hint_smr','hint_s2_acpi')
# Model raw PCI Type 0 DWORDs, never a BAR probe or a PCI write.
cap_default={4:1<<20,0x10:4,0x3c:0x1ff,0x34:0x40,0x40:0x5001,0x44:0,
             0x50:0x00887005,0x70:0x10}
photo='Wi-Fi M16/1/64- X- B64:00000004 P1 D0 C0002'
longest='Wi-Fi M32/32/64+ X2048 B64:FFFFFFFC P4 D3 C0002'
absent='Wi-Fi M- X- B32:00000000 P0 D- C0002'
cap_ok={
 'cap_photo':({},photo),
 'cap_long':({0x50:0x00db7005,0x70:0x07ff0011,0x44:3,0x10:0xfffffffc,0x3c:0x400},longest),
 'cap_32':({0x50:0x00370005,0x10:0x61000008,0x44:1},'Wi-Fi M8/8/32+ X- B32:61000008 P1 D1 C0002'),
 'cap_x':({0x40:0x40000011,0x10:1,0x3c:0},'Wi-Fi M- X1 BIO:00000001 P0 D- C0002'),
 'cap_end':({0x34:0xf8,0xf8:1,0xfc:2},'Wi-Fi M- X- B64:00000004 P1 D2 C0002'),
 'cap_unordered':({0x34:0x70,0x70:0x4010,0x50:0x00880005},photo),
 'cap_none':({4:0,0x34:0xffffffff},'Wi-Fi M- X- B64:00000004 P1 D- C0002'),
 'cap_48':({i:((i+4)&255)<<8|9 for i in range(64,256,4)},'Wi-Fi M- X- B64:00000004 P1 D- C0002'),
 'cap_mask64':({0x34:0xe8,0xe8:0x018a0005},'Wi-Fi M32/1/64- X- B64:00000004 P1 D- C0002')}
cap_bad=dict(cap_zero={0x34:0},cap_low={0x34:0x3c},cap_odd={0x34:0x41},cap_badnext={0x50:0x0088ff05},
             cap_loop={0x70:0x4010},cap_self={0x40:0x4009},cap_overlap={0x40:0x4401},
             cap_back={0x34:0x54,0x54:0x5009},cap_header={12:0x10000},cap_pin={0x3c:0x500},
             cap_mmc={0x50:0x000c0005},cap_mme={0x50:0x00460005},
             cap_pmtrunc={0x34:0xfc,0xfc:1},cap_xtrunc={0x34:0xf8,0xf8:17},
             cap_msitrunc={0x34:0xec,0xec:0x01880005},
             cap_dup_pm={0x70:1},cap_dup_msi={0x70:5},cap_dup_x={0x40:0x5011,0x50:17},
             cap_barff={16:0xffffffff},cap_ff={0x70:0xffffffff})
cap_abort={f'abortcap{p:02x}':p for p in (12,16,0x3c,0x34,0x40,0x44,0x50,0x70)}
cap_cases={**dict.fromkeys(cap_ok,0),**dict.fromkeys(cap_bad,26),**dict.fromkeys(cap_abort,26)}
its = '--its' in sys.argv
mbi = '--mbi' in sys.argv
if mbi:assert its
if its:assert diag and no_iort and not ep_iort
I=0x17140000
rd=[0x17180000+i*0x40000 for i in range(8)]
seqg=[0x17100004,I,I+4,I+0xffe8,I+8,*range(I+0x100,I+0x140,8),I+0x80,I+0x88,I+0x90,I]
seqg += [p for b in rd for p in [b+8,b]]
g32={0x17100004,I,I+4,I+0xffe8,*rd}
g64=set(seqg)-g32
gic_model={0x17100004:0x376041f,I:0x80000000,I+4:0x0400043b,I+0xffe8:0x3b,
           I+8:0x1000ffff1,I+0x100:0x0107000000000200,I+0x108:0x0407000000000200,
           I+0x80:0,I+0x88:0,I+0x90:0}
for cpu_index,base_addr in enumerate(rd):
    gic_model[base_addr+8]=(cpu_index<<40)|(cpu_index<<8)|1|(16 if cpu_index==7 else 0)
gic_ok=['GIC D0376041F L1 M0 N31 ITS C80000000',
        'ID 0400043B P3B T00000001000FFFF1 D32 E32',
        'B14000000 V00 HA000 Z8 CB0 W00000 R00000 S0',
        'RD PFF E00 A00 N00 L80 Q11 CA00']
mbi_addr=[0x17100164,0x17100264,0x17100364,0x17100cc8,0x17100ccc]
mbi_models={
    'quiet':(0,0,0,0,0),
    'mixed':(0x80000001,0x10000,0x8000,0x80000002,0x20000008),
    'overlap':(3,1,2,0xaaaaaaaa,0),
    'no_mbis':(0,)*5,'short_gic':(0,)*5,'last_block':(0,)*5,
}
for bit in range(32):
    sample=[0]*5
    sample[bit%3]=1<<bit
    sample[3+bit//16]=2<<(2*(bit%16))
    mbi_models[f'intid{800+bit}']=tuple(sample)
def mbi_text(v):
    en,pd,ac,c0,c1=v
    busy=en|pd|ac
    return [f'MBI 800-831 EN:{en:08X} PD:{pd:08X} AC:{ac:08X}',
            f'CFG 800:{c0:08X} 816:{c1:08X} BUSY:{busy&65535:04X}/{busy>>16:04X}']
if mbi:
    assert len(seqg)==33
    seqg+=mbi_addr
    g32.update(mbi_addr)
    # Match all fields captured on 019147d7. Only the five MBI values are new stimuli.
    gic_model.update({0x17100004:0x016b001f,I+4:0x47000070,I+0xffe8:0x30,
        I+8:0x150003e731,I+0x100:0x0107000000000000,I+0x108:0x0407000000000000,
        I+0x80:0x3800000000000400,**dict(zip(mbi_addr,(0,0,0,0xaaaaaaaa,0xaaaaaaaa)))})
    gic_ok=['GIC D016B001F L1 M1 N31 ITS C80000000',
            'ID 47000070 P30 T000000150003E731 D32 E8',
            'MBI 800-831 EN:00000000 PD:00000000 AC:00000000',
            'CFG 800:AAAAAAAA 816:AAAAAAAA BUSY:0000/0000']
screen_cases={}
inventory='--inventory' in sys.argv
invrecords={}
def check(case,stage,probe='normal',idx=-1,scenario='',inject=None,safety=''):
    filtered=[]
    captured=[]
    invregs={}
    observed=[]
    model=dict(gic_model)
    if probe=='active':model[I]=1
    if probe=='owned':model[I+0x138]=1<<63
    if probe=='badpid':model[I+0xffe8]=0
    if probe=='raz':model={0x17100004:0x1f}
    if probe=='max':
        model.update({0x17100004:0x3ffff,I:0,I+4:0x12345678,I+0xffe8:0x4a,I+8:0x800000000001c801,
            I+0x100:0x011f000000000200,I+0x80:0xffff01234567fc00,I+0x88:0xfffe0,I+0x90:0xfffe1,
            rd[3]+8:0,rd[2]:1,rd[7]+8:1})
    if mbi:
        if probe in mbi_models:model.update(zip(mbi_addr,mbi_models[probe]))
        if probe=='no_mbis':model[0x17100004]&=~(1<<16)
        if probe=='short_gic':model[0x17100004]-=7
        if probe=='last_block':model[0x17100004]-=6
        if probe=='max':model.update(zip(mbi_addr,(0xfefefefe,0x01010101,0x80000000,0xaaaaaaaa,0xaaaaaaaa)))
    elif probe=='hw':model[I+8]=0x000000000009ef71

    a=Arm(wifi)
    m=a.uc
    m.mem_map(CB,0x100000)
    a.write(CB,cv)
    perf=sym['mK60Perf']
    a.ptr(a.addr['Perf'],perf)
    bs,tab,hob,aml,ctx=0x301000,0x302000,0x303000,0x304000,0x305000
    a.ptr(a.addr['gBS'],bs)
    for ix,p in enumerate([bs+320,tab,bs+24,bs+32]):a.ptr(p,END+4+4*ix)
    pool=0x93200000
    live,freed,cache={},[],[]
    if phase2:
        m.mem_map(pool,6*4096)
        a.write(pool,bytes([0xff])*(6*4096))
        bridge=bytearray(pci)
        if case=='wrong_range':
            bridge[24]=1 if ep_only else 2
            bridge[9]=(bridge[9]-sum(bridge))&255
            assert not sum(bridge)%256
        a.write(aml+1024,bytes(bridge))
        for p,q in [(tab+8,END+20),(bs+40,END+24),(bs+48,END+32)]:a.ptr(p,q)
    a.write(aml,ssdt)
    db=0x80860000
    m.mem_map(db,0x20000)
    a.write(hob,struct.pack('<HHI16xIIQQHHI',3,48,0,5,0,db,0x10000 if case=='hob' else 0x20000,0xffff,8,0))
    a.write(db,struct.pack('<IIHHHH',1,0xc0330db,4,0,0,9))
    for i,key in enumerate(b'smpb10 smpb11 smpb12 smpe2 smpc1 ldoe7 ldob5 ldoc10 ldoc2'.split()):
        x=0 if case=='alias' and i==7 else i
        a.write(db+144+i*24,struct.pack('<8s8xI4x',key,0x40100+x*16))
    if case=='db':a.write(db+4,bytes(4))
    rev3=case=='v3'
    off,cmd=(32,52) if rev3 else (16,48)
    ctl=T+off+4
    regs={S:0x2b0406,S+32:0x4c017e18,S+0x800:0x800000e0,S+0xc00:0x10000,
          G+4:1,G+0x60:2,0x162008:0x2000,0x162000:4,R:0x30000 if rev3 else 0x20700,
          R+12:0x80008000,D:0x10017cb,D+0x34:0x70,D+0x70:0x420010,D+0x7c:0x43,
          D+0x80:0x20120000,F:0x110317cb,F+8:0x02800001,F+44:0x010817cb}
    if diag and (case in cap_cases or case=='hwbc'):
        config={**cap_default,**cap_ok.get(case,({},''))[0],**cap_bad.get(case,{})}
        if probe=='hw':config.update({0x50:0x000a7005,0x3c:0xff})
        regs.update({F+p:x for p,x in config.items()})
    for i in range(3):regs[R+0xd00+0x2a0*i+off+8]=1
    regs.update({'bypass':{S:0},'overlap':{S+0x800:0x80011c00},'bt':{pin(81)+4:1},
                 'warm':{G+4:1<<31},'phy':{Q+0x214:64},'busy':{ctl+8:1},
                 'active':{R+0xd04:4},'bme':{F+4:4},'wrong':{F:0x110417cb},
                 'badclass':{F+8:0},'caps':{D+0x70:0x7001},'rootdma':{D+4:4},
                 'down':{D+0x80:0},'gen1':{D+0x80:0x20110000},'speedup':{D+0x80:0x20110000},
                 'atu':{A+4:1<<31},'dflt':{S:2},'rail':{R+12:0},
                 'faultpair':{S:2,S+0x804:0x80011c00,S+0xc04:0x20000}}.get(case,{}))
    # SM8475 reports 75 implemented CBs in a 128-page aperture. The
    # translated stream at slot 2 is independent of the number of banks.
    id1=dict(old128=0x60080080,stage2=0x604a004b,allstage2=0x604b004b,
             badstage2=0x604c004b,empty=0x60000000,largelayout=0x60000081,
             wrongpage=0xe000004b,wrongshift=0x5000004b,small=0x60000001,
             id1ff=0xffffffff,layout=0).get(case,0x6000004b)
    id2=dict(min4k=0x1000,multigranule=0xf555,nofmt=0,otherfmt=0x6322,
             id2ff=0xffffffff).get(case,0x1322)
    if case in tbi_cases or case in hint_cases:
        id2=0x1022|(tbi_ubs.get(case,15 if case=='tbi64_rw' else 5)<<8)
    if scenario=='first':id1=0x6001004b
    total=id1&255
    first=(id1>>16)&255
    chosen=dict(old128=127,skipref=73,skipbusy=73,skipttbr=73,skipfsr=73,
                fsr0=0,fmt_skip=73,fmt_shared=72,shared=72,small=0,sctl_shared=72,sctl0=0,sctl_active=73,
                sctl_ttbr1=73,sctl_tcr=73,sctl_cbar=73).get(case,74)
    if case in tbi_cases or case in hint_cases:chosen=5
    bank=S+0x80000+4096*chosen
    cbar=S+0x1000+4*chosen
    mode=cbar+0x800
    if phase2:
        regs.update({S+0x24:id1,S+0x28:id2,cbar:0x100ff,
                     S+0x808:0x80000301,S+0xc08:2,D+8:0xff000000,D+0x24:0x10001})
        regs.update({'own':{A+0x204:1<<31},'bridge':{D+8:0},'blocked':{P:1<<26},
                     'bankbusy':{bank:1},'nofree':{cbar:0},
                     'bankref':{S+0xc08:74},'sync':{bank+0x7f4:1},
                     'badref':{S+0xc08:75},'skipref':{S+0xc08:74,S+0x1128:0x100ff},
                     'skipbusy':{S+0xca000:1,S+0x1128:0x100ff},
                     'skipttbr':{S+0xca020:0x91000000,S+0x1128:0x100ff},
                     'skipfsr':{S+0xca058:0x402,S+0x1128:0x100ff},
                     'small':{S+0xc08:0x10000},
                     'shared':{S+0xc00:74,S+0xc08:73,S+0x1128:0x100ff,S+0x1124:0x100ff}
                     }.get(case,{}))
    if case in sctl_cases:
        for i in range(75):regs[S+0x80000+4096*i]=IDLE
        regs.update({mode:0,bank+0x10:0x18000,bank+0x38:0x3300})
        if case=='hw0bb':
            for i in range(75):regs[S+0x1000+4*i]=0x100ff
        if case=='sctl_shared':
            # SEC protects MDP 0x2800 and UFS 0xe0. Both may use M=0.
            regs.update({S+0xc00:74,S+0x808:0x80002800,S+0xc08:73,
                         S+0x1128:0x100ff,S+0x1124:0x100ff})
        if case=='sctl_other':regs[bank]=0x180
        if case in ('sctl_active','sctl_ttbr1','sctl_tcr','sctl_cbar'):
            regs[S+0x1128]=0x100ff
            x,y={'sctl_active':(S+0xca000,IDLE|1),'sctl_ttbr1':(S+0xca02c,1),
                 'sctl_tcr':(S+0xca030,0x20),'sctl_cbar':(S+0x1128,0x10001)}[case]
            regs[x]=y
        if case=='sctl_ff':regs[bank]=0xffffffff
        if case=='sctl_allbusy':regs[bank]=IDLE|1
    fsr=bank+0x58
    if case in fsr_cases:
        for i in range(75):
            base=S+0x80000+4096*i
            regs.update({base:IDLE,base+0x58:0x400,S+0x1800+4*i:1})
            if case in ('hw11a','fmt_shared','fmt_skip'):regs[S+0x1000+4*i]=0x100ff
        regs.update({bank+0x10:0x18000,bank+0x38:0x3300})
        if case in fsr_bits:regs[fsr]|=fsr_bits[case]
        if case=='fmt_skip':regs[S+0xca058]=0x40000402
        if case=='fmt_shared':
            regs.update({S+0xc00:74,S+0x808:0x80002800,S+0xc08:73})
        if case in ('fmt32','fmt32long','fmt_restore32'):
            regs[mode]=0
            regs[fsr]=0x200 if case=='fmt32long' else 0
        if case=='fmt11':regs[fsr]=0x600
        if case=='fmt_hyp':regs[cbar]|=0x400
        if case=='fmt_monc':regs[mode]|=2
        if case=='fmt_irq':regs[cbar]|=chosen<<24
    if case in review:
        regs.update({mode:1,bank:IDLE,fsr:0x400})
        if case.startswith('tg1_'):
            regs[bank+0x30]=dict(tg1_16k=1,tg1_64k=3).get(case,2)<<30
        if case=='tg1_32':regs[mode]=0
    tcr2=bank+0x10
    if case in tbi_cases or case in hint_cases:
        assert tcr2==0x15085010
        regs.update({mode:1,bank:IDLE,fsr:0x400,tcr2:0x18060})
        if case=='tbi_norm':regs[tcr2]=0x18000
        if case in ('hint_oldone','hint_restore_rw'):regs[bank]|=0x1000
        if case=='hint_tlbstatus':regs[bank+0x7f4]=0x100
        if case=='hw903' or case in hint_cases:
            regs.update({S+0xc00:74,S+0x808:0x80002800,S+0xc08:73,
                         S+0x1128:0x100ff,S+0x1124:0x100ff})
    if safety:
        assert case=='hwbc' and inventory and chosen==5
        if safety=='ufs-duplicate':regs.update({S+0x810:0x800000e0,S+0xc10:74})
        if safety=='ufs-fault':regs[S+0xc00]=0x20000
        if safety=='ufs-mask':regs[S+0x800]=0x800100e0
        if safety=='late-s2':regs[S+0xc04]=0x200ff
        if safety=='late-smr':regs[S+0x804]=0x1c01
    if scenario:
        assert inventory and case=='hwbc' and probe=='hw'
        if scenario=='dense':
            regs[S+32]=0x4c017e80
        elif scenario=='real':
            regs[S+32]=0x4c017e78
        invregs.update({S+60:0x23,S+0x808:0x84022800,S+0x80c:0x80001c00,S+0xc0c:0x20000,
                        S+0x810:0x80001234,S+0xc10:0x100ff,S+0x814:0x80002801,S+0xc14:73})
        if scenario=='dense':
            for ix in range(128):
                if ix==1:continue
                invregs[S+0x800+4*ix]=0x80000000|ix
                invregs[S+0xc00+4*ix]=ix%75
        if scenario=='no-live':invregs.update({S+0x800+4*i:0 for i in range(24)})
        if scenario=='missing':invregs[S+0x804]=0
        if scenario=='wifi-bypass':invregs[S+0xc04]=0x10005
        if scenario=='wrong-bank':invregs[S+0xc04]=4
        if scenario=='badcb':invregs[S+0xc00]=75
        if scenario=='reserved':invregs[S+0xc00]=0x30000
        if scenario=='broad':invregs[S+0x810]=0xffff1234
        if scenario=='changed':invregs[S+32]=0x4c017e81
        if scenario=='ext':invregs[S]=regs[S]|8
        if scenario=='badlayout':invregs[S+36]=0x7000004b
        if scenario=='first':invregs[S+36]=0x6001004b;invregs[S+0xc00]=0
        if scenario=='drift1':invregs[S+36]=0x6000004a
        if scenario=='drift2':invregs[S+40]=id2^1
        if scenario=='bad4k':invregs[S+40]=0
    saved={p:regs.get(p,0) for p in (bank,cbar,mode,bank+0x10,bank+0x20,bank+0x24,
                                     bank+0x28,bank+0x2c,bank+0x30,bank+0x38,bank+0x58)}
    if case in pins:
        n,orig,io,_=pins[case]
        regs[pin(n)]=orig
        regs[pin(n)+4]=io
    original={x:regs.get(x,0) for x in (S+0x800,S+0xc00,S+0x804,S+0xc04,S+0x808,S+0xc08)}
    writes,reads,tables,votes,par,aborts=[],[],[],[],[0],[]
    def hook(addr,cb):
        m.hook_add(uc.UC_HOOK_CODE,cb,begin=addr,end=addr)
    def ret(v):
        m.reg_write(X0,v)
        m.reg_write(PC,m.reg_read(LR))
    delays=[]
    def service(mu,pc,size,user):
        x,y,z=[a.arg(i) for i in range(3)]
        if pc==a.addr['MicroSecondDelay']:
            delays.append(x)
            if x==100000 and regs.get(A+4,0)&(1<<31):
                if case=='downgrade':regs[D+0x80]=0x20110000
                if case=='sidchange':regs[S]=2
            if case=='late' and x==10 and delays.count(10)==1002:
                regs[ctl+4]=1;regs[T+cmd+12]=0x10100;regs[R+0xd04]=4
        if pc==END+4:a.ptr(z,tab)
        if pc==END+8:
            data=a.read(y,z)
            assert not sum(data)%256
            tables.append(data)
            if phase2:
                if (case=='mcfg' and data[:4]==b'MCFG' or case=='iort' and data[:4]==b'IORT'
                    or case in ('pci','uninstall','rollbackpci','sctl_rollback','sctl_ro','sctl_disable','sctl_restore','abortrestore','fmt_rollback','fmt_restore32','fsr_drain','fsr_postsync') and data==pci):return ret(1<<63)
                if data==pci and safety.startswith('late-'):
                    return ret(1<<63)
                if data==pci:
                    # Simulated protocol notification after installing PCI0.
                    changes={'cb_mse':(D+4,0),'cb_bme':(F+4,4),'cb_status':(F+4,0x80000),
                             'cb_link':(D+0x80,0),'cb_window':(D+0x20,0),
                             'cb_sid':(P+0x2c00,1),'cb_bus':(D+0x18,0),
                             'cb_block':(P,0),'cb_drop':(D+0x80,0)}
                    if case in changes:
                        target,value=changes[case]
                        regs[target]=value
                    if case=='tbi_acpi':regs[tcr2]^=0x60
                    if case=='hint_acpi':regs[bank]^=0x1000
                    if case=='hint_s2_acpi':regs[S+0xc04]^=1
                    if case.startswith('hint_restore'):return ret(1<<63)
                    if case in ('tg1_restore','idle_restore','tbi_restore','tbi_norm',*tbi_stop):return ret(1<<63)
                live[len(tables)]=data
                a.ptr(a.arg(3),len(tables))
            if case=='acpi' and data[:4]==b'SSDT':return ret(1<<63)
        if phase2:
            if pc==END+20:
                if case=='cb_drop' and live[y]==pci:return ret(1<<63)
                if case=='uninstall' and live[y][:4]==(b'MCFG' if no_iort else b'IORT'):return ret(1<<63)
                del live[y]
            if pc==END+24:
                assert (x,y,z)==(1,0,6)
                if case=='oom':return ret(1<<63)
                if case=='sctl_race':regs[bank]|=1
                if case=='sctl_toggle':regs[bank]^=0x100
                if case=='tbi_resize':regs[S+0x28]=0x1322
                if case=='racebank':regs[S+0xc08]=chosen
                if case=='fmt_race':regs[fsr]|=2
                if case=='racecb':regs[bank+0x20]=0x81234000
                a.ptr(a.arg(3),pool)
            if pc==END+32:
                assert (x,y)==(pool,6)
                freed.append(x)
            if not hold and pc==a.addr['FetchBridge']:a.ptr(x,aml+1024);a.ptr(y,len(pci))
            if pc==a.addr['ArmCacheInfo']:return ret(4<<16)
            if pc==a.addr['ArmCleanDataCacheEntryByMVA']:cache.append(x)
        if pc==END+12:return ret(4)
        if pc==END+16:assert x==4
        if pc==a.addr['FetchBoardResources']:a.ptr(x,aml);a.ptr(y,len(ssdt))
        if pc==a.addr['GetHobList']:return ret(hob)
        ret(0)
    for pc in [END+4,END+8,END+12,END+16]+[a.addr[x] for x in ('FetchBoardResources','FreePool','MicroSecondDelay','GetHobList')]:
        hook(pc,service)
    if phase2:
        if not hold:hook(a.addr['FetchBridge'],service)
        for pc in [END+20,END+24,END+32,a.addr['ArmCacheInfo'],a.addr['ArmCleanDataCacheEntryByMVA']]:hook(pc,service)
    def sysreg(mu,pc,size,user):
        op=struct.unpack('<I',a.read(pc,4))[0]
        code=op&~31
        testing=its and tables and tables[-1][:4]==b'KWFI'
        if code==0xd5384240:v=8 if testing and probe=='wrongel' else 4
        elif code==0xd538c000:v=0 if testing and probe=='wrongvbar' else sym['ExceptionHandlersStart']
        elif code==0xd5387400:
            v=1 if case=='unmapped' else par[0]
            if testing:v={'normalmem':v|(255<<56),'wrongpa':v+4096,'unmapped':1}.get(probe,v)
        else:
            par[0]=a.arg(op&31)&~4095
            v=None
        if v is not None:mu.reg_write(X0+(op&31),v)
        mu.reg_write(PC,pc+4)
    for pc in range(sym['K60Mapped'],sym['K60Mapped']+256,4):
        if struct.unpack('<I',a.read(pc,4))[0]&~31 in (0xd5384240,0xd538c000,0xd5387400,0xd5087800,0xd5087820,0xd5187400):
            hook(pc,sysreg)
    # Local register decode takes priority over the outbound blocker on
    # the actual 3e3a6067 boot. Decoding follows the PARF base, not an
    # assumed blanket return of ~0 on bus zero.
    park=0x60201000
    local=case in ('hw3e','aliasatu','stuck','badpark','oldalias','abortaltd','abortmove',
                   'midalias','reverr','rollback','epalias','partial','mismatch','rollbackpci')
    local |= case in ('hw56','limit','widen','ignore','middle','lastdev','tail','firsttail',
                     'latealias','abortlate','abortlast','zeroep','fn7')
    local |= case in hint_cases or case in tbi_cases or case in sctl_cases or case in fsr_cases or case in review
    local |= case in cap_cases
    local |= case in ('hwb53','shared','skipbusy','old128')
    scanned=set()
    bus1=[[],[]]
    def mmio(mu,pc,size,user):
        p,v=a.arg(0),a.arg(1)&0xffffffff
        wr=pc==sym['RcStore']
        if pc==END+28:
            saved_lr,addr=aborts[-1]
            assert int.from_bytes(a.read(ctx+0x300,8),'little')==addr+4
            mu.reg_write(LR,saved_lr)
            return ret(0)
        late=bool(regs.get(D+4,0)&2)
        badread=(case=='abortlate' and late and p==F+0x8000 or
                 case=='abortlast' and p==F+0xffffc)
        if S+0x1000<=p<S+0x2000 or S+0x80000<=p<S+0x100000:
            ix=(p-S-0x80000)//4096 if p>=S+0x80000 else ((p-S)&0x7ff)//4
            # Diagnostic reads include referenced S2-only banks. RC access still requires a stage-1 bank.
            assert id1>>28==6 and 0<=ix<total<=128 and id2&4096 and id2!=0xffffffff
            if ix<first:assert inventory and pc==sym["ItsLoad32"] and not wr and tables[-1][:4]==b"KWFI"
        badread |= case=='aborthint' and p==bank and not wr and regs[bank]==0x27
        badread |= p==fsr and (case=='abortfsr' or case=='abortfsrlate' and (D+4,2) in writes)
        badread |= p==tcr2 and wr and ((case=='aborttbi' and v==0x38010) or
                                        (case=='aborttbiold' and v==0x18060))
        badread |= case=='abortid2' and p==S+0x28 or case=='abortcbar' and p==cbar
        badread |= p==bank and (case=='abortidle' and not wr or
                              case=='abortenable' and wr and v==0x1027 or
                              case=='abortrestore' and wr and v==IDLE)
        if diag and F<=p<F+4096:
            assert not wr and not p%4 and p<F+256
        badread |= case in cap_abort and p==F+cap_abort[case]
        if inventory and pc==sym['ItsLoad32'] and S<=p<S+0x100000:
            assert not wr and tables[-1][:4]==b'KWFI' and not p%4
            off=p-S
            assert off in (0,32,36,40,60) or any(0<=off-b<4*(regs[S+32]&255) for b in (0x800,0xc00)) or any(0<=off-b<4*total for b in (0x1000,0x1800)) or (off>=0x80000 and not off%4096 and off<0x80000+4096*total)
            captured.append(off)
            if inject==off:
                if scenario=='ones':return ret(0xffffffff)
                badread=True
            else:return ret(invregs.get(p,regs.get(p,0)))
        elif its and pc in (sym['ItsLoad32'],sym['ItsLoad64']):
            assert tables[-1][:4]==b'KWFI'
            n=len(observed)
            assert seqg[n]==p and pc==sym['ItsLoad32' if p in g32 else 'ItsLoad64'],(case,n,hex(p))
            observed.append(p)
            if probe=='abort' and n==idx:badread=True
            elif probe=='ones' and n==idx:return ret(0xffffffff if p in g32 else 0xffffffffffffffff)
            elif probe=='lateactive' and n==16:return ret(1)
            else:return ret(model.get(p,0))
        else:assert not (0x17100000<=p<0x17380000)
        if badread or (case=='abortaltd' and p==park+0x204) or (case=='abortmove' and wr and p==P+0x634 and v==park) or (case=='abortfirst' and p==A and regs.get(P,0)&(1<<26)) or (case=='abortecam' and p==0x60108000) or (case=='abortcb' and wr and p==bank+0x38 and v) or (case=='abortxo'  and wr and p==pin(204)) or (case=='abortlock' and not wr and p==D+0x8bc and regs.get(p)==1) or (case=='aborttrigger' and p==ctl and wr and v==0x1010000) or (case=='abort' and p==F) or (case=='abortwr' and p==Q+0xc0 and wr):
            aborts.append((mu.reg_read(LR),pc))
            for o,b in [(0,p),(8,v),(0x300,pc),(0x318,0x96000050 if wr else 0x96000010),(0x320,p)]:
                a.ptr(ctx+o,b)
            mu.reg_write(LR,END+28);mu.reg_write(X0,0);mu.reg_write(X0+1,ctx)
            mu.reg_write(PC,sym['CommonCExceptionHandler'])
            return
        if safety and not wr:
            # Reads can silently return zero while the MMIO write hook
            # below continues to program the backing register file.
            smr=S+0x800<=p<S+0xa00
            bound=(S+0x804,0x80001c01) in writes
            restored=(bank,IDLE) in writes
            if ((safety=='zero-all' and smr) or
                (safety=='zero-ufs' and p==S+0x800) or
                (safety=='zero-ufs-route' and p==S+0xc00) or
                (safety=='zero-second' and cache and smr) or
                (safety=='s2-zero' and (S+0xc04,5) in writes and smr) or
                (safety=='bound-zero' and bound and smr) or
                (safety=='bound-slot' and bound and p==S+0x804) or
                (safety=='late-all' and restored and smr) or
                (restored and p=={'late-smr':S+0x804,'late-s2':S+0xc04,'late-cbar':cbar,
                 'late-mode':mode,'late-sctl':bank,'late-tcr2':tcr2}.get(safety))):
                filtered.append((p,regs.get(p,0)))
                return ret(0)
        if not wr:
            if case=='slow_sync' and p==bank+0x7f4 and reads.count(p)<120:
                reads.append(p)
                return ret(1)
            if case=='pci_status' and p==F+4 and regs.get(D+4,0)&2:
                return ret(0x80000)
            if case in ('cb_link','cb_drop') and not regs.get(D+0x80):
                assert not F<=p<F+0x100000
            if phase2 and regs.get(P,0)&(1<<26):
                if park<=p<park+4096:
                    assert local and regs[P+0x634]==park
                    if case=='badpark':return ret(0xffffffff)
                    if case=='mismatch' and p==park+0x210:return ret(0)
                    return ret(regs.get(A+p-park,0))
                if A<=p<F:
                    if local and p<A+4096 and (regs[P+0x634]==A or case=='oldalias'):
                        if case=='partial' and p==A+4:return ret(0xffffffff)
                        return ret(regs.get(p,0))
                    if case=='zero' and p==A:return ret(0)
                    if case in ('midalias','reverr') and p==D+0x86000:return ret(0x010017cb)
                    if not p&4095:scanned.add(p)
                    return ret(0xffffffff)
                if F+4096<=p<F+0x100000:
                    assert regs[A+4]==0x90000000 and regs[A+8]==F and regs[A]==4
                    bus1[late].append(p)
                    if case=='zeroep' and p==F+0x8000:return ret(0)
                    if case in ('aliasep','epalias') or (case=='latealias' and late and p==F+0x8000):
                        return ret(regs[F])
                    if p==dict(middle=F+0x88000,lastdev=F+0xf8000,fn7=F+0x7000,
                               tail=F+0xffffc,firsttail=F+0x8ffc).get(case):return ret(0x12345678)
                    return ret(type0_id(p,F+0xfffff if case=='ignore' else regs[A+16]))
            if case=='xo-race' and p==pin(204) and p in reads:regs[p]=0x1804
            if case=='xo-pad-race' and p==pin(204)+4 and p in reads:regs[p]=1
            reads.append(p)
            return ret(regs.get(p,0))
        assert not park<=p<park+4096
        if p==P+0x634 and v==park:
            assert local and regs[P]&(1<<26) and regs[A]==4 and regs[A+4]==0x90000000
            if case=='stuck':return ret(0)
        if p==P+0x634 and v==A and regs.get(p)==park:
            assert not regs[P]&(1<<26) and not regs[pin(94)+4]&2
            if case=='reverr':return ret(0)
        if A<=p<F:assert regs[P+0x634]==A
        writes.append((p,v))
        if S<=p<S+0x200000:
            assert phase2 and (p in (S+0x804,S+0xc04,cbar,mode) or bank<=p<bank+4096),hex(p)
        assert not (F<=p<F+0x100000 or R+0x14e0<=p<R+0x2000)
        if p==D+4:assert not v&4
        if A<=p<F:assert not (regs.get(P,0)&(1<<26))
        assert not (0x1d80000<=p<=0x1d99000 or 0x187000<=p<0x188000)
        assert p not in (pin(81),pin(81)+4,pin(82),pin(82)+4)
        if case=='sctl_takeover' and p==D+4 and v==2:
            regs.update({S+0x80c:0x80002801,S+0xc0c:chosen})
        if bank<=p<bank+4096:
            assert p-bank not in (0x8,0x58,0x5c),hex(p)
        if case in fsr_cases:
            if p==mode and case in ('fmt32','fmt32long','fmt_restore32'):
                regs[fsr]=0x400 if v&1 else saved[fsr]
            if p==bank and v==0x1027:
                if case=='fmt_sbop':v&=~6
                if case=='fmt_irqleak':v|=0x40
            if p==mode and case=='fmt_badva' and writes.count((mode,1))==1:v=0
            if p==bank+0x30 and case=='fmt_badwalk' and v:v^=0x800000
            if p==bank+0x38 and (case=='fmt_stuckmair' or case=='fmt_badmair' and v==0xff00):v^=0x100
            if case=='fsr_sync' and p==bank+0x7f0:regs[fsr]|=2
            if case=='fsr_route' and p==S+0x804 and v:regs[fsr]|=0x40000002
            if case=='fsr_late' and p==D+4 and v==2:regs[fsr]|=0x80000010
            if case=='fsr_drain' and p==bank and not v:regs[fsr]|=0x40000002
            if case=='fsr_postsync' and p==bank and not v:regs[bank+0x7f4]=1
        if case in review:
            if p==bank+0x30 and v==TCR64:
                assert v>>30==2 and (v>>16)&63==32
                v^=dict(tg1_wrong=1<<30,tg0_wrong=1<<14,t1sz_wrong=1<<16).get(case,0)
            if p==bank+0x10 and v==0x38010:
                v^=dict(asid_wrong=16,pa_wrong=1,sep_wrong=1<<15).get(case,0)
            if p==cbar and v==0x1f300:
                v^=dict(cbar_vm=1,cbar_fb=1<<11,cbar_bpsh=0x300).get(case,0)
            if p==bank+0x24 and v and case=='ttbr_asid':v^=1<<16
            if p==bank and v==0x1027:
                if case=='idle_attr':v|=IDLE&0xffff0000
                if case=='idle_irq':v|=IDLE
            if p==bank and v==IDLE and case=='idle_restore':v|=6
        if case in hint_cases:
            if p==bank and v==0x1027:
                assert regs[tcr2]==0x38070 and regs[bank+0x30]==TCR64
                if case not in hint_rw:v&=~0x1000
                if case=='hint_sbop':v&=~6
                if case=='hint_bypass':v|=IDLE&0xffff0000
                v^=hint_bad.get(case,0)
            if p==bank and v==IDLE and case=='hint_restore_bad':v|=0x1000
            if p==bank+0x7f0 and writes.count((p,v))==1:
                if case in ('hint_sync','hint_sync_rw'):regs[bank]^=0x1000
                if case=='hint_timeout':regs[bank+0x7f4]=1
            if p==S+0xc04 and v==chosen:
                if case=='hint_s2bypass':v=0x10000
                if case=='hint_s2index':v^=1
            if p==S+0x804 and v:
                if case=='hint_bound':regs[bank]^=0x1000
                if case=='hint_smr':v=0
        if case in tbi_cases or case in hint_cases:
            if p==tcr2:
                if v==0x38010:
                    assert regs[mode]==1 and regs[cbar]==0x1f300 and not regs[bank]&1
                    if case not in ('tbi_rw','tbi64_rw'):
                        v|=dict(tbi_one=0x20,tbi_other=0x40).get(case,0x60)
                    v^=tbi_bad.get(case,0)
                else:
                    assert v==saved[tcr2] and not regs[bank]&1
                    if case=='tbi_norm':v|=0x60
                    if case=='tbi_oldbad':v^=1
            if case=='tbi_oldlate' and p==bank and v==IDLE:regs[tcr2]^=16
            if case=='tbi_tcr' and p==bank+0x30 and v==TCR64:regs[tcr2]^=0x60
            if case=='tbi_sync' and p==bank+0x7f0:regs[tcr2]^=0x60
            if case=='tbi_bound' and p==S+0x804 and v:regs[tcr2]^=0x60
        if p==bank and case in sctl_cases:
            if v==0x1027 and case=='sctl_reject':v=IDLE
            if v==0 and case=='sctl_ro':v=IDLE&0xffff0000
            if v==0 and case=='sctl_disable':v=0x1027
            if v==IDLE and case=='sctl_restore':v=IDLE^0x100
        if case=='late-sid' and p==D+4 and v==2:regs[S+0x80c]=0x80001c01
        if case=='slot' and p==S+0x804 and v:v=0
        if p==A+16:
            assert not regs.get(A+4,0) and v in (F+0xfff,F+0x7fff)
            if case=='limit' and v==F+0x7fff:v=F+0xfffff
        if case=='widen' and p==A+4 and v==0x90000000:regs[A+16]=F+0xfffff
        if case=='no-shift' and p==A+4:v &= ~(1<<28)
        if case in ('rollback','s2refuse') and p==S+0xc04 and v==chosen:v=0x20000
        if p==D+8:
            assert regs.get(D+0x8bc,0)&1
            if case=='bridge':v=0
        regs[p]=v
        if safety=='late-ttbr' and p==bank and v==IDLE:regs[bank+0x20]=pool
        if safety=='late-mair' and p==bank and v==IDLE:regs[bank+0x38]=0x77
        if case=='xo-owner-failed' and p==pin(204):regs[p]&=~0x1000
        if p==G+4 and case!='gdsc':regs[p]=1<<31
        if p in [G+0x64,G+0x48] and case!='clock':regs[p]=0
        if p==D+0x80c and v&(1<<17) and case=='speedup':regs[D+0x80]=0x20120000
        if p==R+0xd08:regs[R+0xd04]&=~v
        if p==ctl and v==0x1010000:
            votes.append((regs[T+cmd+4],regs[T+cmd+8]))
            if case in ('timeout','late'):regs[ctl+4]=0
            else:regs[T+cmd+12]=0x10100;regs[R+0xd04]=4
        ret(0)
    for pc in [sym['RcLoad'],sym['RcStore'],END+28]:hook(pc,mmio)
    if its:
        for name,ins in [('ItsLoad32',0xb9400000),('ItsLoad64',0xf9400000)]:
            assert a.read(sym[name],4)==struct.pack('<I',ins)
            hook(sym[name],mmio)
    a.run(sym['K60WifiDispatch'],END,a.addr['Run'])
    assert tables[0]==ssdt
    if hold:
        assert [x[:4] for x in tables]==[b'SSDT',b'KWFI']
        assert all(x in (ssdt,tables[-1]) for x in live.values())
    elif phase2:
        for data in tables:
            if data[:4]==b'MCFG':
                assert struct.unpack_from('<QQHBBI',data,36)==(0,0x60000000,0,int(ep_only),1,0)
            if data[:4]==b'IORT':
                assert not no_iort
                if ep_iort:
                    assert len(data)==128 and struct.unpack_from('<5I',data,108)==(256,0,0x5981,48,0)
                assert data[88:96]==bytes(8)  # no CCA=1/CPM=0, even in rollback
    if case=='hwbc' and probe=='normal':
        # Compare every controller store in the handoff and no-PCI builds.
        (work/'checks/cb5-writes.log').write_text(''.join(f'{p:08x} {v:08x}\n' for p,v in writes))
    t=tables[-1]
    assert t[:4]==b'KWFI' and len(t)==(128 if phase2 else 116)
    fields=struct.unpack_from('<20I',t,36)
    msg=a.read(perf+368,104).decode('utf-16le').split('\0')[0]
    print(case,msg,'writes',len(writes))
    if safety:
        dirty=safety.startswith(('bound-','late-','s2-'))
        assert fields[0]==stage and fields[18]==256*dirty,(safety,fields)
        assert bool(a.read(perf+472,1)[0])==dirty and ('STOP!' in msg)==dirty
        assert not captured and list(live.values())==[ssdt,t]
        assert not regs.get(D+4,0)&7 and not regs[pin(94)+4]&2
        protected={S+0x800,S+0xc00,S+0x1128,S+0x1928}
        assert not any(p in protected or S+0xca000<=p<S+0xcb000 for p,v in writes)
        if dirty:
            assert not freed and ((S+0x804,0x80001c01) in writes)==(safety!='s2-zero')
            if safety=='s2-zero':
                assert regs.get(S+0x804,0)==0 and regs[S+0xc04]==5
            elif safety.startswith('bound-'):
                assert regs[S+0x804]==0x80001c01 and regs[S+0xc04]==5 and (bank,0) not in writes
            else:assert (bank,IDLE) in writes
        else:
            assert not any(S<=p<S+0x200000 for p,v in writes)
            assert freed==([pool] if safety=='zero-second' else [])
        if not safety.startswith('ufs-') and safety not in ('late-mair','late-ttbr'):
            assert filtered and any(v for p,v in filtered),(safety,filtered)
        print('PASS H1',safety,'stage',stage,'dirty',dirty,'pool retained' if dirty else 'zero SMMU writes')
        return
    assert fields[0]==stage and fields[18]==dict(slot=256,sync=256,uninstall=512,cb_drop=512,reverr=1024,sctl_disable=256,sctl_restore=256,abortrestore=256,sctl_takeover=256,fmt_stuckmair=256).get(case,256 if case=='late-sid' or case in quarantine or case in tbi_stop or case in hint_stop else 0),(case,[hex(x) for x in fields])
    assert bool(aborts)==(case.startswith('abort') or probe=='abort' or scenario=='invabort')
    if inventory:
        ptr=int.from_bytes(a.read(perf+896,8),'little')
        if stage:
            assert not ptr and not captured
        else:
            assert ptr and len(captured)==len(set(captured))
            assert not captured or captured[:5]==[32,36,40,60,0]
            inv=a.read(ptr,4+139*104)
            pages=int.from_bytes(inv[:4],'little')
            assert 1<=pages<=8
            lines=[inv[4+i*104:4+(i+1)*104].decode('utf16').split(chr(0))[0] for i in range(139)]
            assert max(map(len,lines))<=51
            if scenario:
                assert len(writes)==615 and regs[D+4]&7==2 and not regs.get(F+4,0)&7
                assert not a.read(perf+472,1)[0] and [k[:4] for k in tables]==[b'SSDT',b'MCFG',b'SSDT',b'KWFI']
                assert inject==None or inject in captured
                if inject!=None:
                    assert 'ERR 1' in lines[0] and ('STOP' in lines[0] or 'PART' in lines[0])
                invrecords[scenario]=(captured,lines,inv)
                print('INV',scenario,inject,len(captured),lines[0])
                if scenario in ['real','badcb']: print(*[x for x in lines[8:19] if x],sep=chr(10))
    if its:
        def row(i):return a.read(perf+474+i*104,104).decode('utf-16le').split('\0')[0]
        rows=[row(i) for i in range(4)]
        assert all(len(s)<=51 for s in rows)
        if stage:
            assert not any(rows) and not observed
        elif probe=='normal':
            assert rows==gic_ok and observed==seqg,(rows,observed)
        else:
            assert len(writes)==615 and ''.join(f'{p:08x} {v:08x}\n' for p,v in writes)==(work.parent/'bus1-cap-diag/checks/cb5-writes.log').read_text()
            if probe in ('abort','ones','unmapped','normalmem','wrongpa','wrongel','wrongvbar'):
                k=idx if probe in ('abort','ones') else -1
                assert observed==seqg[:k+1]
                done=(1<<max(0,(idx-17)//2))-1
                if mbi and idx>=33:
                    assert rows==gic_ok[:2]+[f'MBI READ! {seqg[idx]:08X} DONE{idx-33}/5',''],rows
                    screen_cases[f'{probe}{idx}']=[msg,*rows]
                else:
                    assert f'GIC READ! {seqg[idx]:08X} DONE{done:02X}' in rows,rows
            elif probe in ('active','badpid','raz'):
                assert len(observed)==4 and rows[1].endswith('STOP ACTIVE' if probe=='active' else 'STOP PIDR2')
            elif probe=='owned':
                assert len(observed)==13 and rows[2]=='B14000000 V80 STOP OWNED'
            elif probe=='lateactive':
                assert len(observed)==17 and rows[3]=='STOP ACTIVE C00000001'
            elif mbi and probe in ('short_gic','no_mbis'):
                assert observed==seqg[:33]
                assert rows[2:]==['MBI SKIP '+('M0 N31' if probe=='no_mbis' else 'M1 N24'),'']
            elif mbi and probe in mbi_models:
                assert observed==seqg and rows[2:]==mbi_text(mbi_models[probe]),rows
                if probe=='mixed':assert rows[3].endswith('BUSY:8001/8001')
            elif mbi and probe=='max':
                assert observed==seqg and rows==['GIC D0003FFFF L1 M1 N31 ITS C00000000',
                    'ID 12345678 P4A T800000000001C801 D15 E9',
                    'MBI 800-831 EN:FEFEFEFE PD:01010101 AC:80000000',
                    'CFG 800:AAAAAAAA 816:AAAAAAAA BUSY:FFFF/FFFF'],rows
            elif mbi and probe=='hw':
                assert observed==seqg and rows==gic_ok,rows
            elif probe=='max':
                assert observed==seqg and rows==['GIC D0003FFFF L1 M1 N31 ITS C00000000',
                    'ID 12345678 P4A T800000000001C801 D15 E9',
                    'B14000000 V00 HA000 Z32 CB1 WFFFE0 RFFFE0 S1',
                    'RD PF7 E04 A88 N88 L00 Q00 CAFF'],rows
            elif probe=='hw':
                assert observed==seqg and rows==[gic_ok[0],'ID 0400043B P3B T000000000009EF71 D16 E16',*gic_ok[2:]]
            if idx in (-1,0,32):screen_cases[probe]=[msg,*rows]
            print('ITS',probe,idx,'reads',len(observed),'writes',len(writes),' | '.join(rows))
        if case=='hwbc' and probe=='normal':
            def invoke(key,*args):
                m.reg_write(LR,END)
                a.run(sym[key],END,*args)
                return a.arg(0)
            assert not invoke('ItsWidth',I)
            if inventory:
                assert not invoke('ItsWidth',S) and not invoke('ItsWidth',S+0x3c)
            if mbi:assert all(not invoke('ItsWidth',addr) for addr in mbi_addr)
            a.write(sym['mRcActive'],b'\1')
            if inventory:
                accepted={0,32,36,40,60}
                for j in range(24):accepted.update((0x800+j*4,0xc00+j*4))
                for j in range(75):accepted.update((0x1000+j*4,0x1800+j*4,0x80000+j*4096))
                for off in (*range(0,0x2000,4),*(0x80000+4096*j+k for j in range(128) for k in (0,4,8,16,32,40,48,88,0x610,0x7f0))):
                    assert invoke('ItsWidth',S+off)==(4 if off in accepted else 0)
                for off in accepted:
                    assert all(not invoke('ItsWidth',S+off+i) for i in (1,2,3))
                for addr in range(0x17110000,0x17111000):
                    assert not invoke('ItsWidth',addr) and not invoke('RcAllowed',addr,1) and not invoke('RcAllowed',addr,0)
                assert not invoke('RcAllowed',S+60,1) and not invoke('RcAllowed',S+60,0)
                print('PASS 3328 aligned SMMU guard cases, unaligned denials, 4096 MBI alias bytes forbidden')
            for addr in set(seqg):
                assert invoke('ItsWidth',addr)==(4 if addr in g32 else 8)
                assert not invoke('RcAllowed',addr,1) and not invoke('RcAllowed',addr,0)
                assert not invoke('ItsWidth',addr+1)
            if mbi:
                for off in (0,0x40,0x48,0xe4,0x160,0x168,0x1e4,0x260,0x268,0x2e4,0x360,0x368,0x3e4,0xcc4,0xcd0):
                    addr=0x17100000+off
                    assert not invoke('ItsWidth',addr) and not invoke('RcAllowed',addr,1)
            for addr in [0x17110000,0x17110008,0x17110040,0x17150000,0x17150040,0x17100040,
                         I+12,I+0x140,I+0x84,I+0x98,I+0xfe8,rd[0]+4,rd[0]+12,rd[-1]+0x40000]:
                assert not invoke('ItsWidth',addr) and not invoke('RcAllowed',addr,1)
            a.write(sym['mRcActive'],b'\0')
            print('PASS ITS width/dispatch and independent RC allowlists, no doorbells')

    assert fields[9]==int(case in ('timeout','aborttrigger'))
    assert a.read(perf+472,1)[0]==int(bool(fields[9] or fields[18]))
    if case in sctl_cases:
        assert original[S+0x800]==0x800000e0
        assert all(regs.get(p,0)==v for p,v in original.items() if p not in (S+0x804,S+0xc04))
        if case=='sctl_shared':
            assert all(p not in reads for p in [S+0x1124,S+0x1128,S+0xc9000,S+0xca000])
        if case in ('hw0bb','sctl0'):
            assert saved[bank]==IDLE and [v for p,v in writes if p==bank]==[0x1027]
            print('PASS M=0 SCTLR=0A9F00E0 selected CB',chosen,'at',hex(bank))
        if case in ('sctl_ff','sctl_allbusy','sctl_race','sctl_toggle','abortidle'):
            assert not any(S<=p<S+0x200000 for p,v in writes)
        if case in ('sctl_race','sctl_toggle'):assert freed==[pool]
        if case in ('sctl_reject','sctl_rollback','sctl_ro','abortenable'):
            assert all(regs.get(p,0)==v for p,v in saved.items()) and freed==[pool]
            assert (bank,IDLE) in writes
            if case in ('sctl_rollback','sctl_ro'):
                assert writes.index((S+0x804,0))<writes.index((bank,0))<writes.index((bank+0x20,0))<writes.index((bank,IDLE))
                print('PASS unpublish, disable, restore original SCTLR/CBAR/page state then free')
        if fields[18]:
            assert not freed and fields[18]==256
            if case=='abortrestore':assert fields[1:4]==(bank,bank,0xffffffff)
            if case=='sctl_disable':assert fields[2:4]==(bank,0x1027)
            if case=='sctl_restore':assert fields[2:4]==(bank,IDLE^0x100)
            if case in ('sctl_disable','sctl_takeover'):
                assert regs[bank+0x20]==pool and regs[bank]==0x1027
            if case=='sctl_takeover':assert (bank,0) not in writes
    if case in fsr_cases:
        if case in fsr_bits or case in ('fmt_race','abortfsr','fmt_hyp','fmt_monc'):
            assert not any(S<=p<S+0x200000 for p,v in writes)
            if case=='fmt_race':assert freed==[pool]
        if case in ('hw11a','fsr0'):
            assert saved[bank]==IDLE and saved[fsr]==0x400 and reads.count(fsr)>=7
            print('PASS S19 format-only FSR=400 actual linked DXE CB',chosen)
        if case=='fmt_skip':assert S+0xca058 in reads and regs[S+0xca058]==0x40000402
        if case=='fmt_shared':assert not any(p in reads for p in (S+0x1128,S+0x1124))
        if case in ('fmt_rollback','fmt_restore32'):
            assert freed==[pool] and all(regs.get(p,0)==v for p,v in saved.items())
            stop=writes.index((bank,0))
            assert stop<writes.index((bank+0x7f0,0),stop)<writes.index((bank+0x20,0))
        if case in ('fmt_irqleak','fmt_badwalk','fmt_badmair','fmt_badva'):
            assert freed==[pool] and (S+0x804,0x80001c01) not in writes
        if case=='fmt_stuckmair':
            assert not freed and fields[2:4]==(bank+0x38,0x3200)
        if case in quarantine:
            assert not freed and regs[bank+0x20]==pool
            assert (bank+0x20,0) not in writes and (bank,IDLE) not in writes
            assert fields[2]==(bank+0x7f4 if case=='fsr_postsync' else fsr)
            assert regs.get(S+0x804,0)==0 and regs.get(S+0xc04,0)==0
        if case in ('fsr_sync','fsr_route','fsr_late','abortfsrlate'):
            assert (bank,0) not in writes and regs[cbar]==0x1f300
    if case in review:
        if case=='tg1_32':
            assert not any(S<=p<S+0x200000 for p,v in writes)
        elif stage==19:
            assert freed==[pool] and (S+0x804,0x80001c01) not in writes
        else:
            assert (bank+0x30,TCR64) in writes
            if stage==20:
                assert freed==[pool] and regs[bank+0x30]==saved[bank+0x30]
                assert regs[bank]==(IDLE|6 if case=='idle_restore' else IDLE)
        if case=='slow_sync':assert sum(delays[-12:])==4095
    if case in tbi_cases:
        if case in tbi_stop:
            assert fields[2]==tcr2 and not freed and fields[18]==256
        elif 6<=tbi_ubs.get(case,0)<=14 or case=='tbi_resize':
            assert not any(S<=p<S+0x200000 for p,v in writes)
            if case=='tbi_resize':assert freed==[pool]
        elif stage:
            assert freed==[pool] and regs[bank]==IDLE and regs[tcr2]==0x18060
            if case not in ('tbi_restore','tbi_norm'):
                assert fields[2]==tcr2 and ('STOP!' not in msg)
            if stage==19 and case!='tbi_bound':
                assert (S+0x804,0x80001c01) not in writes
            assert regs.get(S+0x804,0)==0
        else:
            expected_tcr2=0x38010 if case in ('tbi_rw','tbi64_rw') else 0x38070
            assert regs[tcr2]==expected_tcr2 and reads.count(tcr2)>=(7 if hold else 8)
            assert writes.index((tcr2,0x38010))<writes.index((bank+0x30,TCR64))<writes.index((bank+0x20,pool))
            if case=='hw903':
                assert all(p not in reads for p in (S+0x1124,S+0x1128,S+0xc9000,S+0xca000))
                print('PASS CB5 15085010 write 38010 read 38070, ECAM-R DMA4K')
    if case in hint_cases:
        assert bank==0x15085000 and writes.count((bank,0x1027))==1
        assert all(p not in reads for p in (S+0x1124,S+0x1128,S+0xc9000,S+0xca000))
        assert all(regs.get(p,0)==v for p,v in original.items() if p not in (S+0x804,S+0xc04))
        if not stage:
            seq=[(bank,0x1027),(bank+0x610,5),(bank+0x7f0,0),(S+0xc04,5),(S+0x804,0x80001c01)]
            assert [pair for pair in writes if pair[0] in dict(seq)]==seq
            assert regs[tcr2]==0x38070 and reads.count(bank+0x7f4)==1
            if case=='hwbc':
                assert regs[bank]==0x27 and reads.count(bank)>=(7 if hold else 8)
                print('PASS CB5 15085000 request 1027 read 27, TLBIASID 5, S2CR 5, SMR 80001c01,', 'WRC0 only' if hold else 'PCI0')
        elif case in hint_stop:
            assert not freed and fields[18]==256
            assert fields[2]==dict(hint_smr=S+0x804,hint_s2_acpi=S+0xc04,hint_restore_bad=bank).get(case,bank+0x7f4)
            if case in ('hint_smr','hint_s2_acpi'):
                assert (bank,0) not in writes and (S+0x804,0) not in writes
                assert regs[S+0xc04]==(5 if case=='hint_smr' else 4)
                assert regs[S+0x804]==(0 if case=='hint_smr' else 0x80001c01)
        else:
            assert freed==[pool] and all(regs.get(p,0)==v for p,v in saved.items())
            if stage==19 and case not in ('hint_bound','hint_smr'):
                assert (S+0x804,0x80001c01) not in writes
            if case in ('hint_sync','hint_sync_rw') or case in hint_bad:
                assert fields[2]==bank and (S+0xc04,chosen) not in writes
            if case.startswith('hint_restore'):
                assert [v for p,v in writes if p==bank]==[0x1027,0,saved[bank]]
    if case=='sync':assert reads.count(bank+0x7f4)==420
    if fields[18]:assert 'STOP!' in msg
    if case in pins:
        if stage==3:
            assert not votes and fields[2:4]==(pin(n),orig)
            assert msg==f'Wi-Fi S3 {pin(n):08X}={orig:08X} R0'+(' HIGH' if io else '')
            if not io:assert pin(n)+4 not in reads
        if stage==4:
            assert not votes and not any(p==G+4 for p,v in writes)
            if case in ('xo-race','xo-pad-race'):assert not any(p==pin(204) for p,v in writes)
            if case=='xo-owner-failed':assert fields[2:4]==(pin(204),0xbc1)
        if not stage:
            want=(orig & ~0x3ff)|0x3c1|(0x1000 if orig&0x800 else 0)
            assert [(p,v) for p,v in writes if p in (pin(204),pin(204)+4)]==[
                (pin(204)+4,0),(pin(204),want),(pin(204)+4,2),(pin(204)+4,0)]
            assert writes.index((pin(204),want))<writes.index((G+4,0))
    if fields[9]:
        assert 'TCS!' in msg
        assert writes[-1][0]==ctl
    if case=='late':
        assert len(votes)==1 and not any(regs.get(p,0) for p in (ctl-4,ctl,ctl+8,R+0xd04,T+cmd,T+cmd+4,T+cmd+8))
    if stage==0:
        assert delays[-8:]==[5000,1000,150,3000,50000,100000,1100,100000] or case in ('speedup','slow_sync')
    if stage in (1,2,3,14,15):assert not writes
    if stage in (1,2,3,4,5,6,7,8,9,10,11,14,15):assert F not in reads
    if case in ('downgrade','sidchange'):
        assert F not in reads and regs[A+4]==0
    if case=='abortlock':assert regs[D+0x8bc]==0
    if case=='atu':
        assert not any(p==pin(94)+4 and v&2 or p==A+4 for p,v in writes)
    if stage in (10,11,12):assert not regs[pin(80)+4]&2 and not regs[pin(94)+4]&2
    if stage==0:
        if phase2:
            assert cache==list(range(pool,pool+6*4096,64))
            assert fields[19]==(3 | (24 if local else 0) | 0x60 | (128 if hold else 4) | (256 if no_iort else 0) | (512 if ep_only else 0))
            expected=list(range(F+4096,F+0x100000,4096))+[F+0x8ffc,F+0xffffc]
            assert bus1==[expected,expected]
            if case=='hw56':
                assert [p for p in ids if type0_id(p,regs[A+16])!=0xffffffff]==[F]
                print('PASS actual iATU LIMIT=60107FFF, 255 absent functions + 2 tail reads x2, one endpoint')
            tag='HOLD' if hold else ('ECAM-R' if local else 'ECAM')+' 1DEV'
            if no_iort:tag='BUS1' if ep_only else 'NOIORT'
            if diag:
                assert msg==('Wi-Fi M32/1/32- X- B64:00000004 P0 D0 C0002' if probe=='hw' else photo if case=='hwbc' else cap_ok.get(case,({},absent))[1]),(case,msg)
                if case=='cap_none':assert F+0x34 not in reads
                if case=='cap_48':assert all(reads.count(F+i)==1 for i in range(64,256,4))
            else:assert msg==f'Wi-Fi 17CB:1103 Gen2 x1 {tag} DMA4K CB{chosen}'
            assert scanned==set(range(A,F,4096))
            assert regs[P+0x634]==(park if local else A)
            assert regs[D+8]==0x06040000 and not regs[D+0x8bc]&1
            if local:
                assert writes.count((P+0x634,park))==1
                (work/'checks/synthetic-kwfi-relocated.bin').write_bytes(t)
            assert not freed
            if hold:
                assert list(live.values())==tables==[ssdt,t]
            else:
                assert list(live.values())==tables[1:]
                assert tables[-2]==pci
                assert [x[:4] for x in tables[1:-2]]==([b'MCFG'] if no_iort else [b'MCFG',b'IORT'])
            assert struct.unpack_from('<3I',t,116)==(pool+20480,chosen,1)
            assert regs[A+4]==0x90000000 and regs[A+16]==F+0x7fff and regs[A+20]==0
            assert regs[A+0x204]==1<<31 and regs[A+0x208]==regs[A+0x214]==0x60300000
            assert regs[A+0x210]==0x63ffffff and regs[P]&(1<<26)
            assert all(regs[P+x]==A and regs[P+x+8]==F-1 for x in (0x360,0x370))
            assert regs[D+0x20]==0x63f06030 and regs[D+0x24]==0x1fff1 and regs[D+4]==2
            assert regs[S+0x804]==0x80001c01 and regs[S+0xc04]==chosen
            expected_ctl=dict(fmt_sbop=0x1021,idle_attr=0x0a9f1027,hint_sbop=0x21,hint_bypass=0x0a9f0027)
            default_ctl=0x27 if case in hint_cases and case not in hint_rw else 0x1027
            assert regs[bank]==expected_ctl.get(case,default_ctl)
            assert regs[bank+0x20]==pool and regs[bank+0x30]==TCR64
            assert regs[bank+0x24]==chosen<<16 and regs[bank+0x610]==chosen
            assert regs[cbar]==(saved[cbar]&0xff000000)|0x1f300 and regs[mode]==1
            if case in ('shared','skipref'):assert S+0x1128 not in reads
            if case=='hwb53':
                assert id1==0x6000004b and (bank,cbar,mode)==(0x150ca000,0x15001128,0x15001928)
                print('PASS SM8475 GR0_ID1=6000004B, CB74=150CA000, CBAR=15001128 CBA2R=15001928')
            # Independently walk all translation descriptors in the diagnostic domain.
            leaves={}
            def walk(pa,shift,va):
                assert pool<=pa<pool+20480 and not pa%4096
                for idx,entry in enumerate(struct.unpack('<512Q',a.read(pa,4096))):
                    if not entry:continue
                    assert entry&3==3
                    addr=va|(idx<<shift)
                    if shift==12:
                        assert entry>>53==3 and entry&0xc40==0xc40
                        leaves[addr]=(entry&0xfffff000,entry&0x1c)
                    else:walk(entry&~4095,shift-9,addr)
            walk(pool,30,0)
            assert leaves=={pool+20480:(pool+20480,4),0x17150000:(0x17150000,0)}
            assert a.read(pool+20480,4096)==bytes(4096)
            if case=='ok' and not hold:
                for data in tables[1:-2]:(acpi/(data[:4].decode()+'.aml')).write_bytes(data)
        else:assert fields[19]==3 and msg=='Wi-Fi 17CB:1103  Gen2 x1  DMA OFF'

        assert votes==[(0x40100+16*i+4*j,x if not j else 1) for i,x in enumerate((1800,968,1352,1012,1904,2800)) for j in (0,1)]
        assert not any(regs.get(p,0) for p in (ctl-4,ctl,ctl+8,R+0xd04,T+cmd,T+cmd+4,T+cmd+8)) and (phase2 or not regs[A+4])
        assert regs[0x162008]&0x2000 and regs[0x162000]&4 and regs[D+0x7c]&0x7ff==0x12
        assert regs[P+0x2000+21*4]==0x01000100 and regs[P+0x2c00]==0
        assert [(p,v) for p,v in writes if Q<=p<Q+8192 and p not in (Q+0x240,Q+0x200,Q+0x244)]==expect
        assert regs[pin(204)+4]==0 and regs[pin(94)+4]==regs[pin(80)+4]==2
        if case=='ok':(work/'checks/synthetic-kwfi.bin').write_bytes(t)
    if phase2 and stage>=16:
        if stage==26:
            assert tables==[ssdt,t] and freed==[pool] and not regs[bank] and msg.startswith('Wi-Fi S26 ')
            assert (' ABT' in msg)==(case in cap_abort)
            if case in cap_abort:assert fields[1]==F+cap_abort[case]
            assert sum(F+64<=p<F+256 for p in reads)<=48
        if case=='wrong_range':assert tables==[ssdt,t] and freed==[pool]
        assert list(live.values())==(tables[1:] if case=='cb_drop' else [tables[1 if no_iort else 2],ssdt,t] if case=='uninstall' else [ssdt,t])
        assert not regs.get(D+4,0)&7
        if case=='racebank':original[S+0xc08]=chosen
        assert all(regs.get(x,0)==y for x,y in original.items() if case not in ('slot','hint_smr','hint_s2_acpi') or x not in (S+0x804,S+0xc04))
        if case in ('allstage2','badstage2','empty','largelayout','wrongpage','wrongshift',
                    'id1ff','layout','otherfmt','nofmt','id2ff','badref','racebank','racecb',
                    'bankbusy','nofree','bankref','abortid2','abortcbar'):
            assert not any(S<=p<S+0x200000 for p,v in writes)
        if case in ('racecb','racebank'):assert freed==[pool]
        if case in ('bankbusy','nofree','bankref'):assert 'NO CB' in msg
        assert not regs[pin(94)+4]&2 and not regs[pin(80)+4]&2
        if local and case!='reverr':assert regs[P+0x634]==A
        if case in ('abortfirst','zero','partial'):assert (P+0x634,park) not in writes
        if case=='oldalias':assert fields[2:4]==(A,4)
        if case=='midalias':assert fields[2:4]==(D+0x86000,0x010017cb)
        if stage in (24,25):
            assert bool(fields[19]&32)==(stage==25) and not fields[19]&64
            assert (' ABT' in msg)==case.startswith('abort')
            if case in ('ignore','latealias'):assert fields[2:4]==(F+0x8000,regs[F])
            if case=='zeroep':assert fields[2:4]==(F+0x8000,0)
            if stage==25:assert freed==[pool] and not regs[bank]
        if stage in (18,21,22,23,24):
            assert not any(S<=p<S+0x200000 for p,v in writes)
        if case not in ('blocked','own','reverr'):
            assert not regs[A+4] and not regs.get(A+0x204,0) and not regs[P]&(1<<26)
        if case in ('mcfg','iort','pci','abortcb','s2refuse'):assert freed==[pool] and not regs[bank]
        if case=='late-sid':assert not freed and (bank,0) not in writes and fields[2]==S+0x80c
        if case=='slot':
            assert not freed and regs[S+0x804]==0 and regs[S+0xc04]==chosen
            assert (bank,0) not in writes and fields[2]==S+0x804
        if case=='sync':assert not freed
    a.uc.reg_write(LR,END)
    a.run(sym['K60WifiDispatch'],END,a.addr['Run'])
    assert tables[-1]==t and tables.count(t)==1
    if phase2 and case in ('hwb53','stage2','old128','otherfmt','badstage2','abortid2'):
        # Directly challenge the linked CPU guard, even with an errant caller.
        # Reopen only the emulator's dispatch flag after all normal checks.
        def allowed(addr,wr):
            m.reg_write(LR,END)
            a.run(sym['RcAllowed'],END,addr,wr)
            return bool(a.arg(0)&255)
        assert not allowed(bank,0)
        a.write(sym['mRcActive'],b'\1')
        for i in range(128):
            ok=stage==0 and first<=i<total
            for addr in (S+0x1000+i*4,S+0x1800+i*4,S+0x80000+i*4096):
                assert allowed(addr,0)==ok and allowed(addr,1)==ok,(case,i,hex(addr))
            base=S+0x80000+i*4096
            for off in (0x610,0x7f0):
                assert not allowed(base+off,0) and allowed(base+off,1)==ok
            assert allowed(base+0x7f4,0)==ok and not allowed(base+0x7f4,1)
            assert not allowed(base+0x618,1)
        assert not allowed(S+0x24,1) and not allowed(S+0x28,1) and not allowed(bank+0x58,1)
        assert not any(allowed(bank+off,1) for off in (0x8,0x5c))
        a.write(sym['mRcActive'],b'\0')
        print('PASS linked CB/CBAR/CBA2R whitelist x128 read/write',case)
cases=dict(ok=0,v3=0,speedup=0,faultpair=0,acpi=14,hob=15,db=1,alias=1,bypass=2,dflt=2,
           overlap=2,unmapped=2,bt=3,warm=3,gdsc=5,clock=5,phy=7,abortwr=7,busy=8,active=8,
           rail=8,timeout=8,late=8,aborttrigger=8,caps=10,rootdma=10,down=11,gen1=11,atu=10,abortlock=10,downgrade=12,sidchange=12,wrong=12,bme=12,
           badclass=12,abort=12)
cases.update({name:cfg[3] for name,cfg in pins.items()})
if phase2:
    cases.update(own=16,blocked=10,bridge=10,aliasatu=0,aliasep=24,abortecam=24,bankbusy=19,
                 layout=19,nofree=19,bankref=19,sync=19,nofmt=19,abortcb=19,oom=19,s2refuse=19,
                 mcfg=20,iort=20,pci=20,faultpair=19)
    cases.update(uninstall=20,slot=19,hw3e=0,stuck=21,badpark=21,oldalias=22,abortaltd=21,
                 abortmove=21,abortfirst=18,midalias=22,reverr=22,rollback=19,epalias=24,
                 partial=21,mismatch=21,zero=18,rollbackpci=20)
    cases['late-sid']=20
    cases.update(hw56=0,limit=23,widen=23,ignore=24,middle=24,lastdev=24,tail=24,firsttail=24,
                 latealias=25,abortlate=25,abortlast=24,zeroep=24,fn7=24)
    cases['no-shift']=23
    cases.update(hwb53=0,old128=0,stage2=0,small=0,min4k=0,multigranule=0,
                 shared=0,skipref=0,skipbusy=0,skipttbr=0,skipfsr=0,
                 allstage2=19,badstage2=19,empty=19,largelayout=19,wrongpage=19,
                 wrongshift=19,id1ff=19,id2ff=19,otherfmt=19,badref=19,racebank=19,
                 racecb=19,abortid2=19,abortcbar=19)
    cases.update(sctl_cases)
    cases.update(fsr_cases)
    cases.update(review)
    cases.update(tbi_cases)
    cases.update(hint_cases)
if phase2 and not hold:
    cases['wrong_range']=20
    if no_iort:cases.pop('iort')
if hold:
    # The control image never invokes SwitchBridge. Exclude only tests
    # injecting errors in the install/uninstall callbacks it cannot run.
    cases={k:v for k,v in cases.items() if v!=20 or k in
           ('late-sid','sctl_takeover','fsr_late','abortfsrlate')}
    cases.pop('cb_status')
if diag:cases.update(cap_cases)
for name,stage in cases.items():check(name,stage)
if its:
    variants=[(p,i) for p in ['abort','ones'] for i in range(len(seqg))]
    variants += [(p,0) for p in ['wrongel','wrongvbar','normalmem','wrongpa','unmapped']]
    variants += [(p,-1) for p in ['active','owned','lateactive','badpid','raz','max','hw']]
    if mbi:variants.extend((name,-1) for name in mbi_models)
    for probe,idx in variants:check('hwbc',0,probe,idx)
    print('PASS',len(variants),'additional GIC snapshots, including all',len(seqg),'abort sites and all-ones sites')
    import json
    (work/'checks/its-rows.json').write_text(json.dumps(screen_cases,indent=2))
print('PASS',len(cases),'ARM64 RC0 runs incl CMD DB, TCS, QMP, guarded faults, CFG0, KWFI and no endpoint bus mastering')

# Render the actual 1440x3200 dark card menu twice. Only GOP and HII/BS
# boundaries are stubbed. The Wi-Fi line must not hide a card or the header.
def menu_frame(msg,extra=(),inventory_data=None,page=0):
    a=Arm(next(root.rglob('DEBUG/BootManagerMenuApp.dll')))
    st,bs,gop,perf,menu,mode,info,label=range(0x301000,0x309000,4096)
    canvas=0x2000000
    w,h=1440,3200
    m=a.uc
    m.mem_map(canvas,w*h*4)
    a.ptr(a.addr['gST'],st)
    a.ptr(a.addr['gBS'],bs)
    a.ptr(bs+152,END+4)
    a.ptr(bs+320,END+8)
    a.ptr(gop+16,END+12)
    a.ptr(gop+24,mode)
    a.ptr(mode+8,info)
    a.write(info+4,struct.pack('<II',w,h))
    if inventory_data:
        a.ptr(perf+896,0x350000)
        a.write(0x350000,inventory_data)
        a.ptr(a.addr['mInventoryPage'],page)
    a.ptr(menu+8,1)
    a.ptr(menu+16,menu+256)
    a.ptr(menu+256,1)
    a.write(label,'USB boot: K60'.encode('utf-16le'))
    a.write(perf+368,msg.encode('utf-16le'))
    for i,s in enumerate(extra):
        a.write(perf+474+104*i,s.encode('utf-16le'))
    a.ptr(a.addr['mK60Canvas'],canvas)
    for key,value in [('mK60CanvasWidth',w),('mK60CanvasHeight',h)]:
        a.write(a.addr[key],struct.pack('<I',value))
    blts=[]
    def stub(mu,pc,size,data):
        if pc==END+4:a.ptr(a.arg(2),gop)
        if pc==END+8:
            assert a.arg(0)==a.addr['mK60PerfGuid']
            a.ptr(a.arg(2),perf)
        if pc==END+12:
            assert (a.arg(0),a.arg(1),a.arg(2),a.arg(7))==(gop,canvas,2,w)
            blts.append(1)
        mu.reg_write(X0,label if pc==a.addr['HiiGetString'] else 0)
        mu.reg_write(PC,mu.reg_read(LR))
    for pc in [END+4,END+8,END+12,a.addr['HiiGetString'],a.addr['FreePool']]:
        m.hook_add(uc.UC_HOOK_CODE,stub,begin=pc,end=pc)
    m.reg_write(X0,menu)
    m.reg_write(X0+1,1)
    m.emu_start(a.addr['DrawBootPopupMenu'],END,count=180000000)
    assert m.reg_read(PC)==END and not a.arg(0) and blts==[1]
    return a.read(canvas,w*h*4)
plain=menu_frame('')
for line in [photo,longest,absent,'Wi-Fi S26 60100050=FFFFFFFF R12 ABT','Wi-Fi 17CB:1103 Gen2 x1 BUS1 DMA4K CB5','Wi-Fi 17CB:1103 Gen2 x1 NOIORT DMA4K CB5','Wi-Fi 17CB:1103 Gen2 x1 HOLD DMA4K CB127','Wi-Fi S24 60108000=FFFFFFFF R12 ABT','Wi-Fi 17CB:1103 Gen2 x1 ECAM-R 1DEV DMA4K CB74','Wi-Fi 17CB:1103 Gen2 x1 ECAM 1DEV DMA4K CB127','Wi-Fi S19 NO CB 15001000=00000000 R12','Wi-Fi 17CB:1103  Gen2 x1  DMA OFF','Wi-Fi S8 17A21254=FFFFFFFF R0 TCS! ACPI!',
             'Wi-Fi S3 0F1CC000=00001804 R0','Wi-Fi S3 0F15E000=00000201 R0 HIGH']:
    screen=menu_frame(line)
    lo,hi=382*5760,410*5760
    assert screen[:lo]==plain[:lo] and screen[hi:]==plain[hi:]
    pixels=[i//4%1440 for i in range(lo,hi,4) if screen[i:i+3]==bytes([238,211,34])]
    assert pixels and min(pixels)>=100 and 100+24*(len(line)-1)<=max(pixels)<1340
print('PASS dark 1440x3200 GOP cards: actual cyan success/error rows, other pixels unchanged')
