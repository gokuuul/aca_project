# Full-system run on the Table III system (Phase 2, T2.4; Phase 4 later).
#
#   gem5.opt configs/ndc/ndc_fs.py --memory dram_cache|ndc16|ndc8|none \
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
import json
from pathlib import Path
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
    AfterBootExitHandler,
    ScheduledExitEventHandler,
    WorkBeginExitHandler,
    WorkEndExitHandler,
)
from gem5.simulate.exit_event import ExitEvent
from gem5.simulate.simulator import Simulator
from gem5.utils.override import overrides

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_system import (
    CPU_CLOCK,
    NDCCacheHierarchy,
    configure_o3,
    MEMORY_KINDS,
    make_memory,
)

REPO = os.path.dirname(os.path.dirname(os.path.dirname(
    os.path.abspath(__file__))))
DEFAULT_IMAGE = os.path.join(REPO,
                             "ndc_runs/images/ndc-ubuntu-24.04-gap-npb.img")
DEFAULT_KERNEL = os.path.expanduser(
    "~/.cache/gem5/x86-linux-kernel-6.8.0-52-generic-1.0.0")

parser = argparse.ArgumentParser()
parser.add_argument("--memory", choices=MEMORY_KINDS,
                    default="dram_cache")
parser.add_argument("--ndc-eager-writes", action="store_true",
                    help="NDC: write every queued WR when idle (A3.12)")
parser.add_argument("--vb-entries", type=int, default=16,
                    help="NDC victim buffer entries per bank group")
parser.add_argument("--workload", required=True,
                    help="npb:<bench>.<class> (e.g. npb:bt.S) or "
                         "gapbs:<kernel> (e.g. gapbs:bc)")
parser.add_argument("--gapbs-scale", type=int, default=12,
                    help="GAPBS synthetic graph: 2^scale vertices")
parser.add_argument("--gapbs-trials", type=int, default=1,
                    help="GAPBS -n (trials); Phase 4 raises it until the "
                         "ROI holds the fast-forward, warm-up and window")
parser.add_argument("--image", default=DEFAULT_IMAGE)
parser.add_argument("--kernel", default=DEFAULT_KERNEL)
parser.add_argument("--fast-forward", choices=["kvm", "atomic"],
                    default="kvm",
                    help="cores from the end of the boot to the ROI begin "
                         "(atomic: switch at the after-boot hypercall 2)")
# Phase 4 method (NDC_TASK Sec. 6, decision Q4): KVM boot; at the ROI
# begin switch to atomic and fast-forward; write back and checkpoint (once
# per workload, shared by all memory configurations); each configuration
# restores it, warms up and measures on O3. Instruction counts are per
# core: a phase ends when the first core has executed that many
# instructions in it (gem5's "any thread" rule, assumption A4.1).
parser.add_argument("--ff-insts", type=int, default=0,
                    help="at the ROI begin: switch to atomic and run this "
                         "many instructions (per core)")
parser.add_argument("--ff-checkpoint", default="",
                    help="after --ff-insts: save a checkpoint here and end")
parser.add_argument("--warmup-insts", type=int, default=0,
                    help="O3 warm-up (per core), then the stats are reset")
parser.add_argument("--measure-insts", type=int, default=0,
                    help="O3 measured window (per core), then the stats "
                         "are dumped and the run ends")
parser.add_argument("--kernel-idle-halt", action="store_true",
                    help="boot with idle=halt (idle cores use HLT, not "
                         "MWAIT, which gem5's atomic CPU cannot run after "
                         "a switch from KVM)")
parser.add_argument("--stop-at-roi-begin", action="store_true",
                    help="end the simulation at the ROI begin (checks that "
                         "the ROI begin is seen)")
parser.add_argument("--debug-at-roi-end", default="",
                    help="debug flags (comma-separated) to enable at the "
                         "ROI end, before the CPU switch (output goes to "
                         "--debug-file)")
