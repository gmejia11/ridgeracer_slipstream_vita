/*
 * perf_gxm.c -- time the renderer spends blocked in sceGxm (profiler build only)
 *
 * "swap (gpu wait)" only sees the display queue. When the GPU is behind,
 * sceGxm can also block in the middle of the frame: starting a scene, or in any
 * draw once a ring buffer is full. That time looks like CPU work in
 * RenderManager::Render, so it is measured here (linked with --wrap).
 *
 * Scenes are always timed. Draws and uniform reserves are hundreds per frame:
 * they are only timed one frame out of 8, and only calls over BLOCKED_US count.
 */

#include <stdint.h>
#include <psp2/gxm.h>
#include <psp2/kernel/processmgr.h>

#define SAMPLE_EVERY 8
#define BLOCKED_US   100

#define now() sceKernelGetProcessTimeLow()

uint32_t gxm_scene_us, gxm_scenes, gxm_finish_us, gxm_draw_us, gxm_draw_blocks, gxm_draw_frames;
static uint32_t frame;
static int sampling;

// called once per frame from the swap
void perf_gxm_frame(void) {
    sampling = ++frame % SAMPLE_EVERY == 0;
    if (sampling)
        gxm_draw_frames++;
}

static inline void draw_time(uint32_t t) {
    t = now() - t;
    if (t >= BLOCKED_US) {
        gxm_draw_us += t;
        gxm_draw_blocks++;
    }
}

#define WRAP(name, params, args, COUNT) \
    int __real_##name params; \
    int __wrap_##name params { \
        uint32_t t = now(); \
        int r = __real_##name args; \
        COUNT; \
        return r; \
    }
#define WRAP_SAMPLED(name, params, args) \
    int __real_##name params; \
    int __wrap_##name params { \
        if (!sampling) return __real_##name args; \
        uint32_t t = now(); \
        int r = __real_##name args; \
        draw_time(t); \
        return r; \
    }

WRAP(sceGxmBeginScene,
     (SceGxmContext *c, unsigned int f, const SceGxmRenderTarget *rt, const SceGxmValidRegion *vr, SceGxmSyncObject *vs,
      SceGxmSyncObject *fs, const SceGxmColorSurface *cs, const SceGxmDepthStencilSurface *ds),
     (c, f, rt, vr, vs, fs, cs, ds), (gxm_scene_us += now() - t, gxm_scenes++))
WRAP(sceGxmEndScene, (SceGxmContext *c, const SceGxmNotification *v, const SceGxmNotification *f), (c, v, f),
     gxm_scene_us += now() - t)

void __real_sceGxmFinish(SceGxmContext *c);
void __wrap_sceGxmFinish(SceGxmContext *c) {
    uint32_t t = now();
    __real_sceGxmFinish(c);
    gxm_finish_us += now() - t;
}
WRAP(sceGxmTransferFinish, (void), (), gxm_finish_us += now() - t)
WRAP(sceGxmNotificationWait, (const SceGxmNotification *n), (n), gxm_finish_us += now() - t)
WRAP_SAMPLED(sceGxmDraw,
             (SceGxmContext *c, SceGxmPrimitiveType p, SceGxmIndexFormat i, const void *d, unsigned int n),
             (c, p, i, d, n))
WRAP_SAMPLED(sceGxmReserveVertexDefaultUniformBuffer, (SceGxmContext *c, void **u), (c, u))
WRAP_SAMPLED(sceGxmReserveFragmentDefaultUniformBuffer, (SceGxmContext *c, void **u), (c, u))
