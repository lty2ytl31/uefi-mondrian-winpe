# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Inventory only. No hardware calls or authorization output."""
from hashlib import sha256
from pathlib import Path
from zipfile import ZipFile
import re
import sys

archive, tree = map(Path, sys.argv[1:])
pins = {
    'qcom_scm.c': 'fb04eb9b85c0979b89659104d67ee464113de81084a66fcb32a38610e86cc850',
    'qcom_scm.h': 'e5937a17ce65773d9aa52973b65edfad8cbe4ce24525808641911765ad58fb3b',
    'arm-smmu-qcom.c': 'c0c095ab18be6edd89ba59e7f7e733884bfd5f8e7d30c2b5eedb73074917d088',
    'kgsl_util.c': 'f4cd1e45ff28993f478a73faea06379b8d46e84f0b4a7a4feaba8f14a7aff971',
}
def verify(path, digest):
    if sha256(path.read_bytes()).hexdigest() != digest:
        raise ValueError(f'Unreviewed input: {path.name}')

verify(archive, 'f007163c9454b3ffd4a8c7df99762658ba47cb6c2719159fd44ee46516d83d5c')
for name, digest in pins.items():
    verify(tree/name, digest)
with ZipFile(archive) as z:
    for image in ('tz', 'hyp', 'devcfg', 'uefisecapp', 'xbl'):
        data = z.read(f'firmware-update/{image}.img')
        pattern = r'gpu_ucode|gput[bc]uinfo|pil_.*(state|lock)|gbif|quiesce|drain|fence'
        hits = set()
        for raw in re.findall(rb'[ -~]{5,}', data) + re.findall(rb'(?:[ -~]\x00){5,}', data):
            label = raw.replace(b'\x00', b'').decode('ascii')
            if re.search(pattern, label, re.I):
                hits.add(label[:96])
        print(image, sorted(hits))
for name in pins:
    for i, line in enumerate((tree/name).read_text().splitlines(), 1):
        if re.search(r'QCOM_SCM_PIL_PAS_|wait_safe_toggle\(0|QCOM_SCM_FLUSH_FLAG_MASK|qcom_scm_pas_\w+\(GPU_PASID', line):
            print(name, i, line.strip())
print('Evidence only. Cross-domain ownership and fabric completion unverified.')
