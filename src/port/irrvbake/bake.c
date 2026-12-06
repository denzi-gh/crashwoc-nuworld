/* NuIrrvBake (nuirrvbake.h): the triangles, their bounding volume hierarchy, the rays and the probes. */
#include "port/irrvbake/nuirrvbake.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LEAF_MAX = 4, STACK = 64 };

static const float GAMMA = 2.2f;
static const float GOLDEN_ANGLE = 2.39996322972865332f;
static const float PI = 3.14159265358979323846f;

typedef struct Tri {
    float v0[3], e1[3], e2[3]; /* a corner and its two edges */
    float col[3][3];           /* the radiance each corner shows, linear */
    float nrm[3][3];           /* each corner's normal: the front of the surface */
} Tri;

typedef struct Node {
    float lo[3], hi[3];
    uint32_t start, count; /* a leaf: count triangles from start in order; otherwise children at start, start + 1 */
} Node;

struct NUIRRVBAKE_s {
    NUIRRVBAKEINFO_s info;
    Tri *tris;
    uint32_t *order; /* the triangles in the leaves' order */
    Node *nodes;
    uint32_t node_count;
    float (*dirs)[3];
    uint32_t rays;
    float sky[3];
    NuIrrvBakeSky sky_at, sun_at;
    NuIrrvBakeWeights sky_weights, sun_weights; /* the same two as sums of the sky's colours; NULL: no responses */
    void *sky_user;
    float (*sun_dirs)[3];  /* the sun's own rays: the disc's, then the halo's */
    uint32_t sun_rays[2];
    double sun_weight[2];  /* each ray's share of the sphere: its solid angle over 4 pi */
    float bias; /* how far from the probe a ray starts counting hits */
};

/* Display to linear, as pctone.glsl's pc_decode: past 1 the excess is intensity and stays linear. */
static void decode(float c[3])
{
    float m = fmaxf(fmaxf(c[0], c[1]), fmaxf(c[2], 1.0f));
    for (int k = 0; k < 3; k++) {
        c[k] = powf(fmaxf(c[k] / m, 0.0f), GAMMA) * m;
    }
}

