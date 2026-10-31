# Memory systems of the NDC paper's Table III (Phase 2), as gem5 standard
# library memory components, so a board sees them as plain 2 GiB memory.
#
# DRAMCacheMemory (the DRAM cache is the L3):
#
#   board memory ports (one per HBM3 channel, interleaved on PA[13:12])
#     -> 4 x PolicyManager   (direct-mapped baseline; 256 MiB of cache each)
#          loc_req_port -> HBMCtrl: 2 x HBM3_6400_1x32 pseudo-channels
#          far_req_port -> far_xbar
#     far_xbar -> Bridge (30 ns each way: 60 ns round trip) -> DDR4-3200
#
# NoCacheMemory (reference system without a DRAM cache):
#
#   board memory port -> Bridge (30 ns each way) -> DDR4-3200
#
# Where the data lives: in DRAMCacheMemory the managers own the backing
# store of main memory (they are in the address map), and the HBM and DDR4
# interfaces are timing-only (null), as in ISPASS'23 (ASSUMPTIONS A2.2).
# In NoCacheMemory the DDR4 interface owns it.

import os
import sys
from typing import List, Sequence, Tuple

from m5.objects import (
    AddrRange,
    AlloyHBMCtrl,
    AlloyManager,
    Bridge,
    HBMCtrl,
    MemCtrl,
    NDCHBMCtrl,
    NDCManager,
    NoncoherentXBar,
    PolicyManager,
    Port,
)

from gem5.components.boards.abstract_board import AbstractBoard
from gem5.components.memory.abstract_memory_system import (
    AbstractMemorySystem,
)
from gem5.utils.override import overrides

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_dram import (
    ALLOY_HBM3_6400_1x32,
    DDR4_3200_8x8,
    HBM3_6400_1x32,
    NDC_HBM3_6400_1x32,
)

GiB = 1024 ** 3


def _rowpress(intf, max_row_accesses, track_row_opens,
              rowpress_enable=False, rowpress_scale=1.0,
              rowpress_target="all"):
    """Apply the read-disturbance knobs to one DRAM-cache interface."""
    if max_row_accesses:
        intf.max_accesses_per_row = max_row_accesses
    if track_row_opens:
        intf.track_row_opens = True
    if rowpress_enable:
        intf.rowpress_enable = True
        intf.rowpress_threshold_scale = rowpress_scale
        intf.rowpress_target = rowpress_target
    return intf
MiB = 1024 ** 2


def _size(s):
    """'2GiB' / '256MiB' / int -> bytes"""
    if isinstance(s, int):
        return s
    for unit, mult in (("GiB", GiB), ("MiB", MiB)):
        if s.endswith(unit):
            return int(s[: -len(unit)]) * mult
    raise ValueError(s)


# Static latency of every DRAM controller (HBMCtrl and the DDR4 MemCtrl),
# applied as frontend and as backend (gem5's MemCtrl default, 10 ns + 10 ns,
# as in ISPASS'23 and the NDC paper's framework; decision Q17). Phase 4 runs
# a sensitivity study with 0 ns.
DEFAULT_MEM_CTRL_STATIC_LATENCY = "10ns"


