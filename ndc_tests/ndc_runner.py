"""Parallel runner for Phase 3/4 gem5 jobs on this machine (32 threads,
62 GiB RAM).

Rules (your instructions of 2026-10-09):
- Job limit = min(30, floor((total RAM - 6 GiB) / peak RSS)), with the
  peak RSS measured on one FS NDC run and one SE NDC run (the larger is
  used; --peak-rss-gib overrides it).
- KVM boots are staggered: at most 3 FS jobs in their KVM phase at the
  same time (a boot uses 8 host threads). A job leaves the KVM phase when
  its log shows the switch away from KVM (ROI begin, or the switch to
  atomic after the boot) or when it ends. O3/atomic phases run in
  parallel up to the job limit.
- Every FS job must use its own copy-on-write disk layer and the shared
  image must never be written: the job's config.ini is checked (the
  CowDiskImage has no image file, i.e. the layer lives in that gem5
  process, and its child RawDiskImage is read_only); a job that fails the
  check is killed. The shared image's size and mtime are checked before
  and after the batch.
- Each job runs under /usr/bin/time -v, so its peak RSS is recorded.
- Memory guard: a job also waits while MemAvailable (minus the peak of
  jobs started in the last 3 minutes) would leave less than its peak RSS
  plus 4 GiB.

Jobs file: one job per line, "<name> <fs|fsr|se> <gem5 arguments...>",
'#' comments. fs: boots with KVM; fsr: full system restored from a
checkpoint (no KVM boot, same disk check); se: syscall emulation. Output: <outdir>/<name>/ (gem5 -d), <outdir>/<name>.log,
<outdir>/<name>.time, and <outdir>/runner.log with one line per event.

  python3 ndc_tests/ndc_runner.py jobs.txt --outdir ndc_runs/p4/batch1
"""

import argparse
import fcntl
import math
import os
import re
import shlex
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(ROOT, "build", "X86", "gem5.opt")
IMAGE = os.path.join(ROOT, "ndc_runs", "images",
                     "ndc-ubuntu-24.04-gap-npb.img")

# measured peak RSS (GiB) of one FS NDC run and one SE NDC run
# (ndc_runs/p3/rss, Phase 3 report); the larger one sets the job limit
MEASURED_PEAK_RSS_GIB = None        # filled in from ndc_runs/p3/rss below
MAX_JOBS = 30
RESERVED_GIB = 6
MAX_BOOTING = 3
# memory guard: a job starts only if MemAvailable minus the peak of jobs
# started in the last RAMP_S seconds (not yet at their peak) leaves its
# own peak plus FREE_FLOOR_GIB free
FREE_FLOOR_GIB = 4
RAMP_S = 180
# KVM boots are counted across ALL runners on this machine: a booting job
# holds a slot file here (its gem5 PID inside); slots of dead processes
# do not count
BOOT_DIR = os.path.join(ROOT, "ndc_runs", ".boot_slots")
KVM_DONE = re.compile(r"ROI begin at tick|switched to atomic|"
                      r"after boot at tick .*switched")


def total_ram_gib():
    with open("/proc/meminfo") as f:
        for line in f:
            if line.startswith("MemTotal:"):
                return int(line.split()[1]) / 1024 ** 2
    raise RuntimeError("no MemTotal")


def mem_available_gib():
    with open("/proc/meminfo") as f:
        for line in f:
            if line.startswith("MemAvailable:"):
                return int(line.split()[1]) / 1024 ** 2
    raise RuntimeError("no MemAvailable")


def measured_peak_rss_gib():
    """Largest 'Maximum resident set size' in ndc_runs/p3/rss/*.time."""
    d = os.path.join(ROOT, "ndc_runs", "p3", "rss")
    peaks = []
    for name in os.listdir(d) if os.path.isdir(d) else []:
        if name.endswith(".time"):
            for line in open(os.path.join(d, name)):
                if "Maximum resident set size" in line:
                    peaks.append(int(line.split()[-1]) / 1024 ** 2)
    return max(peaks) if peaks else None


def job_limit(peak_gib):
    return max(1, min(MAX_JOBS,
                      math.floor((total_ram_gib() - RESERVED_GIB) /
                                 peak_gib)))


def boot_slots_in_use():
    n = 0
    for f in os.listdir(BOOT_DIR):
        try:
            pid = int(open(os.path.join(BOOT_DIR, f)).read())
            os.kill(pid, 0)
            n += 1
        except (ValueError, OSError):
            pass                    # the job ended: its slot is free
    return n


def cow_ok(config_ini):
    """The job's disk: a CowDiskImage without an image file over a
    read-only RawDiskImage of the shared image."""
    text = open(config_ini).read()
    sections = {}
    for block in re.split(r"\n(?=\[)", text):
        head = block.split("\n", 1)[0].strip("[] ")
        sections[head] = dict(l.split("=", 1) for l in block.split("\n")[1:]
                              if "=" in l)
    cows = [s for s in sections.values() if s.get("type") == "CowDiskImage"]
    if not cows:
        return False, "no CowDiskImage"
    for cow in cows:
        if cow.get("image_file", ""):
            return False, "the COW layer is written to a file"
        child = sections.get(cow.get("child", ""), {})
        if child.get("type") != "RawDiskImage" or \
                child.get("read_only") != "true":
            return False, "the shared image is not read-only"
    return True, "own COW layer, shared image read-only"


