#include "gfx/backend.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "app.h"
#include "data/image_tables.h"
#include "frontend/debug.h"
#include "gfx/cloudvol.h"
#include "gfx/gem.h"
#include "gfx/gl.h"
#include "gfx/interp.h"
#include "gfx/meteor.h"
#include "gfx/modelpc.h"
#include "gfx/modelpcfx.h"
#include "gfx/postfx.h"
#include "gfx/rndr.h"
#include "gfx/pcshadow.h"
#include "gfx/pcsky.h"
#include "gfx/pcfx.h"
#include "gfx/pcprog.h"
#include "gfx/pctarget.h"
#include "gfx/pcvolume.h"
#include "gfx/pcworld.h"
#include "gfx/scenepc.h"
#include "gfx/ukaaura.h"
#include "gfx/vu.h"
#include "platform/crash.h"
#include "platform/log.h"
#include "platform/paths.h"

#define NW_BE_SURFS 16
#define NW_BE_SILHOUETTES 64
#define NW_BE_SILHOUETTE_SIZES 4

/* A GS surface: the adapter, the one place where a surface address finds its PC target (gfx/pctarget.h). A
   power-of-two picture at scale n, GS row y at rows from n * (th - 1 - y). */
typedef struct NwBeSurf {
    int32_t addr; /* NW_SURF_BACK, NW_SURF_FRONT, a GS address, 0 for the targets the port does not draw */
    int tw, th;   /* GS pixels */
    int n;
    NwPcTarget t;
} NwBeSurf;

static struct {
    NwBeSurf surf[NW_BE_SURFS];
    uint32_t nsurf;
    NwPcTarget copy;  /* scene_copy: the target's colour as a draw that reads it found it */
    NwPcTarget zcopy; /* its depth, likewise */
    bool zcopy_fresh; /* it is zcopy_of's depth still: only screen effects, which write none, drew since */
    const NwBeSurf *zcopy_of;
    NwBeSurf mask;    /* distortion_mask: what the candles' quads draw, under the scene's depth (gfx/pcfx.h) */
    NwBeSurf *masked; /* the target the mask stands in for, while it is bound */
    uint32_t fx_passes[5], legacy_cluts, legacy_reads; /* NUWORLD_TARGET_STATS: fog blur haze candles glow */
    /* The run's staged fog (gfx/pcsky.h): the command it draws at and the one it ends at (UINT32_MAX: not staged),
       the target it lies over, and, between the two, the state each draw into that target takes it from. */
    uint32_t fog_at, fog_end, fog_staged;
    NwBeSurf *fog_target;
    NwGlFog fog;
    bool fog_live;
    bool fx_trace; /* NUWORLD_TARGET_STATS: the first of each screen effect's values in the log */
    bool nowhere;  /* the target the packet asked for could not be made: what is meant for it is not drawn */
    GLuint zclut;
    NwBeSurf *target;
    bool hdr;
    bool alpha;            /* the target keeps alpha (not PSMCT24) */
    int width, height;
    int shown_w, shown_h;  /* the back buffer's size */
    uint64_t drawn;
    float drawn_t;
    bool history;     /* the run's packet reads the frame before (nw_be_history_begin) */
    uint64_t history_run; /* nw_be.runs of the run that last filled it; 0: never */
    double scene_clock;
    float seconds;         /* the clock's edges at the frame drawn, as seconds at 60 a second, wrapped at 10000 */
    bool storm_on;         /* the intro's storm runs in the frame drawn */
    NwCloudSky sky;        /* how far, blended as the frame is, and its sun */
    NwGpuJob *jobs;
    uint32_t jobcap;
    GLuint rect_vao, rect_vbo, rect_ibo;
    GLuint ot_ibo;
    GLuint pool, pool_tex;               /* joint palettes, a texture buffer on unit 3 */
    GLuint weights, weights_tex;         /* blend-shape weights, on unit 4 */
    GLuint verts_vao, verts_vbo;
    GLuint ptl_vao, ptl_vbo;
    NwVifVertex *rect_verts;
    uint32_t rect_cap;
    bool wireframe;
    bool grass_instancing, grass_trace;
    NwRenderOptions opts;
    uint64_t runs;
    const NwBeSurf *copy_of;
    uint64_t copy_run;
    uint32_t held[512];      /* the world's [video] gems draws, in NwPacket.cmds, till the scene behind them is drawn */
    uint32_t nheld;
    bool flushing;
    bool glow;          /* a material of this frame shines (nw_be_shines) */
    bool lighting;      /* the glow's picture is being drawn (nw_be_light) */
    uint32_t lit[256];  /* the draws under effects, in NwPacket.cmds, till the glow is laid over them */
    uint32_t nlit;
    int scale;
    int samples;
    GLint max_tex;      /* GL_MAX_TEXTURE_SIZE */
    GLint max_samples;  /* GL_MAX_SAMPLES */
    GLuint present_prog, present_vao;
    GLint present_rect, present_level, present_tone, present_mask, present_post_rect, present_bloom_strength;
    bool checked; /* glGetError after the first packet run */
    NwPcTarget sil[NW_BE_SILHOUETTES][NW_BE_SILHOUETTE_SIZES]; /* each hero's, at the sizes it has been drawn */
    uint32_t sil_id[NW_BE_SILHOUETTES];
    int sil_level[NW_BE_SILHOUETTES];
    uint32_t nsil;
} nw_be;

static const NwVuMaterial nw_be_default = { .state = { .ztst = 2 } };

static void nw_be_resolve(NwBeSurf *s);
static void nw_be_small_free(void);
static void nw_be_view_shutdown(void);
static void nw_be_tone(const NwPacket *p, NwBeSurf *back);

bool nw_backend_save(const char *path)
{
    NwBeSurf *back = NULL;
    for (uint32_t i = 0; i < nw_be.nsurf && !back; i++) {
        back = nw_be.surf[i].addr == NW_SURF_BACK ? &nw_be.surf[i] : NULL;
    }
    SDL_Surface *shot = NULL;
    if (!back) {
        SDL_SetError("nothing drawn yet");
    } else if ((shot = SDL_CreateSurface(nw_be.shown_w * back->n, nw_be.shown_h * back->n, SDL_PIXELFORMAT_RGBX32))) {
        nw_be_resolve(back);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, nw_pctarget_fbo(back->t));
        for (int y = 0; y < shot->h; y++) {
            glReadPixels(0, back->th * back->n - 1 - y, shot->w, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                         (uint8_t *)shot->pixels + (size_t)y * (size_t)shot->pitch);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
    bool ok = shot && SDL_SavePNG(shot, path);
    SDL_DestroySurface(shot);
    return ok;
}

static void nw_be_screenshot(void *user)
{
    (void)user;
    char *path = nw_debug_file(NW_PATHS_SCREENSHOTS, "png");
    if (path && nw_backend_save(path)) {
        nw_log_info(NW_LOG_GFX, "screenshot: %s", path);
    } else {
        nw_log_warn(NW_LOG_GFX, "screenshot: %s", SDL_GetError());
    }
    SDL_free(path);
}


static bool nw_be_present_init(void)
{
    GLuint p = nw_be.present_prog = nw_pc_program_raw("present.vert.glsl", "present.frag.glsl");
    if (!p) {
        return SDL_SetError("present: its shaders do not build, see the log");
    }
    nw_be.present_rect = glGetUniformLocation(p, "u_rect");
    nw_be.present_level = glGetUniformLocation(p, "u_level");
    nw_be.present_tone = glGetUniformLocation(p, "u_tone");
    nw_be.present_mask=glGetUniformLocation(p,"u_post_mask");
    nw_be.present_post_rect=glGetUniformLocation(p,"u_post_rect");
    nw_be.present_bloom_strength=glGetUniformLocation(p,"u_bloom_strength");
    nw_gl_colour_use(p);
    glUniform1i(glGetUniformLocation(p, "u_surf"), 2);
    glUniform1i(glGetUniformLocation(p,"u_bloom"),3);
    glUniform1i(glGetUniformLocation(p,"u_exposure"),4);
    glGenVertexArrays(1, &nw_be.present_vao);
    return true;
}

bool nw_backend_init(void)
{
    nw_gl_colour_reset();
    nw_be.opts.scale = 1;
    const char *grass = SDL_getenv("NUWORLD_GRASS_INSTANCING");
    nw_be.grass_instancing = !grass || SDL_strcmp(grass, "off") != 0;
    nw_be.grass_trace = grass && SDL_strcmp(grass, "trace") == 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &nw_be.max_tex);
    glGetIntegerv(GL_MAX_SAMPLES, &nw_be.max_samples);
    uint64_t start = SDL_GetTicks();
    nw_pc_program_raw_start("present.vert.glsl", "present.frag.glsl");
    if (!nw_vu_init() || !nw_be_present_init()) {
        return false;
    }
    nw_log_info(NW_LOG_GL, "shaders ready in %d ms", (int)(SDL_GetTicks() - start));
    return true;
}

void nw_backend_debug_menu(void)
{
    nw_debug_toggle("Debug", "Wireframe", &nw_be.wireframe);
    nw_debug_action("Debug", "Screenshot", SDL_SCANCODE_F12, nw_be_screenshot, NULL);
}

static void nw_be_surf_free(NwBeSurf *s)
{
    nw_pctarget_free(&s->t);
    memset(s, 0, sizeof(*s));
}

/* Multisampled draws into the textures before a read; rebinds the target's framebuffer after. */
static void nw_be_resolve(NwBeSurf *s)
{
    nw_pctarget_resolve(s->t);
}

static bool nw_be_linear(const NwBeSurf *s)
{
    return nw_pctarget_linear(s->t);
}

static void nw_be_set_linear(NwBeSurf *s, bool linear)
{
    nw_pctarget_set_encoding(s->t, linear ? NW_PCE_LINEAR : NW_PCE_DISPLAY);
}

void nw_backend_shutdown(void)
{
    const char *report = SDL_getenv("NUWORLD_TARGET_STATS");
    if (report && *report && *report != '0' && nw_be.runs) {
        nw_log_info(NW_LOG_GL,
                    "screen effects in %llu runs: %u fog, %u blur, %u haze, %u candle and %u glow passes; legacy: %u "
                    "depth palettes, %u target reads; fog under the blended draws in %u runs",
                    (unsigned long long)nw_be.runs, nw_be.fx_passes[0], nw_be.fx_passes[1], nw_be.fx_passes[2],
                    nw_be.fx_passes[3], nw_be.fx_passes[4], nw_be.legacy_cluts, nw_be.legacy_reads,
                    nw_be.fog_staged);
    }
    for (uint32_t i = 0; i < nw_be.nsurf; i++) {
        nw_be_surf_free(&nw_be.surf[i]);
    }
    nw_pctarget_free(&nw_be.copy);
    nw_pctarget_free(&nw_be.zcopy);
    nw_pctarget_free(&nw_be.mask.t);
    nw_be_small_free();
    glDeleteTextures(1, &nw_be.zclut);
    glDeleteVertexArrays(1, &nw_be.rect_vao);
    glDeleteBuffers(1, &nw_be.rect_vbo);
    glDeleteBuffers(1, &nw_be.rect_ibo);
    glDeleteBuffers(1, &nw_be.ot_ibo);
    glDeleteBuffers(1, &nw_be.pool);
    glDeleteTextures(1, &nw_be.pool_tex);
    glDeleteBuffers(1, &nw_be.weights);
    glDeleteTextures(1, &nw_be.weights_tex);
    glDeleteVertexArrays(1, &nw_be.verts_vao);
    glDeleteBuffers(1, &nw_be.verts_vbo);
    glDeleteVertexArrays(1, &nw_be.ptl_vao);
    glDeleteBuffers(1, &nw_be.ptl_vbo);
    nw_gl_colour_delete(nw_be.present_prog);
    glDeleteVertexArrays(1, &nw_be.present_vao);
    nw_postfx_shutdown();
    nw_cloudvol_shutdown();
    nw_ukaaura_shutdown();
    nw_meteor_shutdown();
    nw_pcshadow_shutdown();
    nw_pcworld_shutdown();
    nw_pcvolume_shutdown();
    nw_pcsky_shutdown();
    nw_pcfx_shutdown();
    nw_pclit_shutdown();
    nw_modelpc_shutdown();
    nw_scenepc_shutdown();
    nw_pcptl_shutdown();
    nw_be_view_shutdown();
    nw_pc_program_shutdown();
    nw_vu_shutdown();
    nw_pctarget_shutdown();
    SDL_free(nw_be.jobs);
    SDL_free(nw_be.rect_verts);
    memset(&nw_be, 0, sizeof(nw_be));
}

/* Each sprite as a quad of two triangles, s and t from (0, 0) to (1, 1), its size in tex.zw. */
static void nw_be_sprites_upload(NwGpuSprites *s)
{
    uint32_t n = s->sprites.count;
    NwVuSpriteVertex *v = SDL_malloc((size_t)n * 4 * sizeof(*v) + 1);
    uint32_t *idx = SDL_malloc((size_t)n * 6 * sizeof(*idx) + 1);
    if (!v || !idx) {
        SDL_free(v);
        SDL_free(idx);
        return;
    }
    for (uint32_t i = 0; i < n; i++) {
        static const uint32_t quad[6] = { 0, 1, 2, 1, 3, 2 };
        const NwVifSprite *sp = &s->sprites.sprites[i];
        for (int k = 0; k < 4; k++) {
            NwVuSpriteVertex *c = &v[i * 4 + k];
            const float pos[4] = { sp->pos[0], sp->pos[1], sp->pos[2], 0.0f };
            const float tex[4] = { (float)(k & 1), (float)(k >> 1), sp->size[0], sp->size[1] };
            memcpy(c->pos, pos, sizeof(pos));
            memcpy(c->tex, tex, sizeof(tex));
            memcpy(c->col, sp->col, 4);
        }
        for (int k = 0; k < 6; k++) {
            idx[i * 6 + k] = i * 4 + quad[k];
        }
    }
    glGenVertexArrays(1, &s->vao);
    glBindVertexArray(s->vao);
    glGenBuffers(1, &s->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, s->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)n * 4 * (GLsizeiptr)sizeof(*v), v, GL_STATIC_DRAW);
    glGenBuffers(1, &s->ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)n * 6 * (GLsizeiptr)sizeof(*idx), idx, GL_STATIC_DRAW);
    nw_vu_sprite_attribs();
    SDL_free(v);
    SDL_free(idx);
}

static void nw_be_skin_upload(NwGpuSkin *s)
{
    glGenVertexArrays(1, &s->vao);
    glBindVertexArray(s->vao);
    glGenBuffers(1, &s->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, s->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)s->skin.nverts * (GLsizeiptr)sizeof(NwVifSkinVertex), s->skin.verts,
                 GL_STATIC_DRAW);
    glGenBuffers(1, &s->ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)s->skin.ntris * 12, s->skin.tris, GL_STATIC_DRAW);
    nw_vu_skin_attribs();
    if (s->skin.ndeltas) {
        glGenBuffers(1, &s->deltas);
        glBindBuffer(GL_TEXTURE_BUFFER, s->deltas);
        glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)s->skin.ndeltas * (GLsizeiptr)sizeof(*s->skin.deltas),
                     s->skin.deltas, GL_STATIC_DRAW);
        glGenTextures(1, &s->delta_tex);
        glBindTexture(GL_TEXTURE_BUFFER, s->delta_tex);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, s->deltas);
    }
}

static void nw_be_mesh_bounds(NwGpuMesh *m)
{
    if (!m->mesh.nverts) {
        return;
    }
    memcpy(m->bounds[0], m->mesh.verts[0].pos, sizeof(m->bounds[0]));
    memcpy(m->bounds[1], m->bounds[0], sizeof(m->bounds[1]));
    for (uint32_t i = 1; i < m->mesh.nverts; i++) {
        for (int axis = 0; axis < 3; axis++) {
            float x = m->mesh.verts[i].pos[axis];
            m->bounds[0][axis] = SDL_min(m->bounds[0][axis], x);
            m->bounds[1][axis] = SDL_max(m->bounds[1][axis], x);
        }
    }
}

static void nw_be_mesh_upload(NwGpuMesh *m)
{
    glGenVertexArrays(1, &m->vao);
    glBindVertexArray(m->vao);
    glGenBuffers(1, &m->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)m->mesh.nverts * (GLsizeiptr)sizeof(NwVifVertex), m->mesh.verts,
                 GL_STATIC_DRAW);
    glGenBuffers(1, &m->ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)m->mesh.ntris * 12, m->mesh.tris, GL_STATIC_DRAW);
    nw_vu_attribs();
}

/* The old mesh of a PC model's piece (gfx/modelpc.h) is not uploaded with the model: the model renderer draws the
   piece from its part. These upload it at the first draw that renderer leaves to it. false: nothing to draw. */
static bool nw_be_old_mesh(const NwGpuMesh *mesh)
{
    if (mesh && !mesh->vao && mesh->pc && mesh->mesh.nverts) { /* none without the old meshes (NUWORLD_MODELPC=parts) */
        nw_be_mesh_upload((NwGpuMesh *)mesh);
    }
    return mesh && mesh->vao;
}

static bool nw_be_old_skin(const NwGpuSkin *skin)
{
    if (skin && !skin->vao && skin->pc && skin->skin.nverts) {
        nw_be_skin_upload((NwGpuSkin *)skin);
    }
    return skin && skin->vao;
}

static const char *const nw_be_job_names[] = { "upload mesh",  "upload texture", "upload sprites",
                                               "upload skin",  "upload PC scene", "upload PC model",
                                               "free mesh",    "free texture",   "free sprites",
                                               "free skin",    "free PC scene",  "free PC model",
                                               "free host memory" };
_Static_assert(SDL_arraysize(nw_be_job_names) == NW_GPU_FREE_HOST + 1, "a name per NwGpuOp");
static const char *const nw_be_cmd_names[] = { "draw",  "draw ordering table", "clear",     "rect",
                                               "sprites", "target",            "skin",      "verts",
                                               "particles", "volumes",         "waves" };
_Static_assert(SDL_arraysize(nw_be_cmd_names) == NW_CMD_WAVES + 1, "a name per NwCmdOp");

static void nw_be_job(const NwGpuJob *job)
{
    NwGpuMesh *m = job->obj;
    NwGpuTex *t = job->obj;
    NwGpuSkin *sk = job->obj;
    switch (job->op) {
    case NW_GPU_UPLOAD_MESH:
        nw_be_mesh_bounds(m);
        if (!m->pc) {
            nw_be_mesh_upload(m);
        }
        break;
    case NW_GPU_UPLOAD_TEX:
        nw_pclit_texture_free(t); /* new texels: the PC path's copy is made again on its next use */
        nw_vu_texture(&t->gl, &t->tex);
        break;
    case NW_GPU_FREE_MESH:
        glDeleteVertexArrays(1, &m->vao);
        glDeleteBuffers(1, &m->vbo);
        glDeleteBuffers(1, &m->ibo);
        nw_vif_free(&m->mesh);
        SDL_free(m);
        break;
    case NW_GPU_FREE_TEX:
        nw_pclit_texture_free(t);
        nw_vu_texture_free(&t->gl);
        nw_tex_free(&t->tex);
        SDL_free((void *)t->native.data);
        SDL_free(t);
        break;
    case NW_GPU_UPLOAD_SPRITES:
        nw_be_sprites_upload(job->obj);
        break;
    case NW_GPU_FREE_SPRITES:
        glDeleteVertexArrays(1, &((NwGpuSprites *)job->obj)->vao);
        glDeleteBuffers(1, &((NwGpuSprites *)job->obj)->vbo);
        glDeleteBuffers(1, &((NwGpuSprites *)job->obj)->ibo);
        nw_vif_sprites_free(&((NwGpuSprites *)job->obj)->sprites);
        SDL_free(job->obj);
        break;
    case NW_GPU_UPLOAD_SKIN:
        if (!sk->pc) {
            nw_be_skin_upload(sk);
        }
        break;
    case NW_GPU_FREE_SKIN:
        glDeleteVertexArrays(1, &sk->vao);
        glDeleteBuffers(1, &sk->vbo);
        glDeleteBuffers(1, &sk->ibo);
        glDeleteBuffers(1, &sk->deltas);
        glDeleteTextures(1, &sk->delta_tex);
        nw_vif_skin_free(&sk->skin);
        SDL_free(sk);
        break;
    case NW_GPU_UPLOAD_SCENEPC:
        nw_scenepc_upload(job->obj);
        break;
    case NW_GPU_FREE_SCENEPC:
        nw_scenepc_free(job->obj);
        break;
    case NW_GPU_UPLOAD_MODELPC:
        nw_modelpc_upload(job->obj);
        break;
    case NW_GPU_FREE_MODELPC:
        nw_modelpc_free(job->obj);
        break;
    case NW_GPU_FREE_HOST:
        SDL_free(job->obj);
        break;
    }
}

