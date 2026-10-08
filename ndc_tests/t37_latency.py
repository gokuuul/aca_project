"""T3.7 Latency (NDC_TASK Sec. 8): unloaded NDC read hit = a plain read
with the same HBM3 settings and row state + 1.25 ns; the miss response
arrives CL - 1 + 1.25 ns after the RD.

1. The same script on NDC16 and on the baseline (direct-mapped, plain
   HBM reads): read X (miss and fill); read 20 other lines (their fills
   push the baseline's fill of X out of the HBM write queue, which would
   otherwise answer the read itself); after the first refresh (3.9 us,
   all banks closed in both) read X again: a hit to a closed bank in both.
   The hit latencies differ by exactly 1.25 ns.
2. In the NDC trace of serialized requests, every response reaches the
   manager CL - tCK + 1.25 ns (= 8.125 ns) + the controller's static
   latency (10 + 10 ns) after its command: RD misses and WRs. An RD hit's
   data comes CL + tBURST + 1.25 ns after its second burst."""

from ndc_harness import Checks, NDCMap, line_in, run_script

m = NDCMap()
c = Checks("T3.7 latency")
NS = 1000
CR = 7500 - 625 + 1250                  # CL - tCK + compare delay
STATIC = 20 * NS                        # HBM controller frontend + backend

X = 0x0c000000
others = [0x0d000000 + i * 0x10000 for i in range(20)]
script = [f"0 R {X:#x} 0", "0 S"] + [f"0 R {a:#x} 0" for a in others] + \
         ["0 S", f"{3000 * NS} R {X:#x} 0", "0 S"]
lat = {}
for mem in ("ndc16", "baseline"):
    # 1 THz tester/crossbar clock: no clock-edge rounding in the ticks
    r = run_script(f"t37_{mem}", script, memory=mem,
                   trace=(mem != "baseline"), extra=["--clock", "1THz"])
    c.check(r.errors == 0, f"{mem}: data")
    last = r.requests[-1]
    c.check(3900 * NS + 260 * NS < last[3] < 7800 * NS,
            f"{mem}: measured read at {last[3] / NS} ns, between the first "
            "and second refresh")
    lat[mem] = [last[4] - last[3]]
    if mem == "ndc16":
        nd = r
diff = [a - b for a, b in zip(lat["ndc16"], lat["baseline"])]
c.check(all(d == 1250 for d in diff),
        f"read hit: NDC - baseline = {[d / NS for d in diff]} ns "
        f"(NDC {[x / NS for x in lat['ndc16']]}, baseline "
        f"{[x / NS for x in lat['baseline']]})")

# responses at the manager vs the command's issue tick
resp = [(t, text) for t, _, text in nd.mgr if text.startswith("mgr resp")]
ok_miss = ok_wr = n_miss = n_wr = 0
for t, text in resp:
    p = text.split()
    issued = int(p[6])
    if p[2] == "RD" and "miss" in text:
        n_miss += 1
        ok_miss += (t - issued == CR + STATIC)
    elif p[2] == "WR":
        n_wr += 1
        ok_wr += (t - issued == CR + STATIC)
c.check(n_miss > 0 and ok_miss == n_miss,
        f"RD miss: {ok_miss}/{n_miss} responses at issue + {CR / NS} ns "
        f"(CL - 1 + 1.25) + {STATIC / NS} ns")
c.check(n_wr > 0 and ok_wr == n_wr,
        f"WR: {ok_wr}/{n_wr} responses at issue + {CR / NS} ns + "
        f"{STATIC / NS} ns")
hits = [(t, text) for t, text in resp if text.split()[2] == "RD" and
        text.endswith("hit") and "VB" not in text]
# an unloaded row hit: second burst tCCD_L (2.5 ns) after the first
exp_hit = 2500 + 7500 + 1250 + 1250 + STATIC
ok_hit = sum(1 for t, text in hits if t - int(text.split()[6]) == exp_hit)
c.check(hits and ok_hit == len(hits),
        f"RD hit: {ok_hit}/{len(hits)} data at the 2nd burst + CL + tBURST"
        f" + 1.25 ns (+ {STATIC / NS} ns)")
c.done()
