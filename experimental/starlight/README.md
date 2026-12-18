# Starlight lighting experiment (opt-in, offline)

Experimental Level 3 lighting replay. Disabled by default: nothing here is
built or tested unless the build is configured with
`-DOPENSLI_STARLIGHT_EXPERIMENT=ON`. It uses no game, Starlight binary, DLL,
network, or second GPU, and it changes no application binary.

## Evidence class

Everything in this folder is CPU simulation / Windows CPU tests with
synthetic inputs. There is no GPU, two-device D3D12, USB4, peer-DMA, or
gameplay result. Only one RTX 5090 is present on the test machine.

## Contents and phase status

- `lighting_replay.hpp` + `replay_test.cpp` (Phase 2): the supplied offline
  replay against the current engine headers, plus snapshot (material/light)
  revision checks and a retirement flag that is separate from admission.
  Reset invalidates the logical ticket at once; `retirement_pending()` stays
  set until the owner calls `retire()`, and the owner must not reuse that
  physical slot before then. The replay is single-owner and is not a
  thread-safe broker.
- `replay_extended_test.cpp` (Phase 2): delayed and out-of-order completions,
  stale material/light revisions, reset before retirement, clock rollback,
  and bounded queue pressure (one outstanding request, 256-entry batch cap).
- `reference_scene.hpp` + `reference_scene_test.cpp` (Phase 3): one small
  static CPU scene shaded identically on the local and replay paths with
  deterministic rays and a logical 120 Hz per-frame clock. No D3D12 reference
  was added, because that would need a new owned-device test without any
  second device to validate against. No benchmark average is sent to
  `Scheduler::observe`; warmup uses individual synthetic per-cycle fixtures.
- `transport_mock.hpp` + `transport_mock_test.cpp` (Phases 4-5): the
  transport benchmark design (two independently identified devices, reusable
  staging slots, directional fences, staged copies compared with shared
  heaps, every mode closed until identity, integrity, and route checks pass,
  and no peer-DMA claim from a shared handle) exercised through a mock
  backend. Absent or non-distinct pairs stay closed and record nothing.
  Integrity failure, timeout, device removal, and out-of-order outcomes are
  recorded per job in `job_records.hpp` with p50/p95/p99 and timeout rates.
  Those summaries are bookkeeping only and are never fed to a Scheduler.
- `bench.py` + `test_bench.py`: the supplied offline Starlight 0.46.8 CSV
  reader. Its output stays `eligible_for_admission=false`.

Phase 6 (game bridge) is deferred and not implemented.

## Run

From a configured build with the experiment on, the CTest entries are
`starlight_replay`, `starlight_replay_extended`, `starlight_reference_scene`,
`starlight_transport_mock`, and `starlight_bench_py`. Direct build:

```powershell
cl /nologo /EHsc /std:c++17 /O2 /DNDEBUG /I"<checkout>\src" replay_test.cpp
python -B -m unittest -v test_bench
```
