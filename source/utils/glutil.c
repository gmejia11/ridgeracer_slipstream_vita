/*
 * Copyright (C) 2021      Andy Nguyen
 * Copyright (C) 2021      Rinnegatamante
 * Copyright (C) 2022-2023 Volodymyr Atamanenko
 *
 * This software may be modified and distributed under the terms
 * of the MIT license. See the LICENSE file for details.
 */

#include "utils/glutil.h"

#include "utils/utils.h"
#include "utils/dialog.h"
#include "race_end.h"
#include "shaders.h"
#include "utils/logger.h"
#include "utils/settings.h"

#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>

// Helpers for our handling of shaders
GLboolean skip_next_compile = GL_FALSE;
char next_shader_fname[256];
void load_shader(GLuint shader, const char * string, size_t length);

void gl_preload() {
    if (!file_exists("ur0:/data/libshacccg.suprx")
        && !file_exists("ur0:/data/external/libshacccg.suprx")) {
        fatal_error("Error: libshacccg.suprx is not installed. "
                    "Google \"ShaRKBR33D\" for quick installation.");
    }

#ifdef USE_GLSL_SHADERS
    vglSetSemanticBindingMode(VGL_MODE_POSTPONED);
#endif
}

void gl_init() {
    SceGxmMultisampleMode msaa = SCE_GXM_MULTISAMPLE_NONE;
    if (setting_msaa == 1) msaa = SCE_GXM_MULTISAMPLE_2X;
    else if (setting_msaa == 2) msaa = SCE_GXM_MULTISAMPLE_4X;
    // keep vitaGL's garbage collector off the game's core (see reimpl/pthr.c)
    if (setting_cores)
        vglSetupGarbageCollector(0x10000100, SCE_KERNEL_CPU_MASK_USER_2);
    extern GLboolean vgl_use_vao_layouts;   // lib/vitagl/source/buffers.c
    vgl_use_vao_layouts = setting_rw_vaocache ? GL_TRUE : GL_FALSE;
    if (setting_gpuscenes) {
        // With one scene per frame each scene waits for the GPU to finish the
        // previous one on the same target, and the game uses 8 in a race
        vglSetupRenderTargetScenesNum(8, 8);
        extern GLboolean vgl_defer_display_clear;   // lib/vitagl/source/misc.c
        vgl_defer_display_clear = GL_TRUE;
    }
    vglInitExtended(0, 960, 544, 6 * 1024 * 1024, msaa);
}

/*
 * Frame pacing. vitaGL presents with vsync at 60 Hz through an asynchronous
 * display queue; when a frame takes ~20-33 ms some frames stay on screen for
 * 2 refreshes and others for 3, which reads as stutter. With framepacing 1
 * (default) frames that can't make 60 fps are shown for exactly 2 refreshes
 * (steady 30 fps), switching back to 60 fps when there is enough headroom.
 * framepacing 0 = plain vsync (old behaviour), 2 = always 30 fps.
 * Work time = time between the end of the previous swap and this one, so the
 * vsync wait itself is not counted.
 * The work time says nothing about the GPU, which runs on its own: at 60, the
 * real length of the frames is checked too. If it's the GPU that can't hold 60,
 * going back up waits 10 s, then 20, then 40, so that it doesn't switch back and
 * forth (each try shows as uneven frames).
 */
#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>

uint32_t clocks_restored; // times a clock was found below its maximum (perf.c)
int clocks_seen[4];       // CPU, bus, GPU, crossbar MHz found by the last check

// Set the CPU, bus and GPU clocks to the maximum an application can ask for.
// Called at boot and every couple of seconds: the GPU was found back at 111 MHz
// shortly after boot (perf.txt, 2026-12-29), and races were GPU-bound.
// A higher clock (set by a plugin) is left alone.
void clocks_check(void) {
    int low = 0;
    clocks_seen[0] = scePowerGetArmClockFrequency();
    clocks_seen[1] = scePowerGetBusClockFrequency();
    clocks_seen[2] = scePowerGetGpuClockFrequency();
    clocks_seen[3] = scePowerGetGpuXbarClockFrequency();
    if (clocks_seen[0] < 444) { scePowerSetArmClockFrequency(444); low = 1; }
    if (clocks_seen[1] < 222) { scePowerSetBusClockFrequency(222); low = 1; }
    if (clocks_seen[2] < 222) { scePowerSetGpuClockFrequency(222); low = 1; }
    if (clocks_seen[3] < 166) { scePowerSetGpuXbarClockFrequency(166); low = 1; }
    clocks_restored += low;
}

int pacing_interval = 1;  // for perf.c
uint32_t pacing_drops;

