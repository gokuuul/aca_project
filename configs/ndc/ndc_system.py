# The NDC paper's Table III system ("Simulation" column), Phase 2 baseline:
#
#   8 x [X86 O3 core, 3.2 GHz, 8-wide, 192-entry ROB]
#     -> private L1I 32 KiB + L1D 32 KiB (8-way, 64 B, 4 cycles)
#     -> private L2 256 KiB (8-way, 64 B, 12 cycles)
#     -> system crossbar (point of coherence, snoop filter); no SRAM L3
#     -> memory: DRAMCacheMemory (1 GiB DRAM cache = the L3, then DDR4)
#                or NoCacheMemory (reference: DDR4 only)
#
# No prefetchers (none in Table III; the stdlib caches would add a stride
# prefetcher, so the caches here are built explicitly).

import os
import sys

from m5.objects import Cache, L2XBar

from gem5.components.boards.abstract_board import AbstractBoard
from gem5.components.cachehierarchies.classic.private_l1_private_l2_cache_hierarchy import (
    PrivateL1PrivateL2CacheHierarchy,
)
from gem5.isas import ISA
from gem5.utils.override import overrides

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_memory import DRAMCacheMemory, NoCacheMemory

CPU_CLOCK = "3.2GHz"                     # NDC Table III


def _cache(size, assoc, latency, mshrs, tgts, writeback_clean=False):
    """A classic cache with the given hit latency (cycles) and no
    prefetcher. tag and data are looked up in parallel
    (sequential_access=False), so a hit costs max(tag, data) = latency."""
    return Cache(size=size, assoc=assoc,
                 tag_latency=latency, data_latency=latency,
                 response_latency=1,
                 mshrs=mshrs, tgts_per_mshr=tgts,
                 writeback_clean=writeback_clean)


class NDCCacheHierarchy(PrivateL1PrivateL2CacheHierarchy):
    """Private L1I/L1D and private L2 per core (NDC Table III), wired like
    the stdlib PrivateL1PrivateL2CacheHierarchy (whose page-table walkers
    use the L2 bus: no walk cache), but with every cache parameter set
    here and no prefetchers."""

    def __init__(self):
        super().__init__(l1d_size="32KiB", l1i_size="32KiB",
                         l2_size="256KiB")

    @overrides(PrivateL1PrivateL2CacheHierarchy)
    def incorporate_cache(self, board: AbstractBoard) -> None:
        board.connect_system_port(self.membus.cpu_side_ports)
        for _, port in board.get_mem_ports():
            self.membus.mem_side_ports = port

        n = board.get_processor().get_num_cores()
        self.l2buses = [L2XBar() for _ in range(n)]
        for i, cpu in enumerate(board.get_processor().get_cores()):
            # MSHRs / targets: stdlib defaults (not in Table III)
            l2 = self.add_root_child(
                f"l2-cache-{i}", _cache("256KiB", 8, 12, 20, 12))
            l1i = l2.add_child(
                f"l1i-cache-{i}",
                _cache("32KiB", 8, 4, 16, 20, writeback_clean=True))
            l1d = l2.add_child(
                f"l1d-cache-{i}", _cache("32KiB", 8, 4, 16, 20))
            self.l2buses[i].mem_side_ports = l2.cache.cpu_side
            self.membus.cpu_side_ports = l2.cache.mem_side
            l1i.cache.mem_side = self.l2buses[i].cpu_side_ports
            l1d.cache.mem_side = self.l2buses[i].cpu_side_ports
            cpu.connect_icache(l1i.cache.cpu_side)
            cpu.connect_dcache(l1d.cache.cpu_side)
            self._connect_table_walker(i, cpu)
            if board.get_processor().get_isa() == ISA.X86:
                cpu.connect_interrupt(self.membus.mem_side_ports,
                                      self.membus.cpu_side_ports)
            else:
                cpu.connect_interrupt()

        if board.has_coherent_io():
            self._setup_io_cache(board)


def make_memory(kind):
    """'dram_cache' (Table III, baseline policy) or 'none' (reference)."""
    if kind == "dram_cache":
        return DRAMCacheMemory()
    if kind == "none":
        return NoCacheMemory()
    raise ValueError(kind)


def configure_o3(processor):
    """NDC Table III: 8-wide, 192-entry ROB. Everything else (IQ, LQ/SQ,
    physical registers, branch predictor) keeps gem5's O3 defaults; they
    are listed by the T2.1 checklist."""
    for core in processor.get_cores():
        cpu = core.core
        if not hasattr(cpu, "numROBEntries"):
            continue                       # KVM / atomic cores
        cpu.fetchWidth = 8
        cpu.decodeWidth = 8
        cpu.renameWidth = 8
        cpu.dispatchWidth = 8
        cpu.issueWidth = 8
        cpu.wbWidth = 8
        cpu.commitWidth = 8
        cpu.numROBEntries = 192
