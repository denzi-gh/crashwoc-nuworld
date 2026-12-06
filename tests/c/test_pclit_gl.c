/* The lit objects' shaders (assets/shaders/pclit.*.glsl) with the level's lights in the world (pcworld.glsl,
   docs/formats/lgt.md): an object lit by the world's grid shows what its own block of chosen lights shows while the
   block holds them all, takes its fade, takes every light where the block stops at eight, takes zones, local ambients
   and shades per pixel, and falls back on the block where the grid does not reach; and a point light's shadow maps
   shade it where something stands in the light's way, through each of the light's six views. No game data. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/pclit.h"
#include "gfx/pcprog.h"
#include "gfx/pcshadow.h"
#include "gfx/pcworld.h"

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            fprintf(stderr, "pclit-gl:%d: %s\n", __LINE__, #c);                                              \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

#ifndef GL_R16UI
#define GL_R16UI 0x8234
#endif
#ifndef GL_RGBA32F
#define GL_RGBA32F 0x8814
#endif

enum { W = 64, H = 32, UNIT_TEX = 11, UNIT_SHADOW = 12, UNIT_SPOT = 13, UNIT_VOLUME = 7, UNIT_LIGHTS = 14, UNIT_CELLS = 15 };
static const float SX = 1.0f, SY = 2.0f, NEAR = 0.5f, FAR = 200.0f;
static const float SCALE = 2.0f, PLACE[3] = { 1.0f, 0.5f, 12.0f }; /* the object in the world: scaled, then moved */

static GLuint prog, light_buf, light_tex, cell_buf, cell_tex, scene_fbo, object_vao;
static float image[H][W][4];

/* An object's point or spot light, in the world. */
typedef struct Lamp {
    float pos[3], radius, colour[3], linear;
    float aim[3], inner, outer; /* a spot's; outer 0 a point light */
} Lamp;

static GLint at(const char *name)
{
    return glGetUniformLocation(prog, name);
}

static void cone_of(const Lamp *l, float out[4])
{
    out[0] = out[1] = out[2] = 0.0f;
    out[3] = -1.0f;
    if (l->outer > 0.0f) {
        float outer = cosf(l->outer * 3.14159265f / 180.0f);
        float scale = 1.0f / fmaxf(cosf(l->inner * 3.14159265f / 180.0f) - outer, 1e-3f);
        for (int k = 0; k < 3; k++) {
            out[k] = l->aim[k] * scale;
        }
        out[3] = outer * scale;
    }
}

/* The object's own block: the lamps in its space, as pclit.c hands them over. */
static void block(const Lamp *lamps, int count)
{
    float point[8][2][4], cone[8][4];
    int none[8];
    count = SDL_min(count, 8);
    for (int i = 0; i < count; i++) {
        for (int k = 0; k < 3; k++) {
            point[i][0][k] = (lamps[i].pos[k] - PLACE[k]) / SCALE;
            point[i][1][k] = lamps[i].colour[k];
        }
        point[i][0][3] = SCALE / lamps[i].radius;
        point[i][1][3] = lamps[i].linear;
        cone_of(&lamps[i], cone[i]);
        none[i] = -1;
    }
    glUniform1i(at("u_points"), count);
    if (count) {
        glUniform4fv(at("u_point"), 2 * count, point[0][0]);
        glUniform4fv(at("u_cone"), count, cone[0]);
        glUniform1iv(at("u_point_shadow"), count, none);
    }
}

static void buffer(GLuint *buf, GLuint *tex, GLenum format, const void *data, size_t size, int unit)
{
    if (!*buf) {
        glGenBuffers(1, buf);
        glGenTextures(1, tex);
    }
    glBindBuffer(GL_TEXTURE_BUFFER, *buf);
    glBufferData(GL_TEXTURE_BUFFER, (GLsizeiptr)size, data, GL_STATIC_DRAW);
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_BUFFER, *tex);
    glTexBuffer(GL_TEXTURE_BUFFER, format, *buf);
    glActiveTexture(GL_TEXTURE0);
}

