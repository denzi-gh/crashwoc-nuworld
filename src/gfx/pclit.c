/* The PC path for lit objects (gfx/pclit.h): the meshes the legacy path draws with its TRIC, TRICDV and SKIN
   programs, drawn with native shaders (assets/shaders/pclit.*.glsl). Float colours, RGBA8 textures with their mips and
   the hardware's filtering, GL blending, the alpha test as discard: nothing of the GS's arithmetic. The material is
   read as the game wrote it (numtl's GS registers say which blend and test it means); the lights are NuWorld's. */
#include "gfx/pclit.h"

#include <math.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/mtl.h"
#include "gfx/packet.h"
#include "gfx/pcprog.h"
#include "gfx/pcshadow.h"
#include "gfx/pcvolume.h"
#include "gfx/pcworld.h"
#include "gfx/scenepc.h"
#include "gfx/scenetexture.h"
#include "gfx/vu.h"
#include "platform/log.h"

#ifndef GL_NEAREST_MIPMAP_LINEAR
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#endif
#ifndef GL_LINEAR_MIPMAP_NEAREST
#define GL_LINEAR_MIPMAP_NEAREST 0x2701
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP 0x8513
#endif

/* modelpc.vert.glsl knows them all; pclit.vert.glsl the first three. */
enum { KIND_SKIN, KIND_TRIC, KIND_TRICDV, KIND_UNLIT, KIND_ENV, KIND_ALPHA, KIND_TINT, KIND_NONE };
enum { UNIT_SURFACE = 2, UNIT_LAYERS = 19, UNIT_TEX = 11, UNIT_SHADOW = 12, UNIT_SPOT = 13, UNIT_POOL = 3, UNIT_WEIGHTS = 4, UNIT_DELTAS = 5 };
/* A physical part's: the environment's cubes and the material's maps, on units no other sampler type takes. */
enum { UNIT_PROBE0 = 16, UNIT_PROBE1 = 17, UNIT_IBL = 18, UNIT_MAPS = 20 /* normal, emissive, ORM: 20 to 22 */ };

typedef struct PcProgram {
    GLuint prog;
    GLint lv, kind, diffuse, uvoff, ambient, dir, col, shading, points, point, texmode, atest, joints, blend;
    GLint world, shadow_map, shadow_vp, shadow_sphere, shadow_info;
    GLint cone, point_shadow, spot_map, spot_vp, indirect;
    GLint format, env; /* a PC model's vertices (modelpc.vert.glsl) */
    GLint glass, surface; /* and its glass and target textures */
    GLint uvm, layer, dissolve; /* its animated UVs, its texture's layer, its fade by height */
    GLint pbr, maps, emissive;  /* a physical part: its factors, which maps it has, its emission */
    NwPcEnvLocations env_at;    /* and the environment it reflects */
    NwPcVolumeLocations volume;
    NwPcWorldLocations lights; /* the level's lights in the world (pcworld.glsl) */
    GLint fade;
} PcProgram;

static struct {
    PcProgram program[4]; /* rigid, skinned; then a PC model's parts, rigid and skinned */
    bool tried[4];
    int filter;
    bool alpha_writes;
    /* NUWORLD_PCLIT. -1 not read; 0 none; 1 parity: every lit legacy draw through this path, lit as legacy; 2 chosen:
       every object by the lights chosen at its centre, never the level's in the world (to compare the two). */
    int profile;
} pc = { .alpha_writes = true, .profile = -1 };