parser.add_argument("--checkpoint-at-roi-end", default="",
                    help="after the switch at the ROI end, save a "
                         "checkpoint in this directory and go on (T3.11)")
parser.add_argument("--checkpoint-after-roi-begin", type=int, default=0,
                    help="ticks after the ROI begin: there switch O3 -> "
                         "atomic and save the checkpoint given by "
                         "--checkpoint-at-roi-end (a checkpoint after a "
                         "detailed run that does not depend on the ROI-end "
                         "hypercall, which O3 sometimes misses)")
parser.add_argument("--restore", default="",
                    help="restore this checkpoint (taken with "
                         "--checkpoint-at-roi-end) and run on to the end "
                         "on the atomic cores")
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
              f"/home/gem5/npb/bin/{bench}.x; sleep 1")
elif suite == "gapbs":
    script = (common +
              f"/home/gem5/gapbs/bin/{bench} -g {args.gapbs_scale} "
              f"-n {args.gapbs_trials} -v; "
              "sleep 1")
else:
    raise ValueError(args.workload)

class KvmO3AtomicProcessor(SwitchableProcessor):
    """8 cores in three switchable sets: KVM (boot, set-up), O3 (ROI),
    atomic (after the ROI). Starts on KVM, or on atomic for a restore."""

    def __init__(self, num_cores=8, starting_cores="kvm", with_kvm=True):
        self._starting = starting_cores
        def cores(cpu_type):
            return [SimpleCore(cpu_type=cpu_type, core_id=i, isa=ISA.X86)
                    for i in range(num_cores)]

        sets = {"o3": cores(CPUTypes.O3), "atomic": cores(CPUTypes.ATOMIC)}
        if with_kvm:
            sets["kvm"] = cores(CPUTypes.KVM)
        super().__init__(switchable_cores=sets,
                         starting_cores=starting_cores)

    def incorporate_processor(self, board) -> None:
        super().incorporate_processor(board=board)
        # KVM with classic caches: the caches are bypassed while on KVM
        board.set_mem_mode(MemMode.ATOMIC_NONCACHING if self._starting ==
                           "kvm" else MemMode.ATOMIC)


# A restored run never uses KVM: without KVM cores gem5 needs no
# sim_quantum, which otherwise delays every exit (instruction counts,
# CPU switches) by up to 1 ms. The checkpoint's KVM sections are unused.
processor = KvmO3AtomicProcessor(
    starting_cores="atomic" if args.restore else "kvm",
    with_kvm=not args.restore)
if not args.restore:
    for core in processor.kvm:
        core.core.usePerf = False       # perf counters are not available
configure_o3(processor.o3)

board = X86Board(clk_freq=CPU_CLOCK, processor=processor,
                 memory=make_memory(args.memory, args.vb_entries,
                     args.ndc_eager_writes),
                 cache_hierarchy=NDCCacheHierarchy())
board.set_kernel_disk_workload(
    kernel=KernelResource(local_path=args.kernel),
    disk_image=DiskImageResource(local_path=args.image, root_partition="2"),
    # kernel 6.8 names the IDE disk sda (the X86Board default, /dev/hda,
    # makes the kernel panic: root fs not found)
    disk_device="/dev/sda",
    readfile_contents=script,
    checkpoint=Path(args.restore) if args.restore else None,
    kernel_args=board.get_default_kernel_args() +
    (["idle=halt"] if args.kernel_idle_halt else []),
)


# cores in use now: 'kvm', 'o3' or 'atomic'
current = {"cores": "atomic" if args.restore else "kvm"}


def switch(to):
    if current["cores"] != to:
        processor.switch_to_processor(to)
        current["cores"] = to


def save_checkpoint(simulator):
    # gem5 drains, then calls memWriteback() (the NDC writes its dirty
    # lines to main memory) before writing the checkpoint
    simulator.save_checkpoint(args.checkpoint_at_roi_end)
    print(f"checkpoint saved in {args.checkpoint_at_roi_end} at tick "
          f"{m5.curTick()}", flush=True)


