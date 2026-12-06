/* The PC scene's renderer, render thread (gfx/scenepc.h): a scene's buffers and textures made once, its meshes drawn
   with assets/shaders/scenepc.*.glsl. The shading follows the material (gsp-spec.md, MATL): the vertex colour as
   written (baked), or the legacy lights of the draw in float (the lambert modes), or the environment map's UVs (a
   specular pass the game hands a material); blending and the alpha test follow the material's GS registers as the
   PC-light path reads them (gfx/pclit.c). Colours in the game's units: 1 = 0x80. */
#include "gfx/scenepc.h"
#include "gfx/scenepc_internal.h"
#include "gfx/scenetexture.h"
#include "gfx/scenepc_option.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "data/image_tables.h"
#include "gfx/gl.h"
#include "gfx/mtl.h"
#include "gfx/packet.h"
#include "gfx/pclit.h"
#include "gfx/pcprog.h"
#include "gfx/pcshadow.h"
#include "gfx/pctarget.h"
#include "gfx/pcvolume.h"
#include "gfx/pcworld.h"
#include "gfx/vu.h"
#include "platform/log.h"

#ifndef GL_HALF_FLOAT
#define GL_HALF_FLOAT 0x140B
#endif
#ifndef GL_LINEAR_MIPMAP_LINEAR
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#endif
#ifndef GL_NEAREST_MIPMAP_LINEAR
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_RGBA16F
#define GL_RGBA16F 0x881A
#endif
#ifndef GL_TEXTURE_CUBE_MAP
#define GL_TEXTURE_CUBE_MAP 0x8513
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515
#endif

/* Texture units: the PC lighting's are fixed (pcshadow.c 12 and 13, pcvolume.c 7-10, pcworld.c 14 and 15); the
   texture shares pclit.c's unit, the depth a legacy unit every legacy draw binds again. */
#define UNIT_TEX 11
#define UNIT_MAPS 3       /* shading lit: the normal, emissive and ORM textures, 3 to 5 */
#define UNIT_FLOW UNIT_MAPS /* same sampler2D type; water and lit normals bind separately */
#define UNIT_PROBE0 0
#define UNIT_PROBE1 1
#define UNIT_CUBE 2
#define UNIT_DEPTH 6      /* the frame copy's depth, for the enhanced water */
#define UNIT_SHADOW 12
#define UNIT_SPOT 13
#define UNIT_VOLUME 7
#define UNIT_LIGHTS 14
#define UNIT_CELLS 15
/* Vertex attribute locations (scenepc.vert.glsl): a mesh's by NUGSCNPC_USE_*, a sprite's size where a mesh's
   tangent goes. */
enum { LOC_POSITION = NUGSCNPC_USE_POSITION, LOC_SIZE = NUGSCNPC_USE_TANGENT, LOC_UV0 = NUGSCNPC_USE_UV0,
       LOC_COLOUR = NUGSCNPC_USE_COLOUR };
#define GAME_ALPHA_SCALE (255.0f / 128.0f) /* a legacy texture's alpha byte: 0x80 = 1 */

/* scenepc.vert.glsl's u_kind */
enum { KIND_BAKED, KIND_LAMBERT, KIND_LAMBERT_ADD, KIND_LAMBERT_ALPHA, KIND_ENV, KIND_UNLIT, KIND_WATER, KIND_WATERUV,
       KIND_GLASS, KIND_LIT };
/* scenepc.frag.glsl's u_screenmode: the texture at the UV, mapped to the screen, or the frame copy mapped to it. */
enum { SCREEN_NONE, SCREEN_TEXTURE, SCREEN_COPY, SCREEN_SURFACE };

int nw_scenepc_sprite_mode(const NwCmd *c)
{
    const NwGpuScenePC *s = c->scenepc;
    if (!s || c->first < s->mesh_count || c->first - s->mesh_count >= s->set_count) {
        return 0;
    }
    return s->sets[c->first - s->mesh_count].mode == NUGSCNPC_SPRITE_FACE_Y ? 2 : 1;
}

/* --- Render thread: GL objects --------------------------------------------------------------------------------------- */

static void element_pointer(const NUGSCNPCELEMENT_s *e, uint32_t stride)
{
    static const struct {
        GLint size;
        GLenum type;
        GLboolean normalised;
    } types[] = {
        [NUGSCNPC_F32X2] = { 2, GL_FLOAT, GL_FALSE },       [NUGSCNPC_F32X3] = { 3, GL_FLOAT, GL_FALSE },
        [NUGSCNPC_F32X4] = { 4, GL_FLOAT, GL_FALSE },       [NUGSCNPC_F16X2] = { 2, GL_HALF_FLOAT, GL_FALSE },
        [NUGSCNPC_F16X4] = { 4, GL_HALF_FLOAT, GL_FALSE },  [NUGSCNPC_SNORM16X2_OCT] = { 2, GL_SHORT, GL_TRUE },
        [NUGSCNPC_SNORM16X4] = { 4, GL_SHORT, GL_TRUE },    [NUGSCNPC_UNORM8X4] = { 4, GL_UNSIGNED_BYTE, GL_TRUE },
    };
    if (e->type == NUGSCNPC_U8X4) {
        glEnableVertexAttribArray(e->use);
        glVertexAttribIPointer(e->use, 4, GL_UNSIGNED_BYTE, (GLsizei)stride, (const void *)(uintptr_t)e->offset);
        return;
    }
    if (e->type >= SDL_arraysize(types) || !types[e->type].size) {
        return;
    }
    glEnableVertexAttribArray(e->use);
    glVertexAttribPointer(e->use, types[e->type].size, types[e->type].type, types[e->type].normalised,
                          (GLsizei)stride, (const void *)(uintptr_t)e->offset);
}

static void upload_format(NwGpuScenePC *s, Format *fmt)
{
    glGenVertexArrays(1, &fmt->vao);
    glBindVertexArray(fmt->vao);
    for (int k = 0; k < 2; k++) {
        if (!fmt->stride[k]) {
            continue;
        }
        glGenBuffers(1, &fmt->vbo[k]);
        glBindBuffer(GL_ARRAY_BUFFER, fmt->vbo[k]);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)fmt->vertices * fmt->stride[k]), fmt->stream[k],
                     GL_STATIC_DRAW);
        for (uint32_t i = 0; i < fmt->element_count; i++) {
            if (fmt->elements[i].stream == k) {
                element_pointer(&fmt->elements[i], fmt->stride[k]);
            }
        }
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->ibo);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void upload_sprites(NwGpuScenePC *s)
{
    if (!s->sprite_vertex_count) {
        return;
    }
    glGenVertexArrays(1, &s->sprite_vao);
    glBindVertexArray(s->sprite_vao);
    glGenBuffers(1, &s->sprite_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, s->sprite_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)s->sprite_vertex_count * sizeof(SpriteVertex)),
                 s->sprite_vertices, GL_STATIC_DRAW);
    const GLsizei stride = sizeof(SpriteVertex);
    glEnableVertexAttribArray(LOC_POSITION);
    glVertexAttribPointer(LOC_POSITION, 3, GL_FLOAT, GL_FALSE, stride, (const void *)offsetof(SpriteVertex, pos));
    glEnableVertexAttribArray(LOC_UV0);
    glVertexAttribPointer(LOC_UV0, 2, GL_FLOAT, GL_FALSE, stride, (const void *)offsetof(SpriteVertex, corner));
    glEnableVertexAttribArray(LOC_SIZE);
    glVertexAttribPointer(LOC_SIZE, 2, GL_FLOAT, GL_FALSE, stride, (const void *)offsetof(SpriteVertex, size));
    glEnableVertexAttribArray(LOC_COLOUR);
    glVertexAttribPointer(LOC_COLOUR, 4, GL_FLOAT, GL_FALSE, stride, (const void *)offsetof(SpriteVertex, colour));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->ibo);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void upload_texture(NwGpuScenePC *s, Texture *t)
{
    NUGSCNPCTEXTURE_s source={.width=t->width,.height=t->height,.levels=(uint8_t)t->levels,
        .format=(uint8_t)t->format,.flags=(uint8_t)t->flags,.alpha_scale=t->alpha_scale,
        .data=s->texels+t->at,.size=t->size};
    const char *option=SDL_getenv("NUWORLD_BC");
    glActiveTexture(GL_TEXTURE0+UNIT_TEX);
    t->gl=nw_scenetexture_upload(&source,option && !SDL_strcmp(option,"decode"));
    glActiveTexture(GL_TEXTURE0);
}

