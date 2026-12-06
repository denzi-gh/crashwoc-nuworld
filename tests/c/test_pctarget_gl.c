/* The PC render targets (gfx/pctarget.c, docs/render-surfaces.md) on a real GL context: what a new target holds,
   resizing with and without its picture, the format change of an HDR toggle, multisampled draws and their resolve,
   shared depth, copies and their counts, the colour exchange of the tone pass, stale handles and refused
   allocations. No game data. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/pctarget.h"

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            fprintf(stderr, "pctarget-gl:%d: %s\n", __LINE__, #c);                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

#define GL_DEPTH_COMPONENT 0x1902

static const NwPcTarget NONE = { 0 };

static void pixel(NwPcTarget h, int x, int y, float out[4])
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, nw_pctarget_fbo(h));
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, out);
}

static float depth_at(NwPcTarget h, int x, int y)
{
    float z = -1.0f;
    glBindFramebuffer(GL_READ_FRAMEBUFFER, nw_pctarget_fbo(h));
    glReadPixels(x, y, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &z);
    return z;
}

static bool is(const float p[4], float r, float g, float b, float a)
{
    return fabsf(p[0] - r) < 0.004f && fabsf(p[1] - g) < 0.004f && fabsf(p[2] - b) < 0.004f && fabsf(p[3] - a) < 0.004f;
}

static void fill(NwPcTarget h, float r, float g, float b, float a)
{
    nw_pctarget_bind(h);
    const NwPcTargetDesc *d = nw_pctarget_desc(h);
    glViewport(0, 0, d->width, d->height);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(r, g, b, a);
    glClear(GL_COLOR_BUFFER_BIT);
}

static int run(void)
{
    float p[4];
    NwPcTargetStats stats;
    NwPcTargetDesc scene = { .role = "scene_colour", .width = 64, .height = 32, .colour = NW_PCF_RGBA8, .depth = true };
    CHECK(glGetError() == GL_NO_ERROR);

    /* refused: by the test switch, an empty extent, one past the GPU's limit, nothing to hold */
    NwPcTarget refused = NONE;
    NwPcTargetDesc bad = scene;
    bad.role = "refused_role";
    CHECK(!nw_pctarget_ensure(&refused, &bad, false) && !refused.slot && !nw_pctarget_valid(refused));
    bad.role = "empty";
    bad.width = 0;
    CHECK(!nw_pctarget_ensure(&refused, &bad, false) && !refused.slot);
    GLint limit = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    bad.role = "huge";
    bad.width = limit + 1;
    CHECK(!nw_pctarget_ensure(&refused, &bad, false) && !refused.slot);
    bad = scene;
    bad.role = "nothing";
    bad.colour = NW_PCF_NONE;
    bad.depth = false;
    CHECK(!nw_pctarget_ensure(&refused, &bad, false) && !refused.slot);
    CHECK(!nw_pctarget_colour(NONE) && !nw_pctarget_fbo(NONE) && !nw_pctarget_desc(NONE) && !nw_pctarget_epoch(NONE));
    CHECK(glGetError() == GL_NO_ERROR);

    /* new: black, opaque, depth far; the framebuffer bound before stays bound */
    NwPcTarget a = NONE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    CHECK(nw_pctarget_ensure(&a, &scene, false) && nw_pctarget_valid(a));
    GLint bound = -1;
    glGetIntegerv(0x8CA6, &bound);
    CHECK(bound == 0);
    CHECK(nw_pctarget_desc(a)->width == 64 && nw_pctarget_colour(a) && nw_pctarget_depth(a));
    CHECK(!nw_pctarget_linear(a) && !nw_pctarget_multisampled(a));
    pixel(a, 5, 5, p);
    CHECK(is(p, 0, 0, 0, 1) && fabsf(depth_at(a, 5, 5) - 1.0f) < 1e-6f);
    CHECK(glGetError() == GL_NO_ERROR);

    /* a draw moves its epoch; the same description changes nothing, the encoding included */
    uint32_t epoch = nw_pctarget_epoch(a);
    fill(a, 1, 0, 0, 1);
    CHECK(nw_pctarget_epoch(a) != epoch && nw_pctarget_current().slot == a.slot);
    NwPcTarget same = a;
    nw_pctarget_set_encoding(a, NW_PCE_LINEAR);
    CHECK(nw_pctarget_ensure(&a, &scene, false) && a.slot == same.slot && a.generation == same.generation);
    CHECK(nw_pctarget_linear(a));
    nw_pctarget_set_encoding(a, NW_PCE_DISPLAY);
    pixel(a, 5, 5, p);
    CHECK(is(p, 1, 0, 0, 1));
    CHECK(glGetError() == GL_NO_ERROR);

    /* copies: colour into a colour-only target, depth into a depth-only one, counted */
    nw_pctarget_frame(NULL);
    NwPcTarget copy = NONE, zcopy = NONE;
    NwPcTargetDesc colour_only = { .role = "scene_copy", .width = 64, .height = 32, .colour = NW_PCF_RGBA8 };
    NwPcTargetDesc depth_only = { .role = "scene_depth_copy", .width = 64, .height = 32, .depth = true };
    CHECK(nw_pctarget_ensure(&copy, &colour_only, false) && nw_pctarget_ensure(&zcopy, &depth_only, false));
    CHECK(nw_pctarget_colour(copy) && !nw_pctarget_depth(copy) && !nw_pctarget_colour(zcopy) && nw_pctarget_depth(zcopy));
    nw_pctarget_bind(a);
    glDepthMask(GL_TRUE);
    glClearDepth(0.25);
    glClear(GL_DEPTH_BUFFER_BIT);
    glClearDepth(1.0);
    CHECK(nw_pctarget_copy(copy, a, NULL, NULL, NW_PCT_COLOUR, false));
    CHECK(nw_pctarget_copy(zcopy, a, NULL, NULL, NW_PCT_DEPTH, false));
    glGetIntegerv(0x8CA6, &bound);
    CHECK((GLuint)bound == nw_pctarget_draw_fbo(a)); /* the current target's, bound again */
    pixel(copy, 60, 30, p);
    CHECK(is(p, 1, 0, 0, 1) && fabsf(depth_at(zcopy, 60, 30) - 0.25f) < 1e-4f);
    CHECK(!nw_pctarget_copy(copy, copy, NULL, NULL, NW_PCT_COLOUR, false) && !nw_pctarget_copy(copy, NONE, NULL, NULL, 1, false));
    nw_pctarget_frame(&stats);
    CHECK(stats.copies == 2 && stats.copy_bytes == 64 * 32 * 4 * 2 && stats.resolves == 0 && stats.targets == 3);
    CHECK(stats.bytes == 64 * 32 * 8 + 64 * 32 * 4 + 64 * 32 * 4 && stats.peak_bytes >= stats.bytes);
    nw_pctarget_frame(&stats);
    CHECK(stats.copies == 0 && stats.copy_bytes == 0);
    CHECK(glGetError() == GL_NO_ERROR);

    /* a part of the bound framebuffer, with the scissor set: the copy is whole */
    int from[4] = { 0, 0, 32, 16 }, to[4] = { 32, 16, 32, 16 };
    bool ok = false;
    fill(copy, 0, 0, 1, 1);
    nw_pctarget_bind(a);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, 1, 1);
    CHECK(nw_pctarget_grab(copy, from, to, NW_PCT_COLOUR, false, &ok) && ok);
    glDisable(GL_SCISSOR_TEST);
    pixel(copy, 40, 20, p);
    CHECK(is(p, 1, 0, 0, 1));
    pixel(copy, 5, 5, p);
    CHECK(is(p, 0, 0, 1, 1));
    CHECK(glGetError() == GL_NO_ERROR);

    /* a resize: with the picture (a scale change), without it (a new size) */
    NwPcTargetDesc bigger = scene;
    bigger.width = 128;
    bigger.height = 64;
    CHECK(nw_pctarget_ensure(&a, &bigger, true) && a.slot == same.slot && nw_pctarget_desc(a)->width == 128);
    pixel(a, 100, 50, p);
    CHECK(is(p, 1, 0, 0, 1));
    CHECK(nw_pctarget_ensure(&a, &scene, false));
    pixel(a, 5, 5, p);
    CHECK(is(p, 0, 0, 0, 1));
    CHECK(glGetError() == GL_NO_ERROR);

    /* the HDR toggle: another format, black again, values past 1 kept, linear as described */
    NwPcTargetDesc hdr = scene;
    hdr.colour = NW_PCF_RGBA16F;
    hdr.encoding = NW_PCE_LINEAR;
    CHECK(nw_pctarget_ensure(&a, &hdr, false) && nw_pctarget_linear(a));
    pixel(a, 5, 5, p);
    CHECK(is(p, 0, 0, 0, 1));
    fill(a, 4, 0.5f, 0, 1);
    pixel(a, 5, 5, p);
    CHECK(is(p, 4, 0.5f, 0, 1));
    CHECK(nw_pctarget_ensure(&a, &scene, false) && !nw_pctarget_linear(a));
    CHECK(glGetError() == GL_NO_ERROR);

    /* multisampled draws reach the texture at the resolve, once; a format change remakes the buffers */
    fill(a, 1, 0, 0, 1);
    nw_pctarget_frame(NULL);
    nw_pctarget_use(a, 4, NONE);
    CHECK(nw_pctarget_multisampled(a) && nw_pctarget_draw_fbo(a) != nw_pctarget_fbo(a));
    fill(a, 0, 1, 0, 1);
    pixel(a, 5, 5, p);
    CHECK(is(p, 1, 0, 0, 1));
    CHECK(nw_pctarget_copy(copy, a, NULL, NULL, NW_PCT_COLOUR, false)); /* a resolving copy leaves it owed */
    pixel(copy, 5, 5, p);
    CHECK(is(p, 0, 1, 0, 1));
    pixel(a, 5, 5, p);
    CHECK(is(p, 1, 0, 0, 1));
    nw_pctarget_resolve(a);
    nw_pctarget_resolve(a);
    pixel(a, 5, 5, p);
    CHECK(is(p, 0, 1, 0, 1));
    nw_pctarget_frame(&stats);
    CHECK(stats.resolves == 1 && stats.resolve_bytes == 64 * 32 * 8 && stats.copies == 1);
    CHECK(stats.bytes > 64 * 32 * 8 * 4);
    CHECK(nw_pctarget_ensure(&a, &hdr, false));
    nw_pctarget_use(a, 4, NONE);
    fill(a, 3, 0, 0, 1);
    nw_pctarget_resolve(a);
    pixel(a, 5, 5, p);
    CHECK(is(p, 3, 0, 0, 1));
    fill(a, 0, 0, 2, 1);
    nw_pctarget_trim(a); /* resolves what is owed first */
    CHECK(!nw_pctarget_multisampled(a) && nw_pctarget_draw_fbo(a) == nw_pctarget_fbo(a));
    pixel(a, 5, 5, p);
    CHECK(is(p, 0, 0, 2, 1));
    CHECK(nw_pctarget_ensure(&a, &scene, false));
    nw_pctarget_use(a, 0, NONE);
    CHECK(glGetError() == GL_NO_ERROR);

    /* shared depth: b's draws test and write a's */
    NwPcTarget b = NONE;
    NwPcTargetDesc other = scene;
    other.role = "legacy_surface";
    CHECK(nw_pctarget_ensure(&b, &other, false));
    nw_pctarget_use(b, 0, a);
    nw_pctarget_bind(b);
    glDepthMask(GL_TRUE);
    glClearDepth(0.5);
    glClear(GL_DEPTH_BUFFER_BIT);
    glClearDepth(1.0);
    CHECK(fabsf(depth_at(a, 3, 3) - 0.5f) < 1e-4f);
    nw_pctarget_use(b, 0, NONE);
    nw_pctarget_bind(b);
    glClear(GL_DEPTH_BUFFER_BIT);
    CHECK(fabsf(depth_at(a, 3, 3) - 0.5f) < 1e-4f && fabsf(depth_at(b, 3, 3) - 1.0f) < 1e-6f);
    CHECK(glGetError() == GL_NO_ERROR);

    /* the tone pass's exchange: no copy, each framebuffer shows the other's picture; refused across extents */
    fill(a, 1, 0, 0, 1);
    fill(copy, 0, 0, 1, 1);
    nw_pctarget_frame(NULL);
    unsigned was = nw_pctarget_colour(a);
    CHECK(nw_pctarget_swap_colour(a, copy) && nw_pctarget_colour(copy) == was && nw_pctarget_colour(a) != was);
    pixel(a, 5, 5, p);
    CHECK(is(p, 0, 0, 1, 1));
    pixel(copy, 5, 5, p);
    CHECK(is(p, 1, 0, 0, 1));
    nw_pctarget_frame(&stats);
    CHECK(stats.copies == 0);
    CHECK(nw_pctarget_ensure(&a, &bigger, false) && !nw_pctarget_swap_colour(a, copy) && !nw_pctarget_swap_colour(a, zcopy));
    CHECK(glGetError() == GL_NO_ERROR);

    /* a handle kept past its target's release finds nothing, the slot's next tenant included */
    NwPcTarget stale = b;
    nw_pctarget_free(&b);
    CHECK(!b.slot && !nw_pctarget_valid(stale) && !nw_pctarget_colour(stale));
    NwPcTarget next = NONE;
    CHECK(nw_pctarget_ensure(&next, &other, false) && next.slot == stale.slot && next.generation != stale.generation);
    CHECK(!nw_pctarget_valid(stale) && !nw_pctarget_copy(copy, stale, NULL, NULL, NW_PCT_COLOUR, false));
    nw_pctarget_bind(stale); /* nothing: the current target stays */
    CHECK(nw_pctarget_current().slot != stale.slot || nw_pctarget_current().generation != stale.generation);
    CHECK(glGetError() == GL_NO_ERROR);

    /* scalar targets with levels, as the meters use */
    NwPcTarget meter = NONE;
    NwPcTargetDesc scalar = { .role = "meter", .width = 16, .height = 16, .colour = NW_PCF_R16F, .encoding = NW_PCE_DATA,
                              .filter = NW_PCFILTER_LINEAR, .clamp = true, .levels = 4 };
    CHECK(nw_pctarget_ensure(&meter, &scalar, false));
    fill(meter, 7, 0, 0, 0);
    pixel(meter, 3, 3, p);
    CHECK(fabsf(p[0] - 7.0f) < 0.01f);

    nw_pctarget_shutdown();
    CHECK(!nw_pctarget_valid(a) && !nw_pctarget_valid(copy) && !nw_pctarget_valid(meter));
    CHECK(glGetError() == GL_NO_ERROR);
    return 0;
}

int main(void)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return 77;
    }
    SDL_setenv_unsafe("NUWORLD_TARGET_FAIL", "refused_role", 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *w = SDL_CreateWindow("render target test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = w ? SDL_GL_CreateContext(w) : NULL;
    if (!context || !nw_gl_load()) {
        return 77;
    }
    int result = run();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(w);
    SDL_Quit();
    if (!result) {
        printf("pctarget-gl: ok\n");
    }
    return result;
}
