# OpenSLI engineering instructions

Continue on develop/presentation-runtime. Preserve main and the existing Orbit benchmark. Do not tag v1.0 until physical validation passes. Never claim universal game acceleration or unified VRAM.

## First tasks
1. Inspect git status and all existing source and tests. Locate the user's earlier v0.2/v0.3 preview archives locally; verify provenance and diff against main before importing. Do not overwrite unrelated changes. If missing, document the blocker.
2. Run python -m unittest discover -s experimental and existing CMake/CTest suite. Add Windows/Linux CI, record actual results.
3. Port experimental/presentation_policy.py into tested C++17 runtime code. Separate policy from backend. Use monotonic clocks, measured per-path percentiles, bounded queues, fence-safe resource reuse, reset epochs and conservative fallback.
4. Build transport benchmark: staged copies, shared pinned host allocations where supported, direct P2P only after capability and integrity checks. Compare USB4, OCuLink and internal PCIe when available. Never modify drivers or BIOS automatically.
5. Build opt-in completed-frame capture/offload prototype for owned test application. Secondary owns presentation where possible. Implement real GPU upscaling and interpolation; distinguish generated from native frames. Then investigate supported desktop capture and explicit Vulkan layer. No anti-cheat bypass or protected-content capture.
6. Implement metadata contract (color space, crop, frame ID, timestamps, fences, optional depth/motion/HUD/reset), HDR/VRR/display changes and fallback. Test each capability separately.
7. Implement independent service SDK with cooperative bounded chunks, strict presentation priority, cancellation, resource budgets and llama.cpp/ComfyUI integrations. Benchmark pipeline and tensor splitting separately; no assumed speedups.
8. Add authenticated opt-in LAN workers, versioned protocol, bounded payloads and explicit resource ownership. Add engine-authored render pass contract with read/write dependencies and measured admission test. Study DXVK/vkd3d-proton without committing to forks.
9. Add management UI, documentation, reproducible benchmarks, dependency/license audit and release packaging.

## Validation
Primary target Windows 11, RTX 5090 32GB plus external RTX 5080 16GB over USB4; Linux secondary. Do not assume secondary is connected. Measure native-only, primary-only postprocessing and dual paths with identical workloads. Report base FPS, generated FPS, p95/p99, transfer latency, missed deadlines, visual artifacts, power and input-to-photon latency where instrumentation exists. Label simulation and software adapters clearly. Fail closed on unsupported paths. No fake measurements.

## Maintenance
Small reviewable commits; tests before push; keep changelog and capability matrix. Push verified changes to development branch, open PR for review, preserve stable main. Record blockers and incomplete features. Do not publish secrets, local model weights or personal files. Ask before installing system drivers, changing machine settings or merging a stable release. Use official SDKs and audit third-party licenses.
