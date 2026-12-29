/*
 * sound_thread.c -- SoundManager::Update on another core
 *
 * CTitanEngine::FrameStep calls SoundManager::Update (distance / volume of
 * every channel, then FMOD EventSystem::update) on the game thread, almost
 * 2 ms per race frame. FMOD Ex's API is not thread safe and the game calls it
 * all over its logic (cars, menus, pause), so the update can't simply be left
 * running on its own. The renderer never touches the sound, though:
 *
 *   SoundManager::Update    only notes that an update is due
 *   CRenderManager::Render  wakes the sound thread, draws, and waits for the
 *                           sound thread before returning
 *
 * Every other FMOD call of the game thread therefore happens while the sound
 * thread is asleep. The sound is updated a few ms later in the same frame.
 *
 * BackgroundMusicPlayer::Update stays on the game thread: at the end of a song
 * it opens the next file with the game's own file classes.
 *
 * "soundthread 0" in config.txt restores the original behaviour.
 */

#include <string.h>
#include <kubridge.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

#include <so_util/so_util.h>

#include "reimpl/pthr.h"
#include "utils/logger.h"
#include "utils/settings.h"

extern so_module so_mod;

#define SOUND_STACK_SIZE (512 * 1024) // same as the threads the game creates
#define SOUND_PRIORITY   (0x10000100 - 16)

#define ARM_LDR_PC 0xE51FF004 // ldr pc, [pc, #-4]
#define ARM_NOP    0xE1A00000

#define SM_ENABLED 44 // bool: SoundManager was initialised
#define SM_MUSIC   48 // BackgroundMusicPlayer *
#define SM_MUSIC_CALL (0x683774 - 0x683430) // bl BackgroundMusicPlayer::Update

static void (*sm_update)(void *sm, float dt);
static void (*rm_render)(void *rm);
static void (*bgm_update)(void *bgm);

static SceUID sem_go = -1, sem_done = -1;
static void *due_sm; // update noted by SoundManager::Update, not started yet
static float due_dt;

volatile int sound_thread_busy; // the sound thread may be inside FMOD
uint32_t sound_wait_us, sound_runs; // game thread waiting for it (perf.c)

static int sound_thread(SceSize argc, void *argv) {
    set_helper_thread_cores("sound update", SCE_KERNEL_CPU_MASK_USER_1 | SCE_KERNEL_CPU_MASK_USER_2);
    while (1) {
        sceKernelWaitSema(sem_go, 1, NULL);
        sm_update(due_sm, due_dt);
        sceKernelSignalSema(sem_done, 1);
    }
    return 0;
}

static void SoundManager_Update(void *sm, float dt) {
    // The last one was never started (no Render since then): do it here
    if (due_sm)
        sm_update(due_sm, due_dt);
    due_sm = sm;
    due_dt = dt;
    if (*((uint8_t *)sm + SM_ENABLED))
        bgm_update(*(void **)((uint8_t *)sm + SM_MUSIC));
}

static void RenderManager_Render(void *rm) {
    int started = 0;
    if (due_sm) {
        sound_thread_busy = 1;
        started = sceKernelSignalSema(sem_go, 1) >= 0;
    }
    rm_render(rm);
    if (started) {
#ifdef PERF_PROFILE
        uint64_t t = sceKernelGetProcessTimeWide();
#endif
        sceKernelWaitSema(sem_done, 1, NULL);
#ifdef PERF_PROFILE
        sound_wait_us += (uint32_t)(sceKernelGetProcessTimeWide() - t);
        sound_runs++;
#endif
        due_sm = NULL;
    }
    sound_thread_busy = 0;
}

// The first two instructions are the expected ones, or the profiler's jump
static int prologue_ok(const uint32_t *f, uint32_t a, uint32_t b) {
    return (f[0] == a && f[1] == b) || f[0] == ARM_LDR_PC;
}

// Both are position independent (so is the profiler's jump plus its address)
static void *redirect(uint32_t *f, uint32_t *t, void *dst) {
    t[0] = f[0];
    t[1] = f[1];
    t[2] = ARM_LDR_PC;
    t[3] = (uint32_t)(f + 2);
    f[0] = ARM_LDR_PC;
    f[1] = (uint32_t)dst;
    return t;
}

// Must run after perf_patch(): the profiler only times the original functions
void sound_thread_patch(void) {
    if (!setting_soundthread || !setting_cores)
        return;

    uint32_t *u = (uint32_t *)so_symbol(&so_mod, "_ZN12SoundManager6UpdateEf");
    uint32_t *r = (uint32_t *)so_symbol(&so_mod, "_ZN14CRenderManager6RenderEv");
    bgm_update = (void *)so_symbol(&so_mod, "_ZN21BackgroundMusicPlayer6UpdateEv");
    uint32_t *call = u ? u + SM_MUSIC_CALL / 4 : NULL;
    if (!u || !r || !bgm_update ||
        !prologue_ok(u, 0xE92D4800, 0xE28DB004) ||
        !prologue_ok(r, 0xE92D4870, 0xE28DB010) ||
        // bl to BackgroundMusicPlayer::Update
        *call != (0xEB000000 | ((((uint32_t)bgm_update - (uint32_t)call - 8) >> 2) & 0xFFFFFF))) {
        l_warn("sound thread: unexpected code, not installed");
        return;
    }

    SceKernelAllocMemBlockKernelOpt opt;
    memset(&opt, 0, sizeof(opt));
    opt.size = sizeof(opt);
    uint32_t *t = NULL;
    SceUID blk = kuKernelAllocMemBlock("sound_tramp", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 0x1000, &opt);
    if (blk < 0) {
        l_warn("sound thread: no memory (0x%08X), not installed", blk);
        return;
    }
    sceKernelGetMemBlockBase(blk, (void **)&t);
    kuKernelMemProtect(t, 0x1000, KU_KERNEL_PROT_EXEC | KU_KERNEL_PROT_WRITE | KU_KERNEL_PROT_READ);

    sem_go = sceKernelCreateSema("sound_go", 0, 0, 1, NULL);
    sem_done = sceKernelCreateSema("sound_done", 0, 0, 1, NULL);
    SceUID th = sceKernelCreateThread("sound_update", sound_thread, SOUND_PRIORITY, SOUND_STACK_SIZE, 0, 0, NULL);
    if (sem_go < 0 || sem_done < 0 || th < 0 || sceKernelStartThread(th, 0, NULL) < 0) {
        l_warn("sound thread: could not start it, not installed");
        return;
    }

    sm_update = redirect(u, t, SoundManager_Update);
    rm_render = redirect(r, t + 4, RenderManager_Render);
    *call = ARM_NOP;
    kuKernelFlushCaches(t, 8 * 4);
    kuKernelFlushCaches(u, SM_MUSIC_CALL + 4);
    kuKernelFlushCaches(r, 8);
    l_info("sound thread: installed");
}
