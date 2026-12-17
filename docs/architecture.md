# Presentation runtime

The Orbit 0.3 preview builds as `OpenSLI.exe`. It handles split benchmarks and playback. The Windows probe `opensli-runtime.exe` and the scheduling SDK have their own targets.

`experimental/presentation_policy.py` remains the reference. `src/runtime/presentation_policy.hpp` is the C++ port. It does not open a device or read a clock. Callers pass monotonic milliseconds. Until 20 samples exist, the estimate is infinity, so admission fails closed.

Transport selection is a separate function. A peer path is eligible only when two physical devices exist, the Win32 external-memory extension is present, and an integrity check has passed. That check is not implemented, so peer is never selected. Staged copies and `VK_EXT_external_memory_host` imports are measured at the same byte counts, 65536 and 230400, in both directions. Each copy uses `0xffbc5371 XOR sequence` and checks the entire destination after its fence. A failed check publishes no time. The Windows report names the byte count, direction, same-adapter status, pattern, sample count, median, p95 and p99.

The Windows owned presenter and `--present` take a caller-owned `FrameGate` per stream. They require explicit consent and a source that the caller has already waited for. The gate checks a readiness flag. It cannot wait on a foreign fence. A protected or other-process source, missing timestamp, duplicate ID, invalid crop, short buffer or unsupported color bypasses before opening a window. This presenter accepts sRGB8 only. It uploads only the crop, with rows addressed using the original width. A probe may repeat the same accepted image several times. Each call creates a window and swapchain and waits for its own submission fence. Reported times end at the present call's return and exclude display latency.

An ID gap, time reversal, explicit cut or layout change starts new history. The gate commits the transition after successful presentation. The CPU-only `PresentationLoop` separately checks the owned ID and resulting epoch against the scheduler ticket. Only on-time completion of the queue head counts as simulated presentation. A late head drops and lowers the multiplier. An out-of-order completion leaves the queue alone. A cut invalidates pending work, while a layout change or loss of support also requires new timing samples. `opensli-runtime --pace` keeps one swapchain open across that policy. A frame the scheduler cannot admit is copied as the native image, and the report counts queued, completed, missed, calibrating and bypassed work separately. A crop that changes the extent creates a new swapchain. HDR, a short buffer and a repeated id do not present.

### Timing the owned presenter

`opensli-runtime --pace` uses one static 320×180 source. It checks that post and presentation device UUIDs match. One warm-up per path precedes 30 native and 30 primary cycles. The internal comparison accepts 20–60 samples per path because the scheduler needs 20 observations.

- `native_total` measures source upload through the return from the submission fence wait. `primary_total` starts before sharpening and includes readback, pixel checks, upload and that same wait. Each processed image is presented once per cycle. Neither total includes scene rendering, display scanout or input latency.
- `native_present` and `primary_present` time queue submit through present return. `primary_post` ends when processed pixels are ready. Compute percentiles from the totals directly. Adding component percentiles gives an invalid comparison.
- A separate 30-frame trial assigns 1000/120 ms to each frame. The scheduler trains on full post cycles. It selects native before processing when admission fails or after processing when the estimated remaining presentation cost no longer fits. `processed_on_time`, `processed_late`, `predicted_fallback` and `fallback_after_post` partition the trial. `native_late` is a subset of the two fallback counts. This trial runs unpaced and does not measure monitor refresh.
- `scripted_pace` uses precomputed images with 0 and 1000 ms budgets to exercise fallback, bypass and recreation. Its deadline elapsed time includes upload, acquisition, present and fence wait. A late submission cannot be recalled.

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
