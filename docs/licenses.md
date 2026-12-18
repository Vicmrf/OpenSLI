# Licenses reviewed for this branch

| Component | How it is used | License | Decision |
| --- | --- | --- | --- |
| Vulkan-Headers `vulkan-sdk-1.4.370.0` (`ca4ece43971296ea761ab4d80425b2bdc142db71`) | Vendored under `third_party/Vulkan-Headers` | Apache-2.0 OR MIT, as stated in the upstream `LICENSE.md` | Kept. Headers only. |
| Vulkan loader import library | `third_party/vulkan/vulkan-1.def` lists export names from the Windows loader. The build runs `lib.exe` and does not vendor `vulkan-1.dll`. | Loader project: Apache-2.0 | Kept. The DLL remains the one installed by the graphics driver. |
| glslang 16.7.0 | Build tool, downloaded locally or in CI. Not committed. | glslang is BSD-3-Clause. The Windows package also contains SPIRV-Tools, which is Apache-2.0. | Used as a tool. Not redistributed from this repo. |
| Direct3D 12 and DXGI | Windows SDK headers and import libraries, linked, not vendored. | Microsoft Windows SDK terms | Used only to create a device and copy a buffer. |
| Orbit, the scheduler, the upscaler, and the worker protocol | Project source | The repository's own license terms | No third-party image-upscaler source was copied. The resize is Catmull-Rom. |
| DXVK and vkd3d-proton | Not vendored and not forked | LGPL-2.1+ / LGPL-2.1 | Studied as translation layers. This branch does not ship either. |
| llama.cpp and ComfyUI | Optional process and loopback HTTP boundaries. No weights and no upstream source are committed. | Their own licenses when a user supplies them | The runtime refuses to launch llama.cpp without an explicit executable and model path. ComfyUI calls are limited to `http://127.0.0.1`. |
| nvdriver and nvdriver-windows | Read for the peer, BAR1, and eGPU findings in `docs/nvdriver-research.md`. No source, firmware, or package is vendored. | Both repositories state MIT. The Windows GitHub metadata does not advertise an SPDX id, but its `LICENSE` file is MIT. | Not reused. Loading either driver would replace the stock NVIDIA backend. |

No component above is GPL-only code copied into the tree.