static const PcProgram *pclit_program(bool skinned, bool model)
{
    int slot = (int)skinned + 2 * (int)model;
    PcProgram *p = &pc.program[slot];
    if (pc.tried[slot]) {
        return p->prog ? p : NULL;
    }
    pc.tried[slot] = true;
    GLuint prog = nw_pc_program(model ? "modelpc.vert.glsl" : "pclit.vert.glsl", "pclit.frag.glsl",
                                "pcshadow.glsl pcvolume.glsl pctone.glsl pcworld.glsl", skinned);
    if (!prog) {
        return NULL;
    }
    p->prog = prog;
    p->lv = glGetUniformLocation(prog, "u_lv");
    p->kind = glGetUniformLocation(prog, "u_kind");
    p->diffuse = glGetUniformLocation(prog, "u_diffuse");
    p->uvoff = glGetUniformLocation(prog, "u_uvoff");
    p->ambient = glGetUniformLocation(prog, "u_ambient");
    p->dir = glGetUniformLocation(prog, "u_dir");
    p->col = glGetUniformLocation(prog, "u_col");
    p->shading = glGetUniformLocation(prog, "u_shading");
    p->points = glGetUniformLocation(prog, "u_points");
    p->point = glGetUniformLocation(prog, "u_point");
    p->texmode = glGetUniformLocation(prog, "u_texmode");
    p->atest = glGetUniformLocation(prog, "u_atest");
    p->joints = glGetUniformLocation(prog, "u_joints");
    p->blend = glGetUniformLocation(prog, "u_blend");
    p->world = glGetUniformLocation(prog, "u_world");
    p->shadow_map = glGetUniformLocation(prog, "u_shadow_map");
    p->shadow_vp = glGetUniformLocation(prog, "u_shadow_vp");
    p->shadow_sphere = glGetUniformLocation(prog, "u_shadow_sphere");
    p->shadow_info = glGetUniformLocation(prog, "u_shadow_info");
    p->cone = glGetUniformLocation(prog, "u_cone");
    p->point_shadow = glGetUniformLocation(prog, "u_point_shadow");
    p->spot_map = glGetUniformLocation(prog, "u_spot_map");
    p->spot_vp = glGetUniformLocation(prog, "u_spot_vp");
    p->indirect = glGetUniformLocation(prog, "u_indirect");
    p->format = glGetUniformLocation(prog, "u_format");
    p->env = glGetUniformLocation(prog, "u_env");
    p->glass = glGetUniformLocation(prog, "u_glass");
    p->surface = glGetUniformLocation(prog, "u_surface_mode");
    p->uvm = glGetUniformLocation(prog, "u_uvm");
    p->layer = glGetUniformLocation(prog, "u_layer");
    p->dissolve = glGetUniformLocation(prog, "u_dissolve");
    p->fade = glGetUniformLocation(prog, "u_fade");
    p->pbr = glGetUniformLocation(prog, "u_pbr");
    p->maps = glGetUniformLocation(prog, "u_maps");
    p->emissive = glGetUniformLocation(prog, "u_emissive");
    p->env_at = (NwPcEnvLocations){ glGetUniformLocation(prog, "u_ibl_params"), glGetUniformLocation(prog, "u_probe_min"),
                                    glGetUniformLocation(prog, "u_probe_max"),
                                    glGetUniformLocation(prog, "u_probe_capture"),
                                    glGetUniformLocation(prog, "u_probe_lod") };
    nw_pcvolume_locate(prog, &p->volume);
    nw_pcworld_locate(prog, &p->lights);
    nw_gl_colour_use(prog);
    glUniform1i(glGetUniformLocation(prog, "u_tex"), UNIT_TEX);
    glUniform1i(glGetUniformLocation(prog, "u_surface"), UNIT_SURFACE);
    glUniform1i(glGetUniformLocation(prog, "u_layers"), UNIT_LAYERS);
    glUniform1i(glGetUniformLocation(prog, "u_pool"), UNIT_POOL);
    glUniform1i(glGetUniformLocation(prog, "u_weights"), UNIT_WEIGHTS);
    glUniform1i(glGetUniformLocation(prog, "u_deltas"), UNIT_DELTAS);
    glUniform1i(p->shadow_map, UNIT_SHADOW);
    glUniform1i(p->spot_map, UNIT_SPOT);
    /* pcworld.glsl's samplers on units of their own from the start (a draw with two types on one unit is refused):
       the lights' lists where nw_pcworld_bind puts them, the environment's cubes and a physical part's maps. */
    glUniform1i(p->lights.lights, 14);
    glUniform1i(p->lights.cells, 15);
    glUniform1i(glGetUniformLocation(prog, "u_probe_map0"), UNIT_PROBE0);
    glUniform1i(glGetUniformLocation(prog, "u_probe_map1"), UNIT_PROBE1);
    glUniform1i(glGetUniformLocation(prog, "u_ibl_map"), UNIT_IBL);
    glUniform1i(glGetUniformLocation(prog, "u_normal_map"), UNIT_MAPS);
    glUniform1i(glGetUniformLocation(prog, "u_emissive_map"), UNIT_MAPS + 1);
    glUniform1i(glGetUniformLocation(prog, "u_orm_map"), UNIT_MAPS + 2);
    return p;
}

void nw_pclit_filter(int filter)
{
    pc.filter = filter;
}

void nw_pclit_alpha_writes(bool on)
{
    pc.alpha_writes = on;
}

void nw_pclit_shutdown(void)
{
    for (int i = 0; i < (int)SDL_arraysize(pc.program); i++) {
        if (pc.program[i].prog) {
            nw_gl_colour_delete(pc.program[i].prog);
        }
        pc.program[i] = (PcProgram){ 0 };
        pc.tried[i] = false;
    }
}

void nw_pclit_texture_free(NwGpuTex *t)
{
    if (t->pc) {
        glDeleteTextures(1, &t->pc);
        t->pc = 0;
    }
}

static GLuint pclit_texture(NwGpuTex *t);

unsigned int nw_pclit_texture_of(NwGpuTex *t)
{
    return t ? pclit_texture(t) : 0;
}

/* A texture of layers (an animated sequence's images, RGBA): the same copy as an array, a layer an image. */
static GLuint pclit_layers(NwGpuTex *t)
{
    const NwTex *x = &t->tex;
    glGenTextures(1, &t->pc);
    glActiveTexture(GL_TEXTURE0 + UNIT_LAYERS);
    glBindTexture(GL_TEXTURE_2D_ARRAY, t->pc);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, (GLint)x->nlevels - 1);
    for (uint32_t l = 0; l < x->nlevels; l++) {
        glTexImage3D(GL_TEXTURE_2D_ARRAY, (GLint)l, GL_RGBA8, (GLsizei)x->levels[l].width,
                     (GLsizei)x->levels[l].height, (GLsizei)x->layers, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     x->levels[l].texels);
    }
    glActiveTexture(GL_TEXTURE0);
    return t->pc;
}

