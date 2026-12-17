# Capability matrix

Original Windows evidence was recorded on 17 December 2026 from the local Windows 11 machine. The only Vulkan device was an NVIDIA GeForce RTX 5090, 32187 MiB local heap, API 1.4. No second physical GPU was visible. Figures below are single measured runs, not a claim that another machine will match them.

| Capability | State | Evidence |
| --- | --- | --- |
| Orbit v0.1 split benchmark | Now --strips --transport staged | `ctest` `split_frame` and `logic` passed. `--self-test` on this 5090: solo median 0.079 ms, 5% split median 0.349 ms, 320x180, 1 sample. Same adapter, so the split is a functional test and is slower. |
| Presentation admission policy | Ported from `experimental/presentation_policy.py` | Python unittest and `RuntimeTests` passed. Cold start, full queue, deadline, reset, and an unsupported path all fail closed. |
| Per-path percentiles | Implemented | Transfer, processing, and composition keep separate 95th percentiles. Admission still uses their sum, matching the Python reference. |
| Fence-safe slot reuse | Implemented | `FramePool` tests: a slot is not reused until signaled, and a reset epoch cannot present an old slot. |
| Host-staged transport | Measured | 230400-byte staged copy, same adapter, integrity pass, median 0.4752 ms in the later `GpuTests` run. |
| Shared pinned host import | Measured on one adapter | `VK_EXT_external_memory_host` imported one `VirtualAlloc` into two logical devices. Integrity pass, median 0.3575 ms. This is not a two-GPU result. |
| Direct peer copy | Not attempted | One physical device. The report says so and records no peer time. |
| Cable class | Not detected | An operator may annotate `internal`, `usb4`, or `oculink`. The label says it was not detected. |
| Presentation of an owned frame | Measured | Orbit frame at 320x180 copied into a mailbox swapchain. Present-call median 0.2261 ms over 3 frames. This is not input-to-photon latency. |
| HDR10 | Detected only | The presented frame stayed `srgb8`. HDR is selected only when the caller asks for an HDR surface and the frame is HDR. |
| Secondary presents | Windows experiment | The D3D12 player prefers an attached helper output. The original one-card Windows run predates this change. Test both display locations. |
| Spatial upscale | CPU and Vulkan | SDK Catmull-Rom plus 2× bilinear in `src/post.comp`. Linux software tests exercise the GPU code path. |
| Orbit player | Tested on software Vulkan | Solo, SFR, AFR, post, auto. Diagnostic midpoint blending can ghost. D3D12 playback requires Windows validation. |
| Observer | Opt-in | Vulkan command counters, no capture or rewriting. |
| Interpolation | CPU and Vulkan | A known moving pixel, HUD boundary, cut and truncated motion plane passed the Vulkan stream test. Vectors come from the producer. |
| D3D12 | Measured | Hardware device `NVIDIA GeForce RTX 5090`, 256-byte copy matched. |
| Heterogeneous classification | Partial | Vendor, discrete/integrated/cpu, and hardware-versus-software are reported. Only NVIDIA discrete was present. |
| Network worker | Measured once | `opensli-worker --once` on 127.0.0.1 returned 23040 guest-row bytes. Token required. `--lan` is opt-in. |
| Engine passes | Tested | Reject hazards, missing engine declarations, oversized results and transfers that erase the p95 advantage. The engine supplies timing and resource evidence. |
| Service queue | Tested | Presentation runs before inference. Over-budget inference stays queued. Cancel stops new work. |
| llama.cpp | Not run | Missing executable or model returns `llama.cpp is not configured`. No weights are stored here. |
| ComfyUI | Probe only | Non-loopback URLs are rejected. A loopback HTTP 200 is accepted. No workflow was submitted. |
| Management page | Loopback | `GET /health` and `GET /` passed against `127.0.0.1`. |
| Desktop capture and implicit Vulkan layer | Not installed | OpenSLI presents frames it rendered. It does not capture other processes or install a global layer. |
| Power and input-to-photon | Not instrumented | Reports say so. No number is invented. |
| v1.0 tag | Not issued | A second physical GPU has not been measured, and main is unchanged. |
