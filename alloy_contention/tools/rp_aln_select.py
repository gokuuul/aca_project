#!/usr/bin/env python3
"""Single-core §4 selector (HOLD): one aligned block in page 0's channel.

Picks the densest rowId R in page 0, builds P (rowId R, K lines). For HOLD the
aggressor is P only; fillers share P's L2 set (same in-page columns, same
frame%8 residue) but a different DRAM bank, so they evict P from L2 (forcing a
re-fetch = activation) without closing P's row. Victim rows rowId R+/-32 are
never accessed -> cold. Emits `ALN <aggr_csv> || <fill_csv>` (stdout), geometry
(stderr).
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
    ap.add_argument("--fillers", type=int, default=11)
    ap.add_argument("--alt", type=int, default=0, help="0=HOLD (P only), 1=ALT")
    ap.add_argument("--rank", type=int, default=0,
                    help="placement block: 0=b1 (densest valid rowId), 1=b2, 2=b3 "
                         "(Nth densest valid rowId in page 0's channel)")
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

    by_cr = defaultdict(list)
    for o in range(0, contig * PAGE, LINE):
        r, key, drow = info(o)
        by_cr[(key[0], r)].append(o)

    print(f"# contiguous pages {contig}; base_frame {base_frame:#x}",
          file=sys.stderr)
    ch = base_frame & 3                       # page 0's channel
    # rank all rowIds in this channel that support a full P/P2/V block
    # (R, R+32, R+64 each >= K lines), by line density, and pick the Nth
    # (0=b1, 1=b2, 2=b3) -> a genuinely different physical target row.
    valid = []
    for (cc, r), offs in by_cr.items():
        if cc != ch:
            continue
        if all(len(by_cr.get((ch, r + d), [])) >= K for d in (0, 32, 64)):
            valid.append((len(offs), r))
    valid.sort(reverse=True)
    if len(valid) <= args.rank:
        raise SystemExit(f"ch{ch}: only {len(valid)} valid rowIds, no rank "
                         f"{args.rank} (b{args.rank + 1})")
    R = valid[args.rank][1]
    R2, Rv = R + 64, R + 32
    P, P2, V = by_cr[(ch, R)][:K], by_cr[(ch, R2)][:K], by_cr[(ch, Rv)][:K]
    kR, rP = info(P[0])[1], info(P[0])[2]
    kR2, rP2 = info(P2[0])[1], info(P2[0])[2]
    kV, rV = info(V[0])[1], info(V[0])[2]
    if not (kR == kR2 == kV and rP2 == rP + 2 and rV == rP + 1):
        raise SystemExit(f"geometry check failed: kR={kR} kR2={kR2} kV={kV} "
                         f"rP={rP} rP2={rP2} rV={rV}")
    gbank = kR[3] * model.bank_groups + kR[2]
    print(f"# TARGET ch{ch} gem5bank={gbank} bg={kR[2]} rowP={rP} "
          f"rowVictim={rV} rowP2={rP2}", file=sys.stderr)

    used = {o // PAGE for o in P} | {o // PAGE for o in P2} \
        | {o // PAGE for o in V}
    if args.alt:
        aggr = [x for pair in zip(P, P2) for x in pair]
        fcsv = "none"
    else:
        aggr = list(P)
        cols = sorted({o % PAGE for o in P})
        blk_res = (base_frame + P[0] // PAGE) % 8
        fpages, fillers = [], []
        for p in range(contig):
            if p in used or (base_frame + p) % 8 != blk_res:
                continue
            if kR in {info(p * PAGE + c)[1] for c in cols}:
                continue                      # skip pages that hit aggr bank
            fpages.append(p)
            if len(fpages) >= args.fillers:
                break
        for p in fpages:
            for c in cols:
                fillers.append(p * PAGE + c)
        fcsv = ",".join(str(x) for x in fillers) if fillers else "none"
    print("ALN " + ",".join(str(x) for x in aggr) + " || " + fcsv)


if __name__ == "__main__":
    main()
