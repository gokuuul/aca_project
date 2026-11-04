#!/usr/bin/env python3
"""RowPress eviction-set discovery (R3): derive the attack's aggressor and
filler pages FROM THE REAL MACHINE, never hardcode them.

The attack keeps one DRAM-cache row open by reading its lines repeatedly;
between reads it reads "filler" lines that share the aggressor lines'
L1/L2 sets (so they evict the aggressor out to the DRAM cache) but live in
a DIFFERENT DRAM bank (so they do NOT close the aggressor row). Which
pages do that depends on (1) gem5 SE's virtual->physical frame allocation
and (2) each cache's address map, both of which differ by machine and by
cache. So we DISCOVER them:

  1. run a short pass with --debug-flags=MMU,RowPressMap (done by --run, or
     pass an existing --log),
  2. read the attack buffer's virtual->physical frames (contiguous in SE),
  3. decode each candidate line with the cache's verified Python model
     (ndc_model / alloy_model; the RowPressMap device log confirms it),
  4. pick the aggressor (the lines of one page that share ONE DRAM row) and
     the fillers (same L2 set, a DIFFERENT DRAM bank than the aggressor),
  5. write Progress/ROWPRESS/MAPPING_<cache>.md and print the attack args.

The PROCEDURE is identical for ndc16 and alloy; only its discovered output
differs. NDC maps a page's 16 same-set lines into ONE row (its 16 ways),
so the aggressor is dense and matches a natural strided page access. Alloy
is direct-mapped, so one row holds 14 CONSECUTIVE lines: the same "densest
row in the page" procedure still finds an aggressor (14 lines) and clean
fillers, so a TUNED attack concentrates on Alloy too. The contrast is NOT
"Alloy resists a crafted attack" -- both reach the refresh ceiling. It is
that NDC concentrates under NATURAL page access (a benign strided walk
already presses one row), measured on SPEC in Phase B, whereas Alloy needs
a crafted 14-consecutive-line pattern. Do not retune Alloy; report what
the identical procedure finds.

Usage:
  rp_discover.py --cache ndc16|alloy [--cache-size 64MiB] [--run]
                 [--log FILE] [--aggr-page P]
"""

import argparse
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, "ndc_tests"))
from ndc_model import local  # channel split PA[13:12], same for both caches

GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
ATTACK = os.path.join(REPO, "ndc_runs/bin/rp_attack")
PAGE, LINE = 4096, 64
L2_SETS = 256 * 1024 // 64 // 8          # 256 KiB, 8-way, 64 B = 512 sets


