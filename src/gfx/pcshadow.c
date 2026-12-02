/* The sun's shadows (gfx/pcshadow.h). Each frame the PC path draws, before the frame's commands, the depth of what
   casts from the sun: two cascades centred on the camera of the view the PC path lights, the near one a quarter of
   the far one's radius, each in two layers (the moving objects alone; everything). The moving objects are the draws
   the PC path lights and every skinned draw; the level is every other opaque draw that writes depth.
   Receivers: the PC path's own draws (pclit.c) read the "everything" layers; the level's legacy draws are darkened
   afterwards by nw_pcshadow_receive from the "moving objects" layers, since the level's own shadows are painted in.
   A PC scene (gfx/scenepc.c, a .GSP) is the level too: its meshes cast as level draws, its lit meshes read every
   layer, and the others are darkened as the legacy level is (nw_pcshadow_receive_scene).
   Phase 4: the shadowed spots nearest the camera get a perspective map each, of everything, which only the PC path's
   draws read (the level's painted light has no spots in it to take away). */
#include "gfx/pcshadow.h"

#include <math.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/mtl.h"
#include "gfx/packet.h"
#include "gfx/pclit.h"
#include "gfx/pcprog.h"
#include "gfx/scenepc.h"
#include "gfx/vu.h"
#include "platform/log.h"

#ifndef GL_SRC_COLOR
#define GL_SRC_COLOR 0x0300
#endif

enum { CASCADES = 2, LAYERS = CASCADES * 2, UNIT_TEX = 11, UNIT_SHADOW = 12, UNIT_SPOT = 13, UNIT_DELTAS = 5,
       SPOT_SIZE = 1024 };
#define CASTER_REACH 40.0f /* how far towards the sun a caster may stand and still shade the cascade */

typedef struct DepthProgram {
    GLuint prog;
    GLint world, vp, uvoff, cutout, aref, joints, blend;
} DepthProgram;

typedef struct ReceiveProgram {
    GLuint prog;
    GLint lv, world, colour, map, vp, sphere, info;
} ReceiveProgram;

static struct {
    GLuint tex, fbo, spot_tex;
    int size;
    DepthProgram depth[2]; /* rigid, skinned */
    ReceiveProgram receive;
    bool tried;
    bool active;
    uint32_t view;
    float vp[CASCADES][16]; /* column-major: world to the cascade's clip space */
    float sphere[CASCADES][4];
    float colour[3];
    int off; /* NUWORLD_PCSHADOW=off: -1 not read */
    int spot_maps;                                /* drawn this frame */
    int spot_map[NW_PCSHADOW_SPOTS];              /* each listed spot's map, -1 none */
    float spot_vp[NW_PCSHADOW_SPOT_MAPS][16];     /* column-major: world to the spot's clip space */
} sh = { .off = -1 };

static void depth_locations(DepthProgram *d)
{
    d->world = glGetUniformLocation(d->prog, "u_world");
    d->vp = glGetUniformLocation(d->prog, "u_vp");
    d->uvoff = glGetUniformLocation(d->prog, "u_uvoff");
    d->cutout = glGetUniformLocation(d->prog, "u_cutout");
    d->aref = glGetUniformLocation(d->prog, "u_aref");
    d->joints = glGetUniformLocation(d->prog, "u_joints");
    d->blend = glGetUniformLocation(d->prog, "u_blend");
    glUseProgram(d->prog);
    glUniform1i(glGetUniformLocation(d->prog, "u_tex"), UNIT_TEX);
    glUniform1i(glGetUniformLocation(d->prog, "u_pool"), 3);
    glUniform1i(glGetUniformLocation(d->prog, "u_weights"), 4);
    glUniform1i(glGetUniformLocation(d->prog, "u_deltas"), UNIT_DELTAS);
}

