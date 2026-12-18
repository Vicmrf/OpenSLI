# Progress

Branch: `develop/presentation-runtime`. Do not merge to `main` or tag v1.0 from this file.

## Current work

Follow [the roadmap](ROADMAP.md). Stock NVIDIA stays the default backend. The link runs below are one RTX 5090. They are not a second-GPU, peer, or USB4 result. Loopback workers seal with AES-GCM. The nonce file is locked across writers, and the replay high-water mark is stored before a request is accepted. Non-loopback stays disabled. Helper post, a second display, and peer DMA still require physical validation.

## Starlight lighting experiment (exp/starlight-lighting only)

Date: 18 December 2026. Isolated worktree from `f1f47c2`; this experiment is not merged to `develop/presentation-runtime`. All evidence below is CPU simulation / Windows CPU tests with synthetic inputs. No game was run, no DLL was loaded, and no GPU, D3D12, second-adapter, USB4, or peer measurement was taken. Only one RTX 5090 is present.

The kit experiment (`experimental/starlight/`, kit SHA-256 verified) is built only with `-DOPENSLI_STARLIGHT_EXPERIMENT=ON`. Direct MSVC C++17 runs: the supplied replay passed 67 CPU checks, the extended replay passed 42 checks (delayed and out-of-order completions, stale material/light revisions, reset before retirement, clock rollback, bounded queue pressure), the matched CPU reference scene passed 256 checks with identical deterministic rays on both paths, and the mock transport plus per-job records passed 22 checks. The supplied Python reader passed its 3 test groups. Release CTest with the flag OFF passed 24/24 in 81.42 seconds (the unchanged default set); with the flag ON it passed 29/29 in 85.27 seconds (24 default plus 5 starlight). Per-job summaries are bookkeeping only and were not fed to `Scheduler::observe`. Admission and physical resource retirement stay separate, and the single-owner replay is not a thread-safe broker. Phase 6 (game bridge) is deferred.

## Probe re-arm, fitting residency, and ladder identity rejection

Date: 18 December 2026. Release CTest passed 24/24 in 78.65 seconds after a clean Release build in `build-cursor`. These are CPU regression tests; no new GPU, second-adapter, USB4, or peer measurement was taken, and no driver, BIOS, firmware, or security setting was changed.

A completed 20-probe recovery window no longer ends recovery for the epoch. After it finishes, 32 estimate rejections of cooldown plus a fresh 8-rejection streak must elapse before another 20-sample window can open, so probes do not flood. Transfer and present costs stay preserved, and the 5% gate, 20-sample rule, and 1 ms margin are unchanged. A CPU moving-scene loop at the 120 Hz deadline, trained at 1 ms transfer, 9 ms processing, and 1 ms present, stayed at 9 ms for the first 90 frames and then dropped to 1 ms; over 240 frames it collected more than one window of probes, replaced only processing, held transfer and present p95 at 1 ms, moved the estimate from 12 ms to 4 ms, and admitted frames again. The existing continuously-slow 60-frame loop still recorded exactly 20 probes, stayed rejected, and kept its 12 ms estimate, and the existing fast-recovery loops still pass. An invalid (non-finite or negative) asynchronous probe sample no longer consumes its queued request; the same request later collected a valid sample.

Model residency staleness now follows current resident bytes when an unused reservation is released without an over-budget rejection, or through `release_resident`. Two 5-unit jobs admitted at a capacity of 10 and shrunk to 5 still are both rejected without a callback; separately, cancelling the first admitted job after the same shrink released its reservation to 5 bytes and the already-admitted second job then completed with its callback run once.

The staged-ladder gate now rejects, with no measurement call, a malformed identity anywhere in the list, any duplicate canonical PCI address or UUID under a different spelling, and any list with more than one 5090 or more than one 5080 record. Counting-fake tests covered reversed and forward enumeration, and forward gate indices still map to positions 0 and 1 of the input vector. On this machine only one RTX 5090 is present, so the ladder was not run as a dual measurement.

## Fresh probes, stale residency, and identity gates

Date: 17 December 2026, GPU log `results/gpu-checks-2026-12-17-probes.txt`. One RTX 5090 at `0000:01:00.0`. No firmware, driver, BIOS, or security setting was changed. Earlier tables stay as recorded.

A recovery probe is a new processing measurement taken after native presentation returns. It is not the processing percentile already stored by the scheduler. Transfer and present costs stay in the estimate. One epoch keeps a single 20-sample window, and a request from the previous epoch is dropped when the epoch changes. The moving-scene budget loop was run on the CPU for 60 frames at the 120 Hz deadline. Training used 1 ms transfer, 9 ms processing, and 1 ms present, so the estimate started at 12 ms. When the fresh processing sample fell to 1 ms, 20 probes replaced that path, the estimate became 4 ms, transfer p95 stayed 1 ms, and present p95 stayed 1 ms. The run admitted 33 frames and rejected 27. The same loop with processing held at 9 ms recorded exactly 20 probes, left the estimate at 12 ms, and admitted nothing. Both runs are CPU simulations. On this GPU both deadline budgets still admitted every frame, so the probe window never opened and `recovery_probes` stayed 0. The 60 Hz estimate was 3.2718 ms. The 120 Hz estimate was 3.2037 ms and the final estimate was 3.3149 ms. This is a new sample.

Model capacity is checked again before a callback. Two 5-unit jobs admitted at a capacity of 10 were both rejected, without a callback, after the capacity became 5. Each rejection returned its reservation, and a later 5-unit job was admitted.

The staged ladder is called only when both adapters have a canonical PCI address and a non-zero UUID, and those identities differ in both fields. Reversed 5080-then-5090 enumeration still selects the pair. A malformed PCI address, a zero UUID, a duplicate UUID, and a duplicate PCI address produce no measurement call. On this machine the collector printed `single_gpu yes`, `measurement_ran no`, and `dual_verified no`. The same-adapter ladder still ran separately. The 5080, the AOOSTAR AG03, peer DMA, USB4, and OCuLink remain unmeasured.

## Asynchronous probes, surviving admissions, and measured commissioning

Date: 17 December 2026, GPU log `results/gpu-checks-2026-12-17-async.txt`. One RTX 5090 at `0000:01:00.0`. No firmware, driver, BIOS, or security setting was changed. The tables in the sections below stay as recorded.

