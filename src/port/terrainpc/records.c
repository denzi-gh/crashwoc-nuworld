/* A piece's triangles as the records the game's terrain code takes (docs/ter-pc-spec.md, paragraph 5): a pair or a
   lone triangle, its points, its box, its normals. The arithmetic is done in double in the default floating-point
   environment (round to nearest, tiny numbers kept), whatever the calling thread uses (the game's rounds toward zero
   and treats tiny numbers as zero, as the PS2 does), so that the editor's ter_convert.py, which does the same in
   Python, gives the same bits. */
#include <fenv.h>
#include <math.h>

#include "port/terrainpc/nuterrpc.h"

/* No fused multiply-add: each product and sum rounds on its own, as in Python. */
#pragma STDC FP_CONTRACT OFF

bool NuTerrPCTranslationOnly(const float matrix[16])
{
    static const float identity[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
    return memcmp(matrix, identity, sizeof(identity)) == 0 && matrix[15] == 1.0f;
}

static void normal_nearest(const float a[3], const float b[3], const float c[3], float out[3])
{
    double u[3], v[3];
    for (int k = 0; k < 3; k++) {
        u[k] = (double)c[k] - a[k];
        v[k] = (double)b[k] - a[k];
    }
    double n[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
    double length = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    if (length == 0.0) {
        out[0] = 0.0f, out[1] = 1.0f, out[2] = 0.0f;
        return;
    }
    for (int k = 0; k < 3; k++) {
        out[k] = (float)(n[k] / length);
    }
}

void NuTerrPCNormal(const float a[3], const float b[3], const float c[3], float out[3])
{
    fenv_t saved;
    fegetenv(&saved);
    fesetenv(FE_DFL_ENV);
    normal_nearest(a, b, c, out);
    fesetenv(&saved);
}

/* The point v of the piece: the mesh's, or moved by the matrix when the piece turns or scales. */
static void piece_point(const float v[3], const float m[16], bool moved, float out[3])
{
    for (int k = 0; k < 3; k++) {
        out[k] = moved ? (float)((double)v[0] * m[0 + k] + (double)v[1] * m[4 + k] + (double)v[2] * m[8 + k] +
                                 m[12 + k])
                       : v[k];
    }
}

static void record_box(NUTERRPCRECORD_s *out, int points)
{
    for (int c = 0; c < 3; c++) {
        float lo = out->pnts[0][c], hi = lo;
        for (int k = 1; k < points; k++) {
            lo = NuTerrPCLess(out->pnts[k][c], lo) ? out->pnts[k][c] : lo;
            hi = NuTerrPCLess(hi, out->pnts[k][c]) ? out->pnts[k][c] : hi;
        }
        out->box[2 * c] = lo;
        out->box[2 * c + 1] = hi;
    }
}

static double axis_determinant(const float m[16])
{
    return m[0] * ((double)m[5] * m[10] - (double)m[6] * m[9]) -
           m[1] * ((double)m[4] * m[10] - (double)m[6] * m[8]) +
           m[2] * ((double)m[4] * m[9] - (double)m[5] * m[8]);
}

void NuTerrPCPieceRecord(const NUTERRPC_s *terr, const NUTERRPCPIECE_s *piece, uint32_t record,
                         NUTERRPCRECORD_s *out)
{
    fenv_t saved;
    fegetenv(&saved);
    fesetenv(FE_DFL_ENV);
    const NUTERRPCMESH_s *mesh = &terr->meshes[piece->mesh];
    const float (*verts)[3] = (const float (*)[3])terr->vertices + mesh->first_vertex;
    uint32_t first = mesh->first_triangle + mesh->records[record];
    const NUTERRPCTRIANGLE_s *tri = &terr->triangles[first];
    bool moved = piece->kind == NUTERRPC_STATIC && !NuTerrPCTranslationOnly(piece->matrix);
    bool pair = (tri->flags & NUTERRPC_TRI_PAIR) != 0;
    memset(out, 0, sizeof(*out));
    for (int k = 0; k < 3; k++) {
        piece_point(verts[tri->v[k]], piece->matrix, moved, out->pnts[k]);
    }
    if (pair) {
        piece_point(verts[tri[1].v[0]], piece->matrix, moved, out->pnts[3]);
    }
    const float (*normals)[3] = moved ? NULL : (const float (*)[3])terr->normals;
    if (normals) {
        memcpy(out->norm[0], normals[first], sizeof(out->norm[0]));
    } else {
        normal_nearest(out->pnts[0], out->pnts[1], out->pnts[2], out->norm[0]);
    }
    if (!pair) {
        out->norm[1][1] = NUTERRPC_SINGLE_Y;
    } else if (normals) {
        memcpy(out->norm[1], normals[first + 1], sizeof(out->norm[1]));
    } else {
        normal_nearest(out->pnts[3], out->pnts[2], out->pnts[1], out->norm[1]);
    }
    record_box(out, pair ? 4 : 3);
    out->surface = tri->surface;
    out->layer = tri->layer;
    out->crush = (tri->flags & NUTERRPC_TRI_CRUSH) != 0;
    if (terr->edge_masks && (!moved || axis_determinant(piece->matrix) > 0)) {
        out->has_edges = true;
        out->internal_edges = terr->edge_masks[first];
        if (pair) {
            unsigned second = terr->edge_masks[first + 1];
            out->internal_edges |= ((second & 4) << 1) | ((second & 1) << 4);
            if (!(second & 2)) {
                out->internal_edges &= ~2u;
            }
        }
    }
    fesetenv(&saved);
}
