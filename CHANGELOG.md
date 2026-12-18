# Changelog

## Unreleased

- Add the opt-in offline Starlight lighting experiment on `exp/starlight-lighting` (disabled by default, `OPENSLI_STARLIGHT_EXPERIMENT=OFF`): CPU replay with stale-revision and retirement checks, a matched deterministic CPU reference scene, a mock transport backend with failure modes, and per-job p50/p95/p99 and timeout records that are never fed to the scheduler. No game bridge, GPU transport, or second-adapter result.
- Re-arm recovery probes after a completed 20-sample window: 32 cooldown rejections plus a fresh 8-rejection streak must pass before another window opens. A slow-then-fast 120 Hz loop recovers after dropping from 9 ms to 1 ms, a continuously slow loop stays rejected, and an invalid probe sample no longer consumes its queued request.
- Clear model-residency staleness when resident bytes fit the current capacity again after an unused reservation is released, so an already-admitted job that now fits runs its callback. A shrunk stale set is still rejected as a set.
- Reject staged-ladder measurement for any malformed identity, duplicate canonical PCI address or UUID under a different spelling, or duplicate 5090/5080 record. Gate indices still map to the input vector in either enumeration order.
- Measure recovery processing after native presentation instead of recycling the stored processing percentile. Keep transfer and present costs, drop a probe when its epoch changes, and cap each window at 20 samples. A 60-frame 120 Hz moving-scene loop admits work when processing falls from 9 ms to 1 ms, and a slow loop stays rejected.
- Revalidate model residency before a callback when capacity shrinks. Two 5-unit jobs admitted at capacity 10 are both released, without running, after the capacity becomes 5.
- Call the staged ladder only for a 5090 and a 5080 whose canonical PCI addresses and UUIDs are both valid and distinct. Duplicate and malformed identities make no measurement call.
- Queue a recovery probe without measuring it, and collect the processing sample only after the presentation timestamp is recorded. A simulated 300-frame workload that becomes faster after training is admitted once those probes replace the processing window.
- Check the eight-slot admission cap before removing a queued task, so the ninth task remains and runs when a slot frees. Release an unused model reservation when an admitted task is cancelled or preempted before its callback.
- Add a measured commissioning mode that stays single-GPU on one adapter and verifies two adapters only from a staged copy between them. The physical checklist and the same-adapter ladder stay separate.
- Keep deadline probes off the native present path, preserve measured transfer and present costs, and let a paused probe window finish its 20 samples. Correct NV12 to one BT.601 full-range matrix and report PSNR.
- Detect changed tiles, merge adjacent rectangles, and fall back to a full frame on resize, a camera cut, a dropped frame, or a payload that is not cheaper. Reject stale engine ids and changed deadlines after the 32-entry history. Bind each service admission to the cost captured at admission.
- Compare PCI addresses and UUIDs after canonicalization. The 5090 plus 5080 commissioning suite stays closed until the AOOSTAR AG03 and a verified route are actually read. The 20:45 half-resolution total was 2.7989 ms, slower than RGBA8 at 2.70295 ms.
- Require service admission before any work callback, and check cancellation, presentation, and the budget first. A duplicate, completed, or expired engine submission does not execute or fall back again.
- Reject a malformed PCI address or an all-zero UUID during commissioning. After eight estimate rejections, collect at most twenty non-presenting probes and replace the timing window only when that probe set is full. The deadline statistic and the 5% advantage gate stay the same.
- Compare RGBA8 with RGB10A2, NV12, a half-resolution surface, and a dirty region on one adapter. Report packed bytes, conversion time, reconstruction error, and transfer time. A compact secondary present stays simulated until a second GPU is attached.
- Bind each engine attempt to its frame, fall back once when that remote pass finishes late, and stop a service job on queue-wide cancellation before the next chunk. Record why a moving-scene frame misses its deadline without changing the safety thresholds.
- Report 100-sample phase percentiles for 720p, 1080p, 1440p, and 4K RGBA8, and compare source and destination timestamp intervals across repeated trials with calibration uncertainty. Walk read-only PCI ancestors by hardware id. A 5090 plus 5080 commissioning check stays pending until both adapters are present.
- Time source readback, host copy, destination upload, and validation separately, and report timestamp overlap instead of inferring it from wall time. A non-head pass failure releases its hazard once. One adapter list is shared by discovery and measurement.
- Lock the nonce file across writers and persist the replay high-water mark. Cancel a running service job when presentation is queued. Read the GPU endpoint link property under load without changing firmware.
- Keep the Windows clock header out of the Linux transport build.
- Keep AES-GCM nonces unique across retries and restarts, and fail closed when key derivation fails. Scale only GPU execution in placement. Refuse blocked, cyclic, or out-of-range graph work.
- Stress the requested adapter during `--link`, and cross-check PCIe generation, width, and utilization with `nvidia-smi --query-gpu` under load. Leave pattern fill and tail clearing outside transfer-only timing.
- Register the runtime CLI tests only on Windows, where `opensli-runtime` is built.
- Add a simulated placement, residency, profile, and async-graph layer. Presentation stays local, memory domains are not pooled, and a missing second GPU stays pending.
- Exit 0 from `opensli-runtime --link` after a successful read. Select the staged-ladder adapters explicitly, and match each NVIDIA GPU by PCI address and UUID instead of taking the first device.
- Sample PCIe generation and width at idle, under load, and after load. Keep a link baseline so a later narrower sample of the same adapter is degradation, and so a different identity is a replacement.
- Report transfer time separately from full-buffer validation. Present the native frame when processed RGB does not match the sharpen reference, and do not count that frame as a processed success.
- Seal loopback worker messages with AES-GCM. Non-loopback stays disabled. Bound nvidia-smi and socket waits.
- Read stock NVIDIA identity, PCIe generation and width, and the BAR1 aperture from the installed driver. Keep Resizable BAR unknown when the query does not report it.
- Time same-adapter staged copies from 4 KiB to 256 MiB in both directions. Label them hardware-tested only after the pattern check, and do not treat them as peer or USB4 results.
- Keep stock NVIDIA as the default copy backend and add an opt-in adapter seam for nvdriver or another driver. Advertised peer support does not select a direct copy.
- Reject a frozen sharpened sequence. Nineteen duplicate outputs fail order at both 60 and 120 Hz deadlines.
- Require a 5% measured advantage in pass admission. A 100 ms remote p95 does not beat a 102 ms local p95.
- Keep the worker on loopback until authenticated encryption exists. Replay protection and timeout recovery run in the worker.
- Reject an all-zero depth plane in the display check.
- Recover moving-scene identity from the marker pixel and reject a repeated, skipped, duplicated, or misplaced frame.
- Check SDR motion limits, HUD edges, depth ramps, overlay bounds, and screenshot size. Keep monitor loss fail-closed.
- Track inference residency separately from the frame-time budget. Refuse ComfyUI workflow submission.
- Reject a reused worker nonce, a timed-out gap, and an old epoch after disconnect. Keep discovery off and require a measured offload advantage.
- Add a repeatable moving scene, 60 and 120 Hz deadline budgets, chronological frame checks, and swapchain resize recovery that clears frame history.
- Fail closed for peer copy, helper post, HDR, VRR, fullscreen and monitor loss. Those blocks are not physical measurements.
- Measure each primary sharpen through its own presentation fence and compare full cycles with native upload on the same Vulkan device. Add a separate 8.33 ms budget trial and label the scripted check.
- Include upload, acquire and fence waits in the scripted deadline accounting. Report late submissions separately from predicted misses.

