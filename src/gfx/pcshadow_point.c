/* A shadowed point light's maps (gfx/pcshadow.h): where its six views look and where each lands on the spot maps'
   texture. No GL: pcshadow.c draws with these, pcshadow.glsl's point_visibility reads the same places back, and
   tests/c/test_pclit_gl.c holds the two together. */
#include "gfx/pcshadow.h"

#include <math.h>

#include "gfx/pclit.h"

/* A view's side and up for the way it looks, the spot maps' rule (pcshadow.c, spot_view): side = look x up,
   up = side x look, from the world's y, or its x when the view looks along y. */
static const float faces[6][3][3] = {
    { { 1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 0.0f, 1.0f, 0.0f } },
    { { -1.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, { 0.0f, 1.0f, 0.0f } },
    { { 0.0f, 1.0f, 0.0f }, { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f } },
    { { 0.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f } },
    { { 0.0f, 0.0f, 1.0f }, { -1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } },
    { { 0.0f, 0.0f, -1.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } },
};

/* The depth a distance d along a view has in its map, in -1 to 1, is a + b / d. */
static void depth_terms(float radius, float *a, float *b)
{
    float n = fmaxf(radius * 0.005f, 0.05f), f = fmaxf(radius, n * 2.0f);
    *a = (f + n) / (f - n);
    *b = -2.0f * f * n / (f - n);
}

void nw_pcshadow_point_view(const float pos[3], float radius, int face, float out[16])
{
    const float *f = faces[face][0], *s = faces[face][1], *u = faces[face][2];
    const float t = 1.0f / NW_PCSHADOW_POINT_SPREAD;
    float a, b;
    depth_terms(radius, &a, &b);
    float ex = s[0] * pos[0] + s[1] * pos[1] + s[2] * pos[2];
    float ey = u[0] * pos[0] + u[1] * pos[1] + u[2] * pos[2];
    float ez = f[0] * pos[0] + f[1] * pos[1] + f[2] * pos[2];
    float row[4][4] = {
        { t * s[0], t * s[1], t * s[2], -t * ex },
        { t * u[0], t * u[1], t * u[2], -t * ey },
        { a * f[0], a * f[1], a * f[2], -a * ez + b },
        { f[0], f[1], f[2], -ez },
    };
    for (int c = 0; c < 4; c++) {
        for (int k = 0; k < 4; k++) {
            out[c * 4 + k] = row[k][c];
        }
    }
}

void nw_pcshadow_point_tile(int map, int face, int *layer, int *x, int *y)
{
    int tile = map * 6 + face;
    *layer = NW_PCSHADOW_SPOT_MAPS + tile / 4;
    *x = (tile & 1) * NW_PCSHADOW_POINT_TILE;
    *y = ((tile >> 1) & 1) * NW_PCSHADOW_POINT_TILE;
}

void nw_pcshadow_point_light(const float pos[3], float radius, float out[16])
{
    for (int k = 0; k < 16; k++) {
        out[k] = 0.0f;
    }
    out[0] = pos[0];
    out[1] = pos[1];
    out[2] = pos[2];
    out[3] = radius;
    depth_terms(radius, &out[4], &out[5]);
}

bool nw_pcshadow_point_reaches(const float pos[3], int face, const float centre[3], float radius)
{
    const float *f = faces[face][0], *s = faces[face][1], *u = faces[face][2];
    float d[3] = { centre[0] - pos[0], centre[1] - pos[1], centre[2] - pos[2] };
    float z = d[0] * f[0] + d[1] * f[1] + d[2] * f[2];
    float x = fabsf(d[0] * s[0] + d[1] * s[1] + d[2] * s[2]);
    float y = fabsf(d[0] * u[0] + d[1] * u[1] + d[2] * u[2]);
    /* The view's four sides lean out by the spread: a sphere reaches inside when it is not wholly past one of them
       (their normals are no longer than 1.5, which the radius takes). */
    float reach = radius * 1.5f;
    return z * NW_PCSHADOW_POINT_SPREAD - x >= -reach && z * NW_PCSHADOW_POINT_SPREAD - y >= -reach;
}
