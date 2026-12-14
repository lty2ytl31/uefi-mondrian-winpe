#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
umask 077
work=$(realpath "${1:?usage: bash install/kmd.sh WORK}")
cd "$(dirname "$0")"
t="$work/tools"
j="$work/pe-install"
bin="$j/build"
ver=10.0.28000.0
wdk="$t/wdk/c/Include/$ver"
sdk="$t/sdk/c/Include/$ver"
wdf="$t/wdk/c/Include/wdf/kmdf/1.15"
lib="$t/wdk/c/Lib/$ver/km/ARM64"
mkdir -p "$bin" "$j/package" "$j/logs" "$j/checks"
python3 - "$work/firmware" "$bin" "$wdf" <<'PY'
import sys, hashlib, zipfile
from pathlib import Path
fw,out,wdf = map(Path,sys.argv[1:])
# prepare.py verifies this exact archive but only unpacks km/ARM64 libs.
archive = fw.parent/'dist/wdk.nupkg'
with archive.open('rb') as f:
    if hashlib.file_digest(f,'sha256').hexdigest() != 'c91f748d805909294c6d83e3ce921bbd86e090cbcfe2673695b10b4e7cb3eb14':
        raise ValueError('WDK archive digest')
with zipfile.ZipFile(archive) as wdk:
    for name in ('wdfdriverentry.lib','wdfldr.lib'):
        wdk.extract('c/Lib/wdf/kmdf/ARM64/1.15/'+name,out.parent/'kits')
# NuGet's Windows includes use inconsistent casing on Linux.
headers = out/'headers'
headers.mkdir(exist_ok=True)
for f in wdf.glob('*.h'):
    for line in f.read_text(encoding='latin1').splitlines():
        if line.startswith('#include "'):
            name = line.split('"')[1]
            src = wdf/name.lower()
            if src.is_file() and name != src.name and not (headers/name).exists():
                (headers/name).symlink_to(src)
pins = {name:bytes.fromhex(sha) for sha,name in
        (line.split() for line in Path('../kmd/firmware.sha256').read_text().splitlines())}
with (out/'images.inc').open('w') as body, (out/'digests.inc').open('w') as digests:
    print('static const unsigned char digests[IMAGE_COUNT][32] = {', file=digests)
    names = ['a730_sqe.fw','gmu_gen70000.bin','a730_zap.mdt','a730_zap.b00','a730_zap.b01','a730_zap.b02']
    for i,name in enumerate(names):
        data = (fw/name).read_bytes()
        if hashlib.sha256(data).digest() != pins[name]:
            raise ValueError(name)
        print('{'+','.join(map(str,pins[name]))+'},', file=digests)
        print(f'static const unsigned char img{i}[] = {{', file=body)
        for start in range(0,len(data),32):
            print(','.join(map(str,data[start:start+32]))+',', file=body)
        print('};', file=body)
    print('};', file=digests)
    print('static const struct a730_blob images[IMAGE_COUNT] = {', file=body)
    for i in range(len(names)):
        print(f'{{img{i},sizeof(img{i})}},', file=body)
    print('};', file=body)
inf=Path('K60A730.inf').read_text().replace('\n','\r\n')
(out.parent/'package/K60A730.inf').write_bytes(b'\xff\xfe'+inf.encode('utf-16le'))
PY
python3 -B ../kmd/first/inputs.py "$work/bringup/dist/sm8475" "$bin"
sources=(driver.c board.c ../kmd/{firmware,gmu,hfi,handshake,transport,wddm}.c)
sources+=(../kmd/first/{power_table,rails,windows,engine,smmu,cp}.c)
sources+=("$bin"/PongAdreno{Clocks,Zap}.c "$bin"/ArmSmmu4K{,Context,Program,Audit,Streams}.c)
objects=()
for src in "${sources[@]}"; do
    obj="$bin/$(basename "$src" .c).obj"
    clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
        -ffunction-sections -mno-implicit-float -fms-extensions -fms-compatibility \
        -fms-compatibility-version=19.38 -fstack-protector-strong \
        -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
        -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=15 \
        -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
        -I"$bin" -isystem "$bin/headers" -isystem "$wdf" -isystem "$wdk/km" \
        -isystem "$wdk/shared" -isystem "$sdk/shared" -isystem "$wdk/km/crt" \
        -c "$src" -o "$obj"
    objects+=("$obj")
done
# Demand-loaded ARM64 KMDF images fail with STATUS_CONFLICTING_ADDRESSES
# on WinPE 28000 when linked with the default terminal server flag.
lld-link /driver /tsaware:no /subsystem:native,10.0 /machine:arm64 /entry:FxDriverEntry \
    /nodefaultlib /dynamicbase /nxcompat /release /timestamp:0 /opt:ref /opt:icf \
    "/map:$bin/driver.map" "/out:$bin/driver.sys" "/libpath:$lib" \
    "/libpath:$j/kits/c/Lib/wdf/kmdf/ARM64/1.15" "${objects[@]}" \
    wdfdriverentry.lib wdfldr.lib ntoskrnl.lib hal.lib cng.lib bufferoverflowfastfailk.lib
clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
    -ffunction-sections -mno-implicit-float -fms-extensions -fms-compatibility \
    -fms-compatibility-version=19.38 -fstack-protector-strong \
    -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
    -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=15 \
    -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
    -I"$bin" -isystem "$bin/headers" -isystem "$wdf" -isystem "$wdk/km" \
    -isystem "$wdk/shared" -isystem "$sdk/shared" -isystem "$wdk/km/crt" \
    -c board_provider.c -o "$bin/board_provider.obj"
lld-link /driver /tsaware:no /subsystem:native,10.0 /machine:arm64 /entry:FxDriverEntry \
    /nodefaultlib /dynamicbase /nxcompat /release /timestamp:0 /opt:ref /opt:icf \
    "/map:$bin/board.map" "/out:$bin/board.sys" "/libpath:$lib" \
    "/libpath:$j/kits/c/Lib/wdf/kmdf/ARM64/1.15" "$bin/board_provider.obj" \
    wdfdriverentry.lib wdfldr.lib ntoskrnl.lib hal.lib bufferoverflowfastfailk.lib
