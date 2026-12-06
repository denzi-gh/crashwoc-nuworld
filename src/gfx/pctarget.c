#include "gfx/pctarget.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "platform/log.h"

#define TARGETS 384
#define ROLES 24
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_R16F
#define GL_R16F 0x822D
#endif
#ifndef GL_RED
#define GL_RED 0x1903
#endif
#define BINDING_2D 0x8069
#define ACTIVE_UNIT 0x84E0
#define DRAW_BINDING 0x8CA6

typedef struct Target {
    NwPcTargetDesc d;
    bool used;
    uint16_t generation;
    GLuint tex, depth, fbo;
    GLuint ms_fbo, ms_col, ms_depth; /* where the draws go while ms, resolved into tex and depth before a read */
    int ms_w, ms_h, ms_samples;
    NwPcFormat ms_format;
    bool ms;
    bool dirty; /* ms_fbo holds draws tex and depth lack */
    bool linear;
    uint32_t epoch;
    uint64_t bytes, ms_bytes;
} Target;

typedef struct Role {
    const char *name;
    uint64_t copies, copy_bytes;
    uint64_t binds, reads; /* times it was bound for drawing, and sampled by a draw */
    bool failed;           /* its failure is logged */
} Role;

static struct {
    Target slot[TARGETS];
    NwPcTarget current;
    NwPcTargetStats frame; /* since nw_pctarget_frame */
    uint64_t bytes, peak;
    uint32_t targets, most;
    Role role[ROLES];
    uint32_t nroles;
    uint64_t frames, copies, resolves, copy_bytes, resolve_bytes;
    const char *fail;
    bool fail_read;
} pct;

static Target *find(NwPcTarget h)
{
    if (!h.slot || h.slot > TARGETS) {
        return NULL;
    }
    Target *t = &pct.slot[h.slot - 1];
    return t->used && t->generation == h.generation ? t : NULL;
}

static Role *role(const char *name)
{
    name = name ? name : "unnamed";
    for (uint32_t i = 0; i < pct.nroles; i++) {
        if (pct.role[i].name == name || strcmp(pct.role[i].name, name) == 0) {
            return &pct.role[i];
        }
    }
    if (pct.nroles == ROLES) {
        return &pct.role[ROLES - 1];
    }
    pct.role[pct.nroles] = (Role){ .name = name };
    return &pct.role[pct.nroles++];
}

static bool fail(const NwPcTargetDesc *d, const char *why)
{
    Role *r = role(d->role);
    if (!r->failed) {
        r->failed = true;
        nw_log_error(NW_LOG_GFX, "render target %s (%d x %d): %s", r->name, d->width, d->height, why);
    }
    return false;
}

static int pixel_bytes(NwPcFormat f)
{
    switch (f) {
    case NW_PCF_RGBA8: return 4;
    case NW_PCF_RGBA16F: return 8;
    case NW_PCF_R8: return 1;
    case NW_PCF_R16F: return 2;
    default: return 0;
    }
}

static GLint internal(NwPcFormat f)
{
    switch (f) {
    case NW_PCF_RGBA16F: return GL_RGBA16F;
    case NW_PCF_R8: return GL_R8;
    case NW_PCF_R16F: return GL_R16F;
    default: return GL_RGBA8;
    }
}

static uint64_t storage_bytes(const NwPcTargetDesc *d)
{
    uint64_t pixels = (uint64_t)d->width * (uint64_t)d->height;
    uint64_t colour = pixels * (uint64_t)pixel_bytes(d->colour);
    if (d->levels > 0) {
        colour += colour / 3; /* the levels below add a third, near enough */
    }
    return colour + (d->depth ? pixels * 4 : 0);
}

static void account(Target *t, uint64_t bytes, uint64_t ms_bytes)
{
    pct.bytes += bytes + ms_bytes;
    pct.bytes -= t->bytes + t->ms_bytes;
    t->bytes = bytes;
    t->ms_bytes = ms_bytes;
    pct.peak = SDL_max(pct.peak, pct.bytes);
}

static GLuint draw_fbo(const Target *t)
{
    return t->ms ? t->ms_fbo : t->fbo;
}

static void rebind_current(void)
{
    Target *c = find(pct.current);
    glBindFramebuffer(GL_FRAMEBUFFER, c ? draw_fbo(c) : 0);
}

