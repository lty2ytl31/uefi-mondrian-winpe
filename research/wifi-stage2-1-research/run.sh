#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
source ../env.sh
mkdir -p logs tables tmp
python3 ../check_inputs.py
while read -r name; do
 echo "Replay $name"
 python3 replay.py "$name" >"logs/$name.log"
done <cases.txt
python3 trace.py check >logs/kernel.log
for n in SmmupInterfaceMode SmmupIsQcClientPlatform SmmupProcessIortTable ExtDiscoverSmmu;do
 python3 xrefs.py "$n" >"logs/xrefs-$n.log"
done
for n in MADT IORT CSRT-qc CSRT-qc-model-fw-mix; do
 iasl -d "tables/$n.bin" >"logs/iasl-$n.log" 2>&1
done
python3 verify.py
