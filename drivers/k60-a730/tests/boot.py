# SPDX-License-Identifier: GPL-2.0-only
"""Cold HFI tests against the linked ARM64 library. All AOP and GMU inputs here are synthetic."""
from struct import pack, pack_into, unpack


def db():
    p = bytearray(0x20000)
    pack_into('<II', p, 0, 1, 0x0c0330db)
    pack_into('<4H', p, 8, 3, 0, 0x300, 3)
    pack_into('<4H', p, 24, 5, 72, 0x400, 4)
    rows = [
        ('gfx.lvl', pack('<10H', 0, 56, 64, 96, 128, 192, 224, 320, 416, 0)),
        ('mx.lvl', pack('<5H', 0, 64, 128, 256, 0)),
        ('cx.lvl', pack('<3H', 0, 64, 128)),
        ('SH0', pack('<IHBB', 1000000, 16, 0, 0)),
        ('MC0', pack('<IHBB', 1000, 4, 0, 0)),
        ('ACV', pack('<IHBB', 0, 0, 1, 0)),
        ('CN0', pack('<IHBB', 10000000, 4, 1, 0))]
    for i, (name, data) in enumerate(rows):
        slave = 3 if i < 3 else 5
        pack_into('<8s8xIHH', p, 144 + 24*i, name.encode(), (slave << 16) + 4*i,
                  len(data), 32*i)
        start = 144 + (0x300 if i < 3 else 0x400) + 32*i
        p[start:start+len(data)] = data
    return bytes(p)


def check_boot(k, base):
    snapshot = db()
    ctx, ring = base + len(snapshot), base + len(snapshot) + 4096
    cmd, rsp = 212, 212 + 1024
    prepared, notify, wait, hold, done, failed = range(1, 7)
    up, poll, held, abort = range(4)

    def word(i):
        return unpack('<I', k.u.mem_read(ring + 4*i, 4))[0]

    def put(i, *v):
        k.u.mem_write(ring + 4*i, pack('<' + 'I'*len(v), *v))

    def setup(data=snapshot, chip=0x07030002):
        k.u.mem_write(ctx, bytes(4096))
        k.u.mem_write(base, data)
        return k.call('fixture_boot', ctx, ring, chip, base, len(data))

    def step(event, now):
        return k.call('fixture_step', ctx, event, now)

    def ack(h, code=0, header=0x10300):
        put(16, word(17))
        i = word(29)
        put(rsp + i, header, h, code, 0xfafafafa)
        put(29, i + 4)

    assert setup(chip=0x07030001) == failed and setup(snapshot[:-1]) == failed
    # Wrong magic, overlapping rows or payload, missing / duplicate ID,
    # misaligned resource, corrupt rail, underpowered rail and unusable links.
    edits = [(4, b'x'), (26, b'\x10\0'), (12, b'\0\0'), (144, b'?'),
             (168, b'gfx.lvl\0'), (160, b'\x03'), (144+0x300+4, b'\x20'),
             (144+0x300+16, b'\0\0'), (144+0x400+96, bytes(4)),
             (144+24*4+16, pack('<I', 0x5000c)), (30, b'\xff\xff'),
             (144+20, b'\x01\0'), (144+0x400+96+7, b'\x01'),
             (144+24*6+22, b'\xff\xff'), (144+24*6+20, b'\xff\xff')]
    # A large offset in a 128 KiB reservation is still in range unless
    # the data base is high too. Make the last offset actually overrun.
    for off, payload in edits:
        broken = bytearray(snapshot)
        broken[off:off+len(payload)] = payload
        if off == 144+24*6+22:
            broken[28:30] = b'\xff\xff'
        assert setup(bytes(broken)) == failed, off
        assert k.call('fixture_reason', ctx) == 1 and word(17) == 0
        assert step(up, 0) == failed and not any(k.u.mem_read(ctx, 217*4))
    print(f'Synthetic command DB rejected {len(edits)+2} invalid chip, size or resource inputs.')

    assert setup() == prepared
    assert step(up, 100) == notify
    for i, (command, size) in enumerate([(4, 59), (3, 160), (14, 2), (30, 4), (10, 1)]):
        h = ((i+1) << 20) | (size << 8) | command
        start = word(16)
        assert word(cmd + start) == h and word(17) == start + ((size+3) & ~3)
        args = [word(cmd+start+q) for q in range(1, size)]
        if i == 0:
            assert args[:2] == [14, 3]
            assert args[3:44:3] == [0xffffffff] * 14
            assert args[4:44:3] == [v*1000 for v in
                    [0,220,285,324,364,439,515,580,645,710,765,815,862,900]]
            assert args[5] == (56 << 16 | 0x101)
            assert args[41] == (416 << 16 | 0x308)
            assert args[50:56] == [0, 0, 64 << 16 | 0x101, 200000, 128 << 16 | 0x202, 500000]
        elif i == 1:
            assert args[:6] == [12, 1, 3, 1, 6, 0x50018]
            assert args[11] == 0x40000000 and args[17] == 0x60000001
            assert args[23:26] == [0x5000c, 0x50010, 0x50014]
            assert args[31:34] == [0, 0x40000000, 0x40000000]
            assert args[39:42] == [0x20000000 | 781, 0x60003fff, 0x60000008]
            assert args[119] == 0x20000000 | 13085 and not any(args[122:])
        else:
            assert args == [[0], [1, 2, 2], []][i-2]
        now = 200 + i*100
        assert step(poll, now) == wait
        ack(h | (1 << 19) if i == 2 else h)
        action = step(poll, now+1)
        if i == 3:
            assert action == hold and word(16) == word(17)
            action = step(held, now+10)
        assert action == (done if i == 4 else notify)
    assert step(up, 1000) == done and word(16) == word(17)

    for test, reason in enumerate([2, 3, 4, 4, 5, 6, 6, 7, 5, 2, 6, 2, 3, 4]):
        assert setup() == prepared
        if test == 0:
            put(1, 211)
        if test == 11:
            put(8, 40 << 8)
        status = step(held if test == 1 else up, 10)
        if status == notify:
            h = word(cmd)
            if test in (12, 13):
                for i in range(4):
                    ack(word(cmd + word(16)))
                    status = step(poll, 11+i)
                assert status == hold
                status = step(poll if test == 12 else held, 1000014 if test == 13 else 15)
            elif test in (2, 3, 4):
                status = step(abort if test == 4 else poll, 9 if test == 2 else 1000010)
            else:
                mask = {5: 1 << 20, 6: 1}.get(test, 0)
                header = {8: 0x10364, 9: 0x12400, 10: 0x10200}.get(test, 0x10300)
                ack(h ^ mask, 42 if test == 7 else 0, header)
                status = step(poll, 11)
        assert status == failed and k.call('fixture_reason', ctx) == reason, test
        old = word(17)
        assert step(up, 2000000) == failed and word(17) == old
    print('HFI messages 4/3/14/30, OOB gate, START 10 and 14 fault paths passed with simulated replies.')