/* The level's lights in the world, binned around the camera at the origin as gfx/pcworld.c does each frame. */
static void world(const NwPcWorld *w)
{
    static uint16_t cells[NW_PCWORLD_GRID * NW_PCWORLD_GRID * NW_PCWORLD_STRIDE];
    float origin[2];
    nw_pcworld_bin(w, (const float[3]){ 0.0f, 0.0f, 0.0f }, origin, cells);
    buffer(&light_buf, &light_tex, GL_RGBA32F, w->light, SDL_max(w->count, 1u) * sizeof(w->light[0]), UNIT_LIGHTS);
    buffer(&cell_buf, &cell_tex, GL_R16UI, cells, sizeof(cells), UNIT_CELLS);
    glUniform4f(at("u_world_grid"), origin[0], origin[1], 1.0f / NW_PCWORLD_CELL, 1.0f);
    glUniform4fv(at("u_world_ambient"), 1, w->ambient);
    glUniform4fv(at("u_world_sun_dir"), 1, w->sun_dir);
    glUniform4fv(at("u_world_sun_col"), 1, w->sun_col);
    glUniform4fv(at("u_world_shading"), 1, w->shading);
}

static void lamps_in_world(NwPcWorld *w, const Lamp *lamps, int count)
{
    for (int i = 0; i < count; i++) {
        NwPcWorldLight *l = &w->light[w->count++];
        memset(l, 0, sizeof(*l));
        memcpy(l->pos, lamps[i].pos, sizeof(lamps[i].pos));
        l->pos[3] = 1.0f / lamps[i].radius;
        memcpy(l->col, lamps[i].colour, sizeof(lamps[i].colour));
        l->col[3] = lamps[i].linear;
        cone_of(&lamps[i], l->cone);
        l->kind[1] = -1.0f;
    }
}

/* Draws the object moved by `aside` along x, into image. */
static void draw(float aside)
{
    float cam[16] = { 0 }, local[16] = { 0 }, lv[16];
    cam[0] = SX;
    cam[5] = SY;
    cam[10] = (FAR + NEAR) / (FAR - NEAR);
    cam[11] = 1.0f;
    cam[14] = -2.0f * FAR * NEAR / (FAR - NEAR);
    local[0] = local[5] = local[10] = SCALE;
    local[12] = PLACE[0] + aside;
    local[13] = PLACE[1];
    local[14] = PLACE[2];
    local[15] = 1.0f;
    if (aside != 0.0f) {
        cam[12] = -aside * SX; /* the camera goes with it: the same pixels */
    }
    for (int c = 0; c < 4; c++) {
        for (int r = 0; r < 4; r++) {
            lv[c * 4 + r] = 0.0f;
            for (int k = 0; k < 4; k++) {
                lv[c * 4 + r] += cam[k * 4 + r] * local[c * 4 + k];
            }
        }
    }
    glUniformMatrix4fv(at("u_lv"), 1, GL_FALSE, lv);
    glUniformMatrix4fv(at("u_world"), 1, GL_FALSE, local);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_FLOAT, image);
}

/* The biggest difference of a against b times factor over the pixels the object covers in both; covered counts them. */
static float apart(const float a[H][W][4], const float b[H][W][4], float factor, int *covered, float *brightest)
{
    float worst = 0.0f;
    *covered = 0;
    *brightest = 0.0f;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            if (a[y][x][3] != b[y][x][3]) {
                return 1e9f;
            }
            if (a[y][x][3] == 0.0f) {
                continue;
            }
            (*covered)++;
            for (int k = 0; k < 3; k++) {
                worst = fmaxf(worst, fabsf(a[y][x][k] - b[y][x][k] * factor));
                *brightest = fmaxf(*brightest, a[y][x][k]);
            }
        }
    }
    return worst;
}

static float smooth(float d, float radius)
{
    float x = SDL_clamp(d / radius, 0.0f, 1.0f);
    return (1.0f - x * x) * (1.0f - x * x);
}

