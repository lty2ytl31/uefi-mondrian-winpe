#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
unset PYTHONOPTIMIZE
export PYTHONDONTWRITEBYTECODE=1 src="$PWD" v="$PWD/out" img=K60-Win11-USB-Install-boot_b.img z=Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB
export PYTHONPATH="$src/drivers/k60-ufs${PYTHONPATH:+:$PYTHONPATH}"
variant=${1:?expected hold, msi16 or inventory}
ac=(--msi16)
wifi=(--phase2 --caps --bus1 --no-iort --its --mbi)
case "$variant" in
  hold) ac=(); wifi=(--phase2 --hold) ;;
  msi16) ;;
  inventory) wifi+=(--inventory) ;;
  *) exit 2 ;;
esac
dst="$v/$variant"
c="$dst/checks"
test -s "$dst/$img"
mkdir -p "$c" "$v/bus1-cap-diag/checks"
cp tools/fixtures/cb5-writes.txt "$v/bus1-cap-diag/checks/cb5-writes.log"
python3 scripts/test-winpe-ddr16.py "$dst/$img" --win11-install --wifi --ecam "${ac[@]}" --save "$c"
python3 scripts/test-win11-install.py "$dst"
python3 scripts/test-win11-perf.py "$c/synthetic-kprf.bin"
python3 scripts/test-win11-fault.py
python3 scripts/test-win11-abi.py
python3 scripts/test-win11-wifi.py "$dst" "${wifi[@]}"
if [[ $variant != hold ]]; then
  python3 scripts/test-win11-pci.py "$dst" --bus1 --no-iort --msi16
  python3 scripts/its-preview.py "$dst"
fi
if [[ $variant == inventory ]]; then
  python3 scripts/test-smmu-inventory.py "$dst" "${wifi[@]}"
  python3 scripts/inventory-gop.py "$dst"
  python3 scripts/inventory-loop.py "$dst"
  if [[ -f "$v/hold/$img" && -f "$v/msi16/$img" ]]; then
    python3 tools/check-fv.py
  else
    echo 'SKIP cross-image checks. Supply local hold and msi16 images under out/.'
  fi
fi
cmp tools/fixtures/cb5-writes.txt "$c/cb5-writes.log"
if [[ -s "$v/driver/package/K60Ufs.sys" ]]; then
  python3 tools/gate.py
else
  echo 'SKIP dual-capacity driver replay. Supply out/driver/package/K60Ufs.sys.'
fi
