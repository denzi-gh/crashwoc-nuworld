/* The PC models' renderer, render thread (gfx/modelpc.h): a model's parts uploaded as the file holds them, a vertex
   array per part with the format's uses for attribute locations, and a draw handed to the PC lighting with the
   part for vertices. */
#include "gfx/modelpc.h"
#include "gfx/modelpc_internal.h"
#include "gfx/modelpcfx.h"

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/mtl.h"
#include "gfx/packet.h"
#include "gfx/pclit.h"
#include "gfx/pcprog.h"
#include "gfx/scenetexture.h"
#include "gfx/vu.h"
#include "platform/log.h"

#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif

/* modelpc.vert.glsl's location of the renderer's own stream; the others are the uses' numbers. */
enum { LOC_RUN = 12 };

/* An element's attribute, at the location of its use. The uses the vertex shader does not read are left out. */
static void element_pointer(const NUGSCNPCELEMENT_s *e, uint32_t stride)
{
    static const struct {
        GLint size;
        GLenum type;
        GLboolean normalised, integer;
    } types[NUHGOBJPC_TYPES] = {
        [NUGSCNPC_F32X2] = { 2, GL_FLOAT, GL_FALSE, GL_FALSE },
        [NUGSCNPC_F32X3] = { 3, GL_FLOAT, GL_FALSE, GL_FALSE },
        [NUGSCNPC_F32X4] = { 4, GL_FLOAT, GL_FALSE, GL_FALSE },
        [NUGSCNPC_F16X2] = { 2, GL_HALF_FLOAT, GL_FALSE, GL_FALSE },
        [NUGSCNPC_F16X4] = { 4, GL_HALF_FLOAT, GL_FALSE, GL_FALSE },
        [NUGSCNPC_SNORM16X2_OCT] = { 2, GL_SHORT, GL_TRUE, GL_FALSE },
        [NUGSCNPC_SNORM16X4] = { 4, GL_SHORT, GL_TRUE, GL_FALSE },
        [NUGSCNPC_UNORM8X4] = { 4, GL_UNSIGNED_BYTE, GL_TRUE, GL_FALSE },
        [NUGSCNPC_U8X4] = { 4, GL_UNSIGNED_BYTE, GL_FALSE, GL_TRUE },
        [NUHGOBJPC_U16X4] = { 4, GL_UNSIGNED_SHORT, GL_FALSE, GL_TRUE },
        [NUHGOBJPC_UNORM16X4] = { 4, GL_UNSIGNED_SHORT, GL_TRUE, GL_FALSE },
    };
    if (e->type >= SDL_arraysize(types) || !types[e->type].size || e->use == NUGSCNPC_USE_TANGENT ||
        e->use == NUGSCNPC_USE_UV1) {
        return;
    }
    const void *at = (const void *)(uintptr_t)e->offset;
    glEnableVertexAttribArray(e->use);
    if (types[e->type].integer) {
        glVertexAttribIPointer(e->use, types[e->type].size, types[e->type].type, (GLsizei)stride, at);
    } else {
        glVertexAttribPointer(e->use, types[e->type].size, types[e->type].type, types[e->type].normalised,
                              (GLsizei)stride, at);
    }
}

static void upload_part(const NwGpuModelPC *model, ModelPart *part)
{
    glGenVertexArrays(1, &part->vao);
    glBindVertexArray(part->vao);
    for (int k = 0; k < 3; k++) {
        if (!part->stride[k]) {
            continue;
        }
        glGenBuffers(1, &part->vbo[k]);
        glBindBuffer(GL_ARRAY_BUFFER, part->vbo[k]);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)part->vertices * part->stride[k]),
                     model->staging + part->stream[k], GL_STATIC_DRAW);
        for (uint32_t i = 0; i < part->element_count; i++) {
            if (part->elements[i].stream == k) {
                element_pointer(&part->elements[i], part->stride[k]);
            }
        }
    }
    if (part->deltas) {
        glGenBuffers(1, &part->vbo[MODELPC_STREAM_RUNS]);
        glBindBuffer(GL_ARRAY_BUFFER, part->vbo[MODELPC_STREAM_RUNS]);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)part->vertices * 2 * sizeof(uint32_t)),
                     model->staging + part->stream[MODELPC_STREAM_RUNS], GL_STATIC_DRAW);
        glEnableVertexAttribArray(LOC_RUN);
        glVertexAttribIPointer(LOC_RUN, 2, GL_UNSIGNED_INT, 2 * sizeof(uint32_t), NULL);
        glGenBuffers(1, &part->delta_buffer);
        glBindBuffer(GL_TEXTURE_BUFFER, part->delta_buffer);
        glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)((size_t)part->deltas * 4 * sizeof(float)),
                     model->staging + part->delta, GL_STATIC_DRAW);
        glGenTextures(1, &part->delta_texture);
        glBindTexture(GL_TEXTURE_BUFFER, part->delta_texture);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, part->delta_buffer);
    }
    glGenBuffers(1, &part->ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, part->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)part->indices * part->index_size),
                 model->staging + part->index, GL_STATIC_DRAW);
}

