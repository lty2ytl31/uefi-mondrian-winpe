#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail
umask 077
kit=$(realpath "$1")  # prepared A730 kit: tools, pinned dist/wdk.nupkg
keys=$(realpath "$2")
out=$(realpath -m "$3")
mkdir "$out"
cd "$(dirname "$0")"
ver=10.0.28000.0
wdk="$kit/tools/wdk/c/Include/$ver"
sdk="$kit/tools/sdk/c/Include/$ver"
lib="$kit/tools/wdk/c/Lib/$ver/km/ARM64"
wdf="$kit/tools/wdk/c/Include/wdf/kmdf/1.15"
p="$out/package"
mkdir "$p" "$out/headers"
python3 - "$kit/dist/wdk.nupkg" "$out" "$wdf" <<'PY'
from pathlib import Path
import sys,hashlib,zipfile
a,o,h=map(Path,sys.argv[1:])
with a.open("rb") as f:
    if hashlib.file_digest(f,"sha256").hexdigest()!="c91f748d805909294c6d83e3ce921bbd86e090cbcfe2673695b10b4e7cb3eb14":
        raise ValueError("WDK")
with zipfile.ZipFile(a) as z:
    for lib in ("wdfdriverentry.lib","wdfldr.lib"):
        (o/lib).write_bytes(z.read("c/Lib/wdf/kmdf/ARM64/1.15/"+lib))
for file in h.glob("*.h"):
    for line in file.read_text(encoding="latin1").splitlines():
        if line.startswith('#include "'):
            name=line.split('"')[1]
            alias=o/"headers"/name
            if (h/name.lower()).is_file() and not alias.exists():
                alias.symlink_to(h/name.lower())
inf=Path("K60Touch.inf").read_text("ascii").replace("\n","\r\n")
(o/"package/K60Touch.inf").write_bytes(b"\xff\xfe"+inf.encode("utf-16le"))
PY
for file in driver protocol power; do
    clang --target=aarch64-pc-windows-msvc -std=c11 -O2 -ffreestanding -fno-builtin \
        -ffunction-sections -mno-implicit-float -fms-extensions -fms-compatibility \
        -fms-compatibility-version=19.38 -fstack-protector-strong \
        -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F \
        -DKMDF_VERSION_MAJOR=1 -DKMDF_VERSION_MINOR=15 \
        -Wall -Wextra -Werror -Wno-unknown-pragmas -Wno-pragma-pack -Wno-ignored-attributes \
        -isystem "$out/headers" -isystem "$wdf" -isystem "$wdk/km" \
        -isystem "$wdk/shared" -isystem "$sdk/shared" -isystem "$wdk/km/crt" \
        -c "$file.c" -o "$out/$file.obj"
done
# Demand-loaded ARM64 KMDF images fail with STATUS_CONFLICTING_ADDRESSES
# on WinPE 28000 when linked with the default terminal server flag.
lld-link /driver /tsaware:no /subsystem:native,10.0 /machine:arm64 /entry:FxDriverEntry \
    /nodefaultlib /dynamicbase /nxcompat /release /timestamp:0 /opt:ref /opt:icf \
    "/map:$out/driver.map" "/out:$out/unsigned.sys" "/libpath:$lib" "/libpath:$out" \
    "$out"/{driver,protocol,power}.obj wdfdriverentry.lib wdfldr.lib ntoskrnl.lib \
    hal.lib bufferoverflowfastfailk.lib
openssl x509 -in "$keys/test.pem" -outform DER -out "$p/K60Test.cer"
sign() {
    osslsigncode sign -certs "$keys/test.pem" -key "$keys/test.key" -h sha256 \
        -in "$out/unsigned.$1" -out "$p/K60Touch.$1"
    osslsigncode verify -CAfile "$keys/test.pem" -in "$p/K60Touch.$1"
}
sign sys
python3 -B - "$p" "$out/unsigned.cat" <<'PY'
from pathlib import Path
import sys
sys.path.insert(0,"../k60-a730/install")
from catalog import create
Path(sys.argv[2]).write_bytes(create(Path(sys.argv[1]),"K60Touch",r"ACPI\K60T9916"))
PY
sign cat
osslsigncode verify -CAfile "$keys/test.pem" -catalog "$p/K60Touch.cat" -in "$p/K60Touch.sys"
(cd "$p";sha256sum K60Touch.{inf,sys,cat} K60Test.cer) > "$out/driver.sha256"
