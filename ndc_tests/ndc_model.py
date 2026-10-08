"""Python reference model of the NDC (NDC_TASK Sec. 4), written from the
task text, independently of the C++ code. Used by the T3.1 mapping check
and, later, by the T3.10 trace checker.

Address mapping (NDC_TASK Sec. 4.4), on a manager's LOCAL address (channel
bits PA[13:12] already removed):
  bit 6        pseudo-channel
  bit 7        bank group bit 0
  bits 8..11   low tag (NDC16); NDC8: bits 8..10 low tag, bit 11 = half
  bit 12       bank group bit 1
  bits 13..14  bank in the bank group
  next rows    row
  the rest     high tag
"""

from dataclasses import dataclass

KIB, MIB = 1024, 1024 ** 2


def _log2(x):
    assert x & (x - 1) == 0
    return x.bit_length() - 1


def _bit(a, i):
    return (a >> i) & 1


def _field(a, lsb, width):
    return (a >> lsb) & ((1 << width) - 1)


@dataclass(frozen=True)
class Loc:
    pc: int
    bg: int
    bank: int
    row: int
    half: int
    tag: int


class NDCMap:
    def __init__(self, ways=16, pc_bytes=128 * MIB, local_bytes=512 * MIB,
                 row_bytes=1 * KIB, bank_groups=4, banks_per_group=4):
        self.ways = ways
        self.row_bytes = row_bytes
        self.bank_groups = bank_groups
        self.banks_per_group = banks_per_group
        self.halves = row_bytes // (ways * 64)
        self.rows = pc_bytes // row_bytes // (bank_groups * banks_per_group)
        self.row_bits = _log2(self.rows)
        self.low_tag_bits = _log2(ways)                 # 4 (NDC16) / 3
        self.index_top = 12 + 1 + 2 + self.row_bits      # bg1, bank, row
        self.high_tag_bits = _log2(local_bytes) - self.index_top

    def map(self, a):
        pc = _bit(a, 6)
        bg0 = _bit(a, 7)
        low_tag = _field(a, 8, self.low_tag_bits)
        half = _bit(a, 11) if self.halves == 2 else 0
        bg1 = _bit(a, 12)
        bank = _field(a, 13, 2)
        row = _field(a, 15, self.row_bits)
        high_tag = _field(a, self.index_top, self.high_tag_bits)
        return Loc(pc, bg0 | (bg1 << 1), bank, row, half,
                   low_tag | (high_tag << self.low_tag_bits))

    def set_in_pc(self, l):
        return (((l.row * self.banks_per_group + l.bank) * self.bank_groups
                 + l.bg) * self.halves + l.half)

    def device_addr(self, l, way=0):
        pc_local = self.set_in_pc(l) * (self.row_bytes // self.halves) + \
            way * 64
        return ((pc_local >> 6) << 7) | (l.pc << 6) | (pc_local & 63)

    def gem5_decode(self, dev):
        """gem5's RoRaBaCoCh decode of the pseudo-channel holding dev:
        (pc, bank group, bank in group, row). gem5 numbers banks
        b = bank * bank_groups + bg and takes bg = b % bank_groups."""
        pc = _bit(dev, 6)
        pc_local = ((dev >> 7) << 6) | (dev & 63)
        r = pc_local // self.row_bytes
        nbanks = self.bank_groups * self.banks_per_group
        b = r % nbanks
        return pc, b % self.bank_groups, b // self.bank_groups, r // nbanks

    def line_addr(self, l):
        """Local line address of the line with this set and tag (the
        inverse of map)."""
        a = (l.pc << 6) | ((l.bg & 1) << 7)
        a |= (l.tag & ((1 << self.low_tag_bits) - 1)) << 8
        if self.halves == 2:
            a |= l.half << 11
        a |= (l.bg >> 1) << 12
        a |= l.bank << 13
        a |= l.row << 15
        a |= (l.tag >> self.low_tag_bits) << self.index_top
        return a


def phys(local, channel):
    """Physical address of a manager-local address: channel bits PA[13:12]
    inserted (NDC_TASK Sec. 5)."""
    return ((local >> 12) << 14) | (channel << 12) | (local & 0xfff)


def local(paddr):
    """Manager-local address and channel of a physical address."""
    return ((paddr >> 14) << 12) | (paddr & 0xfff), (paddr >> 12) & 3