A recovery request only queues a sample. The measurement is collected after the presentation timestamp is already recorded, using the processing p95 the scene already trained. It does not sharpen or present again. On this run both deadline budgets admitted every frame, so the probe window never opened and `recovery_probes` stayed 0. The 60 Hz estimate was 3.176 ms and the final estimate was 3.3626 ms. The 120 Hz estimate was 2.8673 ms and the final estimate was 2.9723 ms. This is a new sample. It does not replace the 22:21 estimates.

A simulated workload trained on 40 ms of processing, then ran 300 frames at 1 ms of processing against a 10 ms deadline. Queueing a probe left the estimate at 44 ms. Collecting the probes replaced only the processing window. The run admitted 273 frames, recorded 20 probes, and the estimate became 5 ms. Transfer p95 stayed 2 ms and present p95 stayed 1 ms. That run is a CPU simulation, not the GPU scene above.

Admission checks the eight-slot cap before it removes the queued task. The ninth task stayed queued and ran after one admitted task finished. Cancelling or preempting an admitted task before its callback releases the unused model-byte reservation, and the next job of the same size was admitted.

`commission_measured` is separate from the caller-flag physical checklist. One adapter stays single-GPU even when a fabricated link record is attached, and the dual measurement is not run. Two distinct 5090 and 5080 records stay unverified until a staged copy between those PCI addresses is supplied. A same-adapter copy and a peer copy do not verify the pair. On this machine the collector printed `single_gpu yes`, `measurement_ran no`, and `dual_verified no`. The existing same-adapter ladder still ran and is not that mode. The 5080, the AOOSTAR AG03, peer DMA, USB4, and OCuLink remain unmeasured.

## Recovery off the present path, NV12, and dirty tiles

Date: 17 December 2026, GPU log `results/gpu-checks-2026-12-17-dirty.txt` at about 22:21. One RTX 5090 at `0000:01:00.0`. No firmware, driver, BIOS, or security setting was changed. The tables in the sections below stay as recorded.

Recalibration probes are not part of native presentation. `admit()` only pauses a probe window. `observe_probe` records a processing sample after presentation has already returned, and a full window of 20 rebuilds the full-cycle estimate from the measured transfer and composition paths plus that processing sample. A pause keeps the samples already taken, so a later rejection streak can finish the same window. A CPU run of 300 frames rejected until the 20th probe, then admitted 273 frames. The estimate became 5 ms while transfer p95 stayed 2 ms and present p95 stayed 1 ms. The 5% gate, the 20-sample rule, and the 1 ms margin were not changed. On this GPU run both deadline budgets admitted work (60 Hz estimate 2.9385 ms, 120 Hz estimate 2.9048 ms) and `recovery_probes` stayed 0, because the present loop does not execute a probe.

NV12 now uses one BT.601 full-range matrix for the forward conversion and the reconstruction. Chroma is the average of each 2×2 source block, not a difference against already-quantized luma. CPU checks keep black, white, and gray exact and keep solid red, green, and blue within 2 MSE and above 40 dB. The 1280×720 gradient in this run is a new sample, not a replacement of the 20:45 table:

| Packing | Packed bytes | Conversion (ms) | Transfer p50 (ms) | Total (ms) | RGB MSE | PSNR (dB) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| RGBA8 | 3686400 | 0 | 1.48755 | 1.48755 | 0 | infinite |
| RGB10A2 | 3686400 | 1.7402 | 1.5001 | 3.2403 | 0 | infinite |
| NV12 | 1382400 | 4.5986 | 0.7608 | 5.3594 | 26.3855 | 33.9172 |
| Half RGBA8 | 921600 | 1.2975 | 0.61415 | 1.91165 | 32.1667 | 33.0567 |
| Dirty RGBA8, 8×8 | 256 | 0.0002 | 0.30265 | 0.30285 | 0 | infinite |

Half resolution was slower than RGBA8 in the 20:45 sample as well: 2.7989 ms versus 2.70295 ms. The earlier note that said half resolution reduced total time was wrong. This later sample is also slower (1.91165 ms versus 1.48755 ms). RGB10A2 is still not an HDR mode. NV12 moved fewer bytes and cost more once conversion was included.

Dirty-region transport detects changed tiles, merges adjacent runs, and keeps a destination image. A resize, a camera cut, or a dropped frame invalidates that image and the next publish sends the whole frame. A region that is not cheaper than the full frame also falls back. The 128×128 study changed one 8×8 corner. Host memcpy is `transfer_ms`. `device_transfer_ms` is the same-adapter staged copy of that packed size, 4 samples. It is not a second GPU.