/* 24-bit Z like the GS's, readable as a texture; a rescale keeps the picture. False: the GL refused it. */
static bool nw_be_surf_make(NwBeSurf *s, int32_t addr, int tw, int th)
{
    int n = nw_be.scale;
    NwPcTargetDesc d = {
        .role = addr == NW_SURF_BACK    ? "scene_colour"
                : addr == NW_SURF_FRONT ? "scene_history"
                : addr == NW_SURF_PAUSE ? "pause_snapshot"
                : addr == NW_SURF_SHADOW ? "shadow_mask"
                : addr <= NW_SURF_GRAB   ? "frame_grab"
                                        : "legacy_surface",
        .width = tw * n,
        .height = th * n,
        .colour = nw_be.hdr ? NW_PCF_RGBA16F : NW_PCF_RGBA8,
        .depth = true,
        .encoding = nw_be.hdr ? NW_PCE_LINEAR : NW_PCE_DISPLAY,
        .levels = addr == NW_SURF_BACK ? 12 : 0, /* the present reads the back buffer's levels when it shrinks */
        .lifetime = addr == NW_SURF_BACK ? NW_PCL_FRAME : NW_PCL_PERSISTENT,
    };
    bool rescale = nw_pctarget_valid(s->t) && s->tw == tw && s->th == th && s->n != n;
    s->addr = addr;
    if (!nw_pctarget_ensure(&s->t, &d, rescale)) {
        s->tw = s->th = s->n = 0;
        return false;
    }
    s->tw = tw;
    s->th = th;
    s->n = n;
    return true;
}

/* Made at tw x th if it is new or its size changed; NULL with none left. */
static NwBeSurf *nw_be_surf(int32_t addr, int tw, int th)
{
    NwBeSurf *s = NULL;
    for (uint32_t i = 0; i < nw_be.nsurf && !s; i++) {
        s = nw_be.surf[i].addr == addr ? &nw_be.surf[i] : NULL;
    }
    if (!s && nw_be.nsurf < NW_BE_SURFS) {
        s = &nw_be.surf[nw_be.nsurf++];
    }
    return s && nw_be_surf_make(s, addr, tw, th) ? s : NULL;
}

static void nw_be_bind(NwBeSurf *s, int width, int height)
{
    nw_pctarget_bind(s->t);
    glViewport(0, (s->th - height) * s->n, width * s->n, height * s->n);
    nw_be.target = s;
    nw_gl_colour_linear(nw_be_linear(s));
    nw_be.width = width;
    nw_be.height = height;
    if (s->addr == NW_SURF_BACK) {
        nw_be.shown_w = width;
        nw_be.shown_h = height;
    }
}

/* Under the back buffer's Z at its size a target shares it and its MSAA (not the front buffer); else its own. */
static void nw_be_target(const NwCmd *c)
{
    NwSurf surf = c->target.surf;
    if (!surf.addr) {
        surf.tw = (uint16_t)c->target.width;
        surf.th = (uint16_t)c->target.height;
    }
    NwBeSurf *back = NULL;
    for (uint32_t i = 0; i < nw_be.nsurf && !back; i++) {
        back = nw_be.surf[i].addr == NW_SURF_BACK ? &nw_be.surf[i] : NULL;
    }
    NwBeSurf *s = nw_be_surf(surf.addr, surf.tw, surf.th);
    if (s) {
        bool shared =
            c->target.zback && back && back != s && back->tw == s->tw && back->th == s->th && back->n == s->n;
        bool ms = s == back ? nw_be.samples > 1
                            : shared && nw_pctarget_multisampled(back->t) && s->addr != NW_SURF_FRONT;
        if (!ms && !nw_be.samples) {
            nw_pctarget_trim(s->t);
        }
        nw_pctarget_use(s->t, ms ? nw_be.samples : 0, shared ? back->t : (NwPcTarget){ 0 });
        nw_be_bind(s, c->target.width, c->target.height);
        nw_be.alpha = surf.tcc || !surf.addr;
        nw_vu_alpha_writes(nw_be.alpha);
        nw_pclit_alpha_writes(nw_be.alpha);
        nw_scenepc_alpha_writes(nw_be.alpha);
    }
    nw_be.nowhere = !s;
}

/* The scene copy at s's extent and format, the back buffer's levels with it: the tone pass trades the two. */
static bool nw_be_copy_make(const NwBeSurf *s)
{
    const NwPcTargetDesc *of = nw_pctarget_desc(s->t);
    if (!of) {
        return false;
    }
    NwPcTargetDesc d = { .role = "scene_copy", .width = of->width, .height = of->height, .colour = of->colour,
                         .encoding = of->encoding, .levels = 12 };
    return nw_pctarget_ensure(&nw_be.copy, &d, false);
}

/* s's colour as it is now in the scene copy: a texture cannot be drawn into and read at once. */
static bool nw_be_copy_colour(NwBeSurf *s)
{
    if (!nw_be_copy_make(s) || !nw_pctarget_copy(nw_be.copy, s->t, NULL, NULL, NW_PCT_COLOUR, false)) {
        return false;
    }
    nw_be.copy_of = s;
    nw_be.copy_run = nw_be.runs;
    nw_pctarget_set_encoding(nw_be.copy, nw_be_linear(s) ? NW_PCE_LINEAR : NW_PCE_DISPLAY);
    return true;
}

/* The target's depth as a texture: a copy, for the same reason. 0: none. */
static GLuint nw_be_depth_copy(void)
{
    const NwPcTargetDesc *of = nw_pctarget_desc(nw_be.target->t);
    if (!of) {
        return 0;
    }
    NwPcTargetDesc d = { .role = "scene_depth_copy", .width = of->width, .height = of->height, .depth = true,
                         .encoding = NW_PCE_DATA };
    if (!nw_pctarget_ensure(&nw_be.zcopy, &d, false) ||
        !nw_pctarget_copy(nw_be.zcopy, nw_be.target->t, NULL, NULL, NW_PCT_DEPTH, false)) {
        return 0;
    }
    return nw_pctarget_depth(nw_be.zcopy);
}

/* The bound target's depth for the screen effects: one copy serves those that follow one another. 0: none. */
static GLuint nw_be_fx_depth(void)
{
    if (!nw_be.zcopy_fresh || nw_be.zcopy_of != nw_be.target) {
        nw_be.zcopy_fresh = nw_be_depth_copy() != 0;
        nw_be.zcopy_of = nw_be.target;
    }
    return nw_be.zcopy_fresh ? nw_pctarget_depth(nw_be.zcopy) : 0;
}

/* Where the run's fog goes when the frame stages it: at the first place a scene marked its blended draws' beginning
   since the target's depth was last cleared (what is drawn before that clear is a backdrop: the fog's own command
   sees it by the cleared depth), on the target the fog's own command finds bound. No such place: at its command. */
static void nw_be_fog_plan(const NwPacket *p)
{
    nw_be.fog_at = nw_be.fog_end = UINT32_MAX;
    nw_be.fog_target = NULL;
    nw_be.fog_live = false;
    nw_gl_fog(NULL);
    if (!p->pcfog.on || !p->pcfog.staged) {
        return;
    }
    int32_t target = NW_SURF_BACK, mark_target = 0;
    uint32_t mark = UINT32_MAX;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        if (c->op == NW_CMD_TARGET) {
            target = c->target.surf.addr;
        } else if (c->op == NW_CMD_CLEAR && (c->clear.mask & 2) && mark != UINT32_MAX && mark_target == target) {
            mark = UINT32_MAX;
        } else if (c->op == NW_CMD_PCFOG && c->count) {
            if (mark == UINT32_MAX) {
                mark = i;
                mark_target = target;
            }
        } else if (c->op == NW_CMD_PCFOG) {
            if (mark != UINT32_MAX && mark_target == target) {
                nw_be.fog_at = mark;
                nw_be.fog_end = i;
            }
            return;
        }
    }
}

/* The draws that follow take the staged fog, or not: only those into the target it lies over. */
static void nw_be_fog_follow(void)
{
    nw_gl_fog(nw_be.fog_live && nw_be.target == nw_be.fog_target ? &nw_be.fog : NULL);
}

/* What a screen effect draws over (gfx/pcfx.h): the bound target's view, and the scene as it stands, its colour
   over rect (the frame's pixels x0 y0 x1 y1; NULL the view) copied now, its depth copied once for the effects that
   follow one another. Colour or depth 0 where there is no copy to be had: the pass leaves itself out. */
static void nw_be_fx_frame(NwPcFxFrame *f, const float rect[4], bool depth)
{
    NwBeSurf *s = nw_be.target;
    memset(f, 0, sizeof(*f));
    f->view[0] = 0;
    f->view[1] = (s->th - nw_be.height) * s->n;
    f->view[2] = nw_be.width * s->n;
    f->view[3] = nw_be.height * s->n;
    f->width = (float)nw_be.width;
    f->height = (float)nw_be.height;
    f->linear = nw_be_linear(s);
    int box[4] = { f->view[0], f->view[1], f->view[2], f->view[3] };
    if (rect) {
        /* Two pixels of the frame more each way: the passes read a little beside what they write. */
        int x0 = (int)SDL_floorf((rect[0] - 2.0f) * (float)s->n), x1 = (int)SDL_ceilf((rect[2] + 2.0f) * (float)s->n);
        int y0 = (int)SDL_floorf((rect[1] - 2.0f) * (float)s->n), y1 = (int)SDL_ceilf((rect[3] + 2.0f) * (float)s->n);
        x0 = SDL_clamp(x0, 0, f->view[2]);
        x1 = SDL_clamp(x1, 0, f->view[2]);
        y0 = SDL_clamp(y0, 0, f->view[3]);
        y1 = SDL_clamp(y1, 0, f->view[3]);
        box[0] = x0;
        box[1] = f->view[1] + f->view[3] - y1;
        box[2] = x1 - x0;
        box[3] = y1 - y0;
    }
    if (box[2] > 0 && box[3] > 0 && nw_be_copy_make(s) &&
        nw_pctarget_copy(nw_be.copy, s->t, box, box, NW_PCT_COLOUR, false)) {
        nw_be.copy_of = NULL; /* part of the picture only: no draw may take it for its backdrop */
        nw_pctarget_set_encoding(nw_be.copy, f->linear ? NW_PCE_LINEAR : NW_PCE_DISPLAY);
        f->colour = nw_pctarget_colour(nw_be.copy);
    }
    if (depth) {
        f->depth = nw_be_fx_depth();
    }
}

/* The candles' mask (gfx/pcfx.h): opened, it takes the draws in the target's place, clear, under the target's depth;
   closed, the target is back and the mask's texture returned (0: there was none, and the quads drew nowhere). */
static void nw_be_fx_mask_open(void)
{
    NwBeSurf *s = nw_be.target, *m = &nw_be.mask;
    const NwPcTargetDesc *of = nw_pctarget_desc(s->t);
    if (!of || nw_be.masked) {
        return;
    }
    NwPcTargetDesc d = { .role = "distortion_mask", .width = of->width, .height = of->height,
                         .colour = NW_PCF_RGBA8, .encoding = NW_PCE_DATA, .clamp = true };
    if (!nw_pctarget_ensure(&m->t, &d, false)) {
        return;
    }
    int width = nw_be.width, height = nw_be.height;
    m->addr = 0;
    m->tw = s->tw;
    m->th = s->th;
    m->n = s->n;
    nw_pctarget_use(m->t, nw_pctarget_multisampled(s->t) ? nw_be.samples : 0, s->t);
    nw_be.masked = s;
    nw_be_bind(m, width, height);
    GLint scissor;
    glGetIntegerv(GL_SCISSOR_TEST, &scissor);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }
}

static GLuint nw_be_fx_mask_close(void)
{
    if (!nw_be.masked) {
        return 0;
    }
    int width = nw_be.width, height = nw_be.height;
    nw_pctarget_resolve(nw_be.mask.t);
    nw_be_bind(nw_be.masked, width, height);
    nw_be.masked = NULL;
    return nw_pctarget_colour(nw_be.mask.t);
}

/* The target itself is read from a copy, as a texture cannot be both. */
static const NwVuTexture *nw_be_surf_tex(const NwSurf *surf, bool tcc)
{
    static NwVuTexture tex;
    NwBeSurf *s = NULL;
    for (uint32_t i = 0; i < nw_be.nsurf && !s; i++) {
        s = nw_be.surf[i].addr == surf->addr && nw_pctarget_valid(nw_be.surf[i].t) ? &nw_be.surf[i] : NULL;
    }
    if (!s) {
        return NULL;
    }
    NwPcTarget from = s->t;
    nw_pctarget_sampled(s->t);
    if (s == nw_be.target) {
        if (!nw_be_copy_colour(s)) {
            return NULL;
        }
        from = nw_be.copy;
    } else {
        nw_be_resolve(s);
    }
    tex = (NwVuTexture){ .index = nw_pctarget_colour(from), .tcc = tcc, .surface = true,
                         .linear = nw_pctarget_linear(from) };
    return &tex;
}

/* NULL: no copy to be had, and the draw blends as the GL does. */
static const NwVuTexture *nw_be_dst(void)
{
    static NwVuTexture tex;
    nw_be.legacy_reads++;
    if (!nw_be_copy_colour(nw_be.target)) {
        return NULL;
    }
    tex = (NwVuTexture){ .index = nw_pctarget_colour(nw_be.copy), .tcc = true, .surface = true,
                         .linear = nw_pctarget_linear(nw_be.copy) };
    return &tex;
}

/* NULL: no depth to read, and the draw that asked is left out. */
static const NwVuZClut *nw_be_zclut(const NwZClut *z)
{
    static NwVuZClut vz;
    GLuint depth = nw_be_depth_copy();
    nw_be.zcopy_fresh = false;
    nw_be.legacy_cluts++;
    if (!depth) {
        return NULL;
    }
    glActiveTexture(GL_TEXTURE0 + 7);
    if (!nw_be.zclut) {
        glGenTextures(1, &nw_be.zclut);
        glBindTexture(GL_TEXTURE_2D, nw_be.zclut);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8UI, 256, 1, 0, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, NULL);
    }
    glBindTexture(GL_TEXTURE_2D, nw_be.zclut);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA_INTEGER, GL_UNSIGNED_BYTE, z->clut);
    glActiveTexture(GL_TEXTURE0);
    vz = (NwVuZClut){ depth, nw_be.zclut, z->shift, z->base, z->far, z->near,
                      { z->spot ? 2u : z->clear ? 1u : 0u, z->clear_z[0], z->clear_z[1] }, z->alpha, z->ad };
    return &vz;
}

/* GS coordinates (12.4 from XYOFFSET, Z 0 .. 2^23 - 1, larger nearer) to GL clip space (smaller nearer). */
static void nw_be_gs(const NwView *v, int width, int height, float g[16])
{
    memset(g, 0, 16 * sizeof(float));
    g[0] = 1.0f / (8.0f * (float)width);
    g[5] = -1.0f / (8.0f * (float)height);
    g[10] = -2.0f / 8388607.0f;
    g[12] = -(float)v->xyoffset[0] / (8.0f * (float)width) - 1.0f;
    g[13] = (float)v->xyoffset[1] / (8.0f * (float)height) + 1.0f;
    g[14] = 1.0f;
    g[15] = 1.0f;
}

static void nw_be_screen(const NwView *v, int width, int height, float out[16])
{
    float g[16];
    nw_be_gs(v, width, height, g);
    NwVuObject o;
    nw_vu1init(&o, v->vs, g);
    memcpy(out, o.lv, sizeof(o.lv));
}

static NwVuMaterial nw_be_material(const NwPacket *p, const NwCmd *c, bool uvrow)
{
    NwVuMaterial m = nw_be_default;
    if (c->mtl != NW_MTL_NONE) {
        const NwMtlSnap *s = &p->mtls[c->mtl];
        memcpy(m.diffuse, s->diffuse, sizeof(m.diffuse));
        memcpy(m.fx, s->fx, sizeof(m.fx));
        memcpy(m.vu, s->vu, sizeof(m.vu));
        m.uvoff[0] = s->vu[0];
        m.uvoff[1] = s->vu[1];
        m.uvoff[2] = uvrow ? (float)s->row[0] : 0.0f;
        m.uvoff[3] = uvrow ? (float)s->row[1] : 0.0f;
        m.tex = s->surf.addr ? nw_be_surf_tex(&s->surf, s->surf.tcc) : s->tex ? &s->tex->gl : NULL;
        m.layer = s->layer;
        m.uv = s->uv;
        m.state = s->gs;
        m.pc = s->pc;
        memcpy(m.maps, s->maps, sizeof(m.maps));
    }
    return m;
}

/* Whether an effect shines, so its frame has a glow: a lamp's colour, or the metal's while its electricity is on. */
static bool nw_be_shines(const float fx[16])
{
    bool metal = fx[0] == (float)NW_MTL_FX_METAL, lamp = fx[0] == (float)NW_MTL_FX_GLOSS && fx[11] >= 0.0f;
    return (metal && fx[9] > 0.0f) || ((metal || lamp) && (fx[12] > 0.0f || fx[13] > 0.0f || fx[14] > 0.0f));
}

/* While the glow's picture is drawn (nw_be_glow_flush), a part's light in place of the part: the program set up for
   one draw. False: the part itself is wanted. */
static bool nw_be_light(NwVuProgram program, const NwVuObject *o, const NwVuMaterial *m)
{
    if (!nw_be.lighting) {
        return false;
    }
    NwVuMaterial light = *m;
    light.state.abe = 0;
    light.dst = NULL;
    NwMtlPass pass[NW_MTL_PASSES];
    nw_vu_use(program, o, &light, pass);
    nw_vu_light(program);
    nw_vu_pass(program, &light, &pass[0]);
    return true;
}

static void nw_be_passes(NwVuProgram program, const NwVuObject *o, const NwVuMaterial *m, GLsizei count,
                         const void *first, bool black)
{
    if (nw_be_light(program, o, m)) {
        glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, first);
        return;
    }
    NwMtlPass pass[NW_MTL_PASSES];
    uint32_t n = nw_vu_use(program, o, m, pass);
    if (black) {
        nw_vu_black(program, m->state.abe); /* a silhouette against the light (NwCmd.heroes_black) */
    }
    for (uint32_t k = 0; k < n; k++) {
        nw_vu_pass(program, m, &pass[k]);
        glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, first);
    }
}

static void nw_sky_draw(int x, int y, int w, int h, int gs_w);
static void nw_clouds_draw(const NwPacket *p, const NwCmd *c);
static NwClouds nw_clouds_frame;