static bool programs(void)
{
    if (sh.tried) {
        return sh.depth[0].prog && sh.depth[1].prog && sh.receive.prog;
    }
    sh.tried = true;
    for (int skinned = 0; skinned < 2; skinned++) {
        sh.depth[skinned].prog = nw_pc_program("pcdepth.vert.glsl", "pcdepth.frag.glsl", NULL, skinned);
        if (sh.depth[skinned].prog) {
            depth_locations(&sh.depth[skinned]);
        }
    }
    ReceiveProgram *r = &sh.receive;
    r->prog = nw_pc_program("pcreceive.vert.glsl", "pcreceive.frag.glsl", "pcshadow.glsl", false);
    if (r->prog) {
        r->lv = glGetUniformLocation(r->prog, "u_lv");
        r->world = glGetUniformLocation(r->prog, "u_world");
        r->colour = glGetUniformLocation(r->prog, "u_shadow_colour");
        r->map = glGetUniformLocation(r->prog, "u_shadow_map");
        r->vp = glGetUniformLocation(r->prog, "u_shadow_vp");
        r->sphere = glGetUniformLocation(r->prog, "u_shadow_sphere");
        r->info = glGetUniformLocation(r->prog, "u_shadow_info");
        glUseProgram(r->prog);
        glUniform1i(r->map, UNIT_SHADOW);
    }
    return sh.depth[0].prog && sh.depth[1].prog && sh.receive.prog;
}

static bool maps(int size)
{
    if (sh.tex && sh.size == size) {
        return true;
    }
    if (sh.tex) {
        glDeleteTextures(1, &sh.tex);
    }
    if (!sh.fbo) {
        glGenFramebuffers(1, &sh.fbo);
    }
    glGenTextures(1, &sh.tex);
    glActiveTexture(GL_TEXTURE0 + UNIT_SHADOW);
    glBindTexture(GL_TEXTURE_2D_ARRAY, sh.tex);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, size, size, LAYERS, 0, GL_DEPTH_COMPONENT, GL_FLOAT,
                 NULL);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glActiveTexture(GL_TEXTURE0);
    sh.size = size;
    return true;
}

static bool spot_maps(void)
{
    if (sh.spot_tex) {
        return true;
    }
    if (!sh.fbo) {
        glGenFramebuffers(1, &sh.fbo);
    }
    glGenTextures(1, &sh.spot_tex);
    glActiveTexture(GL_TEXTURE0 + UNIT_SPOT);
    glBindTexture(GL_TEXTURE_2D_ARRAY, sh.spot_tex);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, SPOT_SIZE, SPOT_SIZE, NW_PCSHADOW_SPOT_MAPS, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glActiveTexture(GL_TEXTURE0);
    return true;
}

/* A perspective view from pos along aim, its cone of half angle outer degrees and depth radius; column-major. */
static void spot_view(const float pos[3], const float aim[3], float outer, float radius, float out[16])
{
    float f[3] = { aim[0], aim[1], aim[2] };
    float up[3] = { 0.0f, 1.0f, 0.0f };
    if (fabsf(f[1]) > 0.99f) {
        up[0] = 1.0f;
        up[1] = 0.0f;
    }
    float s[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
    float ls = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (int k = 0; k < 3; k++) {
        s[k] /= ls;
    }
    float u[3] = { s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0] };
    float half = fminf(outer + 5.0f, 85.0f) * (float)(M_PI / 180.0); /* a margin for the filter's taps */
    float t = 1.0f / tanf(half), n = fmaxf(radius * 0.005f, 0.05f), fa = radius;
    float ex = s[0] * pos[0] + s[1] * pos[1] + s[2] * pos[2];
    float ey = u[0] * pos[0] + u[1] * pos[1] + u[2] * pos[2];
    float ez = f[0] * pos[0] + f[1] * pos[1] + f[2] * pos[2];
    /* view: x along s, y along u, depth along f (positive in front); then the projection with w = depth. */
    float a = (fa + n) / (fa - n), b = -2.0f * fa * n / (fa - n);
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

/* An orthographic view along -dir around centre, radius r, texel-snapped so the map does not shimmer as the camera
   moves; column-major for GL. */
static void cascade(const float dir[3], const float centre[3], float r, int size, float out[16])
{
    float f[3] = { -dir[0], -dir[1], -dir[2] }; /* the way the light travels */
    float up[3] = { 0.0f, 1.0f, 0.0f };
    if (fabsf(f[1]) > 0.99f) {
        up[0] = 1.0f;
        up[1] = 0.0f;
    }
    float s[3] = { f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0] };
    float ls = sqrtf(s[0] * s[0] + s[1] * s[1] + s[2] * s[2]);
    for (int k = 0; k < 3; k++) {
        s[k] /= ls;
    }
    float u[3] = { s[1] * f[2] - s[2] * f[1], s[2] * f[0] - s[0] * f[2], s[0] * f[1] - s[1] * f[0] };
    float texel = 2.0f * r / (float)size;
    float cx = floorf((s[0] * centre[0] + s[1] * centre[1] + s[2] * centre[2]) / texel + 0.5f) * texel;
    float cy = floorf((u[0] * centre[0] + u[1] * centre[1] + u[2] * centre[2]) / texel + 0.5f) * texel;
    float cz = f[0] * centre[0] + f[1] * centre[1] + f[2] * centre[2];
    float n = cz - r - CASTER_REACH, fa = cz + r;
    float row[4][4] = {
        { s[0] / r, s[1] / r, s[2] / r, -cx / r },
        { u[0] / r, u[1] / r, u[2] / r, -cy / r },
        { 2.0f * f[0] / (fa - n), 2.0f * f[1] / (fa - n), 2.0f * f[2] / (fa - n), -2.0f * n / (fa - n) - 1.0f },
        { 0.0f, 0.0f, 0.0f, 1.0f },
    };
    for (int c = 0; c < 4; c++) {
        for (int k = 0; k < 4; k++) {
            out[c * 4 + k] = row[k][c];
        }
    }
}