| Tile | Packed bytes | Rects | Detect (ms) | Pack (ms) | Host transfer (ms) | Reconstruct (ms) | Validate (ms) | Device transfer p50 (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 8 | 272 | 1 | 0.0044 | 0.0022 | 0.0001 | 0 | 0.0009 | 0.273 |
| 16 | 1040 | 1 | 0.0042 | 0.0033 | 0.0002 | 0.0001 | 0.0009 | 0.2731 |
| 32 | 4112 | 1 | 0.0034 | 0.0036 | 0.0004 | 0.0001 | 0.001 | 0.31385 |
| 64 | 16400 | 1 | 0.0026 | 0.0052 | 0.0008 | 0.0002 | 0.001 | 0.29165 |

The full frame is 65536 bytes. Every tile stayed under that and reconstructed exactly. Device time did not fall in tile order across four samples. CPU tests also merge two adjacent 8×8 tiles into one 16×8 rectangle, keep a second corner update on the same history, and force a full frame after resize, a cut, and a dropped frame.

Engine replay now rejects an id at or below the newest attempt even after the 32-entry record drops it, and it rejects the same id with a different deadline. A CPU test submitted 10,000 frames, rejected a stale id and a changed deadline without a second fallback, and accepted id 0 again after an epoch change. Service admission stores the estimate and byte count from `next()`. A task with a different cost does not run. `begin_frame` drops outstanding admissions. The stored list stops at 8.

PCI addresses and UUIDs are canonicalized before comparison. `0000:1:00.0` matches `0000:01:00.0`. Dashes and letter case do not make a second UUID. A zero UUID and a device above 31 stay rejected.

The physical commissioning suite has seven gates: the 5090/5080 pair, the AOOSTAR AG03, route, USB4, OCuLink, peer DMA, and secondary presentation. On this machine `physical_ready` is no. The dock was not detected. Peer DMA stays closed. Caller flags can open the conjunction in a CPU test; that is not a hardware reading.

Under a light load, `nvidia-smi -q` and `--query-gpu` read generation 5 and width 2 at `2026/12/17 22:21:38.742` and `22:21:39.058`, both at 29% utilization. The width is still 2 of 16. This sample is not the 94% load reading and does not replace it.

## Admission, recovery probes, and the bandwidth study

Date: 17 December 2026, GPU log `results/gpu-checks-2026-12-17-recovery.txt` at about 20:45. One RTX 5090 at `0000:01:00.0`. No firmware, driver, BIOS, or security setting was changed. The tables in the next section stay as recorded. This run is a later sample of the same instruments.

A service callback runs only after `next()` has admitted that task. Cancellation, a queued presentation, and the byte, time, and model budgets are checked before the callback. A zero budget admits nothing, and `execute` of an unadmitted id invokes the callback zero times. A budget reset to zero after admission stops before the first callback. These checks are CPU tests. One `cmd.exe /c echo` still ran only after admission.

An engine submission of a frame that was already attempted, already completed, or belongs to an older epoch does not execute and does not fall back. A remote failure executes once. A later submission of that same frame is a duplicate. CPU tests cover each of those states.

Commissioning rejects a PCI address that is not `domain:bus:device.function` with a device of 0–31 and a function of 0–7, and it rejects an all-zero or non-32-hex UUID, before it pairs adapters. A CPU fixture that lists the 5080 before the 5090 is still ready. A missing 5080 stays pending and is not a rejection. The live check still saw one NVIDIA adapter and stayed pending. The AOOSTAR AG03 was not detected.

After eight consecutive estimate rejections, the scheduler may collect up to twenty non-presenting probes. Twenty accepted probes replace the timing window. The rank-95 statistic, the 1 ms margin, the 20-sample rule, and the 5% advantage gate are unchanged. A partial window does not replace the estimate. In this GPU run the 60 Hz deadline admitted work: the training estimate was 12.4451 ms against a 16.6667 ms budget, 16 frames were processed on time, 4 were present-guard fallbacks, and recovery probes stayed 0. The 120 Hz deadline rejected all 20 on the estimate (18.1466 ms against 8.33333 ms). The eighth rejection opened probes, 13 non-presenting probes were recorded, and the window was not replaced, so the final estimate stayed 18.1466 ms. Identity and order still passed. This is not a speedup.

The bandwidth study is experimental and same-adapter. It packs a 1280×720 gradient on the CPU, then times that packed byte count with the existing staged-copy instrument for 8 samples. Quality is the CPU reconstruction against the source RGB. RGB10A2 is still four bytes per pixel and is not an HDR mode. The copy is the transport pattern of that size, not the packed image.

| Packing | Packed bytes | Conversion (ms) | Transfer p50 (ms) | Total (ms) | RGB MSE | Exact |
| --- | --- | --- | --- | --- | --- | --- |
| RGBA8 | 3686400 | 0 | 2.70295 | 2.70295 | 0 | yes |
| RGB10A2 | 3686400 | 1.9887 | 5.45155 | 7.44025 | 0 | yes |
| NV12 | 1382400 | 5.0016 | 2.56615 | 7.56775 | 16842.1 | no |
| Half RGBA8 | 921600 | 1.6118 | 1.1871 | 2.7989 | 32.1667 | no |
| Dirty RGBA8, 8×8 | 256 | 0.0003 | 0.54885 | 0.54915 | 0 | yes |

On this sample, NV12 and RGB10A2 moved fewer or the same bytes and still cost more once conversion was included. The half-resolution row took 2.7989 ms against 2.70295 ms for RGBA8, so it was slower, and it did not reconstruct exactly. The dirty-region row reduced bytes and total time and reconstructed exactly. None of these rows is a dual-GPU or USB4 measurement.

A compact simulation of four jobs cancelled after two. Two completed, two were cancelled, and two secondary presents were counted. The result stayed simulated, including the case where a second adapter record is marked attached. No second GPU presented a frame.

Under orbit load, `nvidia-smi -q` and `--query-gpu` read generation 5 and width 2 at `2026/12/17 20:45:56.324` (94% utilization) and `2026/12/17 20:45:56.672` (92%). The GPU endpoint Windows property agreed: speed code 5, width 2, maximum width 16. Five ancestors were walked and none reported a link width, so upstream hops stayed 0. The parent is vendor 1022, device 14DB. This is detected, not a USB4 attribution.

Eight timestamp trials in the same run overlapped 0% on both source and destination after 3584 ns of calibration uncertainty. Concurrent wall time was 7.4555 ms and serial wall time was 7.1773 ms. The wall times do not show overlap. Peer DMA was not used. The phase percentiles in this log differ from the saved 20:08 table and are a separate sample. They do not replace it.

## Bound attempts, frame phases, and the ancestor walk

Date: 17 December 2026. `GpuTests` passed and wrote `results/gpu-checks-2026-12-17.txt`. No firmware, driver, BIOS, or security setting was changed. This is one RTX 5090 at `0000:01:00.0`. Power and input-to-photon are not instrumented.

An engine attempt stores the frame id, epoch, and deadline from admission. Completion of a different frame returns before either attempt or the queue changes. A late finish of the bound frame removes that pass, sets fallback once, and does not mark it completed. A second completion, a later attempt of the same frame, a cancelled pass, and a completion that is not the queue head do not fall back again. Failed-pass history keeps the newest 32 frames. These are CPU tests.

`ServiceQueue::execute` checks queue-wide cancellation before the first chunk. A per-job flag or a queued presentation still stops the job before the chunk is counted. A later chunk that would exceed the byte, time, or model budget stops without being a success. One `cmd.exe /c echo` ran inside an admitted job. A queue that was already cancelled did not start that command. llama.cpp stays unconfigured, and ComfyUI workflow submission stays disabled.

The moving-scene fallback is the existing deadline rule. Training records 20 full cycles, then `estimate()` is that p95 plus the 1 ms margin. In this run the 60 Hz estimate was 18.1399 ms against a 16.6667 ms budget, and the 120 Hz estimate was 19.7182 ms against an 8.33333 ms budget. The transfer component of the training sample is 0 because the observation passes transfer as 0; the estimate matches the primary-cycle p95 plus the margin (17.1399 + 1 and 18.7182 + 1). Every processed frame was `rejected_estimate`. None were admitted, so the budget loop did not add samples and the final estimate stayed equal to the training estimate. Capacity, content, and present-p95 rejects were 0. The 5% gate, the 20-sample rule, the margin, and `admit()` were not changed. An earlier run that processed 20 frames on time is a separate measurement. Identity and order still passed. This is not a speedup.

The 65536-byte table in the section below is unchanged. A later 100-sample run of that same instrument, and a new 100-sample instrument whose device matches the frame, are below. Pattern fill and tail clear stay outside the clocks. Same adapter, peer off, hardware-tested. The 4K row is an RGBA8 byte count, not an HDR mode.

| Study | Phase | p50 (ms) | p95 (ms) | p99 (ms) |
| --- | --- | --- | --- | --- |
| 65536 bytes | Source readback | 0.7907 | 1.43235 | 2.04432 |
| 65536 bytes | Host copy | 0.0024 | 0.004115 | 0.005379 |
| 65536 bytes | Destination upload | 0.88 | 1.78806 | 1.9893 |
| 65536 bytes | Transfer sum | 1.79725 | 2.49663 | 3.00274 |
| 65536 bytes | Validation | 0.72295 | 1.64233 | 2.40928 |
| 720p, 3686400 bytes | Source readback | 1.6859 | 2.69402 | 3.03576 |
| 720p, 3686400 bytes | Host copy | 0.1615 | 0.212035 | 0.258654 |
| 720p, 3686400 bytes | Destination upload | 1.9284 | 3.00583 | 4.327 |
| 720p, 3686400 bytes | Transfer sum | 3.5009 | 5.32292 | 10.3459 |
| 720p, 3686400 bytes | Validation | 2.09685 | 3.39505 | 5.60047 |
| 1080p, 8294400 bytes | Source readback | 2.8301 | 5.57985 | 6.16784 |
| 1080p, 8294400 bytes | Host copy | 0.4063 | 0.510625 | 0.725479 |
| 1080p, 8294400 bytes | Destination upload | 2.78525 | 4.84412 | 10.8856 |
| 1080p, 8294400 bytes | Transfer sum | 6.2527 | 9.66899 | 14.5049 |
| 1080p, 8294400 bytes | Validation | 3.74585 | 5.67451 | 6.39484 |
| 1440p, 14745600 bytes | Source readback | 5.32495 | 7.80262 | 8.7382 |
| 1440p, 14745600 bytes | Host copy | 0.667 | 0.7901 | 0.867788 |
| 1440p, 14745600 bytes | Destination upload | 4.74675 | 6.68715 | 7.72307 |
| 1440p, 14745600 bytes | Transfer sum | 10.9441 | 13.2668 | 22.3025 |
| 1440p, 14745600 bytes | Validation | 6.03205 | 8.41147 | 9.91175 |
| 4K RGBA8, 33177600 bytes | Source readback | 10.8739 | 13.5257 | 15.1582 |
| 4K RGBA8, 33177600 bytes | Host copy | 1.49425 | 1.90175 | 1.99863 |
| 4K RGBA8, 33177600 bytes | Destination upload | 10.8611 | 14.2039 | 15.542 |
| 4K RGBA8, 33177600 bytes | Transfer sum | 23.4087 | 27.9125 | 29.5198 |
| 4K RGBA8, 33177600 bytes | Validation | 12.9368 | 15.2258 | 20.3242 |

Eight trials compared source-readback intervals and destination-upload intervals. Both raw overlap medians and p95s were 0%, and the serialized run was 0%. Combined calibration uncertainty was 3616 ns. No trial's intersection exceeded that band, so none were counted as overlap. Concurrent wall time was 5.9214 ms and serial wall time was 9.2557 ms. The shorter wall time is not overlapping GPU work. Peer DMA was not used. One calibrated pair in the same run was device delta 3264 ns, host delta 3200 ns, max deviation 1600 ns, period 1 ns. That is not input-to-photon.

Under orbit load, `nvidia-smi -q` and `--query-gpu` read generation 5 and width 2 at `2026/12/17 20:08:50.125` (94% utilization) and `2026/12/17 20:08:50.465` (96%). The GPU endpoint Windows property agreed: vendor 10DE, device 2B85, speed code 5, width 2, maximum width 16. The walk visited five ancestors. The parent is vendor 1022, device 14DB, and it did not expose the link property. The later nodes were ACPI PNP0A08, ACPI_HAL PNP0C08, ROOT\ACPI_HAL, and HTREE\ROOT. No ancestor reported a width, so upstream hops stayed 0. This is detected, not a USB4 attribution, and not a peer result.

The dual-adapter commissioning check saw one NVIDIA adapter and stayed pending. The AOOSTAR AG03 was not detected. Distinct 5090 and 5080 records are allowed to be measured by a CPU test; same-PCI records are rejected. Neither case is a hardware measurement.

## Phase clocks, overlap, and the upstream bridge

Date: 17 December 2026. `GpuTests` passed. No firmware, driver, or security setting was changed. This is one RTX 5090 at `0000:01:00.0`.

The staged copy now times five intervals and leaves pattern fill and tail clearing outside all of them. One hundred samples of a 65536-byte same-adapter copy, after two warmups:

| Phase | p50 (ms) | p95 (ms) | p99 (ms) |
| --- | --- | --- | --- |
| Source readback | 0.8354 | 1.76799 | 2.31476 |
| Host copy | 0.0024 | 0.004405 | 0.005127 |
| Destination upload | 0.86295 | 1.36084 | 1.89661 |
| Transfer sum | 1.57555 | 2.64317 | 3.38549 |
| Validation readback | 0.80175 | 1.53508 | 4.17139 |

Each sample's transfer equals the sum of the first three phases. This is a different instrument from the fill-included table and from the later fill-excluded table below. The 26-row ladder still runs at three samples, and its transfer time now includes the source readback, so those rows are not comparable to either earlier table.

Two staged copies were submitted together on this adapter and compared with the same two copies run one after the other. Destination-upload timestamp intervals overlapped 0%. The serialized run also overlapped 0%. Concurrent wall time was 3.7833 ms and serial wall time was 8.0994 ms. The shorter wall time is not an overlapping GPU interval. Peer DMA was not used.

During an orbit load, `nvidia-smi -q` and `--query-gpu` read generation 5 and width 2 at idle, under load, and after load. The load rows were `2026/12/17 19:23:20.119` at 94% utilization and `2026/12/17 19:23:20.450` at 93%. The GPU endpoint's Windows PCI property agreed: speed code 5, width 2, maximum width 16. The immediate parent and the next bridges did not expose that property, so no upstream width was invented. This is not a USB4 attribution.

A failed in-flight pass that is not the queue head releases its hazard, falls back once, and does not present ahead of the earlier pass. Admission and completion are separate. The async graph rejects a node that arrives already completed or cancelled. An admitted inference job stops when its cancel flag is set or when a presentation task is queued; the stopped job is not a success. Those checks are CPU tests.

The moving-scene run in this same `GpuTests` process kept identity and order at both deadlines and predicted fallback for all 20 processed frames. That is a deadline result on one adapter, not a speedup, and it does not replace the earlier run that processed frames on time.

## Link identity and split timing

Date: 17 December 2026. Release CTest passed 24/24 in 68.49 seconds. `--link` exited 0. No firmware or security setting was changed.

The stock query and Vulkan agreed on one GPU, the RTX 5090 at `0000:01:00.0`. The Windows device node for that bus matched as well. The first NVIDIA device was not assumed. Driver 617.42. BAR1 aperture 34359738368 bytes, detected. The Resizable BAR feature bit was not reported.

PCIe generation was 5 of 5 at idle, during a sustained compute load, and one second after that load. Width was 2 of 16 in all three readings. The GPU's parents reach the internal PCI root and do not include the machine's USB4 controller. The width did not rise while the GPU was busy, so this sample is not an idle downtrain and it is not a USB4 attribution.

Staged copies on that same adapter, three samples, pattern checked. `transfer_ms` stops when the payload is in device memory. `end_ms` includes the full-buffer validation readback. These are not peer times.

| Bytes | A to B transfer / end (ms) | B to A transfer / end (ms) |
| --- | --- | --- |
| 4096 | 0.631 / 58.3586 | 0.6149 / 58.7956 |
| 268435456 | 98.9894 / 158.174 | 99.2016 / 155.72 |
| 33177600 (3840x2160 RGBA8) | 12.1857 / 68.7663 | 12.683 / 69.7965 |

Moving-scene deadlines of 1000/60 ms and 1000/120 ms both presented 20 native and 20 processed frames in order. Rejected processed images present the native frame and are not counted as processed successes. The 120 Hz static budget trial admitted sharpen and then fell back for all 30 frames; that is a deadline result on one adapter, not a speedup.

## Link cross-check and transfer timing

Date: 17 December 2026. No firmware, driver, or security setting was changed. `GpuTests` passed after the second `nvidia-smi` reader was fixed to drain the pipe when the process exits.

A quiet `nvidia-smi --query-gpu` row at `2026/12/17 18:27:19.605` read utilization 9%, generation 1 of 5, and width 2 of 16. That sample was not taken under the sustained load.

During an orbit load on `0000:01:00.0`, `nvidia-smi -q` read generation 5 and width 2 at idle, under the load, and one second after it. Two `--query-gpu` rows agreed: `2026/12/17 18:33:01.045` and `2026/12/17 18:33:01.376`, utilization 27%, generation 5, width 2. Width stayed at 2 of 16 while the GPU reported 27% utilization. Generation can sit at 1 when the card is quiet and at 5 while it is busy. This is a detected stock-driver reading, not a USB4 attribution.

`VK_KHR_calibrated_timestamps` is supported. One back-to-back pair used a 1 ns device period, a device delta of 3232 ns, a host delta of 3200 ns, and a maximum deviation of 1536 ns. That is not input-to-photon.

Two staged copies ran at the same time on this adapter. Wall time was 1.5879 ms. The forward transfer was 0.2076 ms and the reverse transfer was 0.2162 ms. Integrity passed. Peer was not used.

`transfer_ms` no longer includes pattern fill or unused-buffer clearing. On this instrument, 4 KiB medians were 0.0877 ms and 0.1197 ms, 256 MiB medians were 54.6888 ms and 54.4688 ms, and 4K RGBA8 medians were 6.4439 ms and 6.4665 ms. The table above included the fill, so the two sets are not the same measurement. End-to-end time still validates the full buffer.

## Simulated multi-GPU policy

`src/runtime/orchestration.hpp` orders work by class and deadline. Remote execution scale applies only to GPU time. Transfer, queue, sync, compositing, and margin stay unscaled. A negative cost or a bad timestamp is rejected. The async graph refuses a blocked completion, a cycle, a missing dependency, and an invalid queue. Adapter memory stays separate. Profiles go stale when the driver or resolution changes. Topologies that need the RTX 5080 stay pending. The tests are CPU-only and are not hardware measurements. See [israel-multi-gpu-research.md](docs/israel-multi-gpu-research.md).

## Stock driver discovery

Date: 17 December 2026. `build-cursor` Release. CTest passed 20/20 in 21.78 seconds. `GpuTests` read the installed NVIDIA driver and the Windows device tree. No driver, firmware, or security setting was changed. No experimental driver was loaded.

| Field | Value | Evidence |
| --- | --- | --- |
| GPU | NVIDIA GeForce RTX 5090 | detected |
| PCI | 00000000:01:00.0 | detected |
| Driver | 617.42 | detected |
| PCIe generation current / max | 5 / 5 | detected |
| PCIe width current / max | 2 / 16 | detected |
| BAR1 aperture | 34359738368 bytes | detected |
| Resizable BAR feature bit | not reported | unknown |
| USB4 controller on the machine | present | detected |
| GPU behind USB4 or Thunderbolt | no | detected |
| GPU route | internal PCI root | detected |
| Link below its maximum | yes | detected |
| Degraded since the first sample | no | one sample is not a degradation event |

The width of 2 is the current reading. NVIDIA can reduce width while the GPU is idle. This run did not see the width fall after a higher baseline, so it is not recorded as link degradation. The parent chain reached the PCI root and did not pass through the USB4 router.

The staged ladder used two logical devices on that one adapter. Each sample's time includes the copy and a readback of the whole 256 MiB buffer, so the small sizes are not transfer-rate measurements. Pattern checks passed. Peer was not used. Three samples after two warmups:

| Bytes | A to B median / p95 / p99 (ms) | B to A median / p95 / p99 (ms) |
| --- | --- | --- |
| 4096 | 44.5075 / 44.9368 / 44.975 | 44.0084 / 44.7853 / 44.8543 |
| 16384 | 43.9675 / 44.2206 / 44.2431 | 44.1731 / 44.2824 / 44.2921 |
| 65536 | 43.387 / 44.0775 / 44.1389 | 44.0965 / 44.8433 / 44.9097 |
| 262144 | 43.7662 / 44.7128 / 44.797 | 44.4819 / 44.5281 / 44.5322 |
| 1048576 | 44.3548 / 44.4219 / 44.4279 | 43.7904 / 44.3758 / 44.4279 |
| 4194304 | 45.0361 / 45.6166 / 45.6682 | 46.7792 / 47.1295 / 47.1606 |
| 16777216 | 49.4289 / 49.5704 / 49.583 | 49.9693 / 50.0816 / 50.0916 |
| 67108864 | 68.8749 / 69.153 / 69.1777 | 68.6673 / 68.7984 / 68.8101 |
| 268435456 | 141.477 / 141.689 / 141.708 | 141.482 / 141.988 / 142.033 |

These rows are hardware-tested same-adapter staged copies. They are not peer, USB4, or input-to-photon results.

## nvdriver research

Date: 17 December 2026. No driver, firmware, Secure Boot, or Windows security setting was changed. The study and the CPU regressions are in [docs/nvdriver-research.md](docs/nvdriver-research.md). PCIe generation and width, the BAR1 aperture, USB4 or Thunderbolt health, and bidirectional copies from 4 KiB to 256 MiB were not measured. Peer DMA stays disabled.

## Processed output and both deadlines

Date: 17 December 2026. `build-cursor` Release, one RTX 5090, mailbox, srgb8. CTest passed 20/20 in 14.06 seconds. `opensli-runtime --pace --hz 60` and `--hz 120` each exited 0. A CPU simulation of 20 frozen outputs records 19 duplicates and fails order at both deadlines. Distinct outputs pass. These times are not a speedup and not input-to-photon. Helper post was not run. Peer copy was not attempted.

Moving scene, identity taken from the collected shader output. Both runs reported identity 20/20, chronological 40, order intact, output intact, and 4 mixed fallback checks.

| Budget | Native total median / p95 / p99 (ms) | Primary total median / p95 / p99 (ms) | On time |
| --- | --- | --- | --- |
| 16.6667 ms | 0.165850 / 0.341600 / 0.367900 | 0.520400 / 0.839400 / 0.921100 | 20 |
| 8.33333 ms | 0.202550 / 0.337700 / 0.564700 | 0.553200 / 0.853700 / 1.031200 | 20 |

Static 30-frame totals from the same two processes: at 16.6667 ms, native 0.131300/0.331000/0.358600 and primary 0.459700/0.740500/0.953000. At 8.33333 ms, native 0.191900/0.406700/0.578200 and primary 0.499450/0.728700/0.786500. Processed on time was 30 in both static trials.

`PassList::admit` rejects a remote p95 of 100 ms against a local p95 of 102 ms. It admits 106 ms local, which is at least 5% above that remote sample. An all-zero depth plane fails `check_planes`. The worker binds 127.0.0.1, refuses `--lan`, seals loopback messages with AES-GCM, and rejects a repeated seal nonce. The next counter is stored before it is used. Non-loopback stays off.

## Marker identity

The previous moving-scene counters advanced with the loop index. A repeated or swapped buffer could still increment them. Identity now reads the marker pixel. A missing marker, a second marker, a marker in the wrong pixel, a repeated index, or a skipped index fails the CPU check and does not increase the identity count.

Date: 17 December 2026. `build-cursor` Release on the same RTX 5090. CTest passed 20/20 in 22.86 seconds. `opensli-runtime --pace` exited 0. Both moving scenes reported identity 20/20, chronological 40, and order intact. Resize recovery still presented 4 frames on 2 swapchains, with the repeated id bypassed and history cleared. This run's moving-scene totals, recovered from the marker, were:

| Budget | Native total median / p95 / p99 (ms) | Primary total median / p95 / p99 (ms) | On time |
| --- | --- | --- | --- |
| 16.6667 ms | 0.200550 / 0.427200 / 0.506500 | 0.459500 / 0.485200 / 0.562500 | 20 |
| 8.33333 ms | 0.171000 / 0.425200 / 0.501200 | 0.470300 / 0.723900 / 0.733000 | 20 |

The CPU plane check accepts an SDR motion field inside 256 pixels, counts a HUD edge, and requires a nearer-to-farther depth ramp. HDR color, a HUD sentinel with nonzero dy, an overlay outside the frame, and a screenshot of the wrong size are refused. Monitor loss does not resume. These are not physical HDR, VRR, fullscreen, or monitor-loss measurements.

Inference residency stays occupied after the frame clock renews. A chunk that fits the time budget and exceeds model capacity stays queued. Presentation is still selected first. `reject_comfy_workflow` does not send a workflow. llama.cpp remains unconfigured without a model.

A worker session rejects a reused nonce, a gap past its timeout, and the old epoch after disconnect. Discovery stays off. Offload stays local unless the local p95 is at least 5% above a measured remote p95. No encrypted transport and no engine-pass speedup were measured.

## Full cycles at `0e35c80`

Date: 17 December 2026. `build-cursor` Release, before the moving-scene change. CTest passed 20/20 in 15.57 seconds. `opensli-runtime --pace` from `build-cursor\bin\Release` exited 0. One adapter: NVIDIA GeForce RTX 5090, mailbox, srgb8, one static 320x180 source, 30 frames, budget 1000/120 = 8.33333 ms. Helper post was not run. Peer copy was not attempted. These totals are a different instrument from the component table at `ea16e37`. None of these times are input-to-photon.

| Path | Median / p95 / p99 (ms) | Interval median / p95 / p99 (ms) |
| --- | --- | --- |
| Native total | 0.136000 / 0.228400 / 0.228700 | 0.136200 / 0.195200 / 0.230600 |
| Primary total | 0.487300 / 0.814100 / 1.048300 | 0.487800 / 0.816700 / 1.053300 |
| Native present | 0.116900 / 0.197300 / 0.208600 | 0.136200 / 0.195200 / 0.230600 |
| Primary post, readback included | 0.279600 / 0.449000 / 0.586600 | 0.488300 / 0.869000 / 0.911700 |
| Present of the post output | 0.131350 / 0.345100 / 0.571300 | 0.487800 / 0.816700 / 1.053300 |

The separate budget trial counted processed on time 30, processed late 0, predicted fallback 0, fallback after post 0, native late 0. Scripted pace: queued 1, completed 1, missed 1, late after submit 0, calibrating 21, native fallback 22, bypassed 4, presented 23, processed 1, swapchains 2. Present-call median/p95/p99 0.171900/0.861600/1.424800 ms. Loop-interval median/p95/p99 0.184100/0.343000/0.551000 ms.

## Moving scene and both deadline budgets

Same machine and `build-cursor` Release, after the moving-scene change. CTest passed 20/20 in 14.19 seconds. `opensli-runtime --pace` exited 0 and ran both budgets. 16.6667 ms and 8.33333 ms are 1000/60 and 1000/120 deadlines. They are not measured monitor modes. One adapter. Helper post was not run. Peer copy was not attempted. This is not a speedup and not input-to-photon.

Static 320x180, 30 frames, 60 Hz deadline:

| Path | Median / p95 / p99 (ms) | Interval median / p95 / p99 (ms) |
| --- | --- | --- |
| Native total | 0.134600 / 0.525800 / 0.935700 | 0.125600 / 0.528000 / 0.938200 |
| Primary total | 0.458000 / 1.081800 / 1.423800 | 0.453900 / 1.082500 / 1.424100 |
| Native present | 0.112050 / 0.328800 / 0.875700 | 0.125600 / 0.528000 / 0.938200 |
| Primary post, readback included | 0.261400 / 0.578400 / 1.210400 | 0.457200 / 1.079600 / 1.479900 |
| Present of the post output | 0.095400 / 0.245600 / 0.246300 | 0.453900 / 1.082500 / 1.424100 |

Processed on time 30. Processed late, predicted fallback, fallback after post and native late were 0.

Static 320x180, 30 frames, 120 Hz deadline:

| Path | Median / p95 / p99 (ms) | Interval median / p95 / p99 (ms) |
| --- | --- | --- |
| Native total | 0.153700 / 0.513500 / 0.685600 | 0.152500 / 0.513600 / 0.685700 |
| Primary total | 0.480300 / 0.826400 / 0.838400 | 0.481000 / 0.826800 / 0.838700 |
| Native present | 0.121700 / 0.278800 / 0.362700 | 0.152500 / 0.513600 / 0.685700 |
| Primary post, readback included | 0.278900 / 0.573200 / 0.623200 | 0.482300 / 0.803900 / 0.867900 |
| Present of the post output | 0.111400 / 0.220200 / 0.410200 | 0.481000 / 0.826800 / 0.838700 |

Processed on time 30. The other four budget counts were 0.

The moving scene used 20 generated frames. Native and primary shared each index. Identity was 20 and 20. Chronological accepts were 40. Order was intact. Warmup frames are not in those counts. The moving-scene component rows stay at zero; only the totals are that instrument. Primary totals include sharpen and readback.

| Budget | Native total median / p95 / p99 (ms) | Primary total median / p95 / p99 (ms) | On time |
| --- | --- | --- | --- |
| 16.6667 ms | 0.200900 / 0.575100 / 0.820000 | 0.489800 / 0.684200 / 0.809500 | 20 |
| 8.33333 ms | 0.169800 / 0.249600 / 0.277600 | 0.467400 / 0.988900 / 1.594500 | 20 |

Intervals for those totals were 0.229300/0.831800/0.831800 and 0.496700/0.826100/0.826100 at 60, then 0.181900/0.290600/0.290600 and 0.481900/1.602200/1.602200 at 120.

Scripted pace on this binary: queued 1, completed 1, missed 1, late after submit 0, calibrating 21, native fallback 22, bypassed 4, presented 23, processed 1, swapchains 2. Present-call median/p95/p99 0.179100/1.322300/1.501200 ms. Loop-interval median/p95/p99 0.198400/0.554000/0.580300 ms. Mailbox, srgb8.

Resize recovery presented 4 frames, opened 2 swapchains, matched 4 images, accepted 4 indices in order, bypassed the repeated id, and cleared history (epoch 1). The extent went from 32x32 to 48x32. No monitor mode was changed.

The display profile blocks peer copy, helper post, HDR, VRR, fullscreen, monitor loss, and any budget other than 60 or 120. Those are CPU checks. They are not physical HDR, VRR, fullscreen, borderless, or monitor-loss measurements.

## Timing review of `ea16e37`

The previous trial timed repeated presentation of the final sharpened image separately from processing. Its deadline check counted only submission through present return. Keep the historical numbers below as component measurements. The revised trial records complete native and primary cycles and a separate 8.33 ms decision trial. See [timing definitions](docs/architecture.md#timing-the-owned-presenter).

Linux Release passed 18/18 CTests. The Vulkan transport test also passed with synchronization validation on llvmpipe and SwiftShader individually. A test sink returned zero submit time but waited at least 1 ms. Both totals included that delay. A zero budget forced 21 native fallbacks and a generous budget admitted 21 sharpened frames. These checks run the real sharpening shader with a test sink and no display. Six Windows translation units cross-compiled with MinGW. The Windows full-cycle numbers for the later trial are in the `0e35c80` section above.

## Windows persistent swapchain

Date: 17 December 2026. `build-cursor` Release. Fast-forwarded to `728c240` before these edits. CTest passed 20/20 in 12.71 seconds at that commit, then 20/20 in 13.89 seconds after the swapchain work. One adapter: NVIDIA GeForce RTX 5090, 32187 MiB, API 1.4. The figures below are from one later `GpuTests` invocation of that same binary, not from the CTest log. Mailbox, srgb8. Peer copy was not attempted. None of these times are input-to-photon.

The scripted schedule used 0 and 1000 ms budgets with precomputed images. It kept one swapchain for the calibration frames, the predicted miss and the admitted frame, then opened a second after a 256x144 crop. Queued 1, completed 1, missed 1, calibrating 21, native fallback 22, bypassed 4, presented 23, processed presents 1. Present-call median/p95/p99 0.1826/1.0072/1.3524 ms. Loop-interval median/p95/p99 0.2241/0.3071/0.3651 ms. The interval includes host upload, the present return and the completion-fence wait.

The matched run used the same 320x180 source for 30 repeats on one swapchain. Primary post is `post.comp` sharpen and includes readback. The following present-call series does not include that readback. They are separate instruments. Helper post was not run.

| Path | Median / p95 / p99 (ms) | Interval median / p95 / p99 (ms) |
| --- | --- | --- |
| Native present | 0.1579 / 0.5429 / 0.931 | 0.174 / 0.6971 / 0.7042 |
| Primary post, readback included | 0.1667 / 0.5282 / 1.4071 | 0.1813 / 0.5054 / 0.544 |
| Present of the post output | 0.0617 / 0.1258 / 0.1397 | 0.0962 / 0.2023 / 1.3695 |

The same invocation presented 3 owned frames at median 0.3427 ms and one consented frame at 0.8522 ms. An earlier run's 0.2988 ms and 0.9336 ms figures stay in the matrix as that earlier run.

## Review of `1e701de`

The simulator reported a queued frame and its late completion as presented. A 41 ms finish against a 40 ms deadline now reports one drop and no presentation. Regression tests cover queue retries, wrong IDs and epochs, stale completions, cuts, layout changes and loss of support. The Windows presenter now keeps gate history across calls and applies the selected crop. Tests check source stride, short buffers and HDR rejection.

Linux Release passed 18/18 CTests after the fixes, including 14 software Vulkan tests. The four modified Windows translation units cross-compiled with MinGW. The Windows display changes still need an RTX 5090 run. The earlier 20/20 result below applies only to its recorded revision.

## Windows copy window at `1c2193c`

Date: 17 December 2026. `build-cursor` Release, Visual Studio 17 2022. CTest 20/20 passed in 11.62 seconds, including the rebuilt `RuntimeTests`. One adapter: NVIDIA GeForce RTX 5090, 32187 MiB, API 1.4, PCI `0000:01:00.0`, desktop output attached. Each depth exited 0. All 24 copy rows passed pattern `0xffbc5371`, used 7 samples, and the observed peak matched the cap. Peer copy was not attempted. These times run from source submission through the destination readback fence. Do not compare them with the earlier serial medians.

| Cap | Path | Bytes | Direction | Median / p95 / p99 (ms) |
| --- | --- | ---: | --- | --- |
| 1 | staged | 65536 | secondary to primary | 0.375 / 0.38315 / 0.38351 |
| 1 | staged | 230400 | secondary to primary | 0.4008 / 0.44098 / 0.451636 |
| 1 | staged | 65536 | primary to secondary | 0.3738 / 0.59386 / 0.652132 |
| 1 | staged | 230400 | primary to secondary | 0.414 / 0.59587 / 0.629974 |
| 1 | shared-host | 65536 | secondary to primary | 0.3333 / 0.36191 / 0.361982 |
| 1 | shared-host | 230400 | secondary to primary | 0.4369 / 0.51076 / 0.524392 |
| 1 | shared-host | 65536 | primary to secondary | 0.3894 / 0.82217 / 0.866834 |
| 1 | shared-host | 230400 | primary to secondary | 0.4024 / 0.43382 / 0.438284 |
| 2 | staged | 65536 | secondary to primary | 0.6524 / 1.03442 / 1.0468 |
| 2 | staged | 230400 | secondary to primary | 0.7226 / 1.17527 / 1.19857 |
| 2 | staged | 65536 | primary to secondary | 0.5875 / 0.64185 / 0.64269 |
| 2 | staged | 230400 | primary to secondary | 0.6873 / 0.75413 / 0.756506 |
| 2 | shared-host | 65536 | secondary to primary | 0.7011 / 1.14461 / 1.1682 |
| 2 | shared-host | 230400 | secondary to primary | 0.7038 / 0.73668 / 0.737736 |
| 2 | shared-host | 65536 | primary to secondary | 0.5544 / 0.63705 / 0.63813 |
| 2 | shared-host | 230400 | primary to secondary | 0.6694 / 0.73725 / 0.73881 |
| 3 | staged | 65536 | secondary to primary | 0.6515 / 0.98482 / 0.989524 |
| 3 | staged | 230400 | secondary to primary | 1.6991 / 2.82472 / 2.84622 |
| 3 | staged | 65536 | primary to secondary | 0.6392 / 0.9622 / 0.96964 |
| 3 | staged | 230400 | primary to secondary | 0.8058 / 1.22687 / 1.24225 |
| 3 | shared-host | 65536 | secondary to primary | 1.0084 / 1.37243 / 1.39545 |
| 3 | shared-host | 230400 | secondary to primary | 0.8255 / 1.16725 / 1.18081 |
| 3 | shared-host | 65536 | primary to secondary | 0.6478 / 0.95115 / 0.96015 |
| 3 | shared-host | 230400 | primary to secondary | 0.7492 / 1.08744 / 1.08869 |

A later `GpuTests` present on the same adapter waited for the submit fence. Three mailbox frames, srgb8, median 0.2988 ms. One consented owned frame, median 0.9336 ms. A frame without consent bypassed and did not open a window. Neither number is input-to-photon latency.

The CPU presentation loop was tested without a device. A cold or tight deadline is not queued, a late completion lowers the multiplier from 2 to 1, and an unsupported path bypasses with the queue left empty. A following frame can still be admitted.

## Bounded copies after `7ebe7a3`

Linux Release passed 18/18 CTests including the new Vulkan transport test. The CPU test covers invalid limits, reuse, order, stale data and draining. Vulkan synchronization validation found no errors at depths 1–3 with llvmpipe, SwiftShader and a mixed pair. At each depth llvmpipe produced eight verified rows including shared import. The other configurations reported four staged rows and an unsupported import. A separate local fault test flipped one readback word in the middle of a three-slot run. The probe flagged copy 4 and suppressed all timings. The Windows test executable cross-compiled. Windows hardware results below predate this work.

## Windows checklist after `3108135`

Date: 17 December 2026. Fresh `build-cursor`, Visual Studio 17 2022, MSVC 19.44.35228.0, Windows SDK 10.0.26100.0. Python policy tests: 6/6. One Vulkan device remained the RTX 5090, PCI `0000:01:00.0`, 32187 MiB, API 1.4, host-import alignment 4096, with a desktop output attached. No second adapter. Cable, power and input-to-photon were not measured.

Before the equal-size probes, CTest was 18/19. `observer` failed because `vkCreateInstance` returned `VkResult -1`. The loader reported Windows error 87 while opening the relative layer path. The other tests passed. After the manifest recorded the built DLL's absolute path, the same `build-cursor` Release suite passed 19/19. `OpenSLI.exe --self-test --transport staged --audit` exited 0 on the same adapter: initial solo median 0.126 ms, matched 10% trial solo 0.065 ms and split 0.343 ms, all six calibration splits had 0 outliers. `--play post --scale 2 --blend --frames 5 --audit` exited 0: 5 native frames and 4 blended frames in 39.4257 ms at 640x360. The old transport report mixed a 230400-byte staged median of 0.5531 ms with a 65536-byte shared-host median of 0.3519 ms.

The replacement report uses both sizes in both directions, pattern `0xffbc5371`, 7 timed samples, and the same fence check. All eight copies passed on this one adapter. The figures are in the capability matrix. Peer copy was not attempted. Those times are not a USB4, OCuLink, or two-GPU result.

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
- Helper post on a second physical GPU. The one-adapter native and primary-post timings are not that comparison
- Physical validation of upscale quality, a second display location, and playback on two adapters
- Capturing another process, or an implicit Vulkan layer
- A llama.cpp timing run (no model is configured)
- Tagging or merging v1.0

## Resume

Start at [Current task for Cursor](ROADMAP.md#current-task-for-cursor). Run the integrated Windows tests before comparing their results with the historical measurements above.
