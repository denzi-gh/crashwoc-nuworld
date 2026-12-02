/* The PC path for particle effects (gfx/pcptl.h): the groups of effects read from PTL 22 files, drawn with
   assets/shaders/pcptl.*.glsl. The particles, their birth times, the effect's gravity, time and texture rectangle are
   the game's (the command's list); how the effect looks over its life is the file's (NwPcPtl). Float colours, an RGBA8
   copy of the texture with the hardware's filtering, GL blending, the alpha test as discard. An effect in mode pc may
   have an image of its own (mipmapped, clamped) and a flipbook, its cells picked in the vertex shader. */
#include "gfx/pcptl.h"

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/mtl.h"
#include "gfx/packet.h"
#include "gfx/pclit.h"
#include "gfx/vu.h"
#include "platform/log.h"

enum { UNIT_TEX = 12, UNIT_DEPTH = 16, UNIT_LIT = 17 }; /* 16 on: past every unit the other paths keep bound */
/* lit's lights in a buffer texture, from NwPcPtl.lit_frame on: frame 4, ambient 1, sun and zones 3 + 3, points 16,
   cones 8 texels. The vertex shader's uniforms are full: a buffer texture has room. */
enum { LIT_TEXELS = 4 + 1 + 3 + 3 + 16 + 8 };

static struct {
    GLuint prog;
    GLuint sampler; /* the game's particle program's sampling: bilinear, first level, repeating */
    bool tried;
    GLuint own_linear, own_nearest; /* an effect's own image: mipmapped and clamped, or nearest */
    GLint lv, sprite, head, uv, corner, colour, rules, flip, vary, wobble, colour2, tex, texmode, atest, soft, depthab;
    GLint lit, trail, repeat;
    GLuint lit_buf, lit_tex; /* the lights of the lit group being drawn */
    bool loaded;    /* look holds the corners and colours the program has */
    NwPcPtl look;
} pc;

/* soft sprites: the frame's depth as the first soft group of a run finds it (the viewport's, resolved if
   multisampled), copied once a run. ok false once a copy failed for the surface's size: the sprites are drawn hard. */
static struct {
    GLuint tex, fbo;
    GLint w, h, vp[4];
    bool made, ok;
} depth = { .ok = true };

void nw_pcptl_run_begin(void)
{
    depth.made = false;
}

static bool depth_copy(void)
{
    if (depth.made) {
        return depth.ok && depth.tex;
    }
    depth.made = true;
    GLint vp[4], fbo = 0;
    glGetIntegerv(GL_VIEWPORT, vp);
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
    if (vp[2] <= 0 || vp[3] <= 0) {
        return false;
    }
    if (!depth.tex || depth.w != vp[2] || depth.h != vp[3]) {
        if (!depth.tex) {
            glGenTextures(1, &depth.tex);
            glGenFramebuffers(1, &depth.fbo);
        }
        depth.ok = true;
        glActiveTexture(GL_TEXTURE0 + UNIT_DEPTH);
        glBindTexture(GL_TEXTURE_2D, depth.tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, vp[2], vp[3], 0, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8,
                     NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glActiveTexture(GL_TEXTURE0);
        glBindFramebuffer(GL_FRAMEBUFFER, depth.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, depth.tex, 0);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        depth.ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbo);
        depth.w = vp[2];
        depth.h = vp[3];
    }
    if (!depth.ok) {
        return false;
    }
    while (glGetError() != GL_NO_ERROR) {
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, depth.fbo);
    GLint scissor = 0; /* a blit is cut by the scissor: the copy is whole */
    glGetIntegerv(GL_SCISSOR_TEST, &scissor);
    if (scissor) {
        glDisable(GL_SCISSOR_TEST);
    }
    glBlitFramebuffer(vp[0], vp[1], vp[0] + vp[2], vp[1] + vp[3], 0, 0, vp[2], vp[3], GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)fbo);
    if (glGetError() != GL_NO_ERROR) {
        depth.ok = false; /* a depth of another format: hard sprites until the surface changes */
        nw_log_warn(NW_LOG_GFX, "pcptl: the frame's depth cannot be copied; soft sprites drawn hard");
        return false;
    }
    SDL_memcpy(depth.vp, vp, sizeof(vp));
    return true;
}

/* The GL textures of the effects' own images (src/gfx/pcptl_images.c), by id. */
static struct {
    GLuint *gl;
    uint32_t count;
} own;