void nw_scenepc_upload(NwGpuScenePC *s)
{
    if (!s || s->uploaded) {
        return;
    }
    glGenBuffers(1, &s->ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)((size_t)s->index_count * sizeof(uint32_t)), s->indices,
                 GL_STATIC_DRAW);
    for (uint32_t f = 0; f < s->format_count; f++) {
        upload_format(s, &s->formats[f]);
    }
    upload_sprites(s);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    for (uint32_t k = 0; k < s->texture_count; k++) {
        upload_texture(s, &s->textures[k]);
    }
    nw_scenepc_free_staging(s);
    s->uploaded = true;
}

void nw_scenepc_free(NwGpuScenePC *s)
{
    if (!s) {
        return;
    }
    for (uint32_t f = 0; f < s->format_count; f++) {
        Format *fmt = &s->formats[f];
        if (fmt->vao) {
            glDeleteVertexArrays(1, &fmt->vao);
        }
        for (int k = 0; k < 2; k++) {
            if (fmt->vbo[k]) {
                glDeleteBuffers(1, &fmt->vbo[k]);
            }
        }
    }
    for (uint32_t k = 0; k < s->texture_count; k++) {
        if (s->textures[k].gl) {
            glDeleteTextures(1, &s->textures[k].gl);
        }
    }
    if (s->sprite_vao) {
        glDeleteVertexArrays(1, &s->sprite_vao);
        glDeleteBuffers(1, &s->sprite_vbo);
    }
    if (s->ibo) {
        glDeleteBuffers(1, &s->ibo);
    }
    nw_scenepc_free_host(s);
}

/* --- Render thread: drawing ------------------------------------------------------------------------------------------ */

typedef struct Program {
    GLuint prog;
    GLint lv, kind, diffuse, uvoff, ambient, dir, col, uv, attribs, texmode, texalpha, lod, atest, sprite, spritemode;
    GLint waves, water, screen, screenmode, surface, retail, alpha_sampler;
    GLint wfx, depthab, eye, sun, suncol, wtime, flow, water_maps, water_params, cube_lod;
    /* shading lit: the PC lighting's uniforms (gfx/pcworld.h, pcvolume.h, pcshadow.h) */
    GLint world, litmode, shadow_map, shadow_vp, shadow_sphere, shadow_info, spot_map, spot_vp, maps, emissive, pbr, linear_colour;
    NwPcWorldLocations lights;
    NwPcVolumeLocations volume;
    GLint ibl_map, ibl_params, probe_min, probe_max, probe_capture, probe_lod;

} Program;

/* The shadows' depth of a mesh (scenepcdepth.*.glsl). */
typedef struct DepthProgram {
    GLuint prog;
    GLint world, vp, uvoff, cutout, aref, texalpha;
} DepthProgram;

static struct {
    Program program;
    DepthProgram depth;
    bool depth_tried;
    bool tried;
    bool probe_active;
    bool alpha_writes;
    bool warned_program[NW_VU_PROGRAMS + 1];
    float waves[32][4];
    float seconds; /* the frame's game time: the enhanced water's ripples */
    /* The frame copy the water passes read: the viewport's pixels as the first water pass of a run finds them. */
    NwPcTarget copy;
    GLint copy_vp[4];
    bool copy_hdr;
    bool copied;
    float copy_grab_scale;
    /* With the enhanced water, the copy's depth too (as the viewport's depth buffer: depth 24, stencil 8); false
       once a copy of it failed, for the surface the copy was made for. */
    NwPcTarget copy_z;
    bool depth_ok;
    /* A sorted mesh's triangles in this draw's order, and the room for ordering them. */
    GLuint sort_ibo;
    uint32_t *sort_indices;
    uint64_t *sort_keys;
    uint32_t sort_cap;
} sp = { .alpha_writes = true };

/* [video] water (gfx/scenepc_option.h): the PC scenes' water retail or enhanced. */
static SDL_AtomicInt water_option;

void nw_scenepc_set_water(int quality)
{
    SDL_SetAtomicInt(&water_option, quality < 0 ? 0 : quality > 2 ? 2 : quality);
}

static int water_quality(void)
{
    const char *env = SDL_getenv("NUWORLD_WATER");
    if (env && (!SDL_strcmp(env, "enhanced_high") || !SDL_strcmp(env, "enhanced-high") || !SDL_strcmp(env, "high"))) return 2;
    if (env && (!SDL_strcmp(env, "enhanced") || !SDL_strcmp(env, "debug"))) {
        return 1;
    }
    if (env && !SDL_strcmp(env, "retail")) {
        return 0;
    }
    return SDL_GetAtomicInt(&water_option);
}

static const Program *scene_program(void)
{
    Program *p = &sp.program;
    if (sp.tried) {
        return p->prog ? p : NULL;
    }
    sp.tried = true;
    p->prog = nw_pc_program("scenepc.vert.glsl", "scenepc.frag.glsl", "pcshadow.glsl pcvolume.glsl pctone.glsl pcworld.glsl",
                            false);
    if (!p->prog) {
        return NULL;
    }
    GLuint g = p->prog;
    p->lv = glGetUniformLocation(g, "u_lv");
    p->kind = glGetUniformLocation(g, "u_kind");
    p->diffuse = glGetUniformLocation(g, "u_diffuse");
    p->uvoff = glGetUniformLocation(g, "u_uvoff");
    p->ambient = glGetUniformLocation(g, "u_ambient");
    p->dir = glGetUniformLocation(g, "u_dir");
    p->col = glGetUniformLocation(g, "u_col");
    p->uv = glGetUniformLocation(g, "u_uv");
    p->attribs = glGetUniformLocation(g, "u_attribs");
    p->texmode = glGetUniformLocation(g, "u_texmode");
    p->texalpha = glGetUniformLocation(g, "u_texalpha");
    p->lod = glGetUniformLocation(g, "u_lod");
    p->atest = glGetUniformLocation(g, "u_atest");
    p->sprite = glGetUniformLocation(g, "u_sprite");
    p->spritemode = glGetUniformLocation(g, "u_spritemode");
    p->waves = glGetUniformLocation(g, "u_waves");
    p->water = glGetUniformLocation(g, "u_water");
    p->screen = glGetUniformLocation(g, "u_screen");
    p->screenmode = glGetUniformLocation(g, "u_screenmode");
    p->surface = glGetUniformLocation(g, "u_surface");
    p->retail = glGetUniformLocation(g, "u_retail");
    p->alpha_sampler = glGetUniformLocation(g, "u_alpha_sampler");
    p->wfx = glGetUniformLocation(g, "u_wfx");
    p->depthab = glGetUniformLocation(g, "u_depthab");
    p->eye = glGetUniformLocation(g, "u_eye");
    p->sun = glGetUniformLocation(g, "u_sun");
    p->suncol = glGetUniformLocation(g, "u_suncol");
    p->wtime = glGetUniformLocation(g, "u_wtime");
    p->flow = glGetUniformLocation(g, "u_flow");
    p->world = glGetUniformLocation(g, "u_world");
    p->litmode = glGetUniformLocation(g, "u_litmode");
    p->shadow_map = glGetUniformLocation(g, "u_shadow_map");
    p->shadow_vp = glGetUniformLocation(g, "u_shadow_vp");
    p->shadow_sphere = glGetUniformLocation(g, "u_shadow_sphere");
    p->shadow_info = glGetUniformLocation(g, "u_shadow_info");
    p->spot_map = glGetUniformLocation(g, "u_spot_map");
    p->spot_vp = glGetUniformLocation(g, "u_spot_vp");
    p->maps = glGetUniformLocation(g, "u_maps");
    p->emissive = glGetUniformLocation(g, "u_emissive");
    p->pbr = glGetUniformLocation(g, "u_pbr");
    p->linear_colour = glGetUniformLocation(g, "u_linear_colour");
    p->water_maps = glGetUniformLocation(g, "u_water_maps");
    p->water_params = glGetUniformLocation(g, "u_water_params");
    p->cube_lod = glGetUniformLocation(g, "u_cube_lod");
    p->ibl_map = glGetUniformLocation(g, "u_ibl_map");
    p->ibl_params = glGetUniformLocation(g, "u_ibl_params");
    p->probe_min=glGetUniformLocation(g,"u_probe_min[0]");
    p->probe_max=glGetUniformLocation(g,"u_probe_max[0]");
    p->probe_capture=glGetUniformLocation(g,"u_probe_capture[0]");
    p->probe_lod=glGetUniformLocation(g,"u_probe_lod");
    nw_pcworld_locate(g, &p->lights);
    nw_pcvolume_locate(g, &p->volume);
    nw_gl_colour_use(g);
    /* Every sampler on its own unit from the start, the lit ones too: samplers of different types on one unit make
       every draw of the program fail, whatever u_kind it takes. */
    glUniform1i(glGetUniformLocation(g, "u_tex"), UNIT_TEX);
    glUniform1i(glGetUniformLocation(g, "u_depth"), UNIT_DEPTH);
    glUniform1i(glGetUniformLocation(g, "u_normal_map"), UNIT_MAPS);
    glUniform1i(glGetUniformLocation(g, "u_emissive_map"), UNIT_MAPS + 1);
    glUniform1i(glGetUniformLocation(g, "u_orm_map"), UNIT_MAPS + 2);
    glUniform1i(glGetUniformLocation(g, "u_flow_map"), UNIT_FLOW);
    glUniform1i(glGetUniformLocation(g, "u_reflection_cube"), UNIT_CUBE);
    glUniform1i(p->ibl_map, UNIT_CUBE); /* same sampler type; water and physical surfaces bind separately */
    glUniform1i(glGetUniformLocation(g,"u_probe_map0"),UNIT_PROBE0);
    glUniform1i(glGetUniformLocation(g,"u_probe_map1"),UNIT_PROBE1);
    glUniform1i(p->shadow_map, UNIT_SHADOW);
    glUniform1i(p->spot_map, UNIT_SPOT);
    for (int k = 0; k < 4; k++) {
        glUniform1i(p->volume.probe[k], UNIT_VOLUME + k);
    }
    glUniform1i(p->lights.lights, UNIT_LIGHTS);
    glUniform1i(p->lights.cells, UNIT_CELLS);
    return p;
}

