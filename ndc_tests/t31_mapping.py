#!/usr/bin/env python3
"""T3.1: NDC address mapping.

1. Builds and runs the C++ unit test build/X86/mem/ndc_addr_map.test.opt
   (hand-computed line, 4 KiB page property, round trips, gem5's own
   RoRaBaCoCh decode of the device address).
2. Compares the C++ mapping with the independent Python model
   (ndc_tests/ndc_model.py) on N random lines for NDC16 and NDC8: pc, bank
   group, bank, row, half, tag and device address must all match, and the
   gem5 decode of the device address must give the same pc / bg / bank /
   row.
3. Prints all 64 lines of one 4 KiB page (NDC16): exactly 4 sets of 16
   lines, differing only in pseudo-channel and bank-group bit 0.

Usage: ndc_tests/t31_mapping.py [--lines N]
"""

import argparse
import collections
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, "ndc_tests"))
from ndc_model import NDCMap  # noqa: E402

TEST_BIN = os.path.join(REPO, "build/X86/mem/ndc_addr_map.test.opt")
MIB = 1024 ** 2


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--lines", type=int, default=20000)
    args = ap.parse_args()

    subprocess.run(["scons", "-C", REPO, "build/X86/mem/ndc_addr_map.test.opt",
                    "-j8"], check=True, stdout=subprocess.DEVNULL)
    out = subprocess.run([TEST_BIN], capture_output=True, text=True,
                         env=dict(os.environ, NDC_MAP_DUMP=str(args.lines)))
    unit_ok = out.returncode == 0 and "[  PASSED  ]" in out.stdout
    print("C++ unit tests:", "PASS" if unit_ok else "FAIL")

    models = {16: NDCMap(ways=16), 8: NDCMap(ways=8)}
    checked = mismatches = 0
    for line in out.stdout.splitlines():
        if not line.startswith("MAP "):
            continue
        f = line.split()
        ways, a = int(f[1]), int(f[2], 16)
        cpp = (int(f[3]), int(f[4]), int(f[5]), int(f[6]), int(f[7]),
               int(f[8], 16), int(f[9], 16))
        m = models[ways]
        l = m.map(a)
        py = (l.pc, l.bg, l.bank, l.row, l.half, l.tag, m.device_addr(l))
        dec = m.gem5_decode(py[6])
        checked += 1
        if cpp != py or dec != (l.pc, l.bg, l.bank, l.row):
            mismatches += 1
            if mismatches <= 5:
                print(f"MISMATCH ways {ways} addr {a:#x}: C++ {cpp} "
                      f"Python {py} gem5 decode {dec}")
    print(f"C++ vs Python model: {checked} lines, {mismatches} mismatches")

    # one 4 KiB page, NDC16
    m = models[16]
    page = 0x1234000
    print(f"\n4 KiB page {page:#x} (NDC16): line -> pc bg bank row tag")
    sets = collections.defaultdict(list)
    for a in range(page, page + 4096, 64):
        l = m.map(a)
        sets[(l.pc, l.bg, l.bank, l.row)].append(l.tag)
        print(f"  {a:#x}: pc {l.pc} bg {l.bg} bank {l.bank} row {l.row} "
              f"tag {l.tag:#x}")
    sizes = sorted(len(v) for v in sets.values())
    keys = list(sets)
    only_pc_bg0 = all(k[1] >> 1 == keys[0][1] >> 1 and k[2:] == keys[0][2:]
                      for k in keys)
    distinct = all(len(set(v)) == len(v) for v in sets.values())
    page_ok = len(sets) == 4 and sizes == [16] * 4 and only_pc_bg0 and \
        distinct
    print(f"sets: {len(sets)}, lines per set {sizes}, differ only in PC and "
          f"BG0: {only_pc_bg0}, distinct tags per set: {distinct}")

    ok = unit_ok and checked > 0 and mismatches == 0 and page_ok
    print("T3.1", "PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