def _diag_shadow(on, chan_cache):
    """Diagnostic shadow-cache parameter, only when asked for (the
    defaults stay off)."""
    return {"diag_shadow_lines": chan_cache // 64} if on else {}


def _atomic_latency(latency):
    """Fixed atomic-access latency of a manager, only when asked for."""
    return {"atomic_latency": latency} if latency else {}


def _add_far_link(owner, link_delay, mem_range, ctrl_latency):
    """Bridge (link_delay each way) into a DDR4-3200 controller. The bridge
    buffers hold 128 requests/responses, more than the ~40 in flight needed
    to cover 25.6 GB/s over a ~100 ns round trip, so they never limit
    bandwidth."""
    owner.far_bridge = Bridge(delay=link_delay, req_size=128, resp_size=128,
                              ranges=[mem_range])
    owner.far_mem_ctrl = MemCtrl(                   # FR-FCFS by default
        static_frontend_latency=ctrl_latency,
        static_backend_latency=ctrl_latency)
    owner.far_mem_ctrl.dram = DDR4_3200_8x8(range=mem_range)
    owner.far_bridge.mem_side_port = owner.far_mem_ctrl.port


class DRAMCacheMemory(AbstractMemorySystem):
    """Table III memory: 1 GiB DRAM cache over 4 HBM3-6400 channels (one
    PolicyManager per channel, chosen by PA[13:12]), then a 60 ns
    round-trip link to 2 GiB of DDR4-3200."""

    def __init__(self, size="2GiB", cache_size="1GiB", channels=4,
                 channel_bits=(12, 13), policy="CascadeLakeNoPartWrs",
                 link_delay="30ns",
                 mem_ctrl_static_latency=DEFAULT_MEM_CTRL_STATIC_LATENCY,
                 diag_shadow=False, atomic_latency="",
                 max_row_accesses=0, track_row_opens=False,
                 rowpress_enable=False, rowpress_scale=1.0,
                 rowpress_target="all"):
        super().__init__()
        self._ctrl_latency = mem_ctrl_static_latency
        self._max_row_accesses = max_row_accesses
        self._track_row_opens = track_row_opens
        self._size = _size(size)
        self._cache_size = _size(cache_size)
        self._channels = channels
        self._channel_bits = list(channel_bits)
        assert len(self._channel_bits) == (channels - 1).bit_length(), \
            "need log2(channels) interleave bits"
        self._link_delay = link_delay
        chan_cache = self._cache_size // channels

        self.managers = [
            PolicyManager(
                dram_cache_size=f"{chan_cache}B",
                loc_mem_policy=policy,
                # ISPASS'23 values, not in the NDC paper (NDC_TASK Sec. 5)
                orb_max_size=128,
                crb_max_size=32,
                static_frontend_latency="10ns",
                static_backend_latency="10ns",
                # oracle knobs: must never be on in Phase 2+ runs (the
                # T2.1 checklist checks; their uses are commented out in
                # policy_manager.cc, but always_hit defaults to True)
                always_hit=False,
                always_dirty=False,
                # HBM3 numbers for the atomic-mode latency estimate only
                tRP="7.5ns", tRCD_RD="7.5ns", tRL="7.5ns",
                # counting only: 3C miss split (Phase 4-mini item 2)
                **_diag_shadow(diag_shadow, chan_cache),
                **_atomic_latency(atomic_latency),
            )
            for _ in range(channels)
        ]
        # one HBM3 channel per manager: two pseudo-channels splitting the
        # channel's device range [0, chan_cache) on address bit 6 (the bit
        # HBMCtrl uses, hbm_ctrl.cc:229)
        self.loc_mem_ctrls = [
            HBMCtrl(
                static_frontend_latency=mem_ctrl_static_latency,
                static_backend_latency=mem_ctrl_static_latency,
                dram=_rowpress(HBM3_6400_1x32(
                    range=AddrRange(0, size=chan_cache, masks=[1 << 6],
                                    intlvMatch=0),
                    # one device per pseudo-channel holds its half of the
                    # channel's cache (128 MiB at 1 GiB, as before)
                    device_size=f"{chan_cache // 2}B",
                    in_addr_map=False, null=True),
                    max_row_accesses, track_row_opens,
                    rowpress_enable, rowpress_scale, rowpress_target),
                dram_2=_rowpress(HBM3_6400_1x32(
                    range=AddrRange(0, size=chan_cache, masks=[1 << 6],
                                    intlvMatch=1),
                    device_size=f"{chan_cache // 2}B",
                    in_addr_map=False, null=True),
                    max_row_accesses, track_row_opens,
                    rowpress_enable, rowpress_scale, rowpress_target),
            )
            for _ in range(channels)
        ]
        for mgr, hbm in zip(self.managers, self.loc_mem_ctrls):
            mgr.loc_req_port = hbm.port

        # shared path to main memory: a crossbar without latency of its
        # own (the link latency is all in the bridge), wide enough
        # (64 B/cycle) not to limit 25.6 GB/s
        self.far_xbar = NoncoherentXBar(width=64, frontend_latency=0,
                                        forward_latency=0,
                                        response_latency=0)
        for mgr in self.managers:
            mgr.far_req_port = self.far_xbar.cpu_side_ports

    @overrides(AbstractMemorySystem)
    def incorporate_memory(self, board: AbstractBoard) -> None:
        pass

    @overrides(AbstractMemorySystem)
    def get_mem_ports(self) -> Sequence[Tuple[AddrRange, Port]]:
        return [(mgr.range, mgr.port) for mgr in self.managers]

    @overrides(AbstractMemorySystem)
    def get_memory_controllers(self) -> List:
        return self.managers

    @overrides(AbstractMemorySystem)
    def get_mem_interfaces(self) -> List:
        # the managers own the backing store of main memory
        return self.managers

    @overrides(AbstractMemorySystem)
    def get_size(self) -> int:
        return self._size

    @overrides(AbstractMemorySystem)
    def set_memory_range(self, ranges: List[AddrRange]) -> None:
        if len(ranges) != 1 or ranges[0].size() != self._size:
            raise Exception("DRAMCacheMemory needs one range of its size")
        self._range = ranges[0]
        # manager i owns the lines whose PA[13:12] == i (NDC_TASK Sec. 5)
        masks = [1 << b for b in self._channel_bits]
        for i, mgr in enumerate(self.managers):
            mgr.range = AddrRange(self._range.start, size=self._size,
                                  masks=masks, intlvMatch=i)
        # the DDR4 behind the link holds no data here (the managers do)
        _add_far_link(self, self._link_delay, self._range,
                      self._ctrl_latency)
        self.far_mem_ctrl.dram.null = True
        self.far_mem_ctrl.dram.in_addr_map = False
        self.far_xbar.mem_side_ports = self.far_bridge.cpu_side_port

    @overrides(AbstractMemorySystem)
    def get_uninterleaved_range(self) -> List[AddrRange]:
        return [self._range]


class NDCMemory(DRAMCacheMemory):
    """The same Table III memory with the Native DRAM Cache (Phase 3): one
    NDCManager + NDCHBMCtrl per HBM3 channel, chosen by PA[13:12]. The
    HBM3 settings, link and DDR4 are those of DRAMCacheMemory; ways = 16
    (NDC16) or 8 (NDC8)."""

    def __init__(self, size="2GiB", cache_size="1GiB", channels=4,
                 channel_bits=(12, 13), ways=16, vb_entries=16,
                 link_delay="30ns",
                 mem_ctrl_static_latency=DEFAULT_MEM_CTRL_STATIC_LATENCY,
                 seed=1, eager_writes=False, diag_shadow=False,
                 replacement="paper", atomic_latency="",
                 max_row_accesses=0, track_row_opens=False,
                 rowpress_enable=False, rowpress_scale=1.0,
                 rowpress_target="all"):
        AbstractMemorySystem.__init__(self)
        self._ctrl_latency = mem_ctrl_static_latency
        self._size = _size(size)
        self._cache_size = _size(cache_size)
        self._channels = channels
        self._channel_bits = list(channel_bits)
        assert len(self._channel_bits) == (channels - 1).bit_length(), \
            "need log2(channels) interleave bits"
        self._link_delay = link_delay
        chan_cache = self._cache_size // channels
        local_bytes = self._size // channels

        def ndc_pc(ch, pc):
            # each pseudo-channel holds its share of the cache (real bytes
            # in its NDC device, A3.5) on the channel's device range
            _i = NDC_HBM3_6400_1x32(
                range=AddrRange(0, size=chan_cache, masks=[1 << 6],
                                intlvMatch=pc),
                in_addr_map=False,
                # one device per pseudo-channel: the NDC map takes the
                # pseudo-channel's cache size from it (128 MiB at 1 GiB)
                device_size=f"{chan_cache // 2}B",
                ndc_ways=ways,
                ndc_vb_entries=vb_entries,
                ndc_local_bytes=f"{local_bytes}B",
                ndc_seed=seed + 2 * ch + pc,
                # diagnostic only; "paper" is NDC Sec. IV-C
                **({} if replacement == "paper"
                   else {"ndc_diag_replacement": replacement}))
            _rowpress(_i, max_row_accesses, track_row_opens,
                      rowpress_enable, rowpress_scale, rowpress_target)
            return _i

        self.managers = [
            NDCManager(
                # ISPASS'23 values, not in the NDC paper (NDC_TASK Sec. 5)
                orb_max_size=128,
                crb_max_size=32,
                wb_buffer_size=64,
                static_frontend_latency="10ns",
                static_backend_latency="10ns",
                # diagnostic only: 3C miss split (Phase 4-mini item 2)
                **_diag_shadow(diag_shadow, chan_cache),
                **_atomic_latency(atomic_latency))
            for _ in range(channels)
        ]
        # each controller names its manager (the manager cannot name the
        # controller: that reference would loop through System.memories)
        self.loc_mem_ctrls = [
            NDCHBMCtrl(
                ndc_manager=self.managers[ch],
                ndc_eager_writes=eager_writes,
                static_frontend_latency=mem_ctrl_static_latency,
                static_backend_latency=mem_ctrl_static_latency,
                dram=ndc_pc(ch, 0),
                dram_2=ndc_pc(ch, 1))
            for ch in range(channels)
        ]
        for mgr, ctrl in zip(self.managers, self.loc_mem_ctrls):
            mgr.loc_req_port = ctrl.port

        self.far_xbar = NoncoherentXBar(width=64, frontend_latency=0,
                                        forward_latency=0,
                                        response_latency=0)
        for mgr in self.managers:
            mgr.far_req_port = self.far_xbar.cpu_side_ports


class AlloyMemory(DRAMCacheMemory):
    """The same Table III memory with a direct-mapped Alloy Cache
    (Qureshi and Loh, MICRO 2012; no predictor): one AlloyManager +
    AlloyHBMCtrl per HBM3 channel, chosen by PA[13:12]. 14 TADs (tag word
    + line) per 1 KiB row; each pseudo-channel owns its own half of the
    channel's device space. The HBM3 settings, link and DDR4 are those of
    DRAMCacheMemory."""

    def __init__(self, size="2GiB", cache_size="1GiB", channels=4,
                 channel_bits=(12, 13), tag_bits=0, link_delay="30ns",
                 mem_ctrl_static_latency=DEFAULT_MEM_CTRL_STATIC_LATENCY,
                 eager_writes=False, diag_shadow=False, atomic_latency="",
                 max_row_accesses=0, track_row_opens=False,
                 rowpress_enable=False, rowpress_scale=1.0,
                 rowpress_target="all"):
        AbstractMemorySystem.__init__(self)
        self._ctrl_latency = mem_ctrl_static_latency
        self._size = _size(size)
        self._cache_size = _size(cache_size)
        self._channels = channels
        self._channel_bits = list(channel_bits)
        assert len(self._channel_bits) == (channels - 1).bit_length(), \
            "need log2(channels) interleave bits"
        self._link_delay = link_delay
        chan_cache = self._cache_size // channels
        pc_cache = chan_cache // 2
        local_bytes = self._size // channels

        def alloy_pc(pc):
            # pseudo-channel pc owns [pc x P, (pc + 1) x P) of the channel
            # (AlloyAddrMap), so a 96 B TAD window is never split
            return _rowpress(ALLOY_HBM3_6400_1x32(
                range=AddrRange(pc * pc_cache, size=pc_cache),
                in_addr_map=False,
                device_size=f"{pc_cache}B",
                alloy_local_bytes=f"{local_bytes}B",
                alloy_tag_bits=tag_bits), max_row_accesses, track_row_opens,
                             rowpress_enable, rowpress_scale, rowpress_target)

        self.managers = [
            AlloyManager(
                # ISPASS'23 values, as for the baseline and NDC
                orb_max_size=128,
                crb_max_size=32,
                wb_buffer_size=64,
                static_frontend_latency="10ns",
                static_backend_latency="10ns",
                **_diag_shadow(diag_shadow, chan_cache),
                **_atomic_latency(atomic_latency))
            for _ in range(channels)
        ]
        # each controller names its manager (as NDC)
        self.loc_mem_ctrls = [
            AlloyHBMCtrl(
                alloy_manager=self.managers[ch],
                alloy_eager_writes=eager_writes,
                static_frontend_latency=mem_ctrl_static_latency,
                static_backend_latency=mem_ctrl_static_latency,
                dram=alloy_pc(0),
                dram_2=alloy_pc(1))
            for ch in range(channels)
        ]
        for mgr, ctrl in zip(self.managers, self.loc_mem_ctrls):
            mgr.loc_req_port = ctrl.port

        self.far_xbar = NoncoherentXBar(width=64, frontend_latency=0,
                                        forward_latency=0,
                                        response_latency=0)
        for mgr in self.managers:
            mgr.far_req_port = self.far_xbar.cpu_side_ports


class NoCacheMemory(AbstractMemorySystem):
    """Reference system: no DRAM cache; a 60 ns round-trip link to 2 GiB of
    DDR4-3200."""

    def __init__(self, size="2GiB", link_delay="30ns",
                 mem_ctrl_static_latency=DEFAULT_MEM_CTRL_STATIC_LATENCY):
        super().__init__()
        self._size = _size(size)
        self._link_delay = link_delay
        self._ctrl_latency = mem_ctrl_static_latency

    @overrides(AbstractMemorySystem)
    def incorporate_memory(self, board: AbstractBoard) -> None:
        pass

    @overrides(AbstractMemorySystem)
    def get_mem_ports(self) -> Sequence[Tuple[AddrRange, Port]]:
        return [(self._range, self.far_bridge.cpu_side_port)]

    @overrides(AbstractMemorySystem)
    def get_memory_controllers(self) -> List:
        return [self.far_mem_ctrl]

    @overrides(AbstractMemorySystem)
    def get_mem_interfaces(self) -> List:
        return [self.far_mem_ctrl.dram]

    @overrides(AbstractMemorySystem)
    def get_size(self) -> int:
        return self._size

    @overrides(AbstractMemorySystem)
    def set_memory_range(self, ranges: List[AddrRange]) -> None:
        if len(ranges) != 1 or ranges[0].size() != self._size:
            raise Exception("NoCacheMemory needs one range of its size")
        self._range = ranges[0]
        _add_far_link(self, self._link_delay, self._range,
                      self._ctrl_latency)

    @overrides(AbstractMemorySystem)
    def get_uninterleaved_range(self) -> List[AddrRange]:
        return [self._range]
