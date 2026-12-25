#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
source ../env.sh
python3 ../check_inputs.py
mkdir -p tmp logs
if [[ ! -f tmp/Wdf01000.sys || ! -s logs/wim.log ]];then python3 framework_input.py >logs/wim.log;fi
bash decode.sh
python3 scan.py >logs/scan.log
python3 crosscheck.py >logs/crosscheck.log
python3 trace.py IoGetDmaAdapter PiGetDmaAdapterFromBusInterface >logs/kernel.txt
python3 trace.py PnpQueryInterface >logs/query.txt
MOD=pci python3 trace.py PciBusInterface_GetDmaAdapter >logs/pci.txt
python3 dma_probe.py >logs/dma.log
python3 bus.py >logs/bus.log
python3 irq.py >logs/irq.log
python3 lifecycle.py >logs/life.log
python3 coverage_dma.py | tee logs/coverage.log
python3 ../check_inputs.py