static void cross(const float a[3], const float b[3], float out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static float dot(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static void normalise(float v[3])
{
    float l = sqrtf(dot(v, v));
    if (l > 0.0f) {
        v[0] /= l, v[1] /= l, v[2] /= l;
    }
}

/* -- The materials' mean texel ------------------------------------------------------------------------------------ */

static void rgb565(uint16_t c, float out[3])
{
    out[0] = (float)((c >> 11) & 31) / 31.0f;
    out[1] = (float)((c >> 5) & 63) / 63.0f;
    out[2] = (float)(c & 31) / 31.0f;
}

/* The colour part of a BC1 or BC3 block: the sum of its 16 texels, linear, weighted by their alpha (BC1's punched
   texels weigh 0), and that weight. */
static void bc_block(const uint8_t *b, bool bc1, const float alpha[16], double sum[3], double *weight)
{
    uint16_t c0 = (uint16_t)(b[0] | b[1] << 8), c1 = (uint16_t)(b[2] | b[3] << 8);
    float pal[4][3], pa[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    rgb565(c0, pal[0]);
    rgb565(c1, pal[1]);
    for (int k = 0; k < 3; k++) {
        if (!bc1 || c0 > c1) {
            pal[2][k] = (2.0f * pal[0][k] + pal[1][k]) / 3.0f;
            pal[3][k] = (pal[0][k] + 2.0f * pal[1][k]) / 3.0f;
        } else {
            pal[2][k] = (pal[0][k] + pal[1][k]) / 2.0f;
            pal[3][k] = 0.0f;
            pa[3] = 0.0f;
        }
    }
    for (int i = 0; i < 4; i++) {
        decode(pal[i]);
    }
    uint32_t bits = (uint32_t)b[4] | (uint32_t)b[5] << 8 | (uint32_t)b[6] << 16 | (uint32_t)b[7] << 24;
    for (int t = 0; t < 16; t++) {
        int i = (bits >> (2 * t)) & 3;
        float a = pa[i] * (alpha ? alpha[t] : 1.0f);
        for (int k = 0; k < 3; k++) {
            sum[k] += a * pal[i][k];
        }
        *weight += a;
    }
}

static void bc3_alpha(const uint8_t *b, float out[16])
{
    float a0 = b[0] / 255.0f, a1 = b[1] / 255.0f, pal[8];
    pal[0] = a0;
    pal[1] = a1;
    for (int i = 2; i < 8; i++) {
        if (b[0] > b[1]) {
            pal[i] = ((float)(8 - i) * a0 + (float)(i - 1) * a1) / 7.0f;
        } else if (i < 6) {
            pal[i] = ((float)(6 - i) * a0 + (float)(i - 1) * a1) / 5.0f;
        } else {
            pal[i] = i == 6 ? 0.0f : 1.0f;
        }
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) {
        bits |= (uint64_t)b[2 + i] << (8 * i);
    }
    for (int t = 0; t < 16; t++) {
        out[t] = pal[(bits >> (3 * t)) & 7];
    }
}

/* A texture's mean colour, linear, weighted by alpha (a cut-out's holes do not count); false for what this does not
   read. The largest level only. */
static bool texture_mean(const NUGSCNPCTEXTURE_s *t, float out[3])
{
    double sum[3] = { 0 }, weight = 0.0;
    uint32_t w = t->width, h = t->height;
    if (t->flags & NUGSCNPC_TEX_CUBE || !t->data || w == 0 || h == 0) {
        return false;
    }
    switch (t->format) {
    case NUGSCNPC_FMT_RGBA8:
    case NUGSCNPC_FMT_RGBA16F:
        for (uint32_t i = 0; i < w * h; i++) {
            float c[4];
            if (t->format == NUGSCNPC_FMT_RGBA8) {
                for (int k = 0; k < 4; k++) {
                    c[k] = t->data[4 * i + k] / 255.0f;
                }
                c[3] = fminf(c[3] * t->alpha_scale, 1.0f);
            } else {
                for (int k = 0; k < 4; k++) {
                    uint16_t bits;
                    memcpy(&bits, t->data + 8 * i + 2 * k, 2);
                    c[k] = NuGScnPCHalf(bits);
                }
                c[3] = fminf(fmaxf(c[3], 0.0f), 1.0f);
            }
            decode(c);
            for (int k = 0; k < 3; k++) {
                sum[k] += c[3] * c[k];
            }
            weight += c[3];
        }
        break;
    case NUGSCNPC_FMT_BC1:
    case NUGSCNPC_FMT_BC3: {
        bool bc1 = t->format == NUGSCNPC_FMT_BC1;
        uint32_t blocks = ((w + 3) / 4) * ((h + 3) / 4), stride = bc1 ? 8 : 16;
        for (uint32_t i = 0; i < blocks; i++) {
            const uint8_t *b = t->data + (size_t)i * stride;
            float alpha[16];
            if (!bc1) {
                bc3_alpha(b, alpha);
            }
            bc_block(bc1 ? b : b + 8, bc1, bc1 ? NULL : alpha, sum, &weight);
        }
        break;
    }
    default:
        return false;
    }
    for (int k = 0; k < 3; k++) {
        out[k] = weight > 0.0 ? (float)(sum[k] / weight) : 0.0f;
    }
    return true;
}

/* -- Gathering the triangles -------------------------------------------------------------------------------------- */

static bool read_vec(const NUGSCNPCMESH_s *m, const NUGSCNPCFORMAT_s *f, const NUGSCNPCELEMENT_s *e, uint32_t v,
                     float out[4])
{
    if (!e || !m->stream[e->stream]) {
        return false;
    }
    const uint8_t *p = m->stream[e->stream] + (size_t)v * f->stride[e->stream] + e->offset;
    out[3] = 1.0f;
    switch (e->type) {
    case NUGSCNPC_F32X3:
        memcpy(out, p, 12);
        return true;
    case NUGSCNPC_F32X4:
        memcpy(out, p, 16);
        return true;
    case NUGSCNPC_F16X4:
        for (int k = 0; k < 4; k++) {
            uint16_t bits;
            memcpy(&bits, p + 2 * k, 2);
            out[k] = NuGScnPCHalf(bits);
        }
        return true;
    case NUGSCNPC_UNORM8X4:
        for (int k = 0; k < 4; k++) {
            out[k] = p[k] / 255.0f;
        }
        return true;
    case NUGSCNPC_SNORM16X2_OCT: {
        int16_t s[2];
        memcpy(s, p, 4);
        float x = fmaxf(s[0] / 32767.0f, -1.0f), y = fmaxf(s[1] / 32767.0f, -1.0f), z = 1.0f - fabsf(x) - fabsf(y);
        if (z < 0.0f) {
            float ox = x;
            x = (1.0f - fabsf(y)) * (x >= 0.0f ? 1.0f : -1.0f);
            y = (1.0f - fabsf(ox)) * (y >= 0.0f ? 1.0f : -1.0f);
        }
        out[0] = x, out[1] = y, out[2] = z;
        normalise(out);
        return true;
    }
    default:
        return false;
    }
}

static void to_world(const float m[12], const float p[3], float w, float out[3])
{
    for (int k = 0; k < 3; k++) {
        out[k] = p[0] * m[k] + p[1] * m[3 + k] + p[2] * m[6 + k] + w * m[9 + k];
    }
}

typedef struct Gather {
    Tri *tris;
    uint32_t count, cap;
    float lo[3], hi[3];
} Gather;

static bool push(Gather *g, const Tri *t)
{
    if (g->count == g->cap) {
        uint32_t cap = g->cap ? g->cap * 2 : 4096;
        Tri *n = realloc(g->tris, (size_t)cap * sizeof(Tri));
        if (!n) {
            return false;
        }
        g->tris = n;
        g->cap = cap;
    }
    g->tris[g->count++] = *t;
    return true;
}

/* The world matrix's normal part, the inverse transpose of its 3 x 3 (skewed instances exist). */
static void normal_matrix(const float m[12], float out[9])
{
    float a[3] = { m[0], m[1], m[2] }, b[3] = { m[3], m[4], m[5] }, c[3] = { m[6], m[7], m[8] };
    float bc[3], ca[3], ab[3];
    cross(b, c, bc);
    cross(c, a, ca);
    cross(a, b, ab);
    float det = dot(a, bc);
    float s = fabsf(det) > 1e-20f ? 1.0f / det : 0.0f;
    for (int k = 0; k < 3; k++) {
        out[k] = bc[k] * s, out[3 + k] = ca[k] * s, out[6 + k] = ab[k] * s;
    }
}

static bool gather_mesh(Gather *g, const NUGSCNPC_s *s, const NUGSCNPCMESH_s *m, const float world[12],
                        const float (*means)[3], uint32_t *skipped)
{
    const NUGSCNPCMATERIAL_s *mat = &s->materials[m->material];
    if (mat->alpha != NUGSCNPC_OPAQUE) {
        return true; /* glass, water, glows: light passes */
    }
    const NUGSCNPCFORMAT_s *f = &s->formats[m->format];
    const NUGSCNPCELEMENT_s *pe = NuGScnPCElement(f, NUGSCNPC_USE_POSITION);
    const NUGSCNPCELEMENT_s *ne = NuGScnPCElement(f, NUGSCNPC_USE_NORMAL);
    const NUGSCNPCELEMENT_s *ce = NuGScnPCElement(f, NUGSCNPC_USE_COLOUR);
    float texel[3] = { 128.0f / 255.0f, 128.0f / 255.0f, 128.0f / 255.0f }; /* untextured: 0x80 shows as mid grey */
    bool linear = s->colour == NUGSCNPC_COLOUR_LINEAR; /* the vertex colours' encoding */
    decode(texel);
    uint32_t tex = mat->tex[NUGSCNPC_TEX_BASE];
    if (tex != NUGSCNPC_NONE) {
        memcpy(texel, means[tex], sizeof(texel));
        if (means[tex][0] < 0.0f) {
            texel[0] = texel[1] = texel[2] = 0.218f; /* mid grey, linear */
            (*skipped)++;
        }
    }
    float nm[9];
    normal_matrix(world, nm);
    for (uint32_t i = 0; i + 2 < m->indices; i += 3) {
        Tri t;
        float p[3][3];
        bool normals = true;
        for (int c = 0; c < 3; c++) {
            uint32_t v;
            if (m->index_size == 2) {
                uint16_t x;
                memcpy(&x, (const uint8_t *)m->index_data + 2 * (size_t)(i + c), 2);
                v = x;
            } else {
                memcpy(&v, (const uint8_t *)m->index_data + 4 * (size_t)(i + c), 4);
            }
            if (v >= m->vertices) {
                return true; /* the reader refuses these; nothing to trust */
            }
            float pos[4], col[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, n[4];
            if (!read_vec(m, f, pe, v, pos)) {
                return true;
            }
            to_world(world, pos, 1.0f, p[c]);
            read_vec(m, f, ce, v, col);
            if (!linear) {
                decode(col);
            }
            for (int k = 0; k < 3; k++) {
                t.col[c][k] = fmaxf(col[k], 0.0f) * texel[k];
            }
            if (ne && read_vec(m, f, ne, v, n) && !(m->flags & NUGSCNPC_MESH_COMPUTED_NORMALS)) {
                to_world(nm, n, 0.0f, t.nrm[c]);
                normalise(t.nrm[c]);
            } else {
                normals = false;
            }
        }
        for (int k = 0; k < 3; k++) {
            t.v0[k] = p[0][k];
            t.e1[k] = p[1][k] - p[0][k];
            t.e2[k] = p[2][k] - p[0][k];
        }
        float face[3];
        cross(t.e1, t.e2, face);
        if (dot(face, face) < 1e-20f) {
            continue; /* degenerate */
        }
        if (!normals) {
            /* The winding's front (counter-clockwise), the best there is without the file's normals. */
            normalise(face);
            for (int c = 0; c < 3; c++) {
                memcpy(t.nrm[c], face, sizeof(face));
            }
        }
        if (!push(g, &t)) {
            return false;
        }
        for (int c = 0; c < 3; c++) {
            for (int k = 0; k < 3; k++) {
                g->lo[k] = fminf(g->lo[k], p[c][k]);
                g->hi[k] = fmaxf(g->hi[k], p[c][k]);
            }
        }
    }
    return true;
}

/* -- The hierarchy ------------------------------------------------------------------------------------------------ */

typedef struct Build {
    const Tri *tris;
    uint32_t *order;
    float (*centre)[3];
    Node *nodes;
    uint32_t count;
} Build;

static void bounds(const Build *b, uint32_t start, uint32_t n, float lo[3], float hi[3])
{
    for (int k = 0; k < 3; k++) {
        lo[k] = FLT_MAX, hi[k] = -FLT_MAX;
    }
    for (uint32_t i = start; i < start + n; i++) {
        const Tri *t = &b->tris[b->order[i]];
        for (int k = 0; k < 3; k++) {
            float a = t->v0[k], c1 = a + t->e1[k], c2 = a + t->e2[k];
            lo[k] = fminf(lo[k], fminf(a, fminf(c1, c2)));
            hi[k] = fmaxf(hi[k], fmaxf(a, fmaxf(c1, c2)));
        }
    }
}

/* Puts the k-th smallest centre along axis at order[k], smaller ones before it, bigger after (quickselect). */
static void select_kth(const Build *b, int64_t lo, int64_t hi, int64_t k, int axis)
{
    uint32_t *o = b->order;
    while (hi > lo + 1) {
        float pivot = b->centre[o[lo + (hi - lo) / 2]][axis];
        int64_t i = lo, j = hi - 1;
        while (i <= j) {
            while (b->centre[o[i]][axis] < pivot) {
                i++;
            }
            while (b->centre[o[j]][axis] > pivot) {
                j--;
            }
            if (i <= j) {
                uint32_t x = o[i];
                o[i] = o[j];
                o[j] = x;
                i++;
                j--;
            }
        }
        if (k <= j) {
            hi = j + 1;
        } else if (k >= i) {
            lo = i;
        } else {
            return;
        }
    }
}

static void build(Build *b, uint32_t index, uint32_t start, uint32_t n)
{
    Node *node = &b->nodes[index];
    bounds(b, start, n, node->lo, node->hi);
    if (n <= LEAF_MAX) {
        node->start = start;
        node->count = n;
        return;
    }
    float clo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, chi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (uint32_t i = start; i < start + n; i++) {
        for (int k = 0; k < 3; k++) {
            clo[k] = fminf(clo[k], b->centre[b->order[i]][k]);
            chi[k] = fmaxf(chi[k], b->centre[b->order[i]][k]);
        }
    }
    int axis = 0;
    for (int k = 1; k < 3; k++) {
        if (chi[k] - clo[k] > chi[axis] - clo[axis]) {
            axis = k;
        }
    }
    uint32_t half = n / 2;
    select_kth(b, start, start + n, start + half, axis);
    uint32_t left = b->count;
    b->count += 2;
    node->start = left;
    node->count = 0;
    build(b, left, start, half);
    build(b, left + 1, start + half, n - half);
}

/* -- Rays --------------------------------------------------------------------------------------------------------- */

static bool box_hit(const Node *n, const float o[3], const float inv[3], float best)
{
    float t0 = 0.0f, t1 = best;
    for (int k = 0; k < 3; k++) {
        float a = (n->lo[k] - o[k]) * inv[k], c = (n->hi[k] - o[k]) * inv[k];
        if (a > c) {
            float x = a;
            a = c;
            c = x;
        }
        t0 = fmaxf(t0, a);
        t1 = fminf(t1, c);
        if (t0 > t1) {
            return false;
        }
    }
    return true;
}

/* What a ray ends on: false when on nothing, and then out is not written. */
static bool surface(const NUIRRVBAKE_s *bake, const float from[3], const float dir[3], float out[3], bool *back)
{
    float inv[3];
    for (int k = 0; k < 3; k++) {
        inv[k] = 1.0f / (fabsf(dir[k]) > 1e-20f ? dir[k] : (dir[k] < 0.0f ? -1e-20f : 1e-20f));
    }
    float best = FLT_MAX, bu = 0.0f, bv = 0.0f;
    uint32_t hit = UINT32_MAX;
    uint32_t stack[STACK], top = 0;
    if (bake->node_count) {
        stack[top++] = 0;
    }
    while (top) {
        const Node *n = &bake->nodes[stack[--top]];
        if (!box_hit(n, from, inv, best)) {
            continue;
        }
        if (n->count == 0) {
            if (top + 2 <= STACK) {
                stack[top++] = n->start + 1;
                stack[top++] = n->start;
            }
            continue;
        }
        for (uint32_t i = n->start; i < n->start + n->count; i++) {
            const Tri *t = &bake->tris[bake->order[i]];
            float p[3], q[3], s[3];
            cross(dir, t->e2, p);
            float det = dot(t->e1, p);
            if (fabsf(det) < 1e-12f) {
                continue;
            }
            float id = 1.0f / det;
            for (int k = 0; k < 3; k++) {
                s[k] = from[k] - t->v0[k];
            }
            float u = dot(s, p) * id;
            if (u < 0.0f || u > 1.0f) {
                continue;
            }
            cross(s, t->e1, q);
            float v = dot(dir, q) * id;
            if (v < 0.0f || u + v > 1.0f) {
                continue;
            }
            float d = dot(t->e2, q) * id;
            if (d > bake->bias && d < best) {
                best = d, bu = u, bv = v, hit = bake->order[i];
            }
        }
    }
    if (hit == UINT32_MAX) {
        *back = false;
        return false;
    }
    const Tri *t = &bake->tris[hit];
    float w0 = 1.0f - bu - bv, n[3];
    for (int k = 0; k < 3; k++) {
        out[k] = w0 * t->col[0][k] + bu * t->col[1][k] + bv * t->col[2][k];
        n[k] = w0 * t->nrm[0][k] + bu * t->nrm[1][k] + bv * t->nrm[2][k];
    }
    *back = dot(n, dir) > 0.0f;
    return true;
}

void NuIrrvBakeTrace(const NUIRRVBAKE_s *bake, const float from[3], const float dir[3], float out[3], bool *back)
{
    if (surface(bake, from, dir, out, back)) {
        return;
    }
    if (bake->sky_at) {
        bake->sky_at(bake->sky_user, dir, out);
    } else {
        memcpy(out, bake->sky, 3 * sizeof(float));
    }
}

void NuIrrvBakeProbes(const NUIRRVBAKE_s *bake, uint32_t first, uint32_t count, float (*out)[16])
{
    NuIrrvBakeResponses(bake, first, count, out, NULL);
}

/* One ray's share of a probe's responses: each colour's weight, and the weight along the ray. */
static void respond(double ra[NUIRRVBAKE_TERMS], double rb[3][NUIRRVBAKE_TERMS], const float w[NUIRRVBAKE_TERMS],
                    const float d[3], double share)
{
    for (int t = 0; t < NUIRRVBAKE_TERMS; t++) {
        ra[t] += share * w[t];
        for (int axis = 0; axis < 3; axis++) {
            rb[axis][t] += share * w[t] * d[axis];
        }
    }
}

void NuIrrvBakeResponses(const NUIRRVBAKE_s *bake, uint32_t first, uint32_t count, float (*out)[16],
                         float (*responses)[16])
{
    const NUIRRVBAKEINFO_s *in = &bake->info;
    const bool respond_sky = responses && bake->sky_weights;
    for (uint32_t r = 0; r < count; r++) {
        uint32_t i = first + r;
        uint32_t x = i % in->n[0], y = (i / in->n[0]) % in->n[1], z = i / (in->n[0] * in->n[1]);
        float p[3] = { in->origin[0] + (float)x * in->cell, in->origin[1] + (float)y * in->cell,
                       in->origin[2] + (float)z * in->cell };
        double a[3] = { 0 }, b[3][3] = { { 0 } };
        double ra[NUIRRVBAKE_TERMS] = { 0 }, rb[3][NUIRRVBAKE_TERMS] = { { 0 } };
        uint32_t backs = 0;
        for (uint32_t k = 0; k < bake->rays; k++) {
            const float *d = bake->dirs[k];
            float l[3];
            bool back;
            if (!surface(bake, p, d, l, &back)) {
                if (bake->sky_at) {
                    bake->sky_at(bake->sky_user, d, l);
                } else {
                    memcpy(l, bake->sky, sizeof(l));
                }
                if (respond_sky) {
                    float w[NUIRRVBAKE_TERMS] = { 0 };
                    bake->sky_weights(bake->sky_user, d, w);
                    respond(ra, rb, w, d, 1.0);
                }
            }
            backs += back;
            for (int c = 0; c < 3; c++) {
                a[c] += l[c];
                for (int axis = 0; axis < 3; axis++) {
                    b[axis][c] += (double)l[c] * d[axis];
                }
            }
        }
        for (int c = 0; c < 3; c++) {
            a[c] /= bake->rays;
            for (int axis = 0; axis < 3; axis++) {
                b[axis][c] /= bake->rays;
            }
        }
        for (int t = 0; t < NUIRRVBAKE_TERMS; t++) {
            ra[t] /= bake->rays;
            for (int axis = 0; axis < 3; axis++) {
                rb[axis][t] /= bake->rays;
            }
        }
        /* The sun, where nothing stands between it and the probe: each of its rays is its share of the sphere. They
           say nothing of the probe being inside geometry: the rays above have. */
        for (uint32_t k = 0; k < bake->sun_rays[0] + bake->sun_rays[1]; k++) {
            const float *d = bake->sun_dirs[k];
            float l[3];
            bool behind;
            if (surface(bake, p, d, l, &behind)) {
                continue;
            }
            bake->sun_at(bake->sky_user, d, l);
            const double weight = bake->sun_weight[k >= bake->sun_rays[0]];
            if (respond_sky) {
                float w[NUIRRVBAKE_TERMS] = { 0 };
                bake->sun_weights(bake->sky_user, d, w);
                respond(ra, rb, w, d, weight);
            }
            for (int c = 0; c < 3; c++) {
                a[c] += weight * l[c];
                for (int axis = 0; axis < 3; axis++) {
                    b[axis][c] += weight * l[c] * d[axis];
                }
            }
        }
        /* Cosine-convolved first-order harmonics over the rays, divided by pi: a = mean, b = 2 x mean(L d). */
        float back = (float)backs / (float)bake->rays;
        /* Inside geometry, or under it: a probe below an open floor sees half its rays end on the floor's back. All of
           it up to 10% back, none from 35%; thin two-sided things (fences, leaves) stay well under that. */
        float w = fminf(fmaxf((0.35f - back) / 0.25f, 0.0f), 1.0f);
        float *row = out[r];
        memset(row, 0, 16 * sizeof(float));
        for (int c = 0; c < 3; c++) {
            row[c] = w * (float)a[c];
            for (int axis = 0; axis < 3; axis++) {
                row[4 * (axis + 1) + c] = w * (float)(2.0 * b[axis][c]);
            }
        }
        row[3] = w;
        if (responses) {
            /* Each colour's four floats, as the probe's own: its mean, and twice its mean along each axis. */
            float *to = responses[r];
            for (int t = 0; t < NUIRRVBAKE_TERMS; t++) {
                to[4 * t] = w * (float)ra[t];
                for (int axis = 0; axis < 3; axis++) {
                    to[4 * t + 1 + axis] = w * (float)(2.0 * rb[axis][t]);
                }
            }
        }
    }
}

/* -- Beginning and end -------------------------------------------------------------------------------------------- */

/* The sun's rays: a spiral of equal solid angles over the disc, another over the halo's ring, the same for every
   probe. A ring of no width (no halo) gets no rays. */
static bool sun_rays(NUIRRVBAKE_s *bake, const NUIRRVBAKEOPTIONS_s *o)
{
    const double cos_disc = cos((double)o->sun_disc), cos_halo = cos((double)o->sun_halo);
    const bool halo = o->sun_halo > o->sun_disc;
    bake->sun_rays[0] = halo ? o->sun_rays / 2 : o->sun_rays;
    bake->sun_rays[1] = o->sun_rays - bake->sun_rays[0];
    bake->sun_weight[0] = 0.5 * (1.0 - cos_disc) / bake->sun_rays[0]; /* 2 pi (1 - cos) over 4 pi, over the rays */
    bake->sun_weight[1] = halo ? 0.5 * (cos_disc - cos_halo) / bake->sun_rays[1] : 0.0;
    bake->sun_dirs = malloc((size_t)o->sun_rays * sizeof(*bake->sun_dirs));
    if (!bake->sun_dirs) {
        return false;
    }
    /* Two axes across the sun's direction. */
    const float *n = o->sun_dir;
    float t[3] = { 0 }, u[3], v[3];
    t[fabsf(n[0]) < 0.6f ? 0 : 1] = 1.0f;
    cross(t, n, u);
    const float length = sqrtf(dot(u, u));
    for (int k = 0; k < 3; k++) {
        u[k] /= length;
    }
    cross(n, u, v);
    for (uint32_t k = 0; k < o->sun_rays; k++) {
        const bool ring = k >= bake->sun_rays[0];
        const uint32_t i = ring ? k - bake->sun_rays[0] : k, count = bake->sun_rays[ring];
        const double from = ring ? cos_disc : 1.0, to = ring ? cos_halo : cos_disc;
        const double c = from + (to - from) * (((double)i + 0.5) / count), r = sqrt(fmax(1.0 - c * c, 0.0));
        const double phi = (double)GOLDEN_ANGLE * i;
        for (int axis = 0; axis < 3; axis++) {
            bake->sun_dirs[k][axis] = (float)(c * n[axis] + r * (cos(phi) * u[axis] + sin(phi) * v[axis]));
        }
    }
    bake->sun_at = o->sun_at;
    return true;
}

static void fail(char *error, size_t size, const char *what)
{
    if (error && size) {
        snprintf(error, size, "%s", what);
    }
}

/* A nonzero extent needs at least three probes; a flat axis needs two.
   Keep the existing float growth for normal inputs, without overflowing
   dimension casts/products or growing forever for an impossible budget. */
static bool grid(NUIRRVBAKEINFO_s *in, const float lo[3], const float hi[3], float cell,
                 uint32_t max_probes, char *error, size_t size)
{
    float span[3];
    uint32_t minimum = 1;
    for (int k = 0; k < 3; k++) {
        span[k] = hi[k] - lo[k];
        if (!isfinite(lo[k]) || !isfinite(hi[k]) || !isfinite(span[k]) || span[k] < 0.0f) {
            fail(error, size, "scene bounds must be finite and representable");
            return false;
        }
        minimum *= span[k] > 0.0f ? 3 : 2;
    }
    if (max_probes < minimum) {
        if (error && size) {
            snprintf(error, size, "max_probes %u is too small: this scene needs at least %u probes",
                     max_probes, minimum);
        }
        return false;
    }
    for (;;) {
        uint32_t total = 1;
        bool fits = true;
        for (int k = 0; k < 3; k++) {
            float cells = ceilf(span[k] / cell);
            /* Positive extents still need one cell if the division underflows. */
            cells = fmaxf(cells, span[k] > 0.0f ? 1.0f : 0.0f);
            if (!isfinite(cells) || cells > (float)(max_probes - 2)) {
                fits = false;
                break;
            }
            in->n[k] = (uint32_t)cells + 2;
            if (total > max_probes / in->n[k]) {
                fits = false;
                break;
            }
            total *= in->n[k];
        }
        if (fits) {
            in->probes = total;
            break;
        }
        float next = cell * 1.05f;
        if (next == cell) {
            next = nextafterf(cell, INFINITY);
        }
        if (!isfinite(next) || next <= cell) {
            fail(error, size, "probe grid cell growth exceeds the finite float range");
            return false;
        }
        cell = next;
    }
    in->cell = cell;
    for (int k = 0; k < 3; k++) {
        in->origin[k] = lo[k] - 0.5f * cell;
        /* Probe evaluation multiplies in float before adding the origin. */
        double offset = (double)(in->n[k] - 1) * cell;
        double last = (double)in->origin[k] + offset;
        if (!isfinite(in->origin[k]) || offset > FLT_MAX || !isfinite(last) || fabs(last) > FLT_MAX) {
            fail(error, size, "probe grid bounds exceed the finite float range");
            return false;
        }
    }
    return true;
}

NUIRRVBAKE_s *NuIrrvBakeBegin(const NUGSCNPC_s *s, const NUIRRVBAKEOPTIONS_s *opt, char *error, size_t size)
{
    NUIRRVBAKEOPTIONS_s o = *opt;
    if (!isfinite(o.cell) || o.cell < 0.0f) {
        fail(error, size, "cell must be finite and above 0, or 0 for the default");
        return NULL;
    }
    o.cell = o.cell ? o.cell : 2.0f;
    o.rays = o.rays ? o.rays : 256;
    o.max_probes = o.max_probes ? o.max_probes : 1u << 18;
    if (o.sun_at) {
        float length = sqrtf(o.sun_dir[0] * o.sun_dir[0] + o.sun_dir[1] * o.sun_dir[1] + o.sun_dir[2] * o.sun_dir[2]);
        if (!o.sky_at || !(fabsf(length - 1.0f) <= 1e-3f) || !(o.sun_disc > 0.0f) || !(o.sun_halo >= o.sun_disc) ||
            !(o.sun_halo < PI)) {
            fail(error, size, "the sun needs a sky, a direction of length 1 and a disc inside its halo");
            return NULL;
        }
        o.sun_rays = o.sun_rays ? o.sun_rays : 128;
        if (o.sun_rays < 2 || o.sun_rays > 1u << 16) {
            fail(error, size, "sun_rays is 2 to 65536");
            return NULL;
        }
    }
    if (o.sky_weights ? !o.sky_at || !o.sun_weights != !o.sun_at : o.sun_weights != NULL) {
        fail(error, size, "the sky as a sum needs the sky itself, and the sun as a sum whenever there is a sun");
        return NULL;
    }
    if (o.max_probes > NUIRRVBAKE_MAX_PROBES) {
        o.max_probes = NUIRRVBAKE_MAX_PROBES;
    }
    float (*means)[3] = calloc(s->texture_count ? s->texture_count : 1, sizeof(*means));
    NUIRRVBAKE_s *bake = calloc(1, sizeof(*bake));
    Gather g = { .lo = { FLT_MAX, FLT_MAX, FLT_MAX }, .hi = { -FLT_MAX, -FLT_MAX, -FLT_MAX } };
    if (!means || !bake) {
        free(means);
        free(bake);
        fail(error, size, "out of memory");
        return NULL;
    }
    for (uint32_t i = 0; i < s->texture_count; i++) {
        /* Textures are display-encoded colour in every scene (as glTF's base colour): texture_mean decodes. */
        if (!texture_mean(&s->textures[i], means[i])) {
            means[i][0] = -1.0f;
        }
    }
    bool ok = true;
    for (uint32_t n = 0; n < s->node_count && ok; n++) {
        const NUGSCNPCNODE_s *node = &s->nodes[n];
        if (node->object == NUGSCNPC_NONE || !(node->flags & NUGSCNPC_NODE_VISIBLE) ||
            (node->flags & NUGSCNPC_NODE_SKY)) {
            continue;
        }
        float world[12];
        NuGScnPCNodeWorld(s, n, NULL, world);
        const NUGSCNPCOBJECT_s *obj = &s->objects[node->object];
        for (uint32_t m = obj->first_mesh; m < obj->first_mesh + obj->meshes && ok; m++) {
            ok = gather_mesh(&g, s, &s->meshes[m], world, (const float (*)[3])means, &bake->info.skipped_textures);
        }
    }
    free(means);
    if (!ok || g.count == 0) {
        free(g.tris);
        free(bake);
        fail(error, size, ok ? "the scene has no opaque triangles to bake against" : "out of memory");
        return NULL;
    }
    bake->tris = g.tris;
    bake->info.triangles = g.count;

    /* The grid: probes half a cell outside the geometry's box on every side, widened until they fit. */
    NUIRRVBAKEINFO_s *in = &bake->info;
    if (!grid(in, g.lo, g.hi, o.cell, o.max_probes, error, size)) {
        NuIrrvBakeEnd(bake);
        return NULL;
    }
    int converted = o.converted >= 0 ? o.converted : s->origin == NUGSCNPC_ORIGIN_CONVERTED;
    in->flags = converted ? 1u : 0u;

    float diag = sqrtf((g.hi[0] - g.lo[0]) * (g.hi[0] - g.lo[0]) + (g.hi[1] - g.lo[1]) * (g.hi[1] - g.lo[1]) +
                       (g.hi[2] - g.lo[2]) * (g.hi[2] - g.lo[2]));
    if (!isfinite(diag)) {
        fail(error, size, "scene extent is too large to bake");
        NuIrrvBakeEnd(bake);
        return NULL;
    }
    bake->bias = fmaxf(diag * 1e-6f, 1e-5f);
    memcpy(bake->sky, o.sky, sizeof(bake->sky));
    if (s->colour != NUGSCNPC_COLOUR_LINEAR) {
        decode(bake->sky);
    }
    bake->sky_at = o.sky_at;
    bake->sky_user = o.sky_user;
    bake->sky_weights = o.sky_weights;
    bake->sun_weights = o.sun_weights;
    in->responses = o.sky_weights != NULL;
    if (o.sun_at && !sun_rays(bake, &o)) {
        NuIrrvBakeEnd(bake);
        fail(error, size, "out of memory");
        return NULL;
    }

    /* The rays: a Fibonacci sphere, the same for every probe. */
    bake->rays = o.rays;
    bake->dirs = malloc((size_t)o.rays * sizeof(*bake->dirs));
    bake->order = malloc((size_t)g.count * sizeof(uint32_t));
    bake->nodes = malloc((size_t)g.count * 2 * sizeof(Node));
    float (*centre)[3] = malloc((size_t)g.count * sizeof(*centre));
    if (!bake->dirs || !bake->order || !bake->nodes || !centre) {
        free(centre);
        NuIrrvBakeEnd(bake);
        fail(error, size, "out of memory");
        return NULL;
    }
    for (uint32_t k = 0; k < o.rays; k++) {
        float y = 1.0f - (2.0f * (float)k + 1.0f) / (float)o.rays, r = sqrtf(fmaxf(1.0f - y * y, 0.0f));
        float phi = GOLDEN_ANGLE * (float)k;
        bake->dirs[k][0] = r * cosf(phi);
        bake->dirs[k][1] = y;
        bake->dirs[k][2] = r * sinf(phi);
    }
    for (uint32_t i = 0; i < g.count; i++) {
        bake->order[i] = i;
        for (int k = 0; k < 3; k++) {
            centre[i][k] = g.tris[i].v0[k] + (g.tris[i].e1[k] + g.tris[i].e2[k]) / 3.0f;
        }
    }
    Build b = { .tris = g.tris, .order = bake->order, .centre = centre, .nodes = bake->nodes, .count = 1 };
    build(&b, 0, 0, g.count);
    bake->node_count = b.count;
    free(centre);
    return bake;
}

const NUIRRVBAKEINFO_s *NuIrrvBakeInfo(const NUIRRVBAKE_s *bake)
{
    return &bake->info;
}

void NuIrrvBakeEnd(NUIRRVBAKE_s *bake)
{
    if (!bake) {
        return;
    }
    free(bake->tris);
    free(bake->order);
    free(bake->nodes);
    free(bake->dirs);
    free(bake->sun_dirs);
    free(bake);
}

/* -- The file ----------------------------------------------------------------------------------------------------- */

static uint8_t *put32(uint8_t *p, uint32_t v)
{
    for (int k = 0; k < 4; k++) {
        p[k] = (uint8_t)(v >> (8 * k));
    }
    return p + 4;
}

static uint8_t *putf(uint8_t *p, float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    return put32(p, v);
}

static uint8_t *header(uint8_t *p, const char id[4], uint64_t size)
{
    memcpy(p, id, 4);
    p[4] = 1, p[5] = 0, p[6] = 0, p[7] = 0;
    p = put32(p + 8, (uint32_t)size);
    return put32(p, (uint32_t)(size >> 32));
}

size_t NuIrrvBakeWrite(const NUIRRVBAKEINFO_s *in, const float (*probes)[16], uint8_t *out, size_t size)
{
    uint64_t irrv = 8 + 32, irrp = 8 + (uint64_t)in->probes * 64;
    size_t need = (size_t)(16 + irrv + 16 + irrp);
    if (!out || size < need) {
        return need;
    }
    uint8_t *p = header(out, "IRRV", irrv);
    p = put32(p, 1);
    p = put32(p, 32);
    for (int k = 0; k < 3; k++) {
        p = putf(p, in->origin[k]);
    }
    p = putf(p, in->cell);
    for (int k = 0; k < 3; k++) {
        p = put32(p, in->n[k]);
    }
    p = put32(p, in->flags);
    p = header(p, "IRRP", irrp);
    p = put32(p, in->probes);
    p = put32(p, 64);
    for (uint32_t i = 0; i < in->probes; i++) {
        for (int k = 0; k < 16; k++) {
            p = putf(p, probes[i][k]);
        }
    }
    return need;
}

size_t NuIrrvBakeWriteResponses(const NUIRRVBAKEINFO_s *in, const float (*probes)[16],
                                const NUIRRVBAKEMOMENT_s *moment, const float (*responses)[16], uint8_t *out,
                                size_t size)
{
    size_t volume = NuIrrvBakeWrite(in, probes, NULL, 0);
    uint64_t irrm = 8 + 64, irrr = 8 + (uint64_t)in->probes * 64;
    size_t need = (size_t)(volume + 16 + irrm + 16 + irrr);
    if (!out || size < need) {
        return need;
    }
    NuIrrvBakeWrite(in, probes, out, volume);
    uint8_t *p = header(out + volume, "IRRM", irrm);
    p = put32(p, 1);
    p = put32(p, 64);
    for (int t = 0; t < NUIRRVBAKE_TERMS; t++) {
        for (int k = 0; k < 3; k++) {
            p = putf(p, moment->colour[t][k]);
        }
    }
    p = putf(p, moment->power);
    for (int k = 0; k < 3; k++) {
        p = putf(p, moment->sun_dir[k]);
    }
    p = header(p, "IRRR", irrr);
    p = put32(p, in->probes);
    p = put32(p, 64);
    for (uint32_t i = 0; i < in->probes; i++) {
        for (int k = 0; k < 16; k++) {
            p = putf(p, responses[i][k]);
        }
    }
    return need;
}
