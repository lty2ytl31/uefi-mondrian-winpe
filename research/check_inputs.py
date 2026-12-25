"""Validate the current stage's external input fixtures before emulation."""
import hashlib
import os
from pathlib import Path

def resolve(name):
    env = os.environ
    if name == 'mondrian-stock.dts':
        return Path(env['stock_dts'])
    if name in ('CSRT.aml', 'IORT.aml'):
        return Path(env['kl']).parent / name
    if name in ('netfuncenum.h', 'netadapter.h'):
        return Path(env['km']) / 'netcx/kmdf/adapter/2.2' / name
    if name == 'wififuncenum.h':
        return Path(env['km']) / 'wificx/1.0' / name
    group = ('rev' if name.endswith('.pdb.txt') else 'q' if name.startswith('qcwlan')
             else {'APIC.aml':'ac', 'wdm.h':'km', 'wdffuncenum.h':'wd'}.get(name, 'pe'))
    return Path(env[group]) / name

for line in Path('evidence/INPUTS.txt').read_text().splitlines():
    expected, name = line.split(maxsplit=1)
    if name.endswith('.img') or name in ('IHI0062Dc.txt','arm-smmu.h'):
        print('Reference only, not read:', name)
        continue
    with resolve(name).open('rb') as f:
        if hashlib.file_digest(f, 'sha256').hexdigest() != expected:
            raise SystemExit('Unexpected version: ' + name)
    print('OK', name)
