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

typedef struct PostTarget {
    NwPcTarget target;
    int width, height;
} PostTarget;

static struct {
    GLuint vao, meter_program, exposure_program, bloom_program;
    GLint meter_source, meter_rect, exposure_source, previous, limits, reset;
    GLint bloom_source, bloom_exposure, bloom_rect, mode, params;
    PostTarget meter, ev[2], bloom[POST_LEVELS];
    bool failed, adapted;
    unsigned current;
    double clock;
    uint32_t generation;
} post;

/* Bound for drawing at its size; a new one is black (the exposure history starts from 0). */
static bool target(PostTarget *t, const char *role, int width, int height, bool scalar, bool mip)
{
    NwPcTargetDesc d = { .role = role, .width = width, .height = height,
                         .colour = scalar ? NW_PCF_R16F : NW_PCF_RGBA16F,
                         .encoding = scalar ? NW_PCE_DATA : NW_PCE_LINEAR, .filter = NW_PCFILTER_LINEAR,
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

static GLuint texture(const PostTarget *t)
{
    return nw_pctarget_colour(t->target);
}

static void bind(unsigned unit, GLuint texture)
{
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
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
#undef LOC
    return true;
}

void nw_postfx_reset(void) { post.adapted = false; }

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
        int width = (rect[2] + 1) / 2, height = (rect[3] + 1) / 2, levels = 0;
        glUseProgram(post.bloom_program);
        glUniform1i(post.bloom_source, 0);
        glUniform1i(post.bloom_exposure, 1);
        glUniform4f(post.params, exposure_bias, e->bloom_threshold, e->bloom_knee,
                    e->auto_exposure ? 1.0f : 0.0f);
        for (int i = 0; i < POST_LEVELS; i++) {
            if (!target(&post.bloom[i], "post_bloom", width, height, false, false))
                goto failed;
            int r[4] = {0, 0, i ? post.bloom[i - 1].width : rect[2], i ? post.bloom[i - 1].height : rect[3]};
            if (!i) {
                r[0] = rect[0];
                r[1] = rect[1];
            }
            bind(0, i ? texture(&post.bloom[i - 1]) : scene);
            bind(1, out.exposure); /* never sampled when auto exposure is off */
            glUniform4i(post.bloom_rect, r[0], r[1], r[2], r[3]);
            glUniform1i(post.mode, i ? 1 : 0);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            levels++;
            if (width == 1 && height == 1)
                break;
            width = (width + 1) / 2;
            height = (height + 1) / 2;
        }
        glEnable(GL_BLEND);
        glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        glUniform1i(post.mode, 2);
        for (int i = levels - 1; i > 0; i--) {
            PostTarget *to = &post.bloom[i - 1];
            glBindFramebuffer(GL_FRAMEBUFFER, nw_pctarget_fbo(to->target));
            glViewport(0, 0, to->width, to->height);
            bind(0, texture(&post.bloom[i]));
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        glDisable(GL_BLEND);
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
    PostTarget *targets[] = {&post.meter,    &post.ev[0],    &post.ev[1],    &post.bloom[0], &post.bloom[1],
                             &post.bloom[2], &post.bloom[3], &post.bloom[4], &post.bloom[5]};
    for (unsigned i = 0; i < SDL_arraysize(targets); i++) {
        nw_pctarget_free(&targets[i]->target);
    }
    nw_gl_colour_delete(post.meter_program);
    nw_gl_colour_delete(post.exposure_program);
    nw_gl_colour_delete(post.bloom_program);
    glDeleteVertexArrays(1, &post.vao);
    memset(&post, 0, sizeof(post));
}
