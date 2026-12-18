#ifndef OPENSLI_H
#define OPENSLI_H
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OPENSLI_VERSION_STRING "0.9.0-dev"

typedef struct OpensliScheduler OpensliScheduler;

/* Returns 0 on success and -1 on an invalid argument. *out is NULL on failure. */
int opensli_scheduler_create(int capacity, double margin_ms, OpensliScheduler** out);
void opensli_scheduler_destroy(OpensliScheduler* scheduler);
/* Returns 0 on success and -1 when a timing sample is rejected. */
int opensli_scheduler_observe(OpensliScheduler* scheduler, double transfer_ms, double processing_ms, double composition_ms);
/* Returns 0 when the frame is admitted, 1 when it is rejected, and -1 on a bad argument. */
int opensli_scheduler_admit(OpensliScheduler* scheduler, int id, double deadline_ms, int epoch, double now_ms, int supported);
/* Retire the exact queue head. 0 on time, 1 late, 2 wrong frame, -1 invalid argument.
   Retire even a late frame after the GPU fence signals. */
int opensli_scheduler_complete(OpensliScheduler* scheduler, int id, double deadline_ms, int epoch, double now_ms);
int opensli_scheduler_reset(OpensliScheduler* scheduler);
/* Catmull-Rom resize of 0xAABBGGRR pixels. Returns 0, or -1 on a bad argument. */
int opensli_upscale_rgba8(const uint32_t* src, int src_w, int src_h, uint32_t* dst, int dst_w, int dst_h);

#ifdef __cplusplus
}
#endif

#endif
