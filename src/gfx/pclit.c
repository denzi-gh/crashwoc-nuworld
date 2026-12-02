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
#include "gfx/pctone.h"
#include "gfx/pcvolume.h"
#include "gfx/vu.h"
#include "platform/log.h"

#ifndef GL_NEAREST_MIPMAP_LINEAR
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#endif
#ifndef GL_LINEAR_MIPMAP_NEAREST
#define GL_LINEAR_MIPMAP_NEAREST 0x2701
#endif

enum { KIND_SKIN, KIND_TRIC, KIND_TRICDV };
enum { UNIT_TEX = 11, UNIT_SHADOW = 12, UNIT_SPOT = 13, UNIT_POOL = 3, UNIT_WEIGHTS = 4, UNIT_DELTAS = 5 };

typedef struct PcProgram {
    GLuint prog;
    GLint lv, kind, diffuse, uvoff, ambient, dir, col, shading, points, point, texmode, atest, joints, blend;
    GLint world, shadow_map, shadow_vp, shadow_sphere, shadow_info;
    GLint cone, point_shadow, spot_map, spot_vp, indirect;
    NwPcVolumeLocations volume;
    NwPcToneLocations tone;
} PcProgram;

static struct {
    PcProgram program[2]; /* rigid, skinned */
    bool tried[2];
    int filter;
    bool alpha_writes;
    int profile; /* -1 not read; 0 none; 1 parity: every lit legacy draw through this path, lit as legacy */
} pc = { .alpha_writes = true, .profile = -1 };

