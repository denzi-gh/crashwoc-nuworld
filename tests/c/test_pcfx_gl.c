/* The frame's screen effects on the GPU (gfx/pcfx.c, docs/render-surfaces.md) against their formulas worked here on
   the CPU: the blur under the fog, the haze and its depth gate, the candles' mask, the glows through their sphere,
   and the fog a blended draw takes by its own depth (gfx/gl.h, nw_gl_fog) against the fullscreen fog pass at the
   same depth. Each with a control that must change the answer. No game data. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/pcfx.h"
#include "gfx/pcsky.h"

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            fprintf(stderr, "pcfx-gl:%d: %s\n", __LINE__, #c);                                               \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

enum { W = 64, H = 32 };
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_DEPTH_COMPONENT 0x1902
#define PI 3.14159265358979f

/* The target the passes draw into, and the copy of it they read: colour and depth. */
static GLuint fbo, colour, depth, copy_fbo, copy_colour, copy_depth, flat_fbo, mask_fbo, mask;
static const float ZSCALE = 8.0e6f, ZOFFSET = 1000.0f;
/* Two colours on the display's own levels: the passes work in them. */
static const float A[3] = { 51.0f / 255.0f, 102.0f / 255.0f, 153.0f / 255.0f },
                   B[3] = { 204.0f / 255.0f, 26.0f / 255.0f, 77.0f / 255.0f };

/* The depth buffer's value of a view depth, as the frame stores it. */
static float depth_of(float z)
{
    return 1.0f - (ZSCALE / z + ZOFFSET) / 8388607.0f;
}

static void target(bool linear)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, W, H);
    nw_gl_colour_linear(linear);
}

/* A rectangle of the frame's pixels (x right, y down) filled: colour, and the view depth z when it is given. */
static void fill(int x0, int y0, int x1, int y1, const float rgb[3], float z)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, H - y1, x1 - x0, y1 - y0);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(rgb[0], rgb[1], rgb[2], 0.25f);
    glClearDepth(z > 0.0f ? depth_of(z) : 1.0);
    glClear(GL_COLOR_BUFFER_BIT | (z != 0.0f ? GL_DEPTH_BUFFER_BIT : 0));
    glDisable(GL_SCISSOR_TEST);
}

/* The scene as it stands, copied for a pass to read; the pass then draws into the target. */
static NwPcFxFrame frame(bool linear)
{
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, copy_fbo);
    glBlitFramebuffer(0, 0, W, H, 0, 0, W, H, GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
    glViewport(0, 0, W, H);
    return (NwPcFxFrame){ .view = { 0, 0, W, H }, .width = W, .height = H, .colour = copy_colour, .depth = copy_depth,
                          .linear = linear };
}

/* The frame's pixel (x right, y down) as the target holds it. */
static void pixel(int x, int y, float out[4])
{
    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
    glReadPixels(x, H - 1 - y, 1, 1, GL_RGBA, GL_FLOAT, out);
}

static bool near3(const float a[3], const float b[3], float tolerance)
{
    return fabsf(a[0] - b[0]) <= tolerance && fabsf(a[1] - b[1]) <= tolerance && fabsf(a[2] - b[2]) <= tolerance;
}

static bool is(int x, int y, const float want[3], float tolerance)
{
    float got[4];
    pixel(x, y, got);
    if (!near3(got, want, tolerance)) {
        fprintf(stderr, "pcfx-gl: (%d, %d) is %.4f %.4f %.4f, not %.4f %.4f %.4f\n", x, y, got[0], got[1], got[2],
                want[0], want[1], want[2]);
        return false;
    }
    return true;
}