void nw_modelpc_upload(NwGpuModelPC *model)
{
    if (!model || model->uploaded) {
        return;
    }
    for (uint32_t k = 0; k < model->part_count; k++) {
        upload_part(model, &model->parts[k]);
    }
    if (model->has_environment) {
        NUGSCNPCTEXTURE_s row = model->environment_row;
        row.data = model->staging + model->environment_at;
        model->environment = nw_scenetexture_upload(&row, false);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    SDL_free(model->staging);
    model->staging = NULL;
    model->uploaded = true;
}

void nw_modelpc_free(NwGpuModelPC *model)
{
    if (!model) {
        return;
    }
    for (uint32_t k = 0; k < model->part_count; k++) {
        ModelPart *part = &model->parts[k];
        if (part->vao) {
            glDeleteVertexArrays(1, &part->vao);
            glDeleteBuffers(MODELPC_STREAMS, part->vbo);
            glDeleteBuffers(1, &part->ibo);
        }
        if (part->delta_texture) {
            glDeleteTextures(1, &part->delta_texture);
            glDeleteBuffers(1, &part->delta_buffer);
        }
    }
    if (model->environment) {
        glDeleteTextures(1, &model->environment);
    }
    SDL_free(model->staging);
    SDL_free(model->parts);
    SDL_free(model);
}

static const NUGSCNPCELEMENT_s *element_of(const ModelPart *part, uint8_t use)
{
    for (uint32_t i = 0; i < part->element_count; i++) {
        if (part->elements[i].use == use) {
            return &part->elements[i];
        }
    }
    return NULL;
}

bool nw_modelpc_bind(const NwGpuModelPC *model, uint32_t part_row, bool skinned, NwPcLitModel *out)
{
    if (!model || !model->uploaded || part_row >= model->part_count) {
        return false;
    }
    const ModelPart *part = &model->parts[part_row];
    if (!part->vao || part->skinned != skinned || (part->index_size != 2 && part->index_size != 4)) {
        return false;
    }
    const NUGSCNPCELEMENT_s *normal = element_of(part, NUGSCNPC_USE_NORMAL);
    *out = (NwPcLitModel){
        .index_type = part->index_size == 2 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT,
        .delta_texture = part->delta_texture,
        .count = (int)part->indices,
        .format = { normal && normal->type == NUGSCNPC_SNORM16X2_OCT,
                    element_of(part, NUHGOBJPC_USE_NORMAL_JOINT) != NULL,
                    element_of(part, NUHGOBJPC_USE_JOINTS2) != NULL,
                    element_of(part, NUGSCNPC_USE_COLOUR) != NULL },
        .box = part->box,
        .environment = model->environment,
        .environment_strength = model->environment_strength,
        .environment_yaw = model->environment_yaw,
        .environment_levels = (int)model->environment_row.levels,
    };
    glBindVertexArray(part->vao);
    return true;
}

bool nw_modelpc_draw(const NwPacket *p, const NwCmd *c, const NwGpuModelPC *model, uint32_t part, int program,
                     const NwVuObject *o, const NwVuMaterial *m)
{
    NwPcLitModel source;
    if (!nw_modelpc_bind(model, part, c->op == NW_CMD_SKIN, &source)) {
        return false;
    }
    source.env = o->uv;
    source.frag = o->frag;
    /* A part its file shades `env` under the game's lambert program: the environment's UV matrix the env programs
       would have had, from the same lights. */
    NwVuObject env;
    if (m->pc.set && m->pc.shading == NW_PCMTL_SHADE_ENV && program != NW_VU_TRIXUV && program != NW_VU_SKINXUV &&
        c->light != NW_LIGHT_NONE && c->light < p->nlights) {
        nw_vu1init_uv(&env, c->local, &p->lights[c->light]);
        source.env = env.uv;
    }
    if (nw_modelpcfx_material(m)) {
        return nw_modelpcfx_draw(p, c, program, o, m, &source); /* the port's effects paint the part themselves */
    }
    return nw_pclit_draw_model(p, c, program, o->lv, m, &source);
}

/* The gems' programs, rigid and skinned: the part's vertices to the gem's own fragment shader. */
typedef struct GemProgram {
    GLuint prog;
    GLint lv, world, vp, eye, cam, tint, gem, viewport, joints, blend, format;
    bool tried;
} GemProgram;

static GemProgram gems[2];
enum { UNIT_POOL = 3, UNIT_WEIGHTS = 4, UNIT_DELTAS = 5, UNIT_BACKDROP = 8 };

static const GemProgram *gem_program(bool skinned)
{
    GemProgram *p = &gems[skinned];
    if (p->tried) {
        return p->prog ? p : NULL;
    }
    p->tried = true;
    GLuint prog = p->prog = nw_pc_program("modelpcgem.vert.glsl", "gem.frag.glsl", NULL, skinned);
    if (!prog) {
        return NULL;
    }
    p->lv = glGetUniformLocation(prog, "u_lv");
    p->world = glGetUniformLocation(prog, "u_world");
    p->vp = glGetUniformLocation(prog, "u_vp");
    p->eye = glGetUniformLocation(prog, "u_eye");
    p->cam = glGetUniformLocation(prog, "u_cam");
    p->tint = glGetUniformLocation(prog, "u_tint");
    p->gem = glGetUniformLocation(prog, "u_gem");
    p->viewport = glGetUniformLocation(prog, "u_viewport");
    p->joints = glGetUniformLocation(prog, "u_joints");
    p->blend = glGetUniformLocation(prog, "u_blend");
    p->format = glGetUniformLocation(prog, "u_format");
    nw_gl_colour_use(prog);
    glUniform1i(glGetUniformLocation(prog, "u_dst"), UNIT_BACKDROP);
    glUniform1i(glGetUniformLocation(prog, "u_pool"), UNIT_POOL);
    glUniform1i(glGetUniformLocation(prog, "u_weights"), UNIT_WEIGHTS);
    glUniform1i(glGetUniformLocation(prog, "u_deltas"), UNIT_DELTAS);
    return p;
}

bool nw_modelpc_gem(const NwCmd *c, const NwGpuModelPC *model, uint32_t part, const float lv[16], const NwVuGem *g,
                    unsigned int backdrop)
{
    bool skin = c->op == NW_CMD_SKIN;
    const GemProgram *p = gem_program(skin);
    NwPcLitModel source;
    if (!p || !nw_modelpc_bind(model, part, skin, &source)) {
        return false;
    }
    static bool said;
    if (!said) {
        said = true;
        nw_log_info(NW_LOG_GFX, "modelpc: gems are drawn from their parts");
    }
    nw_gl_colour_use(p->prog);
    nw_gl_colour_texture(p->prog, false);
    glUniformMatrix4fv(p->lv, 1, GL_FALSE, lv);
    glUniformMatrix4fv(p->world, 1, GL_FALSE, g->world);
    glUniformMatrix4fv(p->vp, 1, GL_FALSE, g->vp);
    glUniform3fv(p->eye, 1, g->eye);
    glUniformMatrix3fv(p->cam, 1, GL_FALSE, g->cam);
    glUniform3fv(p->tint, 1, g->tint);
    glUniform3i(p->gem, g->kind, g->role, g->panel);
    glUniform4f(p->viewport, (float)g->viewport[0], (float)g->viewport[1], (float)g->viewport[2],
                (float)g->viewport[3]);
    glUniform4i(p->format, source.format[0], source.format[1], source.format[2], source.format[3]);
    if (skin) {
        glUniform1i(p->joints, (GLint)c->first * 4);
        glUniform2i(p->blend, (GLint)c->weights, source.delta_texture ? (GLint)c->nweights : 0);
        if (source.delta_texture) {
            glActiveTexture(GL_TEXTURE0 + UNIT_DELTAS);
            glBindTexture(GL_TEXTURE_BUFFER, source.delta_texture);
        }
    }
    glActiveTexture(GL_TEXTURE0 + UNIT_BACKDROP);
    glBindTexture(GL_TEXTURE_2D, backdrop);
    glActiveTexture(GL_TEXTURE0);
    /* A stone is solid: over the frame unblended, with the fog of its own depth, nearer things kept. */
    NwMtlBlend none = { 0 };
    glDisable(GL_BLEND);
    nw_gl_fog_draw((NwGlFogKind)nw_mtl_fog_kind(false, &none), GL_FUNC_ADD, GL_ZERO);
    glDepthFunc(GL_LEQUAL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glDrawElements(GL_TRIANGLES, source.count, source.index_type, NULL);
    return true;
}

/* The silhouettes' programs, rigid and skinned: the part's place alone (the shadow maps' vertex shader). */
typedef struct FlatProgram {
    GLuint prog;
    GLint world, vp, joints, blend, format;
    bool tried;
} FlatProgram;

static FlatProgram flats[2];

bool nw_modelpc_silhouette(const NwCmd *c, const NwGpuModelPC *model, uint32_t part, const float lv[16])
{
    static const float identity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    bool skin = c->op == NW_CMD_SKIN;
    FlatProgram *p = &flats[skin];
    if (!p->tried) {
        p->tried = true;
        p->prog = nw_pc_program("modelpcdepth.vert.glsl", "modelpcflat.frag.glsl", NULL, skin);
        if (p->prog) {
            p->world = glGetUniformLocation(p->prog, "u_world");
            p->vp = glGetUniformLocation(p->prog, "u_vp");
            p->joints = glGetUniformLocation(p->prog, "u_joints");
            p->blend = glGetUniformLocation(p->prog, "u_blend");
            p->format = glGetUniformLocation(p->prog, "u_format");
            nw_gl_colour_use(p->prog);
            glUniform1i(glGetUniformLocation(p->prog, "u_pool"), UNIT_POOL);
            glUniform1i(glGetUniformLocation(p->prog, "u_weights"), UNIT_WEIGHTS);
            glUniform1i(glGetUniformLocation(p->prog, "u_deltas"), UNIT_DELTAS);
        }
    }
    NwPcLitModel source;
    if (!p->prog || !nw_modelpc_bind(model, part, skin, &source)) {
        return false;
    }
    static bool said;
    if (!said) {
        said = true;
        nw_log_info(NW_LOG_GFX, "modelpc: silhouettes are drawn from their parts");
    }
    nw_gl_colour_use(p->prog);
    glUniformMatrix4fv(p->world, 1, GL_FALSE, identity);
    glUniformMatrix4fv(p->vp, 1, GL_FALSE, lv);
    if (skin) {
        glUniform1i(p->joints, (GLint)c->first * 4);
        glUniform2i(p->blend, 0, 0); /* the pose alone, as the old silhouettes */
        glUniform4i(p->format, source.format[0], source.format[1], source.format[2], source.format[3]);
    }
    glDrawElements(GL_TRIANGLES, source.count, source.index_type, NULL);
    return true;
}

void nw_modelpc_shutdown(void)
{
    nw_modelpcfx_shutdown();
    for (int k = 0; k < 2; k++) {
        if (flats[k].prog) {
            nw_gl_colour_delete(flats[k].prog);
        }
        flats[k] = (FlatProgram){ 0 };
    }
    for (int k = 0; k < 2; k++) {
        if (gems[k].prog) {
            nw_gl_colour_delete(gems[k].prog);
        }
        gems[k] = (GemProgram){ 0 };
    }
}
