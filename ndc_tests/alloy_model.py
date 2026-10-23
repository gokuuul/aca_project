"""Python reference model of the Alloy Cache (Qureshi and Loh, MICRO 2012,
Sec. 4) on the Table III HBM3 cache, written from the paper and the Alloy
plan, independently of the C++ code. Used by the mapping test (A1), the
trace checker (A8) and the RowPress field map.

Organisation (Alloy Sec. 4.1): direct-mapped; one TAD (tag and data) per
set; TAD = 8 B tag word + 64 B data = 72 B. HBM3 rows are 1 KB, so a row
holds 14 TADs (1008 B); bytes 1008..1023 are unused. A TAD is read or
written as the aligned 32 B bursts covering it: always exactly 3 (96 B).

Mapping, on a manager's LOCAL line address (channel bits PA[13:12] already
removed, as for NDC):
  set  = line % S,  tag = line // S     (S = 14 x rows; Alloy Sec. 4.1)
  r    = set // 14, slot = set % 14     (r = row id inside the channel)
  pc   = r % 2;  then bank group, bank, DRAM row of r // 2 (assumption:
         consecutive row ids spread over pseudo-channels and banks)
Physically adjacent rows (same pc, bank group, bank; DRAM row +-1) are row
ids r +- 32.

Tag word (8 B, little-endian): bits [0, tag_bits) tag, then V, then D; the
rest stored as 0. The comparator checks the whole stored tag field, so a
flipped unused tag bit gives a false miss (assumption).
"""

from dataclasses import dataclass

from ndc_model import local, phys  # noqa: F401 (re-exported)

KIB, MIB = 1024, 1024 ** 2
LINE = 64
TAD = 72
TAG_WORD = 8
BURST = 32
TAD_BURSTS = 3


@dataclass(frozen=True)
class Loc:
    set: int
    tag: int
    r: int        # row id inside the channel
    slot: int     # TAD slot in the row, 0..13
    pc: int
    bg: int
    bank: int
    row: int      # DRAM row inside the bank