static void cross(const float a[3], const float b[3], float out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static float dot(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* A point light's shadow maps (gfx/pcshadow.h): the object and a small square between it and the light, drawn into
   the light's six views by the game's own depth shader, at the tiles pcshadow_point.c gives; then the object lit
   by that light through the world's lists. A pixel behind the square must be dark, every other as lit as without
   a shadow (the object does not shade itself), whichever view it falls in: six lights, each seeing the object's
   middle through another view, on the first or the second light's tiles. */
static int shadows(void)
{
    enum { TILE = NW_PCSHADOW_POINT_TILE, SIZE = NW_PCSHADOW_SPOT_SIZE,
           LAYERS = NW_PCSHADOW_SPOT_MAPS + NW_PCSHADOW_POINT_LAYERS };
    static const float light_at[6][3] = { { -6.0f, 0.5f, 9.0f }, { 8.0f, 0.5f, 9.0f },  { 1.0f, -5.0f, 9.0f },
                                          { 1.0f, 6.0f, 9.0f },  { 1.0f, 0.5f, 9.0f },  { 1.0f, 0.5f, 15.0f } };
    const float radius = 14.0f, half = 0.6f, margin = 0.08f;
    static float lit_image[H][W][4];
    static NwPcWorld w;
    GLuint maps, map_fbo, occluder_vao, occluder_vbo;
    GLuint depth = nw_pc_program("pcdepth.vert.glsl", "pcdepth.frag.glsl", NULL, false);
    CHECK(depth);
    glGenTextures(1, &maps);
    glActiveTexture(GL_TEXTURE0 + UNIT_SPOT);
    glBindTexture(GL_TEXTURE_2D_ARRAY, maps);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, SIZE, SIZE, LAYERS, 0, GL_DEPTH_COMPONENT, GL_FLOAT,
                 NULL);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glActiveTexture(GL_TEXTURE0);
    glGenFramebuffers(1, &map_fbo);
    glGenVertexArrays(1, &occluder_vao);
    glBindVertexArray(occluder_vao);
    glGenBuffers(1, &occluder_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, occluder_vbo);
    for (int i = 0; i < 3; i++) {
        glEnableVertexAttribArray((GLuint)i);
        glVertexAttribPointer((GLuint)i, 4, GL_FLOAT, GL_FALSE, 12 * sizeof(float),
                              (const void *)(sizeof(float) * 4 * i));
    }
    const float identity[16] = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f,
                                 0.0f, 0.0f, 0.0f, 1.0f };
    const float local[16] = { SCALE, 0.0f, 0.0f, 0.0f, 0.0f, SCALE, 0.0f, 0.0f, 0.0f, 0.0f, SCALE, 0.0f,
                              PLACE[0], PLACE[1], PLACE[2], 1.0f };
    int dark[6] = { 0 }, bright[6] = { 0 };
    for (int n = 0; n < 6; n++) {
        const float *at_light = light_at[n];
        const int map = n & 1;
        /* The square: 0.4 of the way to the object's middle, facing the light. */
        float towards[3], side[3], up[3], centre[3], length = 0.0f;
        for (int k = 0; k < 3; k++) {
            towards[k] = PLACE[k] - at_light[k];
            length += towards[k] * towards[k];
        }
        length = sqrtf(length);
        for (int k = 0; k < 3; k++) {
            centre[k] = at_light[k] + 0.4f * towards[k];
            towards[k] /= length;
        }
        cross(towards, fabsf(towards[1]) > 0.9f ? (const float[3]){ 1.0f, 0.0f, 0.0f }
                                                : (const float[3]){ 0.0f, 1.0f, 0.0f }, side);
        length = sqrtf(dot(side, side));
        for (int k = 0; k < 3; k++) {
            side[k] /= length;
        }
        cross(side, towards, up);
        float square[4][12] = { { 0 } };
        for (int v = 0; v < 4; v++) {
            for (int k = 0; k < 3; k++) {
                square[v][k] = centre[k] + ((v & 1) ? half : -half) * side[k] + ((v & 2) ? half : -half) * up[k];
            }
        }
        glBindVertexArray(occluder_vao);
        glBindBuffer(GL_ARRAY_BUFFER, occluder_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(square), square, GL_STATIC_DRAW);
        /* The six views, as pcshadow.c draws them. */
        glBindFramebuffer(GL_FRAMEBUFFER, map_fbo);
        glDrawBuffer(GL_NONE);
        glReadBuffer(GL_NONE);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LEQUAL);
        glDepthMask(GL_TRUE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(1.5f, 2.0f);
        glEnable(GL_SCISSOR_TEST);
        nw_gl_colour_use(depth);
        glUniform1i(glGetUniformLocation(depth, "u_cutout"), 0);
        for (int face = 0; face < 6; face++) {
            int layer, x, y;
            float vp[16];
            nw_pcshadow_point_tile(map, face, &layer, &x, &y);
            nw_pcshadow_point_view(at_light, radius, face, vp);
            glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, maps, 0, layer);
            CHECK(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
            glViewport(x, y, TILE, TILE);
            glScissor(x, y, TILE, TILE);
            glClear(GL_DEPTH_BUFFER_BIT);
            glUniformMatrix4fv(glGetUniformLocation(depth, "u_vp"), 1, GL_FALSE, vp);
            glUniformMatrix4fv(glGetUniformLocation(depth, "u_world"), 1, GL_FALSE, local);
            glBindVertexArray(object_vao);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glUniformMatrix4fv(glGetUniformLocation(depth, "u_world"), 1, GL_FALSE, identity);
            glBindVertexArray(occluder_vao);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        }
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_POLYGON_OFFSET_FILL);
        glDisable(GL_DEPTH_TEST);
        glBindFramebuffer(GL_FRAMEBUFFER, scene_fbo);
        glViewport(0, 0, W, H);
        glBindVertexArray(object_vao);
        nw_gl_colour_use(prog);
        /* The object under that light alone, which wraps all the way round: without its shadow, then with it. */
        Lamp lamp = { .pos = { at_light[0], at_light[1], at_light[2] }, .radius = radius,
                      .colour = { 0.5f, 0.5f, 0.5f } };
        float light[2][16] = { { 0 } };
        nw_pcshadow_point_light(at_light, radius, light[map]);
        glUniformMatrix4fv(at("u_spot_vp[4]"), 2, GL_FALSE, light[0]);
        memset(&w, 0, sizeof(w));
        w.shading[0] = w.shading[1] = 1.0f;
        lamps_in_world(&w, &lamp, 1);
        world(&w);
        draw(0.0f);
        memcpy(lit_image, image, sizeof(image));
        w.light[0].kind[1] = (float)(NW_PCSHADOW_SPOT_MAPS + map);
        world(&w);
        draw(0.0f);
        for (int py = 0; py < H; py++) {
            for (int px = 0; px < W; px++) {
                if (lit_image[py][px][3] == 0.0f) {
                    continue;
                }
                float p[3] = { (((float)px + 0.5f) / W * 2.0f - 1.0f) / SX * PLACE[2],
                               (((float)py + 0.5f) / H * 2.0f - 1.0f) / SY * PLACE[2], PLACE[2] };
                float d[3] = { p[0] - at_light[0], p[1] - at_light[1], p[2] - at_light[2] };
                float to_centre[3] = { centre[0] - at_light[0], centre[1] - at_light[1], centre[2] - at_light[2] };
                float t = dot(to_centre, towards) / dot(d, towards), off[3];
                for (int k = 0; k < 3; k++) {
                    off[k] = at_light[k] + t * d[k] - centre[k];
                }
                float from_middle = fmaxf(fabsf(dot(off, side)), fabsf(dot(off, up)));
                float ax = fabsf(d[0]), ay = fabsf(d[1]), az = fabsf(d[2]);
                int face = ax >= ay && ax >= az ? (d[0] >= 0.0f ? 0 : 1) : ay >= az ? (d[1] >= 0.0f ? 2 : 3)
                                                                                    : (d[2] >= 0.0f ? 4 : 5);
                if (t > 0.0f && t < 1.0f && from_middle < half - margin) {
                    if (image[py][px][0] > 1e-5f) {
                        fprintf(stderr, "pclit-gl: light %d, pixel %d %d (view %d): %.5f behind the square\n", n, px,
                                py, face, image[py][px][0]);
                        return 1;
                    }
                    dark[face]++;
                } else if (from_middle > half + margin) {
                    if (lit_image[py][px][0] < 1e-3f || fabsf(image[py][px][0] - lit_image[py][px][0]) > 1e-5f) {
                        fprintf(stderr, "pclit-gl: light %d, pixel %d %d (view %d): %.5f for %.5f in the light\n", n,
                                px, py, face, image[py][px][0], lit_image[py][px][0]);
                        return 1;
                    }
                    bright[face]++;
                }
            }
        }
    }
    printf("pclit-gl: a point light's shadow, pixels dark and lit through each view:");
    for (int face = 0; face < 6; face++) {
        printf(" %d/%d", dark[face], bright[face]);
        CHECK(dark[face] >= 4 && bright[face] >= 40);
    }
    printf("\n");
    nw_gl_colour_delete(depth);
    glDeleteFramebuffers(1, &map_fbo);
    glDeleteTextures(1, &maps);
    return glGetError() ? 1 : 0;
}

