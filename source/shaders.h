#ifndef SOLOADER_SHADERS_H
#define SOLOADER_SHADERS_H

// Cheaper version of a GLSL fragment shader of the game (malloc), or NULL if it has none
char *shader_make_fast(const char *src);

#endif
