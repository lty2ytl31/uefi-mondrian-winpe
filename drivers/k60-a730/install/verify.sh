#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Standalone Linux host build. Only read the supplied WIM, BCD and private blobs.
set -euo pipefail
umask 077
export PYTHONDONTWRITEBYTECODE=1
[[ $# == 2 ]] || { echo "usage: bash install/verify.sh WORK BYDJ_MEDIA" >&2; exit 2; }
work=$(realpath "$1")
media=$(realpath "$2")
here=$(cd "$(dirname "$0")" && pwd)
wim="$media/sources/boot.wim"
b="$work/bringup"
test -f "$wim"
(cd "$work/firmware" && sha256sum -c "$here/../kmd/firmware.sha256")
mkdir -p "$b/logs" "$work/build/z" "$work/logs"
python3 "$here/../prepare.py" "$work" "$wim" --pe-driver
python3 "$here/target.py" "$work" "$media" --pe-only
for n in tools firmware; do
    if [[ ! -e "$b/$n" ]]; then ln -s "../$n" "$b/$n"; fi
done
(
    cd "$work/build/z"
    files=(adler32 compress crc32 deflate gzclose gzlib gzread gzwrite infback inffast inflate inftrees trees uncompr zutil)
    objects=()
    for file in "${files[@]}"; do
        "$work/tools/mingw/bin/aarch64-w64-mingw32-clang" -O2 -c "$work/src/zlib/$file.c" -o "$file.o"
        objects+=("$file.o")
    done
    llvm-ar rcsD libz.a.new "${objects[@]}"
    mv libz.a.new libz.a
)
bash "$here/../tests/first.sh" "$b" | tee "$b/logs/first.log"
python3 "$here/../tests/kernel_pe.py" "$b" "$wim" | tee "$b/logs/imports.log"
bash "$here/build.sh" "$work" | tee "$work/logs/build.log"
for test in driver power setup; do
    python3 "$here/test_$test.py" "$work" --power | tee "$work/logs/$test.log"
done
(cd "$work" && sha256sum -c pe-install/checks/setup.sha256)