static void resolve(Target *t)
{
    if (!t->dirty) {
        return;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, t->ms_fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo);
    glBlitFramebuffer(0, 0, t->d.width, t->d.height, 0, 0, t->d.width, t->d.height,
                      GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
    t->dirty = false;
    pct.frame.resolves++;
    pct.frame.resolve_bytes += (uint64_t)t->d.width * (uint64_t)t->d.height * (uint64_t)(pixel_bytes(t->d.colour) + 4);
    rebind_current();
}

static void ms_free(Target *t)
{
    glDeleteFramebuffers(1, &t->ms_fbo);
    glDeleteRenderbuffers(1, &t->ms_col);
    glDeleteRenderbuffers(1, &t->ms_depth);
    t->ms_fbo = t->ms_col = t->ms_depth = 0;
    t->ms_w = t->ms_h = t->ms_samples = 0;
    account(t, t->bytes, 0);
}

static void objects_free(GLuint *fbo, GLuint *tex, GLuint *depth)
{
    glDeleteFramebuffers(1, fbo);
    glDeleteTextures(1, tex);
    glDeleteTextures(1, depth);
    *fbo = *tex = *depth = 0;
}

static bool same_storage(const NwPcTargetDesc *a, const NwPcTargetDesc *b)
{
    return a->width == b->width && a->height == b->height && a->colour == b->colour && a->depth == b->depth &&
           a->filter == b->filter && a->clamp == b->clamp && a->levels == b->levels;
}

bool nw_pctarget_valid(NwPcTarget h)
{
    return find(h) != NULL;
}

const NwPcTargetDesc *nw_pctarget_desc(NwPcTarget h)
{
    Target *t = find(h);
    return t ? &t->d : NULL;
}

static void release(Target *t)
{
    account(t, 0, 0);
    objects_free(&t->fbo, &t->tex, &t->depth);
    glDeleteFramebuffers(1, &t->ms_fbo);
    glDeleteRenderbuffers(1, &t->ms_col);
    glDeleteRenderbuffers(1, &t->ms_depth);
    uint16_t generation = (uint16_t)(t->generation + 1);
    memset(t, 0, sizeof(*t));
    t->generation = generation ? generation : 1;
    pct.targets--;
}

void nw_pctarget_free(NwPcTarget *h)
{
    Target *t = find(*h);
    if (t) {
        if (pct.current.slot == h->slot) {
            pct.current = (NwPcTarget){ 0 };
        }
        release(t);
    }
    *h = (NwPcTarget){ 0 };
}

static void filter(const NwPcTargetDesc *d)
{
    GLint min = d->filter == NW_PCFILTER_MIPMAP   ? GL_LINEAR_MIPMAP_LINEAR
                : d->filter == NW_PCFILTER_LINEAR ? GL_LINEAR
                                                  : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, d->filter == NW_PCFILTER_NEAREST ? GL_NEAREST : GL_LINEAR);
    if (d->clamp) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
}