static float cosine(const NwPcRamp *r, float z)
{
    /* The game's curve in its steps (an 8-bit frame), before any opacity: NuSkyPCGameFogAlpha with steps holds the
       product too, which the blur and the haze do themselves. */
    float q = (z - r->near) / (r->far - r->near), a = 1.0f;
    if (q < 1.0f) {
        q = q < 0.0f ? 0.0f : q;
        a = floorf(floorf(0.5f * (1.0f - cosf(PI * q)) * 128.0f + 1.0f / 65536.0f) * 510.0f / 256.0f) / 255.0f;
    }
    if (r->clear) {
        if (a < 128.0f / 255.0f && z >= r->floor_from) {
            a = 128.0f / 255.0f;
        } else if (a >= 128.0f / 255.0f && z <= r->cut_to) {
            a = 0.0f;
        }
    }
    return a;
}

/* a drawn towards b by k as the passes do it on the display's levels: the step drops its fraction. */
static void lerp3(const float a[3], const float b[3], float k, float out[3])
{
    for (int i = 0; i < 3; i++) {
        out[i] = a[i] + floorf((b[i] - a[i]) * k * 255.0f + 1.0f / 1024.0f) / 255.0f;
    }
}

static int blur_tests(void)
{
    NwPcBlur blur = { .on = true, .ramp = { .near = 10.0f, .far = 30.0f, .zscale = ZSCALE, .zoffset = ZOFFSET },
                      .weight = 0.75f, .tint = { 1.0f, 1.0f, 1.0f }, .shift = 2.0f };
    float want[3];
    /* A to the left, B to the right, three bands of depth down the frame: before the fog, in its ramp, past it. */
    static const float depths[3] = { 5.0f, 22.0f, 60.0f };
    for (int pass = 0; pass < 3; pass++) {
        target(false);
        for (int band = 0; band < 3; band++) {
            fill(0, band * 10, 32, band * 10 + 10, A, depths[band]);
            fill(32, band * 10, W, band * 10 + 10, B, depths[band]);
        }
        NwPcBlur b = blur;
        if (pass == 1) {
            b.weight = 4.0f; /* the control: more than the blend holds stops at 255/128 */
        } else if (pass == 2) {
            b.ramp.clear = true; /* the level's clear: half at least from 15 on, none up to 25 where it would pass */
            b.ramp.floor_from = 15.0f;
            b.ramp.cut_to = 25.0f;
        }
        NwPcFxFrame f = frame(false);
        nw_pcfx_blur(&f, &b);
        for (int band = 0; band < 3; band++) {
            const int y = band * 10 + 5;
            float k = b.weight * cosine(&b.ramp, depths[band]);
            k = k > 255.0f / 128.0f ? 255.0f / 128.0f : k;
            /* The pixel two to the right: the same colour away from the edge, B for the last two of A. */
            CHECK(is(10, y, A, 1e-3f));
            CHECK(is(29, y, A, 1e-3f));
            lerp3(A, B, k, want);
            for (int i = 0; i < 3; i++) {
                want[i] = want[i] < 0.0f ? 0.0f : want[i] > 1.0f ? 1.0f : want[i];
            }
            CHECK(is(30, y, want, 5e-3f));
            CHECK(is(31, y, want, 5e-3f));
            CHECK(is(32, y, B, 1e-3f));
            CHECK(is(W - 1, y, B, 1e-3f)); /* past the frame's edge it reads the edge */
        }
        /* Before the fog nothing moves; the clear takes the middle band's fog away (past half, and before 25). */
        CHECK(is(31, 5, A, 1e-3f));
        if (pass == 2) {
            CHECK(is(31, 15, A, 1e-3f));
        }
    }
    /* A tint under 1 darkens what is drawn in, even over the same colour. */
    target(false);
    fill(0, 0, W, H, A, 60.0f);
    NwPcBlur b = blur;
    b.tint[0] = b.tint[1] = b.tint[2] = 0.5f;
    b.weight = 1.0f;
    NwPcFxFrame f = frame(false);
    nw_pcfx_blur(&f, &b);
    for (int k = 0; k < 3; k++) {
        want[k] = floorf(A[k] * 255.0f * 0.5f + 1.0f / 1024.0f) / 255.0f; /* the product drops its fraction too */
    }
    CHECK(is(20, 16, want, 5e-3f));
    return 0;
}

