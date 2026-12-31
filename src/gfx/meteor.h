/* The title's meteor (port/opening/meteor.c): a rock tumbling across the sky, chips of it behind, and the wide trail it
   leaves, which stays where the rock went and thins away. The rock is made here once, a sphere beaten into a boulder,
   its craters in it: nothing of it is read from the disc. Drawn under the frame's depth, so the planets, the earth, the
   station and the logo stand in front of it. Render thread, GL context current. */
#ifndef NUWORLD_GFX_METEOR_H
#define NUWORLD_GFX_METEOR_H

#include <stdbool.h>

typedef struct NwMeteor {
    bool on;
    float at[3], size;     /* the rock's middle and radius, world */
    float dir[3], speed;   /* its heading (unit), world units a second */
    float age, life;       /* seconds since it set out; how long its trail lasts behind it */
    float turn[3][3];      /* the rock's own axes in the world: its tumble */
} NwMeteor;

/* Makes the programs and the rock, once: called while the opening loads its other shaders, so that the first meteor
   does not hold a frame. */
bool nw_meteor_ready(void);
/* lv: world to GL clip space (row-major, row vectors), inv its inverse; sun: toward the light, world. The caller has
   set the blend (premultiplied), the depth test and the scissor; the depth mask is left off. */
void nw_meteor_draw(const NwMeteor *m, const float lv[16], const float inv[16], const float sun[3]);
void nw_meteor_shutdown(void);

#endif
