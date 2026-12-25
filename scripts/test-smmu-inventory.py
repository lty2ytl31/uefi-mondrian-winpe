from pathlib import Path
p=Path('scripts/test-win11-wifi.py')
exec(p.read_text().split('for name,stage in cases.items():check(name,stage)')[0])
check('hwbc',0,'hw',scenario='real')
assert inventory and mbi and ep_only and no_iort
for case in ('dense','badcb','reserved','broad','changed','ext','badlayout','first','bad4k','sample'):
    check('hwbc',0,'hw',scenario=case)
def output(name):
    reads,lines,data=invrecords[name]
    return reads,lines[0],lines[11:]
for case in ('sample','real','dense'):
    reads,status,lines=output(case)
    n={'sample':24,'real':120,'dense':128}[case]
    assert [p for p in reads if 0x800<=p<0xa00]==[0x800+4*i for i in range(n)]
    assert len(reads)==(486 if n==128 else n+20),(case,len(reads))
    assert 'SMMU OK' in status
    assert len([t for t in lines if t])==(128 if n==128 else 6)
    assert '---W 1C01 0000 T005 0001F300 00000001 00000027' in lines[1]
    if n==128:
        assert all(s.startswith('%03d '%i) for i,s in enumerate(lines))
        assert all(f'{j+1}/8' in t for j,t in enumerate(invrecords[case][1][:8]))
    else:
        assert 'U--- 00E0 0000 T074' in lines[0] and '-D-- 2800 0402 T073' in lines[2]
        assert '--R- 1C00 0000 F000' in lines[3] and '---- 1234 0000 B255' in lines[4]
        assert '-D-- 2801 0000 T073' in lines[5]
assert 'UDRW 1234 7FFF' in output('broad')[2][4]
assert 'BAD CB' in output('badcb')[2][0]
assert 'RESERVED' in output('reserved')[2][0]
for k in ['changed','badlayout','ext','bad4k']:
    reads,status,lines=output(k)
    assert 'STOP' in status and len(reads)==5 and not any(lines)
assert 'T000' in output('first')[2][0] and 0x80000 in output('first')[0]
for k in ['real','dense','badcb','broad','changed']:
    (work/'checks'/('inventory-'+k+'.bin')).write_bytes(invrecords[k][2])
sites=output('sample')[0]
for mode in ('invabort','ones'):
    for off in sites:
        check('hwbc',0,'hw',scenario=mode,inject=off)
        reads,status,lines=output(mode)
        if off in [32,36,40,0]:
            assert len(reads)==5 and 'STOP' in status
        if off in [0x800,0xc00]:assert 'UNREADABLE' in lines[0]
        if off in [0x1000+74*4,0x1800+74*4,0x80000+74*4096]:
            assert '????????' in lines[0]
        if off==0xc04 and mode=='invabort':
            (work/'checks/inventory-fault.bin').write_bytes(invrecords[mode][2])
print('PASS inventory: 11 profiles,',len(sites),'precise aborts and',len(sites),'all-ones injections; 615 stores each, no rollback, no EBS veto')

for fault in ['zero-all','zero-ufs','zero-ufs-route','zero-second','ufs-duplicate','ufs-fault','ufs-mask',
              's2-zero','bound-zero','bound-slot','late-all','late-smr','late-s2','late-cbar','late-mode',
              'late-sctl','late-tcr2','late-ttbr','late-mair']:
    check('hwbc',20 if fault.startswith('late-') else 19,'hw',safety=fault)
for fault in ['no-live','missing','wifi-bypass','wrong-bank']:
    check('hwbc',0,'hw',scenario=fault)
    _,status,lines=output(fault)
    assert 'SMMU PART' in status and 'ERR 1' in status and 'SMMU OK' not in status
    if fault=='no-live':assert 'LIVE 0 ' in status and not any(lines)
    if fault=='missing':assert not any('---W' in t for t in lines)
    if fault=='wifi-bypass':assert 'B005' in lines[1]
    if fault=='wrong-bank':assert 'T004' in lines[1]
    (work/'checks'/('inventory-'+fault+'.bin')).write_bytes(invrecords[fault][2])
    print('PASS M1',fault,status)

for fault in ('drift1','drift2'):
    check('hwbc',0,'hw',scenario=fault)
    reads,status,lines=output(fault)
    assert len(reads)==5 and 'SMMU STOP' in status and not any(lines)
    print('PASS M1',fault,status)