/* As the GS clears: sprites over the scissor with ZTST ALWAYS, the alpha test masking colour or Z; 0x80 alpha = 1.0. */
static void nw_be_clear(const NwPacket *p, const NwCmd *c)
{
    const int32_t *sc = p->views[c->view].scissor;
    int n = nw_be.target->n;
    glEnable(GL_SCISSOR_TEST);
    glScissor(sc[0] * n, (nw_be.target->th - 1 - sc[3]) * n, (sc[2] - sc[0] + 1) * n, (sc[3] - sc[1] + 1) * n);
    bool rgb = c->clear.mask & 1, z = c->clear.mask & 2;
    glColorMask(rgb, rgb, rgb, rgb && nw_be.alpha);
    glDepthMask(z);
    float rgbc[3];
    for (int k = 0; k < 3; k++) rgbc[k] = nw_be_linear(nw_be.target) ? powf(c->clear.rgba[k] / 255.0f, 2.2f) : c->clear.rgba[k] / 255.0f;
    glClearColor(rgbc[0], rgbc[1], rgbc[2],
                 SDL_min(c->clear.rgba[3] / 128.0f, 1.0f));
    glClearDepth(1.0 - c->clear.z / 8388607.0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    if (rgb && nw_be.target && nw_be.target->addr == NW_SURF_BACK) {
        nw_sky_draw(sc[0] * n, (nw_be.target->th - 1 - sc[3]) * n, (sc[2] - sc[0] + 1) * n, (sc[3] - sc[1] + 1) * n,
                    sc[2] - sc[0] + 1);
    }
}

/* GS coordinates for the unlit program, s and t x4096. */
static void nw_be_rects(const NwPacket *p)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        n += p->cmds[i].op == NW_CMD_RECT;
    }
    if (!n) {
        return;
    }
    if (n > nw_be.rect_cap) {
        NwVifVertex *verts = SDL_realloc(nw_be.rect_verts, (size_t)n * 4 * sizeof(*verts));
        uint32_t *idx = SDL_malloc((size_t)n * 6 * sizeof(*idx));
        if (!verts || !idx) {
            SDL_free(idx);
            return;
        }
        for (uint32_t r = 0; r < n; r++) {
            static const uint32_t quad[6] = { 0, 1, 2, 1, 3, 2 };
            for (int k = 0; k < 6; k++) {
                idx[r * 6 + k] = r * 4 + quad[k];
            }
        }
        if (!nw_be.rect_vao) {
            glGenVertexArrays(1, &nw_be.rect_vao);
            glGenBuffers(1, &nw_be.rect_vbo);
            glGenBuffers(1, &nw_be.rect_ibo);
        }
        glBindVertexArray(nw_be.rect_vao);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nw_be.rect_ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)n * 6 * (GLsizeiptr)sizeof(*idx), idx, GL_STATIC_DRAW);
        SDL_free(idx);
        nw_be.rect_verts = verts;
        nw_be.rect_cap = n;
    }
    NwVifVertex *v = nw_be.rect_verts;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        if (c->op != NW_CMD_RECT) {
            continue;
        }
        for (int k = 0; k < 4; k++, v++) {
            memset(v, 0, sizeof(*v));
            v->pos[0] = (float)c->rect.xy[k & 1 ? 2 : 0];
            v->pos[1] = (float)c->rect.xy[k & 2 ? 3 : 1];
            v->tex[0] = (int16_t)(c->rect.st[k & 1 ? 2 : 0] * 4096.0f);
            v->tex[1] = (int16_t)(c->rect.st[k & 2 ? 3 : 1] * 4096.0f);
            memcpy(v->col, c->rect.rgba, 4);
        }
    }
    glBindVertexArray(nw_be.rect_vao);
    glBindBuffer(GL_ARRAY_BUFFER, nw_be.rect_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(v - nw_be.rect_verts) * (GLsizeiptr)sizeof(*v), nw_be.rect_verts,
                 GL_STREAM_DRAW);
    nw_vu_attribs();
}

static void nw_be_rect(const NwPacket *p, const NwCmd *c, uint32_t index)
{
    NwVuObject o;
    float g[16];
    nw_be_gs(&p->views[c->view], nw_be.width, nw_be.height, g);
    memset(&o, 0, sizeof(o));
    memcpy(o.lv, g, sizeof(o.lv));
    NwVuMaterial m = nw_be_material(p, c, false);
    glBindVertexArray(nw_be.rect_vao);
    nw_be_passes(NW_VU_TRICU, &o, &m, 6, (const void *)(uintptr_t)(index * 6 * sizeof(uint32_t)), false);
}

static void nw_be_verts(const NwPacket *p)
{
    if (!p->nverts) {
        return;
    }
    if (!nw_be.verts_vao) {
        glGenVertexArrays(1, &nw_be.verts_vao);
        glGenBuffers(1, &nw_be.verts_vbo);
    }
    glBindVertexArray(nw_be.verts_vao);
    glBindBuffer(GL_ARRAY_BUFFER, nw_be.verts_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)p->nverts * (GLsizeiptr)sizeof(*p->verts), p->verts, GL_STREAM_DRAW);
    nw_vu_sprite_attribs();
}

static void nw_be_ptls(const NwPacket *p)
{
    if (!p->nptls) {
        return;
    }
    if (!nw_be.ptl_vao) {
        glGenVertexArrays(1, &nw_be.ptl_vao);
        glGenBuffers(1, &nw_be.ptl_vbo);
    }
    glBindVertexArray(nw_be.ptl_vao);
    glBindBuffer(GL_ARRAY_BUFFER, nw_be.ptl_vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)p->nptls * (GLsizeiptr)sizeof(*p->ptls), p->ptls, GL_STREAM_DRAW);
}

static void nw_be_undrawn(const NwVuProg *mpg, bool skin)
{
    static const NwVuProg *seen[2][16];
    for (int i = 0; i < 16 && seen[skin][i] != mpg; i++) {
        if (!seen[skin][i]) {
            seen[skin][i] = mpg;
            nw_log_warn(NW_LOG_GFX, "%s: its %s program is not drawn", mpg ? mpg->name : "no package",
                        skin ? "skin" : "triangle");
            break;
        }
    }
}

/* A PC model's piece the model renderer left to its old mesh: said once for each program and reason, so the log
   lists what the renderer does not draw yet. */
static void nw_be_part_left(const NwVuProg *mpg, const NwVuMaterial *m, bool gem, bool old)
{
    static struct {
        const NwVuProg *mpg;
        const char *why;
    } seen[32];
    const char *why = gem                                             ? "a gem"
                      : !m                                            ? "the ordering table"
                      : m->fx[0] != 0.0f                              ? "an effect material"
                      : m->uv.binding                                 ? "an animated UV binding"
                      : m->tex && m->tex->layers                      ? "a layered texture"
                                                                      : "its program, blend or texture";
    for (size_t i = 0; i < SDL_arraysize(seen); i++) {
        if (seen[i].why == why && seen[i].mpg == mpg) {
            return;
        }
        if (!seen[i].why) {
            seen[i].mpg = mpg;
            seen[i].why = why;
            nw_log_info(NW_LOG_GFX, old ? "modelpc: a part drawn from its old mesh (%s): %s"
                                        : "modelpc: a part not drawn, it has no old mesh (%s): %s",
                        mpg ? mpg->name : "tri", why);
            return;
        }
    }
}

/* vu1init's state; frag maps GS 12.4 (x, y) from XYOFFSET to GL (x, th - 1 - y), pixel centres, n x n pixels each. */
static void nw_be_object(const NwPacket *p, const NwCmd *c, NwVuProgram program, NwVuObject *o)
{
    float screen[16];
    const NwView *v = &p->views[c->view];
    nw_be_screen(v, nw_be.width, nw_be.height, screen);
    nw_vu1init(o, c->local, screen);
    o->frag[0] = 16.0f / (float)nw_be.target->n;
    o->frag[1] = -16.0f / (float)nw_be.target->n;
    o->frag[2] = (float)v->xyoffset[0] - 8.0f;
    o->frag[3] = (float)(nw_be.target->th * 16 + v->xyoffset[1]) - 8.0f;
    if (c->light != NW_LIGHT_NONE && (program == NW_VU_TRIXUV || program == NW_VU_SKINXUV ||
                                      program == NW_VU_TRIGLASS || program == NW_VU_SKNGLASS)) {
        nw_vu1init_uv(o, c->local, &p->lights[c->light]);
    } else if (c->pclight != NW_PCLIGHT_NONE && c->pclight < p->npclights) {
        /* Lit by the PC path but drawn here: its lights, per vertex. */
        NwLights l = { 0 };
        nw_pclit_legacy(&p->pclights[c->pclight], l.dir, l.col, l.ambient);
        nw_vu1init_lights(o, c->local, &l);
    } else if (c->light != NW_LIGHT_NONE) {
        nw_vu1init_lights(o, c->local, &p->lights[c->light]);
    }
}

static bool nw_be_silhouette_proj(const NwCmd *q, float proj[16])
{
    const float *l = q->local;
    float x[3] = { l[0], l[1], l[2] }, z[3] = { l[8], l[9], l[10] };
    float y[3] = { x[1] * z[2] - x[2] * z[1], x[2] * z[0] - x[0] * z[2], x[0] * z[1] - x[1] * z[0] };
    float det = x[0] * (y[1] * z[2] - y[2] * z[1]) - x[1] * (y[0] * z[2] - y[2] * z[0]) +
                x[2] * (y[0] * z[1] - y[1] * z[0]);
    if (det == 0.0f || q->silhouette_scale <= 0.0f) {
        return false;
    }
    float f = q->silhouette_scale;
    float r[3][3] = { { x[0], x[1], x[2] }, { y[0], y[1], y[2] }, { z[0], z[1], z[2] } };
    float inv[3][3];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            int i1 = (i + 1) % 3, i2 = (i + 2) % 3, j1 = (j + 1) % 3, j2 = (j + 2) % 3;
            inv[j][i] = (r[i1][j1] * r[i2][j2] - r[i1][j2] * r[i2][j1]) / det;
        }
    }
    memset(proj, 0, 16 * sizeof(float));
    for (int i = 0; i < 3; i++) {
        proj[i * 4 + 0] = f * inv[i][0];
        proj[i * 4 + 1] = f * inv[i][2];
    }
    proj[12] = -f * (l[12] * inv[0][0] + l[13] * inv[1][0] + l[14] * inv[2][0]);
    proj[13] = -f * (l[12] * inv[0][2] + l[13] * inv[1][2] + l[14] * inv[2][2]);
    proj[15] = 1.0f;
    return true;
}

static int nw_be_silhouette_level(const NwPacket *p, const NwCmd *q)
{
    static const float corner[3][2] = { { -1.0f, 1.0f }, { 1.0f, 1.0f }, { -1.0f, -1.0f } };
    NwVuObject o;
    nw_be_object(p, q, NW_VU_TRICU, &o);
    float px[3][2];
    for (int k = 0; k < 3; k++) {
        float clip[4];
        for (int c = 0; c < 4; c++) {
            clip[c] = corner[k][0] * o.lv[c] + corner[k][1] * o.lv[8 + c] + o.lv[12 + c];
        }
        if (clip[3] <= 1e-6f) {
            return NW_BE_SILHOUETTE_SIZES - 1;
        }
        px[k][0] = clip[0] / clip[3] * 0.5f * (float)(nw_be.width * nw_be.target->n);
        px[k][1] = clip[1] / clip[3] * 0.5f * (float)(nw_be.height * nw_be.target->n);
    }
    float extent = SDL_max(SDL_sqrtf((px[1][0] - px[0][0]) * (px[1][0] - px[0][0]) +
                                     (px[1][1] - px[0][1]) * (px[1][1] - px[0][1])),
                           SDL_sqrtf((px[2][0] - px[0][0]) * (px[2][0] - px[0][0]) +
                                     (px[2][1] - px[0][1]) * (px[2][1] - px[0][1])));
    int level = 0;
    while (level < NW_BE_SILHOUETTE_SIZES - 1 && (float)(64 << level) < extent) {
        level++;
    }
    return level;
}

static void nw_be_silhouette_part(const NwPacket *p, const NwCmd *c, const float proj[16])
{
    float lv[16];
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            lv[i * 4 + j] = c->local[i * 4] * proj[j] + c->local[i * 4 + 1] * proj[4 + j] +
                            c->local[i * 4 + 2] * proj[8 + j] + c->local[i * 4 + 3] * proj[12 + j];
        }
    }
    if (c->op == NW_CMD_SKIN) {
        const NwGpuSkin *s = c->skin;
        if (c->first + c->count > p->njoints || (s->pc && nw_modelpc_silhouette(c, s->pc, s->pc_part, lv)) ||
            !nw_be_old_skin(s)) {
            return;
        }
        nw_vu_silhouette(true, lv, c->first);
        glBindVertexArray(s->vao);
        glDrawElements(GL_TRIANGLES, (GLsizei)(s->skin.ntris * 3), GL_UNSIGNED_INT, NULL);
        return;
    }
    const NwGpuMesh *mesh = c->mesh;
    if ((c->op == NW_CMD_DRAW && mesh->pc && nw_modelpc_silhouette(c, mesh->pc, mesh->pc_part, lv)) ||
        !nw_be_old_mesh(mesh)) {
        return;
    }
    nw_vu_silhouette(false, lv, 0);
    glBindVertexArray(mesh->vao);
    if (c->op == NW_CMD_DRAW_OT) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nw_be.ot_ibo);
        glDrawElements(GL_TRIANGLES, (GLsizei)c->count, GL_UNSIGNED_INT,
                       (const void *)(uintptr_t)(c->first * sizeof(uint32_t)));
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh->ibo);
    } else {
        glDrawElements(GL_TRIANGLES, (GLsizei)(mesh->mesh.ntris * 3), GL_UNSIGNED_INT, NULL);
    }
}

static void nw_be_silhouettes(const NwPacket *p)
{
    nw_be.nsil = 0;
    for (uint32_t i = 0; i < p->ncmds && nw_be.nsil < NW_BE_SILHOUETTES; i++) {
        const NwCmd *q = &p->cmds[i];
        float proj[16];
        if (q->op != NW_CMD_VERTS || !q->silhouette || !nw_be_silhouette_proj(q, proj)) {
            continue;
        }
        if (!nw_be.nsil) {
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_BLEND);
            glDisable(GL_STENCIL_TEST);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_FALSE);
            glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        }
        uint32_t slot = nw_be.nsil;
        int level = nw_be_silhouette_level(p, q), size = 64 << level;
        NwPcTargetDesc d = { .role = "silhouette", .width = size, .height = size, .colour = NW_PCF_RGBA8,
                             .filter = NW_PCFILTER_MIPMAP, .clamp = true, .levels = 6 + level };
        if (!nw_pctarget_ensure(&nw_be.sil[slot][level], &d, false)) {
            continue; /* its card finds no silhouette and is left out */
        }
        nw_be.nsil++;
        nw_be.sil_id[slot] = q->silhouette;
        nw_be.sil_level[slot] = level;
        glBindFramebuffer(GL_FRAMEBUFFER, nw_pctarget_fbo(nw_be.sil[slot][level]));
        glViewport(0, 0, size, size);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        for (uint32_t j = 0; j < p->ncmds; j++) {
            const NwCmd *c = &p->cmds[j];
            if (c->silhouette == q->silhouette &&
                (c->op == NW_CMD_DRAW || c->op == NW_CMD_DRAW_OT || c->op == NW_CMD_SKIN)) {
                nw_be_silhouette_part(p, c, proj);
            }
        }
        glBindTexture(GL_TEXTURE_2D, nw_pctarget_colour(nw_be.sil[slot][level]));
        glGenerateMipmap(GL_TEXTURE_2D);
    }
}

static void nw_be_tris(const NwPacket *p, const NwCmd *c)
{
    NwVuObject o;
    NwVuProgram program = NW_VU_TRICU;
    if (c->mode == NW_VERTS_GS) {
        memset(&o, 0, sizeof(o));
        nw_be_gs(&p->views[c->view], nw_be.width, nw_be.height, o.lv);
        o.lv[12] += 1.0f / (float)nw_be.width;
        o.lv[13] -= 1.0f / (float)nw_be.height;
    } else if (c->mode == NW_VERTS_SPRITE) {
        program = NW_VU_FACEON;
        nw_be_object(p, c, program, &o);
        o.sprite[0] = 1.0f / (8.0f * (float)nw_be.width);
        o.sprite[1] = -1.0f / (8.0f * (float)nw_be.height);
    } else {
        const NwVuProg *mpg = c->mpg;
        program = nw_vu_program(mpg ? mpg->name : NULL);
        nw_be_object(p, c, program, &o);
    }
    NwVuMaterial m = nw_be_material(p, c, false);
    NwVuTexture silhouette;
    if (c->silhouette) {
        uint32_t s = 0;
        while (s < nw_be.nsil && nw_be.sil_id[s] != c->silhouette) {
            s++;
        }
        if (s == nw_be.nsil) {
            return;
        }
        silhouette = (NwVuTexture){
            .index = nw_pctarget_colour(nw_be.sil[s][nw_be.sil_level[s]]), .tcc = true, .surface = true,
            .filtered = true
        };
        m.tex = &silhouette;
    }
    if (c->alpha) {
        m.state.alpha = (uint8_t)c->alpha;
    }
    if (c->zclut && c->zclut <= p->nzcluts) {
        m.zclut = nw_be_zclut(&p->zcluts[c->zclut - 1]);
        if (!m.zclut) {
            return;
        }
    }
    if (c->exact) {
        /* a draw that reads the target has its copy already */
        GLuint copy = nw_pctarget_colour(nw_be.copy);
        m.dst = m.tex && copy && m.tex->index == copy ? m.tex : nw_be_dst();
    }
    NwVuTexture clut;
    if (c->clut && c->clut->gl.clut && m.tex && m.tex->clut) {
        clut = *m.tex;
        clut.clut = c->clut->gl.clut;
        m.tex = &clut;
    }
    NwMtlPass pass[NW_MTL_PASSES];
    glBindVertexArray(nw_be.verts_vao);
    if (nw_be_light(program, &o, &m)) {
        glDrawArrays(GL_TRIANGLES, (GLint)c->first, (GLsizei)c->count);
        return;
    }
    uint32_t n = nw_vu_use(program, &o, &m, pass);
    if (c->stencil == NW_STENCIL_SHADOWED) {
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_LEQUAL, 0x80, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
    } else if (c->stencil) {
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_ALWAYS, 0, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, c->stencil > 0 ? GL_INCR_WRAP : GL_DECR_WRAP);
        nw_vu_pass(program, &m, &pass[0]);
        glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
        glDepthMask(GL_FALSE);
        glDrawArrays(GL_TRIANGLES, (GLint)c->first, (GLsizei)c->count);
        glDisable(GL_STENCIL_TEST);
        return;
    }
    for (uint32_t k = 0; k < n; k++) {
        nw_vu_pass(program, &m, &pass[k]);
        glDrawArrays(GL_TRIANGLES, (GLint)c->first, (GLsizei)c->count);
    }
    glDisable(GL_STENCIL_TEST);
}

/* Retail's NuLgtHSurf[1]: back buffer Z squeezed to the volumes' width, stencil 0x7F as retail's 0x7F sprites. */
static void nw_be_volumes(const NwCmd *c)
{
    NwBeSurf *back = NULL, *s = nw_be.target;
    for (uint32_t i = 0; i < nw_be.nsurf && !back; i++) {
        back = nw_be.surf[i].addr == NW_SURF_BACK ? &nw_be.surf[i] : NULL;
    }
    if (back && back != s && !nw_pctarget_multisampled(s->t)) { /* a scaling copy does not write them */
        int from[4] = { 0, (back->th - nw_be.shown_h) * back->n, nw_be.shown_w * back->n, nw_be.shown_h * back->n };
        int to[4] = { 0, (s->th - nw_be.height) * s->n, c->volumes.width * s->n, nw_be.height * s->n };
        nw_be_resolve(back);
        nw_pctarget_copy(s->t, back->t, from, to, NW_PCT_DEPTH, false);
    }
    glStencilMask(0xFF);
    glClearStencil(0x7F);
    glClear(GL_STENCIL_BUFFER_BIT);
}

