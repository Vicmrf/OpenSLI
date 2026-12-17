# OpenSLI roadmap · v0.2 through v1.0

Work on `develop/presentation-runtime` in [PR #1](https://github.com/Vicmrf/OpenSLI/pull/1). This is a development plan. Orbit identifies itself as 0.3-preview and the C SDK as 0.9.0-dev. Neither version string certifies the intervening milestones.

## Current task for Cursor

**Validate the v0.3 copy window on Windows, then work on the owned Vulkan swapchain producer for v0.4.** The capped transfer probe is implemented. Fetch the current branch, preserve local edits and fast-forward only when safe. If the checkout has conflicting work, validate from a separate worktree. Do not stage unrelated local files.

Run these checks on the RTX 5090 from an x64 developer PowerShell in the repository root. Stop on any failed command.

```powershell
git status -sb
git rev-parse HEAD
cmake -S . -B build-cursor -A x64
cmake --build build-cursor --config Release --parallel
ctest --test-dir build-cursor -C Release --output-on-failure
Push-Location build-cursor/bin/Release
try {
    .\OpenSLI.exe --list
    foreach ($depth in 1,2,3) {
        .\opensli-runtime.exe --transport --in-flight $depth
        if ($LASTEXITCODE -ne 0) { throw "Transfer test failed at depth $depth" }
    }
} finally { Pop-Location }
```

For each supported path verify both directions and sizes, integrity, peak equal to the requested depth, and seven timed samples after two warmups. Document any unsupported imports. Record the Windows results in PROGRESS.md and the capability matrix. Do not compare the new readback-inclusive latencies to historical serial timings. Peer DMA stays disabled until two physical adapters and a separate integrity test are available. Leave main and tags alone.

## Milestones and acceptance criteria

| Version | Scope | In the branch | Evidence still required |
| --- | --- | --- | --- |
| v0.2 | Adaptive split rendering and AI benchmarks | Five Orbit policies including gVulkan-style columns. Local llama-bench layer and tensor comparison tools. | Repeat the [matched benchmark](docs/experiments.md) on physical cards. Keep image checks and unsuccessful trials. Verify actual model placement and prompt versus decode rates. |
| v0.3 | Topology and transport | Device and group information, host staging, verified shared-host import, directional costs in Orbit. Bounded staged and shared probes verify each transfer in both directions. | Repeat the copy-window tests on Windows. Measure USB4. Compare internal PCIe and OCuLink when available. Require capability and integrity before peer DMA. |
| v0.4 | Completed-frame boundary, Level 0 | Opt-in observation layer and [raw frame adapter](docs/architecture.md#completed-frame-adapter). | Add an owned Vulkan swapchain producer with real completion fences and explicit consent. Validate format, crop, timestamps, discontinuities and safe bypass. Keep desktop capture opt-in and skip protected surfaces. |
| v0.5 | Secondary presentation and interpolation | Solo, SFR, AFR, helper filtering, Vulkan upscaling and motion-aware midpoints. D3D12 window selects an attached adapter. | Exercise both display locations. Replace the CPU readback and re-upload where supported. Prove chronological output, bounded reuse, reset handling and image quality with moving scenes. |
| v0.6 | Deadlines and automatic fallback | Tested C++ admission policy, frame slots, C SDK and a short Orbit split pilot. | Connect the scheduler to live presentation. Compare native, primary post and helper post. Drop stale work, lower the multiplier on misses, bypass unsupported paths immediately and demonstrate recovery without queue growth. |
| v0.7 | Enhanced metadata and display compatibility, Level 1 | Motion and HUD planes, reset ticks, display-change resets, metadata types and a D3D12 probe. | Validate depth and motion conventions, HUD edges, color transforms, HDR, VRR, resize, monitor loss, borderless and fullscreen transitions, screenshots and overlays. Disable unsupported paths by application profile. |
| v0.8 | Independent AI services, Level 2 | Priority and budget tests, local process and HTTP probes, llama-bench tools. | Run bounded cancellable chunks against real application jobs. Prove presentation priority under load, separate model capacity from speed and test memory pressure. Validate local llama.cpp and ComfyUI jobs with user-supplied inputs. |
| v0.9 | Network workers and engine SDK, Level 3 | Token-checked worker, bounded wire format and explicit resource and pass checks. | Keep loopback as default. Add secure opt-in discovery, encrypted authenticated transport, timeouts, replay protection and disconnect recovery before deployment. Demonstrate one engine-authored pass with a measured advantage and safe fallback. |
| v1.0 | Validated integrated runtime | Development branch, CI, test tools, management prototype and documentation. | Meet the release criteria below, document supported combinations and limitations, verify packaging and obtain approval for a stable release. |

## Release criteria

- Use two distinct physical adapters on Windows 11. The target pair is a desktop RTX 5090 and an external RTX 5080. Record actual connection and monitor routing. Never infer a cable from the GPU model.
- Compare identical inputs, resolution, format and effects across native, local processing and offload. Keep calibration, audit and timed runs separate. Record base and generated FPS separately, native and display interval p95/p99, transfers, queue depth, misses, artifacts and recovery. Record power and input-to-photon only with real instrumentation. Leave missing measurements visibly unknown.
- For Orbit require at least 60 measured frames per mode, at least 5% higher median throughput, no p95 regression, all three image checks and a repeat run before claiming a win. That criterion applies only to Orbit. For presentation protect base throughput, latency, pacing and visual quality. Leave offload disabled when evidence is missing or unfavorable.
- Pass Linux and Windows CI plus physical tests for each advertised route. Include a reproducible build, dependency and license review, package checksums, clean installation and removal instructions, failure recovery, and a compatibility table. Keep secrets, machine paths, model weights, generated binaries and private evidence out of the source repository.
- No automatic driver or BIOS changes, transparent VRAM pooling claims, universal game promises or anti-cheat workarounds. Leave stable main and release tags untouched until hardware evidence and explicit release approval are recorded.