void nw_scenepc_alpha_writes(bool on)
{
    sp.alpha_writes = on;
}

void nw_scenepc_run_begin(float seconds)
{
    sp.copied = false;
    sp.seconds = seconds;
}

void nw_scenepc_waves(const float waves[32][4])
{
    memcpy(sp.waves, waves, sizeof(sp.waves));
}

/* The frame as it is: the bound framebuffer's viewport copied (resolved, if multisampled) into the view copy. */
static bool frame_copy(bool depth, float grab_scale)
{
    bool have = nw_pctarget_valid(sp.copy);
    if (sp.copied && sp.copy_hdr == nw_gl_colour_is_linear() && sp.copy_grab_scale == grab_scale &&
        (!depth || nw_pctarget_valid(sp.copy_z) || !sp.depth_ok || !have)) {
        return have;
    }
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);
    if (vp[2] <= 0 || vp[3] <= 0) {
        return false;
    }
    bool again = sp.copied && sp.copy_grab_scale == grab_scale;
    sp.copied = true;
    sp.copy_grab_scale = grab_scale;
    bool hdr = nw_gl_colour_is_linear();
    const NwPcTargetDesc *was = nw_pctarget_desc(sp.copy);
    if (!was || was->width != vp[2] || was->height != vp[3] || sp.copy_hdr != hdr) {
        NwPcTargetDesc d = { .role = "scene_view_copy", .width = vp[2], .height = vp[3],
                             .colour = hdr ? NW_PCF_RGBA16F : NW_PCF_RGBA8,
                             .encoding = hdr ? NW_PCE_LINEAR : NW_PCE_DISPLAY, .filter = NW_PCFILTER_LINEAR,
                             .clamp = true };
        sp.copy_hdr = hdr;
        nw_pctarget_free(&sp.copy_z);
        sp.depth_ok = true;
        again = false;
        if (!nw_pctarget_ensure(&sp.copy, &d, false)) {
            return false;
        }
    }
    if (depth && sp.depth_ok && !nw_pctarget_valid(sp.copy_z)) {
        NwPcTargetDesc d = { .role = "scene_view_depth_copy", .width = vp[2], .height = vp[3], .depth = true,
                             .encoding = NW_PCE_DATA, .clamp = true };
        sp.depth_ok = nw_pctarget_ensure(&sp.copy_z, &d, false);
    }
    bool with_depth = depth && sp.depth_ok && nw_pctarget_valid(sp.copy_z);
    memcpy(sp.copy_vp, vp, sizeof(vp));
    /* The retail water's capture is a nearest-sampled rectangle ending one logical pixel short, not a raw
       framebuffer copy. Keep that framing in retail; enhanced uses the full colour and depth image. */
    int inset = (int)grab_scale;
    int from[4] = { vp[0], vp[1] + inset, vp[2] - inset, vp[3] - inset };
    if (!again) {
        nw_pctarget_grab(sp.copy, from, NULL, NW_PCT_COLOUR, false, NULL);
    }
    if (with_depth) {
        /* The depth as the frame's: a framebuffer of another depth format refuses the copy, and then the water
           stays retail until the surface changes. */
        bool ok = true;
        nw_pctarget_grab(sp.copy_z, from, NULL, NW_PCT_DEPTH, false, &ok);
        if (!ok) {
            sp.depth_ok = false;
            if (!again) {
                nw_pctarget_grab(sp.copy, vp, NULL, NW_PCT_COLOUR, false, NULL);
            }
        }
    }
    return true;
}

void nw_scenepc_shutdown(void)
{
    nw_pctarget_free(&sp.copy);
    nw_pctarget_free(&sp.copy_z);
    if (sp.sort_ibo) {
        glDeleteBuffers(1, &sp.sort_ibo);
    }
    sp.sort_ibo = 0;
    SDL_free(sp.sort_indices);
    SDL_free(sp.sort_keys);
    sp.sort_indices = NULL;
    sp.sort_keys = NULL;
    sp.sort_cap = 0;
    if (sp.program.prog) {
        nw_gl_colour_delete(sp.program.prog);
    }
    sp.program = (Program){ 0 };
    sp.tried = false;
    sp.probe_active = false;
    if (sp.depth.prog) {
        nw_gl_colour_delete(sp.depth.prog);
    }
    sp.depth = (DepthProgram){ 0 };
    sp.depth_tried = false;
}

static int kind_of_shading(uint8_t shading)
{
    switch (shading) {
    case NUGSCNPC_LAMBERT:
        return KIND_LAMBERT;
    case NUGSCNPC_LAMBERT_ADD:
    case NUGSCNPC_LIT: /* per vertex as lambert_add while the level has no PC world lights (nw_scenepc_draw) */
        return KIND_LAMBERT_ADD;
    case NUGSCNPC_LAMBERT_ALPHA:
        return KIND_LAMBERT_ALPHA;
    case NUGSCNPC_ENV:
        return KIND_ENV;
    case NUGSCNPC_UNLIT:
        return KIND_UNLIT;
    default:
        return KIND_BAKED;
    }
}

/* A pass of another material (the game's specular, glass...): its program says how it shades; -1: not drawn here. */
static int kind_of_program(const NwCmd *c)
{
    const NwVuProg *mpg = c->mpg;
    NwVuProgram program = nw_vu_program(mpg ? mpg->name : NULL);
    switch (program) {
    case NW_VU_TRICU:
        return KIND_BAKED;
    case NW_VU_TRIC:
    case NW_VU_TRICDV:
        return KIND_LAMBERT_ADD;
    case NW_VU_TRICA:
        return KIND_LAMBERT_ALPHA;
    case NW_VU_TRIXUV:
        return KIND_ENV;
    case NW_VU_WATER:
        return KIND_WATER;
    case NW_VU_WATERUV:
        return KIND_WATERUV;
    default:
        if (!sp.warned_program[program]) {
            sp.warned_program[program] = true;
            nw_log_warn(NW_LOG_GFX, "scenepc: a pass drawn by the legacy program %s is not drawn yet",
                        mpg && mpg->name ? mpg->name : "(none)");
        }
        return -1;
    }
}