/* Corners in GS units before the divide, texel coordinates in 1/16 of the texture's level 0. */
static void nw_be_particles(const NwPacket *p, const NwCmd *c)
{
    _Static_assert(sizeof(NwPtlList) == 132 * 16, "NwPtlList is VU 0x3C-0xBF");
    NwVuObject o;
    nw_be_object(p, c, NW_VU_PTL, &o);
    /* a group port/opening draws in a frame of its own: the sprites as large as its matrix scales its points; retail's
       groups at their own size whatever their matrix (the intro volcano's smoke has a scaled one) */
    float ls = c->ptl_own ? SDL_sqrtf(c->local[0] * c->local[0] + c->local[1] * c->local[1] + c->local[2] * c->local[2])
                          : 1.0f;
    ls = ls > 0.01f ? ls : 1.0f;
    o.sprite[0] = ls / (8.0f * (float)nw_be.width);
    o.sprite[1] = -ls / (8.0f * (float)nw_be.height);
    NwVuMaterial m = nw_be_material(p, c, false);
    const NwGpuTex *tex = c->mtl != NW_MTL_NONE ? p->mtls[c->mtl].tex : NULL;
    if (tex && !nw_vu_texture_rgba((NwVuTexture *)&tex->gl, &tex->tex)) {
        return;
    }
    if (tex && tex->tex.nlevels) {
        o.sprite[2] = 1.0f / (16.0f * (float)tex->tex.levels[0].width);
        o.sprite[3] = 1.0f / (16.0f * (float)tex->tex.levels[0].height);
    }
    NwMtlPass pass[NW_MTL_PASSES];
    glBindVertexArray(nw_be.ptl_vao);
    glBindBuffer(GL_ARRAY_BUFFER, nw_be.ptl_vbo);
    nw_vu_ptl_attribs((size_t)c->first * sizeof(NwPtl));
    /* An effect read from a PTL 22 file: NuWorld's own path (gfx/pcptl.h); the legacy path draws the rest. */
    if (nw_pcptl_draw(p, c, o.lv, o.sprite, &m, (NwGpuTex *)tex)) {
        return;
    }
    NwVuProgram program = nw_vu_particle_program(m.tex, &m.state);
    uint32_t n = nw_vu_use(program, &o, &m, pass);
    nw_vu_ptl(program, (const uint32_t(*)[4])&p->ptllists[c->ptllist]);
    for (uint32_t k = 0; k < n; k++) {
        nw_vu_pass(program, &m, &pass[k]);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)c->count);
    }
}

static void nw_be_unproject(const float inv[16], float x, float y, float z, float w, float out[4])
{
    for (int c = 0; c < 4; c++) {
        out[c] = x * inv[c] + y * inv[4 + c] + z * inv[8 + c] + w * inv[12 + c];
    }
}

static void nw_be_unit(float v[3])
{
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; l > 0.0f && i < 3; i++) {
        v[i] /= l;
    }
}

/* Menus and the HUD draw under the identity camera (DrawPanel's pNuCam). */
static bool nw_be_panel_view(const NwView *v)
{
    for (int i = 0; i < 16; i++) {
        if (SDL_fabsf(v->cam[i] - (i % 5 == 0 ? 1.0f : 0.0f)) > 1e-4f) {
            return false;
        }
    }
    return true;
}

/* The target as the first gem since the last flush found it. */
static GLuint nw_be_gem_backdrop(void)
{
    if (nw_be.copy_of != nw_be.target || nw_be.copy_run != nw_be.runs) {
        nw_be_copy_colour(nw_be.target);
    }
    return nw_pctarget_colour(nw_be.copy);
}

/* False when the view gives no eye: draw it as the PS2. */
static bool nw_be_gem(const NwPacket *p, const NwCmd *c, NwVuProgram program, const NwGemInfo *gem, GLsizei count,
                      const void *first)
{
    NwVuGem g;
    memset(&g, 0, sizeof(g));
    nw_be_screen(&p->views[c->view], nw_be.width, nw_be.height, g.vp);
    float inv[16], e[4], a[4], b[4];
    if (!nw_cloudvol_invert(g.vp, inv)) {
        return false;
    }
    /* The eye maps to w 0 on the axis; right and up from the screen's centre at some depth. */
    nw_be_unproject(inv, 0.0f, 0.0f, 1.0f, 0.0f, e);
    nw_be_unproject(inv, 0.0f, 0.0f, 0.5f, 1.0f, a);
    if (SDL_fabsf(e[3]) < 1e-12f || SDL_fabsf(a[3]) < 1e-12f) {
        return false;
    }
    float centre[3];
    for (int i = 0; i < 3; i++) {
        g.eye[i] = e[i] / e[3];
        centre[i] = a[i] / a[3];
        g.cam[6 + i] = centre[i] - g.eye[i];
    }
    for (int axis = 0; axis < 2; axis++) {
        nw_be_unproject(inv, axis ? 0.0f : 0.5f, axis ? 0.5f : 0.0f, 0.5f, 1.0f, b);
        for (int i = 0; i < 3; i++) {
            g.cam[axis * 3 + i] = b[i] / b[3] - centre[i];
        }
    }
    for (int axis = 0; axis < 3; axis++) {
        nw_be_unit(g.cam + axis * 3);
    }
    memcpy(g.world, c->local, sizeof(g.world));
    memcpy(g.tint, gem->tint, sizeof(g.tint));
    g.kind = gem->kind;
    g.role = gem->role;
    g.panel = nw_be_panel_view(&p->views[c->view]);
    glGetIntegerv(GL_VIEWPORT, g.viewport);

    GLuint backdrop = nw_be_gem_backdrop();
    NwVuObject o;
    nw_be_object(p, c, program, &o);
    /* A PC model's piece: the gem from its part, or from this old mesh of it. */
    bool skin = program == NW_VU_SKNGEM;
    const struct NwGpuModelPC *model = c->op == NW_CMD_DRAW_OT ? NULL : skin ? c->skin->pc : c->mesh->pc;
    if (model) {
        if (nw_modelpc_gem(c, model, skin ? c->skin->pc_part : c->mesh->pc_part, o.lv, &g, backdrop)) {
            return true;
        }
        bool old = skin ? nw_be_old_skin(c->skin) : nw_be_old_mesh(c->mesh);
        nw_be_part_left(c->mpg, NULL, true, old);
        if (!old) {
            return true;
        }
        glBindVertexArray(skin ? c->skin->vao : c->mesh->vao);
    }
    NwVuMaterial m = nw_be_material(p, c, false);
    m.state.abe = false;
    NwMtlPass pass[NW_MTL_PASSES];
    nw_vu_use(program, &o, &m, pass);
    nw_vu_gem(program, &g);
    glDepthFunc(GL_LEQUAL);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glActiveTexture(GL_TEXTURE0 + 8);
    glBindTexture(GL_TEXTURE_2D, backdrop);
    glActiveTexture(GL_TEXTURE0);
    if (program == NW_VU_SKNGEM) {
        const NwGpuSkin *s = c->skin;
        nw_vu_skin(program, c->first, c->weights, s->delta_tex ? c->nweights : 0);
        if (s->delta_tex) {
            glActiveTexture(GL_TEXTURE0 + 5);
            glBindTexture(GL_TEXTURE_BUFFER, s->delta_tex);
            glActiveTexture(GL_TEXTURE0);
        }
    }
    glDrawElements(GL_TRIANGLES, count, GL_UNSIGNED_INT, first);
    return true;
}

static NwGemRole nw_be_gem_of(const NwPacket *p, const NwCmd *c, NwGemInfo *gem)
{
    if (!nw_be.opts.gems || c->mtl == NW_MTL_NONE) {
        return NW_GEM_KEEP;
    }
    *gem = p->mtls[c->mtl].gem;
    return gem->kind == NW_GEM_NONE ? NW_GEM_KEEP : (NwGemRole)gem->role;
}

/* The PS2 sorts the world's gems ahead of what lies behind them, which their stone would then not see. */
static bool nw_be_gem_hold(const NwPacket *p, const NwCmd *c)
{
    if (nw_be.flushing || !nw_be.opts.gems || c->mtl == NW_MTL_NONE || p->mtls[c->mtl].gem.kind == NW_GEM_NONE ||
        nw_be.nheld == SDL_arraysize(nw_be.held) || nw_be_panel_view(&p->views[c->view])) {
        return false;
    }
    nw_be.held[nw_be.nheld++] = (uint32_t)(c - p->cmds);
    return true;
}

static void nw_be_draw(const NwPacket *p, const NwCmd *c);
static void nw_be_skin(const NwPacket *p, const NwCmd *c);

/* Held gems over one scene copy, before c: a target change, clear, shadows' Z or identity camera; NULL: run end. */
static void nw_be_gems_flush(const NwPacket *p, const NwCmd *c)
{
    if (!nw_be.nheld) {
        return;
    }
    if (c) {
        switch (c->op) {
        case NW_CMD_TARGET:
        case NW_CMD_CLEAR:
        case NW_CMD_RECT:
        case NW_CMD_VOLUMES:
        case NW_CMD_DISPLAY:
            break;
        case NW_CMD_WAVES:
            return;
        default:
            if (!nw_be_panel_view(&p->views[c->view])) {
                return;
            }
        }
    }
    nw_be.copy_of = NULL;
    nw_be.flushing = true;
    for (uint32_t i = 0; i < nw_be.nheld; i++) {
        const NwCmd *h = &p->cmds[nw_be.held[i]];
        if (h->op == NW_CMD_SKIN) {
            nw_be_skin(p, h);
        } else {
            nw_be_draw(p, h);
        }
    }
    nw_be.flushing = false;
    nw_be.nheld = 0;
    nw_be.copy_of = NULL;
}

/* An OT batch draws its triangles in the packet's order through the packet's index buffer. */
static void nw_be_sprite_object(const NwPacket *p, const NwCmd *c, NwVuObject *o)
{
    const NwGpuSprites *s = c->sprites;
    const NwView *v = &p->views[c->view];
    float screen[16];
    nw_be_screen(v, nw_be.width, nw_be.height, screen);
    nw_vu1init(o, c->local, screen);
    if (s->sprites.facey) {
        float len = 0.0f;
        for (int r = 0; r < 3; r++) {
            o->sprite[r] = c->local[r * 4] * v->faceon[0] + c->local[r * 4 + 2] * v->faceon[2];
            len += o->sprite[r] * o->sprite[r];
        }
        for (int r = 0; r < 3; r++) {
            o->sprite[r] /= sqrtf(len);
        }
    } else {
        o->sprite[0] = v->faceon[1] / (8.0f * (float)nw_be.width);
        o->sprite[1] = -v->faceon[3] / (8.0f * (float)nw_be.height);
    }
}

typedef struct NwGrassRect {
    float x0, y0, x1, y1;
} NwGrassRect;

typedef struct NwGrassStats {
    uint32_t instances, draws, unbatched;
} NwGrassStats;

/* Bound the clip-space projection of the mesh's box. Positive W over the
   whole box makes the projected corners conservative even after clipping. */
static bool nw_be_grass_rect(const NwGpuMesh *mesh, const float lv[16], NwGrassRect *rect)
{
    *rect = (NwGrassRect){ INFINITY, INFINITY, -INFINITY, -INFINITY };
    for (unsigned i = 0; i < 8; i++) {
        float x = mesh->bounds[(i >> 0) & 1][0];
        float y = mesh->bounds[(i >> 1) & 1][1];
        float z = mesh->bounds[(i >> 2) & 1][2];
        float w = lv[3] * x + lv[7] * y + lv[11] * z + lv[15];
        if (!(w > 0.0001f)) {
            return false;
        }
        float px = (lv[0] * x + lv[4] * y + lv[8] * z + lv[12]) / w;
        float py = (lv[1] * x + lv[5] * y + lv[9] * z + lv[13]) / w;
        if (!isfinite(px) || !isfinite(py)) {
            return false;
        }
        rect->x0 = SDL_min(rect->x0, px);
        rect->x1 = SDL_max(rect->x1, px);
        rect->y0 = SDL_min(rect->y0, py);
        rect->y1 = SDL_max(rect->y1, py);
    }
    return true;
}

/* Two alpha-test passes can change order only when the instances cover disjoint pixels. */
static bool nw_be_grass_disjoint(const NwGrassRect *r, const NwGrassRect *earlier, uint32_t count)
{
    const float xmargin = 4.0f / (float)nw_be.width, ymargin = 4.0f / (float)nw_be.height;
    for (uint32_t i = 0; i < count; i++) {
        const NwGrassRect *a = &earlier[i];
        if (r->x0 <= a->x1 + xmargin && a->x0 <= r->x1 + xmargin &&
            r->y0 <= a->y1 + ymargin && a->y0 <= r->y1 + ymargin) {
            return false;
        }
    }
    return true;
}

/* Batch consecutive vegetation draws with identical state and retain their instance order. */
static uint32_t nw_be_grass(const NwPacket *p, uint32_t index, NwGrassStats *stats)
{
    const NwCmd *c = &p->cmds[index];
    const bool sprite = c->op == NW_CMD_SPRITES;
    if (!nw_be.grass_instancing || !c->grass || c->mtl == NW_MTL_NONE ||
        c->heroes_black || nw_be_panel_view(&p->views[c->view])) {
        return 0;
    }
    if (sprite ? !c->sprites || !c->sprites->vao :
        !c->mesh || !c->mesh->vao || c->mesh->heroes_picture || c->mesh->cloud.kind) {
        return 0;
    }
    const NwMtlSnap *snap = &p->mtls[c->mtl];
    if (snap->gem.kind != NW_GEM_NONE || snap->fx[0] != 0.0f || snap->uv.binding || snap->surf.addr) {
        return 0;
    }
    const NwVuProg *mpg = c->mpg;
    NwVuProgram program = sprite ? (c->sprites->sprites.facey ? NW_VU_FACEY : NW_VU_FACEON) :
                          nw_vu_program(mpg ? mpg->name : NULL);
    if (!sprite && program != NW_VU_TRIC && program != NW_VU_TRICU &&
        program != NW_VU_TRICA && program != NW_VU_TRICDV) {
        return 0;
    }
    const bool sorted = c->op == NW_CMD_DRAW_OT;
    if (sorted && (c->first > p->nidx || c->count > p->nidx - c->first)) {
        return 0;
    }
    uint32_t count = 1;
    while (count < NW_VU_GRASS_BATCH && count < p->ncmds - index) {
        const NwCmd *next = c + count;
        if (next->op != c->op || !next->grass || (sprite ? next->sprites != c->sprites : next->mesh != c->mesh) ||
            next->mpg != mpg ||
            next->mtl != c->mtl || next->light != c->light || next->view != c->view ||
            next->heroes_black ||
            (sorted && (next->count != c->count || next->first > p->nidx || next->count > p->nidx - next->first ||
                        memcmp(p->idx + c->first, p->idx + next->first, c->count * sizeof(*p->idx))))) {
            break;
        }
        count++;
    }
    if (count < 2) {
        return 0;
    }
    NwVuMaterial m = nw_be_material(p, c, !sprite && c->mesh->mesh.uvrow);
    NwVuObject objects[NW_VU_GRASS_BATCH];
    NwMtlPass pass[NW_MTL_PASSES];
    const bool multipass = nw_mtl_passes(&m.state, pass) > 1;
    if (sprite && multipass) {
        return 0;
    }
    NwGrassRect rects[NW_VU_GRASS_BATCH];
    for (uint32_t j = 0; j < count; j++) {
        if (sprite) {
            nw_be_sprite_object(p, c + j, &objects[j]);
        } else {
            nw_be_object(p, c + j, program, &objects[j]);
            if (multipass && (!nw_be_grass_rect(c->mesh, objects[j].lv, &rects[j]) ||
                              !nw_be_grass_disjoint(&rects[j], rects, j))) {
                count = j;
                break;
            }
        }
    }
    uint32_t passes = count > 1 ? nw_vu_grass(program, objects, &m, count, pass) : 0;
    if (!passes) {
        return 0;
    }
    glBindVertexArray(sprite ? c->sprites->vao : c->mesh->vao);
    if (sorted) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nw_be.ot_ibo);
    }
    GLsizei elements = sprite ? (GLsizei)(c->sprites->sprites.count * 6) :
                       sorted ? (GLsizei)c->count : (GLsizei)(c->mesh->mesh.ntris * 3);
    const void *offset = sorted ? (const void *)(uintptr_t)(c->first * sizeof(*p->idx)) : NULL;
    for (uint32_t k = 0; k < passes; k++) {
        nw_vu_pass(program, &m, &pass[k]);
        glDrawElementsInstanced(GL_TRIANGLES, elements, GL_UNSIGNED_INT, offset, (GLsizei)count);
    }
    if (sorted) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, c->mesh->ibo);
    }
    stats->instances += count;
    stats->draws += passes;
    stats->unbatched += count * passes;
    return count;
}

static void nw_be_draw(const NwPacket *p, const NwCmd *c)
{
    const NwGpuMesh *mesh = c->mesh;
    const NwVuProg *mpg = c->mpg;
    NwVuProgram program = nw_vu_program(mpg ? mpg->name : NULL);
    if (!mesh || (!mesh->vao && !mesh->pc)) {
        return;
    }
    if (program == NW_VU_PROGRAMS) {
        nw_be_undrawn(mpg, false);
        return;
    }
    if (c->heroes_black && !nw_be.opts.silhouettes) {
        return; /* out of sight, as on the PS2 */
    }
    NwGemInfo gem;
    NwGemRole role = nw_be_gem_of(p, c, &gem);
    if (role == NW_GEM_HIDE || nw_be_gem_hold(p, c)) {
        return;
    }
    if (role != NW_GEM_KEEP) {
        bool ot = c->op == NW_CMD_DRAW_OT;
        glBindVertexArray(mesh->vao);
        if (ot) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nw_be.ot_ibo);
        }
        bool drawn = nw_be_gem(p, c, NW_VU_GEM, &gem, ot ? (GLsizei)c->count : (GLsizei)(mesh->mesh.ntris * 3),
                               ot ? (const void *)(uintptr_t)(c->first * sizeof(uint32_t)) : NULL);
        if (ot) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh->ibo);
        }
        if (drawn) {
            return;
        }
    }
    NwVuObject o;
    nw_be_object(p, c, program, &o);
    if (mesh->heroes_picture && nw_be.opts.silhouettes) {
        return; /* their models stand there */
    }
    const NwGpuCloud *cloud = c->op == NW_CMD_DRAW && nw_be.opts.clouds ? &mesh->cloud : NULL;
    if (cloud && cloud->kind == NW_CLOUD_PUFF &&
        nw_cloudvol_draw(cloud, c->local, o.lv, nw_be.seconds, nw_be.storm_on ? nw_be.sky.storm : 0.0f)) {
        return;
    }
    if (cloud && cloud->kind == NW_CLOUD_SUN && nw_cloudvol_ready()) {
        return; /* the sky draws the sun */
    }
    NwVuMaterial m = nw_be_material(p, c, mesh->mesh.uvrow);
    bool ot = c->op == NW_CMD_DRAW_OT;
    GLsizei count = ot ? (GLsizei)c->count : (GLsizei)(mesh->mesh.ntris * 3);
    const void *first = ot ? (const void *)(uintptr_t)(c->first * sizeof(uint32_t)) : NULL;
    glBindVertexArray(mesh->vao);
    if (ot) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nw_be.ot_ibo);
    }
    /* A PC model's piece: its part through the PC models' renderer, or this old mesh of it for what that leaves. */
    bool part = !ot && mesh->pc && nw_modelpc_draw(p, c, mesh->pc, mesh->pc_part, program, &o, &m);
    if (part && !nw_be.lighting && nw_be.target && nw_be.target->addr == NW_SURF_BACK) {
        nw_pcshadow_receive(p, c, program, o.lv, &m, -1, NULL); /* a piece the game lit itself is of the level */
    }
    if (mesh->pc && !part) {
        bool old = nw_be_old_mesh(mesh);
        nw_be_part_left(mpg, ot ? NULL : &m, false, old);
        if (!old) {
            return;
        }
        glBindVertexArray(mesh->vao);
        if (ot) {
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nw_be.ot_ibo);
        }
    }
    if (!part && !nw_pclit_draw(p, c, program, o.lv, &m, count, first)) {
        nw_be_passes(program, &o, &m, count, first, c->heroes_black);
        if (!nw_be.lighting && nw_be.target && nw_be.target->addr == NW_SURF_BACK) {
            nw_pcshadow_receive(p, c, program, o.lv, &m, count, first); /* moving objects' shadows on the level */
        }
    }
    if (ot) {
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh->ibo);
    }
    if (cloud && cloud->kind == NW_CLOUD_SKY) {
        NwCloudSky sky = nw_be.sky;
        sky.storm = nw_be.storm_on ? sky.storm : cloud->weather;
        nw_cloudvol_sky(mesh, c->local, o.lv, nw_be.seconds, &sky);
    }
}

