/* The level sky's and fog's GPU passes (gfx/pcsky.c, docs/formats/sky.md) against the pure formulas of
   port/skypc: where each pixel's ray points, the gradient, the sun's disc and halo, what the depth buffer keeps
   the sky off, and both fog models in linear light and in display values. No game data. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/pcsky.h"
#include "port/skypc/nuskypc.h"

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            fprintf(stderr, "pcsky-gl:%d: %s\n", __LINE__, #c);                                              \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

enum { W = 256, H = 128 };
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_COMPONENT 0x1902

static GLuint fbo, colour, depth, flat_fbo;
static float lv[16];
static const float SX = 1.0f, SY = 2.0f, NEAR = 0.5f, FAR = 200.0f;

/* The camera at the origin looking along +Z, X right, Y up: clip = lv * world, column-major. */
static void camera(void)
{
    memset(lv, 0, sizeof(lv));
    lv[0] = SX;
    lv[5] = SY;
    lv[10] = (FAR + NEAR) / (FAR - NEAR);
    lv[11] = 1.0f;
    lv[14] = -2.0f * FAR * NEAR / (FAR - NEAR);
}

/* The unit ray of a pixel's centre in the world. */
static void ray(int x, int y, float d[3])
{
    float nx = ((float)x + 0.5f) / W * 2.0f - 1.0f, ny = ((float)y + 0.5f) / H * 2.0f - 1.0f;
    d[0] = nx / SX;
    d[1] = ny / SY;
    d[2] = 1.0f;
    float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int k = 0; k < 3; k++) {
        d[k] /= l;
    }
}

/* The depth buffer's value of a view depth z under lv. */
static float depth_of(float z)
{
    return 0.5f * ((lv[10] * z + lv[14]) / z) + 0.5f;
}

static void target(bool linear)
{
    glBindTexture(GL_TEXTURE_2D, colour);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, W, H, 0, GL_RGBA, GL_FLOAT, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, W, H);
    nw_gl_colour_linear(linear);
}

/* The target in display colours as an 8-bit frame holds them, until the next target(). */
static void target_bytes(void)
{
    target(false);
    glBindTexture(GL_TEXTURE_2D, colour);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, W, H, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
}

static void clear(float r, float g, float b, float z)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(r, g, b, 0.25f);
    glClearDepth(z);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

static void pixel(int x, int y, float out[4])
{
    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_FLOAT, out);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
}

static bool near3(const float a[3], const float b[3], float tolerance)
{
    return fabsf(a[0] - b[0]) <= tolerance && fabsf(a[1] - b[1]) <= tolerance && fabsf(a[2] - b[2]) <= tolerance;
}