/* Whether c is the mesh's own material's first pass (the PC material's state), not a later or a forced one. */
static bool is_own(const NwCmd *c)
{
    return c->count != NW_SCENEPC_OWN_NONE && !(c->count & NW_SCENEPC_CHAIN);
}

/* The row of the PC material c draws with (scenepc.h, NW_SCENEPC_CHAIN): its own pass's, else the mesh's. */
static uint32_t material_row(const NwGpuScenePC *s, const NwCmd *c, const Mesh *mesh)
{
    uint32_t row = c->count != NW_SCENEPC_OWN_NONE ? (c->count & ~NW_SCENEPC_CHAIN) : mesh->material;
    return row < s->material_count ? row : mesh->material;
}

/* The water kind of c's pass, by the game's program for it; 0 not water. */
static int kind_of_water(const NwCmd *c)
{
    const NwVuProg *mpg = c->mpg;
    NwVuProgram program = nw_vu_program(mpg ? mpg->name : NULL);
    return program == NW_VU_WATER ? KIND_WATER : program == NW_VU_WATERUV ? KIND_WATERUV : 0;
}

/* Filtering and wrapping of the bound texture: the PC material's, or a legacy pass's GS registers. */
static void sampling(const Material *mat, const NwMtlState *s, uint32_t levels)
{
    GLenum mag, min;
    GLint wrap_s, wrap_t;
    if (mat) {
        bool mip = mat->mip && levels > 1;
        mag = mat->filter ? GL_LINEAR : GL_NEAREST;
        min = mip ? (mat->filter ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR) : mag;
        static const GLint wraps[] = { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT };
        wrap_s = wraps[mat->wrap[0] <= NUGSCNPC_WRAP_MIRROR ? mat->wrap[0] : 0];
        wrap_t = wraps[mat->wrap[1] <= NUGSCNPC_WRAP_MIRROR ? mat->wrap[1] : 0];
    } else {
        mag = s->mmag == 1 ? GL_LINEAR : GL_NEAREST;
        min = levels > 1 && s->mmin >= 2 ? (s->mmin >= 4 ? GL_LINEAR_MIPMAP_LINEAR : GL_NEAREST_MIPMAP_LINEAR)
                                         : (s->mmin == 1 || s->mmin >= 4 ? GL_LINEAR : GL_NEAREST);
        wrap_s = s->wms == 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT;
        wrap_t = s->wmt == 1 ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, (GLint)mag);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, (GLint)min);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_s);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_t);
}

/* The texture of the draw: the mesh's own (the PC material's), or the legacy pass material's as an RGBA copy. */
typedef struct Bound {
    GLuint gl;
    uint32_t levels;
    float alpha_scale;
    bool alpha;
    const Material *mat;
    float lod[4];
} Bound;

static bool bind_texture(const NwPacket *p, const NwCmd *c, const NwGpuScenePC *s, const NwVuMaterial *m,
                         const Mesh *mesh, bool own, Bound *b)
{
    *b = (Bound){ 0 };
    if (own) {
        b->mat = &s->materials[material_row(s, c, mesh)];
        /* a texture animation's frame in place of the material's texture (the game set the material's tid) */
        uint32_t texture = c->scenetex ? c->scenetex - 1 : b->mat->texture;
        if (texture == NUGSCNPC_NONE || texture >= s->texture_count) {
            return true;
        }
        const Texture *t = &s->textures[texture];
        if (!t->gl) {
            return false;
        }
        *b = (Bound){ t->gl, t->levels, t->alpha_scale, true, b->mat, { 0 } };
        if (b->mat->lod && b->mat->mip && t->levels > 1) {
            b->lod[0] = 1.0f;
            b->lod[1] = b->mat->lod_base;
            b->lod[2] = b->mat->lod_scale;
        }
    } else {
        const NwMtlSnap *snap = c->mtl != NW_MTL_NONE ? &p->mtls[c->mtl] : NULL;
        if (!m->tex || !m->tex->index) {
            return true;
        }
        if (!snap || !snap->tex || m->tex != &snap->tex->gl || m->tex->surface || m->tex->layers) {
            return false; /* a texture this path cannot read (a surface, a CLUT over another's) */
        }
        GLuint gl = nw_pclit_texture_of((NwGpuTex *)snap->tex);
        if (!gl) {
            return false;
        }
        *b = (Bound){ gl, nw_gpu_tex_levels(snap->tex), m->tex->rgba8 ? 1.0f : GAME_ALPHA_SCALE, m->tex->tcc, NULL, { 0 } };
    }
    /* A water/effect layer may reuse the scene's texture with its own filtering state. Its cloned material's
       sampler must not inherit the source material's settings (notably the nearest-sampled water layer). */
    if (own && !is_own(c)) {
        b->mat = NULL;
        memset(b->lod, 0, sizeof(b->lod));
    }
    glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
    glBindTexture(GL_TEXTURE_2D, b->gl);
    sampling(b->mat, &m->state, b->levels);
    glActiveTexture(GL_TEXTURE0);
    return true;
}

/* The enhanced water's view of the draw, in the object's space: how a depth reads back as a distance (the clip z is
   a x w + b), where the eye is (the point the clip x, y and w all vanish at), and the sun (the draw's first light, or
   high in the sky when it has none). */
static void water_look(const Program *prog, const NwVuObject *o)
{
    glActiveTexture(GL_TEXTURE0 + UNIT_DEPTH);
    glBindTexture(GL_TEXTURE_2D, nw_pctarget_depth(sp.copy_z));
    glActiveTexture(GL_TEXTURE0);
    const float *l = o->lv;
    int k = 0;
    for (int j = 1; j < 3; j++) {
        if (fabsf(l[j * 4 + 3]) > fabsf(l[k * 4 + 3])) {
            k = j;
        }
    }
    float a = l[k * 4 + 3] != 0.0f ? l[k * 4 + 2] / l[k * 4 + 3] : 0.0f;
    glUniform4f(prog->depthab, a, l[14] - a * l[15], 0.0f, 0.0f);
    /* rows x, y, w: r . (x, y, z) = -t */
    const int rows[3] = { 0, 1, 3 };
    float m[3][3], t[3];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m[i][j] = l[j * 4 + rows[i]];
        }
        t[i] = -l[12 + rows[i]];
    }
    float det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    float eye[3] = { 0.0f, 0.0f, 0.0f };
    for (int c = 0; c < 3 && det != 0.0f; c++) {
        float n[3][3];
        memcpy(n, m, sizeof(n));
        for (int i = 0; i < 3; i++) {
            n[i][c] = t[i];
        }
        eye[c] = (n[0][0] * (n[1][1] * n[2][2] - n[1][2] * n[2][1]) - n[0][1] * (n[1][0] * n[2][2] - n[1][2] * n[2][0]) +
                  n[0][2] * (n[1][0] * n[2][1] - n[1][1] * n[2][0])) / det;
    }
    glUniform4f(prog->eye, eye[0], eye[1], eye[2], 1.0f);
    const float *d = o->lightdir[0], *col = o->lightcol[0];
    float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    float bright = fmaxf(col[0], fmaxf(col[1], col[2]));
    if (len > 1e-6f && bright > 1e-3f) {
        glUniform4f(prog->sun, d[0] / len, d[1] / len, d[2] / len, 1.0f);
        glUniform4f(prog->suncol, col[0] / bright, col[1] / bright, col[2] / bright, 1.0f);
    } else {
        glUniform4f(prog->sun, 0.35f, 0.85f, 0.4f, 1.0f);
        glUniform4f(prog->suncol, 1.0f, 0.95f, 0.85f, 1.0f);
    }
}

static int key_order(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return x < y ? -1 : x > y;
}

