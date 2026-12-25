"""Replay the same relocated CB5 stimulus used for the original BUS1 capture."""
from pathlib import Path
import sys
test=Path('scripts/test-win11-wifi.py').read_text()
exec(test[:test.index('for name,stage in cases.items():check(name,stage)')])
assert diag and ep_only
check('hint_tlbstatus',0)
for name in ('synthetic-kwfi.bin','synthetic-kwfi-relocated.bin'):
    x=(work/'checks'/name).read_bytes()
    y=(work.parent/'checks'/name).read_bytes()
    assert len(x)==len(y)==128 and not sum(x)%256 and not sum(y)%256
    delta=[j for j,(a,b) in enumerate(zip(x,y)) if a!=b]
    assert delta==([9,113] if ep_iort else []),delta
    if ep_iort:assert x[113]^y[113]==1 and y[113]&1
    print('PASS',name,'offsets differing from BUS1 control',delta)