static int sky_tests(void)
{
    NUSKYPCSTATE_s s = { .gradient = true, .power = 0.6f };
    const float zenith[3] = { 0.12f, 0.32f, 0.70f }, horizon[3] = { 0.65f, 0.76f, 0.90f },
                ground[3] = { 0.18f, 0.12f, 0.08f };
    for (int k = 0; k < 3; k++) {
        s.zenith[k] = NuSkyPCDecode(zenith[k]);
        s.horizon[k] = NuSkyPCDecode(horizon[k]);
        s.ground[k] = NuSkyPCDecode(ground[k]);
    }
    NwPcSky sky = { .on = true, .power = s.power };
    memcpy(sky.zenith, s.zenith, sizeof(sky.zenith));
    memcpy(sky.horizon, s.horizon, sizeof(sky.horizon));
    memcpy(sky.ground, s.ground, sizeof(sky.ground));

    /* Linear light: each pixel is the gradient along its own ray, above and below the horizon. */
    target(true);
    clear(1.0f, 0.0f, 1.0f, 1.0f);
    nw_pcsky_draw(&sky, lv);
    static const int at[][2] = { { 128, 64 }, { 128, 120 }, { 128, 4 }, { 10, 100 }, { 250, 30 }, { 40, 64 } };
    for (size_t i = 0; i < SDL_arraysize(at); i++) {
        float d[3], want[3], got[4];
        ray(at[i][0], at[i][1], d);
        NuSkyPCBackground(&s, d, want);
        pixel(at[i][0], at[i][1], got);
        CHECK(near3(got, want, 2e-3f));
        CHECK(got[3] == 0.25f); /* the target's alpha is the game's */
    }

    /* Never over what has drawn: the left half holds a depth, and keeps its colour. */
    clear(1.0f, 0.0f, 1.0f, 1.0f);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, W / 2, H);
    glClearDepth(depth_of(40.0f));
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    nw_pcsky_draw(&sky, lv);
    float got[4], d[3], want[3];
    pixel(20, 64, got);
    CHECK(got[0] == 1.0f && got[1] == 0.0f && got[2] == 1.0f);
    pixel(200, 64, got);
    CHECK(got[0] != 1.0f);
    /* It wrote no depth. */
    float z;
    glReadPixels(200, 64, 1, 1, GL_DEPTH_COMPONENT, GL_FLOAT, &z);
    CHECK(z == 1.0f);

    /* The sun: at the pixel its direction points to, the lights' colour; its halo at two radii; nothing of it past
       four. One direction for the disc and the lights. */
    float sun_dir[3];
    ray(180, 90, sun_dir);
    float azimuth, elevation, back[3];
    NuSkyPCSunAngles(sun_dir, &azimuth, &elevation);
    NuSkyPCSunDirection(azimuth, elevation, back);
    CHECK(near3(back, sun_dir, 1e-5f));
    sky.sun = true;
    memcpy(sky.sun_dir, sun_dir, sizeof(sun_dir));
    sky.sun_col[0] = 2.0f, sky.sun_col[1] = 1.0f, sky.sun_col[2] = 0.5f; /* the lights' units: display values */
    sky.sun_radius = 0.04f;
    sky.sun_glow = 0.5f;
    s.sun = true;
    s.diameter = 2.0f * sky.sun_radius * (180.0f / 3.14159265f);
    s.glow = sky.sun_glow;
    clear(1.0f, 0.0f, 1.0f, 1.0f);
    nw_pcsky_draw(&sky, lv);
    /* 2 0 0 is twice 1 0 0 (pctone.glsl): the excess past 1 stays linear. */
    const float sun_linear[3] = { 2.0f, powf(0.5f, 2.2f) * 2.0f, powf(0.25f, 2.2f) * 2.0f };
    pixel(180, 90, got);
    CHECK(near3(got, sun_linear, 2e-3f));
    int inside = 0, halo = 0, outside = 0;
    for (int y = 0; y < H; y += 3) {
        for (int x = 0; x < W; x += 3) {
            ray(x, y, d);
            float angle = acosf(fminf(d[0] * sun_dir[0] + d[1] * sun_dir[1] + d[2] * sun_dir[2], 1.0f));
            if (fabsf(angle - sky.sun_radius) < 0.012f) {
                continue; /* the rim, a pixel wide */
            }
            NuSkyPCBackground(&s, d, want);
            float w = NuSkyPCSunDisc(&s, sun_dir, d, 0.0f);
            pixel(x, y, got);
            if (angle < sky.sun_radius) {
                CHECK(w == 1.0f && near3(got, sun_linear, 2e-3f));
                inside++;
            } else {
                for (int k = 0; k < 3; k++) {
                    want[k] += sun_linear[k] * w;
                }
                CHECK(near3(got, want, 3e-3f));
                halo += w > 0.0f;
                outside += w == 0.0f;
            }
        }
    }
    CHECK(inside > 3 && halo > 20 && outside > 500);

    /* Display values (no HDR): the same sky encoded once, the lights' colour as it is, clamped. */
    target(false);
    clear(1.0f, 0.0f, 1.0f, 1.0f);
    sky.sun = false;
    nw_pcsky_draw(&sky, lv);
    ray(128, 120, d);
    NuSkyPCBackground(&s, d, want);
    for (int k = 0; k < 3; k++) {
        want[k] = NuSkyPCEncode(want[k]);
    }
    pixel(128, 120, got);
    CHECK(near3(got, want, 2e-3f));
    /* Straight at the horizon the file's own colour comes back: decoded once, encoded once. */
    const float level[3] = { 0.0f, 0.0f, 1.0f };
    NuSkyPCBackground(&s, level, want);
    for (int k = 0; k < 3; k++) {
        CHECK(fabsf(NuSkyPCEncode(want[k]) - horizon[k]) < 1e-5f);
    }
    return 0;
}

