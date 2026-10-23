# DRAM device presets for the NDC paper's Table III system (Phase 2).
#
# Every value says where it comes from. Sources:
#   [NDC]  Ryu et al., ISCA'24, Table III "Simulation" column and Sec. V/VI
#   [TDRAM] Babaie et al., HPCA'25, Table III (HBM3 at 8 Gb/s; NDC_TASK
#          Sec. 7.4 allows tRAS, tRCD_WR, tCWL, tRRD, tXAW from it)
#   [R2]   Ramulator 2, github.com/CMU-SAFARI/ramulator2 at commit 72427a1:
#          python/ramulator/dram/hbm3.py preset "HBM3_6400Mbps" (tCK 625 ps)
#          and python/ramulator/dram/ddr4.py preset "DDR4_3200AA" plus its
#          JEDEC tables for tRRD/tFAW/tRFC. [R2-est] marks values that
#          Ramulator 2 itself labels "Ramulator Guesstimate".
#   [JESD238] JEDEC HBM3 standard, as encoded in [R2] (tREFI, tRFC, tRTW
#          formula, tPPD)
#   [gem5] gem5 v25 conventions / HBM_2000_4H_1x64 values, where nothing
#          better exists
# Full list with reasons: ndc_docs/ASSUMPTIONS.md (A2.x).
#
# gem5 timing conventions used here (src/mem/dram_interface.cc:450-460,
# mem_interface.hh:156-161):
#   - same bank group:      RD->RD, WR->WR: tCCD_L (WR->WR: tCCD_L_WR);
#                           RD->WR: tRTW + tBURST; WR->RD: tCWL + tBURST +
#                           tWTR_L
#   - other bank group:     RD->RD, WR->WR: tBURST (= tCCD_S);
#                           RD->WR: tRTW + tBURST; WR->RD: tBURST + tWTR
# so tRTW is the extra RD->WR command gap beyond one burst.

from m5.objects import (
    AlloyDRAMInterface,
    DRAMInterface,
    NDCDRAMInterface,
)


class HBM3_6400_1x32(DRAMInterface):
    """One HBM3-6400 pseudo-channel: 32-bit, 128 MiB, 4 bank groups x 4
    banks, 1 KiB rows. Two of these on one HBMCtrl form one HBM3 channel
    (the two pseudo-channels share the row/column command buses, which
    HBMCtrl models)."""

    # --- organisation ---
    # 32-bit pseudo-channel, BL8 -> 32 B per burst [NDC Sec. VI-B4,
    # TDRAM Sec. III-A]
    device_bus_width = 32
    burst_length = 8
    # 1 GB cache / 4 channels / 2 pseudo-channels = 128 MiB [NDC Table III]
    device_size = "128MiB"
    device_rowbuffer_size = "1KiB"            # 1 KB rows [NDC Table III]
    devices_per_rank = 1
    ranks_per_channel = 1
    bank_groups_per_rank = 4                  # [NDC Sec. II-A]
    banks_per_rank = 16                       # 4 BG x 4 banks [NDC II-A]
    # 64-entry read/write queues per controller [ISPASS'23 / NDC_TASK
    # Sec. 3]; HBMCtrl gives each pseudo-channel half
    read_buffer_size = 64
    write_buffer_size = 64
    page_policy = "open_adaptive"             # NDC_TASK Sec. 5
    # row closed after at most 32 bursts = one full 1 KiB row of 32 B
    # bursts (gem5 default 16); decision Q15 (2026-10-08)
    max_accesses_per_row = 32
    two_cycle_activate = True                 # HBM row commands [gem5 HBM]

    # --- clock and data bus ---
    tCK = "0.625ns"                           # 1.6 GHz [NDC_TASK, R2]
    # BL8 at 6.4 Gb/s = 8 / 6.4 GHz = 1.25 ns = 2 tCK [NDC, R2 nBL=2]
    tBURST = "1.25ns"
    beats_per_clock = 4                       # 8 beats in 2 tCK
    tCCD_L = "2.5ns"                          # [NDC Sec. VI-B4; R2 nCCDL=4]
    # HBM3 has no separate tCCD_L_WR: [R2]/JESD238 use tCCD_L for
    # same-bank-group WR->WR (the long tCCD_L_WR is a DDR5 parameter).
    # Decision Q14 (2026-10-08): tCCD_L_WR = tCCD_L for all designs.
    tCCD_L_WR = "2.5ns"

    # --- core timing ---
    tRCD = "7.5ns"                            # [NDC Table III]
    tCL = "7.5ns"                             # [NDC Table III]
    tRP = "7.5ns"                             # [NDC Table III]
    tRCD_WR = "6ns"                           # [TDRAM Table III]
    tCWL = "7ns"                              # [TDRAM Table III]
    tRAS = "28ns"                             # [TDRAM Table III]
    tRRD = "2ns"                              # [TDRAM Table III] (one value,
    tRRD_L = "2ns"                            #  used for both S and L)
    tXAW = "16ns"                             # [TDRAM Table III] (tFAW)
    activation_limit = 4
    tWR = "20.625ns"                          # 33 tCK [R2-est]
    tRTP = "5.625ns"                          # 9 tCK [R2-est]
    tWTR = "4.375ns"                          # tWTR_S, 7 tCK [R2-est]
    tWTR_L = "6.25ns"                         # 10 tCK [R2-est]
    # JESD238 RD->WR command gap = CL + tBURST - CWL + 5 tCK (analog part
    # by the [R2] formula at 625 ps) = 7.5 + 1.25 - 7 + 3.125 = 4.875 ns;
    # gem5 enforces tRTW + tBURST, so tRTW = 4.875 - 1.25
    tRTW = "3.625ns"
    tCS = "1.25ns"                            # 2 tCK, gem5 convention (1 rank)
    tPPD = "1.25ns"                           # 2 tCK [JESD238 via R2]
    tAAD = "0.625ns"                          # ACT phases 1 tCK apart [R2]
    # refresh: JESD238 smallest channel (4 Gb) tRFC; tREFI 3.9 us
    tRFC = "260ns"                            # [JESD238 Table 93 via R2]
    tREFI = "3.9us"                           # [JESD238 Table 93 via R2]
    tXP = "8ns"                               # [gem5 HBM2]
    tXS = "216ns"                             # [gem5 HBM2]


