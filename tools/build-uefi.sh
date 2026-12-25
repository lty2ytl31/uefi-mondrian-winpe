#!/usr/bin/env bash
# Run only inside a separate, fully assembled build workspace.
set -euo pipefail
cd "$(dirname "$0")/.."
variant=${1:?expected hold, msi16 or inventory}
flags=(-D MONDRIAN_WIFI_NO_IORT=1 -D MONDRIAN_WIFI_EP_ONLY=1 -D MONDRIAN_WIFI_CAP_DIAG=1
       -D MONDRIAN_WIFI_ITS_DIAG=1 -D MONDRIAN_WIFI_MBI_PREFLIGHT=1 -D MONDRIAN_WIFI_MSI16=1)
case "$variant" in
  inventory) sha256sum --quiet -c tools/inventory-source.sha256
             flags+=(-D MONDRIAN_SMMU_INVENTORY=1) ;;
  hold|msi16)
    if grep -q MONDRIAN_SMMU_INVENTORY Platforms/Xiaomi/mondrianPkg/mondrian.dsc; then
      echo "Reverse patches/inventory.patch in the separate build workspace first." >&2
      exit 2
    fi
    if [[ $variant == hold ]]; then flags=(-D MONDRIAN_WIFI_HOLD=1); fi ;;
  *) exit 2 ;;
esac
sha256sum --quiet -c tools/firmware-inputs.sha256
export WORKSPACE="$PWD" EDK_TOOLS_PATH="$PWD/Mu_Basecore/BaseTools" CONF_PATH="$PWD/Conf" PYTHON_COMMAND=python3
export PATH="$EDK_TOOLS_PATH/BinWrappers/PosixLike:$EDK_TOOLS_PATH/Source/C/bin:$PATH"
export GCC5_AARCH64_PREFIX="${GCC5_AARCH64_PREFIX:-aarch64-linux-gnu-}"
export PACKAGES_PATH="$PWD/Platforms/Xiaomi:$PWD/Common/Mu:$PWD/Common/Mu_OEM_Sample:$PWD/Mu_Basecore:$PWD/Silicon/Qualcomm:$PWD/Silicon/Silicium:$PWD/Silicium-ACPI:$PWD/Silicium-ACPI/Platforms/Xiaomi:$PWD/Silicium-ACPI/Silicon/Qualcomm"
for dir in "$EDK_TOOLS_PATH" Common/Mu Common/Mu_OEM_Sample; do
  [[ -d "$dir" ]] || { echo "Missing $dir" >&2; exit 1; }
done
dst="$PWD/out/$variant"
mkdir -p out
mkdir "$dst"
make -B -C BootShim REQUIRES_KERNEL_HEADER=1 FD_BASE=0xA7400000 FD_SIZE=0x300000
build -a AARCH64 -p mondrianPkg/mondrian.dsc -b DEBUG -t CLANGPDB -n "${JOBS:-8}" \
  -D FD_BASE=0xA7400000 -D FD_SIZE=0x300000 -D FD_BLOCKS=0x300 -D DEVICE_MODEL=0 -D ENABLE_SECUREBOOT=0 \
  -D MONDRIAN_WINPE=1 -D MONDRIAN_UEFI_UFS=1 -D MONDRIAN_UFS_FLAT=1 -D MONDRIAN_WINPE_USB=1 \
  -D MONDRIAN_WINPE_CPUS=8 -D MONDRIAN_WINPE_HW=1 -D MONDRIAN_WINPE_DDR16=1 \
  -D MONDRIAN_A730=0 -D MONDRIAN_A730_RESOURCES=0 -D MONDRIAN_A730_PROBE=0 \
  -D MONDRIAN_K9GP=0 -D MONDRIAN_KPRB=0 -D MONDRIAN_TOUCH=1 -D MONDRIAN_WIN11_INSTALL=1 \
  -D MONDRIAN_WIFI=1 -D MONDRIAN_WIFI_P2=1 "${flags[@]}" 2>&1 | tee "$dst/build.log"
cat BootShim/BootShim.bin Build/mondrianWin11InstallPkg/DEBUG_CLANGPDB/FV/SILICIUM_UEFI.fd | gzip -n -9 >"$dst/kernel"
cat Resources/DTBs/mondrian.dtb >>"$dst/kernel"
img="$dst/K60-Win11-USB-Install-boot_b.img"
python3 Resources/Scripts/mkbootimg.py --header_version 4 --kernel "$dst/kernel" --output "$img"
sha256sum "$img"
