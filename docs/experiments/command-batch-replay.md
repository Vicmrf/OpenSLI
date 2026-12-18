# Experiment design: recorded command batch replay

**Status: experimental / research. Not implemented. Unmeasured. OFF by
default. No performance gain is claimed until measured.**
This document is a design only. It adds no code, changes no behavior, and
reports no result. If it is ever implemented, it will be opt-in, off by
default, and native fallback will remain available at every point.

**Provenance and license note.** The general idea of capturing a sequence of
device operations once and replaying it cheaply — in the style of graph
capture and replay — is inspired by the graph-capture work in the kuda
project in [MisaZhu/ewokos.projects](https://github.com/MisaZhu/ewokos.projects),
which is licensed under Apache-2.0 (credit: the kuda authors / MisaZhu).
Only the idea is borrowed. Any OpenSLI implementation must be original
code written against OpenSLI's own D3D12/Vulkan paths; no kuda code,
headers, or text may be copied. This document itself was written from
scratch. D3D12 bundles are mentioned as the native Windows mechanism a
future implementation would evaluate first; nothing here assumes their
behavior beyond vendor documentation.

**Number policy.** Every number in this document is a *hypothesis*, a
*proposed threshold to be tested*, or *unmeasured*. None of them is a
measurement.

## Idea

In the dual-GPU presentation path, the per-frame cross-device work is
similar from frame to frame: copy the frame (or its dirty regions) to the
secondary, run the secondary's post-process or AI pass, copy or present the
result, with fences between the stages. Recording that command sequence
once — resources, copy regions, pass parameters, and fence points bound in
advance — and then replaying it with a single submit per frame (the style
of D3D12 bundles or CUDA graphs) could, as a hypothesis, reduce CPU-side
command recording and submission overhead. GPU-side execution time is not
expected to change from replay alone; any claim is limited to CPU submit
cost and its effect on frame pacing, and only once measured.

Recording is a cache of work already admitted by the existing rules. It
does not change *whether* work is offloaded: the scheduler's admission
decision, the residency manager's accounting, pipeline split before any
whole-frame shortcut, one owner per resource, and spill to system RAM
first all stay in charge. A recording is only ever replayed for a frame
that the normal path would have admitted anyway.

## What a recording would contain

- The ordered operations for one frame shape: copies with their regions,
  the secondary pass invocation, and fence signal/wait points in their
  original order. Barriers and dependencies are part of the recording;
  replay never reorders or drops them.
- The identity of every bound resource (adapter, allocation, scene and
  material revision, frame dimensions and format), so staleness can be
  detected before replay.
- The residency footprint, charged to the owning adapter through the
  existing residency manager for as long as the recording is alive.
  Retiring a recording releases its reservations like any other unused
  allocation; recordings are never charged to the other adapter's budget.

One recording serves one shape. A frame that does not match the recording
exactly is not replayed; it uses the normal per-frame path or native
fallback.

## How it would be measured

No gain is claimed until all of the following exist:

1. **Own microbenchmark (primary evidence).** An owned harness submits the
   same synthetic cross-device workload two ways — freshly recorded per
   frame (baseline) and replayed from one recording — with identical
   inputs, resolutions, formats, and effects. It reports CPU submit time
   per frame (time spent recording and submitting, measured on the CPU
   around the submit calls) separately from GPU completion, over repeated
   runs, with base and replayed runs interleaved to expose drift. Only one
   RTX 5090 is present today, so until a real second adapter exists this
   harness can measure at most same-adapter or simulated submission cost,
   labelled as such; it cannot measure a cross-GPU path.
2. **PresentMon (pacing evidence).** Where a real presentation path is
   being exercised, PresentMon captures would compare frame pacing
   (present intervals, dropped frames) between baseline and replay under
   the same workload. PresentMon numbers would be reported as captured,
   never adjusted, and CPU submit savings would not be inferred from them
   alone.
3. **Reporting.** Base FPS and generated/displayed FPS are reported
   separately, with p50/p95/p99 frame intervals, CPU submit time, missed
   deadlines, and replay invalidation counts. Warmup, calibration, and
   timed runs are kept separate. Averages across unlike runs are not used;
   in particular, no replay timing is ever fed to `Scheduler::observe` as
   if it were a fresh per-frame observation — only real completed cycles
   train admission, exactly as today.

## Success criteria (proposed thresholds, unmeasured)

All of these would have to hold in the microbenchmark, on identical
inputs, across repeated runs, before replay could be enabled by default
(it would still ship off by default until separately approved):

- CPU submit time per frame is lower with replay than baseline, with the
  improvement consistent across runs rather than inside run-to-run noise.
- No regression in frame-interval p95/p99 and no increase in missed
  deadlines or dropped frames in the pacing capture.
- Output is identical to the baseline path for the same inputs (the
  existing identity/order/image checks pass unchanged).
- Invalidations behave as specified below: a stale recording is never
  replayed, and fallback after a failed replay is always available.

If the criteria are not met, the recording path stays experimental or is
removed; the baseline path is unaffected either way. These thresholds are
hypotheses to test, not predictions.

## Invalidation rules

A recording must be rebuilt (and the old one retired through the residency
manager) whenever any bound fact changes, including:

- Frame dimensions, format, or crop; display or swapchain change; resize.
- Scene, geometry, material, or light revision change; camera cut or any
  reset that already invalidates scheduler history today.
- Adapter identity, driver, or route change; secondary device loss (which
  also retires every recording bound to that adapter).
- Residency pressure: the owning adapter's budget can no longer hold the
  recording alongside resident work. Recordings are evicted before resident
  model work is disturbed, and eviction falls back to per-frame recording.
- Any fence or completion failure, timeout, or validation mismatch during
  replay. One failed replay invalidates the recording; it is not retried
  blindly.
- Scheduler epoch change. A recording from an older epoch is stale by
  definition and must never be replayed.

## Fallback

Fallback is per frame and immediate. If no valid recording exists, the
frame is recorded normally; if replay is rejected or fails, that frame
completes through the normal path, and native fallback (presenting the
unprocessed frame) remains available exactly as it does today. A replay
failure never blocks presentation, never presents a frame twice, and never
leaves a resource owned by two paths: the recording owns its bound
resources until it is retired, and per-frame work never aliases them.

LAN and worker behavior are unrelated to this design and stay
loopback-only. Nothing here requires or enables a second process, a
network path, or a game.

## What this cannot prove (yet)

- That CPU submit overhead is a meaningful share of frame time in the real
  path. It may be negligible; the microbenchmark exists to find out.
- Anything about real cross-GPU execution, which needs a physical second
  adapter, verified identity, and the existing commissioning gates.
- Any gameplay, quality, or latency result. Those need the deferred,
  separately approved hardware work, not this document.