class NDC_HBM3_6400_1x32(NDCDRAMInterface):
    """The same HBM3-6400 pseudo-channel with the NDC device logic. Every
    value is copied from HBM3_6400_1x32 below, so the baseline and NDC use
    the same HBM3 settings (NDC_TASK Sec. 5); the NDC-only ones are the
    ndc_* parameters of NDCDRAMInterface."""


for _name, _value in HBM3_6400_1x32._values.items():
    setattr(NDC_HBM3_6400_1x32, _name, _value)
# the cache bytes live in the NDC device (assumption A3.5)
NDC_HBM3_6400_1x32.null = True


class ALLOY_HBM3_6400_1x32(AlloyDRAMInterface):
    """The same HBM3-6400 pseudo-channel holding Alloy Cache TADs (14 per
    1 KiB row). Every value is copied from HBM3_6400_1x32, so the
    baseline, NDC and Alloy use the same HBM3 settings; the Alloy-only ones
    are the alloy_* parameters of AlloyDRAMInterface."""


for _name, _value in HBM3_6400_1x32._values.items():
    setattr(ALLOY_HBM3_6400_1x32, _name, _value)
# the TAD bytes live in the interface's AlloyStore (as NDC, A3.5)
ALLOY_HBM3_6400_1x32.null = True


class DDR4_3200_8x8(DRAMInterface):
    """DDR4-3200, 1 channel, 1 rank of 8 x8 devices of 2 Gb = 2 GiB
    [NDC Table III: DDR4-3200, 25.6 GB/s, 1 ch/1 rank, 2 GB,
    tRCD = tRP = CL = 15 ns, FR-FCFS, row:bank:col]."""

    # --- organisation: 8 devices x 256 MiB = 2 GiB exactly ---
    device_size = "256MiB"                    # 2 Gb x8 device
    device_bus_width = 8
    burst_length = 8
    device_rowbuffer_size = "1KiB"            # x8: 1 KB page
    devices_per_rank = 8
    ranks_per_channel = 1
    bank_groups_per_rank = 4
    banks_per_rank = 16
    addr_mapping = "RoRaBaCoCh"               # row:rank:bank:col [NDC]
    # 64-entry read/write queues [ISPASS'23 / NDC_TASK Sec. 3]
    read_buffer_size = 64
    write_buffer_size = 64
    page_policy = "open_adaptive"             # gem5 default (not given)

    # --- clock and data bus: 64 bit x 3.2 GT/s = 25.6 GB/s ---
    tCK = "0.625ns"                           # 1600 MHz
    tBURST = "2.5ns"                          # BL8 = 4 tCK
    tCCD_L = "5ns"                            # 8 tCK [R2 DDR4_3200AA]

    # --- core timing ---
    tRCD = "15ns"                             # [NDC Table III]
    tCL = "15ns"                              # [NDC Table III]
    tRP = "15ns"                              # [NDC Table III]
    tCWL = "10ns"                             # 16 tCK [R2 DDR4_3200AA]
    tRAS = "32.5ns"                           # 52 tCK [R2 DDR4_3200AA]
    tRRD = "2.5ns"                            # 4 tCK, 1 KB page [R2 JEDEC]
    tRRD_L = "5ns"                            # 8 tCK, 1 KB page [R2 JEDEC]
    tXAW = "21.25ns"                          # tFAW 34 tCK [R2 JEDEC]
    activation_limit = 4
    tWR = "15ns"                              # 24 tCK [R2 DDR4_3200AA]
    tRTP = "7.5ns"                            # 12 tCK [R2 DDR4_3200AA]
    tWTR = "2.5ns"                            # tWTR_S 4 tCK [R2]
    tWTR_L = "7.5ns"                          # 12 tCK [R2]
    tRTW = "1.25ns"                           # 2 tCK bus turnaround [gem5]
    tCS = "1.25ns"                            # 2 tCK [gem5]
    tRFC = "160ns"                            # 2 Gb device [R2 JEDEC table]
    tREFI = "7.8us"                           # [R2 JEDEC]
    tXP = "6ns"                               # [gem5 DDR4]
    tXS = "170ns"                             # tRFC + 10 ns [gem5 DDR4 rule]