/* One cell over the whole frame, every node moved the same way. */
static void uniform_warp(NwPcWarp *w, float dx, float dy)
{
    memset(w, 0, sizeof(*w));
    w->cols = w->rows = 1;
    w->cell[0] = W;
    w->cell[1] = H;
    for (int j = 0; j < 2; j++) {
        for (int i = 0; i < 2; i++) {
            w->move[j][i][0] = dx;
            w->move[j][i][1] = dy;
        }
    }
}

static int haze_tests(void)
{
    static NwPcHaze haze;
    memset(&haze, 0, sizeof(haze));
    haze.on = true;
    haze.ramp = (NwPcRamp){ .near = 10.0f, .far = 30.0f, .zscale = ZSCALE, .zoffset = ZOFFSET };
    haze.from = 10.0f;
    haze.tint[0] = haze.tint[1] = haze.tint[2] = 1.0f;
    haze.opacity = 0.5f;
    uniform_warp(&haze.warp, 6.0f, 0.0f); /* the picture six pixels to the right */
    float want[3];
    for (int pass = 0; pass < 2; pass++) {
        target(false);
        /* The top half far, the bottom half nearer than the haze begins. */
        fill(0, 0, 32, 16, A, 20.0f);
        fill(32, 0, W, 16, B, 20.0f);
        fill(0, 16, 32, H, A, 5.0f);
        fill(32, 16, W, H, B, 5.0f);
        haze.by_fog = pass == 1;
        NwPcFxFrame f = frame(false);
        nw_pcfx_haze(&f, &haze);
        const float k = haze.opacity * (haze.by_fog ? cosine(&haze.ramp, 20.0f) : 1.0f);
        /* Six pixels right of the edge the frame still shows A, moved in from the left, over B. */
        lerp3(B, A, k, want);
        CHECK(is(34, 8, want, 5e-3f));
        CHECK(is(37, 8, want, 5e-3f));
        CHECK(is(38, 8, B, 1e-3f));
        CHECK(is(20, 8, A, 1e-3f));
        /* Nearer than it begins the scene keeps still. */
        CHECK(is(34, 24, B, 1e-3f));
        /* The frame's border is not moved: its own colour over itself. */
        CHECK(is(W - 2, 8, B, 1e-3f));
    }
    /* The control: no movement, no change anywhere. */
    target(false);
    fill(0, 0, 32, H, A, 20.0f);
    fill(32, 0, W, H, B, 20.0f);
    uniform_warp(&haze.warp, 0.0f, 0.0f);
    NwPcFxFrame f = frame(false);
    nw_pcfx_haze(&f, &haze);
    CHECK(is(34, 8, B, 1e-3f));
    CHECK(is(30, 8, A, 1e-3f));
    return 0;
}

static int candle_tests(void)
{
    static NwPcCandles candles;
    memset(&candles, 0, sizeof(candles));
    candles.on = true;
    uniform_warp(&candles.warp, 6.0f, 0.0f);
    candles.rect[0] = 30.0f, candles.rect[1] = 4.0f, candles.rect[2] = 44.0f, candles.rect[3] = 12.0f;
    target(false);
    fill(0, 0, 32, H, A, 20.0f);
    fill(32, 0, W, H, B, 20.0f);
    /* The mask: half over the frame's rows 4 to 20, a column band from 30 to 50; the quads reached only to 12 and 44. */
    glBindFramebuffer(GL_FRAMEBUFFER, mask_fbo);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_SCISSOR_TEST);
    glScissor(30, H - 20, 20, 16);
    glClearColor(1.0f, 1.0f, 1.0f, 0.5f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    NwPcFxFrame f = frame(false);
    nw_pcfx_candles(&f, &candles, mask);
    float want[3];
    lerp3(B, A, 128.0f / 255.0f, want);
    CHECK(is(34, 8, want, 5e-3f));  /* in the mask: A moved in over B */
    CHECK(is(34, 2, B, 1e-3f));     /* above the mask */
    CHECK(is(34, 16, B, 1e-3f));    /* in the mask, below what the quads reached */
    CHECK(is(34, 24, B, 1e-3f));
    CHECK(is(40, 8, B, 1e-3f));     /* in the mask, past what moved in */
    /* The control: no mask, nothing. */
    target(false);
    fill(0, 0, 32, H, A, 20.0f);
    fill(32, 0, W, H, B, 20.0f);
    f = frame(false);
    nw_pcfx_candles(&f, &candles, 0);
    CHECK(is(34, 8, B, 1e-3f));
    return 0;
}

