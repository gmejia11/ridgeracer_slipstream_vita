/*
 * race_end.c -- no pause when the race ends
 *
 * The frame in which a race ends used to take ~0.4 s on the console, because
 * the game did all of this in it:
 *
 *   CTrackScene::Finish             PlayerProfile::Save
 *   CResultsGUIBase::Update         InitFeedback (achievements), which saves
 *                                   again, and then new CRewardsPopUp
 *
 * PlayerProfile::Save: turns the profile into a ConfigNode tree, the tree into
 * JSON, encrypts it and writes player.profile. Now it only notes that a save is
 * due. A few frames later the tree is made on the game thread (once for all the
 * saves noted, the last state of the profile is what counts), and a thread on
 * another core does the rest with that private copy.
 *
 * CResultsGUIBase::Update: InitFeedback and the popup get a frame each.
 */

#include <malloc.h>
#include <pthread.h>
#include <psp2/kernel/threadmgr.h>

#include <so_util/so_util.h>

#include "race_end.h"
#include "reimpl/pthr.h"
#include "utils/logger.h"
#include "utils/settings.h"

extern so_module so_mod;
void *fp_make_tramp(uintptr_t a);

// ---------------------------------------------------------------- the profile

#define SAVE_STACK_SIZE (512 * 1024) // same as the threads the game creates
#define SAVE_PRIORITY   (0x10000100 + 16) // below the game's threads
#define SAVE_DELAY      4   // frames: the saves of a race end go in one write
#define CONFIG_NODE_SIZE 64 // stack space PlayerProfile::Save has for it
#define PROFILE_NO_SAVE 347 // bool in PlayerProfile: never written

static void (*node_ctor)(void *node);
static void (*node_dtor)(void *node);
static int (*write_config)(void *node, int mode, const char *file, const char *password);
static int (*profile_load_orig)(void *profile);
static uintptr_t main_dtor; // ~CRidgeRacerMain: deletes the profile after saving

static SceUID sem_go = -1;
static SceUID game_thread = -1;
static pthread_mutex_t file_lock = PTHREAD_MUTEX_INITIALIZER; // player.profile

static void *due_profile; // save noted, tree not made yet (game thread only)
static int due_encrypt, due_age;

static void *job_node; // tree for the thread
static int job_encrypt;
static volatile int job_busy;

static void *make_tree(void *profile) {
    void *node = memalign(8, CONFIG_NODE_SIZE);
    if (!node) return NULL;
    node_ctor(node);
    (*(void (***)(void *, void *))profile)[1](profile, node); // SaveToConfig
    return node;
}

static void write_tree(void *node, int encrypt) {
    pthread_mutex_lock(&file_lock);
    write_config(node, 2, "player.profile", encrypt ? "Ugs0meDreck1tude" : NULL);
    pthread_mutex_unlock(&file_lock);
    node_dtor(node);
    free(node);
}

static int save_thread(SceSize argc, void *argv) {
    set_helper_thread_cores("profile save", SCE_KERNEL_CPU_MASK_USER_1 | SCE_KERNEL_CPU_MASK_USER_2);
    while (1) {
        sceKernelWaitSema(sem_go, 1, NULL);
        write_tree(job_node, job_encrypt);
        __atomic_store_n(&job_busy, 0, __ATOMIC_RELEASE);
    }
    return 0;
}

static void save_now(void *profile, int encrypt) {
    void *node = make_tree(profile);
    if (node) write_tree(node, encrypt);
}

// Everything noted is in the file when this returns
void profile_save_flush(void) {
    if (sem_go < 0) return;
    while (__atomic_load_n(&job_busy, __ATOMIC_ACQUIRE))
        sceKernelDelayThread(1000);
    if (due_profile && sceKernelGetThreadId() == game_thread) {
        void *profile = due_profile;
        due_profile = NULL;
        save_now(profile, due_encrypt);
    }
}

// Every frame, from eglSwapBuffers
void profile_save_frame(void) {
    if (sem_go < 0) return;
    if (game_thread < 0) game_thread = sceKernelGetThreadId();
    if (!due_profile || ++due_age < SAVE_DELAY || __atomic_load_n(&job_busy, __ATOMIC_ACQUIRE))
        return;
    void *profile = due_profile;
    due_profile = NULL;
    job_node = make_tree(profile);
    if (!job_node) return;
    job_encrypt = due_encrypt;
    __atomic_store_n(&job_busy, 1, __ATOMIC_RELEASE);
    if (sceKernelSignalSema(sem_go, 1) < 0) {
        write_tree(job_node, job_encrypt);
        __atomic_store_n(&job_busy, 0, __ATOMIC_RELEASE);
    }
}

static void PlayerProfile_Save(uint8_t *profile, int encrypt) {
    if (profile[PROFILE_NO_SAVE]) return;
    uintptr_t from = (uintptr_t)__builtin_return_address(0);
    if (sceKernelGetThreadId() != game_thread) { // or no frame drawn yet
        save_now(profile, encrypt & 0xFF);
        return;
    }
    if (due_profile && due_profile != profile) profile_save_flush();
    if (!due_profile) due_age = 0;
    due_profile = profile;
    due_encrypt = encrypt & 0xFF;
    if (from >= main_dtor && from < main_dtor + 0x42C) profile_save_flush();
}