bool nw_pctarget_ensure(NwPcTarget *h, const NwPcTargetDesc *d, bool keep)
{
    Target *t = find(*h);
    if (t && same_storage(&t->d, d)) {
        NwPcEncoding encoding = t->d.encoding; /* its owner's to change, as the picture's meaning does */
        t->d = *d;
        t->d.encoding = encoding;
        return true;
    }
    if (!pct.fail_read) {
        pct.fail_read = true;
        pct.fail = SDL_getenv("NUWORLD_TARGET_FAIL"); /* a role refused, to see what its consumers do without it */
    }
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    const char *why = pct.fail && d->role && strcmp(pct.fail, d->role) == 0 ? "refused by NUWORLD_TARGET_FAIL"
                      : d->width <= 0 || d->height <= 0                     ? "an empty extent"
                      : d->width > limit || d->height > limit               ? "larger than the GPU's textures"
                      : d->colour == NW_PCF_NONE && !d->depth               ? "neither colour nor depth"
                                                                            : NULL;
    if (!why && !t) {
        uint32_t i = 0;
        while (i < TARGETS && pct.slot[i].used) {
            i++;
        }
        if (i == TARGETS) {
            why = "no slot left";
        } else {
            t = &pct.slot[i];
            t->used = true;
            t->generation = t->generation ? t->generation : 1;
            *h = (NwPcTarget){ (uint16_t)(i + 1), t->generation };
            pct.targets++;
            pct.most = SDL_max(pct.most, pct.targets);
        }
    }
    if (why) {
        nw_pctarget_free(h);
        return fail(d, why);
    }
    GLint bound = 0, unit = 0, texture = 0;
    glGetIntegerv(DRAW_BINDING, &bound);
    glGetIntegerv(ACTIVE_UNIT, &unit);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(BINDING_2D, &texture);
    if (t->fbo) {
        resolve(t);
    }
    if (t->ms_fbo && t->d.colour != d->colour) {
        if ((GLuint)bound == t->ms_fbo) {
            bound = -1; /* its own, about to go: its framebuffer is bound in its place */
        }
        ms_free(t); /* of the old format: the next use makes them again */
        t->ms = false;
    }
    GLuint old_fbo = 0, old_tex = 0, old_depth = 0;
    int old_w = t->d.width, old_h = t->d.height;
    keep = keep && t->fbo && t->tex && d->colour != NW_PCF_NONE;
    if (keep) {
        old_fbo = t->fbo;
        old_tex = t->tex;
        old_depth = t->depth;
        t->fbo = t->tex = t->depth = 0;
    }
    if (!t->fbo) {
        glGenFramebuffers(1, &t->fbo);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    if (d->colour != NW_PCF_NONE) {
        if (!t->tex) {
            glGenTextures(1, &t->tex);
        }
        bool scalar = d->colour == NW_PCF_R8 || d->colour == NW_PCF_R16F;
        glBindTexture(GL_TEXTURE_2D, t->tex);
        filter(d);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, d->levels);
        glTexImage2D(GL_TEXTURE_2D, 0, internal(d->colour), d->width, d->height, 0, scalar ? GL_RED : GL_RGBA, GL_FLOAT,
                     NULL);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
    } else {
        glDeleteTextures(1, &t->tex);
        t->tex = 0;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, 0, 0);
    }
    glDrawBuffer(d->colour != NW_PCF_NONE ? GL_COLOR_ATTACHMENT0 : GL_NONE);
    glReadBuffer(d->colour != NW_PCF_NONE ? GL_COLOR_ATTACHMENT0 : GL_NONE);
    if (d->depth) {
        if (!t->depth) {
            glGenTextures(1, &t->depth);
        }
        glBindTexture(GL_TEXTURE_2D, t->depth);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
        if (d->clamp) {
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH24_STENCIL8, d->width, d->height, 0, GL_DEPTH_STENCIL,
                     GL_UNSIGNED_INT_24_8, NULL);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, t->depth, 0);
    } else {
        glDeleteTextures(1, &t->depth);
        t->depth = 0;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
    }
    bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (complete) {
        t->d = *d;
        t->linear = d->encoding == NW_PCE_LINEAR;
        t->dirty = false;
        t->epoch++;
        account(t, storage_bytes(d), t->ms_bytes);
        pct.frame.allocations++;
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        glDepthMask(GL_TRUE);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear((d->colour != NW_PCF_NONE ? GL_COLOR_BUFFER_BIT : 0) |
                (d->depth ? GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT : 0));
        if (keep) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, old_fbo);
            glBlitFramebuffer(0, 0, old_w, old_h, 0, 0, d->width, d->height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
        }
    }
    if (keep) {
        if ((GLuint)bound == old_fbo) {
            bound = -1; /* it was bound itself: its new framebuffer is, not a name that is gone */
        }
        objects_free(&old_fbo, &old_tex, &old_depth);
    }
    glBindTexture(GL_TEXTURE_2D, (GLuint)texture);
    glActiveTexture((GLenum)unit);
    glBindFramebuffer(GL_FRAMEBUFFER, bound < 0 ? t->fbo : (GLuint)bound);
    if (!complete) {
        nw_pctarget_free(h);
        return fail(d, "its framebuffer is incomplete");
    }
    return true;
}

void nw_pctarget_use(NwPcTarget h, int samples, NwPcTarget depth_of)
{
    Target *t = find(h), *o = find(depth_of);
    if (!t) {
        return;
    }
    if (samples > 1) {
        if (!t->ms_fbo) {
            glGenFramebuffers(1, &t->ms_fbo);
            glGenRenderbuffers(1, &t->ms_col);
            glGenRenderbuffers(1, &t->ms_depth);
        }
        glBindFramebuffer(GL_FRAMEBUFFER, t->ms_fbo);
        if (t->ms_w != t->d.width || t->ms_h != t->d.height || t->ms_samples != samples ||
            t->ms_format != t->d.colour) {
            glBindRenderbuffer(GL_RENDERBUFFER, t->ms_col);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, (GLenum)internal(t->d.colour), t->d.width,
                                             t->d.height);
            glBindRenderbuffer(GL_RENDERBUFFER, t->ms_depth);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, t->d.width, t->d.height);
            glBindRenderbuffer(GL_RENDERBUFFER, 0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t->ms_col);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->ms_depth);
            t->ms_w = t->d.width;
            t->ms_h = t->d.height;
            t->ms_samples = samples;
            t->ms_format = t->d.colour;
            t->dirty = false;
            account(t, t->bytes,
                    (uint64_t)t->d.width * (uint64_t)t->d.height * (uint64_t)samples *
                        (uint64_t)(pixel_bytes(t->d.colour) + 4));
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);
            glStencilMask(0xFF);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        }
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                  o && o->ms_depth ? o->ms_depth : t->ms_depth);
        t->ms = true;
        return;
    }
    resolve(t);
    if (o) {
        resolve(o);
    }
    t->ms = false;
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    if (t->depth || o) {
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, o ? o->depth : t->depth, 0);
    }
}