# --- instruction-count phases (Phase 4) -------------------------------
phase = {"name": None, "base": None, "insts": 0, "tick": 0}
# one record per finished (or cut short) phase, written to
# <outdir>/phases.json: instructions of all cores, first core's count,
# start/end tick (IPC = all cores' instructions / cycles of the window)
phase_log = []


def record_phase(complete):
    insts = [c.totalInsts() - b for c, b in phase["base"]]
    phase_log.append({
        "phase": phase["name"], "complete": complete,
        "cores": current["cores"], "target_per_core": phase["insts"],
        "first_core_insts": max(insts), "all_core_insts": sum(insts),
        "per_core_insts": insts, "start_tick": phase["tick"],
        "end_tick": m5.curTick(),
        "ticks": m5.curTick() - phase["tick"]})
    with open(os.path.join(m5.options.outdir, "phases.json"), "w") as f:
        json.dump(phase_log, f, indent=1)
    return phase_log[-1]
MAX_INSTS_CAUSE = "a thread reached the max instruction count"


def start_phase(name, insts):
    """Run the current cores for insts instructions each; the phase ends
    when the first core has done so."""
    cores = [c.core for c in processor.get_cores()]
    phase.update(name=name, insts=insts, tick=m5.curTick(),
                 base=[(c, c.totalInsts()) for c in cores])
    for c in cores:
        c.scheduleInstStop(0, insts, MAX_INSTS_CAUSE)
    print(f"{name}: {insts} instructions per core on {current['cores']} "
          f"from tick {m5.curTick()}", flush=True)


def phase_done():
    """An instruction-count exit: is the current phase really over (an
    exit of a core that was not first, or of an earlier phase, is not)?"""
    if phase["name"] is None:
        return False
    return max(c.totalInsts() - b for c, b in phase["base"]) >= \
        phase["insts"]


def start_detailed():
    switch("o3")
    if args.warmup_insts:
        start_phase("warm-up", args.warmup_insts)
    else:
        m5.stats.reset()
        start_phase("measure", args.measure_insts)


def on_max_insts():
    """Returns True to end the simulation."""
    if not phase_done():
        return False
    name = phase["name"]
    rec = record_phase(True)
    phase["name"] = None
    print(f"{name} done at tick {m5.curTick()}: {rec['all_core_insts']} "
          f"instructions on all cores in {rec['ticks']} ticks", flush=True)
    if name == "fast-forward":
        if args.ff_checkpoint:
            # drain, memWriteback(), checkpoint
            simulator.save_checkpoint(args.ff_checkpoint)
            print(f"checkpoint saved in {args.ff_checkpoint}", flush=True)
            return True
        start_detailed()
    elif name == "restore":
        start_detailed()
    elif name == "warm-up":
        m5.stats.reset()
        start_phase("measure", args.measure_insts)
    elif name == "measure":
        m5.stats.dump()
        print(f"NDC_MEASURED window done at tick {m5.curTick()}",
              flush=True)
        return True
    return False


class AfterBootHandler(AfterBootExitHandler):
    """--fast-forward atomic: the workload's set-up runs on atomic
    cores."""

    @overrides(AfterBootExitHandler)
    def _process(self, simulator) -> None:
        if args.fast_forward == "atomic" and not args.restore:
            switch("atomic")
            print(f"after boot at tick {m5.curTick()}: switched to atomic",
                  flush=True)


