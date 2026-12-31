#include "gfx/postfx.h"

#include <math.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/pcprog.h"
#include "gfx/pctarget.h"
#include "platform/log.h"

#define POST_LEVELS 6
#define POST_METER 128
#define GLOW_ROWS 360      /* the glow's picture: so high at most, whatever the frame, so it reaches as far at any size */
#define GLOW_STRENGTH 2.0f /* over the frame; the levels' average dims what is thin */
#define GLOW_WIDE 0.64f     /* u_wide: more than the bloom's half, for a halo that reaches */

typedef struct PostTarget {
    NwPcTarget target;
    int width, height;
} PostTarget;

static struct {
    GLuint vao, meter_program, exposure_program, bloom_program;
    GLint meter_source, meter_rect, exposure_source, previous, limits, reset;
    GLint bloom_source, bloom_exposure, bloom_rect, mode, params, wide;
    PostTarget meter, ev[2], bloom[POST_LEVELS], glow, glow_level[POST_LEVELS];
    bool failed, adapted;
    GLint bound, view[4];    /* the frame's, while the glow's is bound */
    unsigned current;
    double clock;
    uint32_t generation;
} post;

/* Bound for drawing at its size; a new one is black (the exposure history starts from 0). */
static bool target_as(PostTarget *t, const char *role, int width, int height, bool scalar, bool mip, bool depth)
{
    NwPcTargetDesc d = { .role = role, .width = width, .height = height,
                         .colour = scalar ? NW_PCF_R16F : NW_PCF_RGBA16F,
                         .depth = depth, .encoding = scalar ? NW_PCE_DATA : NW_PCE_LINEAR, .filter = NW_PCFILTER_LINEAR,
                         .clamp = true, .levels = mip ? 7 : 0,
                         .lifetime = width == 1 && height == 1 ? NW_PCL_PERSISTENT : NW_PCL_FRAME };
    if (!nw_pctarget_ensure(&t->target, &d, false)) {
        t->width = t->height = 0;
        return false;
    }
    t->width = width;
    t->height = height;
    glBindFramebuffer(GL_FRAMEBUFFER, nw_pctarget_fbo(t->target));
    glViewport(0, 0, width, height);
    return true;
}

static bool target(PostTarget *t, const char *role, int width, int height, bool scalar, bool mip)
{
    return target_as(t, role, width, height, scalar, mip, false);
}

static GLuint texture(const PostTarget *t)
{
    return nw_pctarget_colour(t->target);
}

static void bind(unsigned unit, GLuint texture)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

void nw_postfx_start(void)
{
    if (!post.vao && !post.failed) {
        nw_pc_program_raw_start("post.vert.glsl", "postmeter.frag.glsl");
        nw_pc_program_raw_start("post.vert.glsl", "postexposure.frag.glsl");
        nw_pc_program_raw_start("post.vert.glsl", "postbloom.frag.glsl");
    }
}

static bool initialize(void)
{
    if (post.failed)
        return false;
    if (post.vao)
        return true;
    post.meter_program = nw_pc_program_raw("post.vert.glsl", "postmeter.frag.glsl");
    post.exposure_program = nw_pc_program_raw("post.vert.glsl", "postexposure.frag.glsl");
    post.bloom_program = nw_pc_program_raw("post.vert.glsl", "postbloom.frag.glsl");
    if (!post.meter_program || !post.exposure_program || !post.bloom_program) {
        post.failed = true;
        return false;
    }
    glGenVertexArrays(1, &post.vao);
#define LOC(field, program, name) post.field = glGetUniformLocation(post.program, name)
    LOC(meter_source, meter_program, "u_source");
    LOC(meter_rect, meter_program, "u_rect");
    LOC(exposure_source, exposure_program, "u_source");
    LOC(previous, exposure_program, "u_previous");
    LOC(limits, exposure_program, "u_limits");
    LOC(reset, exposure_program, "u_reset");
    LOC(bloom_source, bloom_program, "u_source");
    LOC(bloom_exposure, bloom_program, "u_exposure");
    LOC(bloom_rect, bloom_program, "u_rect");
    LOC(mode, bloom_program, "u_mode");
    LOC(params, bloom_program, "u_params");
    LOC(wide, bloom_program, "u_wide");
#undef LOC
    return true;
}

