#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
source ../env.sh
python3 ../check_inputs.py
for name in base qc-base plain qc qc-type1 qc-bad; do
  python3 discovery.py "$name" >"logs/$name.log"
done
for name in driver kernel policy irq; do
  python3 "$name.py" >"logs/$name.log"
done
python3 dma_probe.py >logs/dma.log
python3 policy_cases.py >logs/policy-cases.log
for name in SmmupInterfaceMode ExtEnvRegisterIommu SmmupProcessIortTable; do
  python3 xrefs.py "$name" >"logs/$name.log"
done
python3 evidence.py | tee logs/evidence.log
