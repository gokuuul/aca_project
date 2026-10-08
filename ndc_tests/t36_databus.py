"""T3.6 Data bus (NDC_TASK Sec. 8): with 100 % read misses the HBM data
bus carries only fill and RES data, nothing for the RD misses (design D2:
both RD bursts keep their command and bank timing, neither uses the data
bus).

Run 1: read 2048 new lines (cold cache): bytes read on the HBM data bus
= 0; bytes written = fills x 64.
Run 2: first fill 64 sets with dirty lines (writes), then one read miss
per set, which evicts a dirty line (a second miss would evict the clean
line just filled): bytes read on the data bus = RES x 64."""

from ndc_harness import Checks, NDCMap, line_in, run_script

m = NDCMap()
c = Checks("T3.6 data bus with 100 % read misses")


def bus(r):
    rd = r.intf_stat("dramBytesRead")
    wr = r.intf_stat("dramBytesWritten")
    return rd, wr


# run 1: cold read misses
lines = [0x08000000 + i * 64 for i in range(2048)]
r = run_script("t36_cold", [f"0 R {a:#x} 0" for a in lines] +
               ["20000000 S"],
               max_outstanding=32, trace=False)
rd, wr = bus(r)
misses = r.dev_stat("rdMisses")
c.check(r.errors == 0 and misses == 2048, f"cold: {int(misses)} RD misses")
c.check(r.dev_stat("rdMissBursts") == 2 * misses,
        f"cold: {int(r.dev_stat('rdMissBursts'))} RD bursts on the "
        "command bus (2 per miss)")
c.check(rd == 0, f"cold: {int(rd)} bytes read on the HBM data bus "
        "(expected 0)")
fills = r.mgr_stat("fills")
c.check(wr == fills * 64,
        f"cold: {int(wr)} bytes written = {int(fills)} fills x 64")

# run 2: 64 sets in channel 3 with 16 dirty lines each, then one read
# miss per set
sets = [(bg, bank, 400 + k) for k in range(4) for bg in range(4)
        for bank in range(4)]
script = []
for bg, bank, row in sets:
    script += [f"0 W {line_in(m, 3, 0, bg, bank, row, t):#x} 5"
               for t in range(16)]
# writes are acknowledged when the manager accepts them: let every WR
# reach the device before the reads start
script += ["0 S", "20000000 S"]
for bg, bank, row in sets:
    script += [f"0 R {line_in(m, 3, 0, bg, bank, row, 16):#x} 0"]
# reads are answered before their fills: let the fills and RES finish
script += ["20000000 S"]
r1 = run_script("t36_dirty_writes",
                script[:len(sets) * 16] + ["0 S", "20000000 S"],
                max_outstanding=32, trace=False)
r = run_script("t36_dirty", script, max_outstanding=32, trace=False)
rd, wr = bus(r)
res = r.dev_stat("resIssued")
c.check(r.errors == 0 and res == len(sets),
        f"dirty: {int(res)} RES (every read miss evicts a dirty line)")
c.check(rd == res * 64,
        f"dirty: {int(rd)} bytes read on the data bus = {int(res)} RES x 64"
        " (nothing for the RD misses)")
c.check(wr - bus(r1)[1] == r.mgr_stat("fills") * 64,
        "dirty: bytes written in the read phase = fills x 64")
c.done()