static int fog_tests(void)
{
    /* The game's depth: view depth z is at zscale / z + zoffset of 2^23 - 1 steps, 0 at the far plane. */
    const float zscale = 8388607.0f / (1.0f / NEAR - 1.0f / FAR), zoffset = -zscale / FAR;
    NwPcFog fog = { .on = true, .model = NW_PCFOG_COSINE, .near = 4.0f, .far = 16.0f, .opacity = 0.75f,
                    .zscale = zscale, .zoffset = zoffset };
    const float colour[3] = { 0.376f, 0.125f, 0.0f }, under[3] = { 0.2f, 0.6f, 0.9f };
    for (int k = 0; k < 3; k++) {
        fog.colour[k] = NuSkyPCDecode(colour[k]);
    }
    static const float depths[] = { 2.0f, 4.0f, 7.0f, 10.0f, 13.0f, 16.0f, 60.0f };
    for (int linear = 1; linear >= 0; linear--) {
        target(linear != 0);
        for (size_t i = 0; i < SDL_arraysize(depths); i++) {
            /* The depth the game's own projection leaves for a view depth. */
            float gs = zscale / depths[i] + zoffset, zbuffer = 1.0f - gs / 8388607.0f;
            clear(under[0], under[1], under[2], zbuffer);
            glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo); /* the pass reads a copy of the depth: none bound here */
            glViewport(0, 0, W, H);
            nw_pcsky_fog(&fog, lv, depth);
            float a = NuSkyPCFogAlpha(NUSKYPC_FOG_COSINE, fog.near, fog.far, fog.opacity, 0.0f, depths[i], 0.0f);
            float got[4], want[3];
            for (int k = 0; k < 3; k++) {
                want[k] = under[k] * (1.0f - a) + (linear ? fog.colour[k] : colour[k]) * a;
            }
            pixel(77, 40, got);
            CHECK(near3(got, want, 4e-3f));
            CHECK(got[3] == 0.25f);
            CHECK(depths[i] > fog.near || near3(got, under, 5e-4f)); /* nearer than near: untouched */
        }
    }
    /* The game's own fog. In radiance: the cosine. On the 8-bit target: the amount in the
       game's steps, and the pixel what the game's blend leaves, under + floor((fog - under) x steps / 128), wherever
       the fog has half a level to give (a channel it has nothing in is rounded, as the target rounds). Asked to a
       level: a GPU that blends in floats gives exactly that, one that blends an 8-bit target in bytes cannot hold a
       128th and stands a level off here and there. */
    {
        NwPcFog game = fog;
        game.model = NW_PCFOG_GAME;
        static const float bytes[3] = { 96.0f, 32.0f, 0.0f }, below[3] = { 51.0f, 153.0f, 230.0f };
        for (int k = 0; k < 3; k++) {
            game.colour[k] = NuSkyPCDecode(bytes[k] / 255.0f);
        }
        static const float opacities[] = { 48.0f, 1.0f, 64.0f };
        for (int linear = 1; linear >= 0; linear--) {
            for (size_t o = 0; o < SDL_arraysize(opacities); o++) {
                game.opacity = opacities[o] * 255.0f / 16384.0f;
                target(linear != 0);
                if (!linear) {
                    target_bytes();
                }
                for (size_t i = 0; i < SDL_arraysize(depths); i++) {
                    float gs = zscale / depths[i] + zoffset, zbuffer = 1.0f - gs / 8388607.0f;
                    clear(below[0] / 255.0f, below[1] / 255.0f, below[2] / 255.0f, zbuffer);
                    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
                    glViewport(0, 0, W, H);
                    nw_pcsky_fog(&game, lv, depth);
                    const float a = NuSkyPCGameFogAlpha(game.near, game.far, game.opacity, depths[i], !linear);
                    float got[4], want[3];
                    for (int k = 0; k < 3; k++) {
                        if (linear) {
                            want[k] = below[k] / 255.0f * (1.0f - a) + game.colour[k] * a;
                        } else if (bytes[k] * a >= 0.5f) {
                            want[k] = (below[k] + floorf((bytes[k] - below[k]) * a + 1.0f / 1024.0f)) / 255.0f;
                        } else {
                            want[k] = floorf(below[k] * (1.0f - a) + bytes[k] * a + 0.5f) / 255.0f;
                        }
                    }
                    pixel(77, 40, got);
                    if (!near3(got, want, linear ? 4e-3f : 4.5e-3f)) {
                        fprintf(stderr, "pcsky-gl: the game's fog, %s, opacity %g, depth %g (amount %.4f): %.4f %.4f %.4f, "
                                        "not %.4f %.4f %.4f\n", linear ? "radiance" : "8-bit", opacities[o], depths[i], a,
                                got[0], got[1], got[2], want[0], want[1], want[2]);
                        return 1;
                    }
                }
            }
        }
    }
    /* Where nothing drew: left alone, unless the profile fogs the sky; then as the far plane. */
    target(true);
    clear(under[0], under[1], under[2], 1.0f);
    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
    nw_pcsky_fog(&fog, lv, depth);
    float got[4], want[3];
    pixel(77, 40, got);
    CHECK(near3(got, under, 5e-4f));
    fog.sky = true;
    nw_pcsky_fog(&fog, lv, depth);
    for (int k = 0; k < 3; k++) {
        want[k] = under[k] * (1.0f - fog.opacity) + fog.colour[k] * fog.opacity;
    }
    pixel(77, 40, got);
    CHECK(near3(got, want, 4e-3f));

    /* Exponential fog goes by the distance from the camera: more at the frame's edge than at its centre for
       one view depth. */
    fog.model = NW_PCFOG_EXPONENTIAL;
    fog.density = 0.08f;
    fog.opacity = 1.0f;
    fog.sky = false;
    clear(under[0], under[1], under[2], depth_of(12.0f));
    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
    nw_pcsky_fog(&fog, lv, depth);
    static const int at[][2] = { { 128, 64 }, { 3, 3 }, { 250, 100 } };
    float centre = 0.0f;
    for (size_t i = 0; i < SDL_arraysize(at); i++) {
        float d[3];
        ray(at[i][0], at[i][1], d);
        float distance = 12.0f / d[2];
        float a = NuSkyPCFogAlpha(NUSKYPC_FOG_EXPONENTIAL, 0.0f, 0.0f, 1.0f, fog.density, 0.0f, distance);
        for (int k = 0; k < 3; k++) {
            want[k] = under[k] * (1.0f - a) + fog.colour[k] * a;
        }
        pixel(at[i][0], at[i][1], got);
        CHECK(near3(got, want, 4e-3f));
        centre = i ? centre : a;
        CHECK(!i || a > centre + 0.05f);
    }
    return 0;
}