/* What a command is to the shadows: 0 nothing, 1 the level, 2 a moving object. */
static int caster_kind(const NwPacket *p, const NwCmd *c, uint32_t view)
{
    bool skin = c->op == NW_CMD_SKIN;
    if (c->op == NW_CMD_SCENEPC) {
        /* a PC scene is the level; an object of one the game lights itself (crates, fruit) moves */
        return c->view == view && !c->heroes_black && nw_scenepc_casts(p, c) ? (c->pclight != NW_PCLIGHT_NONE ? 2 : 1)
                                                                             : 0;
    }
    if ((c->op != NW_CMD_DRAW && c->op != NW_CMD_DRAW_OT && !skin) || c->view != view || c->heroes_black) {
        return 0;
    }
    if (skin ? !c->skin || !c->skin->vao : !c->mesh || !c->mesh->vao || c->mesh->cloud.kind != NW_CLOUD_NONE) {
        return 0;
    }
    if (c->mtl != NW_MTL_NONE) {
        const NwMtlState *s = &p->mtls[c->mtl].gs;
        if (s->zmsk || (s->abe && !s->ate)) {
            return 0; /* no depth, or see-through: the sky, glows, glass */
        }
    }
    return skin || c->pclight != NW_PCLIGHT_NONE ? 2 : 1;
}

/* A rigid draw's bounding sphere in the world. */
static void bounds(const NwCmd *c, float w[3], float *radius)
{
    if (c->op == NW_CMD_SCENEPC) {
        if (!nw_scenepc_bounds(c, w, radius)) {
            w[0] = w[1] = w[2] = *radius = 0.0f;
        }
        return;
    }
    const NwGpuMesh *m = c->mesh;
    float centre[3], half = 0.0f;
    for (int k = 0; k < 3; k++) {
        centre[k] = (m->bounds[0][k] + m->bounds[1][k]) * 0.5f;
        half = fmaxf(half, (m->bounds[1][k] - m->bounds[0][k]) * 0.5f);
    }
    const float *l = c->local;
    float scale = 0.0f;
    for (int r = 0; r < 3; r++) {
        scale = fmaxf(scale, sqrtf(l[r * 4] * l[r * 4] + l[r * 4 + 1] * l[r * 4 + 1] + l[r * 4 + 2] * l[r * 4 + 2]));
    }
    for (int k = 0; k < 3; k++) {
        w[k] = centre[0] * l[k] + centre[1] * l[4 + k] + centre[2] * l[8 + k] + l[12 + k];
    }
    *radius = half * 1.7321f * scale;
}

/* A backdrop: a rigid draw around the camera, larger than the shadows reach (a sky dome, a far landscape). The bake
   never had it cast, and from the sun it would shade the whole level. */
static bool backdrop(const NwCmd *c, const float cam[3], float range)
{
    if (c->op == NW_CMD_SKIN) {
        return false;
    }
    float w[3], r;
    bounds(c, w, &r);
    float d[3] = { w[0] - cam[0], w[1] - cam[1], w[2] - cam[2] };
    return r > range && d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < r * r;
}

