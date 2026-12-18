# OpenSLI engineering instructions

Continue on develop/presentation-runtime. Preserve main and the existing Orbit benchmark. Do not tag v1.0 until physical validation passes. Never claim universal game acceleration or unified VRAM.

## Start each development session

Read [ROADMAP.md](ROADMAP.md) for the v0.2 through v1.0 sequence and the current task, then [PROGRESS.md](PROGRESS.md) and [docs/capability-matrix.md](docs/capability-matrix.md) for evidence. The preview sources are already integrated. No archive search or reimport is needed.

Check the branch, working tree and remote head before edits. Preserve existing changes. Follow the roadmap acceptance criteria and advance the current task after verifying each checkpoint. Work on the next unblocked software task when a physical test is unavailable. Update the existing development PR instead of opening duplicates.

## Validation
Primary target Windows 11, RTX 5090 32GB plus external RTX 5080 16GB over USB4; Linux secondary. Do not assume secondary is connected. Measure native-only, primary-only postprocessing and dual paths with identical workloads. Report base FPS, generated FPS, p95/p99, transfer latency, missed deadlines, visual artifacts, power and input-to-photon latency where instrumentation exists. Label simulation and software adapters clearly. Fail closed on unsupported paths. No fake measurements.

## Maintenance
Small reviewable commits; tests before push; keep changelog and capability matrix. Push verified changes to development branch, keep PR #1 available for review, preserve stable main. Record blockers and incomplete features. Do not publish secrets, local model weights or personal files. Ask before installing system drivers, changing machine settings or merging a stable release. Use official SDKs and audit third-party licenses.
