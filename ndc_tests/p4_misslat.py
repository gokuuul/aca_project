"""Phase 4-mini item 5: average read-miss latency of a run's measured
window, split into detection (arrival -> the manager knows it missed),
far read (-> far data back) and reply, plus the queueing behind it.

    python3 ndc_tests/p4_misslat.py <run dir> [<run dir> ...]
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from p4_checks import INTF, MGR, NDCM, dumps, tot

FAR = r"board\.memory\.far_mem_ctrl\."


def report(run):
    s = dumps(os.path.join(run, "stats.txt"))[0]
    name = os.path.basename(run.rstrip("/"))
    if "ndc" in name:
        n = tot(s, NDCM + "readMissFarReads")
        total = tot(s, NDCM + "totReadMissLat") / tot(s, NDCM + "readMisses")
        det = tot(s, NDCM + "totReadMissDetectLat") / tot(s, NDCM + "readMisses")
        far = tot(s, NDCM + "totReadMissFarLat") / n if n else 0
    else:
        n = tot(s, MGR + "rdMissFarSamples")
        total = tot(s, MGR + "totRdMissLat") / n
        det = tot(s, MGR + "totRdMissDetectLat") / n
        far = tot(s, MGR + "totRdMissFarLat") / n
    rb = tot(s, INTF + "readBursts")
    wb = tot(s, INTF + "writeBursts")
    hbm_q = tot(s, INTF + "totQLat") / rb
    far_rb = tot(s, FAR + r"dram\.readBursts")
    far_q = tot(s, FAR + r"dram\.totQLat") / far_rb if far_rb else 0
    print(f"{name:26} read misses {n:9.0f}: total {total / 1e3:6.1f} ns = "
          f"detect {det / 1e3:5.1f} + far {far / 1e3:6.1f} + reply "
          f"{(total - det - far) / 1e3:5.1f} | HBM read q {hbm_q / 1e3:5.1f} "
          f"ns, HBM bursts rd {rb:.0f} wr {wb:.0f} | DDR4 read q "
          f"{far_q / 1e3:5.1f} ns")


for r in sys.argv[1:]:
    report(r)
