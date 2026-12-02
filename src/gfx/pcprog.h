/* The PC render paths' programs (gfx/pclit.c, gfx/pcshadow.c): GLSL 3.30 from shaders/ beside the executable. */
#ifndef NUWORLD_GFX_PCPROG_H
#define NUWORLD_GFX_PCPROG_H

#include <stdbool.h>

/* vs and fs under "#define SKINNED skinned"; include (or NULL) goes before fs's own text. 0 on failure, in the log. */
unsigned int nw_pc_program(const char *vs, const char *fs, const char *include, bool skinned);

#endif
