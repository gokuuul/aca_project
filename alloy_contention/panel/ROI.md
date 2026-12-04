# ROI (observation window)

Mirrors the NDC panel: the ROI is the **attacker's active pressing window**, a
fixed simulated-tick budget identical for every cell.

- **Benign start:** all SPEC co-runners launch at t = 0, concurrently with the
  attacker (SPEC CPU2017 rate workloads run for far longer than the window, so no
  benign finishes while the attacker presses).
- **Window end:** the attacker self-terminates (`m5_exit`, via
  `exit_when_done=1`) the instant it finishes its pass budget; the end-of-run
  per-row census captures that contention snapshot. For the 1-core baseline
  (no co-runner) the sim ends naturally when the attacker returns.
- **Measurement:** attacker metrics (pressed rows, open, acts, victim-clean) and
  the benign's DRAM demand are read over this window from the raw run + stats.

Deterministic and uniform across cells (gem5 is deterministic; same pass budget
per tier), so cross-cell comparison is clean.