void nw_postfx_reset(void) { post.adapted = false; }

/* source's rect halved again and again into levels, then gathered back into the first: wide and smooth. first: the mode
   of the first halving (0: only what is bright). The bloom's program is in use. */
static bool blur(PostTarget levels[POST_LEVELS], GLuint source, const int rect[4], int first, GLuint exposure)
{
    int width = (rect[2] + 1) / 2, height = (rect[3] + 1) / 2, n = 0;
    while (n < POST_LEVELS) {
        PostTarget *from = n ? &levels[n - 1] : NULL;
        if (!target(&levels[n], "post_bloom", width, height, false, false))
            return false;
        bind(0, from ? texture(from) : source);
        bind(1, exposure); /* never sampled when auto exposure is off */
        glUniform4i(post.bloom_rect, from ? 0 : rect[0], from ? 0 : rect[1], from ? from->width : rect[2],
                    from ? from->height : rect[3]);
        glUniform1i(post.mode, from ? 1 : first);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        n++;
        if (width == 1 && height == 1)
            break;
        width = (width + 1) / 2;
        height = (height + 1) / 2;
    }
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
    glUniform1i(post.mode, 2);
    while (--n > 0) {
        PostTarget *to = &levels[n - 1];
        glBindFramebuffer(GL_FRAMEBUFFER, nw_pctarget_fbo(to->target));
        glViewport(0, 0, to->width, to->height);
        bind(0, texture(&levels[n]));
        glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_BLEND);
    return true;
}

bool nw_postfx_glow_begin(void)
{
    if (!initialize())
        return false;
    glGetIntegerv(0x8CA6 /* GL_DRAW_FRAMEBUFFER_BINDING */, &post.bound);
    glGetIntegerv(0x0BA2 /* GL_VIEWPORT */, post.view);
    int height = SDL_min(post.view[3], GLOW_ROWS), width = post.view[3] > 0 ? post.view[2] * height / post.view[3] : 0;
    if (width <= 0)
        return false;
    if (!target_as(&post.glow, "post_glow", width, height, false, false, true)) {
        glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)post.bound);
        glViewport(post.view[0], post.view[1], post.view[2], post.view[3]);
        return false;
    }
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glEnable(GL_DEPTH_TEST);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    return true;
}

void nw_postfx_glow_end(bool linear)
{
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glBindVertexArray(post.vao);
    glUseProgram(post.bloom_program);
    glUniform1i(post.bloom_source, 0);
    glUniform1i(post.bloom_exposure, 1);
    glUniform4f(post.params, GLOW_STRENGTH, 0.0f, 0.0f, 0.0f);
    glUniform1f(post.wide, GLOW_WIDE);
    const int whole[4] = {0, 0, post.glow.width, post.glow.height};
    bool blurred = blur(post.glow_level, texture(&post.glow), whole, 1, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)post.bound);
    glViewport(post.view[0], post.view[1], post.view[2], post.view[3]);
    if (blurred) {
        /* On a display picture it takes up what is left to white: added flat, a bright part would clip. */
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(linear ? GL_ONE : GL_ONE_MINUS_DST_COLOR, GL_ONE, GL_ZERO, GL_ONE);
        bind(0, texture(&post.glow_level[0]));
        glUniform1i(post.mode, 3);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_BLEND);
    }
    glActiveTexture(GL_TEXTURE0);
}

