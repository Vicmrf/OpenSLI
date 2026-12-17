# Progress

Branch: `develop/presentation-runtime`. Do not merge to `main` or tag v1.0 from this file.

## Provenance

No local v0.2 or v0.3 OpenSLI archive was found. `C:\Users\victo\Downloads\OpenSLI-v0.1.0-Windows-x64.zip` is the 0.1 package. The develop branch already contained `AGENTS.md` and `experimental/presentation_policy.py`. Those files were kept and the Python policy was ported. Source files matched the branch aside from the zip README's line endings and distribution wording; the git README was kept.

## Build

Windows, Visual Studio 2022 Build Tools, CMake, vendored Vulkan headers, glslang 16.7.0 in `.tools/glslang/bin` (not committed):

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Run GPU tools from `build\bin\Release` so `orbit.spv` is beside them.

## Last local results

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

## Not done

- Second physical GPU, USB4, and OCuLink comparison
- Peer-copy integrity check
- GPU compute upscaler (CPU Catmull-Rom is tested)
- Capturing another process, or an implicit Vulkan layer
- A llama.cpp timing run (no model is configured)
- Tagging or merging v1.0

## Resume

1. Read this file, `docs/capability-matrix.md`, and `AGENTS.md`.
2. Re-run `ctest` from a clean build before editing.
3. If a second adapter appears in `OpenSLI.exe --list`, measure staged, shared-host, and only then a peer path that checks a known pattern before any timed claim.