/* A PC scene's mesh: the backend's object and material for it, as for a legacy draw, then the PC scene's
   renderer (gfx/scenepc.h). */
static void nw_be_scenepc(const NwPacket *p, const NwCmd *c)
{
    if (c->portal_hidden) return;
    const NwVuProg *mpg = c->mpg;
    NwVuProgram program = nw_vu_program(mpg ? mpg->name : NULL);
    NwVuObject o;
    nw_be_object(p, c, program == NW_VU_PROGRAMS ? NW_VU_TRIC : program, &o);
    int sprite = nw_scenepc_sprite_mode(c);
    if (sprite) {
        /* As nw_be_sprite_object: the face-on sizes to clip space, or the camera's right for face-Y. */
        const NwView *v = &p->views[c->view];
        memset(o.sprite, 0, sizeof(o.sprite));
        if (sprite == 2) {
            float len = 0.0f;
            for (int r = 0; r < 3; r++) {
                o.sprite[r] = c->local[r * 4] * v->faceon[0] + c->local[r * 4 + 2] * v->faceon[2];
                len += o.sprite[r] * o.sprite[r];
            }
            for (int r = 0; len > 0.0f && r < 3; r++) {
                o.sprite[r] /= sqrtf(len);
            }
        } else {
            o.sprite[0] = v->faceon[1] / (8.0f * (float)nw_be.width);
            o.sprite[1] = -v->faceon[3] / (8.0f * (float)nw_be.height);
        }
    }
    NwVuMaterial m = nw_be_material(p, c, nw_scenepc_uvrow(c));
    nw_scenepc_draw(p, c, &o, &m, nw_be.target && nw_be.target->addr == NW_SURF_BACK);
}

/* The sky's sun this frame: the sun card's draw, if the packet has one, which the sky draws in its place. */
static void nw_be_sky_sun(const NwPacket *p)
{
    nw_be.sky.sun_on = false;
    for (uint32_t i = 0; nw_be.opts.clouds && i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        const NwGpuCloud *card = c->op == NW_CMD_DRAW && c->mesh ? &c->mesh->cloud : NULL;
        if (!card || card->kind != NW_CLOUD_SUN) {
            continue;
        }
        float centre[3], half = 0.0f;
        for (int k = 0; k < 3; k++) {
            centre[k] = (card->min[k] + card->max[k]) * 0.5f;
        }
        for (int k = 0; k < 3; k++) {
            nw_be.sky.sun_at[k] =
                centre[0] * c->local[k] + centre[1] * c->local[4 + k] + centre[2] * c->local[8 + k] + c->local[12 + k];
        }
        for (int r = 0; r < 2; r++) {
            const float *row = &c->local[r * 4];
            float len = sqrtf(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
            half = SDL_max(half, (card->max[r] - card->min[r]) * 0.5f * len);
        }
        nw_be.sky.sun_radius = half;
        nw_be.sky.sun_on = true;
    }
}

static void nw_be_skin(const NwPacket *p, const NwCmd *c)
{
    const NwGpuSkin *s = c->skin;
    const NwVuProg *mpg = c->mpg;
    NwVuProgram program = nw_vu_skin_program(mpg ? mpg->name : NULL);
    if (!s || (!s->vao && !s->pc) || c->first + c->count > p->njoints || c->weights + c->nweights > p->nweights) {
        return;
    }
    if (program == NW_VU_PROGRAMS) {
        nw_be_undrawn(mpg, true);
        return;
    }
    if (c->heroes_black && !nw_be.opts.silhouettes) {
        return; /* out of sight, as on the PS2 */
    }
    NwGemInfo gem;
    NwGemRole role = nw_be_gem_of(p, c, &gem);
    if (role == NW_GEM_HIDE || nw_be_gem_hold(p, c)) {
        return;
    }
    if (role != NW_GEM_KEEP) {
        glBindVertexArray(s->vao);
        if (nw_be_gem(p, c, NW_VU_SKNGEM, &gem, (GLsizei)(s->skin.ntris * 3), NULL)) {
            return;
        }
    }
    NwVuObject o;
    nw_be_object(p, c, program, &o);
    NwVuMaterial m = nw_be_material(p, c, false);
    NwMtlPass pass[NW_MTL_PASSES];
    if (s->aura.on &&
        nw_ukaaura_draw(&s->aura, &p->joints[c->first], c->count, o.lv, m.diffuse[3] / 128.0f, nw_be.seconds)) {
        return; /* Uka Uka's halo, drawn as his aura */
    }
    if (s->pc && nw_modelpc_draw(p, c, s->pc, s->pc_part, program, &o, &m)) {
        return; /* a PC model's piece, drawn from its part */
    }
    if (s->pc) {
        bool old = nw_be_old_skin(s);
        nw_be_part_left(mpg, &m, false, old);
        if (!old) {
            return;
        }
    }
    glBindVertexArray(s->vao);
    if (nw_pclit_draw(p, c, program, o.lv, &m, (GLsizei)(s->skin.ntris * 3), NULL)) {
        return;
    }
    bool light = nw_be_light(program, &o, &m);
    uint32_t n = light ? 1 : nw_vu_use(program, &o, &m, pass);
    if (c->heroes_black) {
        nw_vu_black(program, m.state.abe); /* against the light */
    }
    nw_vu_skin(program, c->first, c->weights, s->delta_tex ? c->nweights : 0);
    if (s->delta_tex) {
        glActiveTexture(GL_TEXTURE0 + 5);
        glBindTexture(GL_TEXTURE_BUFFER, s->delta_tex);
        glActiveTexture(GL_TEXTURE0);
    }
    for (uint32_t k = 0; k < n; k++) {
        if (!light) {
            nw_vu_pass(program, &m, &pass[k]);
        }
        glDrawElements(GL_TRIANGLES, (GLsizei)(s->skin.ntris * 3), GL_UNSIGNED_INT, NULL);
    }
}

static void nw_be_weights(const NwPacket *p)
{
    if (!p->nweights) {
        return;
    }
    if (!nw_be.weights) {
        glGenBuffers(1, &nw_be.weights);
        glGenTextures(1, &nw_be.weights_tex);
    }
    glBindBuffer(GL_TEXTURE_BUFFER, nw_be.weights);
    glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)p->nweights * (GLsizeiptr)sizeof(*p->weights), p->weights,
                 GL_STREAM_DRAW);
    glActiveTexture(GL_TEXTURE0 + 4);
    glBindTexture(GL_TEXTURE_BUFFER, nw_be.weights_tex);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_R32F, nw_be.weights);
    glActiveTexture(GL_TEXTURE0);
}

/* RGBA32F texels, four rows a matrix. */
static void nw_be_pool(const NwPacket *p)
{
    nw_be_weights(p);
    if (!p->njoints) {
        return;
    }
    if (!nw_be.pool) {
        glGenBuffers(1, &nw_be.pool);
        glGenTextures(1, &nw_be.pool_tex);
    }
    glBindBuffer(GL_TEXTURE_BUFFER, nw_be.pool);
    glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)p->njoints * (GLsizeiptr)sizeof(*p->joints), p->joints,
                 GL_STREAM_DRAW);
    glActiveTexture(GL_TEXTURE0 + 3);
    glBindTexture(GL_TEXTURE_BUFFER, nw_be.pool_tex);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, nw_be.pool);
    glActiveTexture(GL_TEXTURE0);
}

/* faceon: corner sizes in GS units scaled by VU 0x16; facey: along VF15, the camera's right in local space. */
static void nw_be_sprites(const NwPacket *p, const NwCmd *c)
{
    const NwGpuSprites *s = c->sprites;
    if (!s || !s->vao) {
        return;
    }
    NwVuObject o;
    nw_be_sprite_object(p, c, &o);
    NwVuMaterial m = nw_be_material(p, c, false);
    glBindVertexArray(s->vao);
    nw_be_passes(s->sprites.facey ? NW_VU_FACEY : NW_VU_FACEON, &o, &m, (GLsizei)(s->sprites.count * 6), NULL,
                 false);
}

/* The frame before (scene_history, the front buffer's address): kept only for a packet that reads it, a material on
   it or a target. Nothing in the game does, so no frame pays its copy. A run that wants it and finds the run before
   left none takes the back buffer as it stands, the frame shown: display colour, whatever was laid over it; from
   then on each run keeps its own, radiance before the tone pass or the finished frame without one. */
static void nw_be_history_begin(const NwPacket *p, NwBeSurf *back)
{
    nw_be.history = false;
    for (uint32_t i = 0; i < p->nmtls && !nw_be.history; i++) {
        nw_be.history = p->mtls[i].surf.addr == NW_SURF_FRONT;
    }
    for (uint32_t i = 0; i < p->ncmds && !nw_be.history; i++) {
        nw_be.history = p->cmds[i].op == NW_CMD_TARGET && p->cmds[i].target.surf.addr == NW_SURF_FRONT;
    }
    if (!nw_be.history || (nw_be.history_run && nw_be.history_run + 1 == nw_be.runs)) {
        return;
    }
    NwBeSurf *front = nw_be_surf(NW_SURF_FRONT, back->tw, back->th);
    if (front) {
        nw_pctarget_copy(front->t, back->t, NULL, NULL, NW_PCT_COLOUR, false);
        nw_be_set_linear(front, false);
    }
}

/* The run's own frame into the history, if its packet read one: the next run's. */
static void nw_be_history_keep(NwBeSurf *back, bool linear)
{
    NwBeSurf *front = nw_be.history ? nw_be_surf(NW_SURF_FRONT, back->tw, back->th) : NULL;
    if (front) {
        nw_pctarget_copy(front->t, back->t, NULL, NULL, NW_PCT_COLOUR, false);
        nw_be_set_linear(front, linear);
        nw_be.history_run = nw_be.runs;
    }
}

/* Runs once into GS memory, which keeps what it drew. */
/* The earth's glow and clouds (NW_CMD_CLOUDS) come with the particles, after every solid thing. The title's water is
   see-through while it forms, and is drawn before them: the ones that are to come into the same target, UINT32_MAX for
   none, are drawn just before it instead, so they show through it and its depth does not cut them out. */
static uint32_t nw_be_clouds_under(const NwPacket *p, uint32_t i)
{
    const NwCmd *c = &p->cmds[i];
    if ((c->op != NW_CMD_SKIN && c->op != NW_CMD_DRAW) || c->mtl == NW_MTL_NONE ||
        p->mtls[c->mtl].fx[0] != (float)NW_MTL_FX_VORTEX) {
        return UINT32_MAX;
    }
    for (uint32_t k = i + 1; k < p->ncmds && p->cmds[k].op != NW_CMD_TARGET; k++) {
        if (p->cmds[k].op == NW_CMD_CLOUDS) {
            return k;
        }
        if (p->cmds[k].op == NW_CMD_CLEAR && (p->cmds[k].clear.mask & 1)) {
            break; /* a logo drawn before the frame is cleared (its cut changing shot): they would go with it */
        }
    }
    return UINT32_MAX;
}

static void nw_be_glow_flush(const NwPacket *p, const NwCmd *c);
static void nw_be_glow_keep(const NwPacket *p, uint32_t i);

static void nw_be_run(const NwPacket *p, NwBeSurf *back)
{
    nw_be.runs++;
    nw_be.zcopy_fresh = false;
    nw_be.masked = NULL;
    nw_be_history_begin(p, back);
    nw_be_fog_plan(p);
    if (nw_be.runs == 1) {
        const char *report = SDL_getenv("NUWORLD_TARGET_STATS");
        nw_be.fx_trace = report && *report && *report != '0';
    }
    nw_be_set_linear(back, nw_be.hdr);
    if (nw_be.samples <= 1) {
        nw_pctarget_trim(back->t);
    }
    nw_pctarget_use(back->t, nw_be.samples > 1 ? nw_be.samples : 0, (NwPcTarget){ 0 });
    nw_be_bind(back, nw_be.shown_w, nw_be.shown_h);
    nw_be.alpha = true;
    nw_vu_alpha_writes(true);
    nw_pclit_alpha_writes(true);
    nw_scenepc_alpha_writes(true);
    nw_scenepc_run_begin(nw_be.seconds);
    nw_pcptl_run_begin();
    glEnable(GL_DEPTH_TEST);
    glPolygonMode(GL_FRONT_AND_BACK, nw_be.wireframe ? GL_LINE : GL_FILL);
    nw_crash_phase("upload the frame's rects, verts, particles and palettes", 0, 0);
    nw_be_rects(p);
    nw_be_verts(p);
    nw_be_ptls(p);
    nw_be_pool(p);
    nw_be_sky_sun(p);
    if (p->nidx) {
        if (!nw_be.ot_ibo) {
            glGenBuffers(1, &nw_be.ot_ibo);
        }
        glBindVertexArray(0);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, nw_be.ot_ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)p->nidx * (GLsizeiptr)sizeof(uint32_t), p->idx,
                     GL_STREAM_DRAW);
    }
    if (nw_pcshadow_frame(p, nw_be.ot_ibo)) { /* the sun's shadow maps (PC path) */
        nw_be_bind(back, nw_be.shown_w, nw_be.shown_h);
        glEnable(GL_DEPTH_TEST);
    }
    nw_pcworld_frame(p); /* the level's lights in the world, after the spots' maps it points to */
    if (nw_pcvolume_frame(p)) { /* the scene's indirect light, when it lights; weighed again when the sky changed */
        nw_be_bind(back, nw_be.shown_w, nw_be.shown_h);
        glEnable(GL_DEPTH_TEST);
        glPolygonMode(GL_FRONT_AND_BACK, nw_be.wireframe ? GL_LINE : GL_FILL);
    }
    nw_be_silhouettes(p);
    if (nw_be.nsil) {
        nw_be_bind(back, nw_be.shown_w, nw_be.shown_h);
        glEnable(GL_DEPTH_TEST);
        glPolygonMode(GL_FRONT_AND_BACK, nw_be.wireframe ? GL_LINE : GL_FILL);
    }
    uint32_t rects = 0, sky_view = UINT32_MAX, clouds = UINT32_MAX; /* the clouds drawn ahead of their place */
    const NwBeSurf *sky_target = NULL;
    NwGrassStats grass = {0};
    nw_be.nheld = 0;
    nw_be.nowhere = false;
    nw_be.nlit = 0;
    nw_be.glow = false;
    for (uint32_t i = 0; i < p->nmtls && !nw_be.glow; i++) {
        nw_be.glow = nw_be_shines(p->mtls[i].fx);
    }
    for (uint32_t i = 0; i < p->ncmds; i++) {
        const NwCmd *c = &p->cmds[i];
        nw_crash_phase(c->op <= NW_CMD_WAVES ? nw_be_cmd_names[c->op] : "command", i, p->ncmds);
        nw_be_gems_flush(p, c);
        nw_be_glow_flush(p, c);
        if (c->display && nw_be_linear(back)) {
            nw_be_gems_flush(p, NULL);
            nw_be_tone(p, back);
        }
        if (nw_be.nowhere && c->op != NW_CMD_TARGET && c->op != NW_CMD_DISPLAY) {
            rects += c->op == NW_CMD_RECT;
            continue; /* never into the target that was bound before it */
        }
        if (c->op != NW_CMD_TARGET && c->op != NW_CMD_DISPLAY && (c->op < NW_CMD_PCFOG || c->op > NW_CMD_PCSPOT)) {
            nw_be.zcopy_fresh = false; /* a draw: the depth the screen effects share a copy of may have moved */
        }
        if (clouds == UINT32_MAX && nw_clouds_frame.on && (clouds = nw_be_clouds_under(p, i)) != UINT32_MAX) {
            nw_clouds_draw(p, &p->cmds[clouds]);
        }
        nw_be_glow_keep(p, i);
        switch (c->op) {
        case NW_CMD_DRAW:
        case NW_CMD_DRAW_OT:
        case NW_CMD_SPRITES: {
            uint32_t count = nw_be_grass(p, i, &grass);
            if (count) {
                i += count - 1;
            } else if (c->op == NW_CMD_SPRITES) {
                nw_be_sprites(p, c);
            } else {
                nw_be_draw(p, c);
            }
            break;
        }
        case NW_CMD_DISPLAY:
            break;
        case NW_CMD_CLEAR:
            nw_be_clear(p, c);
            break;
        case NW_CMD_RECT:
            nw_be_rect(p, c, rects++);
            break;
        case NW_CMD_TARGET:
            nw_be_target(c);
            nw_be_fog_follow();
            break;
        case NW_CMD_SKIN:
            nw_be_skin(p, c);
            break;
        case NW_CMD_VERTS:
            nw_be_tris(p, c);
            break;
        case NW_CMD_PARTICLES:
            nw_be_particles(p, c);
            break;
        case NW_CMD_VOLUMES:
            nw_be_volumes(c);
            break;
        case NW_CMD_CLOUDS:
            if (i != clouds) {
                nw_clouds_draw(p, c);
            }
            break;
        case NW_CMD_WAVES:
            if (c->first < p->nwaves) {
                nw_vu_waves(p->waves[c->first].wave);
                nw_scenepc_waves(p->waves[c->first].wave);
            }
            break;
        case NW_CMD_SCENEPC:
            nw_be_scenepc(p, c);
            break;
        case NW_CMD_PCSKY:
            /* Each sky node of the scene asks: the first of a view on a target draws. */
            if (p->pcsky.on && (sky_view != c->view || sky_target != nw_be.target)) {
                float lv[16];
                sky_view = c->view;
                sky_target = nw_be.target;
                nw_be_screen(&p->views[c->view], nw_be.width, nw_be.height, lv);
                nw_pcsky_draw(&p->pcsky, lv);
            }
            break;
        case NW_CMD_PCFOG:
            if (i == nw_be.fog_end) {
                /* Staged: it was drawn where the scene's blended draws began, and they took it one by one. */
                nw_be.fog_live = false;
                nw_be_fog_follow();
            } else if (p->pcfog.on && (c->count ? i == nw_be.fog_at : true)) {
                float lv[16];
                GLuint depth = nw_be_fx_depth();
                nw_be_screen(&p->views[c->view], nw_be.width, nw_be.height, lv);
                if (depth) {
                    nw_pcsky_fog(&p->pcfog, lv, depth);
                    if (nw_be.fx_trace && !nw_be.fx_passes[0]) {
                        const NwPcFog *g = &p->pcfog;
                        nw_log_info(NW_LOG_GL, "fog: model %d, linear colour %.3f %.3f %.3f, opacity %.3f, from %.2f "
                                               "to %.2f%s%s", g->model, g->colour[0], g->colour[1], g->colour[2],
                                    g->opacity, g->near, g->far, g->clear ? ", cleared" : "",
                                    c->count ? ", under the blended draws" : "");
                    }
                    nw_be.fx_passes[0]++;
                }
                if (c->count) {
                    const NwBeSurf *t = nw_be.target;
                    const int view[4] = { 0, (t->th - nw_be.height) * t->n, nw_be.width * t->n,
                                          nw_be.height * t->n };
                    /* Without the depth's copy nothing was drawn: the fog's own command draws it after all. */
                    nw_be.fog_live = depth && nw_pcsky_fog_state(&p->pcfog, lv, view, &nw_be.fog);
                    nw_be.fog_target = nw_be.target;
                    if (!nw_be.fog_live) {
                        nw_be.fog_end = UINT32_MAX;
                    } else {
                        nw_be.fog_staged++;
                    }
                    nw_be_fog_follow();
                }
            }
            break;
        case NW_CMD_PCBLUR: {
            NwPcFxFrame f;
            nw_be_fx_frame(&f, NULL, true);
            nw_pcfx_blur(&f, &p->pcblur);
            if (nw_be.fx_trace && !nw_be.fx_passes[1] && p->pcblur.on) {
                const NwPcBlur *b = &p->pcblur;
                nw_log_info(NW_LOG_GL, "blur: tint %.3f %.3f %.3f, weight %.3f, fog from %.2f to %.2f%s", b->tint[0],
                            b->tint[1], b->tint[2], b->weight, b->ramp.near, b->ramp.far,
                            b->ramp.clear ? ", cleared" : "");
            }
            nw_be.fx_passes[1]++;
            break;
        }
        case NW_CMD_PCHAZE: {
            NwPcFxFrame f;
            nw_be_fx_frame(&f, NULL, true);
            nw_pcfx_haze(&f, &p->pchaze);
            if (nw_be.fx_trace && !nw_be.fx_passes[2] && p->pchaze.on) {
                const NwPcHaze *h = &p->pchaze;
                nw_log_info(NW_LOG_GL, "haze: tint %.3f %.3f %.3f, opacity %.3f %s, from depth %.2f",
                            h->tint[0], h->tint[1], h->tint[2], h->opacity, h->by_fog ? "by the fog" : "whole",
                            h->from);
            }
            nw_be.fx_passes[2]++;
            break;
        }
        case NW_CMD_PCCANDLES:
            if (!c->count) {
                nw_be_fx_mask_open();
            } else {
                GLuint mask = nw_be_fx_mask_close();
                NwPcFxFrame f;
                nw_be_fx_frame(&f, p->pccandles.rect, false);
                nw_pcfx_candles(&f, &p->pccandles, mask);
                nw_be.fx_passes[3]++;
            }
            break;
        case NW_CMD_PCSPOT:
            if (c->count < p->npcspots) {
                const NwPcSpot *spot = &p->pcspots[c->count];
                const float reach[4] = { spot->centre[0] - spot->radius[0], spot->centre[1] - spot->radius[1],
                                         spot->centre[0] + spot->radius[0], spot->centre[1] + spot->radius[1] };
                NwPcFxFrame f;
                nw_be_fx_frame(&f, spot->mode == NW_PCSPOT_DARK ? NULL : reach, true);
                nw_pcfx_spot(&f, spot);
                if (nw_be.fx_trace && nw_be.fx_passes[4] < 4) {
                    nw_log_info(NW_LOG_GL, "glow: mode %d at %.1f %.1f, radii %.1f %.1f, far %.2f, depth %.2f, front "
                                           "%.2f, colour %.3f %.3f %.3f, strength %.3f, base %.3f, inner %.3f, rim %.3f",
                                spot->mode, spot->centre[0], spot->centre[1], spot->radius[0], spot->radius[1],
                                spot->far, spot->depth, spot->front, spot->colour[0], spot->colour[1], spot->colour[2],
                                spot->strength, spot->base, spot->inner, spot->rim);
                }
                nw_be.fx_passes[4]++;
            }
            break;
        }
    }
    if (nw_be.grass_trace && grass.draws) {
        nw_log_info(NW_LOG_GL, "grass instancing: %u instances, GPU draws %u -> %u", grass.instances,
                    grass.unbatched, grass.draws);
    }
    nw_be_gems_flush(p, NULL);
    nw_be_glow_flush(p, NULL);
    nw_be.fog_live = false;
    nw_gl_fog(NULL);
    if (nw_be_linear(back)) nw_be_tone(p, back);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    nw_be_resolve(back);
    if (!nw_be.hdr) {
        nw_be_history_keep(back, false);
    }
    nw_be.drawn = p->seq;
}

