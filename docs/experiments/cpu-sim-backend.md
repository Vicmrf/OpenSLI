# Experiment design: CPU simulation backend for two-GPU code paths

**Status: experimental / research. Not implemented. Unmeasured. OFF by default.**
This document is a design only. It adds no code, changes no behavior, and
claims no result. If it is ever implemented, it will sit behind an opt-in
flag that defaults to off, and the native fallback will remain the default
path whenever the simulation (or a real secondary device) is absent,
unhealthy, or unhelpful.

**Provenance and license note.** The general idea of a host-CPU simulation
backend behind a device-style programming interface — so higher-level logic
can be exercised on a machine with no accelerator — is inspired by the kuda
project in [MisaZhu/ewokos.projects](https://github.com/MisaZhu/ewokos.projects),
which is licensed under Apache-2.0 (credit: the kuda authors / MisaZhu).
Only the idea is borrowed. Any OpenSLI implementation must be original
code written against OpenSLI's own interfaces; no kuda code, headers, or
text may be copied. This document itself was written from scratch.

**Number policy.** Every number in this document is a *simulation parameter*,
a *hypothesis*, or *unmeasured*. None of them is a measurement of real
hardware, and none of them may be quoted as one.

## Motivation

OpenSLI's two-GPU decisions — admission (Scheduler), model residency
(ServiceQueue), pipeline split, and fallback to a single GPU — can currently
be exercised end-to-end only in CPU unit tests with hand-scripted values, or
on a machine with two physical adapters. Only one RTX 5090 is present on the
development machine, and no second adapter should be assumed. A fake device
pair running entirely on the CPU would let CI run the *decision logic* on
every commit, including failure paths that are hard to provoke on demand
with real hardware, without pretending to measure a link.

This complements, and does not replace, the existing simulated adapters in
`src/runtime/orchestration.hpp` (CPU-only deadline and placement checks) and
the offline experiments. It must never be confused with a transport
measurement: the same-adapter staged ladder, for example, stays a
same-adapter result regardless of what the simulation reports.

## What the backend would simulate

A pair of fake adapters behind the existing backend seam, with the stock
NVIDIA backend remaining the default everywhere:

| Simulated property | Parameter (hypothesis / unmeasured) |
| --- | --- |
| Copy time | `t = t0 + bytes / B_eff`, with configurable fixed latency `t0` and effective bandwidth `B_eff` per direction. These are knobs to sweep, not link measurements. |
| Primary VRAM budget | 32 GB simulation budget, matching the nominal size of the target primary card. A configured budget, not a probed value. |
| Secondary VRAM budget | 16 GB simulation budget, matching the nominal size of the planned secondary card. A configured budget, not a probed value. |
| Residency | Allocations charge the owning fake adapter's budget through the same residency accounting the real path uses. Residency is per-adapter and never pooled or unified. |
| Allocation failure | An allocation past the owning adapter's remaining budget fails. Consistent with existing OpenSLI policy, the caller spills to system RAM first; only if that is impossible does the work stay local. |
| Compute passes | A post-process / AI pass reports a configurable synthetic duration. It executes no real shader or kernel work. |
| Presentation | Nothing is displayed. Frames complete logically so scheduling, ordering, and fallback decisions can be observed. |

Ownership rules are unchanged from the real design: one owner per resource,
pipeline split is attempted before any whole-frame or peer shortcut, spill
to system RAM comes before giving up, and native fallback is preserved in
every failure below.

## Failure injection

Each fault is opt-in per test, deterministic, and off unless requested:

- **Timeout:** a copy or pass does not complete within its deadline. The
  scheduler must count a missed deadline and fall back; the late completion,
  if it ever arrives, is stale and must not be applied.
- **Device loss:** the secondary adapter disappears mid-run. In-flight work
  is abandoned, residency on that adapter is discarded, and subsequent work
  stays on the primary. Loss does not resume automatically.
- **Stale residency:** model bytes reserved against an old capacity or an
  old scene revision are presented for execution. They must be rejected
  before any callback, as in the existing residency tests, with unused
  reservations released.
- **Allocation failure:** the secondary (then system RAM) cannot hold an
  allocation. The pass must stay local or be dropped, never partially run.
- **Slow secondary (hypothesis sweep):** `B_eff` / pass duration values are
  chosen so the simulated secondary is slower than local execution. The
  admission gate must keep work local; the simulation must not be able to
  make an unhelpful path look attractive by construction.

## What this cannot prove

- Real link bandwidth, latency, or PCIe/USB4/OCuLink behavior of any kind.
- Real driver behavior, including the stock NVIDIA driver, BAR behavior,
  peer access, or device enumeration.
- Any speedup, FPS change, frame pacing, or input-to-photon latency.
- That a decision taken against synthetic costs is the decision real
  hardware timings would produce. Simulated profiles must be labelled
  simulated everywhere they surface, and must never be written into a
  hardware profile or fed to admission as if measured.

## Test plan

All tests are CPU tests. A scenario passes only if the *decision* matches
the expectation; no timing value from the simulation is itself a pass
criterion beyond the configured ordering (for example "slower than local").

| Scenario | Expected decision | Pass criteria |
| --- | --- | --- |
| Fast simulated secondary (hypothesis values) | Offload admitted after the existing training rule is satisfied with synthetic per-cycle observations | Work runs on the secondary; local and offloaded outputs agree; counters show a completed, on-time job |
| Slow simulated secondary | Work stays local from the start | No offload is admitted; the existing measured-advantage rule is not weakened to make the simulation pass |
| Copy timeout mid-run | Miss counted, native fallback, late result discarded | No stale result is applied; ordering and identity checks still pass; later frames can still be admitted locally |
| Secondary device loss | Fall back to primary-only and stay there | No crash, no resumed use of the lost adapter, residency on it is forgotten |
| Stale residency presented | Rejected before any callback; unused reservations released | A later fitting job is admitted and runs (mirrors the existing shrink tests) |
| Secondary allocation failure | Spill to system RAM first, else stay local | No partial execution; accounting returns to its pre-attempt values on failure |
| VRAM budget exhaustion on secondary | New work stays local; resident work is unaffected | Budgets are never pooled across the two fake adapters |
| Simulation disabled (default) | Nothing changes | The default build and default CTest set are byte-for-byte the current ones |

### Mapping onto existing CTest entries

Implemented incrementally, these tests would extend tests that already
exist rather than replace them:

- `runtime` (RuntimeTests): scheduler admission, residency, and fallback
  decision scenarios, including the slow-then-fast recovery and stale-set
  cases already covered there.
- `logic` (LogicTests) and `split_frame`: split-policy decisions against
  simulated per-device costs, extending the existing simulated-adapter
  checks.
- `transport_window` (TransportTests): bounded-copy bookkeeping under
  injected timeout and loss, at the logical level only.
- `presentation_policy_py` and `ai_bench_py`: unchanged; the Python
  reference policy stays the oracle for admission decisions.

New tests would be CPU-labelled, deterministic (no wall-clock dependence),
and registered only when the experiment flag is on, so the default CTest
count is unchanged.

## Open questions

- Should simulated time advance a logical clock owned by the test, so
  deadlines expire deterministically? (Preferred; wall-clock sleeps in CI
  are flaky.)
- Where does the fake backend register so the stock backend stays default
  in every existing binary? This must be answered in code review before
  any implementation; this document deliberately specifies no scaffolding.