EGLBoolean eglSwapBuffers_soloader(EGLDisplay display, EGLSurface surface) {
    profile_save_frame();
    static uint64_t prev_end;
    static float ema_ms = 10.0f;
    static int interval = 1, slow_streak, fast_streak;
    static uint64_t retry_at, up_since;
    static uint32_t retry_wait = 10, late; // late: one bit per frame that missed 60

    uint64_t start = sceKernelGetProcessTimeWide();
    static uint32_t frame;
    if (++frame % 120 == 60) // not in the frame where the profiler reads the clocks
        clocks_check();
    if (setting_framepacing && prev_end) {
        float work = (float)(start - prev_end) / 1000.0f;
        // loading screens / one-off hitches must not flip the mode
        float w = work > 40.0f ? 40.0f : work;
        ema_ms += (w - ema_ms) * 0.1f;
        // 60 fps needs work < 16.7 ms; keep ~1 ms of margin when going back up
        slow_streak = work > 16.7f ? slow_streak + 1 : 0;
        fast_streak = work < 15.6f ? fast_streak + 1 : 0;

        // whole length of the previous frame, waits included
        static uint64_t prev_start;
        uint32_t period = (uint32_t)(start - prev_start);
        prev_start = start;
        if (period > 300000)            // a load: whatever comes next is another scene
            retry_wait = 10, retry_at = 0, late = 0;
        else
            late = late << 1 | (period > 20000);

        int want = interval;
        if (setting_framepacing == 2)
            want = 2;
        else if (interval == 1 && slow_streak >= 20 && ema_ms > 16.7f)
            want = 2;          // can't hold 60: steady 30
        else if (interval == 1 && __builtin_popcount(late) >= 5) {
            want = 2;          // the CPU could, the GPU can't
            pacing_drops++;
            if (start - up_since > 10000000)
                retry_wait = 10; // it did hold for a while
            retry_at = start + retry_wait * 1000000ull;
            if (retry_wait < 40)
                retry_wait *= 2;
        }
        else if (interval == 2 && fast_streak >= 30 && ema_ms < 15.2f && start >= retry_at)
            want = 1;          // enough headroom again: 60
        if (want != interval) {
            interval = pacing_interval = want;
            late = 0;
            up_since = start;
            eglSwapInterval(display, interval);
        }
    }
    EGLBoolean r = eglSwapBuffers(display, surface);
    prev_end = sceKernelGetProcessTimeWide();
    return r;
}

void gl_swap() {
    vglSwapBuffers(GL_FALSE);
}

void glShaderSource_soloader(GLuint shader, GLsizei count,
                             const GLchar **string, const GLint *_length) {
#ifdef DEBUG_OPENGL
    sceClibPrintf("[gl_dbg] glShaderSource<%p>(shader: %i, count: %i, string: %p, length: %p)\n", __builtin_return_address(0), shader, count, string, _length);
#endif
    if (!string) {
        l_error("<%p> Shader source string is NULL, count: %i",
                   __builtin_return_address(0), count);
        skip_next_compile = GL_TRUE;
        return;
    } else if (!*string) {
        l_error("<%p> Shader source *string is NULL, count: %i",
                   __builtin_return_address(0), count);
        skip_next_compile = GL_TRUE;
        return;
    }

    size_t total_length = 0;

    for (int i = 0; i < count; ++i) {
        if (!_length) {
            total_length += strlen(string[i]);
        } else {
            total_length += _length[i];
        }
    }

    char * str = malloc(total_length+1);
    size_t l = 0;

    for (int i = 0; i < count; ++i) {
        if (!_length) {
            memcpy(str + l, string[i], strlen(string[i]));
            l += strlen(string[i]);
        } else {
            memcpy(str + l, string[i], _length[i]);
            l += _length[i];
        }
    }
    str[total_length] = '\0';

    if (setting_fastshaders) {
        char *fast = shader_make_fast(str);
        if (fast) {
            free(str);
            str = fast;
            total_length = strlen(str);
        }
    }
    load_shader(shader, str, total_length);

    free(str);
}

void glCompileShader_soloader(GLuint shader) {
#ifdef DEBUG_OPENGL
    sceClibPrintf("[gl_dbg] glCompileShader<%p>(shader: %i)\n", __builtin_return_address(0), shader);
#endif

#ifndef USE_GXP_SHADERS
    if (!skip_next_compile) {
        glCompileShader(shader);
#ifdef DUMP_COMPILED_SHADERS
        void *bin = vglMalloc(32 * 1024);
        GLsizei len;
        vglGetShaderBinary(shader, 32 * 1024, &len, bin);
        file_save(next_shader_fname, bin, len);
        vglFree(bin);
#endif
    }
    skip_next_compile = GL_FALSE;
#endif
}