/* Ps2TxValToPowerOfTwo: the exponent of the power of two at or above n. */
static int nw_be_log2(int n)
{
    int shift = 0;
    while ((1 << shift) < n) {
        shift++;
    }
    return shift;
}

void nw_backend_set_options(const NwRenderOptions *o)
{
    nw_be.opts = *o;
    nw_vu_filter(o->filter);
    nw_pclit_filter((int)o->filter);
}

int nw_backend_scale(void)
{
    return nw_be.scale;
}

int nw_backend_msaa(void)
{
    return nw_be.samples;
}

static int nw_be_samples(void)
{
    int n = 1;
    while (n * 2 <= nw_be.opts.msaa && n * 2 <= nw_be.max_samples) {
        n *= 2;
    }
    return n > 1 ? n : 0;
}

/* Auto (scale 0) is the least that covers h window rows with bh GS rows. */
static int nw_be_scale(int h, int bh, int tw, int th)
{
    int n = nw_be.opts.scale ? nw_be.opts.scale : (h + bh - 1) / bh;
    n = SDL_clamp(n, 1, NW_BACKEND_SCALE_MAX);
    while (n > 1 && (tw * n > nw_be.max_tex || th * n > nw_be.max_tex)) {
        n--;
    }
    return n;
}

/* Shrinking more than 2x reads a mip level at least the window's size, as glGenerateMipmap averages.*/
static void nw_be_present(NwBeSurf *back, int bw, int bh, int x, int y, int w, int h)
{
    int n = back->n, level = 0;
    nw_be_resolve(back);
    while (level < 12 && (bw * n) >> (level + 1) >= w && (bh * n) >> (level + 1) >= h) {
        level++;
    }
    glActiveTexture(GL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, nw_pctarget_colour(back->t));
    if (level) {
        glGenerateMipmap(GL_TEXTURE_2D);
    }
    glActiveTexture(GL_TEXTURE0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(x, y, w, h);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    nw_gl_colour_use(nw_be.present_prog);
    glUniform4f(nw_be.present_rect, 0.0f, (float)(((back->th - bh) * n) >> level), (float)((bw * n) >> level),
                (float)((back->th * n) >> level));
    glUniform1i(nw_be.present_level, level);
    glUniform4f(nw_be.present_tone, 0, 0, 0, 0);
    glUniform1i(nw_be.present_mask,0);
    glBindVertexArray(nw_be.present_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

/* Resolve radiance once, then compose the interface in display space. The full texture (including
   legacy grab padding) is converted, and alpha/depth/stencil retain their original meaning. */
static void nw_be_tone(const NwPacket *p, NwBeSurf *back)
{
    NwBeSurf *target = nw_be.target;
    int width = nw_be.width, height = nw_be.height;
    GLint depth, scissor, stencil, mask;
    glGetIntegerv(GL_DEPTH_TEST, &depth);
    glGetIntegerv(GL_SCISSOR_TEST, &scissor);
    glGetIntegerv(GL_STENCIL_TEST, &stencil);
    glGetIntegerv(GL_DEPTH_WRITEMASK, &mask);
    nw_be_resolve(back);
    /* Effects sampling the previous frame need radiance, otherwise each feedback read would apply
       exposure and the display curve again. UI never enters this HDR history. */
    nw_be_history_keep(back, true);
    /* Exchange attachments after the MSAA resolve. The old scene becomes the immutable input, so
       tone mapping needs no full-frame copy and keeps the original depth/stencil attachment. */
    if (!nw_be_copy_make(back) || !nw_pctarget_swap_colour(back->t, nw_be.copy)) {
        nw_be_set_linear(back, false); /* no second picture to tone into: the radiance is shown as it is */
        nw_be_bind(target, width, height);
        return;
    }
    GLuint scene = nw_pctarget_colour(nw_be.copy);
    nw_be.copy_of = NULL; /* a later material must not reuse this pre-tone backdrop */
    nw_be_bind(back, nw_be.shown_w, nw_be.shown_h);
    glViewport(0, 0, back->tw * back->n, back->th * back->n);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    int visible[4] = {0, (back->th - nw_be.shown_h) * back->n, nw_be.shown_w * back->n,
                      nw_be.shown_h * back->n};
    NwHdrPostOutput effects =
        nw_postfx_apply(scene, visible, &p->pcworld.effects, p->pcworld.tone[1], nw_be.scene_clock,
                        p->pcworld.effects_generation, p->snap);
    nw_be_bind(back, nw_be.shown_w, nw_be.shown_h);
    glViewport(0, 0, back->tw * back->n, back->th * back->n);
    glActiveTexture(GL_TEXTURE0 + 3);
    glBindTexture(GL_TEXTURE_2D, effects.bloom);
    glActiveTexture(GL_TEXTURE0 + 4);
    glBindTexture(GL_TEXTURE_2D, effects.exposure);
    glActiveTexture(GL_TEXTURE0 + 2);
    glBindTexture(GL_TEXTURE_2D, scene);
    glActiveTexture(GL_TEXTURE0);
    glUseProgram(nw_be.present_prog);
    glUniform4f(nw_be.present_rect, 0, 0, (float)(back->tw * back->n), (float)(back->th * back->n));
    glUniform1i(nw_be.present_level, 0);
    glUniform4fv(nw_be.present_tone, 1, p->pcworld.tone);
    glUniform1i(nw_be.present_mask, effects.mask);
    glUniform4f(nw_be.present_post_rect, (float)visible[0], (float)visible[1], (float)visible[2],
                (float)visible[3]);
    glUniform1f(nw_be.present_bloom_strength, p->pcworld.effects.bloom_strength);
    glBindVertexArray(nw_be.present_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    nw_be_set_linear(back, false);
    nw_be_bind(target, width, height);
    glDepthMask(mask != 0);
    if (depth)
        glEnable(GL_DEPTH_TEST);
    if (scissor)
        glEnable(GL_SCISSOR_TEST);
    if (stencil)
        glEnable(GL_STENCIL_TEST);
    glPolygonMode(GL_FRONT_AND_BACK, nw_be.wireframe ? GL_LINE : GL_FILL);
}

/* A cross-dissolve (port/opening.c): the first packet drawn of a new xfade_id keeps the frame shown before it
   (so a packet skipped on the way does not lose it), and every packet with xfade draws that frame over its
   own at that opacity. The kept frame is the back buffer's whole texture, drawn back 1:1, so it lines up
   whatever part of it the frame uses. */
#define NW_XF_BLEND_SRC_RGB 0x80C9
#define NW_XF_BLEND_DST_RGB 0x80C8
#define NW_XF_BLEND_SRC_ALPHA 0x80CB
#define NW_XF_BLEND_DST_ALPHA 0x80CA
#define NW_XF_BLEND_EQUATION_RGB 0x8009
#define NW_XF_BLEND_EQUATION_ALPHA 0x883D
#define NW_XF_CURRENT_PROGRAM 0x8B8D
#define NW_XF_VERTEX_ARRAY_BINDING 0x85B5
#define NW_XF_TEXTURE_BINDING_2D 0x8069
#define NW_XF_ACTIVE_TEXTURE 0x84E0
#define NW_XF_VIEWPORT 0x0BA2
#define NW_XF_DEPTH_WRITEMASK 0x0B72
#define NW_XF_DEPTH_FUNC 0x0B74
#define NW_XF_SCISSOR_BOX 0x0C10

/* The GL state the opening's own passes (the cross-dissolve, the sky, the earth and its clouds) change between the
   game's draws: read before one, put back after it, with the colour mask whole. */
typedef struct NwGlKept {
    GLint blend, depth, scissor, stencil, src_rgb, dst_rgb, src_a, dst_a, eq_rgb, eq_a, prog, vao, dmask, dfunc;
    GLint vp[4], box[4];
} NwGlKept;

static void nw_be_keep(NwGlKept *s)
{
    glGetIntegerv(GL_BLEND, &s->blend);
    glGetIntegerv(GL_DEPTH_TEST, &s->depth);
    glGetIntegerv(GL_SCISSOR_TEST, &s->scissor);
    glGetIntegerv(GL_STENCIL_TEST, &s->stencil);
    glGetIntegerv(NW_XF_BLEND_SRC_RGB, &s->src_rgb);
    glGetIntegerv(NW_XF_BLEND_DST_RGB, &s->dst_rgb);
    glGetIntegerv(NW_XF_BLEND_SRC_ALPHA, &s->src_a);
    glGetIntegerv(NW_XF_BLEND_DST_ALPHA, &s->dst_a);
    glGetIntegerv(NW_XF_BLEND_EQUATION_RGB, &s->eq_rgb);
    glGetIntegerv(NW_XF_BLEND_EQUATION_ALPHA, &s->eq_a);
    glGetIntegerv(NW_XF_CURRENT_PROGRAM, &s->prog);
    glGetIntegerv(NW_XF_VERTEX_ARRAY_BINDING, &s->vao);
    glGetIntegerv(NW_XF_DEPTH_WRITEMASK, &s->dmask);
    glGetIntegerv(NW_XF_DEPTH_FUNC, &s->dfunc);
    glGetIntegerv(NW_XF_VIEWPORT, s->vp);
    glGetIntegerv(NW_XF_SCISSOR_BOX, s->box);
}

static void nw_be_put_back(const NwGlKept *s)
{
    glBindVertexArray((GLuint)s->vao);
    nw_gl_colour_use((GLuint)s->prog);
    glBlendFuncSeparate((GLenum)s->src_rgb, (GLenum)s->dst_rgb, (GLenum)s->src_a, (GLenum)s->dst_a);
    glBlendEquationSeparate((GLenum)s->eq_rgb, (GLenum)s->eq_a);
    (s->blend ? glEnable : glDisable)(GL_BLEND);
    (s->depth ? glEnable : glDisable)(GL_DEPTH_TEST);
    (s->scissor ? glEnable : glDisable)(GL_SCISSOR_TEST);
    (s->stencil ? glEnable : glDisable)(GL_STENCIL_TEST);
    glDepthFunc((GLenum)s->dfunc);
    glDepthMask(s->dmask ? GL_TRUE : GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glViewport(s->vp[0], s->vp[1], s->vp[2], s->vp[3]);
    glScissor(s->box[0], s->box[1], s->box[2], s->box[3]);
}

/* The glow laid over the frame once its parts are drawn: before what is not of their view (the interface, a fade) and
   before the target changes. The parts are drawn again, all together, their light alone. c: the command about to run,
   NULL at the end. */
static void nw_be_glow_flush(const NwPacket *p, const NwCmd *c)
{
    if (!nw_be.nlit) {
        return;
    }
    uint32_t view = p->cmds[nw_be.lit[0]].view;
    bool apart = !c || c->display || c->op == NW_CMD_TARGET || c->op == NW_CMD_CLEAR || c->op == NW_CMD_RECT ||
                 c->op == NW_CMD_VOLUMES || c->op == NW_CMD_DISPLAY;
    if (!apart && (c->op == NW_CMD_WAVES || c->view == view ||
                   !memcmp(&p->views[c->view], &p->views[view], sizeof(NwView)))) {
        return;
    }
    NwGlKept kept;
    nw_be_keep(&kept);
    if (nw_postfx_glow_begin()) {
        nw_be.lighting = true;
        nw_modelpcfx_light(true);
        for (uint32_t i = 0; i < nw_be.nlit; i++) {
            const NwCmd *part = &p->cmds[nw_be.lit[i]];
            if (part->op == NW_CMD_SKIN) {
                nw_be_skin(p, part);
            } else if (part->op == NW_CMD_VERTS) {
                nw_be_tris(p, part);
            } else {
                nw_be_draw(p, part);
            }
        }
        nw_modelpcfx_light(false);
        nw_be.lighting = false;
        nw_postfx_glow_end(nw_be_linear(nw_be.target));
    }
    nw_be_put_back(&kept);
    nw_be.copy_of = NULL;
    nw_be.nlit = 0;
}

/* A draw under an effect, in a frame with a glow: kept for it. */
static void nw_be_glow_keep(const NwPacket *p, uint32_t i)
{
    const NwCmd *c = &p->cmds[i];
    bool draw = c->op == NW_CMD_DRAW || c->op == NW_CMD_DRAW_OT || c->op == NW_CMD_SKIN ||
                (c->op == NW_CMD_VERTS && c->mode != NW_VERTS_GS && c->mode != NW_VERTS_SPRITE);
    if (!nw_be.glow || !draw || c->mtl == NW_MTL_NONE || c->heroes_black || nw_be.nlit == SDL_arraysize(nw_be.lit)) {
        return;
    }
    float kind = p->mtls[c->mtl].fx[0];
    if (kind != 0.0f && kind != (float)NW_MTL_FX_FADE) {
        nw_be.lit[nw_be.nlit++] = i;
    }
}

static struct {
    NwPcTarget kept; /* transition_snapshot: the frame as it was shown, display colour whatever the scene's format */
    GLuint prog, vao;
    GLint alpha;
    uint32_t grabbed; /* the xfade_id it was kept for */
    bool failed;
} nw_xf;

static GLuint nw_be_shader(GLenum type, const char *src)
{
    GLuint sh = glCreateShader(type);
    nw_gl_colour_source(sh, type, 1, &src, NULL);
    glCompileShader(sh);
    return sh;
}

/* A shader from the executable's shaders folder (assets/shaders), as gfx/vu.c reads its own, with a define after its
   first line (NULL: none), its build started; 0 if it is missing (logged). */
static GLuint nw_be_file_shader(GLenum type, const char *name, const char *define)
{
    const char *base = SDL_GetBasePath();
    char *path = NULL, *text = NULL, *built = NULL;
    if (base && SDL_asprintf(&path, "%sshaders/%s", base, name) >= 0) text = SDL_LoadFile(path, NULL);
    if (!text) SDL_Log("shader %s: %s", path ? path : name, SDL_GetError());
    const char *rest = text ? SDL_strchr(text, '\n') : NULL; /* after its #version line */
    if (define && rest && SDL_asprintf(&built, "%.*s\n#define %s\n%s", (int)(rest - text), text, define, rest + 1) < 0) {
        built = NULL;
    }
    const char *src = define ? built : text;
    GLuint shader = src ? nw_be_shader(type, src) : 0;
    SDL_free(built);
    SDL_free(text);
    SDL_free(path);
    return shader;
}

/* A program of the shaders folder: a vertex shader (NULL: view.vert.glsl, a triangle over the whole view) and a fragment
   shader, built with a define of its own (NULL: none). Its build is started, then finished by whoever draws with it. */
typedef struct NwBeView {
    const char *vertex, *name, *define;
    GLuint vs, fs, prog; /* prog 0: a shader is missing */
} NwBeView;
static NwBeView nw_be_views[12]; /* the builds started ahead, name NULL: free */

static void nw_be_view_build(NwBeView *b)
{
    b->vs = nw_be_file_shader(GL_VERTEX_SHADER, b->vertex ? b->vertex : "view.vert.glsl", NULL);
    b->fs = nw_be_file_shader(GL_FRAGMENT_SHADER, b->name, b->define);
    if (b->vs && b->fs) {
        b->prog = glCreateProgram();
        glAttachShader(b->prog, b->vs);
        glAttachShader(b->prog, b->fs);
        glLinkProgram(b->prog);
    }
}

static NwBeView *nw_be_view_find(const char *name, const char *define)
{
    for (size_t i = 0; i < SDL_arraysize(nw_be_views); i++) {
        NwBeView *b = &nw_be_views[i];
        if (name ? b->name && !strcmp(b->name, name) && !strcmp(b->define ? b->define : "", define ? define : "")
                 : !b->name) {
            return b;
        }
    }
    return NULL;
}

static void nw_be_view_start(const char *vertex, const char *name, const char *define)
{
    NwBeView *b = nw_be_view_find(name, define) ? NULL : nw_be_view_find(NULL, NULL);
    if (b) {
        *b = (NwBeView){ .vertex = vertex, .name = name, .define = define };
        nw_be_view_build(b);
    }
}

/* The program, waiting for its build; 0 when it does not build (logged). */
static GLuint nw_be_view_program(const char *vertex, const char *name, const char *define)
{
    NwBeView b = { .vertex = vertex, .name = name, .define = define }, *ahead = nw_be_view_find(name, define);
    if (ahead) {
        b = *ahead;
        *ahead = (NwBeView){ 0 };
    } else {
        nw_be_view_build(&b);
    }
    GLint ok = 0;
    if (b.prog) {
        glGetProgramiv(b.prog, GL_LINK_STATUS, &ok);
    }
    if (b.prog && !ok) {
        char log[512] = "";
        GLint compiled = 0;
        glGetShaderiv(b.fs, GL_COMPILE_STATUS, &compiled);
        if (compiled) {
            glGetProgramInfoLog(b.prog, sizeof log, NULL, log); /* a vertex shader that does not compile is in it too */
        } else {
            glGetShaderInfoLog(b.fs, sizeof log, NULL, log);
        }
        SDL_Log("shader %s %s: %s", name, define ? define : "", log);
        nw_gl_colour_delete(b.prog);
        b.prog = 0;
    }
    glDeleteShader(b.vs);
    glDeleteShader(b.fs);
    return b.prog;
}

static void nw_be_view_shutdown(void)
{
    for (size_t i = 0; i < SDL_arraysize(nw_be_views); i++) {
        nw_gl_colour_delete(nw_be_views[i].prog);
        glDeleteShader(nw_be_views[i].vs);
        glDeleteShader(nw_be_views[i].fs);
        nw_be_views[i] = (NwBeView){ 0 };
    }
}

void nw_backend_opening_start(void)
{
    nw_be_view_start("skystar.vert.glsl", "sky.frag.glsl", "SKY_STAR");
    nw_be_view_start(NULL, "sky.frag.glsl", "SKY_NEBULA");
    nw_be_view_start(NULL, "sky.frag.glsl", "SKY_OVER");
    nw_be_view_start(NULL, "earth.frag.glsl", NULL);
    nw_be_view_start(NULL, "clouds.frag.glsl", "CLOUDS_SMALL");
    nw_be_view_start(NULL, "clouds.frag.glsl", "CLOUDS_OVER");
    nw_be_view_start(NULL, "clouds.frag.glsl", NULL);
    nw_be_view_start(NULL, "fx.frag.glsl", NULL);
    nw_be_view_start(NULL, "xfade.frag.glsl", NULL);
    nw_vu_effects_start();
    nw_postfx_start();
    /* the intro's, after NEW GAME */
    nw_pc_program_start("ukaaura.vert.glsl", "ukaaura.frag.glsl", NULL, false);
    nw_pc_program_start("cloudvol.vert.glsl", "cloudvol.frag.glsl", NULL, false);
    nw_pc_program_start("cloudsky.vert.glsl", "cloudsky.frag.glsl", NULL, false);
}

/* The small pictures. The opening's nebula and clouds are noise worked out for each pixel, soft everywhere, and the
   frame has far more pixels than they have detail (at scale 5 the frame is 4270 x 1280, more than a 1080p window
   shows). So each is drawn into a picture of its own, no larger than its detail needs, and laid over the frame from it;
   what is sharp (the stars, what stands in front of the clouds) stays at the frame's size. */
#define NW_SMALL_UNIT 9 /* the picture's texture unit while it is laid over, past the ones the programs keep bound */

typedef struct NwSmall {
    NwPcTarget t;
    int w, h;
    GLint bound, vp[4]; /* the frame's framebuffer and view, put back by nw_small_end */
} NwSmall;

/* The size for rows at most over a view of w x h whose picture is aspect wide; false when the frame itself is about as
   small, and the noise may as well go straight into it. */
static bool nw_small_size(NwSmall *s, int w, int h, float aspect, int rows)
{
    s->h = SDL_min(h, rows);
    s->w = SDL_min(w, (int)((float)rows * aspect + 0.5f));
    return s->w > 0 && s->h > 0 && (double)s->w * s->h * 1.25 < (double)w * h;
}

/* Its framebuffer bound and empty, the view its whole, no scissor. False (nothing changed): it could not be made. */
static bool nw_small_begin(NwSmall *s, const char *role)
{
    NwPcTargetDesc d = { .role = role, .width = s->w, .height = s->h, .colour = NW_PCF_RGBA16F,
                         .encoding = NW_PCE_DATA, .filter = NW_PCFILTER_LINEAR, .clamp = true,
                         .lifetime = NW_PCL_FRAME };
    glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &s->bound);
    glGetIntegerv(NW_XF_VIEWPORT, s->vp);
    if (!nw_pctarget_ensure(&s->t, &d, false)) {
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, nw_pctarget_fbo(s->t));
    glViewport(0, 0, s->w, s->h);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    return true;
}

/* The frame bound again, the picture on its unit for the program that lays it over. */
static void nw_small_end(NwSmall *s)
{
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)s->bound);
    glViewport(s->vp[0], s->vp[1], s->vp[2], s->vp[3]);
    glActiveTexture(GL_TEXTURE0 + NW_SMALL_UNIT);
    glBindTexture(GL_TEXTURE_2D, nw_pctarget_colour(s->t));
    glActiveTexture(GL_TEXTURE0);
}

static bool nw_xf_program(void)
{
    if (nw_xf.prog || nw_xf.failed) {
        return nw_xf.prog != 0;
    }
    GLuint pr = nw_be_view_program(NULL, "xfade.frag.glsl", NULL);
    nw_xf.failed = pr == 0;
    if (!pr) {
        return false;
    }
    nw_xf.prog = pr;
    nw_xf.alpha = glGetUniformLocation(pr, "alpha");
    nw_gl_colour_use(pr);
    glUniform1i(glGetUniformLocation(pr, "kept"), 0);
    nw_gl_colour_use(0);
    if (!nw_xf.vao) {
        glGenVertexArrays(1, &nw_xf.vao);
    }
    return true;
}

/* The back buffer as shown now, before the packet that asks for it draws over it. */
static void nw_xf_grab(NwBeSurf *back)
{
    NwPcTargetDesc d = { .role = "transition_snapshot", .width = back->tw * back->n, .height = back->th * back->n,
                         .colour = NW_PCF_RGBA8, .lifetime = NW_PCL_PERSISTENT };
    nw_be_resolve(back);
    if (nw_pctarget_ensure(&nw_xf.kept, &d, false)) {
        nw_pctarget_copy(nw_xf.kept, back->t, NULL, NULL, NW_PCT_COLOUR, false);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

static void nw_xf_draw(NwBeSurf *back, float alpha)
{
    const NwPcTargetDesc *kept = nw_pctarget_desc(nw_xf.kept);
    if (!kept || kept->width != back->tw * back->n || kept->height != back->th * back->n || !nw_xf_program()) {
        return;
    }
    nw_be_resolve(back);
    NwGlKept was;
    GLint unit, tex;
    nw_be_keep(&was);
    glGetIntegerv(NW_XF_ACTIVE_TEXTURE, &unit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(NW_XF_TEXTURE_BINDING_2D, &tex);

    glBindFramebuffer(GL_FRAMEBUFFER, nw_pctarget_fbo(back->t));
    glViewport(0, 0, kept->width, kept->height);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    nw_gl_colour_use(nw_xf.prog);
    float a[4] = { alpha, 0.0f, 0.0f, 0.0f };
    glUniform4fv(nw_xf.alpha, 1, a);
    glBindTexture(GL_TEXTURE_2D, nw_pctarget_colour(nw_xf.kept));
    glBindVertexArray(nw_xf.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBindTexture(GL_TEXTURE_2D, (GLuint)tex);
    glActiveTexture((GLenum)unit);
    nw_be_put_back(&was);
}

/* The sky (port/opening.c, NwSky): the title's live space in space.gsc's own blues (its streaked dome's, about
   10 31 76 deep), drawn for each pixel: no bound, no texels, at any aspect. The nebula gathers round band (where that
   dome's streaks were), streaked across it as they were, folding and drifting as it evolves, lit from the upper left
   (the logo's light) at its edges; black elsewhere, as the original's open sky. Its stars as few as the dome's, sharp,
   twinkling, the field turning slowly against the nebula. Each pixel's direction comes from the camera's axes and the
   game's projection (tan of the half fields: 0.394 tall, 0.525 across 640 GS pixels). GLSL: shaders/sky.frag.glsl. */

/* Its programs: all of it into the frame at once, or its nebula small, then that over the frame and each star. */
enum { NW_SKY_WHOLE, NW_SKY_NEBULA, NW_SKY_OVER, NW_SKY_STAR, NW_SKY_PROGRAMS };
#define NW_SKY_ROWS 360 /* the nebula's finest folds are still a few pixels at this height */
typedef struct NwSkyProgram {
    GLuint prog;
    GLint right, up, fwd, lens, band;
    bool failed;
} NwSkyProgram;
static NwSkyProgram nw_sky_gl[NW_SKY_PROGRAMS];
static NwSmall nw_sky_small;
static NwSky nw_sky_frame; /* the frame's sky, blended between its packets as the frame is */

typedef struct NwSkyStar { float dir[3], field, look[2]; } NwSkyStar;
static struct {
    GLuint vao, vbo;
    int count;
    bool tried;
} nw_sky_stars;

/* SDL_floorf, as exact for what comes here (well inside an int) and without the call. */
static float nw_sky_floor(float v)
{
    int i = (int)v;
    return (float)(i - (v < (float)i));
}

/* sky.frag.glsl's h33; false, out left as it was, when its first number is over most: nearly every cell, and the other
   two need not be worked out for it. */
static bool nw_sky_hash(const float cell[3], float most, float out[3])
{
    static const float k[3] = { .1031f, .1030f, .0973f };
    float p[3], d;
    for (int i = 0; i < 3; i++) {
        p[i] = cell[i] * k[i];
        p[i] -= nw_sky_floor(p[i]);
    }
    d = p[0] * (p[1] + 33.33f) + p[1] * (p[0] + 33.33f) + p[2] * (p[2] + 33.33f);
    for (int i = 0; i < 3; i++) {
        p[i] += d;
    }
    float first = (p[0] + p[1]) * p[2];
    first -= nw_sky_floor(first);
    if (first > most) {
        return false;
    }
    const float r[2] = { (p[0] + p[0]) * p[1], (p[1] + p[0]) * p[0] };
    out[0] = first;
    out[1] = r[0] - nw_sky_floor(r[0]);
    out[2] = r[1] - nw_sky_floor(r[1]);
    return true;
}

/* A field's stars, as sky.frag.glsl's stars() comes on them: one in density of the cells of a grid of scale to the
   radius, seen where its direction meets the sphere no more than a cell away. Into out from n, up to max. */
static int nw_sky_field(NwSkyStar *out, int n, int max, float scale, float density, float field)
{
    const int far = (int)scale + 3;
    const float in = (scale - 3.0f) * (scale - 3.0f), past = (scale + 3.0f) * (scale + 3.0f);
    for (int x = -far; x <= far; x++) {
        for (int y = -far; y <= far; y++) {
            float xy = (float)(x * x + y * y);
            for (int z = -far; z <= far && xy <= past; z++) {
                if (xy + (float)(z * z) < in) {
                    z = SDL_max(z, -z - 1); /* across the inside, to the shell's other side */
                    if (xy + (float)(z * z) < in) continue;
                }
                const float cell[3] = { (float)x, (float)y, (float)z };
                const float other[3] = { cell[0] + 17.0f, cell[1] + 17.0f, cell[2] + 17.0f };
                float r[3], q[3], l = 0;
                if (xy + (float)(z * z) > past || !nw_sky_hash(cell, density, r)) continue;
                nw_sky_hash(other, 1.0f, q);
                for (int i = 0; i < 3; i++) {
                    q[i] = cell[i] + 0.2f + 0.6f * q[i];
                    l += q[i] * q[i];
                }
                l = 1.0f / SDL_sqrtf(l);
                bool seen = n < max;
                for (int i = 0; i < 3; i++) {
                    q[i] *= l;
                    seen = seen && SDL_fabsf(SDL_floorf(q[i] * scale) - cell[i]) <= 1.0f;
                }
                if (seen) {
                    out[n++] = (NwSkyStar){ { q[0], q[1], q[2] }, field, { r[1], r[2] } };
                }
            }
        }
    }
    return n;
}

/* Every star there is, found once: some 4400, for the two fields of sky.frag.glsl's star_field(). */
static bool nw_sky_stars_ready(void)
{
    enum { MAX = 8192 };
    if (nw_sky_stars.tried) {
        return nw_sky_stars.count > 0;
    }
    nw_sky_stars.tried = true;
    NwSkyStar *stars = SDL_malloc(MAX * sizeof(*stars));
    if (!stars) {
        return false;
    }
    int n = nw_sky_field(stars, 0, MAX, 150.0f, 0.0035f, 0.0f);
    n = nw_sky_field(stars, n, MAX, 60.0f, 0.0030f, 1.0f);
    glGenVertexArrays(1, &nw_sky_stars.vao);
    glBindVertexArray(nw_sky_stars.vao);
    glGenBuffers(1, &nw_sky_stars.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, nw_sky_stars.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)n * sizeof(*stars)), stars, GL_STATIC_DRAW);
    for (GLuint i = 0; i < 2; i++) {
        glEnableVertexAttribArray(i);
        glVertexAttribPointer(i, i ? 2 : 4, GL_FLOAT, GL_FALSE, sizeof(*stars),
                              (const void *)(i ? offsetof(NwSkyStar, look) : offsetof(NwSkyStar, dir)));
        glVertexAttribDivisor(i, 1);
    }
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    SDL_free(stars);
    nw_sky_stars.count = n;
    return n > 0;
}

static bool nw_sky_program(int which)
{
    static const char *const defines[NW_SKY_PROGRAMS] = { NULL, "SKY_NEBULA", "SKY_OVER", "SKY_STAR" };
    NwSkyProgram *g = &nw_sky_gl[which];
    if (g->prog || g->failed) {
        return g->prog != 0;
    }
    GLuint pr = nw_be_view_program(which == NW_SKY_STAR ? "skystar.vert.glsl" : NULL, "sky.frag.glsl", defines[which]);
    g->failed = pr == 0;
    if (!pr) {
        return false;
    }
    g->prog = pr;
    g->right = glGetUniformLocation(pr, "uright");
    g->up = glGetUniformLocation(pr, "uup");
    g->fwd = glGetUniformLocation(pr, "ufwd");
    g->lens = glGetUniformLocation(pr, "lens");
    g->band = glGetUniformLocation(pr, "uband");
    nw_gl_colour_use(pr);
    glUniform1i(glGetUniformLocation(pr, "unebula"), NW_SMALL_UNIT);
    return true;
}

/* One of them, its values set, for the draw that follows. lens: the half fields' tangents, the time, a pixel of the
   frame in radians. */
static void nw_sky_use(int which, const NwSky *k, const float lens[4])
{
    const NwSkyProgram *g = &nw_sky_gl[which];
    nw_gl_colour_use(g->prog);
    glUniform4fv(g->right, 1, (const float[4]){ k->right[0], k->right[1], k->right[2], 0 });
    glUniform4fv(g->up, 1, (const float[4]){ k->up[0], k->up[1], k->up[2], 0 });
    glUniform4fv(g->fwd, 1, (const float[4]){ k->fwd[0], k->fwd[1], k->fwd[2], 0 });
    glUniform4fv(g->lens, 1, lens);
    glUniform4fv(g->band, 1, (const float[4]){ k->band[0], k->band[1], k->band[2], 0 });
}

/* Over a cleared rectangle of the back buffer (GL pixels), as wide as w GS pixels. */
static void nw_sky_draw(int x, int y, int w, int h, int gs_w)
{
    if (!nw_sky_frame.on) {
        return;
    }
    NwGlKept was;
    nw_be_keep(&was);
    glViewport(x, y, w, h);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    const NwSky *k = &nw_sky_frame;
    float lens[4] = { 0.5246f * (float)gs_w / 640.0f, 0.394f, k->time, 2.0f * 0.394f / (float)(h > 0 ? h : 1) };
    if (!nw_xf.vao) {
        glGenVertexArrays(1, &nw_xf.vao);
    }
    glBindVertexArray(nw_xf.vao);
    /* A target of radiance takes the sky whole: light added there is not light added on the display. */
    if (!nw_be_linear(nw_be.target) && nw_sky_program(NW_SKY_NEBULA) && nw_sky_program(NW_SKY_OVER) &&
        nw_sky_program(NW_SKY_STAR) && nw_sky_stars_ready()) {
        glBindVertexArray(nw_xf.vao);
        if (nw_small_size(&nw_sky_small, w, h, lens[0] / lens[1], NW_SKY_ROWS) &&
            nw_small_begin(&nw_sky_small, "sky_nebula")) {
            nw_sky_use(NW_SKY_NEBULA, k, lens);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            nw_small_end(&nw_sky_small);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
            nw_sky_use(NW_SKY_OVER, k, lens);
        } else {
            nw_sky_use(NW_SKY_NEBULA, k, lens); /* the frame is as small */
        }
        glDrawArrays(GL_TRIANGLES, 0, 3);
        nw_sky_use(NW_SKY_STAR, k, lens);
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ZERO, GL_ONE);
        glBindVertexArray(nw_sky_stars.vao);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, nw_sky_stars.count);
    } else if (nw_sky_program(NW_SKY_WHOLE)) {
        nw_sky_use(NW_SKY_WHOLE, k, lens);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    nw_be_put_back(&was);
}

/* The clouds (NwClouds): for each pixel the ray through the shell round the planet, marched; the density a 3D noise
   on the sphere's directions that drifts and changes with time (puffs form and fade), lit from the sun with a short
   march towards it for the shade under each puff. Cartoon colours: white tops, soft blue shade. The first point
   where the clouds show gives the fragment's depth through the command's own view, so what stands in front of them
   (the station, the logo) keeps them out. GLSL: shaders/clouds.frag.glsl. */

/* Their programs: into the frame at once, or into the small picture, then that over the frame. */
enum { NW_CLOUDS_WHOLE, NW_CLOUDS_SMALL, NW_CLOUDS_OVER, NW_CLOUDS_PROGRAMS };
#define NW_CLOUDS_ROWS 540
typedef struct NwCloudsProgram {
    GLuint prog;
    GLint lv, inv, c, r, sun;
    bool failed;
} NwCloudsProgram;
static NwCloudsProgram nw_clouds_gl[NW_CLOUDS_PROGRAMS];
static NwSmall nw_clouds_small;

/* The opening's Universal globe (NwClouds' film fields), in two passes of one program. u_pass.x 0: the globe over
   the station earth's tiles: for each pixel the ray onto its sphere, the map read by the point's direction turned
   into the map's frame (it turns with the globe), lit as the Corporate logo's globe (corporate()), the film
   UNIVERSAL's shadow on it; the point's depth written, so what stands before the earth keeps it out and what comes
   after behind it stays hidden. u_pass.x 1: the halo, added round the station earth's tiles (u_pass.y their radius)
   at the depth of its middle, before the globe: the film's blue-white billowing corona, or the station earth's
   whiter, smoother one (u_e.z between them). GLSL: shaders/earth.frag.glsl. */

static struct {
    GLuint prog, tex, mask_tex, cap_tex;
    GLint lv, inv, c, e, rot, pass, map, mask, txt, arc, ty, tkey, look, cam, cap;
    const uint8_t *map_data, *mask_data, *cap_data; /* the images uploaded */
    bool failed;
} nw_earth_gl;

/* The passers-by (NwClouds.fx), drawn before the clouds in the same view: each placed in the world, so the planets,
   the earth and the station stand in front of it as they should; drawn on the screen from its projection, cartoon
   style. A comet: a soft head and a long tail behind it; a shooting star: a short quick streak; a saucer: a little
   flying saucer (a dome on a disc) with lights going round its rim. GLSL: shaders/fx.frag.glsl. */

static struct {
    GLuint prog;
    GLint lv, fx, vp;
    bool failed;
} nw_fx_gl;

static bool nw_fx_program(void)
{
    if (nw_fx_gl.prog || nw_fx_gl.failed) {
        return nw_fx_gl.prog != 0;
    }
    GLuint pr = nw_be_view_program(NULL, "fx.frag.glsl", NULL);
    nw_fx_gl.failed = pr == 0;
    if (!pr) {
        return false;
    }
    nw_fx_gl.prog = pr;
    nw_fx_gl.lv = glGetUniformLocation(pr, "u_lv");
    nw_fx_gl.fx = glGetUniformLocation(pr, "u_fx");
    nw_fx_gl.vp = glGetUniformLocation(pr, "u_vp");
    return true;
}

static bool nw_earth_program(void)
{
    if (nw_earth_gl.prog || nw_earth_gl.failed) {
        return nw_earth_gl.prog != 0;
    }
    GLuint pr = nw_be_view_program(NULL, "earth.frag.glsl", NULL);
    nw_earth_gl.failed = pr == 0;
    if (!pr) {
        return false;
    }
    nw_earth_gl.prog = pr;
#define U(name) nw_earth_gl.name = glGetUniformLocation(pr, "u_" #name)
    U(lv), U(inv), U(c), U(e), U(rot), U(pass), U(map), U(mask), U(txt), U(arc), U(ty), U(tkey), U(look), U(cam), U(cap);
#undef U
    return true;
}

/* An RGBA image into tex the first time it comes: linear, wrapping across (wrap) or clamped. */
static void nw_earth_upload(GLuint *tex, const uint8_t **had, const uint8_t *px, int w, int h, bool wrap, bool mips)
{
    if (!px || px == *had) {
        return;
    }
    if (!*tex) {
        glGenTextures(1, tex);
    }
    glBindTexture(GL_TEXTURE_2D, *tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, mips ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, mips ? 1000 : 0);
    if (mips) {
        glGenerateMipmap(GL_TEXTURE_2D); /* the Corporate look's blurred land mask (its alpha a few levels down) */
    }
    *had = px;
}

/* The film earth and its halo (shaders/earth.frag.glsl), its images uploaded the first time they come; on units 5, 6 and 7,
   given back. */
static void nw_earth_draw(const NwClouds *k, const float lv[16], const float inv[16])
{
    bool film = k->film_a > 0.0f && k->map && k->cap;
    if ((!film && k->halo <= 0.0f) || !nw_earth_program()) {
        return;
    }
    GLint unit, bound5, bound6, bound7;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &unit);
    glActiveTexture(GL_TEXTURE0 + 5);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound5);
    if (film) {
        nw_earth_upload(&nw_earth_gl.cap_tex, &nw_earth_gl.cap_data, k->cap, k->cap_w, k->cap_h, false, false);
    }
    glBindTexture(GL_TEXTURE_2D, nw_earth_gl.cap_tex);
    glActiveTexture(GL_TEXTURE0 + 6);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound6);
    nw_earth_upload(&nw_earth_gl.mask_tex, &nw_earth_gl.mask_data, k->mask, k->mask_w, k->mask_h, false, false);
    glBindTexture(GL_TEXTURE_2D, nw_earth_gl.mask_tex);
    glActiveTexture(GL_TEXTURE0 + 7);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound7);
    if (film) {
        nw_earth_upload(&nw_earth_gl.tex, &nw_earth_gl.map_data, k->map, k->map_w, k->map_h, true, true);
    }
    glBindTexture(GL_TEXTURE_2D, nw_earth_gl.tex);
    nw_gl_colour_use(nw_earth_gl.prog);
    glUniformMatrix4fv(nw_earth_gl.lv, 1, GL_FALSE, lv);
    glUniformMatrix4fv(nw_earth_gl.inv, 1, GL_FALSE, inv);
    float c[4] = { k->centre[0], k->centre[1], k->centre[2], k->film_r };
    float e[4] = { k->film_a, k->halo, k->halo_style, k->time };
    glUniform4fv(nw_earth_gl.c, 1, c);
    glUniform4fv(nw_earth_gl.e, 1, e);
    glUniform4fv(nw_earth_gl.rot, 3, &k->rot[0][0]);
    glUniform1i(nw_earth_gl.map, 7);
    glUniform1i(nw_earth_gl.mask, 6);
    glUniform4fv(nw_earth_gl.txt, 4, &k->text[0][0]);
    glUniform4fv(nw_earth_gl.arc, 1, k->text_arc);
    float ty[4] = { k->text_y[0], k->text_y[1], k->mask && nw_earth_gl.mask_tex ? k->text_y[2] : 0.0f, 0.0f };
    glUniform4fv(nw_earth_gl.ty, 1, ty);
    glUniform4fv(nw_earth_gl.tkey, 1, (const float[4]){ k->text_key[0], k->text_key[1], k->text_key[2], 0 });
    glUniform4fv(nw_earth_gl.look, 1, k->look);
    glUniform4fv(nw_earth_gl.cam, 3, &k->cam[0][0]);
    glUniform1i(nw_earth_gl.cap, 5);
    /* the halo first, from the tiles' edge, then the film earth over it: the film sphere's rim, just outside the
       tiles, fades with it over the halo there */
    if (k->halo > 0.0f) {
        glUniform4fv(nw_earth_gl.pass, 1, (const float[4]){ 1, k->r_earth, 0, 0 });
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (film) {
        glUniform4fv(nw_earth_gl.pass, 1, (const float[4]){ 0, k->r_earth, 0, 0 });
        glDepthMask(GL_TRUE);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDepthMask(GL_FALSE);
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound7);
    glActiveTexture(GL_TEXTURE0 + 6);
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound6);
    glActiveTexture(GL_TEXTURE0 + 5);
    glBindTexture(GL_TEXTURE_2D, (GLuint)bound5);
    glActiveTexture((GLenum)unit);
}

