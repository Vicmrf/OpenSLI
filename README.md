# OpenSLI

**When does a second GPU save more time than it costs to move the pixels back?**

OpenSLI is a C++17 and Vulkan experiment in split-frame rendering. Two GPUs trace different regions of the same scene. The program reassembles the frame on the primary GPU, checks it against a single-GPU reference and measures how long the entire operation took.

![Orbit, the benchmark scene with six reflective spheres above a tiled plane at sunset](docs/orbit.jpg)

*Orbit, rendered by the included [Vulkan compute shader](src/orbit.comp).*

## Development checkout

Open [OpenSLI.code-workspace](OpenSLI.code-workspace) in Cursor on `develop/presentation-runtime`. The earlier previews are integrated. Start with the [v0.2–v1.0 roadmap](ROADMAP.md), [progress](PROGRESS.md) and [build instructions](#rebuild-and-test). No earlier download is required. The runtime SDK and Orbit have separate development versions.

## What Orbit measures

| Question | Measurement |
| --- | --- |
| How much work should the second GPU take? | Test six shares from 5% to 50%, then repeat the fastest valid split. |
| What does moving pixels cost? | Time the transfer through system memory, including queue submission and synchronization. |
| Does the image still match? | Compare three animation frames with the primary-only render and count pixel differences. |
| Is the split consistently faster? | Compare median and 95th-percentile frame times over the same sequence. |

**Current status** · Linux software-device tests passed with Mesa llvmpipe and SwiftShader. On 17 December 2026 a Windows 11 machine enumerated one Vulkan device, an NVIDIA GeForce RTX 5090. `OpenSLI.exe --self-test` completed on that GPU. A second physical GPU was not visible, so there is still no two-GPU speedup measurement. The presentation runtime on `develop/presentation-runtime` is described in [PROGRESS.md](PROGRESS.md) and is not a v1.0 release.

The default benchmark runs offscreen. It does not enable NVIDIA SLI, pool video memory or change how existing games render. OpenSLI is an independent project with no NVIDIA affiliation.

## Presentation runtime

`OpenSLI.exe` runs the benchmark or the optional player. `opensli-runtime.exe`, built from this branch on Windows, can list devices, repeat the transport measurement, and present one owned frame. It does not capture other programs. See [the capability matrix](docs/capability-matrix.md).

### Orbit player

From the build output folder, try these on a single adapter.

```powershell
.\OpenSLI.exe --self-test --play post --scale 2 --sharpen --blend --audit --frames 5
.\OpenSLI.exe --single --play solo --window --frames 300
```

Use `--play solo|sfr|afr|post|auto`. SFR divides one frame, AFR overlaps pairs of independent Orbit frames, and post runs a Vulkan filter on the helper. Auto compares 24 solo and split samples. It keeps solo unless the split improves median throughput by at least 5% without increasing p95. This short pilot is specific to Orbit. The filter accepts `--scale 2`, `--sharpen`, `--contrast`, `--denoise`, `--temporal` and `--blend`. Blend inserts a simple midpoint between real frames and can ghost. It does not estimate motion. Use `--audit` for a separate correctness run. Playback writes `timeline.csv` and a first image. Alternatively `--pipe` writes raw RGBA8 to stdout. Windows `--window` uses D3D12 and a CPU readback. There is no game capture.

For completed frames, GPU motion interpolation and monitor selection see [the input and display contract](docs/architecture.md#completed-frame-adapter).

See [the policy guide](docs/experiments.md) for the five split policies and llama-bench comparisons. Use `--transport auto|staged|shared` for split rendering. The shared path imports one host allocation into two devices and checks the pixels. The explicit observation layer is exercised by `ctest -R observer -V` without global installation.

## Try it

Follow the [build instructions](#rebuild-and-test) for Windows x64 or Linux. Run the executable from its build folder so it can find `orbit.spv`. For a double-click Windows launcher, copy `START.cmd` next to the built executable and shader.

Open `results/latest.html` after a run for a local report. Each run also writes a summary, frame timings and a reference image in its own subfolder. No telemetry is sent.

With one adapter, run the solo baseline or use `--self-test` to exercise both paths on the same hardware. With two adapters, check the device order with `--list` before comparing them.

## An example where splitting took longer

In a short 720p test, llvmpipe rendered the full frame in **18.00 ms** at the median. Giving 5% of the rows to SwiftShader increased that to **24.78 ms**. All three image checks passed. Both implementations ran on the CPU, so these numbers illustrate how to read the report. They cannot predict results on a pair of graphics cards.

[Sample summary](docs/summary.txt) · [Frame timings](docs/frames.csv) · [Report a hardware test](https://github.com/Vicmrf/OpenSLI/issues/new?template=benchmark.md)

## What the result means

- The solo and split trials use the same moving camera-space scene, sample count and sequence of animation ticks. Lower frame times are better. P95 is the 95th percentile, which exposes slow frames the median can hide.
- The default is 1280 × 720, four samples per pixel and 60 measured frames per mode. First run the default, then rerun at your intended resolution. Close other GPU workloads, keep power settings stable and repeat at least three times.
- The prototype labels a split as a win only with two hardware-class adapters, at least 60 frames per mode, at least 5% higher median throughput, no increase in p95 frame time and three passing frame checks. These are project screening thresholds, not a statistical guarantee. Confirm that the verdict repeats.
- Throughput change is 100 × (solo median / split median − 1). A negative value means the extra GPU slowed this workload. Short runs and software tests are diagnostics. Inspect frames.csv if the results vary.
- Both GPUs perform actual ray tracing. No interpolated frames are counted. The test ends when the assembled RGBA8 frame is in a buffer on the primary GPU. It excludes display presentation, game simulation, input latency, live streaming of scene assets and post-processing. Results apply only to this scene.
- This code does not accelerate other games, pool VRAM, provide NVLink, install a driver or change BIOS settings. There is no background service or game injection.

## Optional commands

Use PowerShell in the build output folder. Device indices are zero-based and may change. Verify them before using the example pair.

```powershell
.\OpenSLI.exe --list
.\OpenSLI.exe --single
.\OpenSLI.exe --self-test
.\OpenSLI.exe --primary 0 --secondary 1 --height 1080 --frames 120 --samples 4
```

Automatic selection prioritizes discrete GPUs, then larger local memory heaps. A local heap on integrated graphics may use system RAM. A second discrete GPU normally outranks integrated graphics. Use explicit indices if the order differs. If only a software device is available, the run is labeled diagnostic.

| Option | Effect |
| --- | --- |
| --single | Primary alone |
| --primary N / --secondary N | Pick device indices from --list |
| --height N | 720, 1080, 1440 or 2160 at 16:9 |
| --samples N | 1–16 rays per pixel before reflection bounces |
| --frames N | 12–1000 timed frames per mode |
| --quick | 320 × 180 with one sample and 12 frames |
| --self-test | Two logical devices on one adapter at quick settings. Tests exact agreement across all six calibration splits. |

Exit codes are 0 for completion, 1 for a fatal setup or argument error, 2 for a secondary-path failure or failed final image check, and 3 for an exact self-test calibration mismatch. A slower valid result is still a completed run.

## Troubleshooting

- Missing vulkan-1.dll or no Vulkan device means the Vulkan runtime or graphics driver needs attention. Use the graphics manufacturer's driver installer. Avoid standalone DLL downloads. Check Windows Device Manager for the expected adapters.
- If only one GPU appears, run --list and --self-test. Self-test exercises both paths without predicting a performance gain. No hardware purchase is required for it.
- If the shader is missing, rebuild the scene target and run the executable from the directory containing orbit.spv.
- If a driver fails at high resolution, start with --quick and then lower the sample count. The code requests coherent host-visible memory, a local storage buffer and a compute queue per GPU. A device unable to provide them may fail. Never disconnect an external GPU during a test.

## How it works

1. Two independent Vulkan devices receive the same scene parameters. The program dispatches independent compute workloads before waiting. Each shader traces up to five bounces through a procedural scene.
2. The default adaptive policy measures the compute and transfer costs and adjusts the contiguous pixel cut. For the earlier row partition choose `--strips --transport staged`.
3. The helper returns its region via host memory. Compatible devices can share one allocation. Auto compares verified quarter-frame transfers. The full benchmark also checks 4 KiB and full-frame payloads.
4. Calibration tries six splits. Matched trials alternate the first mode every six frames. RGB checks at ticks 0, 37 and 79 allow up to 0.1% outliers above three levels and at most 0.25 mean absolute error. Identity tags must match exactly.

## Rebuild and test

Requires C++17, CMake 3.20 or later and the Vulkan SDK with glslangValidator. On Windows use a Visual Studio 2022 x64 developer shell with the C++ workload.

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
cd build\bin\Release
.\OpenSLI.exe --list
```

On Linux omit -A x64 and use -DCMAKE_BUILD_TYPE=Release. Both builds use the same shader and C++ implementation. CTest includes a Vulkan self-test and CPU checks for row coverage, percentile math, deliberately damaged images and decision thresholds.

Native Linux tests used Mesa llvmpipe and SwiftShader software Vulkan drivers, including both adapter orders. Hardware, eGPU compatibility and gains remain unverified. The next engineering milestone is a measured run on two physical GPUs with a display presentation path.

## Where to start in the code

- [Device setup and transfers](src/gpu.hpp) handles Vulkan queues, buffers and fences.
- [Benchmark logic](src/bench.hpp) partitions the frame, compares pixels and scores runs.
- [Command line](src/main.cpp) handles adapter selection, calibration and matched trials.
- [Report writer](src/report.hpp) exports the local report, summary and frame data.
- [Tests](src/tests.cpp) cover 50 row layouts and the thresholds for reporting a win.

## Next experiment

Measure two physical GPUs, first on internal PCIe and then with the secondary connected externally. Repeat the same scene at 720p, 1080p and 4K. Keep the raw timings alongside the image checks, including cases where the primary GPU wins.
