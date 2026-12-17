# Israeli multi-GPU research notes

These notes record what OpenSLI took from public research and what it refused. No external source was vendored. Patents are not a license to implement a claimed method. Simulated placements are not hardware results.

## Sources

| Work | What was studied | What OpenSLI did |
| --- | --- | --- |
| Lucid HYDRA | Real-time split of frames by objects, image regions, or time, plus per-application profiles. Public write-ups also describe microstutter, regressions, artifacts, and overhead. Patents include US20140125682A1 and US9405586B2. | Did not implement a HYDRA engine. The existing measured 5% gate and native fallback stay in charge. A local profile record stores a strategy and goes stale when the GPU, driver, connection, version, or resolution changes. |
| Lucid Virtu | Rendering can be owned by one GPU while another presents a completed frame. | Topology A, primary renders and presents, stays available. Topology B and topology C stay pending until a second physical adapter is connected and the route is measured. |
| MAPS-Multi | Partition from memory access, keep data local, and exchange only boundaries. | Each adapter has its own byte budget. A dirty or pinned resource is not evicted. The budgets are not added into one pool. |
| Groute | Asynchronous queues, less global synchronization, and dynamic distribution for irregular work. The GitHub project is under a non-standard license and the paper is ACM-copyrighted, so no source was copied. | An original dependency graph with a bound, completion, cancellation of dependents, and stealing of background work. Presentation nodes do not move. |
| Technion scheduling and batch transfer | Earliest deadline among equal-priority work, reservations, and overlapping communication with compute. | Equal classes sort by deadline. Presentation rank does not drop. A remote prediction that misses the deadline stays local. Cost parts are input, queue, execution, output, sync, composite, and margin. |
| GPUnet, GPUrdma, GPUpIO, Centaur | GPU-initiated networking and preemption. | Not implemented. Loopback workers use AES-GCM. Non-loopback stays off. No RDMA device is required. |
| Run:ai and KAI Scheduler | Cluster fair-share, reclaim, and isolation. KAI was not vendored. | On one workstation, queued inference can be cancelled or reclaimed when presentation needs the machine. Other processes are not paused. |
| MGBench | Report size, direction, and distribution instead of a single average. | The same-adapter ladder already reports median, p95, and p99 for transfer time and for validation time. |

## Limits that stay in force

HYDRA's failures are treated as requirements: do not split a frame when the transfer and composite cost miss the deadline, and do not present a frame that fails the RGB reference. Virtu-style paths B and C are not enabled by a simulated second GPU. A simulated placement uses `ClaimState::Simulated`. A missing adapter uses `ClaimState::PendingPhysical`. Neither is hardware-tested.

The RTX 5090 and a future RTX 5080 are separate memory domains. OpenSLI does not advertise a 48 GB pool and does not assign the 5080 a fixed fraction of the work.

## Code

The software is in `src/runtime/orchestration.hpp` and the inference reclaim path in `src/runtime/service.hpp`. Tests cover ordering, deadline refusal, separate memory domains, stale profiles, blocked topologies, graph bounds, and cancellation. They do not use the physical GPU.