/* Whether a bounding sphere in the world reaches the cascade (light-space box test, generous). */
static bool sphere_reaches(const float w[3], float radius, const float vp[16])
{
    float x = vp[0] * w[0] + vp[4] * w[1] + vp[8] * w[2] + vp[12];
    float y = vp[1] * w[0] + vp[5] * w[1] + vp[9] * w[2] + vp[13];
    float rx = radius * sqrtf(vp[0] * vp[0] + vp[4] * vp[4] + vp[8] * vp[8]);
    return fabsf(x) <= 1.0f + rx && fabsf(y) <= 1.0f + rx;
}

/* Whether a rigid draw's bounds reach the cascade. */
static bool reaches(const NwCmd *c, const float vp[16])
{
    if (c->op == NW_CMD_SKIN) {
        return true;
    }
    float w[3], radius;
    bounds(c, w, &radius);
    return sphere_reaches(w, radius, vp);
}

static void cast(const NwPacket *p, const NwCmd *c, const float vp[16], GLuint ot_ibo)
{
    if (c->op == NW_CMD_SCENEPC) {
        nw_scenepc_cast(p, c, vp);
        return;
    }
    bool skin = c->op == NW_CMD_SKIN;
    const DepthProgram *d = &sh.depth[skin];
    glUseProgram(d->prog);
    glUniformMatrix4fv(d->world, 1, GL_FALSE, c->local);
    glUniformMatrix4fv(d->vp, 1, GL_FALSE, vp);
    int cutout = 0;
    float uvoff[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    if (c->mtl != NW_MTL_NONE) {
        const NwMtlSnap *m = &p->mtls[c->mtl];
        uvoff[0] = m->vu[0];
        uvoff[1] = m->vu[1];
        if (!skin && c->mesh->mesh.uvrow) {
            uvoff[2] = (float)m->row[0];
            uvoff[3] = (float)m->row[1];
        }
        bool test = m->gs.ate && (m->gs.atst == 5 || m->gs.atst == 6);
        GLuint tex = test ? nw_pclit_rgba((NwGpuTex *)m->tex) : 0;
        if (tex) {
            cutout = m->tex->tex.rgba8 ? 2 : 1;
            glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
            glBindTexture(GL_TEXTURE_2D, tex);
            glActiveTexture(GL_TEXTURE0);
            glUniform1f(d->aref, (float)m->gs.aref);
        }
    }
    glUniform1i(d->cutout, cutout);
    glUniform4fv(d->uvoff, 1, uvoff);
    if (skin) {
        glUniform1i(d->joints, (GLint)c->first * 4);
        glUniform2i(d->blend, (GLint)c->weights, c->skin->delta_tex ? (GLint)c->nweights : 0);
        if (c->skin->delta_tex) {
            glActiveTexture(GL_TEXTURE0 + UNIT_DELTAS);
            glBindTexture(GL_TEXTURE_BUFFER, c->skin->delta_tex);
            glActiveTexture(GL_TEXTURE0);
        }
        glBindVertexArray(c->skin->vao);
        glDrawElements(GL_TRIANGLES, (GLsizei)(c->skin->skin.ntris * 3), GL_UNSIGNED_INT, NULL);
        return;
    }
    glBindVertexArray(c->mesh->vao);
    if (c->op == NW_CMD_DRAW_OT) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ot_ibo);
        glDrawElements(GL_TRIANGLES, (GLsizei)c->count, GL_UNSIGNED_INT,
                       (const void *)(uintptr_t)(c->first * sizeof(uint32_t)));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, c->mesh->ibo);
    } else {
        glDrawElements(GL_TRIANGLES, (GLsizei)(c->mesh->mesh.ntris * 3), GL_UNSIGNED_INT, NULL);
    }
}

/* Whether a draw may stand between the spot and what it lights: its bounds meet the spot's sphere. Skinned draws
   carry no bounds here: always. */
static bool reaches_spot(const NwCmd *c, const float pos[3], float radius)
{
    if (c->op == NW_CMD_SKIN) {
        return true;
    }
    float w[3], r;
    bounds(c, w, &r);
    float d[3] = { w[0] - pos[0], w[1] - pos[1], w[2] - pos[2] };
    return d[0] * d[0] + d[1] * d[1] + d[2] * d[2] <= (radius + r) * (radius + r);
}

