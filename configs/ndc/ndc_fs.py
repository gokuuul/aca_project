# Full-system run on the Table III system (Phase 2, T2.4; Phase 4 later).
#
#   gem5.opt configs/ndc/ndc_fs.py --memory dram_cache|none \
#       --workload npb:bt.S | gapbs:bc [--gapbs-scale 12]
#
# Boot Ubuntu 24.04 with 8 KVM cores (no perf counters: usePerf=False),
# then run one benchmark from the NDC disk image:
#   - at its ROI begin (hypercall 4) switch to the 8 O3 cores and reset the
#     stats, so the benchmark kernel runs in detail through the memory
#     system under test;
#   - at its ROI end (hypercall 5) dump the stats and switch to 8 atomic
#     cores for the rest (verification, exit). Not back to KVM: in the
#     first T2.4 attempt every guest that went O3 -> KVM hung (VERIFY.md);
#   - when the run script ends (hypercall 3) the simulation ends.
# OpenMP keeps libgomp's default wait policy (spin, then sleep). With
# OMP_WAIT_POLICY=passive (sleep at once) the second T2.4 attempt crawled:
# waking threads relies on inter-processor interrupts, and three O3 cores
# ran for 1.6 s of guest time at ~1% IPC (VERIFY.md, T2.4).
# The guest output (verification lines) is in <outdir>/board.pc.com_1.device.
#
# Disk image: ndc_runs/images/ndc-ubuntu-24.04-gap-npb.img (a copy of the
# gem5-resources x86-ubuntu-24.04-gapbs image plus NPB in /home/gem5/npb;
# see ndc_docs/VERIFY.md T2.4). Kernel: gem5-resources
# x86-linux-kernel-6.8.0-52-generic.

import argparse
import os
import sys

import m5

from gem5.components.boards.x86_board import X86Board
from gem5.components.processors.cpu_types import CPUTypes
from gem5.components.boards.mem_mode import MemMode
from gem5.components.processors.simple_core import SimpleCore
from gem5.components.processors.switchable_processor import (
    SwitchableProcessor,
)
from gem5.isas import ISA
from gem5.resources.resource import DiskImageResource, KernelResource
from gem5.simulate.exit_handler import (
    WorkBeginExitHandler,
    WorkEndExitHandler,
)
from gem5.simulate.simulator import Simulator
from gem5.utils.override import overrides

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_system import (
    CPU_CLOCK,
    NDCCacheHierarchy,
    configure_o3,
    make_memory,
)

REPO = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
DEFAULT_IMAGE = os.path.join(REPO,
                             "ndc_runs/images/ndc-ubuntu-24.04-gap-npb.img")
DEFAULT_KERNEL = os.path.expanduser(
    "~/.cache/gem5/x86-linux-kernel-6.8.0-52-generic-1.0.0")

parser = argparse.ArgumentParser()
parser.add_argument("--memory", choices=["dram_cache", "none"],
                    default="dram_cache")
parser.add_argument("--workload", required=True,
                    help="npb:<bench>.<class> (e.g. npb:bt.S) or "
                         "gapbs:<kernel> (e.g. gapbs:bc)")
parser.add_argument("--gapbs-scale", type=int, default=12,
                    help="GAPBS synthetic graph: 2^scale vertices")
parser.add_argument("--image", default=DEFAULT_IMAGE)
parser.add_argument("--kernel", default=DEFAULT_KERNEL)
parser.add_argument("--after-roi", choices=["atomic", "kvm"],
                    default="atomic",
                    help="cores after the ROI; 'kvm' only to study the "
                         "O3 -> KVM switch hang (VERIFY.md, T2.4)")
args = parser.parse_args()

suite, bench = args.workload.split(":")
# what the guest runs (as user gem5, via gem5-bridge readfile)
common = ("echo NDC_GUEST_MEMORY $(grep MemTotal /proc/meminfo); "
          "echo NDC_GUEST_CPUS $(nproc); export OMP_NUM_THREADS=8; ")
if suite == "npb":
    script = (common + "export LD_LIBRARY_PATH=/home/gem5/npb/lib; "
              f"/home/gem5/npb/bin/{bench}.x")
elif suite == "gapbs":
    script = (common +
              f"/home/gem5/gapbs/bin/{bench} -g {args.gapbs_scale} -n 1 -v")
else:
    raise ValueError(args.workload)

class KvmO3AtomicProcessor(SwitchableProcessor):
    """8 cores in three switchable sets: KVM (boot, set-up), O3 (ROI),
    atomic (after the ROI). Starts on KVM."""

    def __init__(self, num_cores=8):
        def cores(cpu_type):
            return [SimpleCore(cpu_type=cpu_type, core_id=i, isa=ISA.X86)
                    for i in range(num_cores)]

        super().__init__(
            switchable_cores={"kvm": cores(CPUTypes.KVM),
                              "o3": cores(CPUTypes.O3),
                              "atomic": cores(CPUTypes.ATOMIC)},
            starting_cores="kvm")

    def incorporate_processor(self, board) -> None:
        super().incorporate_processor(board=board)
        # KVM with classic caches: the caches are bypassed while on KVM
        board.set_mem_mode(MemMode.ATOMIC_NONCACHING)


processor = KvmO3AtomicProcessor()
for core in processor.kvm:
    core.core.usePerf = False           # perf counters are not available
configure_o3(processor.o3)

board = X86Board(clk_freq=CPU_CLOCK, processor=processor,
                 memory=make_memory(args.memory),
                 cache_hierarchy=NDCCacheHierarchy())
board.set_kernel_disk_workload(
    kernel=KernelResource(local_path=args.kernel),
    disk_image=DiskImageResource(local_path=args.image, root_partition="2"),
    # kernel 6.8 names the IDE disk sda (the X86Board default, /dev/hda,
    # makes the kernel panic: root fs not found)
    disk_device="/dev/sda",
    readfile_contents=script,
)


class RoiBeginHandler(WorkBeginExitHandler):
    """ROI begin: switch KVM -> O3, then reset the stats."""

    @overrides(WorkBeginExitHandler)
    def _process(self, simulator) -> None:
        print(f"ROI begin at tick {m5.curTick()}: switching to O3",
              flush=True)
        processor.switch_to_processor("o3")
        m5.stats.reset()


class RoiEndHandler(WorkEndExitHandler):
    """ROI end: dump the stats of the detailed region, go on atomic."""

    @overrides(WorkEndExitHandler)
    def _process(self, simulator) -> None:
        print(f"ROI end at tick {m5.curTick()}: dumping stats, "
              f"switching to {args.after_roi}", flush=True)
        m5.stats.dump()
        processor.switch_to_processor(args.after_roi)
        print(f"switched to {args.after_roi} at tick {m5.curTick()}",
              flush=True)


simulator = Simulator(board=board)
simulator.run()
print(f"NDC_FS_DONE tick {m5.curTick()}: "
      f"{simulator.get_last_exit_event_cause()}", flush=True)