NwHdrPostOutput nw_postfx_apply(unsigned scene, const int rect[4], const NwHdrEffects *e, float exposure_bias,
                                double clock, uint32_t generation, bool cut)
{
    NwHdrPostOutput out = {0};
    if (!e->auto_exposure && e->bloom_strength <= 0.0f) {
        nw_postfx_reset();
        return out;
    }
    if (!initialize() || rect[2] <= 0 || rect[3] <= 0)
        return out;
    glBindVertexArray(post.vao);
    if (e->auto_exposure) {
        bool reset = !post.adapted || post.generation != generation || cut || clock < post.clock ||
                     clock - post.clock > 1.0;
        float dt = (float)SDL_clamp(clock - post.clock, 0.0, 1.0);
        if (!target(&post.meter, "post_meter", POST_METER, POST_METER, true, true))
            goto failed;
        glUseProgram(post.meter_program);
        bind(0, scene);
        glUniform1i(post.meter_source, 0);
        glUniform4i(post.meter_rect, rect[0], rect[1], rect[2], rect[3]);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        /* Unbind the metering framebuffer before reducing its logarithmic luminance. */
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        bind(0, texture(&post.meter));
        glGenerateMipmap(GL_TEXTURE_2D);
        for (int i = 0; i < 2; i++)
            if (!target(&post.ev[i], "post_exposure", 1, 1, true, false))
                goto failed;
        unsigned next = post.current ^ 1u;
        glBindFramebuffer(GL_FRAMEBUFFER, nw_pctarget_fbo(post.ev[next].target));
        glViewport(0, 0, 1, 1);
        glUseProgram(post.exposure_program);
        bind(0, texture(&post.meter));
        bind(1, texture(&post.ev[post.current]));
        glUniform1i(post.exposure_source, 0);
        glUniform1i(post.previous, 1);
        glUniform1i(post.reset, reset);
        glUniform4f(post.limits, e->exposure_key, e->exposure_min, e->exposure_max,
                    1.0f - expf(-e->exposure_speed * dt));
        glDrawArrays(GL_TRIANGLES, 0, 3);
        post.current = next;
        post.adapted = true;
        post.clock = clock;
        post.generation = generation;
        out.exposure = texture(&post.ev[next]);
        out.mask |= 2;
    } else {
        post.adapted = false;
    }
    if (e->bloom_strength > 0.0f) {
        glUseProgram(post.bloom_program);
        glUniform1i(post.bloom_source, 0);
        glUniform1i(post.bloom_exposure, 1);
        glUniform4f(post.params, exposure_bias, e->bloom_threshold, e->bloom_knee,
                    e->auto_exposure ? 1.0f : 0.0f);
        glUniform1f(post.wide, 0.5f);
        if (!blur(post.bloom, scene, rect, 0, out.exposure))
            goto failed;
        out.bloom = texture(&post.bloom[0]);
        out.mask |= 1;
    }
    glActiveTexture(GL_TEXTURE0);
    return out;
failed:
    glDisable(GL_BLEND);
    glActiveTexture(GL_TEXTURE0);
    post.failed = true;
    post.adapted = false;
    nw_log_warn(NW_LOG_GFX, "HDR effects disabled: an effect framebuffer is incomplete");
    return (NwHdrPostOutput){0};
}

void nw_postfx_shutdown(void)
{
    PostTarget *targets[] = {&post.meter, &post.ev[0], &post.ev[1], &post.glow};
    for (unsigned i = 0; i < SDL_arraysize(targets); i++) {
        nw_pctarget_free(&targets[i]->target);
    }
    for (unsigned i = 0; i < POST_LEVELS; i++) {
        nw_pctarget_free(&post.bloom[i].target);
        nw_pctarget_free(&post.glow_level[i].target);
    }
    nw_gl_colour_delete(post.meter_program);
    nw_gl_colour_delete(post.exposure_program);
    nw_gl_colour_delete(post.bloom_program);
    glDeleteVertexArrays(1, &post.vao);
    memset(&post, 0, sizeof(post));
}
