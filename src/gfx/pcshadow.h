/* The sun's shadows (phase 3, docs/lgt-format.md): render thread. Two cascades around the camera, each drawn twice
   from the sun: the moving objects alone (what the level receives: its own shadows are painted in) and everything
   (what moving objects receive). Native GL throughout, beside the legacy path, which it never changes. */
#ifndef NUWORLD_GFX_PCSHADOW_H
#define NUWORLD_GFX_PCSHADOW_H

#include <stdbool.h>

struct NwPacket;
struct NwCmd;
struct NwVuMaterial;

/* The frame's shadow maps, before its commands run (the joints and the OT indices uploaded). true when drawn: the
   caller binds its target again. ot_ibo: the frame's OT index buffer. */
bool nw_pcshadow_frame(const struct NwPacket *p, unsigned int ot_ibo);
bool nw_pcshadow_active(void);
/* The view the shadows were made for: only its draws cast and receive. */
unsigned int nw_pcshadow_view(void);
/* Sets the shadow uniforms of the bound program: layer 0 the moving objects alone, 1 everything. Locations as
   glGetUniformLocation gives them for u_shadow_map, u_shadow_vp, u_shadow_sphere and u_shadow_info. */
void nw_pcshadow_uniforms(int map, int vp, int sphere, int info, int layer);
/* Phase 4: the map of the listed spot (NwPcLights.shadow) this frame, -1 none; and the spot maps' uniforms of the
   bound program, at u_spot_map's and u_spot_vp's locations. Only the frame's view (nw_pcshadow_view) has them. */
int nw_pcshadow_spot_map(int listed);
void nw_pcshadow_spot_uniforms(int map, int vp);
/* After a legacy draw of the level on the back buffer: darkens it where a moving object shades it. */
void nw_pcshadow_receive(const struct NwPacket *p, const struct NwCmd *c, int program, const float lv[16],
                         const struct NwVuMaterial *m, int count, const void *first);
/* The same for a PC scene's mesh (gfx/scenepc.c), with its VAO and indices bound: centre and radius its bounding
   sphere in the world. */
void nw_pcshadow_receive_scene(const struct NwCmd *c, const float lv[16], const float centre[3], float radius,
                               int count, const void *first);
void nw_pcshadow_shutdown(void);

#endif