/* A sorted mesh's triangles far to near under lv (the distance along the view of each centre), into the sort buffer,
   bound as the vertex array's indices (the caller binds the scene's back). False: drawn as written. */
static bool sort_triangles(const NwGpuScenePC *s, const Mesh *mesh, const float lv[16])
{
    const Sorted *row = &s->sorted[mesh->sorted];
    if (row->triangles > sp.sort_cap) {
        uint32_t cap = row->triangles + row->triangles / 2;
        uint32_t *indices = SDL_realloc(sp.sort_indices, (size_t)cap * 3 * sizeof(uint32_t));
        if (indices) {
            sp.sort_indices = indices;
        }
        uint64_t *keys = indices ? SDL_realloc(sp.sort_keys, (size_t)cap * sizeof(uint64_t)) : NULL;
        if (!keys) {
            return false;
        }
        sp.sort_keys = keys;
        sp.sort_cap = cap;
    }
    for (uint32_t t = 0; t < row->triangles; t++) {
        const float *c = row->centres[t];
        float w = lv[3] * c[0] + lv[7] * c[1] + lv[11] * c[2] + lv[15];
        /* far first: the larger w, the smaller the key; ties in the file's order */
        uint32_t bits;
        memcpy(&bits, &w, sizeof(bits));
        bits = (bits & 0x80000000u) ? ~bits : bits | 0x80000000u; /* the float's order as an unsigned's */
        sp.sort_keys[t] = ((uint64_t)~bits << 32) | t;
    }
    qsort(sp.sort_keys, row->triangles, sizeof(uint64_t), key_order);
    for (uint32_t t = 0; t < row->triangles; t++) {
        memcpy(sp.sort_indices + t * 3, row->indices + (uint32_t)sp.sort_keys[t] * 3, 3 * sizeof(uint32_t));
    }
    if (!sp.sort_ibo) {
        glGenBuffers(1, &sp.sort_ibo);
    }
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sp.sort_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)row->triangles * 3 * (GLsizeiptr)sizeof(uint32_t),
                 sp.sort_indices, GL_STREAM_DRAW);
    return true;
}

static void set_lights(const Program *prog, const NwVuObject *o)
{
    glUniform4fv(prog->ambient, 1, o->ambient);
    glUniform4fv(prog->dir, 3, o->lightdir[0]);
    glUniform4fv(prog->col, 3, o->lightcol[0]);
    glUniform4fv(prog->uv, 4, o->uv[0]);
}

/* A lit draw's: the object's place in the world, the world lights, the volume, the tone; the sun's and the spots'
   shadows: the sun's in the view its cascades were made for (pclit.c's rule), the spots' always (their maps are in
   the world, and a world light names one only when it was made this frame). */
static void lit_uniforms(const Program *prog, const NwCmd *c)
{
    glUniformMatrix4fv(prog->world, 1, GL_FALSE, c->local);
    nw_pcworld_bind(&prog->lights);
    nw_pcvolume_bind(&prog->volume);
    nw_pcshadow_spot_uniforms(prog->spot_map, prog->spot_vp);
    if (nw_pcshadow_active() && c->view == nw_pcshadow_view()) {
        nw_pcshadow_uniforms(prog->shadow_map, prog->shadow_vp, prog->shadow_sphere, prog->shadow_info, 1);
    } else {
        glUniform4f(prog->shadow_info, 0.0f, 0.0f, 0.0f, 0.0f);
    }
}

/* The UV offset the mesh takes: none, or its material's animation as the legacy draw takes it (the row the geoms
   written for it read, the float offset the lit programs add). */
static void uv_offset(const NwCmd *c, const Mesh *mesh, int kind, const NwVuMaterial *m, float out[2])
{
    out[0] = out[1] = 0.0f;
    if (is_own(c) && !(mesh->flags & NUGSCNPC_MESH_UV_ANIM)) {
        return;
    }
    out[0] = m->uvoff[2] / 4096.0f;
    out[1] = m->uvoff[3] / 4096.0f;
    if (kind == KIND_LAMBERT || kind == KIND_LAMBERT_ADD || kind == KIND_LAMBERT_ALPHA || kind == KIND_LIT) {
        out[0] += m->uvoff[0];
        out[1] += m->uvoff[1];
    }
}

/* A lit draw's material maps (the normal, emissive and ORM textures, each on its unit with the material's filtering),
   whether the mesh has tangents, and the emissive colour: those of the PC material the pass draws (is_own), none for
   a material the game forced in or a later pass of the chain. */
static void map_uniforms(const Program *prog, const NwGpuScenePC *s, const NwCmd *c, const Mesh *mesh,
                         const NwMtlState *state)
{
    int on[4] = { 0, 0, 0, 0 };
    float emissive[3] = { 0.0f, 0.0f, 0.0f };
    float pbr[4] = { 0, 1, 0, 0 };
    if (is_own(c)) {
        const Material *mat = &s->materials[material_row(s, c, mesh)];
        for (int k = 0; k < 3; k++) {
            uint32_t t = mat->maps[k];
            if (t == NUGSCNPC_NONE || t >= s->texture_count || !s->textures[t].gl) {
                continue;
            }
            glActiveTexture(GL_TEXTURE0 + UNIT_MAPS + k);
            glBindTexture(GL_TEXTURE_2D, s->textures[t].gl);
            sampling(mat, state, s->textures[t].levels);
            on[k] = 1;
        }
        glActiveTexture(GL_TEXTURE0);
        memcpy(emissive, mat->emissive, sizeof(emissive));
        pbr[0] = mat->physical;
        pbr[1] = mat->roughness;
        pbr[2] = mat->metallic;
        const Format *f = &s->formats[mesh->format];
        for (uint32_t i = 0; i < f->element_count; i++) {
            on[3] |= f->elements[i].use == NUGSCNPC_USE_TANGENT;
        }
    }
    glUniform4i(prog->maps, on[0], on[1], on[2], on[3]);
    glUniform3fv(prog->emissive, 1, emissive);
    glUniform4fv(prog->pbr, 1, pbr);
    glUniform1i(prog->linear_colour, s->linear_colour);
}

static void attribs_of(const NwGpuScenePC *s, const Mesh *mesh, int out[4])
{
    const Format *f = &s->formats[mesh->format];
    out[0] = out[1] = out[2] = out[3] = 0;
    for (uint32_t i = 0; i < f->element_count; i++) {
        out[3] |= f->elements[i].use == NUGSCNPC_USE_WAVE;
        out[0] |= f->elements[i].use == NUGSCNPC_USE_COLOUR;
        out[1] |= f->elements[i].use == NUGSCNPC_USE_NORMAL && f->elements[i].type == NUGSCNPC_SNORM16X2_OCT;
        out[2] |= f->elements[i].use == NUGSCNPC_USE_NORMAL;
    }
}

bool nw_scenepc_uvrow(const NwCmd *c)
{
    const NwGpuScenePC *s = c->scenepc;
    if (!s || c->first >= s->mesh_count || !is_own(c)) {
        return false;
    }
    const Mesh *mesh = &s->meshes[c->first];
    return (mesh->flags & NUGSCNPC_MESH_UV_ANIM) &&
           kind_of_shading(s->materials[material_row(s, c, mesh)].shading) == KIND_BAKED;
}

/* --- The PC shadows (gfx/pcshadow.c) -------------------------------------------------------------------------------- */

/* The mesh c draws when it is one that may cast or receive a shadow: the scene's own pass of a mesh, not water or
   glass. */
static const Mesh *shadow_mesh(const NwCmd *c)
{
    const NwGpuScenePC *s = c->scenepc;
    if (!s || !s->uploaded || c->first >= s->mesh_count || !is_own(c) || kind_of_water(c)) {
        return NULL;
    }
    const NwVuProg *mpg = c->mpg;
    const Mesh *mesh = &s->meshes[c->first];
    if (nw_vu_program(mpg ? mpg->name : NULL) == NW_VU_TRIGLASS || !mesh->indices || !s->formats[mesh->format].vao) {
        return NULL;
    }
    return mesh;
}

