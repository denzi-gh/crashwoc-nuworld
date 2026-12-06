/* The effect materials of the PC models' parts, render thread (gfx/modelpcfx.h). */
#include "gfx/modelpcfx.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/mtl.h"
#include "gfx/packet.h"
#include "gfx/pclit.h"
#include "gfx/pcprog.h"
#include "gfx/rndr.h"
#include "gfx/vu.h"
#include "platform/log.h"

/* modelpcfx.vert.glsl's kinds: modelpc.vert.glsl's numbers. */
enum { KIND_SKIN, KIND_TRIC, KIND_TRICDV, KIND_UNLIT, KIND_ALPHA = 5, KIND_NONE };
enum { UNIT_POOL = 3, UNIT_WEIGHTS = 4, UNIT_DELTAS = 5, UNIT_TEX = 11 };

/* A glow is so many shells, from the nearest: wider each, the colour shared out, so it fades outwards; each pushed
   so far back (the part's units) behind the part, along the eye's rays. */
#define GLOW_SHELLS 6
#define GLOW_PUSH 0.04f

typedef struct FxProgram {
    GLuint prog;
    GLint lv, kind, diffuse, uvoff, ambient, dir, col, fx, textured, atest, joints, blend, format;
    bool tried;
} FxProgram;

static FxProgram programs[2]; /* rigid, skinned */

static const FxProgram *fx_program(bool skinned)
{
    FxProgram *p = &programs[skinned];
    if (p->tried) {
        return p->prog ? p : NULL;
    }
    p->tried = true;
    GLuint prog = p->prog = nw_pc_program("modelpcfx.vert.glsl", "modelpcfx.frag.glsl", NULL, skinned);
    if (!prog) {
        return NULL;
    }
    p->lv = glGetUniformLocation(prog, "u_lv");
    p->kind = glGetUniformLocation(prog, "u_kind");
    p->diffuse = glGetUniformLocation(prog, "u_diffuse");
    p->uvoff = glGetUniformLocation(prog, "u_uvoff");
    p->ambient = glGetUniformLocation(prog, "u_ambient");
    p->dir = glGetUniformLocation(prog, "u_dir");
    p->col = glGetUniformLocation(prog, "u_col");
    p->fx = glGetUniformLocation(prog, "u_fx");
    p->textured = glGetUniformLocation(prog, "u_textured");
    p->atest = glGetUniformLocation(prog, "u_atest");
    p->joints = glGetUniformLocation(prog, "u_joints");
    p->blend = glGetUniformLocation(prog, "u_blend");
    p->format = glGetUniformLocation(prog, "u_format");
    nw_gl_colour_use(prog);
    glUniform1i(glGetUniformLocation(prog, "u_tex"), UNIT_TEX);
    glUniform1i(glGetUniformLocation(prog, "u_pool"), UNIT_POOL);
    glUniform1i(glGetUniformLocation(prog, "u_weights"), UNIT_WEIGHTS);
    glUniform1i(glGetUniformLocation(prog, "u_deltas"), UNIT_DELTAS);
    return p;
}

void nw_modelpcfx_shutdown(void)
{
    for (int k = 0; k < 2; k++) {
        if (programs[k].prog) {
            nw_gl_colour_delete(programs[k].prog);
        }
        programs[k] = (FxProgram){ 0 };
    }
}

bool nw_modelpcfx_material(const NwVuMaterial *m)
{
    return m->fx[0] == (float)NW_MTL_FX_VORTEX || m->fx[0] == (float)NW_MTL_FX_METAL ||
           m->fx[0] == (float)NW_MTL_FX_GLOSS;
}

static int fx_kind(const NwCmd *c, int program)
{
    if (c->op == NW_CMD_SKIN) {
        return program == NW_VU_SKIN ? KIND_SKIN : KIND_NONE;
    }
    switch (program) {
    case NW_VU_TRIC: return KIND_TRIC;
    case NW_VU_TRICDV: return KIND_TRICDV;
    case NW_VU_TRICU: return KIND_UNLIT;
    case NW_VU_TRICA: return KIND_ALPHA;
    default: return KIND_NONE;
    }
}

/* Whether the effect has a glow: a colour and a width in its last four values. The gradient letters have none
   (gloss with a negative mode): theirs are their gradient's. */
static bool fx_glows(const NwVuMaterial *m)
{
    if ((m->fx[0] == (float)NW_MTL_FX_GLOSS && m->fx[11] < 0.0f) || m->fx[15] <= 0.0f) {
        return false;
    }
    return m->fx[12] > 0.0f || m->fx[13] > 0.0f || m->fx[14] > 0.0f;
}

