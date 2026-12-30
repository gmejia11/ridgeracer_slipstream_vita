/*
 * shaders.c -- cheaper versions of the game's fragment shaders ("fastshaders")
 *
 * At 960x544 one more instruction per pixel on the whole screen costs the GPU
 * about 0.6 ms, and in races it needs more than 33 ms per frame.
 *
 * - The game marks its colours as lowp/mediump, but vitaGL's translator ignores
 *   that and does everything in 32 bits. A tag at the end of the source makes it
 *   use 16 bits for colours (lib/vitagl, glsl_half_colors); texture coordinates
 *   stay in 32. The tag also gives these shaders their own shader cache entries.
 * - The last pass of a race (glow or nitro blur, plus colour grading) does the
 *   grading step by step for every pixel. All of it is linear, so it is the same
 *   as color * k1 + dot(color, k2) + k3, with constants worked out once per draw.
 */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#include "shaders.h"

#define TAG "\n//vgl_half_colors\n" // VGL_HALF_COLORS_TAG in lib/vitagl/source/shared.h

// brt = color * modColor.x; sat = mix(dot(brt, lum), brt, modColor.y); mix(0.5, sat, modColor.z)
#define GRADE \
    "    vec3 k0 = modChannel * modColor.x;\n" \
    "    vec3 k1 = k0 * (modColor.y * modColor.z);\n" \
    "    vec3 k2 = k0 * vec3(0.2125, 0.7154, 0.0721) * ((1.0 - modColor.y) * modColor.z);\n" \
    "    float k3 = 0.5 - 0.5 * modColor.z;\n" \
    "    gl_FragColor = vec4(color * k1 + (dot(color, k2) + k3), 1.0);\n"

// FboDisplayBloom.xml, last pass
static const char *final_bloom =
    "varying lowp vec2 uv;\n"
    "varying lowp vec2 uv2;\n"
    "uniform sampler2D texBase;\n"
    "uniform sampler2D texDetail;\n"
    "uniform lowp float glowIntensity;\n"
    "uniform lowp vec3 modChannel;\n"
    "uniform lowp vec3 modColor;\n"
    "void main()\n{\n"
    "    vec3 color = vec3(texture2D(texBase, uv).r, texture2D(texBase, uv2).gb);\n"
    "    vec3 blur = texture2D(texDetail, uv).rgb * glowIntensity;\n"
    "    color = clamp(color + blur * (1.0 - color), 0.0, 1.0);\n"
    GRADE "}\n" TAG;

// FboDisplayRBlur.xml (nitro)
static const char *final_rblur =
    "varying lowp vec2 uv;\n"
    "varying mediump vec2 uvs1;\n"
    "varying mediump vec2 uvs2;\n"
    "varying mediump vec2 uvs3;\n"
    "varying mediump vec2 uvs4;\n"
    "varying mediump vec2 uvs5;\n"
    "varying mediump vec2 uvs6;\n"
    "uniform sampler2D texBase;\n"
    "uniform lowp vec3 modChannel;\n"
    "uniform lowp vec3 modColor;\n"
    "void main()\n{\n"
    "    vec3 color = texture2D(texBase, uv).rgb;\n"
    "    vec3 sum = color + texture2D(texBase, uvs1).rgb + texture2D(texBase, uvs2).rgb\n"
    "        + texture2D(texBase, uvs3).rgb + texture2D(texBase, uvs4).rgb\n"
    "        + texture2D(texBase, uvs5).rgb + texture2D(texBase, uvs6).rgb;\n"
    "    float dist = length(0.5 - uv) * 2.0;\n"
    "    color = mix(color, sum * (1.0 / 7.0), dist);\n"
    GRADE "}\n" TAG;

// Returns a new source (malloc), or NULL to use the original
char *shader_make_fast(const char *src) {
    if (!strstr(src, "gl_FragColor") || strstr(src, "gl_Position"))
        return NULL;
    if (strstr(src, "modColor") && strstr(src, "LumCoeff"))
        return strdup(strstr(src, "uvs6") ? final_rblur : final_bloom);

    // Maths with depths
    if (strstr(src, "highp float") || strstr(src, "highp vec4"))
        return NULL;

    size_t len = strlen(src);
    char *r = malloc(len + sizeof(TAG));
    if (r) {
        memcpy(r, src, len);
        memcpy(r + len, TAG, sizeof(TAG));
    }
    return r;
}
