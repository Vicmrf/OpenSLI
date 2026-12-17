# Changelog

## Unreleased

The Orbit 0.1 benchmark is unchanged. This branch adds the presentation runtime around it.

- Port the Python deadline policy to C++17, with per-path percentiles, epoch reset, and fence-safe slot reuse.
- Select transport only after integrity checks. Peer copy is refused on a single physical device.
- Present an owned Orbit frame, probe D3D12 with a real copy, and add an authenticated loopback worker.
- Add the engine pass contract, a presentation-first service queue, and loopback-only llama.cpp / ComfyUI boundaries.
- Record measured results and leave v1.0 untagged.

## 0.1.0

- Split Orbit across two Vulkan devices, measure host-staged copies, and compare the fastest valid split with a matched single-device run.