void nw_pctarget_trim(NwPcTarget h)
{
    Target *t = find(h);
    if (t && t->ms_fbo) {
        resolve(t);
        t->ms = false;
        ms_free(t);
        if (t == find(pct.current)) {
            rebind_current(); /* the framebuffer deleted was the one bound */
        }
    }
}

bool nw_pctarget_multisampled(NwPcTarget h)
{
    Target *t = find(h);
    return t && t->ms;
}

void nw_pctarget_bind(NwPcTarget h)
{
    Target *t = find(h);
    if (!t) {
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, draw_fbo(t));
    t->dirty |= t->ms;
    t->epoch++;
    role(t->d.role)->binds++;
    pct.current = h;
}

NwPcTarget nw_pctarget_current(void)
{
    return find(pct.current) ? pct.current : (NwPcTarget){ 0 };
}

void nw_pctarget_wrote(NwPcTarget h)
{
    Target *t = find(h);
    if (t) {
        t->epoch++;
    }
}

void nw_pctarget_sampled(NwPcTarget h)
{
    Target *t = find(h);
    if (t) {
        role(t->d.role)->reads++;
    }
}

uint32_t nw_pctarget_epoch(NwPcTarget h)
{
    Target *t = find(h);
    return t ? t->epoch : 0;
}

void nw_pctarget_resolve(NwPcTarget h)
{
    Target *t = find(h);
    if (t) {
        resolve(t);
    }
}

unsigned nw_pctarget_colour(NwPcTarget h)
{
    Target *t = find(h);
    return t ? t->tex : 0;
}

unsigned nw_pctarget_depth(NwPcTarget h)
{
    Target *t = find(h);
    return t ? t->depth : 0;
}

unsigned nw_pctarget_fbo(NwPcTarget h)
{
    Target *t = find(h);
    return t ? t->fbo : 0;
}

unsigned nw_pctarget_draw_fbo(NwPcTarget h)
{
    Target *t = find(h);
    return t ? draw_fbo(t) : 0;
}

bool nw_pctarget_linear(NwPcTarget h)
{
    Target *t = find(h);
    return t && t->linear;
}

void nw_pctarget_set_encoding(NwPcTarget h, NwPcEncoding e)
{
    Target *t = find(h);
    if (t) {
        t->d.encoding = e;
        t->linear = e == NW_PCE_LINEAR;
    }
}

static void whole(const Target *t, const int in[4], int out[4])
{
    if (in) {
        memcpy(out, in, 4 * sizeof(int));
    } else {
        out[0] = out[1] = 0;
        out[2] = t->d.width;
        out[3] = t->d.height;
    }
}

/* From the framebuffer bound for reading into d's. */
static void blit(Target *d, const int from[4], const int to[4], unsigned bits, bool smooth)
{
    GLbitfield mask = (bits & NW_PCT_COLOUR && d->tex ? GL_COLOR_BUFFER_BIT : 0) |
                      (bits & NW_PCT_DEPTH && d->depth ? GL_DEPTH_BUFFER_BIT : 0) |
                      (bits & NW_PCT_STENCIL && d->depth ? GL_STENCIL_BUFFER_BIT : 0);
    GLint scissor = 0;
    glGetIntegerv(GL_SCISSOR_TEST, &scissor);
    if (scissor) {
        glDisable(GL_SCISSOR_TEST);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, d->fbo);
    glBlitFramebuffer(from[0], from[1], from[0] + from[2], from[1] + from[3], to[0], to[1], to[0] + to[2],
                      to[1] + to[3], mask, smooth && mask == GL_COLOR_BUFFER_BIT ? GL_LINEAR : GL_NEAREST);
    if (scissor) {
        glEnable(GL_SCISSOR_TEST);
    }
    uint64_t bytes = (uint64_t)to[2] * (uint64_t)to[3] *
                     (uint64_t)((mask & GL_COLOR_BUFFER_BIT ? pixel_bytes(d->d.colour) : 0) +
                                (mask & (GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT) ? 4 : 0));
    Role *r = role(d->d.role);
    r->copies++;
    r->copy_bytes += bytes;
    pct.frame.copies++;
    pct.frame.copy_bytes += bytes;
    d->epoch++;
}

