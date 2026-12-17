# Presentation runtime

OpenSLI 0.1 still builds as `OpenSLI.exe`. Its offscreen Orbit benchmark, image checks, and report are unchanged. The new code lives beside it and is not linked into that executable.

`experimental/presentation_policy.py` remains the reference. `src/runtime/presentation_policy.hpp` is the C++ port. It does not open a device or read a clock. Callers pass monotonic milliseconds. Until 20 samples exist, the estimate is infinity, so admission fails closed.

Transport selection is a separate function. A peer path is eligible only when two physical devices exist, the Win32 external-memory extension is present, and an integrity check has passed. That check is not implemented, so peer is never selected. The measured paths are the existing host-staged copy and, when the driver allows it, one pinned allocation imported by `VK_EXT_external_memory_host`.

The window path copies an image this process already owns into a swapchain. It does not hook another application. DXGI desktop duplication and Windows Graphics Capture can see other windows, including protected surfaces; those APIs are not used. A global implicit Vulkan layer is not installed, because that would affect processes this program does not own.

DXVK and vkd3d-proton translate Direct3D to Vulkan for Windows programs running elsewhere. They are useful references for a later explicit interop design. This branch does not fork them. The DirectX code creates a native D3D12 device and checks a copy.

`opensli-worker` speaks protocol version 1 (`OPENSLI1`). The token is required and compared in constant time. Payloads above 64 MiB are rejected. The default socket is `127.0.0.1`. `--lan` binds all interfaces and is still authenticated. The received pixel buffer is owned by the `WorkerResponse` vector.

The C API in `include/opensli.h` exposes the scheduler and the CPU upscaler. Version `0.9.0-dev` means the runtime is on the development branch. It is not a 1.0 release.
