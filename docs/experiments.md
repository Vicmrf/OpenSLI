# Orbit split policies and local AI benchmarks

These tests run locally. Build the current branch and run Orbit from its output directory. The comparison tools use Python 3.9+ and its standard library. When invoking them from the repository root supply the executable path with --exe for Orbit. The original preview also bundled these tools next to the executable.

## Before the second GPU arrives

Open PowerShell in the unpacked folder. The code below checks the two hardest cases on one physical adapter by creating a second logical device. This checks assembly and feedback, with no performance verdict. Replace 0 with the RTX 5090 index from the list. A CPU with integrated graphics may also appear in that list.

```powershell
.\OpenSLI.exe --list
.\OpenSLI.exe --primary 0 --single
.\OpenSLI.exe --primary 0 --self-test --gvulkan --audit
.\OpenSLI.exe --primary 0 --self-test --adaptive --audit
```

## When the second adapter is visible

Confirm IDs each time. These examples assume primary 0 and secondary 1. The standalone launcher auto-selects adapters and runs only the default policy. Use explicit IDs for controlled results.

```powershell
.\OpenSLI.exe --list
py tools\compare_orbit.py --primary 0 --secondary 1 --quick
py tools\compare_orbit.py --primary 0 --secondary 1 --height 720 --samples 4 --frames 120
py tools\compare_orbit.py --primary 0 --secondary 1 --height 720 --samples 16 --frames 120
py tools\compare_orbit.py --primary 0 --secondary 1 --height 2160 --samples 16 --frames 120
```

The quick matrix audits each split output. Each regular matrix rotates policy order across three rounds. From a CMake build pass --exe build/bin/Release/OpenSLI.exe and run the script from the source root. Compare against each policy's paired solo trial. Keep the raw runs and reject inconsistent wins. For an isolated check, run OpenSLI.exe directly with one policy flag. Run --audit separately because full readback and fresh reference rendering between timings perturb the next frame. Each run writes results/run-*/report.html and frames.csv. Matrix files are results/comparison-*.csv. Do not unplug a running device.

## What is implemented

| Policy | Geometry and seed | Feedback |
| --- | --- | --- |
| --gvulkan | Vertical columns, 64 of 128 units initially | Inverse GPU rendering cost per unit. Change when either floored allocation differs by more than three units. Remainder goes to the primary. |
| --link-columns | Same columns and starting weights | Same controller with guest download, host copy and primary upload charged to the secondary. |
| --fixed-pixels | One packed raster prefix, fastest valid calibration | Fixed. The trace still logs the proposed update. |
| --adaptive | Same prefix and calibration, default | Inverse time per pixel including copies. Require three consecutive proposals more than two percentage points to the same side. Move at most five points per decision. |
| --strips | Original interleaved row groups | Fixed calibration control, with the preview's stronger validation. |

[Gu et al., USENIX ATC 2024, §§3.3–3.4](https://www.usenix.org/system/files/atc24-gu-yicheng.pdf) and the [research artifact](https://github.com/funnygyc/gVulkan-artifact/tree/cc12643b99b1193c264f9031f5f2b8fb9c47c90d) informed the design. In the multithreadDynamic archive see multiGPUEnv.h lines 69–72, serverEnv.cpp 863–882 and multiGPUEnv.cpp 516–546, 599–608, 1009–1014, 3361–3506 and 5953. The two-device path uses the general reciprocal rule. The special conditional for 100 devices is irrelevant. These are independent implementations of the scheduling ideas. No upstream source or binaries are included.

In paper notation let T be assigned pixels, R render duration and C secondary return duration. Set a = R0/T0, b = (R1+C1)/T1 and N = T0+T1. The new secondary count is round(N*a/(a+b)). At least one pixel, or one unit in the column variants, stays on each device during a split. Invalid timing holds the split. The actual end-to-end result decides whether to keep using a second card. There is no automatic mid-run switch to solo.

Columns use integer boundaries and account for every column. Guest output is packed, then copied to the right side with one region per row. Raster mode assigns [0, cut) to the guest and [cut, N) to the primary, using one return region. Each shader reconstructs full-frame coordinates with push constants. A contiguous region can contain easier sky or expensive reflections. Pixel count alone is a poor proxy when cost varies spatially.

Our shader uses Vulkan compute. The research uses hardware ray pipelines, shader rewriting, virtual handles and a remote server. This experiment does not intercept applications, run the upstream stack, recreate the cloud pipeline or trace through dedicated RT pipeline extensions. Only one frame is in flight.

## Reading the trace

The CSV records the actual cut used, the proposed target, next cut and payload. Each GPU reports relative intervals from its own timestamp query pool, with counter wrap and timestamp period applied separately. The download interval includes synchronization. Host memcpy and the complete upload wait use steady-clock milliseconds. The primary upload begins after both paths are ready, so the simple additive return-cost estimate can over-penalize it. Never add the timing columns to derive frame latency. Use split_ms, which includes command recording, submissions, waits, assembly, timestamp retrieval and the decision. The reports exclude validation snapshots. Queues without timestamp support can use --strips. The strips policy leaves unavailable timing fields empty.

At ticks 0, 37 and 79 the program clears both outputs, renders the same scene on both paths and compares RGB. Pixel policies also check nonstandard boundaries. Alpha is a diagnostic byte for this opaque scene. Solo uses 255, poison uses 0 and the split encodes device identity plus tick modulo 127. Every inspected tag must match. The tag can repeat and does not detect every valid-tag RGB error. Standard runs inspect the last split in each six-frame block. Audit inspects every measured split and compares RGB to a fresh solo image. Audit and self-test runs cannot claim a win. BMPs are saved opaque.

## Optional local GGUF experiment

Use a current CUDA build of [llama-bench](https://github.com/ggml-org/llama.cpp/blob/master/tools/llama-bench/README.md), a compatible local GGUF and its own CUDA device order. The executable and weights are external dependencies. This tool invokes the backend, which owns the actual AI kernels. No model, prompts or telemetry are uploaded by these scripts.

```powershell
.\llama-bench.exe --list-devices
py tools\ai_bench.py --model D:\Models\model.gguf --plan
py tools\ai_bench.py --bench .\llama-bench.exe --model D:\Models\model.gguf --primary CUDA0 --secondary CUDA1 --depth 0
py tools\ai_bench.py --bench .\llama-bench.exe --model D:\Models\model.gguf --primary CUDA0 --secondary CUDA1 --depth 4096 --ratio 2/1 --ratio 3/1
```

Change the paths, device names and depth to match your model. Each case requests full GPU offload, Flash Attention, F16 KV, a 512-token prompt test and a separate 128-token generation test with five repetitions. A depth of 4096 adds 4096 prefilled tokens before the test. Stay within the model's supported context. The split syntax used by llama-bench is slash-separated. The runner compares single, layer and experimental tensor modes, with automatic and requested weights. 2/1 is only a starting hypothesis. Check backend support for the model and inspect device memory use, logs and JSONL for CPU fallback. The requested device list does not prove balanced work. A failed solo test leaves speed ratios blank. A missing tensor option is skipped. Individual failures are logged and the script returns 2 after completing the remaining cases. If --list-devices fails, check that the installed binary supports CUDA.

The summary reports prompt and generation tokens per second separately. Repeat the whole experiment in a cool, idle system. No generated-output quality check, server concurrency test or per-token tail latency is included. Confirm quality and actual context memory using the target application before choosing a configuration. Logs contain local paths and hardware information. Review before sharing.