/* Picks the listed spots nearest the camera, lit and not too far to be seen shading anything, and draws their maps. */
static void spot_frame(const NwPacket *p, const NwPcShadow *s, uint32_t view, const float cam[3], GLuint ot_ibo)
{
    float score[NW_PCSHADOW_SPOTS];
    int order[NW_PCSHADOW_SPOTS], n = 0;
    for (uint32_t i = 0; i < s->spots; i++) {
        sh.spot_map[i] = -1;
        const float *q = s->spot[i].pos;
        float d = sqrtf((q[0] - cam[0]) * (q[0] - cam[0]) + (q[1] - cam[1]) * (q[1] - cam[1]) +
                        (q[2] - cam[2]) * (q[2] - cam[2]));
        score[i] = d - s->spot[i].radius;
        if (s->spot[i].live <= 0.0f || score[i] > s->range) {
            continue;
        }
        int at = n++;
        while (at > 0 && score[order[at - 1]] > score[i]) {
            order[at] = order[at - 1];
            at--;
        }
        order[at] = (int)i;
    }
    int picked = n < NW_PCSHADOW_SPOT_MAPS ? n : NW_PCSHADOW_SPOT_MAPS;
    if (!picked || !spot_maps()) {
        return;
    }
    glViewport(0, 0, SPOT_SIZE, SPOT_SIZE);
    for (int m = 0; m < picked; m++) {
        const int i = order[m];
        spot_view(s->spot[i].pos, s->spot[i].aim, s->spot[i].outer, s->spot[i].radius, sh.spot_vp[m]);
        sh.spot_map[i] = m;
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, sh.spot_tex, 0, m);
        glClear(GL_DEPTH_BUFFER_BIT);
        for (uint32_t k = 0; k < p->ncmds; k++) {
            const NwCmd *cmd = &p->cmds[k];
            if (caster_kind(p, cmd, view) && !backdrop(cmd, cam, s->range) &&
                reaches_spot(cmd, s->spot[i].pos, s->spot[i].radius)) {
                cast(p, cmd, sh.spot_vp[m], ot_ibo);
            }
        }
    }
    sh.spot_maps = picked;
}

bool nw_pcshadow_frame(const NwPacket *p, unsigned int ot_ibo)
{
    sh.active = false;
    sh.spot_maps = 0;
    if (sh.off < 0) {
        const char *env = SDL_getenv("NUWORLD_PCSHADOW");
        sh.off = env && !SDL_strcmp(env, "off");
    }
    const NwPcShadow *s = &p->pcshadow;
    if ((!s->on && !s->spots) || sh.off) {
        return false;
    }
    uint32_t view = UINT32_MAX;
    for (uint32_t i = 0; i < p->ncmds && view == UINT32_MAX; i++) {
        view = p->cmds[i].pclight != NW_PCLIGHT_NONE ? p->cmds[i].view : UINT32_MAX;
    }
    if (view == UINT32_MAX || view >= p->nviews || !programs() || (s->on && !maps(s->size))) {
        return false;
    }
    const float *cam = &p->views[view].cam[12];
    const float radius[CASCADES] = { s->range * 0.25f, s->range };
    for (int c = 0; c < CASCADES; c++) {
        cascade(s->dir, cam, radius[c], s->size, sh.vp[c]);
        memcpy(sh.sphere[c], cam, 3 * sizeof(float));
        sh.sphere[c][3] = radius[c];
    }
    memcpy(sh.colour, s->colour, sizeof(sh.colour));
    glBindFramebuffer(GL_FRAMEBUFFER, sh.fbo);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_BLEND);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glDepthMask(GL_TRUE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 2.0f);
    if (s->on) {
        glViewport(0, 0, s->size, s->size);
    }
    for (int c = 0; c < CASCADES && s->on; c++) {
        for (int all = 0; all < 2; all++) {
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, sh.tex, 0, c * 2 + all);
            glClear(GL_DEPTH_BUFFER_BIT);
            for (uint32_t i = 0; i < p->ncmds; i++) {
                const NwCmd *cmd = &p->cmds[i];
                int kind = caster_kind(p, cmd, view);
                if ((kind == 2 || (kind == 1 && all && !backdrop(cmd, cam, s->range))) && reaches(cmd, sh.vp[c])) {
                    cast(p, cmd, sh.vp[c], ot_ibo);
                }
            }
        }
    }
    if (s->spots) {
        spot_frame(p, s, view, cam, ot_ibo);
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDrawBuffer(GL_COLOR_ATTACHMENT0);
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    sh.view = view;
    sh.active = s->on;
    return true;
}

