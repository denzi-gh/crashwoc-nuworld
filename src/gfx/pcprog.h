/* The PC render paths' programs (gfx/pclit.c, gfx/pcshadow.c): GLSL 3.30 from shaders/ beside the executable. */
#ifndef NUWORLD_GFX_PCPROG_H
#define NUWORLD_GFX_PCPROG_H

#include <stdbool.h>

/* vs and fs under "#define SKINNED skinned"; include (or NULL) goes before fs's own text. 0 on failure, in the log. */
unsigned int nw_pc_program(const char *vs, const char *fs, const char *include, bool skinned);

/* Starts the build of a program that nw_pc_program or nw_pc_program_raw is to give later under the same names (not
   copied), so that its first draw does not stop for it. */
void nw_pc_program_start(const char *vs, const char *fs, const char *include, bool skinned);
void nw_pc_program_raw_start(const char *vs, const char *fs);
/* Drops the builds started and never asked for. */
void nw_pc_program_shutdown(void);

/* Data/post-processing shaders without a material colour transfer. */
unsigned int nw_pc_program_raw(const char *vs, const char *fs);
/* The same with a geometry stage between the two: a draw into the layers of a texture (gfx/pcvolume.c). */
unsigned int nw_pc_program_layers(const char *vs, const char *gs, const char *fs);

#endif