bool nw_scenepc_casts(const NwPacket *p, const NwCmd *c)
{
    const Mesh *mesh = shadow_mesh(c);
    if (!mesh || (mesh->flags & NUGSCNPC_MESH_NO_SHADOW)) {
        return false;
    }
    if (c->mtl != NW_MTL_NONE) {
        const NwMtlState *st = &p->mtls[c->mtl].gs;
        if (st->zmsk || (st->abe && !st->ate)) {
            return false; /* no depth, or see-through */
        }
    }
    return true;
}

static void world_sphere(const Mesh *mesh, const float l[16], float w[3], float *radius)
{
    float centre[3], half = 0.0f, scale = 0.0f;
    for (int k = 0; k < 3; k++) {
        centre[k] = (mesh->box[k] + mesh->box[3 + k]) * 0.5f;
        half = fmaxf(half, (mesh->box[3 + k] - mesh->box[k]) * 0.5f);
    }
    for (int r = 0; r < 3; r++) {
        scale = fmaxf(scale, sqrtf(l[r * 4] * l[r * 4] + l[r * 4 + 1] * l[r * 4 + 1] + l[r * 4 + 2] * l[r * 4 + 2]));
    }
    for (int k = 0; k < 3; k++) {
        w[k] = centre[0] * l[k] + centre[1] * l[4 + k] + centre[2] * l[8 + k] + l[12 + k];
    }
    *radius = half * 1.7321f * scale;
}

bool nw_scenepc_bounds(const NwCmd *c, float centre[3], float *radius)
{
    const NwGpuScenePC *s = c->scenepc;
    if (!s || c->first >= s->mesh_count) {
        return false;
    }
    world_sphere(&s->meshes[c->first], c->local, centre, radius);
    return true;
}

static const DepthProgram *depth_program(void)
{
    DepthProgram *d = &sp.depth;
    if (!sp.depth_tried) {
        sp.depth_tried = true;
        d->prog = nw_pc_program("scenepcdepth.vert.glsl", "scenepcdepth.frag.glsl", NULL, false);
        if (d->prog) {
            d->world = glGetUniformLocation(d->prog, "u_world");
            d->vp = glGetUniformLocation(d->prog, "u_vp");
            d->uvoff = glGetUniformLocation(d->prog, "u_uvoff");
            d->cutout = glGetUniformLocation(d->prog, "u_cutout");
            d->aref = glGetUniformLocation(d->prog, "u_aref");
            d->texalpha = glGetUniformLocation(d->prog, "u_texalpha");
            nw_gl_colour_use(d->prog);
            glUniform1i(glGetUniformLocation(d->prog, "u_tex"), UNIT_TEX);
        }
    }
    return d->prog ? d : NULL;
}

void nw_scenepc_cast(const NwPacket *p, const NwCmd *c, const float vp[16])
{
    const Mesh *mesh = shadow_mesh(c);
    const DepthProgram *d = mesh ? depth_program() : NULL;
    if (!d) {
        return;
    }
    const NwGpuScenePC *s = c->scenepc;
    const Material *mat = &s->materials[material_row(s, c, mesh)];
    nw_gl_colour_use(d->prog);
    glUniformMatrix4fv(d->world, 1, GL_FALSE, c->local);
    glUniformMatrix4fv(d->vp, 1, GL_FALSE, vp);
    /* A cut-out (an alpha test keeping the texels at or past the reference) keeps its holes, moved as drawn. */
    int cutout = 0;
    float uv[2] = { 0.0f, 0.0f };
    if (c->mtl != NW_MTL_NONE) {
        const NwMtlSnap *snap = &p->mtls[c->mtl];
        uint32_t texture = c->scenetex ? c->scenetex - 1 : mat->texture;
        bool test = snap->gs.ate && (snap->gs.atst == 5 || snap->gs.atst == 6);
        if (test && texture < s->texture_count && s->textures[texture].gl) {
            cutout = 1;
            glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
            glBindTexture(GL_TEXTURE_2D, s->textures[texture].gl);
            glActiveTexture(GL_TEXTURE0);
            glUniform1f(d->aref, (float)snap->gs.aref);
            glUniform1f(d->texalpha, s->textures[texture].alpha_scale);
        }
        if (mesh->flags & NUGSCNPC_MESH_UV_ANIM) {
            uv[0] = (float)snap->row[0] / 4096.0f;
            uv[1] = (float)snap->row[1] / 4096.0f;
            if (kind_of_shading(mat->shading) != KIND_BAKED) {
                uv[0] += snap->vu[0];
                uv[1] += snap->vu[1];
            }
        }
    }
    glUniform1i(d->cutout, cutout);
    glUniform2fv(d->uvoff, 1, uv);
    glBindVertexArray(s->formats[mesh->format].vao);
    glDrawElements(GL_TRIANGLES, (GLsizei)mesh->indices, GL_UNSIGNED_INT,
                   (const void *)(uintptr_t)((size_t)mesh->first_index * sizeof(uint32_t)));
    glBindVertexArray(0);
}

static void local_probes(const Program *program,const NwGpuScenePC *scene,const NwCmd *command,const Mesh *mesh)
{
    if ((!scene || !scene->probe_count) && !sp.probe_active) return;
    float lower[2][4]={{0}},upper[2][4]={{0}},capture[2][4]={{0}},lod[2]={0};
    if (scene && scene->probe_count) {
        float box[6]={INFINITY,INFINITY,INFINITY,-INFINITY,-INFINITY,-INFINITY};
        for (int corner=0;corner<8;corner++) for (int j=0;j<3;j++) {
            float value=command->local[12+j];
            for (int axis=0;axis<3;axis++) value+=command->local[axis*4+j]*mesh->box[axis+((corner & (1<<axis)) ? 3:0)];
            box[j]=fminf(box[j],value);box[j+3]=fmaxf(box[j+3],value);
        }
        uint32_t selected[2];
        uint32_t count=NuGScnPCSelectProbes(scene->probes,scene->probe_count,box,selected);
        for (uint32_t i=0;i<count;i++) {
            const NUGSCNPCPROBE_s *q=&scene->probes[selected[i]];
            const Texture *t=&scene->textures[q->texture];
            if (!t->gl) continue;
            memcpy(lower[i],q->box,3*sizeof(float));lower[i][3]=q->blend;
            memcpy(upper[i],q->box+3,3*sizeof(float));upper[i][3]=q->strength;
            memcpy(capture[i],q->position,3*sizeof(float));capture[i][3]=q->yaw;
            lod[i]=(float)t->levels-1;
            glActiveTexture(GL_TEXTURE0+(i ? UNIT_PROBE1:UNIT_PROBE0));
            glBindTexture(GL_TEXTURE_CUBE_MAP,t->gl);
            glEnable(0x884F); /* GL_TEXTURE_CUBE_MAP_SEAMLESS */
        }
    }
    glUniform4fv(program->probe_min,2,lower[0]);
    glUniform4fv(program->probe_max,2,upper[0]);
    glUniform4fv(program->probe_capture,2,capture[0]);
    glUniform2fv(program->probe_lod,1,lod);
    sp.probe_active=upper[0][3]>0 || upper[1][3]>0;
    glActiveTexture(GL_TEXTURE0);
}

