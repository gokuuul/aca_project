#!/usr/bin/env python3
"""Multi-core (alnmt) §4 selector: one HOLD aggressor block per DRAM channel.
For each of the 4 channels, pick the densest rowId R in that channel, build P
(K lines, rowId R), verify geometry (R/R+32 victim/R+64 P2 same bank, rows
+1/+2), and build fillers (same in-page columns, same frame%8 residue, different
bank, same channel) that evict P from L2. Emits 8 space-separated tokens:
  <aggr0> <fill0> <aggr1> <fill1> <aggr2> <fill2> <aggr3> <fill3>
to stdout; per-channel geometry to stderr. Reuses the single-core parse/map.
"""
import argparse, os, re, sys
from collections import defaultdict

# Portable: repo root is three levels up (alloy_contention/tools/<this>);
# override with NDC_REPO=... if the layout differs.
REPO = os.environ.get("NDC_REPO") or os.path.dirname(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(REPO, "ndc_tests"))
from ndc_model import local          # noqa: E402
from alloy_model import AlloyMap     # noqa: E402

PAGE, LINE = 4096, 64


def parse_vp(log):
    vp, rx = {}, re.compile(
        r"Allocating Page: (0x[0-9a-f]+)-0x[0-9a-f]+ -> paddr (0x[0-9a-f]+|0)")
    for line in open(log, errors="replace"):
        m = rx.search(line)
        if m:
            vp[int(m.group(1), 16)] = int(m.group(2), 16)
    return vp


def parse_buf_base(log):
    for line in open(log, errors="replace"):
        m = re.search(r"VADDR buf=(0x[0-9a-f]+)", line)
        if m:
            return int(m.group(1), 16)
    raise SystemExit("no 'VADDR buf=' in log")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--log", required=True)
    ap.add_argument("--cache-size-mib", type=int, default=64)
    ap.add_argument("--npages", type=int, default=384)
    ap.add_argument("--fillers", type=int, default=11, help="filler pages/channel")
    args = ap.parse_args()

    vp = parse_vp(args.log)
    buf = parse_buf_base(args.log)
    base_frame = vp[buf] // PAGE
    base_pa = base_frame * PAGE
    contig = args.npages
    for p in range(args.npages):
        v = buf + p * PAGE
        if v not in vp or vp[v] // PAGE != base_frame + p:
            contig = p
            break

    pc_bytes = (args.cache_size_mib * 2**20) // 4 // 2
    model = AlloyMap(chan_bytes=2 * pc_bytes, local_bytes=512 * 2**20)
    K = model.tads_per_row

    def info(o):
        pa = base_pa + o
        la, ch = local(pa)
        loc = model.map(la)
        return loc.r, (ch, loc.pc, loc.bg, loc.bank), loc.row

    by_cr = defaultdict(list)       # (channel, rowId) -> [offsets]
    cnt = defaultdict(int)          # (channel, rowId) -> line count
    for o in range(0, contig * PAGE, LINE):
        r, key, drow = info(o)
        by_cr[(key[0], r)].append(o)
        cnt[(key[0], r)] += 1

    print(f"# contiguous pages {contig}; base_frame {base_frame:#x}; K={K}",
          file=sys.stderr)
    tokens = []
    for ch in range(4):
        # densest rowId R in this channel such that R, R+32, R+64 each have >=K
        cands = sorted((c for (cc, r), c in cnt.items() if cc == ch),
                       reverse=True)
        R = None
        for (cc, r), c in sorted(cnt.items(), key=lambda kv: -kv[1]):
            if cc != ch:
                continue
            if all(len(by_cr.get((ch, r + d), [])) >= K for d in (0, 32, 64)):
                R = r
                break
        if R is None:
            raise SystemExit(f"ch{ch}: no rowId with R/R+32/R+64 each >= {K} lines")
        P = by_cr[(ch, R)][:K]
        P2 = by_cr[(ch, R + 64)][:K]
        V = by_cr[(ch, R + 32)][:K]
        kR, rP = info(P[0])[1], info(P[0])[2]
        kR2, rP2 = info(P2[0])[1], info(P2[0])[2]
        kV, rV = info(V[0])[1], info(V[0])[2]
        if not (kR == kR2 == kV and rP2 == rP + 2 and rV == rP + 1):
            raise SystemExit(f"ch{ch} geometry fail: kR={kR} kR2={kR2} kV={kV} "
                             f"rP={rP} rP2={rP2} rV={rV}")
        gbank = kR[3] * model.bank_groups + kR[2]
        print(f"# ch{ch} gem5bank={gbank} bg={kR[2]} rowP={rP} rowVictim={rV} "
              f"rowP2={rP2}", file=sys.stderr)

        used = {o // PAGE for o in P} | {o // PAGE for o in P2} \
            | {o // PAGE for o in V}
        cols = sorted({o % PAGE for o in P})
        blk_res = (base_frame + P[0] // PAGE) % 8
        fpages, fillers = [], []
        for p in range(contig):
            if p in used or (base_frame + p) % 8 != blk_res:
                continue
            if info(p * PAGE + cols[0])[1][0] != ch:
                continue                       # keep fillers in this channel
            if kR in {info(p * PAGE + c)[1] for c in cols}:
                continue                       # skip pages hitting aggr bank
            fpages.append(p)
            if len(fpages) >= args.fillers:
                break
        for p in fpages:
            for c in cols:
                fillers.append(p * PAGE + c)
        tokens.append(",".join(str(x) for x in P))
        tokens.append(",".join(str(x) for x in fillers) if fillers else "none")
    print(" ".join(tokens))


if __name__ == "__main__":
    main()