/* Render thread: the GL texture of image id, made the first time; 0 none. */
static GLuint own_texture(uint32_t id, int *w, int *h)
{
    const uint8_t *rgba;
    if (!nw_pcptl_image(id, &rgba, w, h)) {
        return 0;
    }
    if (id > own.count) {
        GLuint *gl = SDL_realloc(own.gl, id * sizeof(*gl));
        if (!gl) {
            return 0;
        }
        SDL_memset(gl + own.count, 0, (id - own.count) * sizeof(*gl));
        own.gl = gl;
        own.count = id;
    }
    if (!own.gl[id - 1]) {
        GLint align;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &align);
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX); /* the particle unit: the other paths' bindings stay */
        glGenTextures(1, &own.gl[id - 1]);
        glBindTexture(GL_TEXTURE_2D, own.gl[id - 1]);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, *w, *h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glGenerateMipmap(GL_TEXTURE_2D);
        glPixelStorei(GL_UNPACK_ALIGNMENT, align);
        glActiveTexture(GL_TEXTURE0);
    }
    return own.gl[id - 1];
}

static GLuint pcptl_shader(GLenum type, const char *name)
{
    const char *base = SDL_GetBasePath();
    char *path = NULL, *text = NULL;
    if (base && SDL_asprintf(&path, "%sshaders/%s", base, name) >= 0) {
        text = SDL_LoadFile(path, NULL);
    }
    if (!text) {
        nw_log_warn(NW_LOG_GFX, "pcptl: %s: %s", path ? path : name, SDL_GetError());
        SDL_free(path);
        return 0;
    }
    SDL_free(path);
    const GLchar *parts[] = { "#version 330 core\n", text };
    GLuint s = glCreateShader(type);
    glShaderSource(s, 2, parts, NULL);
    glCompileShader(s);
    SDL_free(text);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        nw_log_warn(NW_LOG_GFX, "pcptl: %s: %s", name, log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

static bool pcptl_program(void)
{
    if (pc.tried) {
        return pc.prog != 0;
    }
    pc.tried = true;
    GLuint vs = pcptl_shader(GL_VERTEX_SHADER, "pcptl.vert.glsl");
    GLuint fs = pcptl_shader(GL_FRAGMENT_SHADER, "pcptl.frag.glsl");
    if (!vs || !fs) {
        glDeleteShader(vs);
        glDeleteShader(fs);
        return false;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetProgramInfoLog(prog, sizeof(log), NULL, log);
        nw_log_warn(NW_LOG_GFX, "pcptl: link: %s", log);
        glDeleteProgram(prog);
        return false;
    }
    pc.prog = prog;
    pc.lv = glGetUniformLocation(prog, "u_lv");
    pc.sprite = glGetUniformLocation(prog, "u_sprite");
    pc.head = glGetUniformLocation(prog, "u_head");
    pc.uv = glGetUniformLocation(prog, "u_uv");
    pc.corner = glGetUniformLocation(prog, "u_corner");
    pc.colour = glGetUniformLocation(prog, "u_colour");
    pc.rules = glGetUniformLocation(prog, "u_rules");
    pc.flip = glGetUniformLocation(prog, "u_flip");
    pc.vary = glGetUniformLocation(prog, "u_vary");
    pc.wobble = glGetUniformLocation(prog, "u_wobble");
    pc.colour2 = glGetUniformLocation(prog, "u_colour2");
    pc.tex = glGetUniformLocation(prog, "u_tex");
    pc.texmode = glGetUniformLocation(prog, "u_texmode");
    pc.atest = glGetUniformLocation(prog, "u_atest");
    pc.soft = glGetUniformLocation(prog, "u_soft");
    pc.depthab = glGetUniformLocation(prog, "u_depthab");
    pc.lit = glGetUniformLocation(prog, "u_lit");
    pc.trail = glGetUniformLocation(prog, "u_trail");
    pc.repeat = glGetUniformLocation(prog, "u_repeat");
    glUseProgram(prog);
    glUniform1i(pc.tex, UNIT_TEX);
    glUniform1i(glGetUniformLocation(prog, "u_depth"), UNIT_DEPTH);
    glUniform1i(glGetUniformLocation(prog, "u_lit_lights"), UNIT_LIT);
    glGenSamplers(1, &pc.sampler);
    glSamplerParameteri(pc.sampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glSamplerParameteri(pc.sampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(pc.sampler, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glSamplerParameteri(pc.sampler, GL_TEXTURE_WRAP_T, GL_REPEAT);
    GLuint own_samplers[2];
    glGenSamplers(2, own_samplers);
    pc.own_linear = own_samplers[0];
    pc.own_nearest = own_samplers[1];
    glSamplerParameteri(pc.own_linear, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glSamplerParameteri(pc.own_linear, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(pc.own_nearest, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(pc.own_nearest, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    for (int i = 0; i < 2; i++) {
        glSamplerParameteri(own_samplers[i], GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(own_samplers[i], GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    return true;
}

/* Whether any particle of the group can be seen: the vertex shader's test (t < 0 or age > 62.9 hides it) with a margin,
   so that a group skipped here is one the GPU would not have drawn a pixel of. tail: trail, the seconds its
   last copy is behind the particle. */
static bool pcptl_any(const NwPtl *parts, uint32_t n, float now, float tail)
{
    for (uint32_t i = 0; i < n; i++) {
        float t = now - parts[i].birth;
        if (t >= -1e-3f && parts[i].rate * (t - tail) <= 63.0f) {
            return true;
        }
    }
    return false;
}

bool nw_pcptl_draw(const NwPacket *p, const NwCmd *c, const float lv[16], const float sprite[4],
                   const NwVuMaterial *m, NwGpuTex *tex)
{
    if (c->pcptl == NW_PCPTL_NONE || c->pcptl >= p->npcptls || c->ptllist >= p->nptllists) {
        return false;
    }
    NwMtlBlend blend = { 0 };
    if (m->state.abe && (!nw_mtl_blend(m->state.alpha, &blend) || blend.as_colour)) {
        return false;
    }
    const NwPcPtl *look = &p->pcptls[c->pcptl];
    if (!pcptl_program()) {
        return false;
    }
    GLuint texture = 0;
    int ow = 0, oh = 0;
    const bool mine = look->own[0] > 0.0f && (texture = own_texture((uint32_t)look->own[0], &ow, &oh));
    if (!mine && m->tex && m->tex->index) {
        if (!tex || m->tex != &tex->gl || !(texture = nw_pclit_rgba(tex))) {
            return false; /* a texture the path cannot read back */
        }
    }
    const NwPtlList *l = &p->ptllists[c->ptllist];
    const float tail = look->trail[0] * look->trail[1];
    if (c->first + c->count > p->nptls || !pcptl_any(&p->ptls[c->first], c->count, l->head[3], tail)) {
        return true; /* nothing alive: no pixel to draw */
    }
    glUseProgram(pc.prog);
    glUniformMatrix4fv(pc.lv, 1, GL_FALSE, lv);
    float scales[4] = { sprite[0], sprite[1], sprite[2], sprite[3] };
    if (mine) {
        scales[2] = 1.0f / (16.0f * (float)ow);
        scales[3] = 1.0f / (16.0f * (float)oh);
    }
    glUniform4fv(pc.sprite, 1, scales);
    glUniform4fv(pc.flip, 1, look->flip);
    glUniform4fv(pc.vary, 2, look->vary);
    glUniform4fv(pc.wobble, 1, look->wobble);
    /* second colour: 1 KB more, only for the effects that have one */
    if (look->vary[7] == 2.0f && (!pc.loaded || pc.look.vary[7] != 2.0f ||
                                  SDL_memcmp(pc.look.colour2, look->colour2, sizeof(look->colour2)))) {
        glUniform4fv(pc.colour2, NW_PCPTL_AGES, look->colour2[0]);
        SDL_memcpy(pc.look.colour2, look->colour2, sizeof(look->colour2));
        pc.look.vary[7] = 2.0f;
    }
    glUniform4fv(pc.head, 1, l->head);
    glUniform4uiv(pc.uv, 2, (const GLuint *)l->uv);
    /* the 2.5 KB of the look only when it changes: groups of one effect come one after the other */
    if (!pc.loaded || SDL_memcmp(pc.look.corner, look->corner, sizeof(look->corner)) ||
        SDL_memcmp(pc.look.colour, look->colour, sizeof(look->colour))) {
        glUniform4fv(pc.corner, NW_PCPTL_AGES * 6 / 4, look->corner[0]);
        glUniform4fv(pc.colour, NW_PCPTL_AGES, look->colour[0]);
        pc.look = *look;
        pc.loaded = true;
    }
    /* z a random first frame, w the image's coordinates on 16 bits (an image of its own, up to 4096 texels) */
    float rules[4] = { look->rules[0], 0.0f, look->own[2], mine ? 1.0f : 0.0f };
    glUniform4i(pc.texmode, texture != 0, texture && (mine || m->tex->tcc), texture && (mine || m->tex->rgba8), 0);
    if (mine) {
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        glBindTexture(GL_TEXTURE_2D, texture);
        glBindSampler(UNIT_TEX, look->own[1] != 0.0f ? pc.own_nearest : pc.own_linear);
        glActiveTexture(GL_TEXTURE0);
    } else if (texture) {
        glActiveTexture(GL_TEXTURE0 + UNIT_TEX);
        glBindTexture(GL_TEXTURE_2D, texture);
        if (nw_vu_particle_program(m->tex, &m->state) == NW_VU_PTL) {
            rules[1] = look->rules[0]; /* mode retail: the filter at full precision in the shader */
            /* The game's particle program: bilinear on the texture's first level, the texture repeating. */
            glBindSampler(UNIT_TEX, pc.sampler);
        } else {
            nw_pclit_sample(&m->state, tex->tex.nlevels);
        }
        glActiveTexture(GL_TEXTURE0);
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
    glUniform4fv(pc.rules, 1, rules);
    /* soft sprites: the frame's depth, and how a depth reads back as a distance (clip z = a w + b) */
    float soft[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    if (look->soft[0] > 0.0f && depth_copy()) {
        int k = 0;
        for (int j = 1; j < 3; j++) {
            k = SDL_fabsf(lv[j * 4 + 3]) > SDL_fabsf(lv[k * 4 + 3]) ? j : k;
        }
        float a = lv[k * 4 + 3] != 0.0f ? lv[k * 4 + 2] / lv[k * 4 + 3] : 0.0f;
        glUniform4f(pc.depthab, a, lv[14] - a * lv[15], 0.0f, 0.0f);
        soft[0] = look->soft[0];
        soft[2] = (float)depth.vp[0];
        soft[3] = (float)depth.vp[1];
        glActiveTexture(GL_TEXTURE0 + UNIT_DEPTH);
        glBindTexture(GL_TEXTURE_2D, depth.tex);
        glActiveTexture(GL_TEXTURE0);
    }
    glUniform4fv(pc.soft, 1, soft);
    /* the level's lights where the group is (its own copy of the look, made by the bridge each frame) */
    glUniform4fv(pc.lit, 1, look->lit);
    glUniform4fv(pc.trail, 1, look->trail);
    glUniform4fv(pc.repeat, 1, look->repeat);
    if (look->lit[0] > 0.0f) {
        _Static_assert(sizeof(look->lit_frame) + sizeof(look->lit_ambient) + sizeof(look->lit_dir) +
                               sizeof(look->lit_col) + sizeof(look->lit_point) + sizeof(look->lit_cone) ==
                           LIT_TEXELS * 16 &&
                       offsetof(NwPcPtl, lit_cone) + sizeof(look->lit_cone) ==
                           offsetof(NwPcPtl, lit_frame) + LIT_TEXELS * 16,
                       "the lights are one run of texels");
        if (!pc.lit_buf) {
            glGenBuffers(1, &pc.lit_buf);
            glGenTextures(1, &pc.lit_tex);
        }
        glBindBuffer(GL_TEXTURE_BUFFER, pc.lit_buf);
        glBufferData(GL_TEXTURE_BUFFER, LIT_TEXELS * 16, look->lit_frame, GL_STREAM_DRAW);
        glActiveTexture(GL_TEXTURE0 + UNIT_LIT);
        glBindTexture(GL_TEXTURE_BUFFER, pc.lit_tex);
        glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, pc.lit_buf);
        glActiveTexture(GL_TEXTURE0);
        glBindBuffer(GL_TEXTURE_BUFFER, 0);
    }
    /* trail: each particle's attributes held for its copies, the instance's place among them its copy */
    const GLuint copies = 1u + (GLuint)look->trail[0];
    if (copies > 1) {
        glVertexAttribDivisor(0, copies);
        glVertexAttribDivisor(1, copies);
    }
    static const GLenum ztst[4] = { GL_NEVER, GL_ALWAYS, GL_LEQUAL, GL_LESS };
    glDepthFunc(ztst[m->state.ztst & 3]);
    NwMtlPass pass[2];
    uint32_t n = nw_mtl_passes(&m->state, pass);
    for (uint32_t k = 0; k < n; k++) {
        glUniform4i(pc.atest, m->state.ate ? m->state.atst : 1, m->state.aref, pass[k].failed, 0);
        glColorMask(pass[k].rgb, pass[k].rgb, pass[k].rgb, pass[k].alpha && nw_pclit_alpha_on());
        glDepthMask(pass[k].z);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)c->count * copies);
    }
    if (copies > 1) {
        glVertexAttribDivisor(0, 1);
        glVertexAttribDivisor(1, 1);
    }
    glBindSampler(UNIT_TEX, 0); /* the unit's textures keep their own sampling for the other paths */
    return true;
}

void nw_pcptl_shutdown(void)
{
    if (pc.prog) {
        glDeleteProgram(pc.prog);
    }
    if (pc.sampler) {
        GLuint samplers[3] = { pc.sampler, pc.own_linear, pc.own_nearest };
        glDeleteSamplers(3, samplers);
    }
    if (pc.lit_buf) {
        glDeleteBuffers(1, &pc.lit_buf);
        glDeleteTextures(1, &pc.lit_tex);
    }
    SDL_zero(pc);
    /* the images stay, their GL textures made again by the next context */
    for (uint32_t i = 0; i < own.count; i++) {
        if (own.gl[i]) {
            glDeleteTextures(1, &own.gl[i]);
        }
    }
    SDL_free(own.gl);
    SDL_zero(own);
    if (depth.tex) {
        glDeleteFramebuffers(1, &depth.fbo);
        glDeleteTextures(1, &depth.tex);
    }
    SDL_zero(depth);
    depth.ok = true;
}