class AlloyMap:
    def __init__(self, chan_bytes=256 * MIB, local_bytes=512 * MIB,
                 row_bytes=1 * KIB, bank_groups=4, banks_per_group=4,
                 pcs=2, tag_bits=None):
        self.row_bytes = row_bytes
        self.bank_groups = bank_groups
        self.banks_per_group = banks_per_group
        self.pcs = pcs
        self.tads_per_row = row_bytes // TAD                     # 14
        self.rows = chan_bytes // row_bytes                       # row ids
        self.sets = self.tads_per_row * self.rows                 # S
        self.lines = local_bytes // LINE
        self.live_tag_bits = max(1, ((self.lines - 1) // self.sets)
                                 .bit_length())
        # stored tag width: live width by default, 42 as in Alloy Sec. 4.1
        self.tag_bits = tag_bits or self.live_tag_bits
        assert self.tag_bits + 2 <= TAG_WORD * 8

    def map(self, a):
        """Location of manager-local byte address a."""
        line = a // LINE
        s, tag = line % self.sets, line // self.sets
        r, slot = divmod(s, self.tads_per_row)
        pc, bg, bank, row = self.row_place(r)
        return Loc(s, tag, r, slot, pc, bg, bank, row)

    def row_place(self, r):
        """(pc, bank group, bank, DRAM row) of row id r."""
        pc, rp = r % self.pcs, r // self.pcs
        bg = rp % self.bank_groups
        rp //= self.bank_groups
        return pc, bg, rp % self.banks_per_group, rp // self.banks_per_group

    def row_id(self, pc, bg, bank, row):
        """Inverse of row_place."""
        return ((row * self.banks_per_group + bank) * self.bank_groups
                + bg) * self.pcs + pc

    def line_addr(self, s, tag):
        """Local line address of the line with this set and tag (rebuilds
        a victim's address)."""
        return (tag * self.sets + s) * LINE

    def tad_offset(self, slot):
        """Byte offset of a TAD inside its row."""
        return slot * TAD

    def burst_window(self, slot):
        """(first byte, size) of the aligned bursts covering a TAD."""
        start = self.tad_offset(slot) // BURST * BURST
        return start, TAD_BURSTS * BURST

    def pc_local_addr(self, l):
        """Address of l's burst window inside its pseudo-channel's own
        (non-interleaved) range. gem5 numbers banks b = bank *
        bank_groups + bg; RoRaBaCoCh puts the column lowest, then the bank,
        then the row."""
        b = l.bank * self.bank_groups + l.bg
        nbanks = self.bank_groups * self.banks_per_group
        return (l.row * nbanks + b) * self.row_bytes + \
            self.burst_window(l.slot)[0]

    def pc_bytes(self):
        return self.rows * self.row_bytes // self.pcs

    def device_addr(self, l):
        """Device address in the channel: pseudo-channel pc owns
        [pc x pc_bytes, (pc + 1) x pc_bytes)."""
        return l.pc * self.pc_bytes() + self.pc_local_addr(l)

    def gem5_decode(self, pc_local):
        """gem5's RoRaBaCoCh decode of a pseudo-channel local address:
        (bank group, bank in group, row)."""
        rr = pc_local // self.row_bytes
        nbanks = self.bank_groups * self.banks_per_group
        b = rr % nbanks
        return b % self.bank_groups, b // self.bank_groups, rr // nbanks

    def neighbours(self, r):
        """Row ids physically next to row id r (same bank, row +- 1)."""
        step = self.pcs * self.bank_groups * self.banks_per_group
        return [n for n in (r - step, r + step) if 0 <= n < self.rows]

    def field_of(self, bit):
        """(slot, field, bit in field) of bit offset `bit` of a row. Fields:
        TagLive, TagUnused (stored tag bits above the live width), V, D,
        WordUnused (rest of the tag word), Data, RowUnused."""
        byte = bit // 8
        slot, off = divmod(byte, TAD)
        if slot >= self.tads_per_row:
            return None, "RowUnused", bit - self.tads_per_row * TAD * 8
        b = bit - slot * TAD * 8
        if off >= TAG_WORD:
            return slot, "Data", b - TAG_WORD * 8
        if b < self.live_tag_bits:
            return slot, "TagLive", b
        if b < self.tag_bits:
            return slot, "TagUnused", b
        if b == self.tag_bits:
            return slot, "V", 0
        if b == self.tag_bits + 1:
            return slot, "D", 0
        return slot, "WordUnused", b - self.tag_bits - 2

    def encode_tag_word(self, tag, v, d):
        assert 0 <= tag < (1 << self.tag_bits)
        w = tag | (int(v) << self.tag_bits) | (int(d) << (self.tag_bits + 1))
        return w.to_bytes(TAG_WORD, "little")

    def decode_tag_word(self, word):
        w = int.from_bytes(word, "little")
        return (w & ((1 << self.tag_bits) - 1),
                bool((w >> self.tag_bits) & 1),
                bool((w >> (self.tag_bits + 1)) & 1))


class AlloyCache:
    """Byte-level direct-mapped Alloy policy on one manager. Rows are real
    bytes, so a flipped bit changes later decisions (RowPress studies).
    Each access returns its local/far commands, in issue order:
      read  hit           RD
      read  miss          RD, FAR_RD, WR(fill, D=0) [+ FAR_WR dirty victim]
      write hit           RD, WR(D=1)
      write miss          RD, WR(D=1)               [+ FAR_WR dirty victim]
    which equals the ISPASS'23 Table II counts (1/3/4/2/2/3). The dirty
    victim's data comes from the RD (the TAD carries it)."""

    def __init__(self, amap=None):
        self.map = amap or AlloyMap()
        self.rows = {}        # row id -> bytearray(row_bytes)
        self.memory = {}      # line address -> 64 B (main memory)

    def row(self, r):
        if r not in self.rows:
            self.rows[r] = bytearray(self.map.row_bytes)
        return self.rows[r]

    def read_tad(self, l):
        o = self.map.tad_offset(l.slot)
        tad = self.row(l.r)[o:o + TAD]
        tag, v, d = self.map.decode_tag_word(tad[:TAG_WORD])
        return tag, v, d, bytes(tad[TAG_WORD:])

    def write_tad(self, l, tag, v, d, data):
        assert len(data) == LINE
        o = self.map.tad_offset(l.slot)
        self.row(l.r)[o:o + TAD] = self.map.encode_tag_word(tag, v, d) + \
            data

    def mem_read(self, a):
        return self.memory.get(a, bytes(LINE))

    def access(self, a, write=False, data=None):
        """One 64 B request at local line address a. Returns (hit, cmds,
        read data or None)."""
        a -= a % LINE
        l = self.map.map(a)
        tag, v, d, old = self.read_tad(l)
        cmds = ["RD"]
        hit = v and tag == l.tag
        if hit and not write:
            return True, cmds, old
        if not hit and v and d:
            victim = self.map.line_addr(l.set, tag)
            self.memory[victim] = old
            cmds.append("FAR_WR")
        if write:
            self.write_tad(l, l.tag, True, True, data)
            cmds.append("WR")
            return hit, cmds, None
        fill = self.mem_read(a)
        cmds += ["FAR_RD", "WR"]
        self.write_tad(l, l.tag, True, False, fill)
        return False, cmds, fill

    def flip(self, r, bit):
        """Flip bit `bit` of row id r (a modelled read-disturbance flip)."""
        self.row(r)[bit // 8] ^= 1 << (bit % 8)


def _check():
    """Self-check of the model's invariants; prints PASS/FAIL lines."""
    import random

    m = AlloyMap()
    ok = True

    def report(name, cond, detail=""):
        nonlocal ok
        ok &= cond
        print(f"{'PASS' if cond else 'FAIL'} {name} {detail}")

    report("geometry", m.tads_per_row == 14 and m.rows == 262144 and
           m.sets == 3670016 and m.live_tag_bits == 2,
           f"tads/row {m.tads_per_row} rows {m.rows} sets {m.sets} "
           f"tag bits {m.live_tag_bits}")

    rng = random.Random(1)
    rt = all(m.line_addr(l.set, l.tag) == a
             for a in (rng.randrange(m.lines) * LINE for _ in range(10000))
             for l in [m.map(a)])
    report("round trip line -> (set, tag) -> line", rt)

    win = all(o <= m.tad_offset(s) and
              m.tad_offset(s) + TAD <= o + n and o + n <= m.row_bytes
              for s in range(m.tads_per_row)
              for o, n in [m.burst_window(s)])
    report("every TAD fits 3 aligned bursts inside the row", win)

    ls = [m.map(i * LINE) for i in range(15)]
    report("14 consecutive lines fill slots 0..13 of one row",
           [l.slot for l in ls[:14]] == list(range(14)) and
           len({l.r for l in ls[:14]}) == 1 and ls[14].r == ls[0].r + 1)

    dec = all(m.gem5_decode(m.pc_local_addr(l)) == (l.bg, l.bank, l.row)
              for a in (rng.randrange(m.lines) * LINE for _ in range(10000))
              for l in [m.map(a)])
    report("gem5 RoRaBaCoCh decode matches the placement", dec)

    inv = all(m.row_id(*m.row_place(r)) == r
              for r in (rng.randrange(m.rows) for _ in range(10000)))
    report("row_place / row_id inverse", inv)

    fields = {}
    for b in range(m.row_bytes * 8):
        f = m.field_of(b)[1]
        fields[f] = fields.get(f, 0) + 1
    report("field map of one row", fields == {
        "TagLive": 14 * 2, "V": 14, "D": 14, "WordUnused": 14 * 60,
        "Data": 14 * 512, "RowUnused": 128}, str(fields))

    # Table II command counts
    c = AlloyCache(m)
    d1, d2 = bytes([1]) * LINE, bytes([2]) * LINE
    x, y = 0, m.sets * LINE                  # same set, different tag
    counts = [len(c.access(x)[1]),           # read miss, invalid victim
              len(c.access(x)[1]),           # read hit
              len(c.access(x, True, d1)[1]),  # write hit
              len(c.access(y)[1]),           # read miss, dirty victim
              len(c.access(x, True, d2)[1]),  # write miss, clean victim
              len(c.access(y, True, d1)[1]),  # write miss, dirty victim
              len(c.access(x)[1])]           # read miss, dirty victim
    report("Table II counts", counts == [3, 1, 2, 4, 2, 3, 4], str(counts))
    report("dirty victims written back with their data",
           c.memory.get(x) == d2 and c.access(x)[2] == d2)

    # a flipped V bit drops a dirty line: its write is lost
    c = AlloyCache(m)
    c.access(x, True, d1)
    l = m.map(x)
    c.flip(l.r, l.slot * TAD * 8 + m.tag_bits)
    hit, cmds, data = c.access(x)
    report("flipped V bit: dirty line lost", not hit and data != d1 and
           "FAR_WR" not in cmds)

    print("ALL PASS" if ok else "SOME FAILED")
    return ok


if __name__ == "__main__":
    raise SystemExit(0 if _check() else 1)