static const PcProgram *pclit_program(bool skinned)
{
    PcProgram *p = &pc.program[skinned];
    if (pc.tried[skinned]) {
        return p->prog ? p : NULL;
    }
    pc.tried[skinned] = true;
    GLuint prog = nw_pc_program("pclit.vert.glsl", "pclit.frag.glsl", "pcshadow.glsl pcvolume.glsl pctone.glsl", skinned);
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
    nw_pcvolume_locate(prog, &p->volume);
    nw_pctone_locate(prog, &p->tone);
    glUseProgram(prog);
    glUniform1i(glGetUniformLocation(prog, "u_tex"), UNIT_TEX);
    glUniform1i(glGetUniformLocation(prog, "u_pool"), UNIT_POOL);
    glUniform1i(glGetUniformLocation(prog, "u_weights"), UNIT_WEIGHTS);
    glUniform1i(glGetUniformLocation(prog, "u_deltas"), UNIT_DELTAS);
    glUniform1i(p->shadow_map, UNIT_SHADOW);
    glUniform1i(p->spot_map, UNIT_SPOT);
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
    for (int i = 0; i < 2; i++) {
        if (pc.program[i].prog) {
            glDeleteProgram(pc.program[i].prog);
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

/* The texture as RGBA8 with every level: palettes expanded, texel bytes kept (the alpha byte as the game wrote it,
   0x80 = 1 unless rgba8). Made once, on first use. */
static GLuint pclit_texture(NwGpuTex *t)
{
    const NwTex *x = &t->tex;
    if (t->pc || !x->nlevels || x->layers) {
        return t->pc;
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

/* Draws the PC path takes: lit programs, materials it can say in GL. The rest stay with the legacy path. */
static bool pclit_takes(const NwCmd *c, int program, const NwVuMaterial *m, NwMtlBlend *blend)
{
    bool skin = c->op == NW_CMD_SKIN;
    if (skin ? program != NW_VU_SKIN : program != NW_VU_TRIC && program != NW_VU_TRICDV) {
        return false;
    }
    if (c->heroes_black || m->fx[0] != 0.0f || m->uv.binding || m->zclut || m->dst) {
        return false;
    }
    if (m->tex && (m->tex->surface || m->tex->layers)) {
        return false;
    }
    if (m->state.abe && (!nw_mtl_blend(m->state.alpha, blend) || blend->as_colour)) {
        return false;
    }
    return true;
}

bool nw_pclit_draw(const NwPacket *p, const NwCmd *c, int program, const float lv[16], const NwVuMaterial *m,
                   int count, const void *first)
{
    if (pc.profile < 0) {
        const char *profile = SDL_getenv("NUWORLD_PCLIT");
        pc.profile = profile && !SDL_strcmp(profile, "parity");
    }
    NwPcLights parity;
    const NwPcLights *lights = NULL;
    if (c->pclight != NW_PCLIGHT_NONE && c->pclight < p->npclights) {
        lights = &p->pclights[c->pclight];
    } else if (pc.profile) {
        pclit_from_legacy(c->light != NW_LIGHT_NONE && c->light < p->nlights ? &p->lights[c->light] : NULL, &parity);
        lights = &parity;
    }
    NwMtlBlend blend = { 0 };
    if (!lights || !pclit_takes(c, program, m, &blend)) {
        return false;
    }
    const NwMtlSnap *snap = c->mtl != NW_MTL_NONE ? &p->mtls[c->mtl] : NULL;
    NwGpuTex *gpu = snap && m->tex && snap->tex && m->tex == &snap->tex->gl ? (NwGpuTex *)snap->tex : NULL;
    if (m->tex && m->tex->index && !gpu) {
        return false; /* a texture the path cannot read back (a CLUT over another's) */
    }
    bool skin = c->op == NW_CMD_SKIN;
    const PcProgram *prog = pclit_program(skin);
    if (!prog) {
        return false;
    }
    GLuint texture = gpu && m->tex->index ? pclit_texture(gpu) : 0;
    if (gpu && m->tex->index && !texture) {
        return false;
    }
    glUseProgram(prog->prog);
    glUniformMatrix4fv(prog->lv, 1, GL_FALSE, lv);
    glUniformMatrix4fv(prog->world, 1, GL_FALSE, c->local);
    /* The sun's shadows of everything, on what is lit per pixel; the parity profile lights per vertex, without. */
    bool shaded = lights->shading[0] > 0.0f && nw_pcshadow_active() && c->view == nw_pcshadow_view();
    if (shaded) {
        nw_pcshadow_uniforms(prog->shadow_map, prog->shadow_vp, prog->shadow_sphere, prog->shadow_info, 1);
    } else {
        glUniform4f(prog->shadow_info, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    glUniform1i(prog->kind, skin ? KIND_SKIN : program == NW_VU_TRIC ? KIND_TRIC : KIND_TRICDV);
    glUniform4fv(prog->diffuse, 1, m->diffuse);
    glUniform4fv(prog->uvoff, 1, m->uvoff);
    PcObjectLights o;
    pclit_object_lights(lights, c->local, &o);
    glUniform4fv(prog->ambient, 1, o.ambient);
    /* Phase 5: the irradiance volume in place of the global ambient, and the tone, both lit per pixel only. */
    glUniform4fv(prog->indirect, 1, lights->indirect);
    nw_pcvolume_bind(&prog->volume);
    nw_pctone_bind(&prog->tone);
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
    glUniform4i(prog->texmode, texture != 0, texture && m->tex->tcc, texture && m->tex->rgba8, 0);
    if (texture) {
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        glBindTexture(GL_TEXTURE_2D, texture);
        pclit_sampling(&m->state, gpu->tex.nlevels);
        glActiveTexture(GL_TEXTURE0);
    }
    if (skin) {
        glUniform1i(prog->joints, (GLint)c->first * 4);
        glUniform2i(prog->blend, (GLint)c->weights, c->skin->delta_tex ? (GLint)c->nweights : 0);
        if (c->skin->delta_tex) {
            glActiveTexture(GL_TEXTURE0 + UNIT_DELTAS);
            glBindTexture(GL_TEXTURE_BUFFER, c->skin->delta_tex);
            glActiveTexture(GL_TEXTURE0);
        }
    }
    if (m->state.abe) {
        static const GLenum ops[] = { GL_FUNC_ADD, GL_FUNC_SUBTRACT, GL_FUNC_REVERSE_SUBTRACT };
        static const GLenum factors[] = { GL_ZERO,      GL_ONE,       GL_SRC_ALPHA,          GL_ONE_MINUS_SRC_ALPHA,
                                          GL_DST_COLOR, GL_DST_ALPHA, GL_ONE_MINUS_DST_ALPHA };
        glEnable(GL_BLEND);
        glBlendEquationSeparate(ops[blend.op], GL_FUNC_ADD);
        glBlendFuncSeparate(factors[blend.src], factors[blend.dst], GL_ONE, GL_ZERO);
    } else {
        glDisable(GL_BLEND);
    }
    static const GLenum ztst[4] = { GL_NEVER, GL_ALWAYS, GL_LEQUAL, GL_LESS };
    glDepthFunc(ztst[m->state.ztst & 3]);
    NwMtlPass pass[2];
    uint32_t n = nw_mtl_passes(&m->state, pass);
    for (uint32_t k = 0; k < n; k++) {
        glUniform4i(prog->atest, m->state.ate ? m->state.atst : 1, m->state.aref, pass[k].failed, 0);
        glColorMask(pass[k].rgb, pass[k].rgb, pass[k].rgb, pass[k].alpha && pc.alpha_writes);
        glDepthMask(pass[k].z);
        glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, first);
    }
    return true;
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

bool nw_pclit_alpha_on(void)
{
    return pc.alpha_writes;
}
