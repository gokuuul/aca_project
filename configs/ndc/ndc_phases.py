# Instruction-count phases of the Phase 4 method (NDC_TASK Sec. 6, Q4),
# shared by ndc_fs.py (NPB, GAPBS) and ndc_spec_se.py (SPEC mixes):
#
#   fast-forward (atomic) -> checkpoint      (one run per workload)
#   restore -> O3 warm-up -> measured window (one run per memory system)
#
# Counts are per core: a phase ends when the first core has executed the
# count in it (A4.1); exits of the other cores, and of earlier phases, are
# ignored. Each finished phase is recorded in <outdir>/phases.json (all
# cores' instructions, first core's count, start/end tick).
#
# Drained windows (A4.6): the system is drained at the end of the warm-up
# (then the stats are reset) and after the measured window (the window's
# stats are dumped first, then the drained state is dumped again), so the
# second dump covers a window with nothing in flight at either end and
# the accounting identities of the Phase 4 checks hold exactly.

import json
import os

import m5

MAX_INSTS_CAUSE = "a thread reached the max instruction count"


class Phases:
    def __init__(self, get_cores, cores_name, switch_to_o3,
                 ff_checkpoint="", warmup=0, measure=0):
        """get_cores(): the active BaseCPU objects; cores_name(): their
        kind for the log; switch_to_o3(): switch the active cores to O3."""
        self.get_cores = get_cores
        self.cores_name = cores_name
        self.switch_to_o3 = switch_to_o3
        self.ff_checkpoint = ff_checkpoint
        self.warmup = warmup
        self.measure = measure
        self.simulator = None           # set before the run starts
        self.name = None
        self.base = []
        self.insts = 0
        self.tick = 0
        self.log = []

    def active(self):
        return self.name is not None

    def start(self, name, insts):
        """Run the active cores for insts instructions each."""
        cores = self.get_cores()
        self.name, self.insts, self.tick = name, insts, m5.curTick()
        self.base = [(c, c.totalInsts()) for c in cores]
        for c in cores:
            c.scheduleInstStop(0, insts, MAX_INSTS_CAUSE)
        print(f"{name}: {insts} instructions per core on "
              f"{self.cores_name()} from tick {m5.curTick()}", flush=True)

    def record(self, complete):
        insts = [c.totalInsts() - b for c, b in self.base]
        self.log.append({
            "phase": self.name, "complete": complete,
            "cores": self.cores_name(), "target_per_core": self.insts,
            "first_core_insts": max(insts), "all_core_insts": sum(insts),
            "per_core_insts": insts, "start_tick": self.tick,
            "end_tick": m5.curTick(), "ticks": m5.curTick() - self.tick})
        with open(os.path.join(m5.options.outdir, "phases.json"), "w") as f:
            json.dump(self.log, f, indent=1)
        return self.log[-1]

    def _done(self):
        return self.name is not None and \
            max(c.totalInsts() - b for c, b in self.base) >= self.insts

    def _drain(self, why):
        m5.drain()
        print(f"drained ({why}) at tick {m5.curTick()}", flush=True)

    def start_detailed(self):
        self.switch_to_o3()
        if self.warmup:
            self.start("warm-up", self.warmup)
        else:
            self._drain("window start")
            m5.stats.reset()
            self.start("measure", self.measure)

    def on_max_insts(self):
        """Returns True to end the simulation."""
        if not self._done():
            return False
        name = self.name
        rec = self.record(True)
        self.name = None
        print(f"{name} done at tick {m5.curTick()}: {rec['all_core_insts']} "
              f"instructions on all cores in {rec['ticks']} ticks",
              flush=True)
        if name == "fast-forward":
            if self.ff_checkpoint:
                # drain, memWriteback(), checkpoint
                self.simulator.save_checkpoint(self.ff_checkpoint)
                print(f"checkpoint saved in {self.ff_checkpoint}",
                      flush=True)
                return True
            self.start_detailed()
        elif name == "restore":
            self.start_detailed()
        elif name == "warm-up":
            self._drain("window start")
            m5.stats.reset()
            self.start("measure", self.measure)
        elif name == "measure":
            m5.stats.dump()                     # the measured window
            print(f"NDC_MEASURED window done at tick {m5.curTick()}",
                  flush=True)
            self._drain("window end")
            m5.stats.dump()                     # drained: identities
            return True
        return False

    def events(self):
        """For Simulator(on_exit_event={ExitEvent.MAX_INSTS: ...}); a
        generator: the stdlib calls a list of functions only once each."""
        while True:
            yield self.on_max_insts()

    def finish(self):
        """At the end of the run: record a phase that was cut short.
        Returns False if one was (the caller then exits with status 1)."""
        if not self.active():
            return True
        rec = self.record(False)
        self.name = None
        print(f"run ended during {rec['phase']} after "
              f"{rec['first_core_insts']} instructions on the first core"
              f" ({rec['all_core_insts']} on all cores)", flush=True)
        return False
