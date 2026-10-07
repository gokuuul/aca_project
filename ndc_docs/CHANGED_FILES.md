# Edits to existing gem5 files

Every edit to a file that exists in upstream gem5 v25.1.0.1, with the reason. New files (ndc_* / NDC* / policy_manager*) are not listed here.

| File | Change | Why | Phase |
|---|---|---|---|
| (none yet) | | | |

Planned for Phase 1: `src/mem/SConscript` (register PolicyManager), `src/mem/physical.cc` (skip the backing store for null memories outside the address map; this re-applies the ISPASS'23 change).