class RoiBeginHandler(WorkBeginExitHandler):
    """ROI begin: switch KVM -> O3, then reset the stats."""

    @overrides(WorkBeginExitHandler)
    def _exit_simulation(self) -> bool:
        return args.stop_at_roi_begin

    @overrides(WorkBeginExitHandler)
    def _process(self, simulator) -> None:
        if args.stop_at_roi_begin:
            print(f"ROI begin at tick {m5.curTick()} on {current['cores']}"
                  " cores: stopping", flush=True)
            return
        if args.ff_insts:
            print(f"ROI begin at tick {m5.curTick()}: fast-forward on "
                  "atomic", flush=True)
            switch("atomic")
            start_phase("fast-forward", args.ff_insts)
            return
        if args.warmup_insts or args.measure_insts:
            print(f"ROI begin at tick {m5.curTick()}", flush=True)
            start_detailed()
            return
        print(f"ROI begin at tick {m5.curTick()}: switching to O3",
              flush=True)
        switch("o3")
        m5.stats.reset()
        if args.checkpoint_after_roi_begin:
            simulator.set_hypercall_relative_max_ticks(
                args.checkpoint_after_roi_begin, "NDC checkpoint point")


class CheckpointPointHandler(ScheduledExitEventHandler):
    """--checkpoint-after-roi-begin: switch O3 -> atomic, save the
    checkpoint, go on."""

    @overrides(ScheduledExitEventHandler)
    def _process(self, simulator) -> None:
        print(f"checkpoint point at tick {m5.curTick()}: switching to "
              "atomic", flush=True)
        m5.stats.dump()
        for flag in filter(None, args.debug_at_roi_end.split(",")):
            m5.debug.flags[flag].enable()
        switch("atomic")
        print(f"switched to atomic at tick {m5.curTick()}", flush=True)
        save_checkpoint(simulator)

    @overrides(ScheduledExitEventHandler)
    def _exit_simulation(self) -> bool:
        return False


class RoiEndHandler(WorkEndExitHandler):
    """ROI end: dump the stats of the detailed region, go on atomic."""

    @overrides(WorkEndExitHandler)
    def _exit_simulation(self) -> bool:
        return self._end

    @overrides(WorkEndExitHandler)
    def _process(self, simulator) -> None:
        self._end = False
        if phase["name"] is not None:
            # the workload's ROI was shorter than the phases asked for
            rec = record_phase(False)
            print(f"WARNING: ROI end at tick {m5.curTick()} during "
                  f"{phase['name']} after {rec['first_core_insts']} "
                  f"instructions on the first core ({rec['all_core_insts']}"
                  " on all cores): dumping the stats so far and ending",
                  flush=True)
            phase["name"] = None        # recorded
            m5.stats.dump()
            self._end = True
            return
        print(f"ROI end at tick {m5.curTick()}: dumping stats, "
              f"switching to {args.after_roi}", flush=True)
        m5.stats.dump()
        for flag in filter(None, args.debug_at_roi_end.split(",")):
            m5.debug.flags[flag].enable()
        if current["cores"] != "o3":
            print(f"already on {current['cores']}", flush=True)
            return
        switch(args.after_roi)
        print(f"switched to {args.after_roi} at tick {m5.curTick()}",
              flush=True)
        if args.checkpoint_at_roi_end and not args.checkpoint_after_roi_begin:
            save_checkpoint(simulator)


def max_insts_events():
    # a generator: the stdlib calls a list of functions only once each
    while True:
        yield on_max_insts()


simulator = Simulator(board=board,
                      on_exit_event={ExitEvent.MAX_INSTS: max_insts_events()})
if args.restore and (args.warmup_insts or args.measure_insts):
    # restored on the atomic cores: switch to O3 after one instruction
    simulator._instantiate()
    start_phase("restore", 1)
simulator.run()
if phase["name"] is not None:
    rec = record_phase(False)
    print(f"run ended during {phase['name']} after "
          f"{rec['first_core_insts']} instructions on the first core "
          f"({rec['all_core_insts']} on all cores)", flush=True)
print(f"NDC_FS_DONE tick {m5.curTick()}: "
      f"{simulator.get_last_exit_event_cause()} (hypercall "
      f"{simulator._last_exit_event.getHypercallId()})", flush=True)
for tick, what in simulator._exit_event_id_log.items():
    print(f"exit event at tick {tick}: {what}", flush=True)