static bool nw_clouds_program(int which)
{
    static const char *const defines[NW_CLOUDS_PROGRAMS] = { NULL, "CLOUDS_SMALL", "CLOUDS_OVER" };
    NwCloudsProgram *g = &nw_clouds_gl[which];
    if (g->prog || g->failed) {
        return g->prog != 0;
    }
    GLuint pr = nw_be_view_program(NULL, "clouds.frag.glsl", defines[which]);
    g->failed = pr == 0;
    if (!pr) {
        return false;
    }
    g->prog = pr;
    g->lv = glGetUniformLocation(pr, "u_lv");
    g->inv = glGetUniformLocation(pr, "u_inv");
    g->c = glGetUniformLocation(pr, "u_c");
    g->r = glGetUniformLocation(pr, "u_r");
    g->sun = glGetUniformLocation(pr, "u_sun");
    nw_gl_colour_use(pr);
    glUniform1i(glGetUniformLocation(pr, "u_small"), NW_SMALL_UNIT);
    return true;
}

static void nw_be_small_free(void)
{
    glDeleteVertexArrays(1, &nw_sky_stars.vao);
    glDeleteBuffers(1, &nw_sky_stars.vbo);
    SDL_zero(nw_sky_stars);
    nw_pctarget_free(&nw_sky_small.t);
    nw_pctarget_free(&nw_clouds_small.t);
}

