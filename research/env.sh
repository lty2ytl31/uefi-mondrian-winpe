# Source this file from the stage directory.
export repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
b=$(realpath -e "${K60_RESEARCH_INPUTS:?set an external input directory}")
[[ -d "$b" && "$b" != "$repo" && "$b" != "$repo/"* ]] || { echo "Keep inputs outside the source tree." >&2; exit 2; }
export b pe="$b/exports" rev="$b/symbols" q="$b/qcwlan8280" ac="$b/inventory/acpi"
export kl="$b/Kailua/Decompiled" stock_dts="$b/mondrian-stock.dts" inc="$b/Include"
export iso="${K60_WINDOWS_ISO:-$b/windows.iso}" wd="$inc/wdf/kmdf/1.33" km="$inc/10.0.28000.0/km" sys="$q/qcwlan8280.sys"
unset MOD PYTHONOPTIMIZE
umask 077
mkdir -p tmp logs tables
export TMPDIR="$PWD/tmp" PYTHONDONTWRITEBYTECODE=1
