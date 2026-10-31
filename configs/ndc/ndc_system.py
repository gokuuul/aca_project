# The NDC paper's Table III system ("Simulation" column), Phase 2 baseline:
#
#   8 x [X86 O3 core, 3.2 GHz, 8-wide, 192-entry ROB]
#     -> private L1I 32 KiB + L1D 32 KiB (8-way, 64 B, 4 cycles)
#     -> private L2 256 KiB (8-way, 64 B, 12 cycles)
#     -> system crossbar (point of coherence, snoop filter); no SRAM L3
#     -> memory: DRAMCacheMemory (1 GiB DRAM cache = the L3, then DDR4),
#                NDCMemory, AlloyMemory, or NoCacheMemory (reference:
#                DDR4 only)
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
from ndc_memory import (
    AlloyMemory,
    DRAMCacheMemory,
    NDCMemory,
    NoCacheMemory,
)

CPU_CLOCK = "3.2GHz"                     # NDC Table III


# Cache and L1-L2 bus latencies in core cycles, tuned so the pointer chase
# of T2.2 measures the NDC Table III load-to-use latencies: L1 hit 4 cycles,
# L2 hit 12 cycles (ASSUMPTIONS A2.12). Load-to-use =
#   L1 hit: L1_LOOKUP + 1 (O3 core)
#   L2 hit: L1_LOOKUP + L2BUS_REQ + L2_LOOKUP + L2_RESP + L2BUS_RESP
#           + L1_RESP + 1 (O3 core)
L1_LOOKUP = 3          # tag and data looked up in parallel
L1_RESP = 1            # L1 fill -> core
L2_LOOKUP = 5
L2_RESP = 1            # L2 response latency
L2BUS_REQ = 0          # L2XBar frontend latency (private L2, no shared bus)
L2BUS_RESP = 0         # L2XBar response latency


def _cache(size, assoc, lookup, response, mshrs, tgts,
           writeback_clean=False):
    """A classic cache without prefetcher. Tag and data are looked up in
    parallel (sequential_access=False), so a hit costs max(tag, data) =
    lookup cycles; response = cycles to send a fill upwards."""
    return Cache(size=size, assoc=assoc,
                 tag_latency=lookup, data_latency=lookup,
                 response_latency=response,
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
        self.l2buses = [L2XBar(frontend_latency=L2BUS_REQ, forward_latency=0,
                               response_latency=L2BUS_RESP)
                        for _ in range(n)]
        for i, cpu in enumerate(board.get_processor().get_cores()):
            # MSHRs / targets: stdlib defaults (not in Table III)
            l2 = self.add_root_child(
                f"l2-cache-{i}",
                _cache("256KiB", 8, L2_LOOKUP, L2_RESP, 20, 12))
            l1i = l2.add_child(
                f"l1i-cache-{i}",
                _cache("32KiB", 8, L1_LOOKUP, L1_RESP, 16, 20,
                       writeback_clean=True))
            l1d = l2.add_child(
                f"l1d-cache-{i}",
                _cache("32KiB", 8, L1_LOOKUP, L1_RESP, 16, 20))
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


MEMORY_KINDS = ["dram_cache", "ndc16", "ndc8", "alloy", "none"]


# Atomic-access latency of the 'none' system at the 3.2 GHz board clock:
# far bridge 30 ns (96 cycles of 313 ps, rounded up to whole cycles,
# bridge.cc) + DDR4 tRP + tRCD + tCL = 45 ns (DRAMInterface::accessLatency).
# The Phase 4-mini fast-forward (item 3) gives the DRAM-cache managers this
# same latency, so every design runs the same guest timeline on atomic.
ATOMIC_LATENCY_NONE = "75048ps"


def make_memory(kind, vb_entries=16, eager_writes=False,
                diag_shadow=False, replacement="paper", atomic_latency="",
                cache_size="1GiB", max_row_accesses=0,
                track_row_opens=False, rowpress_enable=False,
                rowpress_scale=1.0, rowpress_target="all"):
    """'dram_cache' (Table III, baseline policy), 'ndc16' / 'ndc8'
    (Native DRAM Cache, Phase 3), 'alloy' (direct-mapped Alloy Cache, no
    predictor; vb_entries and replacement do not apply) or 'none'
    (reference). diag_shadow and
    replacement are diagnostic-only (Phase 4-mini item 2); atomic_latency
    (e.g. "75048ps") fixes the DRAM-cache managers' atomic-access latency
    (the 'none' system's own atomic latency: see ATOMIC_LATENCY_NONE).
    cache_size: 1 GiB is Table III (the paper configuration); 256 MiB is
    the Phase 4-mini item 4 diagnostic."""
    if kind == "dram_cache":
        return DRAMCacheMemory(cache_size=cache_size, diag_shadow=diag_shadow,
                               max_row_accesses=max_row_accesses,
                               track_row_opens=track_row_opens,
                               rowpress_enable=rowpress_enable,
                               rowpress_scale=rowpress_scale,
                               rowpress_target=rowpress_target,
                               atomic_latency=atomic_latency)
    if kind in ("ndc16", "ndc8"):
        return NDCMemory(cache_size=cache_size,
                         ways=16 if kind == "ndc16" else 8,
                         max_row_accesses=max_row_accesses,
                         track_row_opens=track_row_opens,
                         rowpress_enable=rowpress_enable,
                         rowpress_scale=rowpress_scale,
                         rowpress_target=rowpress_target,
                         vb_entries=vb_entries, eager_writes=eager_writes,
                         diag_shadow=diag_shadow, replacement=replacement,
                         atomic_latency=atomic_latency)
    if kind == "alloy":
        return AlloyMemory(cache_size=cache_size, eager_writes=eager_writes,
                           diag_shadow=diag_shadow,
                           atomic_latency=atomic_latency,
                           max_row_accesses=max_row_accesses,
                           track_row_opens=track_row_opens,
                           rowpress_enable=rowpress_enable,
                           rowpress_scale=rowpress_scale,
                           rowpress_target=rowpress_target)
    if kind == "none":
        return NoCacheMemory()
    raise ValueError(kind)


def configure_o3(processor_or_cores):
    """NDC Table III: 8-wide, 192-entry ROB. Everything else (IQ, LQ/SQ,
    physical registers, branch predictor) keeps gem5's O3 defaults; they
    are listed by the T2.1 checklist. Takes a processor (its current cores)
    or a list of cores (e.g. the O3 side of a switchable processor)."""
    cores = (processor_or_cores.get_cores()
             if hasattr(processor_or_cores, "get_cores")
             else processor_or_cores)
    for core in cores:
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
