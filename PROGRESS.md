# Progress

Branch: `develop/presentation-runtime`. Do not merge to `main` or tag v1.0 from this file.

## Current work

Follow [the roadmap and Windows checklist](ROADMAP.md). The combined Linux suite now passes 17/17 tests, including a pixel-exact stream test for motion, HUD masking, cuts, frame ID wrap and truncated input. Playback was also exercised across both orders of two software drivers. Windows display ownership and real cross-adapter performance still require physical tests.

## Provenance

The initial Windows checkout had only the 0.1 package. The v0.2 preview and v0.3 working source have since been recovered and integrated here. **No preview ZIP is required.** Open `OpenSLI.code-workspace` from this checkout in Cursor. Check `git status -sb` before editing. The player is in `src/player.hpp`, the GPU filter in `src/post.comp`, and the scheduling reference and runtime in `experimental/` and `src/runtime/`.

The 20 source and project files inside the v0.2 preview ZIP matched the preview working tree byte for byte. ZIP SHA-256 was `3e078432e111cf28654731b7c46001cf89b2f6ebf321dbd0dfc0b9c5a817cb3a`. Orbit changes were compared with main at `3acc021` and combined with development commit `73f44da`. The v0.3 source came from the continued working tree. No preview binaries or local machine paths are required.

## Build

Windows, Visual Studio 2022 Build Tools, CMake, vendored Vulkan headers, glslang 16.7.0 in `.tools/glslang/bin` (not committed):

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Run GPU tools from `build\bin\Release` so `orbit.spv` is beside them.

## Original Windows results before integration

Date: 17 December 2026. One Vulkan device: NVIDIA GeForce RTX 5090, 32187 MiB, API 1.4. No Radeon iGPU and no RTX 5080 were enumerated. Cable class was not detected. Input-to-photon and power were not instrumented.

`OpenSLI.exe --self-test` (320x180, 1 sample, same adapter, exit 0):

- Solo median after the matched trial: 0.079 ms
- Split median at 5% secondary: 0.349 ms
- Staged transfer medians: 4096 bytes 0.305 ms, 57600 bytes 0.324 ms, 230400 bytes 0.434 ms
- All six calibration splits had 0 outlier pixels

Later `GpuTests.exe` run (exit 0):

- Staged 230400 bytes, integrity pass, same adapter, median 0.4752 ms
- Shared-host import, integrity pass, same adapter, median 0.3575 ms
- Peer: not attempted
- D3D12 copy on NVIDIA GeForce RTX 5090: pass
- Present of an Orbit frame, mailbox, srgb8, 3 frames, present-call median 0.2261 ms

`WorkerSpawn.exe` (exit 0): worker returned 23040 bytes on 127.0.0.1.

Final local `ctest -C Release`: 6/6 passed (`split_frame`, `logic`, `runtime`, `gpu_checks`, `worker_once`, `presentation_policy_py`). The millisecond figures above are from the captured `GpuTests.exe` and `--self-test` output, not from a second unpublished run.

These numbers are one machine and one or two runs. They are not a two-GPU speedup.

## Integration checks

On Linux the original runtime passed 4/4 CTests and 6/6 Python policy cases. With the preview changes, 16/16 CTests passed and five playback modes passed in both software-adapter orders with synchronization validation, RGB audit and exact output lengths. Mesa llvmpipe and SwiftShader exercise code paths only. The Windows CI job now uses the installed Visual Studio generator.

## Not done

- Second physical GPU, USB4, and OCuLink comparison
- Peer-copy integrity check
- Physical validation of the GPU upscaler and Windows playback window
- Capturing another process, or an implicit Vulkan layer
- A llama.cpp timing run (no model is configured)
- Tagging or merging v1.0

## Resume

Start at [Current task for Cursor](ROADMAP.md#current-task-for-cursor). Run the integrated Windows tests before comparing their results with the historical measurements above.