static int tests(void)
{
    static float by_block[H][W][4], by_world[H][W][4];
    int covered;
    float brightest, worst;
    const float sun_dir[4] = { 0.3f, 0.5f, -0.8f, 0.0f }; /* towards it; the shaders make it of length 1 */
    const float sun_col[4] = { 0.30f, 0.25f, 0.20f, 0.0f }, ambient[4] = { 0.10f, 0.12f, 0.14f, 0.0f };
    const float shading[4] = { 1.0f, 0.35f, 0.25f, 0.2f }; /* per pixel, wrap, rim, specular */
    const Lamp lamps[4] = {
        { .pos = { 0.0f, 0.0f, 10.0f }, .radius = 6.0f, .colour = { 0.5f, 0.1f, 0.1f } },
        { .pos = { 3.0f, 1.0f, 11.0f }, .radius = 4.0f, .colour = { 0.1f, 0.4f, 0.1f }, .linear = 1.0f },
        { .pos = { -2.0f, 2.0f, 9.5f }, .radius = 5.0f, .colour = { 0.1f, 0.1f, 0.5f } },
        { .pos = { 2.0f, -1.0f, 8.0f }, .radius = 8.0f, .colour = { 0.4f, 0.4f, 0.2f },
          .aim = { 0.0f, 0.0f, 1.0f }, .inner = 15.0f, .outer = 30.0f },
    };
    static NwPcWorld w;

    /* The same lights both ways: the block's four chosen ones, and the world's grid holding those four. */
    memset(&w, 0, sizeof(w));
    memcpy(w.ambient, ambient, sizeof(ambient));
    memcpy(w.sun_dir, sun_dir, sizeof(sun_dir));
    memcpy(w.sun_col, sun_col, sizeof(sun_col));
    memcpy(w.shading, shading, sizeof(shading));
    lamps_in_world(&w, lamps, 4);
    glUniform4fv(at("u_ambient"), 1, ambient);
    glUniform4fv(at("u_dir"), 3, (const float[12]){ sun_dir[0], sun_dir[1], sun_dir[2], 0.0f, 0.0f, 1.0f, 0.0f, 0.0f,
                                                    0.0f, 1.0f, 0.0f, 0.0f });
    glUniform4fv(at("u_col"), 3, (const float[12]){ sun_col[0], sun_col[1], sun_col[2] });
    glUniform4fv(at("u_shading"), 1, shading);
    glUniform1f(at("u_fade"), 1.0f);
    block(lamps, 4);
    glUniform4f(at("u_world_grid"), 0.0f, 0.0f, 0.0f, 0.0f);
    draw(0.0f);
    memcpy(by_block, image, sizeof(image));
    world(&w);
    draw(0.0f);
    memcpy(by_world, image, sizeof(image));
    worst = apart(by_world, by_block, 1.0f, &covered, &brightest);
    printf("pclit-gl: block and world apart by %.2g at most over %d pixels, brightest %.3f\n", worst, covered,
           brightest);
    CHECK(covered > 150 && brightest > 0.2f && brightest < 1.0f && worst < 2e-4f);

    /* The object's fade is on the world's lights too. */
    glUniform1f(at("u_fade"), 0.5f);
    draw(0.0f);
    CHECK(apart(image, by_world, 0.5f, &covered, &brightest) < 1e-5f && brightest > 0.1f);
    glUniform1f(at("u_fade"), 1.0f);

    /* Where the grid does not reach, the block lights it as it always did: the very same pixels. */
    draw(1000.0f);
    CHECK(apart(image, by_block, 1.0f, &covered, &brightest) < 2e-4f && covered > 150);

    /* Twenty-four lamps where a block holds eight: the block lights with eight, the world with them all. */
    enum { MANY = 24 };
    Lamp many[MANY];
    for (int i = 0; i < MANY; i++) {
        many[i] = (Lamp){ .pos = { 1.0f, 0.5f, 9.0f }, .radius = 9.0f, .colour = { 0.03f, 0.025f, 0.02f } };
    }
    memset(&w, 0, sizeof(w));
    w.shading[0] = 1.0f;
    lamps_in_world(&w, many, MANY);
    glUniform4f(at("u_ambient"), 0.0f, 0.0f, 0.0f, 0.0f);
    glUniform4fv(at("u_col"), 3, (const float[12]){ 0 });
    glUniform4f(at("u_shading"), 1.0f, 0.0f, 0.0f, 0.0f);
    block(many, MANY);
    glUniform4f(at("u_world_grid"), 0.0f, 0.0f, 0.0f, 0.0f);
    draw(0.0f);
    memcpy(by_block, image, sizeof(image));
    world(&w);
    draw(0.0f);
    worst = apart(image, by_block, MANY / 8.0f, &covered, &brightest);
    printf("pclit-gl: %d lamps, world against %d/8 of the block: %.2g apart, brightest %.3f\n", MANY, MANY, worst,
           brightest);
    CHECK(worst < 2e-4f && brightest > 0.15f && brightest < 1.0f);

    /* A zone, a local ambient and a shade, which a block weighs once at the object's centre, here at each pixel:
       the pixel facing the camera against the sums of docs/formats/lgt.md. */
    memset(&w, 0, sizeof(w));
    w.shading[0] = 1.0f;
    w.ambient[0] = w.ambient[1] = w.ambient[2] = 0.2f;
    w.sun_dir[2] = -1.0f; /* straight onto the object's face */
    w.sun_col[0] = 0.4f;
    w.count = 3;
    const float zone_at[3] = { 0.0f, 0.0f, 14.0f }, ambient_at[3] = { 0.0f, 3.0f, 12.0f },
                shade_at[3] = { 4.0f, 0.0f, 12.0f };
    const float zone_radius = 8.0f, ambient_radius = 6.0f, shade_radius = 10.0f, shade_live = 0.5f;
    memcpy(w.light[0].pos, zone_at, sizeof(zone_at));
    w.light[0].pos[3] = 1.0f / zone_radius;
    w.light[0].col[1] = 0.6f;
    w.light[0].cone[2] = -1.0f; /* its light comes the sun's way */
    w.light[0].kind[0] = 1.0f;
    memcpy(w.light[1].pos, ambient_at, sizeof(ambient_at));
    w.light[1].pos[3] = 1.0f / ambient_radius;
    w.light[1].col[2] = 0.5f;
    w.light[1].cone[3] = -1.0f;
    w.light[1].kind[0] = 2.0f;
    memcpy(w.light[2].pos, shade_at, sizeof(shade_at));
    w.light[2].pos[3] = 1.0f / shade_radius;
    w.light[2].col[0] = w.light[2].col[1] = w.light[2].col[2] = shade_live;
    w.light[2].cone[3] = -1.0f;
    w.light[2].kind[0] = 3.0f;
    for (int i = 0; i < 3; i++) {
        w.light[i].kind[1] = -1.0f;
    }
    world(&w);
    draw(0.0f);
    int px = W / 2 + 3, py = H / 2 + 2;
    float p[3] = { (((float)px + 0.5f) / W * 2.0f - 1.0f) / SX * PLACE[2],
                   (((float)py + 0.5f) / H * 2.0f - 1.0f) / SY * PLACE[2], PLACE[2] };
    float d[3];
    const float *centres[3] = { zone_at, ambient_at, shade_at };
    for (int i = 0; i < 3; i++) {
        d[i] = sqrtf((p[0] - centres[i][0]) * (p[0] - centres[i][0]) + (p[1] - centres[i][1]) * (p[1] - centres[i][1]) +
                     (p[2] - centres[i][2]) * (p[2] - centres[i][2]));
    }
    float zone = smooth(d[0], zone_radius), local = smooth(d[1], ambient_radius);
    float shade = 1.0f - smooth(d[2], shade_radius) * shade_live;
    CHECK(zone > 0.1f && zone < 0.9f && local > 0.1f && local < 0.9f && shade > 0.5f && shade < 0.95f);
    const float grey = 128.0f / 255.0f; /* an untextured draw's factor */
    float expected[3] = { (0.2f * (1.0f - local) + 0.4f * (1.0f - zone)) * shade * grey,
                          (0.2f * (1.0f - local) + 0.6f * zone) * shade * grey,
                          (0.2f * (1.0f - local) + 0.5f * local) * shade * grey };
    printf("pclit-gl: zone %.3f, local ambient %.3f, shade %.3f: %.4f %.4f %.4f for %.4f %.4f %.4f\n", zone, local,
           shade, image[py][px][0], image[py][px][1], image[py][px][2], expected[0], expected[1], expected[2]);
    for (int k = 0; k < 3; k++) {
        CHECK(image[py][px][3] == 1.0f && fabsf(image[py][px][k] - expected[k]) < 1e-4f);
    }

    /* In linear light those weights stay on the colour as the level wrote it, as a block has them: the falloff of
       a zone or a local ambient, the shade, then into linear light. The same pixel. */
    nw_gl_colour_linear(true);
    nw_gl_colour_use(prog);
    draw(0.0f);
    const float GAMMA = 2.2f;
    float linear[3] = {
        powf(0.2f * (1.0f - local) * shade, GAMMA) + powf(0.4f * (1.0f - zone) * shade, GAMMA),
        powf(0.2f * (1.0f - local) * shade, GAMMA) + powf(0.6f * zone * shade, GAMMA),
        powf((0.2f * (1.0f - local) + 0.5f * local) * shade, GAMMA),
    };
    printf("pclit-gl: the same in linear light: %.5f %.5f %.5f for %.5f %.5f %.5f\n", image[py][px][0],
           image[py][px][1], image[py][px][2], linear[0] * powf(grey, GAMMA), linear[1] * powf(grey, GAMMA),
           linear[2] * powf(grey, GAMMA));
    for (int k = 0; k < 3; k++) {
        CHECK(fabsf(image[py][px][k] - linear[k] * powf(grey, GAMMA)) < 2e-5f);
    }

    /* And the object's fade: a block has it on its colours before they go to linear light, the world's lights take
       it the same way. A lamp brighter than 1, whose light is not the fade's power of itself, tells the two apart. */
    Lamp bright[2] = { lamps[0], lamps[3] };
    bright[0].colour[0] = 1.6f;
    Lamp faded[2] = { bright[0], bright[1] };
    const float fade = 0.5f;
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < 3; k++) {
            faded[i].colour[k] *= fade;
        }
    }
    memset(&w, 0, sizeof(w));
    memcpy(w.ambient, ambient, sizeof(ambient));
    memcpy(w.sun_dir, sun_dir, sizeof(sun_dir));
    memcpy(w.sun_col, sun_col, sizeof(sun_col));
    memcpy(w.shading, shading, sizeof(shading));
    lamps_in_world(&w, bright, 2);
    glUniform4f(at("u_ambient"), ambient[0] * fade, ambient[1] * fade, ambient[2] * fade, 0.0f);
    glUniform4fv(at("u_col"), 3, (const float[12]){ sun_col[0] * fade, sun_col[1] * fade, sun_col[2] * fade });
    glUniform4fv(at("u_shading"), 1, shading);
    block(faded, 2);
    glUniform4f(at("u_world_grid"), 0.0f, 0.0f, 0.0f, 0.0f);
    draw(0.0f);
    memcpy(by_block, image, sizeof(image));
    world(&w);
    glUniform1f(at("u_fade"), fade);
    draw(0.0f);
    worst = apart(image, by_block, 1.0f, &covered, &brightest);
    printf("pclit-gl: linear light, faded: block and world apart by %.2g at most, brightest %.3f\n", worst, brightest);
    CHECK(covered > 150 && brightest > 0.05f && worst < 2e-4f);
    glUniform1f(at("u_fade"), 1.0f);
    draw(0.0f);
    CHECK(apart(image, by_block, 1.0f, &covered, &brightest) > 0.01f); /* and the fade does dim it */
    nw_gl_colour_linear(false);
    nw_gl_colour_use(prog);
    if (glGetError()) {
        return 1;
    }
    return shadows();
}