/* A glow's weight at a pixel r of the way to the ellipse's edge, over a scene at view depth z. */
static float glow(const NwPcSpot *s, float r, float z)
{
    float t = (s->far - z) * 256.0f / s->depth;
    t = t < 0.0f ? 0.0f : t > 256.0f ? 256.0f : t;
    t = t * t / 1024.0f + 0.75f * t;
    t = t >= 192.0f ? (255.0f - t) * 2.0f : t * (2.0f / 3.0f);
    t = t < 0.0f ? 0.0f : t;
    const float g = 0.5f * (1.0f - cosf(2.0f * PI * t / 256.0f));
    r = r > 1.0f ? 1.0f : r;
    float a = (s->base + s->strength * g) * (s->inner + (s->rim - s->inner) * r);
    return a > 255.0f / 128.0f ? 255.0f / 128.0f : a;
}

static int spot_tests(void)
{
    NwPcSpot s = { .mode = NW_PCSPOT_ADD, .centre = { 32.0f, 16.0f }, .radius = { 20.0f, 10.0f }, .far = 30.0f,
                   .depth = 20.0f, .front = 0.0f, .zscale = ZSCALE, .zoffset = ZOFFSET,
                   .colour = { 0.30f, 0.20f, 0.10f }, .strength = 0.8f, .base = 0.0f, .inner = 1.0f, .rim = 0.0f };
    float want[3], a;
    /* Depths across the frame: before the sphere, inside it towards the far side, past it. */
    static const float depths[4] = { 5.0f, 18.0f, 26.0f, 40.0f };
    for (int mode = 0; mode < 3; mode++) {
        s.mode = mode;
        s.inner = 1.0f;
        s.rim = mode == NW_PCSPOT_DARK ? 0.25f : 0.0f;
        for (int band = 0; band < 4; band++) {
            target(false);
            fill(0, 0, W, H, A, depths[band]);
            NwPcFxFrame f = frame(false);
            nw_pcfx_spot(&f, &s);
            static const int at[][2] = { { 32, 16 }, { 42, 16 }, { 32, 20 }, { 2, 2 } };
            for (size_t i = 0; i < SDL_arraysize(at); i++) {
                const float dx = ((float)at[i][0] + 0.5f - s.centre[0]) / s.radius[0],
                            dy = ((float)at[i][1] + 0.5f - s.centre[1]) / s.radius[1];
                const float r = sqrtf(dx * dx + dy * dy);
                a = glow(&s, r, depths[band]);
                for (int k = 0; k < 3; k++) {
                    want[k] = mode == NW_PCSPOT_DARK  ? s.colour[k] + A[k] * a
                              : r > 1.0f              ? A[k]
                              : mode == NW_PCSPOT_ADD ? A[k] + s.colour[k] * a
                                                      : A[k] + (A[k] - s.colour[k]) * a;
                    want[k] = want[k] < 0.0f ? 0.0f : want[k] > 1.0f ? 1.0f : want[k];
                }
                CHECK(is(at[i][0], at[i][1], want, 3e-3f));
            }
        }
    }
    /* The glow shows only through its sphere: none before it and none past it, some inside. */
    s.mode = NW_PCSPOT_ADD;
    s.rim = 0.0f;
    CHECK(glow(&s, 0.0f, 5.0f) == 0.0f && glow(&s, 0.0f, 40.0f) == 0.0f && glow(&s, 0.0f, 18.0f) > 0.3f);
    /* Scene nearer than its near side hides it whole. */
    s.front = 12.0f;
    target(false);
    fill(0, 0, 32, H, A, 11.0f);
    fill(32, 0, W, H, A, 13.0f);
    NwPcFxFrame f = frame(false);
    nw_pcfx_spot(&f, &s);
    CHECK(is(28, 16, A, 1e-3f));
    a = glow(&s, 4.5f / 20.0f, 13.0f);
    CHECK(a > 0.05f);
    for (int k = 0; k < 3; k++) {
        want[k] = A[k] + s.colour[k] * a;
    }
    CHECK(is(36, 16, want, 3e-3f));
    return 0;
}

