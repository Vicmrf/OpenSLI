# Presentation runtime

The Orbit 0.3 preview builds as `OpenSLI.exe`. It handles split benchmarks and playback. The Windows probe `opensli-runtime.exe` and the scheduling SDK have their own targets.

`experimental/presentation_policy.py` remains the reference. `src/runtime/presentation_policy.hpp` is the C++ port. It does not open a device or read a clock. Callers pass monotonic milliseconds. Until 20 samples exist, the estimate is infinity, so admission fails closed.

Transport selection is a separate function. A peer path is eligible only when two physical devices exist, the Win32 external-memory extension is present, and an integrity check has passed. That check is not implemented, so peer is never selected. Staged copies and `VK_EXT_external_memory_host` imports are measured at the same byte counts, 65536 and 230400, in both directions. Each copy uses `0xffbc5371 XOR sequence` and checks the entire destination after its fence. A failed check publishes no time. The Windows report names the byte count, direction, same-adapter status, pattern, sample count, median, p95 and p99.

An owned swapchain present goes through `FrameGate` first. The caller must set explicit consent, and the source completion fence must already be signaled. Missing consent, a protected surface, another process's capture, an HDR frame without an HDR surface, a crop outside the frame, a missing timestamp, or a repeated frame id bypasses without opening a window. An id gap, a backwards timestamp, or an explicit reset increments the epoch, tags the metadata, and presents that frame as the start of the new history. The swapchain path then waits for its own submit fence. That wait is not input-to-photon latency. `PresentationLoop` runs the same gate and the deadline scheduler without a device. A rejected or unsupported frame is not queued, and a late completion lowers the generated-frame multiplier from 2 toward 1.

The window path copies an image this process already owns into a swapchain. It does not hook another application. DXGI desktop duplication and Windows Graphics Capture can see other windows, including protected surfaces; those APIs are not used. A global implicit Vulkan layer is not installed, because that would affect processes this program does not own. The explicit observer manifest is generated at build time with the absolute path of `observe.dll`. A relative `library_path` makes the Windows loader return `ERROR_INVALID_PARAMETER`.

DXVK and vkd3d-proton translate Direct3D to Vulkan for Windows programs running elsewhere. They are useful references for a later explicit interop design. This branch does not fork them. The DirectX code creates a native D3D12 device and checks a copy.

`opensli-worker` speaks protocol version 1 (`OPENSLI1`). The token is required and compared in constant time. Payloads above 64 MiB are rejected. The default socket is `127.0.0.1`. `--lan` binds all interfaces and is still authenticated. The received pixel buffer is owned by the `WorkerResponse` vector.

The C API in `include/opensli.h` exposes the scheduler and the CPU upscaler. Version `0.9.0-dev` means the runtime is on the development branch. It is not a 1.0 release.

## Completed-frame adapter

Use `OpenSLI --play post --input W H --frames N --blend --motion --pipe` for a binary stream. Use `--play solo` to process on the primary. Use `--self-test` for a same-adapter helper. Each of N frames contains W × H tightly packed opaque RGBA8 pixels in top-down order. Supply SDR RGB in display space. Alpha is ignored. The default post effect when no options are given is sharpening. Input is read from stdin. The stream contains no headers or timestamps.

When `--motion` is enabled, append one plane of W × H little-endian signed 16-bit (dx, dy) pairs to **each** frame, including the first. A pair is previous-to-current displacement at the midpoint pixel, in sixteenths of one input pixel. Mark HUD and disoccluded pixels with dx = −32768 to use current color during interpolation. Supply vectors from an application that knows the motion. The shader estimates no optical flow. The mask gates temporal sampling. Spatial filters can still affect these pixels.

The output of `--pipe` is raw opaque RGBA8. A native frame starts the stream. With `--blend` a midpoint precedes each subsequent native frame except at a reset. Use repeatable `--cut TICK` for an absolute camera cut, counting from `--first` (default 0). A truncated plane fails. Capture timing and producer fences are outside this stdin contract. Run `python tools/check_stream.py <path-to-OpenSLI>` from the shader output directory with an absolute path to the script.

Instead of piping output on Windows, select `--window --present auto`, `primary` or `secondary`. Auto prefers a desktop output on the helper, matched by LUID. Explicit secondary fails if no desktop output is attached. A resize or display change resets history. The SDR window stretches a fixed-size surface. Loss of the device can still end the run. This path downloads pixels and uploads them to D3D12. It has no direct GPU interop or guaranteed zero-copy route.

## Bounded transfer measurements

The Windows runtime accepts `--transport --in-flight 1|2|3`. Two is the default. One is the serial control for this instrumented probe. Each preallocated slot owns separate source and destination command buffers, fences and storage. The staged path copies mapped data after the source fence. The shared path imports a different host allocation per slot. The destination fence covers upload and readback. The CPU checks the transferred prefix and zero tail before reusing a slot. In-flight counts are submitted, unretired copies. An observed peak of three does not prove simultaneous hardware execution.

Each route runs two checked warmups and seven measured transfers per size and direction. Latency runs from source submission through observation of the destination readback fence. It includes the pattern fill, host work, queueing, and a full 230400-byte verification readback for both sizes. The final CPU scan occurs after the timestamp. Use these small sets for diagnostics only. A failed integrity check or submission drops the run's timings. Unsupported imports leave staged measurements available. The window applies to the transport probe. Orbit's split renderer retains its own scheduling and its serial calibration checks every transfer outside the timed region.