/* The texture as RGBA8 with every level: palettes expanded, texel bytes kept (the alpha byte as the game wrote it,
   0x80 = 1 unless rgba8). Made once, on first use. */
static GLuint pclit_texture(NwGpuTex *t)
{
    const NwTex *x = &t->tex;
    if (t->pc || !x->nlevels) {
        return t->pc;
    }
    if (t->native.width) { /* the file's own texels and levels, compressed where the GPU takes them */
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        t->pc = nw_scenetexture_upload(&t->native, false);
        glActiveTexture(GL_TEXTURE0);
        if (t->pc) {
            static uint32_t told; /* once a format: 2 RGBA16F, 10 BC1, 11 BC3, 12 BC7 */
            if (t->native.format < 32 && !(told & (1u << t->native.format))) {
                told |= 1u << t->native.format;
                nw_log_info(NW_LOG_GFX, "pclit: a PC model's texture of format %u drawn as its file holds it",
                            t->native.format);
            }
            return t->pc;
        }
    }
    if (x->layers) {
        return x->ncolours ? 0 : pclit_layers(t);
    }
    glGenTextures(1, &t->pc);
    glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
    glBindTexture(GL_TEXTURE_2D, t->pc);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)x->nlevels - 1);
    for (uint32_t l = 0; l < x->nlevels; l++) {
        const NwTexLevel *level = &x->levels[l];
        size_t texels = (size_t)level->width * level->height;
        uint8_t *rgba = x->ncolours ? SDL_malloc(texels * 4) : level->texels;
        if (!rgba) {
            continue;
        }
        for (size_t i = 0; x->ncolours && i < texels; i++) {
            memcpy(&rgba[i * 4], x->clut[level->texels[i]], 4);
        }
        glTexImage2D(GL_TEXTURE_2D, (GLint)l, GL_RGBA8, (GLsizei)level->width, (GLsizei)level->height, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, rgba);
        if (x->ncolours) {
            SDL_free(rgba);
        }
    }
    glActiveTexture(GL_TEXTURE0);
    return t->pc;
}

/* The material's sampling, as GL filters: TEX1's MMAG and MMIN, or the player's choice over them. */
static void pclit_sampling(const NwMtlState *s, uint32_t levels)
{
    static const GLenum min[6] = { GL_NEAREST, GL_LINEAR, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST_MIPMAP_LINEAR,
                                   GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR_MIPMAP_LINEAR };
    GLenum mag = s->mmag == 1 ? GL_LINEAR : GL_NEAREST;
    GLenum mn = min[s->mmin < 6 ? s->mmin : 1];
    if (levels <= 1 && s->mmin >= 2) {
        mn = s->mmin >= 4 ? GL_LINEAR : GL_NEAREST;
    }
    if (pc.filter == NW_FILTER_NEAREST) {
        mag = GL_NEAREST;
        mn = levels > 1 && s->mmin >= 2 ? GL_NEAREST_MIPMAP_NEAREST : GL_NEAREST;
    } else if (pc.filter == NW_FILTER_BILINEAR) {
        mag = GL_LINEAR;
        mn = levels > 1 && s->mmin >= 2 ? GL_LINEAR_MIPMAP_NEAREST : GL_LINEAR;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)mn);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, s->wms == 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, s->wmt == 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT);
}

/* A part's sampling when it is not TEX1's: by its file's fields (look), where a texture repeats, clamps or mirrors
   and may have its smaller levels read; a binding of animated UVs has its own addressing and says of the levels
   itself; a texture of layers is read at its first level. The texture bound at target on the active unit. */
static void pclit_sampling_part(GLenum target, const NwVuMaterial *m, const NwPcMtlDraw *look, uint32_t levels)
{
    static const GLenum address[3] = { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT };
    bool linear = pc.filter == NW_FILTER_BILINEAR || (pc.filter != NW_FILTER_NEAREST && look->linear);
    GLenum mag = linear ? GL_LINEAR : GL_NEAREST, min = mag;
    if ((m->uv.binding ? m->uv.mips : look->mips) && levels > 1) {
        min = pc.filter == NW_FILTER_NEAREST ? GL_NEAREST_MIPMAP_NEAREST
              : linear                       ? GL_LINEAR_MIPMAP_LINEAR
                                             : GL_NEAREST_MIPMAP_LINEAR;
    }
    GLenum s = address[look->wrap[0] < 3 ? look->wrap[0] : 0], t = address[look->wrap[1] < 3 ? look->wrap[1] : 0];
    if (m->uv.binding) {
        s = t = address[m->uv.address < 3 ? m->uv.address : 0];
    }
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, (GLint)mag);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, (GLint)min);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, (GLint)s);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, (GLint)t);
}

/* A binding's UVs as two rows of an affine matrix: scaled and turned round the pivot, then moved. false: values
   no matrix can say. */