static int PlayerProfile_Load(void *profile) {
    profile_save_flush();
    return profile_load_orig(profile);
}

// ---------------------------------------------------------------- the results

#define RESULTS_POPUP 176 // CRewardsPopUp *
#define RESULTS_SHOWN 180 // bool: nothing left to show
#define SCENE_STATE   456 // CTrackScene: 3 = race over

static void (*results_update_orig)(uint8_t *gui, float dt);
static void (*init_feedback_orig)(void *gui);
static uint8_t **menus;    // the game's CMenuControll pointer; +172 CTrackScene
static void *split_gui;    // its race ended, the popup isn't there yet
static int split_step;

static void InitFeedback(void *gui) {
    if (gui == split_gui && split_step > 1) return; // done the frame before
    init_feedback_orig(gui);
}

static void ResultsGUI_Update(uint8_t *gui, float dt) {
    uint8_t *scene = *menus ? *(uint8_t **)(*menus + 172) : NULL;
    if (!scene || *(int *)(scene + SCENE_STATE) != 3 || *(void **)(gui + RESULTS_POPUP) ||
        gui[RESULTS_SHOWN]) {
        split_gui = NULL;
        results_update_orig(gui, dt);
        return;
    }
    if (split_gui != gui) {
        split_gui = gui;
        split_step = 0;
    }
    if (split_step < 2) {
        // Frame 0: the race's own end. Frame 1: achievements. The rest of
        // Update runs as if the popup had already been shown.
        if (split_step++ == 1) init_feedback_orig(gui);
        gui[RESULTS_SHOWN] = 1;
        results_update_orig(gui, dt);
        gui[RESULTS_SHOWN] = 0;
        return;
    }
    results_update_orig(gui, dt); // frame 2: the popup
    split_gui = NULL;
}

// ---------------------------------------------------------------------------

static int code_is(uintptr_t a, uint32_t i0, uint32_t i1) {
    const uint32_t *f = (const uint32_t *)a;
    return a && f[0] == i0 && f[1] == i1;
}

static void install_save(void) {
    uintptr_t save = so_symbol(&so_mod, "_ZNK13PlayerProfile4SaveEb");
    uintptr_t load = so_symbol(&so_mod, "_ZN13PlayerProfile4LoadEv");
    node_ctor = (void *)so_symbol(&so_mod, "_ZN10ConfigNodeC1Ev");
    node_dtor = (void *)so_symbol(&so_mod, "_ZN10ConfigNodeD1Ev");
    write_config = (void *)so_symbol(&so_mod, "_Z26WriteConfigToEncrpytedFileRK10ConfigNodeiPKcS3_");
    main_dtor = so_symbol(&so_mod, "_ZN15CRidgeRacerMainD1Ev");
    // Save: push {r4, r5, fp, lr}; add fp, sp, #12; sub sp, sp, #64
    // Load: push {r4, fp, lr}; add fp, sp, #8
    if (!setting_cores || !node_ctor || !node_dtor || !write_config || !main_dtor ||
        !code_is(save, 0xE92D4830, 0xE28DB00C) || ((uint32_t *)save)[2] != 0xE24DD040 ||
        !code_is(load, 0xE92D4810, 0xE28DB008)) {
        l_warn("race end: profile save left as it was");
        return;
    }
    if (!(*(void **)&profile_load_orig = fp_make_tramp(load))) return;
    SceUID sem = sceKernelCreateSema("save_go", 0, 0, 1, NULL);
    SceUID th = sceKernelCreateThread("profile_save", save_thread, SAVE_PRIORITY, SAVE_STACK_SIZE, 0, 0, NULL);
    if (sem < 0 || th < 0) return;
    sem_go = sem;
    if (sceKernelStartThread(th, 0, NULL) < 0) {
        sem_go = -1;
        return;
    }
    hook_addr(load, (uintptr_t)PlayerProfile_Load);
    hook_addr(save, (uintptr_t)PlayerProfile_Save);
}

static void install_results(void) {
    uintptr_t up = so_symbol(&so_mod, "_ZN15CResultsGUIBase6UpdateEf");
    uintptr_t fb = so_symbol(&so_mod, "_ZN15CResultsGUIBase12InitFeedbackEv");
    menus = (uint8_t **)so_symbol(&so_mod, "_ZN10CSingletonI13CMenuControllE12ms_SingletonE");
    // both: push {r4-sl, fp, lr}; vpush {d8-d9} / vpush {d8}
    if (!menus || !code_is(up, 0xE92D4FF0, 0xED2D8B04) || !code_is(fb, 0xE92D4FF0, 0xED2D8B02)) {
        l_warn("race end: results left as they were");
        return;
    }
    if (!(*(void **)&init_feedback_orig = fp_make_tramp(fb)) ||
        !(*(void **)&results_update_orig = fp_make_tramp(up)))
        return;
    hook_addr(fb, (uintptr_t)InitFeedback);
    hook_addr(up, (uintptr_t)ResultsGUI_Update);
}

void race_end_patch(void) {
    install_save();
    install_results();
}
