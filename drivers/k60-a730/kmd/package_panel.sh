#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Build, test-sign, catalog, and audit K60Panel.sys offline using an existing test key.
set -euo pipefail
umask 077
work=$(realpath "${1:?usage: bash kmd/package_panel.sh WORK KEYS_DIR [PE_DIR]}")
keys=$(realpath "${2:?usage: bash kmd/package_panel.sh WORK KEYS_DIR [PE_DIR]}")
pe_dir=${3:-}
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/.." && pwd)
key="$keys/test.key"
pem="$keys/test.pem"
[[ -s $key && -s $pem ]] || { echo "missing existing test key/cert in $keys" >&2; exit 2; }

if [[ ! -s $work/artifacts/kernel/k60-first-submit.lib ]]; then
    bash "$here/build.sh" "$work" --first
fi
bash "$here/dod.sh" "$work"

pkg="$work/package"
rm -rf "$pkg"
mkdir -p "$pkg" "$work/obj"
python3 - "$here/K60Panel.inf" "$pkg/K60Panel.inf" << 'PY'
from pathlib import Path
import sys
text = Path(sys.argv[1]).read_text(encoding='utf-8').replace('\r\n', '\n').replace('\n', '\r\n')
Path(sys.argv[2]).write_bytes(b'\xff\xfe' + text.encode('utf-16-le'))
PY
openssl x509 -in "$pem" -outform DER -out "$pkg/K60Test.cer"

sign_file() {
    local input=$1 final=$2
    rm -f "$final.new"
    osslsigncode sign -certs "$pem" -key "$key" -h sha256 -in "$input" -out "$final.new" >/dev/null
    osslsigncode verify -CAfile "$pem" -in "$final.new" >/dev/null
    mv "$final.new" "$final"
}
sign_file "$work/K60Panel.sys" "$pkg/K60Panel.sys"
PYTHONPATH="$root/install:${PYTHONPATH:-}" python3 - "$pkg" "$work/obj/unsigned.cat" << 'PY'
from pathlib import Path
import sys
from catalog import create
Path(sys.argv[2]).write_bytes(create(Path(sys.argv[1]), stem='K60Panel', hwid=r'acpi\k60p1440'))
PY
sign_file "$work/obj/unsigned.cat" "$pkg/K60Panel.cat"
osslsigncode verify -CAfile "$pem" -catalog "$pkg/K60Panel.cat" -in "$pkg/K60Panel.sys" >/dev/null

if [[ -n $pe_dir ]]; then
    python3 "$root/tests/check_panel_package.py" "$pkg" "$keys" "$pe_dir"
else
    python3 "$root/tests/check_panel_package.py" "$pkg" "$keys"
fi
(cd "$pkg" && sha256sum K60Panel.{inf,sys,cat} K60Test.cer) > "$pkg/SHA256SUMS"
