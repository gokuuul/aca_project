#!/usr/bin/env python3
"""A1: Alloy Cache address mapping (Alloy plan step 2).

1. Builds and runs the C++ unit test build/X86/mem/alloy_addr_map.test.opt
   (geometry, hand-computed line, 14 consecutive lines per row, 3-burst
   windows, round trips, gem5's own RoRaBaCoCh decode, neighbours, field
   map, tag word).
2. Compares the C++ mapping with the independent Python model
   (ndc_tests/alloy_model.py) on N random lines: set, tag, row id, slot,
   pseudo-channel, bank group, bank, row and device address must all
   match, and gem5's decode of the pseudo-channel-local part must give the
   same bank group, bank and row.
3. Prints the first two rows (28 consecutive lines) of the channel.

Usage: ndc_tests/a1_mapping.py [--lines N] [--no-build]
"""

import argparse
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, "ndc_tests"))
from alloy_model import LINE, AlloyMap  # noqa: E402

TEST_BIN = os.path.join(REPO, "build/X86/mem/alloy_addr_map.test.opt")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--lines", type=int, default=20000)
    ap.add_argument("--no-build", action="store_true")
    args = ap.parse_args()

    if not args.no_build:
        subprocess.run(["scons", "-C", REPO,
                        "build/X86/mem/alloy_addr_map.test.opt", "-j8"],
                       check=True, stdout=subprocess.DEVNULL)
    out = subprocess.run([TEST_BIN], capture_output=True, text=True,
                         env=dict(os.environ,
                                  ALLOY_MAP_DUMP=str(args.lines)))
    unit_ok = out.returncode == 0 and "[  PASSED  ]" in out.stdout
    print("C++ unit tests:", "PASS" if unit_ok else "FAIL")

    m = AlloyMap()
    checked = mismatches = 0
    for line in out.stdout.splitlines():
        if not line.startswith("MAP "):
            continue
        f = line.split()
        a = int(f[1], 16)
        cpp = tuple(int(x) for x in f[2:10]) + (int(f[10], 16),)
        l = m.map(a)
        py = (l.set, l.tag, l.r, l.slot, l.pc, l.bg, l.bank, l.row,
              m.device_addr(l))
        dec = m.gem5_decode(py[8] % m.pc_bytes())
        checked += 1
        if cpp != py or dec != (l.bg, l.bank, l.row):
            mismatches += 1
            if mismatches <= 5:
                print(f"MISMATCH addr {a:#x}: C++ {cpp} Python {py} "
                      f"gem5 decode {dec}")
    print(f"C++ vs Python model: {checked} lines, {mismatches} mismatches")

    print("\nFirst 28 lines: line -> row id slot pc bg bank row window")
    for i in range(28):
        l = m.map(i * LINE)
        w, n = m.burst_window(l.slot)
        print(f"  {i * LINE:#07x}: row id {l.r} slot {l.slot:2d} pc {l.pc} "
              f"bg {l.bg} bank {l.bank} row {l.row} bytes {w}..{w + n - 1}")

    ok = unit_ok and checked == args.lines and mismatches == 0
    print("A1:", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