void nw_scenepc_draw(const NwPacket *p, const NwCmd *c, const NwVuObject *o, const NwVuMaterial *m, bool back)
{
    const NwGpuScenePC *s = c->scenepc;
    if (!s || !s->uploaded || c->first >= s->mesh_count + s->set_count) {
        return;
    }
    /* A sprite set draws as a mesh of its quads: baked, its colours as given, no UV animation (as the face-on
       programs). */
    int sprite = nw_scenepc_sprite_mode(c);
    Mesh set_mesh = { 0 };
    if (sprite) {
        const SpriteSet *set = &s->sets[c->first - s->mesh_count];
        set_mesh = (Mesh){ 0, set->material, set->first_index, set->indices, 0, -1, { 0 } };
    }
    const Mesh *mesh = sprite ? &set_mesh : &s->meshes[c->first];
    GLuint vao = sprite ? s->sprite_vao : s->formats[mesh->format].vao;
    bool own = is_own(c);
    bool chain = c->count != NW_SCENEPC_OWN_NONE && (c->count & NW_SCENEPC_CHAIN);
    /* Water (the game's water materials, nuwater.c) is drawn by the game's program whatever the PC material says:
       its pass reading the frame copy (the game's grab), and its passes with the PC material's texture. */
    int water = sprite ? 0 : kind_of_water(c);
    /* Glass (the game's fx 0x01, glass.c GlassGivenMaterial) likewise: the frame copy, moved by the normals as the
       environment map's UVs, under the material's colour. */
    const NwVuProg *mpg = c->mpg;
    bool glass = !sprite && !water && nw_vu_program(mpg ? mpg->name : NULL) == NW_VU_TRIGLASS;
    int kind = sprite  ? KIND_BAKED
               : water ? water
               : glass ? KIND_GLASS
               : own   ? kind_of_shading(s->materials[material_row(s, c, mesh)].shading)
                       : kind_of_program(c);
    /* Lit per pixel by the level's PC lights in the world (pcworld.glsl), with the scene's irradiance volume, the
       shadows and the tone, when the level has them this frame: the shading lit, and the objects the game draws
       with the PC lights of their own (crates, fruit...: c->pclight), as the PC-light path lights a legacy object
       (pclit.c): TRIC adds the vertex colour to the light times the diffuse, TRICDV multiplies the vertex colour. */
    int litmode = 0;
    if (!sprite && !water && !glass && nw_pcworld_active()) {
        NwVuProgram program = nw_vu_program(mpg ? mpg->name : NULL);
        bool object = c->pclight != NW_PCLIGHT_NONE && c->pclight < p->npclights &&
                      p->pclights[c->pclight].shading[0] > 0.0f && !c->heroes_black && m->fx[0] == 0.0f &&
                      (program == NW_VU_TRIC || program == NW_VU_TRICDV) &&
                      (kind == KIND_LAMBERT || kind == KIND_LAMBERT_ADD);
        if (own && s->materials[material_row(s, c, mesh)].shading == NUGSCNPC_LIT) {
            kind = KIND_LIT;
        } else if (object) {
            kind = KIND_LIT;
            litmode = program == NW_VU_TRIC ? 1 : 2;
        }
    }
    NwMtlBlend blend = { 0 };
    if (kind < 0 || !mesh->indices || !vao ||
        (m->state.abe && (!nw_mtl_blend(m->state.alpha, &blend) || blend.as_colour))) {
        return;
    }
    const Program *prog = scene_program();
    /* The enhanced water reads the frame's depth under it: copied with the frame, before any texture is bound. */
    int water_level = water_quality();
    bool deep = water && prog && water_level && frame_copy(true, 0) && nw_pctarget_valid(sp.copy_z) && sp.depth_ok;
    Bound tex;
    int screen = SCREEN_NONE;
    if (glass && m->tex && m->tex->surface && m->tex->index) {
        /* Use the game's actual glass grab, including its timing, alpha and power-of-two padding. A fresh copy
           of the current frame loses the previous glass surface (visible on HUB's columns and TV). */
        tex = (Bound){ m->tex->index, 1, 1.0f, m->tex->tcc, NULL, { 0 } };
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        glBindTexture(GL_TEXTURE_2D, tex.gl);
        sampling(NULL, &m->state, 1);
        glActiveTexture(GL_TEXTURE0);
        screen = SCREEN_SURFACE;
    } else if ((water && m->tex && m->tex->surface) || glass) {
        if (!frame_copy(false, water && !deep ? 16.0f / o->frag[0] : 0)) {
            return;
        }
        tex = (Bound){ nw_pctarget_colour(sp.copy), 1, 1.0f, false, NULL, { 0 } };
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        glBindTexture(GL_TEXTURE_2D, tex.gl);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glActiveTexture(GL_TEXTURE0);
        screen = SCREEN_COPY;
    } else {
        if (!prog || !bind_texture(p, c, s, m, mesh, own || (water && chain), &tex)) {
            return;
        }
        screen = water == KIND_WATER ? SCREEN_TEXTURE : SCREEN_NONE;
    }
    if (!prog) {
        return;
    }
    nw_gl_colour_use(prog->prog);
    nw_gl_colour_texture(prog->prog, m->tex && m->tex->linear);
    glUniform1i(prog->linear_colour, s->linear_colour);
    glUniform1i(prog->retail, s->converted && !deep && kind != KIND_LIT);
    glUniformMatrix4fv(prog->lv, 1, GL_FALSE, o->lv);
    glUniformMatrix4fv(prog->world, 1, GL_FALSE, c->local);
    glUniform1i(prog->kind, kind);
    glUniform4fv(prog->diffuse, 1, m->diffuse);
    float uv[2] = { 0.0f, 0.0f };
    if (water == KIND_WATERUV) {
        uv[0] = m->uvoff[2] / 4096.0f;
        uv[1] = m->uvoff[3] / 4096.0f;
    } else if (!sprite && !water && !glass) {
        uv_offset(c, mesh, kind, m, uv);
    }
    if (glass) {
        /* glass.c's constants: the normals' strength, the screen's centre, then as a part of a power-of-two
           texture (1/(16 x size)) and the last texel it reads. */
        glUniform4f(prog->water, m->vu[2], 0.0f, 0.0f, 0.0f);
        glUniform4f(prog->screen, m->vu[6] + m->vu[4] * 16.0f, m->vu[7] + m->vu[5] * 16.0f, m->vu[6], m->vu[7]);
        GLint vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        glUniform4f(prog->surface, (float)vp[0], (float)vp[1], (float)vp[2], (float)vp[3]);
    }
    if (water) {
        /* The game's constants (fixMaterials): the waves' scale, then its screen as a part of a power-of-two
           texture (rez x 1/(16 x size) x 16), the last texel row and column it reads. */
        float rx = m->vu[6] * m->vu[4] * 16.0f, ry = m->vu[7] * m->vu[5] * 16.0f;
        glUniform4fv(prog->waves, 32, sp.waves[0]);
        glUniform4f(prog->water, m->vu[2], 0.0f, 0.0f, 0.0f);
        glUniform4f(prog->screen, rx, ry, (m->vu[6] - 1.0f) * m->vu[4] * 16.0f, (m->vu[7] - 1.0f) * m->vu[5] * 16.0f);
        GLint vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        glUniform4f(prog->surface, (float)vp[0], (float)vp[1], (float)vp[2], (float)vp[3]);
    }
    int wfx[4] = { 0, 0, 0, 0 };
    const NwGpuScenePC *environment_scene=s->environment_texture<s->texture_count || s->probe_count ? s : p->pcenvironment;
    const char *ibl_option=SDL_getenv("NUWORLD_IBL");
    bool ibl_enabled=kind==KIND_LIT && (!ibl_option || SDL_strcmp(ibl_option,"off"));
    bool environment=ibl_enabled && environment_scene && environment_scene->environment_texture<environment_scene->texture_count;
    local_probes(prog,ibl_enabled && s->materials[material_row(s,c,mesh)].physical ? environment_scene:NULL,c,mesh);
    const Texture *ibl = environment ? &environment_scene->textures[environment_scene->environment_texture] : NULL;
    environment = ibl && ibl->gl;
    glUniform4f(prog->ibl_params, environment ? environment_scene->environment_strength : 0.0f,
                environment ? environment_scene->environment_yaw : 0.0f, environment ? (float)ibl->levels - 1.0f : 0.0f, 0.0f);
    if (environment) {
        glActiveTexture(GL_TEXTURE0 + UNIT_CUBE);
        glBindTexture(GL_TEXTURE_CUBE_MAP, ibl->gl);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glEnable(0x884F); /* GL_TEXTURE_CUBE_MAP_SEAMLESS, core since GL 3.2 */
        glActiveTexture(GL_TEXTURE0);
    }
    if (deep) {
        wfx[0] = screen == SCREEN_COPY ? 1 : 2;
        wfx[1] = m->state.abe && blend.op == NW_BLEND_ADD && blend.src == NW_BLEND_SRC_ALPHA &&
                 blend.dst == NW_BLEND_ONE_MINUS_SRC_ALPHA; /* (Cs - Cd) x As + Cd: the glints add */
        water_look(prog, o);
        glUniform1f(prog->wtime, sp.seconds);
        glUniform2fv(prog->flow, 1, s->materials[material_row(s, c, mesh)].flow);
        const char *env = SDL_getenv("NUWORLD_WATER");
        wfx[2] = env && !SDL_strcmp(env, "debug");
        wfx[3] = water_level == 2;
        const Material *wm = &s->materials[material_row(s, c, mesh)];
        int flow_on = 0, cube_on = 0;
        float max_lod = 0;
        if (water_level == 2) {
            if (wm->flow_map < s->texture_count && s->textures[wm->flow_map].gl) {
                glActiveTexture(GL_TEXTURE0 + UNIT_FLOW);
                glBindTexture(GL_TEXTURE_2D, s->textures[wm->flow_map].gl);
                sampling(wm, &m->state, s->textures[wm->flow_map].levels);
                flow_on = 1;
            }
            if (wm->reflection_map < s->texture_count && s->textures[wm->reflection_map].gl) {
                const Texture *cube = &s->textures[wm->reflection_map];
                glActiveTexture(GL_TEXTURE0 + UNIT_CUBE);
                glBindTexture(GL_TEXTURE_CUBE_MAP, cube->gl);
                max_lod = (float)cube->levels - 1;
                cube_on = 1;
            }
            glActiveTexture(GL_TEXTURE0);
        }
        glUniform4i(prog->water_maps, flow_on, cube_on, 0, 0);
        glUniform4fv(prog->water_params, 1, wm->water);
        glUniform1f(prog->cube_lod, max_lod);
    }
    glUniform4i(prog->wfx, wfx[0], wfx[1], wfx[2], wfx[3]);
    glUniform1i(prog->screenmode, screen);
    glUniform2fv(prog->uvoff, 1, uv);
    set_lights(prog, o);
    if (kind == KIND_LIT) {
        lit_uniforms(prog, c);
        glUniform1i(prog->litmode, litmode);
        map_uniforms(prog, s, c, mesh, &m->state);
    }
    glUniform1i(prog->spritemode, sprite);
    glUniform4fv(prog->sprite, 1, o->sprite);
    int attribs[4] = { 1, 0, 0, 0 };
    if (!sprite) {
        attribs_of(s, mesh, attribs);
    }
    glUniform4i(prog->attribs, attribs[0], attribs[1], attribs[2], attribs[3]);
    glUniform4i(prog->texmode, tex.gl != 0, tex.gl && tex.alpha, 0, 0);
    glUniform4f(prog->texalpha, tex.alpha_scale, 0.0f, 0.0f, 0.0f);
    glUniform4i(prog->alpha_sampler,
                s->converted && !deep && m->state.ate && tex.gl && tex.alpha && tex.levels == 1,
                tex.mat ? tex.mat->filter : m->state.mmag == 1,
                tex.mat ? tex.mat->wrap[0] : m->state.wms == 1,
                tex.mat ? tex.mat->wrap[1] : m->state.wmt == 1);
    glUniform4fv(prog->lod, 1, tex.lod);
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
    nw_gl_fog_draw((NwGlFogKind)nw_mtl_fog_kind(m->state.abe, &blend),
                   m->state.abe && blend.op == NW_BLEND_REVERSE_SUBTRACT ? GL_FUNC_REVERSE_SUBTRACT : GL_FUNC_ADD,
                   blend.dst == NW_BLEND_ONE_MINUS_SRC_ALPHA ? GL_ONE_MINUS_SRC_ALPHA : GL_SRC_ALPHA);
    static const GLenum ztst[4] = { GL_NEVER, GL_ALWAYS, GL_LEQUAL, GL_LESS };
    glDepthFunc(ztst[m->state.ztst & 3]);
    glBindVertexArray(vao);
    const void *first = (const void *)(uintptr_t)((size_t)mesh->first_index * sizeof(uint32_t));
    bool sorted = mesh->sorted >= 0 && sort_triangles(s, mesh, o->lv);
    if (sorted) {
        first = NULL;
    }
    NwMtlPass pass[NW_MTL_PASSES];
    uint32_t n = nw_mtl_passes(&m->state, pass);
    if (nw_gl_fog_floor_wanted()) {
        n = nw_mtl_floor_passes(pass, n);
    }
    for (uint32_t k = 0; k < n; k++) {
        nw_gl_fog_floor(pass[k].floor);
        glUniform4i(prog->atest, m->state.ate ? m->state.atst : 1, m->state.aref, pass[k].failed, 0);
        glColorMask(pass[k].rgb, pass[k].rgb, pass[k].rgb, pass[k].alpha && sp.alpha_writes);
        glDepthMask(pass[k].z);
        glDrawElements(GL_TRIANGLES, (GLsizei)mesh->indices, GL_UNSIGNED_INT, first);
    }
    /* The moving objects' shadows on what is lit as the level was (as nw_pcshadow_receive for its legacy draws):
       opaque, depth-writing, untested, without effects. */
    if (back && !sprite && shadow_mesh(c) && c->pclight == NW_PCLIGHT_NONE &&
        (kind == KIND_BAKED || kind == KIND_LAMBERT || kind == KIND_LAMBERT_ADD || kind == KIND_LAMBERT_ALPHA) &&
        !m->state.abe && !m->state.zmsk && !m->state.ate && m->fx[0] == 0.0f) {
        float centre[3], radius;
        world_sphere(mesh, c->local, centre, &radius);
        nw_pcshadow_receive_scene(c, o->lv, centre, radius, (int)mesh->indices, first);
    }
    if (sorted) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->ibo);
    }
    glBindVertexArray(0);
}