static void nw_clouds_pass(int which, const NwClouds *k, const float lv[16], const float inv[16])
{
    const NwCloudsProgram *g = &nw_clouds_gl[which];
    nw_gl_colour_use(g->prog);
    glUniformMatrix4fv(g->lv, 1, GL_FALSE, lv);
    glUniformMatrix4fv(g->inv, 1, GL_FALSE, inv);
    glUniform4fv(g->c, 1, (const float[4]){ k->centre[0], k->centre[1], k->centre[2], k->r_earth });
    glUniform4fv(g->r, 1, (const float[4]){ k->r_in, k->r_out, k->time, k->opacity });
    glUniform4fv(g->sun, 1, (const float[4]){ k->sun[0], k->sun[1], k->sun[2], 0 });
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* The part of the view a sphere covers (its box's corners), as the scissor: these passes are triangles over the
   whole view, and outside it each pixel only finds that its ray misses. The whole view when it reaches behind the
   camera. False: none of it is in the view. */
static bool nw_be_bound(const float lv[16], const float centre[3], float radius, const int vp[4])
{
    float lo[2] = { 1, 1 }, hi[2] = { -1, -1 };
    for (int i = 0; i < 8; i++) {
        float p[3], c[4];
        for (int k = 0; k < 3; k++) {
            p[k] = centre[k] + ((i >> k) & 1 ? radius : -radius);
        }
        for (int k = 0; k < 4; k++) {
            c[k] = p[0] * lv[k] + p[1] * lv[4 + k] + p[2] * lv[8 + k] + lv[12 + k];
        }
        if (c[3] <= 1e-4f) {
            glScissor(vp[0], vp[1], vp[2], vp[3]);
            return true;
        }
        for (int k = 0; k < 2; k++) {
            lo[k] = SDL_min(lo[k], c[k] / c[3]);
            hi[k] = SDL_max(hi[k], c[k] / c[3]);
        }
    }
    int at[2], to[2];
    for (int k = 0; k < 2; k++) {
        at[k] = SDL_max((int)SDL_floorf((lo[k] * 0.5f + 0.5f) * (float)vp[2 + k]) - 1, 0);
        to[k] = SDL_min((int)SDL_ceilf((hi[k] * 0.5f + 0.5f) * (float)vp[2 + k]) + 1, vp[2 + k]);
    }
    if (at[0] >= to[0] || at[1] >= to[1]) {
        return false;
    }
    glScissor(vp[0] + at[0], vp[1] + at[1], to[0] - at[0], to[1] - at[1]);
    return true;
}

/* m's inverse (4 x 4, Gauss-Jordan); false when singular. */
static bool nw_inverse4(const float m[16], float out[16])
{
    float a[4][8];
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            a[r][c] = m[r * 4 + c];
            a[r][4 + c] = r == c ? 1.0f : 0.0f;
        }
    }
    for (int c = 0; c < 4; c++) {
        int piv = c;
        for (int r = c + 1; r < 4; r++) {
            if (SDL_fabsf(a[r][c]) > SDL_fabsf(a[piv][c])) {
                piv = r;
            }
        }
        if (SDL_fabsf(a[piv][c]) < 1e-12f) {
            return false;
        }
        for (int k = 0; k < 8; k++) {
            float t = a[c][k];
            a[c][k] = a[piv][k];
            a[piv][k] = t;
        }
        float inv = 1.0f / a[c][c];
        for (int k = 0; k < 8; k++) {
            a[c][k] *= inv;
        }
        for (int r = 0; r < 4; r++) {
            if (r != c && a[r][c] != 0.0f) {
                float f = a[r][c];
                for (int k = 0; k < 8; k++) {
                    a[r][k] -= f * a[c][k];
                }
            }
        }
    }
    for (int r = 0; r < 4; r++) {
        for (int c = 0; c < 4; c++) {
            out[r * 4 + c] = a[r][4 + c];
        }
    }
    return true;
}

/* The same for the passers-by (fx.frag.glsl): each comet's and star's way from its head to its tail's end, with room for
   its glow until that fades out. */
static bool nw_fx_bound(const NwClouds *k, const float lv[16], const int vp[4])
{
    float lo[2] = { (float)vp[2], (float)vp[3] }, hi[2] = { 0, 0 };
    for (int i = 0; i < 4; i++) {
        const float *f = k->fx[i];
        int kind = (int)f[0];
        if (kind == 0) {
            continue;
        }
        float at[2][2], size = 0, back = f[1] * (kind == 1 ? 30.0f : 12.0f);
        bool whole = kind != 1 && kind != 2;
        for (int e = 0; e < 2 && !whole; e++) {
            float p[3], c[4];
            for (int j = 0; j < 3; j++) {
                p[j] = f[2 + j] - (e ? f[5 + j] * back : 0.0f);
            }
            for (int j = 0; j < 4; j++) {
                c[j] = p[0] * lv[j] + p[1] * lv[4 + j] + p[2] * lv[8 + j] + lv[12 + j];
            }
            whole = c[3] <= 1e-4f;
            at[e][0] = (c[0] / c[3] * 0.5f + 0.5f) * (float)vp[2];
            at[e][1] = (c[1] / c[3] * 0.5f + 0.5f) * (float)vp[3];
            size = e ? size : f[1] * (float)vp[3] * 0.65f / c[3]; /* the shader's spx */
        }
        if (whole) {
            glScissor(vp[0], vp[1], vp[2], vp[3]);
            return true;
        }
        float room = 4.5f * SDL_max(2.0f, 3.0f * size) + 2.0f;
        for (int j = 0; j < 2; j++) {
            lo[j] = SDL_min(lo[j], SDL_min(at[0][j], at[1][j]) - room);
            hi[j] = SDL_max(hi[j], SDL_max(at[0][j], at[1][j]) + room);
        }
    }
    int from[2], to[2];
    for (int j = 0; j < 2; j++) {
        from[j] = (int)SDL_clamp(lo[j], 0.0f, (float)vp[2 + j]);
        to[j] = (int)SDL_clamp(hi[j] + 1.0f, 0.0f, (float)vp[2 + j]);
    }
    if (from[0] >= to[0] || from[1] >= to[1]) {
        return false;
    }
    glScissor(vp[0] + from[0], vp[1] + from[1], to[0] - from[0], to[1] - from[1]);
    return true;
}

static void nw_clouds_draw(const NwPacket *p, const NwCmd *c)
{
    const NwClouds *k = &nw_clouds_frame;
    if (!k->on || c->view >= p->nviews) {
        return;
    }
    float lv[16], inv[16];
    nw_be_screen(&p->views[c->view], nw_be.width, nw_be.height, lv);
    if (!nw_inverse4(lv, inv)) {
        return;
    }
    NwGlKept was;
    nw_be_keep(&was);
    const int *vp = was.vp;
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    if (!nw_xf.vao) {
        glGenVertexArrays(1, &nw_xf.vao);
    }
    /* the meteor first: the earth's halo is before it */
    if (nw_meteor_ready() && k->meteor.on) {
        glScissor(vp[0], vp[1], vp[2], vp[3]);
        nw_meteor_draw(&k->meteor, lv, inv, k->sun);
    }
    glBindVertexArray(nw_xf.vao);
    if (nw_be_bound(lv, k->centre, SDL_max(k->r_earth * 1.6f, k->film_r), vp)) { /* the halo ends 0.6 of it out */
        nw_earth_draw(k, lv, inv);
    }
    bool any = false;
    for (int i = 0; i < 4; i++) {
        any |= k->fx[i][0] > 0.5f;
    }
    if (any && nw_fx_program() && nw_fx_bound(k, lv, vp)) {
        float size[4] = { (float)vp[2], (float)vp[3], k->time, 0.0f };
        nw_gl_colour_use(nw_fx_gl.prog);
        glUniformMatrix4fv(nw_fx_gl.lv, 1, GL_FALSE, lv);
        glUniform4fv(nw_fx_gl.fx, 8, &k->fx[0][0]);
        glUniform4fv(nw_fx_gl.vp, 1, size);
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    if (k->opacity > 0.0f && nw_be_bound(lv, k->centre, k->r_out, vp)) {
        if (nw_small_size(&nw_clouds_small, vp[2], vp[3], 4.0f / 3.0f * (float)nw_be.width / 640.0f, NW_CLOUDS_ROWS) &&
            nw_clouds_program(NW_CLOUDS_SMALL) && nw_clouds_program(NW_CLOUDS_OVER) &&
            nw_small_begin(&nw_clouds_small, "opening_clouds")) {
            const int all[4] = { 0, 0, nw_clouds_small.w, nw_clouds_small.h };
            glEnable(GL_SCISSOR_TEST);
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_BLEND);
            nw_be_bound(lv, k->centre, k->r_out, all);
            nw_clouds_pass(NW_CLOUDS_SMALL, k, lv, inv);
            nw_small_end(&nw_clouds_small);
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_BLEND);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
            nw_be_bound(lv, k->centre, k->r_out, vp);
            nw_clouds_pass(NW_CLOUDS_OVER, k, lv, inv);
        } else if (nw_clouds_program(NW_CLOUDS_WHOLE)) {
            nw_clouds_pass(NW_CLOUDS_WHOLE, k, lv, inv);
        }
    }
    nw_be_put_back(&was);
}

/* The frame's sky from its packets: the axes blended by t as the frame's objects are. */
static void nw_sky_blend(const NwPacket *prev, const NwPacket *p, float t)
{
    nw_sky_frame.on = p && p->sky.on;
    if (!nw_sky_frame.on) {
        return;
    }
    nw_sky_frame = p->sky;
    if (!prev || !prev->sky.on || t >= 1.0f) {
        return;
    }
    float *dst[3] = { nw_sky_frame.right, nw_sky_frame.up, nw_sky_frame.fwd };
    const float *a[3] = { prev->sky.right, prev->sky.up, prev->sky.fwd };
    for (int k = 0; k < 3; k++) {
        float l = 0;
        for (int i = 0; i < 3; i++) {
            dst[k][i] = a[k][i] + (dst[k][i] - a[k][i]) * t;
            l += dst[k][i] * dst[k][i];
        }
        l = l > 0 ? 1.0f / SDL_sqrtf(l) : 1.0f;
        for (int i = 0; i < 3; i++) {
            dst[k][i] *= l;
        }
    }
    nw_sky_frame.time = prev->sky.time + (p->sky.time - prev->sky.time) * t;
}

const NwPacket *nw_backend_frame(int width, int height, double now)
{
    const NwPacket *prev;
    const NwPacket *p = nw_packet_take_pair(&prev);
    const NwPacket *run = p;
    float t = 1.0f;
    if (p && now >= 0.0 && nw_interp_redraws(p)) {
        t = nw_interp_t(prev, p, now);
        run = nw_interp_blend(prev, p, t);
    }
    if (p) {
        double edge = run != p && prev ? (double)prev->edge + ((double)p->edge - (double)prev->edge) * t
                                       : (double)p->edge;
        nw_be.scene_clock=edge/60.0;
        nw_be.seconds = (float)fmod(edge / 60.0, 10000.0);
        nw_be.storm_on = p->storm_on;
        nw_be.sky.storm = run != p && prev && prev->storm_on && p->storm_on
                              ? prev->storm + (p->storm - prev->storm) * t
                              : p->storm;
    }
    nw_sky_blend(prev, p, t);
    nw_clouds_frame = p ? p->clouds : (NwClouds){ 0 };
    uint32_t njobs = nw_gpu_take(p ? p->seq : 0, &nw_be.jobs, &nw_be.jobcap);
    for (uint32_t i = 0; i < njobs; i++) {
        NwGpuOp op = nw_be.jobs[i].op;
        nw_crash_phase(op <= NW_GPU_FREE_HOST ? nw_be_job_names[op] : "job", i, njobs);
        nw_be_job(&nw_be.jobs[i]);
    }
    /* The back buffer at the size of the packet's first back-buffer target, 640 x 512 before one. */
    int bw = nw_be.shown_w ? nw_be.shown_w : 640, bh = nw_be.shown_h ? nw_be.shown_h : 512;
    for (uint32_t i = 0; p && i < p->ncmds; i++) {
        if (p->cmds[i].op == NW_CMD_TARGET && p->cmds[i].target.surf.addr == NW_SURF_BACK) {
            bw = p->cmds[i].target.width;
            bh = p->cmds[i].target.height;
            break;
        }
    }
    nw_be.shown_w = bw;
    nw_be.shown_h = bh;

    /* The PS2 shows 640 pixels across at 4:3 whatever the height; within 1% of the window's aspect it fills it. */
    float aspect = 4.0f / 3.0f * (float)bw / 640.0f;
    int w = width, h = height;
    if (h > 0 && SDL_fabsf((float)w / (float)h - aspect) > 0.01f * aspect) {
        if ((float)w > (float)h * aspect) {
            w = (int)((float)h * aspect + 0.5f);
        } else {
            h = (int)((float)w / aspect + 0.5f);
        }
    }
    int tw = 1 << nw_be_log2(bw), th = 1 << nw_be_log2(bh);
    nw_be.hdr = run && run->pcworld.on && run->pcworld.tone[0] > 0.5f;
    if(!nw_be.hdr) nw_postfx_reset();
    nw_be.scale = nw_be_scale(h, bh, tw, th);
    nw_be.samples = nw_be_samples();
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE); /* the last pass's masks, which glClear honours */
    glDepthMask(GL_TRUE);
    NwBeSurf *back = nw_be_surf(NW_SURF_BACK, tw, th);
    if (back && p && (p->seq != nw_be.drawn || t != nw_be.drawn_t)) {
        if (p->xfade > 0.0f && p->xfade_id != nw_xf.grabbed) {
            nw_xf.grabbed = p->xfade_id;
            nw_xf_grab(back);
        }
        nw_be_run(run, back);
        if (p->xfade > 0.0f) {
            nw_xf_draw(back, p->xfade);
        }
        nw_be.drawn_t = t;
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        nw_pctarget_frame(NULL); /* the counts are of frames drawn, not of the same one shown again */
    }
    nw_crash_phase("present", 0, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width, height);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (back) {
        nw_be_present(back, bw, bh, (width - w) / 2, (height - h) / 2, w, h);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (nw_be.runs && !nw_be.checked) {
        GLenum e = glGetError();
        if (e != GL_NO_ERROR) {
            nw_log_error(NW_LOG_GL, "OpenGL error 0x%04X by the first frame", e);
        }
        nw_be.checked = true;
    }
    nw_crash_phase("between frames", 0, 0);
    return p;
}
