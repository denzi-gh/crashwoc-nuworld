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
/* The shadowed point lights' maps. A light looks six ways, along +x, -x, +y, -y, +z and -z (faces 0 to 5), each
   view a little wider than a right angle so the filter's taps stay inside it; a view is a square tile, four to a
   layer of the spot maps' texture, after the spots' layers. A listed point light (NwPcLights.shadow from
   NW_PCSHADOW_SPOTS up) has nw_pcshadow_spot_map give NW_PCSHADOW_SPOT_MAPS plus its place among the lights drawn
   this frame, and the shader's u_spot_vp has that light after the spots' matrices, as nw_pcshadow_point_light
   writes it. pcshadow_point.c: no GL. */
#define NW_PCSHADOW_SPOT_SIZE 1024
#define NW_PCSHADOW_POINT_TILE 512
#define NW_PCSHADOW_POINT_SPREAD 1.04f /* a view's half width at distance 1; pcshadow.glsl has the same */
#define NW_PCSHADOW_POINT_LAYERS ((NW_PCSHADOW_POINT_MAPS * 6 + 3) / 4)
/* World to the clip space of the light's view through `face`, column-major. */
void nw_pcshadow_point_view(const float pos[3], float radius, int face, float out[16]);
/* The tile of the map-th drawn light's face: its layer and its corner in texels. */
void nw_pcshadow_point_tile(int map, int face, int *layer, int *x, int *y);
/* What the shader takes for a drawn light, in a matrix's sixteen floats: its position and reach, then the two terms
   of the depth its views write (at distance d along a view: a + b / d). */
void nw_pcshadow_point_light(const float pos[3], float radius, float out[16]);
/* Whether a sphere in the world may show in the light's view through `face`. */
bool nw_pcshadow_point_reaches(const float pos[3], int face, const float centre[3], float radius);
/* After a legacy draw of the level on the back buffer: darkens it where a moving object shades it. */
/* count < 0: c is a PC model's piece that the model renderer drew from its part; the part is bound and drawn. */
void nw_pcshadow_receive(const struct NwPacket *p, const struct NwCmd *c, int program, const float lv[16],
                         const struct NwVuMaterial *m, int count, const void *first);
/* The same for a PC scene's mesh (gfx/scenepc.c), with its VAO and indices bound: centre and radius its bounding
   sphere in the world. */
void nw_pcshadow_receive_scene(const struct NwCmd *c, const float lv[16], const float centre[3], float radius,
                               int count, const void *first);
void nw_pcshadow_shutdown(void);

#endif