/* A draw of one colour over the whole frame at one depth, through the colour programs' common boundary: what a
   blended surface of the game is to the fog. behind: the colour is read as the scene behind it (nw_fog_behind). */
static GLuint flat_program(void)
{
    static const char *const vs = "#version 330 core\nuniform float u_z;\nvoid main() {\n"
                                  "vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);\n"
                                  "gl_Position = vec4(p, u_z * 2.0 - 1.0, 1.0); }\n";
    static const char *const fs = "#version 330 core\nout vec4 o_col;\nuniform vec4 u_c;\nuniform int u_behind;\n"
                                  /* The scene's copy is in the target's own values, a material's colour in display
                                     values: read, taken back before the fog, and handed on as a texel is. */
                                  "void main() { vec3 s = nw_hdr ? nw_hdr_decode(u_c.rgb) : u_c.rgb;\n"
                                  "o_col = u_behind != 0 ? vec4(nw_hdr ? nw_hdr_encode(nw_fog_behind(s)) : "
                                  "nw_fog_behind(s), u_c.a) : u_c; }\n";
    GLuint v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER), p = glCreateProgram();
    nw_gl_colour_source(v, GL_VERTEX_SHADER, 1, &vs, NULL);
    nw_gl_colour_source(f, GL_FRAGMENT_SHADER, 1, &fs, NULL);
    glCompileShader(v);
    glCompileShader(f);
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024] = "";
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "pcfx-gl: %s\n", log);
        return 0;
    }
    return p;
}