int nw_pcshadow_spot_map(int listed)
{
    return sh.spot_maps && listed >= 0 && listed < NW_PCSHADOW_SPOTS ? sh.spot_map[listed] : -1;
}

void nw_pcshadow_spot_uniforms(int map, int vp)
{
    glActiveTexture(GL_TEXTURE0 + UNIT_SPOT);
    glBindTexture(GL_TEXTURE_2D_ARRAY, sh.spot_tex);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(map, UNIT_SPOT);
    glUniformMatrix4fv(vp, NW_PCSHADOW_SPOT_MAPS, GL_FALSE, sh.spot_vp[0]);
}

bool nw_pcshadow_active(void)
{
    return sh.active;
}

unsigned int nw_pcshadow_view(void)
{
    return sh.view;
}

void nw_pcshadow_uniforms(int map, int vp, int sphere, int info, int layer)
{
    glActiveTexture(GL_TEXTURE0 + UNIT_SHADOW);
    glBindTexture(GL_TEXTURE_2D_ARRAY, sh.tex);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(map, UNIT_SHADOW);
    glUniformMatrix4fv(vp, CASCADES, GL_FALSE, sh.vp[0]);
    glUniform4fv(sphere, CASCADES, sh.sphere[0]);
    glUniform4f(info, 1.0f, 1.0f / (float)sh.size, 0.0005f, (float)layer);
}

static void receive(const NwCmd *c, const float lv[16], int count, const void *first);

void nw_pcshadow_receive(const NwPacket *p, const NwCmd *c, int program, const float lv[16], const NwVuMaterial *m,
                         int count, const void *first)
{
    (void)p;
    if (!sh.active || c->view != sh.view || c->pclight != NW_PCLIGHT_NONE || c->heroes_black ||
        (c->op != NW_CMD_DRAW && c->op != NW_CMD_DRAW_OT) || !c->mesh ||
        (program != NW_VU_TRICU && program != NW_VU_TRIC && program != NW_VU_TRICDV) || m->state.abe ||
        m->state.zmsk || m->state.ate || m->fx[0] != 0.0f || !reaches(c, sh.vp[CASCADES - 1])) {
        return;
    }
    receive(c, lv, count, first);
}

void nw_pcshadow_receive_scene(const NwCmd *c, const float lv[16], const float centre[3], float radius, int count,
                               const void *first)
{
    if (!sh.active || c->view != sh.view || c->heroes_black || !sphere_reaches(centre, radius, sh.vp[CASCADES - 1])) {
        return;
    }
    receive(c, lv, count, first);
}

/* Multiplies the drawn pixels by the moving objects' shadow (the bound vertex array and indices). */
static void receive(const NwCmd *c, const float lv[16], int count, const void *first)
{
    const ReceiveProgram *r = &sh.receive;
    glUseProgram(r->prog);
    glUniformMatrix4fv(r->lv, 1, GL_FALSE, lv);
    glUniformMatrix4fv(r->world, 1, GL_FALSE, c->local);
    glUniform3fv(r->colour, 1, sh.colour);
    nw_pcshadow_uniforms(r->map, r->vp, r->sphere, r->info, 0);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_ONE);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(-1.0f, -2.0f);
    glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, first);
    glDisable(GL_POLYGON_OFFSET_FILL);
}

void nw_pcshadow_shutdown(void)
{
    if (sh.tex) {
        glDeleteTextures(1, &sh.tex);
    }
    if (sh.spot_tex) {
        glDeleteTextures(1, &sh.spot_tex);
    }
    if (sh.fbo) {
        glDeleteFramebuffers(1, &sh.fbo);
    }
    for (int i = 0; i < 2; i++) {
        if (sh.depth[i].prog) {
            glDeleteProgram(sh.depth[i].prog);
        }
    }
    if (sh.receive.prog) {
        glDeleteProgram(sh.receive.prog);
    }
    memset(&sh, 0, sizeof(sh));
    sh.off = -1;
}