bool nw_scenepc_environment(const NwPacket *p, const float world_box[6], const NwPcEnvLocations *at, int unit_ibl,
                            int unit_probe0, int unit_probe1)
{
    const char *option = SDL_getenv("NUWORLD_IBL");
    const NwGpuScenePC *s = option && !SDL_strcmp(option, "off") ? NULL : p->pcenvironment;
    float lower[2][4] = { { 0 } }, upper[2][4] = { { 0 } }, capture[2][4] = { { 0 } }, lod[2] = { 0 };
    bool any = false;
    if (s && s->probe_count) {
        uint32_t selected[2];
        uint32_t count = NuGScnPCSelectProbes(s->probes, s->probe_count, world_box, selected);
        for (uint32_t i = 0; i < count; i++) {
            const NUGSCNPCPROBE_s *q = &s->probes[selected[i]];
            const Texture *t = &s->textures[q->texture];
            if (!t->gl) {
                continue;
            }
            memcpy(lower[i], q->box, 3 * sizeof(float));
            lower[i][3] = q->blend;
            memcpy(upper[i], q->box + 3, 3 * sizeof(float));
            upper[i][3] = q->strength;
            memcpy(capture[i], q->position, 3 * sizeof(float));
            capture[i][3] = q->yaw;
            lod[i] = (float)t->levels - 1;
            glActiveTexture(GL_TEXTURE0 + (GLenum)(i ? unit_probe1 : unit_probe0));
            glBindTexture(GL_TEXTURE_CUBE_MAP, t->gl);
            glEnable(0x884F); /* GL_TEXTURE_CUBE_MAP_SEAMLESS */
            any = true;
        }
    }
    glUniform4fv(at->probe_min, 2, lower[0]);
    glUniform4fv(at->probe_max, 2, upper[0]);
    glUniform4fv(at->probe_capture, 2, capture[0]);
    glUniform2fv(at->probe_lod, 1, lod);
    const Texture *ibl = s && s->environment_texture < s->texture_count ? &s->textures[s->environment_texture] : NULL;
    if (ibl && ibl->gl) {
        glActiveTexture(GL_TEXTURE0 + (GLenum)unit_ibl);
        glBindTexture(GL_TEXTURE_CUBE_MAP, ibl->gl);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glEnable(0x884F);
        glUniform4f(at->ibl_params, s->environment_strength, s->environment_yaw, (float)ibl->levels - 1.0f, 0.0f);
        any = true;
    } else {
        glUniform4f(at->ibl_params, 0.0f, 0.0f, 0.0f, 0.0f);
    }
    glActiveTexture(GL_TEXTURE0);
    return any;
}