/* Everything asked of the GPU is done when a pixel comes back from it. */
static void finish(void)
{
    float out[4];
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, out);
}

/* --bench: what the two passes cost on this machine's GPU at sizes the game draws at, each drawn many times between
   two waits for the GPU (the only timing an integrated GPU gives honestly). Not a test: it prints, and passes. */
static void bench(int width, int height, bool linear)
{
    enum { RUNS = 200 };
    GLuint tex[2], fb[2];
    glGenTextures(2, tex);
    glGenFramebuffers(2, fb);
    glBindTexture(GL_TEXTURE_2D, tex[0]);
    glTexImage2D(GL_TEXTURE_2D, 0, linear ? GL_RGBA16F : GL_RGBA8, width, height, 0, GL_RGBA,
                 linear ? GL_FLOAT : GL_UNSIGNED_BYTE, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, tex[1]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, width, height, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[0], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, tex[1], 0);
    glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex[0], 0);
    nw_gl_colour_linear(linear);
    const float zscale = 8388607.0f / (1.0f / NEAR - 1.0f / FAR), zoffset = -zscale / FAR;
    const NwPcSky sky = { .on = true, .zenith = { 0.1f, 0.3f, 0.7f }, .horizon = { 0.6f, 0.7f, 0.9f },
                          .ground = { 0.2f, 0.1f, 0.1f }, .power = 0.6f, .sun = true, .sun_dir = { 0, 0.6f, -0.8f },
                          .sun_col = { 2, 1.5f, 1 }, .sun_radius = 0.02f, .sun_glow = 0.2f };
    NwPcFog fog = { .on = true, .model = NW_PCFOG_COSINE, .colour = { 0.1f, 0.02f, 0 }, .near = 4, .far = 16,
                    .opacity = 0.75f, .density = 0.05f, .zscale = zscale, .zoffset = zoffset, .sky = true };
    static const char *const names[] = { "sky with sun", "cosine fog", "exponential fog" };
    printf("  %dx%d %s:", width, height, linear ? "HDR" : "LDR");
    for (int pass = 0; pass < 3; pass++) {
        double best = 1e9;
        for (int round = 0; round < 4; round++) { /* the first warms the programs up; the best of the rest */
            glBindFramebuffer(GL_FRAMEBUFFER, fb[0]);
            glViewport(0, 0, width, height);
            glDepthMask(GL_TRUE);
            glClearDepth(pass == 0 ? 1.0 : 0.97);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            if (pass != 0) {
                glBindFramebuffer(GL_FRAMEBUFFER, fb[1]);
            }
            fog.model = pass == 2 ? NW_PCFOG_EXPONENTIAL : NW_PCFOG_COSINE;
            finish();
            Uint64 start = SDL_GetPerformanceCounter();
            for (int i = 0; i < RUNS; i++) {
                if (pass == 0) {
                    nw_pcsky_draw(&sky, lv);
                } else {
                    nw_pcsky_fog(&fog, lv, tex[1]);
                }
            }
            finish();
            double ms = (double)(SDL_GetPerformanceCounter() - start) * 1000.0 / (double)SDL_GetPerformanceFrequency() /
                        RUNS;
            if (round > 0 && ms < best) {
                best = ms;
            }
        }
        printf(" %s %.3f ms%s", names[pass], best, pass < 2 ? "," : "\n");
    }
    glDeleteFramebuffers(2, fb);
    glDeleteTextures(2, tex);
}