static void flat_draw(GLuint prog, GLuint vao, const float rgba[4], float z, NwGlFogKind kind, bool behind)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, W, H);
    glBindVertexArray(vao);
    nw_gl_colour_use(prog);
    glUniform4fv(glGetUniformLocation(prog, "u_c"), 1, rgba);
    glUniform1i(glGetUniformLocation(prog, "u_behind"), behind);
    glUniform1f(glGetUniformLocation(prog, "u_z"), depth_of(z));
    nw_gl_fog_kind(kind);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* The same draw taking its colour, by its alpha, from what is behind (the game's subtracting blend); floor: with the
   pass that brings the fog back. Says whether the draw wanted that pass. */
static bool taken_draw(GLuint prog, GLuint vao, const float rgba[4], float z, bool floor)
{
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, W, H);
    glBindVertexArray(vao);
    nw_gl_colour_use(prog);
    glUniform4fv(glGetUniformLocation(prog, "u_c"), 1, rgba);
    glUniform1i(glGetUniformLocation(prog, "u_behind"), 0);
    glUniform1f(glGetUniformLocation(prog, "u_z"), depth_of(z));
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_REVERSE_SUBTRACT, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ZERO);
    nw_gl_fog_draw(NW_GL_FOG_ADDED, GL_FUNC_REVERSE_SUBTRACT, GL_ONE);
    const bool wanted = nw_gl_fog_floor_wanted();
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    if (floor) {
        nw_gl_fog_floor(true);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        if (wanted) {
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        nw_gl_fog_floor(false);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    glDisable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    return wanted;
}

static int layer_tests(void)
{
    GLuint prog = flat_program(), vao;
    CHECK(prog);
    glGenVertexArrays(1, &vao);
    /* The view: the camera at the origin along +z; clip w is the view depth, so the exponential model's distance
       at the frame's centre is the depth too. Its z is the frame's depth turned to clip space. */
    float lv[16] = { 0 };
    lv[0] = 1.0f;
    lv[5] = 2.0f;
    lv[11] = 1.0f;
    lv[10] = 1.0f - 2.0f * ZOFFSET / 8388607.0f;
    lv[14] = -2.0f * ZSCALE / 8388607.0f;
    const int view[4] = { 0, 0, W, H };
    NwPcFog fog = { .on = true, .model = NW_PCFOG_COSINE, .colour = { 0.50f, 0.30f, 0.05f }, .near = 10.0f,
                    .far = 30.0f, .opacity = 0.8f, .density = 0.05f, .zscale = ZSCALE, .zoffset = ZOFFSET,
                    .sky = true };
    const float c[4] = { A[0], A[1], A[2], 0.5f };
    float pass[4], drawn[4], want[3];
    static const float depths[] = { 5.0f, 14.0f, 20.0f, 27.0f, 60.0f };
    /* A profile's cosine, with the level's clear, exponential; then the game's own, plain and cleared: on the 8-bit
       target the pass drops the fraction of what it lays, so a draw may stand a level above it. */
    for (int variant = 0; variant < 10; variant++) {
        const bool linear = variant & 1;
        NwPcFog g = fog;
        if (variant >= 6) {
            g.model = NW_PCFOG_GAME;
            g.opacity = 51.0f * 255.0f / 16384.0f;
        }
        const float close = g.model == NW_PCFOG_GAME && !linear ? 5e-3f : 3e-3f;
        if (variant >= 4 && variant < 6) {
            g.model = NW_PCFOG_EXPONENTIAL;
        } else if ((variant >= 2 && variant < 4) || variant >= 8) {
            g.clear = true;
            g.floor_from = 15.0f;
            g.cut_to = 25.0f;
        }
        NwGlFog state;
        CHECK(nw_pcsky_fog_state(&g, lv, view, &state));
        for (size_t i = 0; i < SDL_arraysize(depths); i++) {
            /* The fullscreen pass over the colour at this depth. */
            target(linear);
            fill(0, 0, W, H, linear ? (const float[3]){ powf(A[0], 2.2f), powf(A[1], 2.2f), powf(A[2], 2.2f) } : A, depths[i]);
            NwPcFxFrame f = frame(linear);
            nw_pcsky_fog(&g, lv, f.depth);
            pixel(W / 2, H / 2, pass);
            float over[4];
            memcpy(over, pass, sizeof(over));
            /* The same colour drawn at that depth under the fog's state: the same pixel. */
            target(linear);
            fill(0, 0, W, H, B, 0.0f);
            nw_gl_fog(&state);
            flat_draw(prog, vao, c, depths[i], NW_GL_FOG_OVER, false);
            pixel(W / 2, H / 2, drawn);
            if (!near3(drawn, pass, close)) {
                fprintf(stderr, "pcfx-gl: variant %d depth %g: drawn %.4f %.4f %.4f, the pass %.4f %.4f %.4f\n",
                        variant, depths[i], drawn[0], drawn[1], drawn[2], pass[0], pass[1], pass[2]);
                return 1;
            }
            /* How much fog that is, from the pass: 0 before it begins. */
            float a = 0.0f, span = 0.0f;
            float fogged[4];
            target(linear);
            fill(0, 0, W, H, (const float[3]){ 0.0f, 0.0f, 0.0f }, depths[i]);
            f = frame(linear);
            nw_pcsky_fog(&g, lv, f.depth);
            pixel(W / 2, H / 2, fogged); /* the fog's colour times its amount */
            target(linear);
            fill(0, 0, W, H, (const float[3]){ 1.0f, 1.0f, 1.0f }, depths[i]);
            f = frame(linear);
            nw_pcsky_fog(&g, lv, f.depth);
            pixel(W / 2, H / 2, pass); /* that, and what is left of white */
            a = 1.0f - (pass[0] - fogged[0]);
            span = a;
            CHECK(depths[i] > 10.0f || g.model == NW_PCFOG_EXPONENTIAL || a < 1e-3f);
            /* Light added takes none of the fog's colour: less of itself. */
            flat_draw(prog, vao, c, depths[i], NW_GL_FOG_ADDED, false);
            pixel(W / 2, H / 2, drawn);
            for (int k = 0; k < 3; k++) {
                want[k] = (linear ? powf(c[k], 2.2f) : c[k]) * (1.0f - a);
            }
            CHECK(near3(drawn, want, 3e-3f));
            /* A draw that only weighs what is behind by its alpha: its colour is the fog's share, for the blend to
               add by that alpha; the alpha as it was. */
            flat_draw(prog, vao, c, depths[i], NW_GL_FOG_ALPHA, false);
            pixel(W / 2, H / 2, drawn);
            for (int k = 0; k < 3; k++) {
                want[k] = (linear ? g.colour[k] : powf(g.colour[k], 1.0f / 2.2f)) * a * c[3];
            }
            CHECK(near3(drawn, want, 3e-3f));
            CHECK(drawn[3] == c[3]);
            /* The same where what is behind is kept by the alpha itself: the fog of the part it takes away. */
            flat_draw(prog, vao, c, depths[i], NW_GL_FOG_WEIGHT, false);
            pixel(W / 2, H / 2, drawn);
            for (int k = 0; k < 3; k++) {
                want[k] = (linear ? g.colour[k] : powf(g.colour[k], 1.0f / 2.2f)) * a * (1.0f - c[3]);
            }
            CHECK(near3(drawn, want, 3e-3f));
            CHECK(drawn[3] == c[3]);
            for (int k = 0; k < 3; k++) {
                want[k] = linear ? powf(c[k], 2.2f) : c[k];
            }
            /* A draw that does not say how it blends takes none, and so does every draw once the fog is off. */
            flat_draw(prog, vao, c, depths[i], NW_GL_FOG_NONE, false);
            pixel(W / 2, H / 2, drawn);
            CHECK(near3(drawn, want, 1e-3f) && drawn[3] == c[3]);
            /* The scene behind (the colour with this depth's fog on it), read back and drawn again at this depth, is
               the scene: its fog is not laid twice. (Where almost nothing of it is left the floor of the division
               shows: not asked past 1/64.) */
            if (span < 0.95f) {
                float seen[4] = { 0.0f, 0.0f, 0.0f, c[3] };
                for (int k = 0; k < 3; k++) {
                    seen[k] = linear ? powf(over[k], 1.0f / 2.2f) : over[k];
                }
                target(linear);
                fill(0, 0, W, H, B, 0.0f);
                nw_gl_fog(&state);
                flat_draw(prog, vao, seen, depths[i], NW_GL_FOG_OVER, true);
                pixel(W / 2, H / 2, drawn);
                if (!near3(drawn, over, 4e-3f)) {
                    fprintf(stderr, "pcfx-gl: variant %d depth %g, fog %.3f: back as %.4f %.4f %.4f, not %.4f %.4f %.4f\n",
                            variant, depths[i], span, drawn[0], drawn[1], drawn[2], over[0], over[1], over[2]);
                    return 1;
                }
                /* The control: read as a colour of its own it takes the fog a second time. */
                flat_draw(prog, vao, seen, depths[i], NW_GL_FOG_OVER, false);
                pixel(W / 2, H / 2, drawn);
                CHECK(span < 0.05f || !near3(drawn, over, 1e-2f));
            }
            /* A draw that takes its colour away from the scene behind, which has its fog on it: where it takes
               all there is of a channel the fog still shows whole, as when it is laid over the darkened scene. A
               target of radiance keeps what is taken past nothing either way, and asks for no second pass. */
            {
                const float take[4] = { 0.3f, 0.3f, 0.3f, 1.0f };
                float rest[3];
                for (int with = 1; with >= 0; with--) {
                    target(linear);
                    fill(0, 0, W, H, linear ? (const float[3]){ powf(A[0], 2.2f), powf(A[1], 2.2f), powf(A[2], 2.2f) } : A, depths[i]);
                    f = frame(linear);
                    nw_pcsky_fog(&g, lv, f.depth);
                    nw_gl_fog(&state);
                    const bool wanted = taken_draw(prog, vao, take, depths[i], with);
                    pixel(W / 2, H / 2, drawn);
                    CHECK(wanted == !linear);
                    for (int k = 0; k < 3; k++) {
                        const float left = linear ? powf(A[k], 2.2f) - powf(take[k], 2.2f) : fmaxf(A[k] - take[k], 0.0f);
                        rest[k] = left * (1.0f - a) + fogged[k];
                    }
                    if (with || linear) {
                        if (!near3(drawn, rest, 5e-3f)) {
                            fprintf(stderr, "pcfx-gl: variant %d depth %g, fog %.3f: taken %.4f %.4f %.4f, not %.4f %.4f %.4f\n",
                                    variant, depths[i], a, drawn[0], drawn[1], drawn[2], rest[0], rest[1], rest[2]);
                            return 1;
                        }
                    } else {
                        /* The control: without the pass the channel it emptied has lost its fog too. */
                        CHECK(a < 0.05f || a > 0.9f || !near3(drawn, rest, 1e-2f));
                    }
                }
            }
            nw_gl_fog(NULL);
            flat_draw(prog, vao, c, depths[i], NW_GL_FOG_OVER, false);
            pixel(W / 2, H / 2, drawn);
            CHECK(near3(drawn, want, 1e-3f));
        }
    }
    /* The controls: another depth, another colour, are another pixel. */
    NwGlFog state;
    CHECK(nw_pcsky_fog_state(&fog, lv, view, &state));
    target(false);
    nw_gl_fog(&state);
    flat_draw(prog, vao, c, 14.0f, NW_GL_FOG_OVER, false);
    pixel(W / 2, H / 2, pass);
    flat_draw(prog, vao, c, 20.0f, NW_GL_FOG_OVER, false);
    pixel(W / 2, H / 2, drawn);
    CHECK(!near3(drawn, pass, 2e-2f));
    state.colour[0] = 0.05f;
    nw_gl_fog(&state);
    flat_draw(prog, vao, c, 14.0f, NW_GL_FOG_OVER, false);
    pixel(W / 2, H / 2, drawn);
    CHECK(!near3(drawn, pass, 2e-2f));
    nw_gl_fog(NULL);
    nw_gl_colour_delete(prog);
    glDeleteVertexArrays(1, &vao);
    return 0;
}

static GLuint texture(GLenum internal, GLenum format, GLenum type)
{
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, (GLint)internal, W, H, 0, format, type, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
}

int main(void)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return 77;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *w = SDL_CreateWindow("screen effects test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = w ? SDL_GL_CreateContext(w) : NULL;
    if (!context || !nw_gl_load()) {
        return 77;
    }
    printf("pcfx-gl: %s\n", glGetString(GL_RENDERER));
    colour = texture(GL_RGBA16F, GL_RGBA, GL_FLOAT);
    depth = texture(GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_FLOAT);
    copy_colour = texture(GL_RGBA16F, GL_RGBA, GL_FLOAT);
    copy_depth = texture(GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_FLOAT);
    mask = texture(GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE);
    glGenFramebuffers(1, &fbo);
    glGenFramebuffers(1, &copy_fbo);
    glGenFramebuffers(1, &flat_fbo);
    glGenFramebuffers(1, &mask_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, copy_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copy_colour, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, copy_depth, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, flat_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, mask_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, mask, 0);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_SCISSOR_TEST);
    int result = blur_tests();
    result = result ? result : haze_tests();
    result = result ? result : candle_tests();
    result = result ? result : spot_tests();
    result = result ? result : layer_tests();
    if (!result) {
        printf("pcfx-gl: ok\n");
    }
    nw_pcfx_shutdown();
    nw_pcsky_shutdown();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(w);
    SDL_Quit();
    return result;
}
