# nvdriver research

Date: 17 December 2026. Branch `develop/presentation-runtime`. This note records what was read and what OpenSLI does with it. No kernel driver was installed. Secure Boot, firmware, BAR size, and Windows security settings were not changed. Every hardware figure below comes from the cited nvdriver issues, not from this machine.

## Repositories and license

| Repository | What it is | License read | Decision |
| --- | --- | --- | --- |
| [nvdriver/nvdriver](https://github.com/nvdriver/nvdriver) | Clean-room Rust Linux kernel driver for NVIDIA GPUs, Maxwell through Blackwell. Default branch `master`. License file copyright 2026 QuixiAI / Eric Hartford. | MIT | Not vendored. OpenSLI does not copy its source. |
| [nvdriver/nvdriver-windows](https://github.com/nvdriver/nvdriver-windows) | Rust Windows driver built on nvdriver. Default branch `main`. GitHub's license API reports no SPDX id. The repository `LICENSE` file is MIT, copyright 2026 morebrackets, with a notice that portions are derived from QuixiAI/nvdriver. | MIT, as stated in that file | Not vendored. Replacing the stock Windows driver is out of scope. |

MIT would allow reuse if the copyright and permission notice were kept. Reuse is still the wrong integration. Issue #548 shows a failed nvdriver GSP boot on a GeForce RTX 5060 Ti left the GPU unusable by the stock driver until a cold power cycle. Issue #546 reports that loading the NVIDIA module at boot can break a Thunderbolt dock's DisplayPort output, and that a surprise unplug can hang the stock driver. OpenSLI keeps the stock NVIDIA driver as the only copy backend.

## Issues

### #430 — two RTX 5060 Ti cards, PCIe peer, and BAR1

Closed bring-up report. Two GeForce RTX 5060 Ti 16 GiB cards (GB206, `10de:2d04`) were passed through to one VM. The chassis diagram and the host firmware numbered the slots in opposite order. One ×16 connector negotiated PCIe Gen3 ×8. Under load both links read 8.0 GT/s on eight lanes. Enlarging each BAR1 window from 256 MiB to 16 GiB took the peer-enabled model suites from 0/24 to 24/24 Qwen cases. A 2 MiB mapping 654 MiB into the first GPU's memory failed with `0x56` while the window was 256 MiB and succeeded at 16 GiB. Independent checks reported about 5.21 GB/s read and 5.23 GB/s write for 1 GiB peer copies. NVIDIA's own stack reported direct access unsupported at both window sizes, and its NCCL all-reduce stayed on shared host memory.

OpenSLI consequence: slot labels are not a topology. Negotiated generation and width are separate from the connector's electrical width. A peer copy larger than the verified BAR1 aperture is rejected. OpenSLI does not write `resource1_resize` and does not change a BAR.

### #499 — direct peer versus host memory on the same cards

Closed benchmark. On the same two-GPU nvdriver boot, NCCL tensor-split prefill was about 11–12% higher over direct PCIe than through system RAM. The direct traces were `P2P/direct`. The RAM controls, including a peer-enabled run forced back to host memory, were `SHM/direct`. Stock NVIDIA also stayed on RAM. All four routes produced the same output bytes.

OpenSLI consequence: a peer-capable driver flag is not the copy that ran. `P2P/direct` and `SHM/direct` are different results even when the bytes match.

### #546 — Thunderbolt eGPU load and surprise removal

Open request. An RTX 3060 on Thunderbolt 3. The reporter's stock-driver constraints are: do not load the module at boot or the dock's DisplayPort output breaks; a surprise unplug loops and only a reboot recovers; suspend cuts the dock off. The requested behavior is late load, a failed outstanding call instead of a hang, and reattach without a reboot.

OpenSLI consequence: USB4 and Thunderbolt are a monitored route, not a guessed one. A narrower or slower sample than the baseline is degradation and selects a verified staged copy. Surprise removal fails an in-flight copy and does not publish a staged success. OpenSLI does not load or unload `nvidia_rs`, and it does not ship a boot-time module policy.

### #548 — RTX 5060 Ti GSP boot on the ga10x path

Open report. `gsp_abi=620` was ignored on the `ga10x_gsp` path, which kept R580 framing. The boot timed out waiting for `GSP_INIT_DONE`. After that failure the stock 620 driver could not reinitialize the GPU without a cold power cycle. Resizable BAR was passed as disabled for that run.

OpenSLI consequence: there is no GSP, firmware, or ABI path in this branch. A failed experimental driver is not a recoverable OpenSLI error.

### #1506 — `canAccessPeer` is not activation

Open report. Two GeForce RTX 5080 cards on separate root ports, one Gen5 ×16 and one Gen4 ×4. Under nvdriver, `cuDeviceCanAccessPeer` returned 1 in both directions and `cudaDeviceEnablePeerAccess` failed. `cudaMemcpyPeerAsync` from 4 KiB to 256 MiB then staged through host memory. Payloads verified. Staged 256 MiB bandwidth was about 7 GB/s on both nvdriver and the stock 620 driver. Stock returned 0 from `canAccessPeer` and also failed enable. Managed UVM peer access completed, and its throughput stayed near stock because those copies also staged through the host.

OpenSLI consequence: advertisement, activation, integrity, the physical route, and performance are five states. An advertised peer that does not activate is a false advertisement, not a peer path. A verified payload that moved through host memory is silent staging and is not published as peer bandwidth.

### #1836 — RTX 5090 on nvdriver v0.4.0

Open bring-up. A secondary GeForce RTX 5090 (GB202, `10de:2b85`) booted GSP, reported 32768 MiB, and passed a CUDA alloc plus host-to-device and device-to-host round trip. `cuda_parity_suite` then spun at 100% CPU until a 900 second timeout, with no Xid. With the stock driver blacklisted, BAR1 stayed 256 MiB; the stock driver resizes it to 32 GiB at load. The trial's own note says writing the PCI resize attribute was required before its check would pass.

OpenSLI consequence: this machine's RTX 5090 stays on the stock driver. A 256 MiB BAR1 observation is not a reason to resize it. A userspace hang in another driver's parity suite is not an OpenSLI measurement.

## Architectural lessons

nvdriver keeps a stable ABI in `src/common/abi`, separate from `nv_rs_core` and from the Linux kernel FFI. Modeset, DRM, GPUDirect peer memory, and the UVM bridge are separate modules. The Windows tree repeats `src/common` and `src/nvidia` rather than folding a second operating system into the Linux kernel module. Userspace CUDA can therefore answer `cuDeviceCanAccessPeer` without the legacy enable path existing. Issue #1506 is that split going wrong: the query said yes and the enable path said no, then the copy staged through the host.

The useful seam for OpenSLI is the same shape. A backend adapter answers five independent questions: what the driver advertises, whether activation succeeded, whether the bytes matched, which physical route was verified, and whether a performance number was actually measured. The stock NVIDIA adapter is built in and selected by default. An nvdriver adapter, or any later external adapter, becomes active only when the caller opts in and the adapter reports itself available. OpenSLI still does not load the module, sign Secure Boot, or resize a BAR. If that opt-in adapter is absent or unavailable, `resolve_backend` returns stock NVIDIA.

## What the branch does

`src/transport/link.hpp` and `choose_transport` implement the gates and the adapter seam. `stock_nvidia_adapter` is the default. `resolve_backend` accepts `ExperimentalNvdriver` or `External` only when `experimental` and `opt_in` are both set. `observe_backend` calls each function pointer by itself, so a capability result cannot fill activation, integrity, route, or performance. `decide_route` then applies the same fallback as before.

`interpret_link` and `interpret_bar` accept a reading only when the caller sets `verified`. They never resize a BAR. A negotiated width wider than the reported capability is rejected.

`decide_route` selects peer only when the devices are distinct, peer access is advertised and activated, integrity passed, the route is a verified non-unknown value, the link is stable, and the verified BAR1 aperture covers the copy. Performance may stay unpublished on that path. The CPU regressions cover:

- advertised peer with failed activation
- activation failure without that advertisement
- a corrupted pattern, which publishes no time
- a peer claim that was host-staged
- USB4 link degradation and recovery of the baseline comparison
- surprise removal, including an in-flight copy that fails instead of blocking
- a transfer larger than BAR1
- a missing physical route

The bidirectional ladder is 4 KiB, 16 KiB, 64 KiB, 256 KiB, 1 MiB, 4 MiB, 16 MiB, 64 MiB, and 256 MiB, in both directions. `evaluate_transfer` classifies a step and always marks `hardware_verified` false. No step was executed on a GPU for this change.

`BackendAdapter` is the optional seam. Its function pointers are empty until a caller opts in. Selecting one does not load a library. A copy still falls back to verified host staging when any peer gate fails.

## Stock discovery on this machine

`GpuTests` in the Release CTest run on 17 December 2026 read driver 617.42. The GPU is a GeForce RTX 5090 at `00000000:01:00.0`. The query reported PCIe generation 5 current and 5 maximum, width 2 current and 16 maximum, and a BAR1 total of 34359738368 bytes. The same query does not report a Resizable BAR feature bit, so that bit stays unknown. A USB4 host router is present. The GPU's parents reach the PCI root bus and do not include that router, so the GPU route is internal. The current width is below the maximum. The process took one sample, so this is not a degradation event.

The staged ladder's evidence is hardware-tested for those same-adapter copies. A later run on 17 December 2026 kept PCIe generation 5 and width 2 at idle, during compute, and after the load. The maximum width stayed 16. Transfer time is now separate from the validation readback. The numbers are in PROGRESS.md. Peer activation was not attempted.

## Unverified on this machine

One NVIDIA GeForce RTX 5090 is present. There is no second GPU, no USB4 or Thunderbolt peer, and no OCuLink link to measure. Negotiated PCIe generation and width, the BAR1 aperture, Resizable BAR state, and the 4 KiB–256 MiB ladder are unknown here. The earlier same-adapter staged and shared probes at 65536 and 230400 bytes remain the only transfer timings in the capability matrix. They are not peer results and are not part of this ladder.