int main(int argc, char **argv)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return 77;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *w = SDL_CreateWindow("level sky test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = w ? SDL_GL_CreateContext(w) : NULL;
    if (!context || !nw_gl_load()) {
        return 77;
    }
    printf("pcsky-gl: %s\n", glGetString(GL_RENDERER));
    camera();
    glGenTextures(1, &colour);
    glGenTextures(1, &depth);
    glGenFramebuffers(1, &fbo);
    glGenFramebuffers(1, &flat_fbo);
    glBindTexture(GL_TEXTURE_2D, colour);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, W, H, 0, GL_RGBA, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, depth);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, W, H, 0, GL_DEPTH_COMPONENT, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    int result = 0;
    if (argc > 1 && !strcmp(argv[1], "--bench")) {
        static const int sizes[][2] = { { 640, 256 }, { 1280, 512 }, { 3204, 512 }, { 1920, 1080 } };
        for (size_t i = 0; i < SDL_arraysize(sizes); i++) {
            bench(sizes[i][0], sizes[i][1], false);
            bench(sizes[i][0], sizes[i][1], true);
        }
    } else {
        result = sky_tests();
        result = result ? result : fog_tests();
        if (!result) {
            printf("pcsky-gl: ok\n");
        }
    }
    nw_pcsky_shutdown();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(w);
    SDL_Quit();
    return result;
}