int main(void)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return 77;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *window = SDL_CreateWindow("lit objects test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = window ? SDL_GL_CreateContext(window) : NULL;
    if (!context || !nw_gl_load()) {
        return 77;
    }
    printf("pclit-gl: %s\n", glGetString(GL_RENDERER));
    GLuint colour, fbo, vao, vbo;
    glGenTextures(1, &colour);
    glBindTexture(GL_TEXTURE_2D, colour);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, W, H, 0, GL_RGBA, GL_FLOAT, NULL);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, colour, 0);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        return 77;
    }
    glViewport(0, 0, W, H);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_STENCIL_TEST);
    nw_gl_colour_linear(false);
    /* A rigid mesh as the game's (pclit.vert.glsl): position and the normal's x; s, t and the normal's y and z
       x4096; a colour where 0x80 is 1. A face towards the camera, which looks along +z from the origin. */
    static const float quad[4][12] = {
        { -2.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -4096.0f, 128.0f, 128.0f, 128.0f, 128.0f },
        { 2.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -4096.0f, 128.0f, 128.0f, 128.0f, 128.0f },
        { -2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -4096.0f, 128.0f, 128.0f, 128.0f, 128.0f },
        { 2.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -4096.0f, 128.0f, 128.0f, 128.0f, 128.0f },
    };
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    for (int i = 0; i < 3; i++) {
        glEnableVertexAttribArray((GLuint)i);
        glVertexAttribPointer((GLuint)i, 4, GL_FLOAT, GL_FALSE, sizeof(quad[0]), (const void *)(sizeof(float) * 4 * i));
    }
    prog = nw_pc_program("pclit.vert.glsl", "pclit.frag.glsl", "pcshadow.glsl pcvolume.glsl pctone.glsl pcworld.glsl",
                         false);
    if (!prog) {
        fprintf(stderr, "pclit-gl: the lit objects' program does not build\n");
        return 1;
    }
    nw_gl_colour_use(prog);
    /* Every sampler on a unit of its own type, as pclit.c sets them; none of these maps is read here. */
    glUniform1i(at("u_tex"), UNIT_TEX);
    glUniform1i(at("u_shadow_map"), UNIT_SHADOW);
    glUniform1i(at("u_spot_map"), UNIT_SPOT);
    for (int k = 0; k < 4; k++) {
        char name[16];
        SDL_snprintf(name, sizeof(name), "u_volume%d", k);
        glUniform1i(at(name), UNIT_VOLUME + k);
    }
    glUniform1i(at("u_world_lights"), UNIT_LIGHTS);
    glUniform1i(at("u_world_cells"), UNIT_CELLS);
    glUniform1i(at("u_probe_map0"), 0);
    glUniform1i(at("u_probe_map1"), 1);
    glUniform1i(at("u_ibl_map"), 2);
    glUniform1i(at("u_kind"), 2); /* the vertex's colour, lit */
    glUniform4f(at("u_diffuse"), 128.0f, 128.0f, 128.0f, 128.0f);
    glUniform4i(at("u_texmode"), 0, 0, 0, 0);
    glUniform4i(at("u_atest"), 1, 0, 0, 0);
    scene_fbo = fbo;
    object_vao = vao;
    int result = tests();
    if (!result) {
        printf("pclit-gl: ok\n");
    }
    nw_gl_colour_delete(prog);
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return result;
}
