# Capability matrix

Original Windows evidence was recorded on 17 December 2026 from the local Windows 11 machine. The only Vulkan device was an NVIDIA GeForce RTX 5090, 32187 MiB local heap, API 1.4. No second physical GPU was visible. Figures below are single measured runs, not a claim that another machine will match them.

| Capability | State | Evidence |
| --- | --- | --- |
| Orbit v0.1 split benchmark | Now --strips --transport staged | `ctest` `split_frame` and `logic` passed. `--self-test` on this 5090: solo median 0.079 ms, 5% split median 0.349 ms, 320x180, 1 sample. Same adapter, so the split is a functional test and is slower. |
| Presentation admission policy | Ported from `experimental/presentation_policy.py` | Python unittest and `RuntimeTests` passed. Cold start, full queue, deadline, reset, and an unsupported path all fail closed. On the RTX 5090 a scripted 0/1000 ms test exercised one swapchain before cropping with 21 calibrating presents, 1 predicted miss, 1 on-time completion, 4 bypasses and a second swapchain after a crop. |
| Per-path percentiles | Implemented | Transfer, processing, and composition keep separate 95th percentiles. Admission still uses their sum, matching the Python reference. |
| Fence-safe slot reuse | Implemented | `FramePool` tests: a slot is not reused until signaled, and a reset epoch cannot present an old slot. |
| Bounded transfer probe | Measured on one Windows adapter | Commit `1c2193c`, RTX 5090. Depths 1, 2 and 3 each produced eight integrity passes, seven samples, and a peak equal to the requested depth. Times include destination readback and are not comparable to the serial rows below. Peer copy was not attempted. The full table is in PROGRESS.md. Linux llvmpipe also reached those peaks; SwiftShader used the staged fallback. |
| Host-staged transport (earlier serial probe) | Measured, both directions | Same adapter, pattern `0xffbc5371`, 7 samples after 2 warmup submits. 65536 bytes secondary-to-primary median/p95/p99 0.3866/0.77182/0.866764 ms; primary-to-secondary 0.3396/0.35745/0.36021 ms. 230400 bytes secondary-to-primary 0.3863/0.4235/0.4319 ms; primary-to-secondary 0.3872/0.39673/0.396946 ms. |
| Shared pinned host import (earlier serial probe) | Measured on one adapter, both directions | Same sizes, direction, pattern and sample count as the staged rows. 65536 bytes secondary-to-primary 0.3744/0.64825/0.73045 ms; primary-to-secondary 0.3229/0.33245/0.33329 ms. 230400 bytes secondary-to-primary 0.3799/0.39558/0.395676 ms; primary-to-secondary 0.3729/0.39999/0.407838 ms. This is not a two-GPU result. |
| Direct peer copy | Not attempted | One physical device. The report says so and records no peer time. |
| Cable class | Not detected | An operator may annotate `internal`, `usb4`, or `oculink`. The label says it was not detected. |
| Presentation of an owned frame | Measured, consent required | Same 5090. A frame without consent bypassed and did not open a window. A consented Orbit frame at 320x180 waited for the submit fence: 3 frames, mailbox, srgb8, present-call median 0.2988 ms; one consented frame, median 0.9336 ms. A later run of the persistent presenter measured 3 frames at 0.3427 ms and one frame at 0.8522 ms. This is not input-to-photon latency. |
| Owned-frame validation | Windows GPU test passed | Per-stream history, crop with original stride, short-buffer and SDR checks. The persistent swapchain also bypassed a duplicate, both HDR forms and a missing buffer, and presented the crop on a new swapchain. |
| HDR10 | Detected only | The presented frame stayed `srgb8`. The owned Vulkan presenter bypasses HDR even when the caller declares an HDR surface. |
| Secondary presents | Windows experiment | The D3D12 player prefers an attached helper output. The original one-card Windows run predates this change. Test both display locations. |
| Full native and primary cycles | Measured on one adapter | Commit `0e35c80`, RTX 5090, static 320x180, 30 frames, mailbox, srgb8, budget 8.33333 ms. Native total median/p95/p99 0.136000/0.228400/0.228700 ms. Primary total 0.487300/0.814100/1.048300 ms. Processed on time 30. A later binary also recorded both 16.6667 ms and 8.33333 ms deadlines. See PROGRESS.md. This is not a speedup. |
| Moving scene, deadlines and resize | Measured on one adapter | Same 5090. Twenty generated frames, identity 20/20, chronological 40, order intact, processed on time 20 at both deadlines. Resize from 32x32 to 48x32 presented 4 frames on 2 swapchains, bypassed the repeated id and cleared history. The 60 and 120 values are deadlines, not monitor modes. |
| Display profile | Fail closed | CPU test. Peer copy, helper post, HDR, VRR, fullscreen, monitor loss and any other budget are refused. No physical HDR, VRR, fullscreen, borderless or monitor-loss run. |
| Marker identity | Tested | The moving-scene index is read from the marker pixel. A repeat, a skip, two markers, or a misplaced marker fails. The 5090 pace run still reported identity 20/20 and chronological 40 at both deadlines. |
| Motion, depth, HUD, overlay, screenshot | CPU checks | Motion is limited to 256 pixels. HUD uses dx -32768 and dy 0. Depth 0 is missing and a ramp runs nearer to farther. Overlay must fit the frame. Screenshot size must match. Monitor loss does not resume. |
| Inference residency | Tested | Model bytes survive a frame renewal. A chunk over capacity stays queued while presentation still runs first. ComfyUI workflow submit stays disabled. llama.cpp stays unconfigured without a model. |
| Worker session | Loopback policy | Reused nonce, timeout gap, and old epoch after disconnect are rejected. Discovery stays off. Offload requires a measured 5% local-over-remote p95 advantage. Encrypted transport is not implemented. |
| Native and primary components at `ea16e37` | Measured on one adapter | RTX 5090, 320x180, 30 repeats, mailbox, srgb8, one swapchain. Native present median/p95/p99 0.1579/0.5429/0.931 ms. Primary `post.comp` sharpen, readback included, 0.1667/0.5282/1.4071 ms. Present of that output, readback excluded, 0.0617/0.1258/0.1397 ms. These are separate instruments. Helper post was not run. |
| Spatial upscale | CPU and Vulkan | SDK Catmull-Rom plus 2× bilinear in `src/post.comp`. Linux software tests exercise the GPU code path. The 5090 sharpen timing above is not an upscale-quality result. |
| Orbit player | Tested on software Vulkan | Solo, SFR, AFR, post, auto. Diagnostic midpoint blending can ghost. D3D12 playback requires Windows validation. |
| Observer | Opt-in, loaded on Windows | Explicit layer only. The manifest uses the built DLL's absolute path. A relative path returns Windows error 87 and no dispatch line. The layer counts commands and does not capture or rewrite them. |
| Interpolation | CPU and Vulkan | A known moving pixel, HUD boundary, cut and truncated motion plane passed the Vulkan stream test. Vectors come from the producer. |
| D3D12 | Measured | Hardware device `NVIDIA GeForce RTX 5090`, 256-byte copy matched. |
| Heterogeneous classification | Partial | Vendor, discrete/integrated/cpu, and hardware-versus-software are reported. Only NVIDIA discrete was present. |
| Network worker | Measured once | `opensli-worker --once` on 127.0.0.1 returned 23040 guest-row bytes. Token required. `--lan` is opt-in. |
| Engine passes | Tested | Reject hazards, missing engine declarations, oversized results and transfers that erase the p95 advantage. The engine supplies timing and resource evidence. |
| Service queue | Tested | Presentation runs before inference. Over-budget inference stays queued. Cancel stops new work. |
| llama.cpp | Not run | Missing executable or model returns `llama.cpp is not configured`. No weights are stored here. |
| ComfyUI | Probe only | Non-loopback URLs are rejected. A loopback HTTP 200 is accepted. No workflow was submitted. |
| Management page | Loopback | `GET /health` and `GET /` passed against `127.0.0.1`. |
| Desktop capture and implicit Vulkan layer | Not installed | The frame gate rejects another process and a protected surface. OpenSLI does not capture other processes or install a global layer. |
| Power and input-to-photon | Not instrumented | Reports say so. No number is invented. |
| v1.0 tag | Not issued | A second physical GPU has not been measured, and main is unchanged. |
