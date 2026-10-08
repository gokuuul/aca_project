# The ISPASS'23 DRAM cache memory system, as used by the Phase 1 tests.
#
# Same system as the authors' sample script (darchr/dram-cache-model,
# branch dram_cache_disaggregated, disaggregated_dram_cache_script.py):
#   requestor -> PolicyManager -> HBMCtrl (one HBM2 channel = 2 PCs)
#                              -> MemCtrl (one DDR4-2400 channel)
# with the sizes of ISPASS'23 arXiv Table I: 128 MiB DRAM cache, 3 GiB
# main memory, ORB 128, CRB 32, 20 ns manager round trip, 64-entry
# read/write buffers.
#
# Phase 1 kept the original's problems (null interfaces, full main-memory
# range on both HBM pseudo-channels, raw physical addresses). Since
# Phase 2 (commits P2-6, P2-7) the manager sends device addresses in
# [0, cache size) and each HBM pseudo-channel owns its half of that range
# (split on address bit 6, the bit HBMCtrl uses). The interfaces stay null:
# in this model the data lives in the manager (see ASSUMPTIONS A2.2).
# DDR4 keeps the paper's 3 GiB, which gem5 models as a 4 GiB device (it
# rounds DRAM geometry up to a power of two; F1.2).
# (The original manager had to be called system.mem_ctrl because it routed
# responses by port name; since Phase 2 the ports know their side.)

from m5.objects import *

CACHE_SIZE = 128 * 1024 * 1024          # arXiv Table I
MEM_SIZE = 3 * 1024 * 1024 * 1024       # arXiv Table I


def hbm_pc_range(pc):
    """Device range of HBM pseudo-channel pc: half of [0, CACHE_SIZE),
    the lines whose address bit 6 equals pc (HBMCtrl splits on bit 6)."""
    return AddrRange(0, size=CACHE_SIZE, masks=[1 << 6], intlvMatch=pc)


def add_ispass23_memory(system):
    """Add mem_ctrl (the manager), loc_mem_ctrl and far_mem_ctrl to system.
    The caller connects a requestor to system.mem_ctrl.port."""
    system.mem_ranges = [AddrRange(MEM_SIZE)]

    system.mem_ctrl = PolicyManager(range=AddrRange(MEM_SIZE))
    system.mem_ctrl.dram_cache_size = "128MiB"
    system.mem_ctrl.orb_max_size = 128      # arXiv Table I (default is 256)
    system.mem_ctrl.crb_max_size = 32       # arXiv Table I
    # static_frontend_latency / static_backend_latency keep their 10 ns
    # defaults: 20 ns round trip as in arXiv Table I.
    # HBM2 timing used only by the atomic-mode latency estimate (as in the
    # sample script)
    system.mem_ctrl.tRP = "14ns"
    system.mem_ctrl.tRCD_RD = "12ns"
    system.mem_ctrl.tRL = "18ns"

    # Local memory: one HBM2 channel, two pseudo-channels (null, not in the
    # address map, each with its own half of the cache's device range).
    # Read/write buffers: the preset's 64 entries each (arXiv Table I);
    # HBMCtrl gives each pseudo-channel half of them. (The sample script
    # sets 32.)
    system.loc_mem_ctrl = HBMCtrl()
    system.loc_mem_ctrl.dram = HBM_2000_4H_1x64(
        range=hbm_pc_range(0), in_addr_map=False, null=True)
    system.loc_mem_ctrl.dram_2 = HBM_2000_4H_1x64(
        range=hbm_pc_range(1), in_addr_map=False, null=True)

    # Far memory: one DDR4-2400 channel, 19.2 GB/s (arXiv Table I)
    system.far_mem_ctrl = MemCtrl()
    system.far_mem_ctrl.dram = DDR4_2400_16x4(range=AddrRange(MEM_SIZE),
                                              in_addr_map=False, null=True)
    system.far_mem_ctrl.dram.read_buffer_size = 64
    system.far_mem_ctrl.dram.write_buffer_size = 64

    system.loc_mem_ctrl.port = system.mem_ctrl.loc_req_port
    system.far_mem_ctrl.port = system.mem_ctrl.far_req_port
