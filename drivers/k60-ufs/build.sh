#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Build in a new, private output directory. Do not copy a private key.
set -euo pipefail
umask 077
tools=$(realpath "${1:?WDK and SDK extraction root}")
keys=$(realpath "${2:?local test identity}")
out=$(realpath -m "${3:?new output directory}")
# Offline test signing has no TSA. Stop issuing packages near expiry.
openssl x509 -in "$keys/test.pem" -noout -enddate -checkend 2592000
mkdir "$out"
mkdir "$out/package"
cd "$(dirname "$0")"
ver=10.0.28000.0
wdk="$tools/wdk/c/Include/$ver"
sdk="$tools/sdk/c/Include/$ver"
lib="$tools/wdk/c/Lib/$ver/km/ARM64"
clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
    -ffunction-sections -mno-implicit-float -fms-extensions -fms-compatibility \
    -fms-compatibility-version=19.38 -fstack-protector-strong \
    -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
    -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
    -I../../Silicon/Silicium/SiliciumPkg/Include \
    -isystem "$wdk/km" -isystem "$wdk/shared" -isystem "$sdk/shared" \
    -isystem "$wdk/km/crt" -c miniport.c -o "$out/miniport.obj"
lld-link /driver /tsaware:no /subsystem:native,10.0 /machine:arm64 /entry:GsDriverEntry \
    /nodefaultlib /dynamicbase /nxcompat /release /timestamp:0 /opt:ref /opt:icf \
    "/map:$out/miniport.map" "/out:$out/unsigned.sys" "/libpath:$lib" \
    "$out/miniport.obj" storport.lib bufferoverflowfastfailk.lib ntoskrnl.lib
p="$out/package"
openssl x509 -in "$keys/test.pem" -outform DER -out "$p/K60Test.cer"
python3 - "$p/K60Ufs.inf" <<'PY'
from pathlib import Path
import sys
inf = Path('K60Ufs.inf').read_text('ascii').replace('\n','\r\n')
Path(sys.argv[1]).write_bytes(b'\xff\xfe'+inf.encode('utf-16le'))
PY
sign() {
    osslsigncode sign -certs "$keys/test.pem" -key "$keys/test.key" -h sha256 \
        -in "$out/unsigned.$1" -out "$p/K60Ufs.$1"
    osslsigncode verify -CAfile "$keys/test.pem" -in "$p/K60Ufs.$1"
}
sign sys
python3 -B catalog.py "$p" "$out/unsigned.cat"
sign cat
osslsigncode verify -CAfile "$keys/test.pem" -catalog "$p/K60Ufs.cat" -in "$p/K60Ufs.sys"
(cd "$p"; sha256sum K60Ufs.{inf,sys,cat} K60Test.cer) > "$out/driver.sha256"