- Keep one Vulkan swapchain open for deadline scheduling. Show the native frame while calibrating or when a deadline would be missed, and count queued, completed and missed work separately.
- Time native present, primary post and the present of that post output on the same 320x180 source. Helper post stays off until a second physical GPU is measured.

- Count simulated admission separately from on-time completion. Cancel stale work after a reset and discard timing samples on layout changes or loss of support.
- Keep one frame gate per stream, including the Windows --present probe. Check the input length, upload only the selected crop and bypass HDR on this SDR presenter.

- Drop a simulated present when admission fails, lower the generated-frame multiplier after a miss, and bypass an unsupported path without queueing it.
- Require explicit consent before an owned swapchain present. Bypass protected surfaces, other-process capture, bad crops, missing fences and stale frame ids. Reset history on a gap or a backwards timestamp.
- Record the Windows copy-window run at in-flight depths 1, 2 and 3. Those times include readback.
- Bound transport probes to one, two or three outstanding copies. Verify each sequence after its own fences and suppress timings on corruption. The new measurements include destination readback.

The 0.1 row splitter is available with `--strips --transport staged`. The development branch now includes the Orbit 0.3 preview and the separate presentation runtime.

- Measure staged and shared-host copies at 65536 and 230400 bytes in both directions, and drop times when the pattern check fails.
- Write the explicit Vulkan observer manifest with the built library's absolute path so Windows can load it.
- Restore the v0.2 adaptive and column experiments, local AI comparison tools and regression tests.
- Accept completed RGBA frames, optional motion and HUD data, and cuts. Select an attached D3D12 presenter and reset history on display changes.
- Add shared host import checks, transfer probes, ordered playback, Vulkan filters, a Windows display experiment and an explicit observation layer.
- Make the project discoverable from a relative Cursor workspace. Use the installed Visual Studio generator in CI.

- Build the C SDK as a static library and expose frame retirement. Renew idle-time budgets and require measured pass savings.
- Port the Python deadline policy to C++17, with per-path percentiles, epoch reset, and fence-safe slot reuse.
- Select transport only after integrity checks. Peer copy is refused on a single physical device.
- Present an owned Orbit frame, probe D3D12 with a real copy, and add an authenticated loopback worker.
- Add the engine pass contract, a presentation-first service queue, and loopback-only llama.cpp / ComfyUI boundaries.
- Record measured results and leave v1.0 untagged.

## 0.1.0

- Split Orbit across two Vulkan devices, measure host-staged copies, and compare the fastest valid split with a matched single-device run.