bool nw_modelpcfx_draw(const NwPacket *p, const NwCmd *c, int program, const NwVuObject *o, const NwVuMaterial *m,
                       const NwPcLitModel *part)
{
    int kind = fx_kind(c, program);
    if (kind == KIND_NONE || !nw_modelpcfx_material(m) || c->heroes_black || m->zclut || m->dst) {
        return false;
    }
    /* The material by its file's fields, or by the game's state once the game has changed it (gfx/modelpcmtl.h). */
    NwPcMtlDraw look;
    if (m->pc.set) {
        nw_modelpcmtl_draw(&m->pc, &look);
    } else if (!nw_modelpcmtl_legacy(&m->state, &look)) {
        return false;
    }
    const NwMtlBlend blend = look.blend;
    if (look.blended && blend.as_colour) {
        return false;
    }
    /* Only the metal reads the material's texture, for its grain. */
    GLuint texture = 0;
    uint32_t levels = 0;
    if (m->fx[0] == (float)NW_MTL_FX_METAL && m->tex && m->tex->index) {
        const NwMtlSnap *snap = c->mtl != NW_MTL_NONE ? &p->mtls[c->mtl] : NULL;
        NwGpuTex *gpu = snap && snap->tex && m->tex == &snap->tex->gl ? (NwGpuTex *)snap->tex : NULL;
        texture = gpu && !m->tex->surface ? nw_pclit_rgba(gpu) : 0;
        if (!texture) {
            return false;
        }
        levels = nw_gpu_tex_levels(gpu);
    }
    bool skin = c->op == NW_CMD_SKIN;
    const FxProgram *prog = fx_program(skin);
    if (!prog) {
        return false;
    }
    static bool said;
    if (!said) {
        said = true;
        nw_log_info(NW_LOG_GFX, "modelpc: effect materials are drawn from their parts");
    }
    nw_gl_colour_use(prog->prog);
    nw_gl_colour_texture(prog->prog, false);
    glUniformMatrix4fv(prog->lv, 1, GL_FALSE, o->lv);
    glUniform1i(prog->kind, kind);
    glUniform4fv(prog->diffuse, 1, m->diffuse);
    glUniform4fv(prog->uvoff, 1, m->uvoff);
    glUniform4fv(prog->ambient, 1, o->ambient);
    glUniform4fv(prog->dir, 3, o->lightdir[0]);
    glUniform4fv(prog->col, 3, o->lightcol[0]);
    glUniform4fv(prog->fx, 4, m->fx);
    glUniform4i(prog->format, part->format[0], part->format[1], part->format[2], part->format[3]);
    glUniform1i(prog->textured, texture != 0);
    if (texture) {
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        glBindTexture(GL_TEXTURE_2D, texture);
        if (m->pc.set) {
            nw_pclit_sample_part(m, &look, levels);
        } else {
            nw_pclit_sample(&m->state, levels);
        }
        glActiveTexture(GL_TEXTURE0);
    }
    if (skin) {
        glUniform1i(prog->joints, (GLint)c->first * 4);
        glUniform2i(prog->blend, (GLint)c->weights, part->delta_texture ? (GLint)c->nweights : 0);
        if (part->delta_texture) {
            glActiveTexture(GL_TEXTURE0 + UNIT_DELTAS);
            glBindTexture(GL_TEXTURE_BUFFER, part->delta_texture);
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
    static const GLenum ztst[4] = { GL_NEVER, GL_ALWAYS, GL_LEQUAL, GL_LESS };
    glDepthFunc(ztst[look.depth & 3]);
    bool alpha = nw_pclit_alpha_on();
    NwMtlPass *pass = look.pass;
    uint32_t n = look.passes;
    if (nw_gl_fog_floor_wanted()) {
        n = nw_mtl_floor_passes(pass, n);
    }
    for (uint32_t k = 0; k < n; k++) {
        nw_gl_fog_floor(pass[k].floor);
        glUniform4i(prog->atest, look.compare, look.threshold, pass[k].failed, 0);
        glColorMask(pass[k].rgb, pass[k].rgb, pass[k].rgb, pass[k].alpha && alpha);
        glDepthMask(pass[k].z);
        glDrawElements(GL_TRIANGLES, part->count, part->index_type, NULL);
    }
    if (!fx_glows(m)) {
        return true;
    }
    /* The glow: after the part, added over the frame, under what is nearer; the frame's alpha and depth kept. */
    NwMtlBlend none = { 0 };
    nw_gl_fog_draw((NwGlFogKind)nw_mtl_fog_kind(false, &none), GL_FUNC_ADD, GL_ZERO);
    nw_gl_fog_floor(false);
    glUniform4i(prog->atest, 1, 0, 0, 0); /* every pixel of a shell */
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, alpha);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
    glDepthMask(GL_FALSE);
    for (int k = 0; k < GLOW_SHELLS; k++) {
        float shell[NW_MTL_FX_LEN];
        memcpy(shell, m->fx, sizeof(shell));
        shell[0] = (float)NW_MTL_FX_HALO;
        shell[1] = GLOW_PUSH;
        shell[15] = m->fx[15] * (float)(k + 1) / GLOW_SHELLS;
        for (int i = 12; i < 15; i++) {
            shell[i] = m->fx[i] * 2.0f / GLOW_SHELLS;
        }
        glUniform4fv(prog->fx, 4, shell);
        glDrawElements(GL_TRIANGLES, part->count, part->index_type, NULL);
    }
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    return true;
}