static bool pclit_uv_matrix(const NwUV *uv, float rows[2][3])
{
    const float *v = uv->value; /* offset u v, scale u v, degrees, pivot u v */
    float degrees = remainderf(v[4], 360.0f), angle = degrees * 0.01745329252f;
    float c = cosf(angle), s = sinf(angle);
    if (remainderf(degrees, 90.0f) == 0.0f) { /* a quarter turn is exact */
        int q = (int)(degrees / 90.0f);
        c = q == 0 ? 1.0f : q == 2 || q == -2 ? -1.0f : 0.0f;
        s = q == 1 ? 1.0f : q == -1 ? -1.0f : 0.0f;
    }
    rows[0][0] = c * v[2];
    rows[0][1] = -s * v[3];
    rows[1][0] = s * v[2];
    rows[1][1] = c * v[3];
    rows[0][2] = v[5] + v[0] - rows[0][0] * v[5] - rows[0][1] * v[6];
    rows[1][2] = v[6] + v[1] - rows[1][0] * v[5] - rows[1][1] * v[6];
    for (int k = 0; k < 6; k++) {
        if (!isfinite(rows[k / 3][k % 3])) {
            return false;
        }
    }
    return true;
}

void nw_pclit_legacy(const NwPcLights *l, float dir[3][3], float col[3][3], float ambient[3])
{
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            dir[i][k] = l->dir[i][k];
            col[i][k] = l->col[i][k];
        }
        ambient[i] = l->ambient[i];
    }
}

/* The parity profile's block: a legacy draw's own lights, lit per vertex. */
static void pclit_from_legacy(const NwLights *l, NwPcLights *out)
{
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < 3; i++) {
        for (int k = 0; k < 3; k++) {
            out->dir[i][k] = l ? l->dir[i][k] : 0.0f;
            out->col[i][k] = l ? l->col[i][k] : 0.0f;
        }
        out->ambient[i] = l ? l->ambient[i] : 0.0f;
    }
}

/* Uniform data of the lights in the object's space, where the shaders light: directions dotted with local's
   normalised rows, as the legacy path does; points through local's inverse, the radius by its mean scale. */
typedef struct PcObjectLights {
    float ambient[4], dir[3][4], col[3][4], shading[4];
    float point[NW_PCLIT_POINTS][2][4];
    float cone[NW_PCLIT_POINTS][4];
    int shadow[NW_PCLIT_POINTS]; /* the spot's shadow map this frame, -1 none */
    int points;
} PcObjectLights;

