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
#include <psp2/kernel/threadmgr.h>

#define SAMPLE_EVERY 8
#define BLOCKED_US   100
#define GXM_SCENE_IDX 10

#define now() sceKernelGetProcessTimeLow()

uint32_t gxm_scene_us, gxm_scenes, gxm_finish_us, gxm_draw_us, gxm_draw_blocks, gxm_draw_frames;
uint32_t gxm_scene_idx_us[GXM_SCENE_IDX]; // the same, by position in the frame
static uint32_t scene_idx;
static uint32_t frame;
static int sampling;

/*
 * GPU time of each scene: vitaGL makes every scene write its number when its last
 * pixel is done (query_fence), and a thread looks at it every 0.25 ms. A scene is counted from the end
 * of the previous one, or from when it was queued if the GPU was idle. The scene
 * on the display may include waiting for a free display buffer.
 */
#define RING 64
uint32_t gxm_gpu_us[GXM_SCENE_IDX];
static struct { uint32_t queued, idx; } ring[RING];
static uint32_t ring_tail;
static volatile unsigned int *done_addr;

static int gpu_time_thread(SceSize args, void *argp) {
    uint32_t tail = ring_tail, last = 0;
    for (;;) {
        sceKernelDelayThread(250);
        uint32_t done = *done_addr;
        while ((int32_t)(done - tail) > 0) {
            uint32_t t = now(), i = ++tail % RING;
            uint32_t from = (int32_t)(ring[i].queued - last) > 0 ? ring[i].queued : last;
            if ((int32_t)(t - from) > 0)
                gxm_gpu_us[ring[i].idx] += t - from;
            last = t;
        }
    }
    return 0;
}

static void gpu_time_scene(const SceGxmNotification *f) {
    if (!f)
        return; // the splash screen
    if (!done_addr) {
        done_addr = f->address;
        ring_tail = f->value - 1;
        SceUID th = sceKernelCreateThread("perf_gpu", gpu_time_thread, 64, 4096, 0,
                                          SCE_KERNEL_CPU_MASK_USER_2, NULL);
        if (th >= 0)
            sceKernelStartThread(th, 0, NULL);
    }
    uint32_t n = f->value;
    ring[n % RING].queued = now();
    ring[n % RING].idx = !scene_idx ? 0 : scene_idx <= GXM_SCENE_IDX ? scene_idx - 1 : GXM_SCENE_IDX - 1;
}

// called once per frame from the swap
void perf_gxm_frame(void) {
    scene_idx = 0;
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

static inline void scene_time(uint32_t t) {
    gxm_scene_us += t;
    gxm_scenes++;
    gxm_scene_idx_us[scene_idx < GXM_SCENE_IDX ? scene_idx : GXM_SCENE_IDX - 1] += t;
    scene_idx++;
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
     (c, f, rt, vr, vs, fs, cs, ds), scene_time(now() - t))
int __real_sceGxmEndScene(SceGxmContext *c, const SceGxmNotification *v, const SceGxmNotification *f);
int __wrap_sceGxmEndScene(SceGxmContext *c, const SceGxmNotification *v, const SceGxmNotification *f) {
    gpu_time_scene(f);
    uint32_t t = now();
    int r = __real_sceGxmEndScene(c, v, f);
    gxm_scene_us += now() - t;
    return r;
}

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