bool nw_pctarget_copy(NwPcTarget dst, NwPcTarget src, const int from[4], const int to[4], unsigned bits, bool smooth)
{
    Target *d = find(dst), *s = find(src);
    if (!d || !s || d == s) {
        return false;
    }
    int f[4], t[4];
    whole(s, from, f);
    whole(d, to, t);
    if (s->dirty && (f[2] != t[2] || f[3] != t[3])) {
        resolve(s); /* a scaling copy does not read multisampled buffers */
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s->dirty ? s->ms_fbo : s->fbo);
    blit(d, f, t, bits, smooth);
    rebind_current();
    return true;
}

bool nw_pctarget_grab(NwPcTarget dst, const int from[4], const int to[4], unsigned bits, bool smooth, bool *ok)
{
    Target *d = find(dst);
    if (!d || !from) {
        return false;
    }
    int t[4];
    whole(d, to, t);
    GLint bound = 0;
    glGetIntegerv(DRAW_BINDING, &bound);
    if (ok) {
        while (glGetError() != GL_NO_ERROR) {
        }
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)bound);
    blit(d, from, t, bits, smooth);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)bound);
    if (ok) {
        *ok = glGetError() == GL_NO_ERROR;
    }
    return true;
}

bool nw_pctarget_swap_colour(NwPcTarget a, NwPcTarget b)
{
    Target *x = find(a), *y = find(b);
    if (!x || !y || x == y || !x->tex || !y->tex || x->d.width != y->d.width || x->d.height != y->d.height ||
        x->d.colour != y->d.colour) {
        return false;
    }
    GLuint tex = x->tex;
    x->tex = y->tex;
    y->tex = tex;
    glBindFramebuffer(GL_FRAMEBUFFER, x->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, x->tex, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, y->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, y->tex, 0);
    x->epoch++;
    y->epoch++;
    rebind_current();
    return true;
}

void nw_pctarget_frame(NwPcTargetStats *out)
{
    pct.frame.bytes = pct.bytes;
    pct.frame.peak_bytes = pct.peak;
    pct.frame.targets = pct.targets;
    if (out) {
        *out = pct.frame;
    }
    pct.frames++;
    pct.copies += pct.frame.copies;
    pct.resolves += pct.frame.resolves;
    pct.copy_bytes += pct.frame.copy_bytes;
    pct.resolve_bytes += pct.frame.resolve_bytes;
    pct.frame = (NwPcTargetStats){ 0 };
}

void nw_pctarget_shutdown(void)
{
    const char *report = SDL_getenv("NUWORLD_TARGET_STATS"); /* the run's totals, logged as it ends */
    if (report && *report && strcmp(report, "0") != 0 && pct.frames) {
        double frames = (double)pct.frames;
        nw_log_info(NW_LOG_GFX,
                    "render targets: %llu frames, %.3f copies and %.1f KiB copied a frame, %.3f resolves and %.1f KiB "
                    "resolved a frame, %.1f MiB at most, %u targets at most",
                    (unsigned long long)pct.frames, (double)pct.copies / frames,
                    (double)pct.copy_bytes / frames / 1024.0, (double)pct.resolves / frames,
                    (double)pct.resolve_bytes / frames / 1024.0, (double)pct.peak / 1048576.0, pct.most);
        for (uint32_t i = 0; i < pct.nroles; i++) {
            const Role *r = &pct.role[i];
            if (r->copies || r->binds || r->reads) {
                nw_log_info(NW_LOG_GFX,
                            "render targets: %s a frame: %.3f copies into it (%.1f KiB), bound %.3f times, sampled "
                            "%.3f times",
                            r->name, (double)r->copies / frames, (double)r->copy_bytes / frames / 1024.0,
                            (double)r->binds / frames, (double)r->reads / frames);
            }
        }
    }
    for (uint32_t i = 0; i < TARGETS; i++) {
        if (pct.slot[i].used) {
            release(&pct.slot[i]);
        }
    }
    memset(&pct, 0, sizeof(pct));
}