#if defined(USE_GLSL_SHADERS) && defined(DUMP_COMPILED_SHADERS)
void load_shader(GLuint shader, const char * string, size_t length) {
    char* sha_name = str_sha1sum(string, length);

    char gxp_path[256];
    snprintf(gxp_path, sizeof(gxp_path), DATA_PATH"gxp/%s.gxp", sha_name);

    if (file_exists(gxp_path)) {
        uint8_t *buffer;
        size_t size;

        file_load(gxp_path, &buffer, &size);

        glShaderBinary(1, &shader, 0, buffer, (int32_t) size);

        free(buffer);
        skip_next_compile = GL_TRUE;
    } else {
        glShaderSource(shader, 1, &string, &length);
        strcpy(next_shader_fname, gxp_path);
    }

    free(sha_name);
}
#elif defined(USE_GLSL_SHADERS)
void load_shader(GLuint shader, const char * string, size_t length) {
    glShaderSource(shader, 1, &string, &length);
}
#elif defined(USE_CG_SHADERS) && defined(DUMP_COMPILED_SHADERS)
void load_shader(GLuint shader, const char * string, size_t length) {
    char* sha_name = str_sha1sum(string, length);

    char gxp_path[256];
    char cg_path[256];
    snprintf(gxp_path, sizeof(gxp_path), DATA_PATH"gxp/%s.gxp", sha_name);
    snprintf(cg_path, sizeof(cg_path), DATA_PATH"cg/%s.cg", sha_name);

    if (file_exists(gxp_path)) {
        uint8_t *buffer;
        size_t size;

        file_load(gxp_path, &buffer, &size);

        glShaderBinary(1, &shader, 0, buffer, (int32_t) size);

        free(buffer);
        skip_next_compile = GL_TRUE;
    } else if (file_exists(cg_path)) {
        char *buffer;
        size_t size;

        file_load(cg_path, (uint8_t **) &buffer, &size);

        glShaderSource(shader, 1, &string, &size);
        strcpy(next_shader_fname, gxp_path);

        free(buffer);
        skip_next_compile = GL_FALSE;
    } else {
        l_warn("Encountered an untranslated shader %s, saving GLSL "
               "and using a dummy shader.", sha_name);

        char glsl_path[256];
        snprintf(glsl_path, sizeof(glsl_path), DATA_PATH"glsl/%s.glsl", sha_name);
        file_mkpath(glsl_path, 0777);
        file_save(glsl_path, (const uint8_t *) string, length);

        if (strstr(string, "gl_FragColor")) {
            const char *dummy_shader = "float4 main() { return float4(1.0,1.0,1.0,1.0); }";
            int32_t dummy_shader_len = (int32_t) strlen(dummy_shader);
            glShaderSource(shader, 1, &dummy_shader, &dummy_shader_len);
        } else {
            const char *dummy_shader = "void main(float4 out gl_Position : POSITION ) { gl_Position = float4(1.0,1.0,1.0,1.0); }";
            int32_t dummy_shader_len = (int32_t) strlen(dummy_shader);
            glShaderSource(shader, 1, &dummy_shader, &dummy_shader_len);
        }

        skip_next_compile = GL_FALSE;
    }

    free(sha_name);
}
#elif defined(USE_CG_SHADERS) || defined(USE_GXP_SHADERS)
void load_shader(GLuint shader, const char * string, size_t length) {
    char* sha_name = str_sha1sum(string, length);

    char path[256];
#ifdef USE_CG_SHADERS
    snprintf(path, sizeof(path), DATA_PATH"cg/%s.cg", sha_name);
#else
    snprintf(path, sizeof(path), DATA_PATH"gxp/%s.gxp", sha_name);
#endif

    if (file_exists(path)) {
#ifdef USE_CG_SHADERS
        char *buffer;
        size_t size;

        file_load(path, (uint8_t **) &buffer, &size);

        glShaderSource(shader, 1, &string, &size);

        free(buffer);
#else
        uint8_t *buffer;
        size_t size;

        file_load(path, &buffer, &size);

        glShaderBinary(1, &shader, 0, buffer, (int32_t) size);

        free(buffer);
#endif
    } else {
        l_warn("Encountered an untranslated shader %s, saving GLSL "
               "and using a dummy shader.", sha_name);

        char glsl_path[256];
        snprintf(glsl_path, sizeof(glsl_path), DATA_PATH"glsl/%s.glsl", sha_name);
        file_mkpath(glsl_path, 0777);
        file_save(glsl_path, (const uint8_t *) string, length);

        if (strstr(string, "gl_FragColor")) {
            const char *dummy_shader = "float4 main() { return float4(1.0,1.0,1.0,1.0); }";
            int32_t dummy_shader_len = (int32_t) strlen(dummy_shader);
            glShaderSource(shader, 1, &dummy_shader, &dummy_shader_len);
        } else {
            const char *dummy_shader = "void main(float4 out gl_Position : POSITION ) { gl_Position = float4(1.0,1.0,1.0,1.0); }";
            int32_t dummy_shader_len = (int32_t) strlen(dummy_shader);
            glShaderSource(shader, 1, &dummy_shader, &dummy_shader_len);
        }
    }

    free(sha_name);
}
#else
#error "Define one of (USE_GLSL_SHADERS, USE_CG_SHADERS, USE_GXP_SHADERS)"
#endif