static void pclit_object_lights(const NwPcLights *l, const float local[16], PcObjectLights *o)
{
    memset(o, 0, sizeof(*o));
    float row[3][3];
    for (int r = 0; r < 3; r++) {
        const float *m = &local[r * 4];
        float len = sqrtf(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
        for (int k = 0; k < 3; k++) {
            row[r][k] = len > 0.0f ? m[k] / len : 0.0f;
        }
    }
    for (int i = 0; i < 3; i++) {
        for (int r = 0; r < 3; r++) {
            o->dir[i][r] = l->dir[i][0] * row[r][0] + l->dir[i][1] * row[r][1] + l->dir[i][2] * row[r][2];
        }
        memcpy(o->col[i], l->col[i], sizeof(float) * 3);
    }
    memcpy(o->ambient, l->ambient, sizeof(float) * 3);
    memcpy(o->shading, l->shading, sizeof(o->shading));
    const float *m = local;
    float inv[9] = {
        m[5] * m[10] - m[6] * m[9], m[2] * m[9] - m[1] * m[10], m[1] * m[6] - m[2] * m[5],
        m[6] * m[8] - m[4] * m[10], m[0] * m[10] - m[2] * m[8], m[2] * m[4] - m[0] * m[6],
        m[4] * m[9] - m[5] * m[8], m[1] * m[8] - m[0] * m[9], m[0] * m[5] - m[1] * m[4],
    };
    float det = m[0] * inv[0] + m[1] * inv[3] + m[2] * inv[6];
    if (!(fabsf(det) > 1e-12f)) {
        return; /* a flattened object: no points */
    }
    float scale = cbrtf(fabsf(det));
    o->points = (int)SDL_min(l->points, (uint32_t)NW_PCLIT_POINTS);
    for (int i = 0; i < o->points; i++) {
        const float *w = l->point[i][0];
        float d[3] = { w[0] - m[12], w[1] - m[13], w[2] - m[14] };
        for (int c = 0; c < 3; c++) {
            o->point[i][0][c] = (d[0] * inv[c] + d[1] * inv[3 + c] + d[2] * inv[6 + c]) / det;
        }
        o->point[i][0][3] = w[3] * scale;
        memcpy(o->point[i][1], l->point[i][1], sizeof(o->point[i][1]));
        /* A spot's aim through the same inverse, back to the length that carries its cone's softness. */
        const float *k = l->cone[i];
        float a[3], len = sqrtf(k[0] * k[0] + k[1] * k[1] + k[2] * k[2]), la = 0.0f;
        for (int c = 0; c < 3; c++) {
            a[c] = k[0] * inv[c] + k[1] * inv[3 + c] + k[2] * inv[6 + c];
            la += a[c] * a[c];
        }
        la = sqrtf(la);
        for (int c = 0; c < 3; c++) {
            o->cone[i][c] = la > 0.0f ? a[c] * len / la : 0.0f;
        }
        o->cone[i][3] = k[3];
        o->shadow[i] = nw_pcshadow_spot_map(l->shadow[i]);
    }
}

/* What the vertex shader makes of a legacy program's draw; KIND_NONE: not a program this path draws. A PC model's
   part has the unlit and the environment programs too, and the glass ones, which are the environment's read at the
   pixel (pclit_glass). */
static bool pclit_glass(int program)
{
    return program == NW_VU_TRIGLASS || program == NW_VU_SKNGLASS;
}

static int pclit_kind(const NwCmd *c, int program, bool model)
{
    if (model && pclit_glass(program)) {
        return KIND_ENV;
    }
    if (c->op == NW_CMD_SKIN) {
        return program == NW_VU_SKIN ? KIND_SKIN : model && program == NW_VU_SKINXUV ? KIND_ENV : KIND_NONE;
    }
    switch (program) {
    case NW_VU_TRIC: return KIND_TRIC;
    case NW_VU_TRICDV: return KIND_TRICDV;
    case NW_VU_TRICU: return model ? KIND_UNLIT : KIND_NONE;
    case NW_VU_TRICA: return model ? KIND_ALPHA : KIND_NONE;
    case NW_VU_TRIXUV: return model ? KIND_ENV : KIND_NONE;
    default: return KIND_NONE;
    }
}

/* A PC model's part whose file says its shading (hgp.md 4.5): the formula is the file's, not the program's. The
   game's material stays lambert, so the program is the skin's or the rigid part's; glass keeps its own. */
static int pclit_kind_of_file(int kind, int program, const NwPcMtl *pc)
{
    if (kind == KIND_NONE || pclit_glass(program)) {
        return kind;
    }
    switch (pc->shading) {
    case NW_PCMTL_SHADE_BAKED: return KIND_UNLIT;
    case NW_PCMTL_SHADE_LAMBERT_ADD: return KIND_TRIC;
    case NW_PCMTL_SHADE_LAMBERT_ALPHA: return KIND_ALPHA;
    case NW_PCMTL_SHADE_ENV: return KIND_ENV;
    case NW_PCMTL_SHADE_UNLIT: return KIND_TINT;
    default: return kind; /* lambert and lit: the program's, per pixel where the level has PC lights */
    }
}

/* A physical part's own: its maps, its emission, and the environment it reflects: the level's (ENVM and the probes
   its box meets in the world), else the model's own ENVM. */
static void pclit_physical(const NwPacket *p, const NwCmd *c, const NwVuMaterial *m, const NwPcMtlDraw *look,
                           const NwPcLitModel *model, const PcProgram *prog)
{
    int has[3] = { 0, 0, 0 };
    for (int k = 0; k < 3; k++) {
        GLuint t = m->maps[k] ? pclit_texture((NwGpuTex *)m->maps[k]) : 0;
        has[k] = t != 0;
        if (t) {
            glActiveTexture(GL_TEXTURE0 + UNIT_MAPS + (GLenum)k);
            glBindTexture(GL_TEXTURE_2D, t);
            pclit_sampling_part(GL_TEXTURE_2D, m, look, nw_gpu_tex_levels(m->maps[k]));
        }
    }
    glActiveTexture(GL_TEXTURE0);
    glUniform4i(prog->maps, has[0], has[1], has[2], 0);
    glUniform3fv(prog->emissive, 1, m->pc.emissive);
    float box[6] = { INFINITY, INFINITY, INFINITY, -INFINITY, -INFINITY, -INFINITY };
    for (int corner = 0; model->box && corner < 8; corner++) {
        for (int j = 0; j < 3; j++) {
            float value = c->local[12 + j];
            for (int axis = 0; axis < 3; axis++) {
                value += c->local[axis * 4 + j] * model->box[axis + ((corner & (1 << axis)) ? 3 : 0)];
            }
            box[j] = fminf(box[j], value);
            box[j + 3] = fmaxf(box[j + 3], value);
        }
    }
    if (!nw_scenepc_environment(p, box, &prog->env_at, UNIT_IBL, UNIT_PROBE0, UNIT_PROBE1) && model->environment) {
        glActiveTexture(GL_TEXTURE0 + UNIT_IBL);
        glBindTexture(GL_TEXTURE_CUBE_MAP, model->environment);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glEnable(0x884F); /* GL_TEXTURE_CUBE_MAP_SEAMLESS */
        glUniform4f(prog->env_at.ibl_params, model->environment_strength, model->environment_yaw,
                    (float)model->environment_levels - 1.0f, 0.0f);
        glActiveTexture(GL_TEXTURE0);
    }
}

/* Draws the PC path takes: materials it can say in GL. The rest stay with the legacy path. */
static bool pclit_takes(const NwCmd *c, const NwVuMaterial *m, const NwPcMtlDraw *look, bool model)
{
    if ((c->heroes_black && !model) || m->zclut || m->dst) {
        return false;
    }
    /* Of the port's effects, a part has the fade by height here; the others are another renderer's
       (gfx/modelpcfx.h). Its animated UVs move an image, not a target. */
    if (m->fx[0] != 0.0f && !(model && m->fx[0] == 5.0f)) {
        return false;
    }
    if (m->uv.binding && (!model || !m->tex || m->tex->surface)) {
        return false;
    }
    if (m->tex && ((m->tex->surface && !model) ||
                   (m->tex->layers && (!model || m->layer < 0 || (uint32_t)m->layer >= m->tex->layers)))) {
        return false;
    }
    if (look->blended && look->blend.as_colour && !model) {
        return false;
    }
    return true;
}

/* model: the draw's vertices are a PC model's part (its vertex array bound), not the old mesh. */
static bool pclit_draw(const NwPacket *p, const NwCmd *c, int program, const float lv[16], const NwVuMaterial *m,
                       int count, const void *first, const NwPcLitModel *model)
{
    if (pc.profile < 0) {
        const char *profile = SDL_getenv("NUWORLD_PCLIT");
        pc.profile = !profile ? 0 : !SDL_strcmp(profile, "parity") ? 1 : !SDL_strcmp(profile, "chosen") ? 2 : 0;
    }
    NwPcLights parity;
    const NwPcLights *lights = NULL;
    if (c->pclight != NW_PCLIGHT_NONE && c->pclight < p->npclights) {
        lights = &p->pclights[c->pclight];
    }
    /* How the material draws: a PC model's part by its file's fields, while the game has left them as they came;
       everything else, and a material the game has changed, by the game's own state. */
    bool file = model && m->pc.set;
    int kind = pclit_kind(c, program, model != NULL);
    if (file) {
        kind = pclit_kind_of_file(kind, program, &m->pc);
    }
    if (kind == KIND_UNLIT || kind == KIND_ENV || kind == KIND_ALPHA || kind == KIND_TINT) {
        pclit_from_legacy(NULL, &parity); /* no light on these: the vertex's colour, or the material's */
        lights = &parity;
    } else if (!lights && (pc.profile == 1 || model)) {
        pclit_from_legacy(c->light != NW_LIGHT_NONE && c->light < p->nlights ? &p->lights[c->light] : NULL, &parity);
        lights = &parity;
    }
    /* A physical part (`lit` with PBRM) is lit per pixel always: by the level's PC lights, or by the game's three
       where the level has none. */
    bool physical = file && m->pc.physical && (kind == KIND_SKIN || kind == KIND_TRIC || kind == KIND_TRICDV);
    NwPcLights per_pixel;
    if (physical && lights && lights->shading[0] <= 0.0f) {
        per_pixel = *lights;
        per_pixel.shading[0] = 1.0f;
        lights = &per_pixel;
    }
    NwPcMtlDraw look;
    if (file) {
        nw_modelpcmtl_draw(&m->pc, &look);
    } else if (!nw_modelpcmtl_legacy(&m->state, &look)) {
        return false;
    }
    const NwMtlBlend blend = look.blend;
    if (!lights || kind == KIND_NONE || !pclit_takes(c, m, &look, model != NULL)) {
        return false;
    }
    const NwMtlSnap *snap = c->mtl != NW_MTL_NONE ? &p->mtls[c->mtl] : NULL;
    NwGpuTex *gpu = snap && m->tex && snap->tex && m->tex == &snap->tex->gl ? (NwGpuTex *)snap->tex : NULL;
    /* A target for texture (the frame behind a glass, a screen): read as it is, the backend's copy of it. */
    bool surface = m->tex && m->tex->surface && m->tex->index;
    if (m->tex && m->tex->index && !gpu && !surface) {
        return false; /* a texture the path cannot read back (a CLUT over another's) */
    }
    bool layered = m->tex && m->tex->layers;
    float uvm[2][3] = { { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
    if (m->uv.binding && (pclit_glass(program) || !pclit_uv_matrix(&m->uv, uvm))) {
        return false;
    }
    /* The material's UV offset (its scroll): the rigid programs that read it are tricdv's and trica's
       (modelpc.vert.glsl); a rigid part the file shades otherwise takes it here, before the binding's matrix. */
    if (file && c->op != NW_CMD_SKIN && (kind == KIND_TRIC || kind == KIND_UNLIT || kind == KIND_TINT)) {
        for (int r = 0; r < 2; r++) {
            uvm[r][2] += uvm[r][0] * m->uvoff[0] + uvm[r][1] * m->uvoff[1];
        }
    }
    bool skin = c->op == NW_CMD_SKIN;
    const PcProgram *prog = pclit_program(skin, model != NULL);
    if (!prog) {
        return false;
    }
    GLuint texture = gpu && m->tex->index ? pclit_texture(gpu) : 0;
    if (gpu && m->tex->index && !texture) {
        return false;
    }
    static bool said[4];
    int what = layered ? 0 : m->uv.binding ? 1 : kind == KIND_ALPHA ? 2 : m->fx[0] != 0.0f ? 3 : -1;
    if (what >= 0 && !said[what]) {
        static const char *const names[4] = { "textures of layers", "animated UVs", "the light's alpha",
                                              "fades by height" };
        said[what] = true;
        nw_log_info(NW_LOG_GFX, "modelpc: %s are drawn from their parts", names[what]);
    }
    static bool said_source[2];
    if (model && !said_source[file]) {
        said_source[file] = true;
        nw_log_info(NW_LOG_GFX, file ? "modelpc: materials are drawn by their files' fields"
                                     : "modelpc: a material is drawn by the game's state (the game changed it, or "
                                       "its file has no word for it)");
    }
    nw_gl_colour_use(prog->prog);
    nw_gl_colour_texture(prog->prog, surface && m->tex->linear);
    glUniformMatrix4fv(prog->lv, 1, GL_FALSE, lv);
    glUniformMatrix4fv(prog->world, 1, GL_FALSE, c->local);
    /* The sun's shadows of everything, on what is lit per pixel; the parity profile lights per vertex, without. */
    bool shaded = lights->shading[0] > 0.0f && nw_pcshadow_active() && c->view == nw_pcshadow_view();
    if (shaded) {
        nw_pcshadow_uniforms(prog->shadow_map, prog->shadow_vp, prog->shadow_sphere, prog->shadow_info, 1);
    } else {
        glUniform4f(prog->shadow_info, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    glUniform1i(prog->kind, kind);
    glUniform4fv(prog->diffuse, 1, m->diffuse);
    glUniform4fv(prog->uvoff, 1, m->uvoff);
    PcObjectLights o;
    pclit_object_lights(lights, c->local, &o);
    glUniform4fv(prog->ambient, 1, o.ambient);
    /* The irradiance volume replaces the global ambient in per-pixel lighting. */
    glUniform4fv(prog->indirect, 1, lights->indirect);
    nw_pcvolume_bind(&prog->volume);
    /* The level's lights in the world, per pixel, where their grid reaches; the spots' maps as the scenes take them
       (a world light names one only when it was made this frame). */
    bool world = lights->shading[0] > 0.0f && lights->world[0] > 0.0f && pc.profile != 2 && nw_pcworld_active();
    if (world) {
        nw_pcworld_bind(&prog->lights);
        nw_pcshadow_spot_uniforms(prog->spot_map, prog->spot_vp);
        glUniform1f(prog->fade, lights->world[1]);
    } else {
        glUniform4f(prog->lights.grid, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    glUniform4fv(prog->dir, 3, o.dir[0]);
    glUniform4fv(prog->col, 3, o.col[0]);
    glUniform4fv(prog->shading, 1, o.shading);
    glUniform1i(prog->points, o.points);
    if (o.points) {
        glUniform4fv(prog->point, 2 * o.points, o.point[0][0]);
        glUniform4fv(prog->cone, o.points, o.cone[0]);
        bool spots = false;
        for (int i = 0; i < o.points; i++) {
            o.shadow[i] = o.shadow[i] >= 0 && lights->shading[0] > 0.0f && c->view == nw_pcshadow_view() ? o.shadow[i]
                                                                                                         : -1;
            spots |= o.shadow[i] >= 0;
        }
        glUniform1iv(prog->point_shadow, o.points, o.shadow);
        if (spots) {
            nw_pcshadow_spot_uniforms(prog->spot_map, prog->spot_vp);
        }
    }
    /* A silhouette against the light: black where the draw covers, a blended material as far as its alpha does. */
    int black = c->heroes_black ? (look.blended ? 2 : 1) : 0;
    glUniform4i(prog->texmode, surface ? 2 : texture && layered ? 3 : texture != 0,
                (texture || surface) && m->tex->tcc, texture && m->tex->rgba8, black);
    if (surface) {
        glUniform4i(prog->surface, look.linear, look.wrap[0] == NW_PCMTL_CLAMP, look.wrap[1] == NW_PCMTL_CLAMP, 0);
        glActiveTexture(GL_TEXTURE0 + UNIT_SURFACE);
        glBindTexture(GL_TEXTURE_2D, m->tex->index);
        glActiveTexture(GL_TEXTURE0);
    }
    if (model) {
        /* Glass: the texture where the pixel is on the screen (frag: the pixel to the GS's coordinates), moved by
           the normal; the material's two rows say how (VU 0x14-0x15). */
        float glass[3][4] = { { 0 } };
        if (pclit_glass(program)) {
            memcpy(glass[0], model->frag, sizeof(glass[0]));
            memcpy(glass[1], m->vu, sizeof(float) * 8);
        }
        glUniform4fv(prog->glass, 3, glass[0]);
    }
    if (texture && layered) {
        glActiveTexture(GL_TEXTURE0 + UNIT_LAYERS);
        glBindTexture(GL_TEXTURE_2D_ARRAY, texture);
        pclit_sampling_part(GL_TEXTURE_2D_ARRAY, m, &look, 1);
        glActiveTexture(GL_TEXTURE0);
    } else if (texture) {
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        glBindTexture(GL_TEXTURE_2D, texture);
        if (m->uv.binding || file) {
            pclit_sampling_part(GL_TEXTURE_2D, m, &look, nw_gpu_tex_levels(gpu));
        } else {
            pclit_sampling(&m->state, nw_gpu_tex_levels(gpu));
        }
        glActiveTexture(GL_TEXTURE0);
    }
    if (model) {
        glUniform3fv(prog->uvm, 2, uvm[0]);
        glUniform1i(prog->layer, layered ? m->layer : 0);
        /* The fade by height (gfx/rndr.h NW_MTL_FX_FADE): whole at the first height, gone at the second. */
        float dissolve[2] = { m->fx[0] == 5.0f ? m->fx[4] : 0.0f, m->fx[0] == 5.0f ? m->fx[5] : 0.0f };
        glUniform2fv(prog->dissolve, 1, dissolve);
        glUniform4i(prog->format, model->format[0], model->format[1], model->format[2], model->format[3]);
        if (kind == KIND_ENV) {
            float env[4][4], scale = pclit_glass(program) ? m->vu[2] : 1.0f;
            for (int k = 0; k < 16; k++) {
                env[k / 4][k % 4] = model->env[k / 4][k % 4] * scale; /* glass scales what the normal gives */
            }
            glUniform4fv(prog->env, 4, env[0]);
        }
    }
    if (model) {
        glUniform4f(prog->pbr, physical ? 1.0f : 0.0f, m->pc.roughness, m->pc.metallic, 0.0f);
        if (physical) {
            pclit_physical(p, c, m, &look, model, prog);
        }
    }
    if (skin) {
        GLuint deltas = model ? model->delta_texture : c->skin->delta_tex;
        glUniform1i(prog->joints, (GLint)c->first * 4);
        glUniform2i(prog->blend, (GLint)c->weights, deltas ? (GLint)c->nweights : 0);
        if (deltas) {
            glActiveTexture(GL_TEXTURE0 + UNIT_DELTAS);
            glBindTexture(GL_TEXTURE_BUFFER, deltas);
            glActiveTexture(GL_TEXTURE0);
        }
    }
    if (look.blended) {
        static const GLenum ops[] = { GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT };
        static const GLenum factors[] = { GL_ZERO,      GL_ONE,       GL_SRC_ALPHA,          GL_ONE_MINUS_SRC_ALPHA,
                                          GL_DST_COLOR, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA };
        glEnable(GL_BLEND);
        glBlendEquationSeparate(ops[blend.op], GL_FUNC_ADD);
        glBlendFuncSeparate(factors[blend.src], factors[blend.dst], GL_ONE, GL_ZERO);
    } else {
        glDisable(GL_BLEND);
    }
    nw_gl_fog_draw((NwGlFogKind)look.fog,
                   look.blended && blend.op == NW_BLEND_REVERSE_SUBTRACT ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD,
                   blend.dst == NW_BLEND_ONE_MINUS_SRC_ALPHA ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_ALPHA);
    if (black) {
        glEnable(GL_BLEND); /* over the frame, whose alpha stays */
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    }
    static const GLenum ztst[4] = { GL_NEVER, GL_ALWAYS, GL_LEQUAL, GL_LESS };
    glDepthFunc(ztst[look.depth & 3]);
    NwMtlPass *pass = look.pass;
    uint32_t n = look.passes;
    if (nw_gl_fog_floor_wanted()) {
        n = nw_mtl_floor_passes(pass, n);
    }
    for (uint32_t k = 0; k < n; k++) {
        nw_gl_fog_floor(pass[k].floor);
        glUniform4i(prog->atest, look.compare, look.threshold, pass[k].failed, look.blended && blend.as_colour);
        glColorMask(pass[k].rgb, pass[k].rgb, pass[k].rgb, pass[k].alpha && pc.alpha_writes);
        glDepthMask(pass[k].z);
        glDrawElements(GL_TRIANGLES, model ? model->count : count, model ? model->index_type : GL_UNSIGNED_INT,
                       first);
    }
    return true;
}

bool nw_pclit_draw(const NwPacket *p, const NwCmd *c, int program, const float lv[16], const NwVuMaterial *m,
                   int count, const void *first)
{
    return pclit_draw(p, c, program, lv, m, count, first, NULL);
}

bool nw_pclit_draw_model(const NwPacket *p, const NwCmd *c, int program, const float lv[16], const NwVuMaterial *m,
                         const NwPcLitModel *model)
{
    return pclit_draw(p, c, program, lv, m, model->count, NULL, model);
}

/* For the other PC paths (gfx/pcptl.c): the same texture copy, sampling and alpha writes as this one's. */
unsigned nw_pclit_rgba(struct NwGpuTex *t)
{
    return t ? pclit_texture(t) : 0;
}

void nw_pclit_sample(const NwMtlState *s, uint32_t levels)
{
    pclit_sampling(s, levels);
}

void nw_pclit_sample_part(const NwVuMaterial *m, const NwPcMtlDraw *look, uint32_t levels)
{
    pclit_sampling_part(GL_TEXTURE_2D, m, look, levels);
}

bool nw_pclit_alpha_on(void)
{
    return pc.alpha_writes;
}