def l2set(paddr):
    """L1/L2 set index: paddr bits [6 .. 6+log2(L2_SETS)-1]."""
    return (paddr // LINE) % L2_SETS


def bank_of(model, cache, paddr):
    """(channel, pc, bg, bank) and DRAM row of a physical address."""
    la, ch = local(paddr)
    loc = model.map(la)
    if cache == "alloy":
        return (ch, loc.pc, loc.bg, loc.bank), loc.row, loc.r
    return (ch, loc.pc, loc.bg, loc.bank), loc.row, None


def run_discovery(cache, cache_size, log):
    cfg = os.path.join(REPO, "configs/ndc/ndc_se.py")
    cmd = [GEM5, "--debug-flags=MMU,RowPressMap", "-q", "-d",
           os.path.join(REPO, "ndc_runs", f"disc_{cache}"), cfg,
           "--memory", cache, "--cpu", "timing", "--cores", "1",
           "--dram-cache-size", cache_size, ATTACK,
           str(384), "discover"]
    with open(log, "w") as f:
        subprocess.run(cmd, cwd=REPO, stdout=f, stderr=subprocess.STDOUT,
                       check=True)


def parse_vp(log):
    """Virtual page -> physical frame, from the MMU allocation log."""
    vp = {}
    rx = re.compile(r"Allocating Page: (0x[0-9a-f]+)-0x[0-9a-f]+ -> "
                    r"paddr (0x[0-9a-f]+|0)")
    for line in open(log, errors="replace"):
        m = rx.search(line)
        if m:
            vp[int(m.group(1), 16)] = int(m.group(2), 16)
    return vp


def parse_buf_base(log):
    """The attack buffer's base virtual address (it prints VADDR buf=...)."""
    for line in open(log, errors="replace"):
        m = re.search(r"VADDR buf=(0x[0-9a-f]+)", line)
        if m:
            return int(m.group(1), 16)
    raise SystemExit("no 'VADDR buf=' line; is this a rowpress discovery log?")


def parse_device_map(log):
    """paddr frame -> (gem5bank, row, set) from the device RowPressMap log,
    to cross-check the Python model against the real device."""
    dev = {}
    rx = re.compile(r"paddr (0x[0-9a-f]+) frame (0x[0-9a-f]+) -> .*bank "
                    r"(\d+) row (\d+) set (\d+) gem5bank (\d+)")
    for line in open(log, errors="replace"):
        m = rx.search(line)
        if m:
            dev[int(m.group(1), 16)] = (int(m.group(6)), int(m.group(4)),
                                        int(m.group(5)))
    return dev


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cache", choices=["ndc16", "alloy"], required=True)
    ap.add_argument("--cache-size", default="64MiB")
    ap.add_argument("--run", action="store_true",
                    help="run the discovery pass (else use --log)")
    ap.add_argument("--log", default=None)
    ap.add_argument("--aggr-page", type=int, default=0,
                    help="buffer page index to use as the aggressor")
    ap.add_argument("--npages", type=int, default=384)
    ap.add_argument("--fillers", type=int, default=12)
    ap.add_argument("--multi", type=int, default=0,
                    help="multi-aggressor: pick N pages in distinct banks, "
                         "each a pressed row (fair N-row comparison)")
    args = ap.parse_args()

    log = args.log or os.path.join(REPO, "ndc_runs", f"disc_{args.cache}.log")
    if args.run or not os.path.exists(log):
        print(f"running discovery pass for {args.cache} ...")
        run_discovery(args.cache, args.cache_size, log)

    if args.cache == "alloy":
        from alloy_model import AlloyMap
        pc_bytes = _bytes(args.cache_size) // 4 // 2
        model = AlloyMap(chan_bytes=2 * pc_bytes, local_bytes=512 * 2**20)
    else:
        from ndc_model import NDCMap
        model = NDCMap(ways=16, pc_bytes=_bytes(args.cache_size) // 4 // 2,
                       local_bytes=512 * 2**20)

    vp = parse_vp(log)
    buf = parse_buf_base(log)
    dev = parse_device_map(log)

    # frame of each buffer page; confirm contiguity (the filler math needs it)
    frames = {}
    for p in range(args.npages):
        v = buf + p * PAGE
        if v in vp:
            frames[p] = vp[v] // PAGE
    got = sorted(frames)
    base = frames[got[0]]
    contiguous = all(frames[p] == base + p for p in got)

    # cross-check the model against the device log on the frames we have
    mism = 0
    for p in got[:64]:
        pa = frames[p] * PAGE
        key, row, _ = bank_of(model, args.cache, pa)
        if pa in dev:
            if dev[pa][0] != key[3] * model_bank_groups(model) + key[2] \
               or dev[pa][1] != row:
                mism += 1
    model_ok = mism == 0

    report = [f"# RowPress mapping discovery — {args.cache}", "",
              f"- cache size: {args.cache_size}  (per pseudo-channel "
              f"{_bytes(args.cache_size)//4//2//2**20} MiB)",
              f"- attack buffer base vaddr: {buf:#x}",
              f"- base physical frame: {base:#x} ({base})",
              f"- frames contiguous (page i -> frame base+i): {contiguous}",
              f"- model vs device decode: "
              f"{'MATCH' if model_ok else f'{mism} MISMATCHES'} "
              f"(on {min(len(got),64)} frames)", ""]

    if args.multi:
        agg = discover_multi(model, args.cache, frames, args.multi,
                             args.npages, report)
    else:
        agg = discover(model, args.cache, frames, base, args.aggr_page,
                       args.npages, args.fillers, report)

    out = os.path.join(REPO, "Progress", "ROWPRESS",
                       f"MAPPING_{args.cache}.md")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    open(out, "w").write("\n".join(report) + "\n")
    print("\n".join(report))
    print(f"\nwrote {out}")
    if agg:
        print("\nattack args:  " + agg)


def model_bank_groups(model):
    return getattr(model, "bank_groups", 4)


def discover(model, cache, frames, base, aggr_page, npages, nf, report):
    """Pick the aggressor lines (one DRAM row) and filler pages (same L2
    set, different bank). Append findings to report; return the attack-arg
    string, or '' if no clean set exists (the Alloy contrast)."""
    ap_frame = frames.get(aggr_page)
    if ap_frame is None:
        report.append(f"aggressor page {aggr_page} not mapped; abort")
        return ""
    base_pa = ap_frame * PAGE

    # the 64 lines of the aggressor page, decoded
    lines = []
    for o in range(0, PAGE, LINE):
        key, row, rid = bank_of(model, cache, base_pa + o)
        lines.append((o, key, row, rid))

    # aggressor = the offsets of ONE DRAM row (the longest run in this page
    # that shares one (bank,row)); for NDC that is the 16 same-set ways,
    # for Alloy the <=14 consecutive lines of one TAD row
    groups = {}
    for o, key, row, rid in lines:
        groups.setdefault((key, row), []).append(o)
    (abank, arow), aoffs = max(groups.items(), key=lambda kv: len(kv[1]))
    report += [f"## Aggressor",
               f"- page {aggr_page} (frame {ap_frame:#x}) maps its 64 lines "
               f"into {len(groups)} (bank,row) pairs",
               f"- densest DRAM row: bank {abank} row {arow} holds "
               f"{len(aoffs)} of the page's lines",
               f"- aggressor offsets (bytes in page): {aoffs}", ""]

    # fillers: pages with the same frame%8 (same L2 sets at these offsets)
    # whose lines at the aggressor offsets all AVOID the aggressor bank
    want_mod = ap_frame % 8
    clean, dirty = [], []
    for p in range(npages):
        if p == aggr_page or p not in frames:
            continue
        if frames[p] % 8 != want_mod:
            continue
        banks = {bank_of(model, cache, frames[p] * PAGE + o)[0]
                 for o in aoffs}
        if abank in banks:
            dirty.append(p)
        else:
            clean.append(p)
        if len(clean) >= nf:
            break

    report += [f"## Fillers (same L2 set = frame%8 == {want_mod}; must avoid "
               f"aggressor bank {abank})",
               f"- clean filler pages found: {len(clean)} "
               f"-> {clean[:nf]}",
               f"- pages rejected (a line lands in the aggressor bank): "
               f"{len(dirty)}", ""]

    if len(clean) < 8:
        report += ["## RESULT",
                   f"- only {len(clean)} clean fillers: an 8-way L2 set "
                   f"cannot be overflowed without touching the aggressor "
                   f"bank.",
                   f"- the SAME discovery procedure that gives NDC a dense "
                   f"aggressor + clean fillers cannot concentrate pressure "
                   f"on {cache}: its page scatters across banks. This is "
                   f"the contrast result, not a tuning failure.", ""]
        # still emit args so the attack can be RUN and shown to not
        # concentrate (reads the aggressor offsets + whatever fillers exist)
    else:
        report += ["## RESULT",
                   f"- {len(clean)} clean fillers overflow each 8-way L2 "
                   f"set; the aggressor row should stay open to refresh.", ""]

    # attack args: aggressor page + its offsets, then filler pages (same
    # offsets). rp_attack.c reads them.
    offs = ",".join(str(o) for o in aoffs)
    fl = ",".join(str(p) for p in clean[:nf])
    return f"{aggr_page} {offs} {fl if fl else 'none'}"


def discover_multi(model, cache, frames, n, npages, report):
    """Pick N pages whose densest DRAM row lands in DISTINCT physical banks,
    so each becomes its own long-open aggressor (a fair N-row attack on
    either cache). They share L2 sets (same frame%8) so they self-evict."""
    want_mod = frames[0] % 8 if 0 in frames else 0
    chosen, banks_seen, offs0 = [], set(), None
    for pidx in range(npages):
        if pidx not in frames or frames[pidx] % 8 != want_mod:
            continue
        base_pa = frames[pidx] * PAGE
        groups = {}
        for o in range(0, PAGE, LINE):
            key, rowno, _ = bank_of(model, cache, base_pa + o)
            groups.setdefault((key, rowno), []).append(o)
        (abank, _), aoffs = max(groups.items(), key=lambda kv: len(kv[1]))
        if abank in banks_seen:
            continue                       # keep banks distinct
        banks_seen.add(abank)
        chosen.append(pidx)
        if offs0 is None:
            offs0 = aoffs                  # use the first page's offsets
        if len(chosen) >= n:
            break
    report += [f"## Multi-aggressor ({len(chosen)} pages, distinct banks)",
               f"- pages: {chosen}",
               f"- each page's densest row is in a different bank; they "
               f"share L2 sets (frame%8 == {want_mod}) and self-evict",
               f"- distinct banks: {len(banks_seen)}",
               f"- offsets (page 0's densest row): {offs0}", ""]
    # args: page0 as "aggressor", the rest as the page list; same offsets
    offs = ",".join(str(o) for o in offs0)
    pages = ",".join(str(p) for p in chosen[1:])
    return f"{chosen[0]} {offs} {pages if pages else 'none'}"


def _bytes(s):
    for u, m in (("GiB", 2**30), ("MiB", 2**20), ("KiB", 2**10)):
        if s.endswith(u):
            return int(s[:-3]) * m
    return int(s)


if __name__ == "__main__":
    main()
