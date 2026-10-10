"""Phase 4-mini item 2: miss diagnostics of runs made with --diag-shadow
(and, for NDC, --diag-replacement).

    python3 ndc_tests/p4_diag.py <run dir> [<run dir> ...]

For each run (measured window = first stats dump): misses split into cold
/ capacity / conflict (fully associative LRU shadow of the same size), and
for NDC how often the victim was clean while the set held dirty lines and
the histogram of valid lines per set at the end of the window.
"""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from p4_checks import MGR, NDCI, NDCM, dumps, ipc, tot


def report(run):
    s = dumps(os.path.join(run, "stats.txt"))[0]
    name = os.path.basename(run.rstrip("/"))
    if "ndc" in name:
        misses = tot(s, NDCM + "readMisses") + tot(s, NDCM + "writeMisses")
        cold = tot(s, NDCM + "coldMisses")
        cap = tot(s, NDCM + "capacityMisses")
        conf = tot(s, NDCM + "conflictMisses")
    else:
        misses = tot(s, MGR + "numTotMisses")
        cold = tot(s, MGR + "numCompulsoryMisses")
        cap = tot(s, MGR + "numCapacityMisses")
        conf = tot(s, MGR + "numConflictMisses")
    i = ipc(run)
    print(f"== {name}: IPC {i:.3f}" if i else f"== {name}")
    print(f"  misses {misses:.0f}: cold {cold:.0f} ({100 * cold / misses:.1f} %)"
          f", capacity {cap:.0f} ({100 * cap / misses:.1f} %), conflict "
          f"{conf:.0f} ({100 * conf / misses:.1f} %)"
          f"{'' if cold + cap + conf == misses else '  (split does not add up!)'}")
    if "ndc" not in name:
        return
    evict_clean = tot(s, NDCI + "wrMissClean")
    evict_dirty = tot(s, NDCI + "wrMissDirty")
    cvd = tot(s, NDCI + "cleanVictimsWithDirty")
    ev = evict_clean + evict_dirty
    print(f"  evictions {ev:.0f}: clean {evict_clean:.0f}, dirty "
          f"{evict_dirty:.0f}; clean victim while the set held dirty lines: "
          f"{cvd:.0f} ({100 * cvd / ev if ev else 0:.1f} % of evictions)")
    hist = {}
    for k, v in s.items():
        m = re.fullmatch(NDCI + r"setOccupancy::(?P<n>\d+)", k)
        if m:
            n = int(m.group("n"))
            hist[n] = hist.get(n, 0) + v
    sets = sum(hist.values())
    if sets:
        print("  valid lines per set at the window end (share of sets): " +
              ", ".join(f"{n}: {100 * hist[n] / sets:.1f} %"
                        for n in sorted(hist) if hist[n]))


for r in sys.argv[1:]:
    report(r)