class Job:
    def __init__(self, name, kind, args, outdir):
        self.name, self.kind, self.args = name, kind, args
        self.dir = os.path.join(outdir, name)
        self.log = self.dir + ".log"
        self.time = self.dir + ".time"
        self.proc = None
        self.booting = False
        self.cow_checked = kind not in ("fs", "fsr")

    def slot(self):
        return os.path.join(BOOT_DIR, f"{os.getpid()}_{self.name}")

    def leave_boot(self):
        self.booting = False
        try:
            os.remove(self.slot())
        except OSError:
            pass

    def start(self):
        self.started = time.time()
        cmd = ["/usr/bin/time", "-v", "-o", self.time, GEM5, "-d",
               self.dir] + self.args
        self.proc = subprocess.Popen(cmd, cwd=ROOT,
                                     stdout=open(self.log, "w"),
                                     stderr=subprocess.STDOUT)
        self.booting = self.kind == "fs"
        if self.booting:
            with open(self.slot(), "w") as f:
                f.write(str(self.proc.pid))

    def log_text(self):
        try:
            return open(self.log, errors="replace").read()
        except OSError:
            return ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("jobs")
    ap.add_argument("--outdir", required=True)
    ap.add_argument("--peak-rss-gib", type=float, default=None)
    ap.add_argument("--timeout-hours", type=float, default=48,
                    help="kill a job that runs longer")
    a = ap.parse_args()
    os.makedirs(a.outdir, exist_ok=True)
    os.makedirs(BOOT_DIR, exist_ok=True)
    lock = open(os.path.join(BOOT_DIR, ".lock"), "w")

    peak = a.peak_rss_gib or measured_peak_rss_gib()
    if peak is None:
        sys.exit("no measured peak RSS (ndc_runs/p3/rss); give "
                 "--peak-rss-gib")
    limit = job_limit(peak)
    jobs = []
    for line in open(a.jobs):
        line = line.split("#", 1)[0].strip()
        if line:
            p = shlex.split(line)
            jobs.append(Job(p[0], p[1], p[2:], a.outdir))
    rlog = open(os.path.join(a.outdir, "runner.log"), "a")

    def say(msg):
        rlog.write(f"{time.strftime('%F %T')} {msg}\n")
        rlog.flush()

    img = os.stat(IMAGE)
    say(f"{len(jobs)} jobs; RAM {total_ram_gib():.1f} GiB, peak RSS "
        f"{peak:.2f} GiB -> job limit {limit}; at most {MAX_BOOTING} KVM "
        f"boots at once")
    waiting = list(jobs)
    running = []
    failed = 0
    held = False
    while waiting or running:
        for j in list(running):
            text = j.log_text()
            if j.booting and KVM_DONE.search(text):
                j.leave_boot()
            if not j.cow_checked and os.path.exists(
                    os.path.join(j.dir, "config.ini")):
                ok, why = cow_ok(os.path.join(j.dir, "config.ini"))
                j.cow_checked = True
                say(f"{j.name}: disk check: {why}")
                if not ok:
                    j.proc.kill()
                    failed += 1
            if j.proc.poll() is None and \
                    time.time() - j.started > a.timeout_hours * 3600:
                say(f"{j.name}: timeout after {a.timeout_hours} h, killed")
                j.proc.kill()
                j.proc.wait()
            rc = j.proc.poll()
            if rc is not None:
                j.leave_boot()
                running.remove(j)
                failed += rc != 0
                rss = ""
                if os.path.exists(j.time):
                    for line in open(j.time):
                        if "Maximum resident set size" in line:
                            rss = f", peak RSS {int(line.split()[-1]) / 1024 ** 2:.2f} GiB"
                say(f"{j.name}: exit {rc}{rss}")
        fcntl.flock(lock, fcntl.LOCK_EX)    # one runner starts jobs at a time
        booting = boot_slots_in_use()
        while waiting and len(running) < limit:
            j = next((j for j in waiting if j.kind != "fs" or
                      booting < MAX_BOOTING), None)
            if j is None:
                break
            ramping = sum(time.time() - r.started < RAMP_S for r in running)
            free = mem_available_gib() - ramping * peak
            if free < peak + FREE_FLOOR_GIB:
                if not held:
                    say(f"memory guard: {free:.1f} GiB free after the "
                        f"starting jobs, need {peak + FREE_FLOOR_GIB:.1f}; "
                        "holding the next job")
                held = True
                break
            held = False
            waiting.remove(j)
            j.start()
            running.append(j)
            booting += j.booting
            say(f"{j.name}: started ({len(running)} running here, "
                f"{booting} booting on this machine)")
        fcntl.flock(lock, fcntl.LOCK_UN)
        time.sleep(10)
    now = os.stat(IMAGE)
    same = (now.st_size, now.st_mtime) == (img.st_size, img.st_mtime)
    say(f"done: {failed} failed; shared image unchanged: {same}")
    print(f"done: {failed} failed; shared image unchanged: {same}")
    sys.exit(1 if failed or not same else 0)


if __name__ == "__main__":
    main()
