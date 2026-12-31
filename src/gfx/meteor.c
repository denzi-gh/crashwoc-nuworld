/* The title's meteor, render thread (gfx/meteor.h). */
#include "gfx/meteor.h"

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/pcprog.h"

#define ROCK_SPLITS 3                      /* an icosahedron split so often: 642 points, 1280 triangles */
#define ROCK_FACES (20 << (2 * ROCK_SPLITS))
#define ROCK_POINTS (ROCK_FACES / 2 + 2)
#define ROCK_CRATERS 9
#define METEOR_ROCKS 6                     /* the rock and its chips, the same shape (meteorrock.vert.glsl) */
#define TRAIL_ROWS 28                      /* the trail's strip: two points a row (meteortrail.vert.glsl) */

typedef struct RockPoint {
    float at[3], normal[3], hollow; /* hollow: 0 on the open rock to 1 at a crater's floor */
} RockPoint;

static struct {
    GLuint rock, trail, vao, vbo, ibo;
    struct {
        GLint lv, at, dir, turn, sun;
    } r;
    struct {
        GLint lv, at, dir, eye, shape;
    } t;
    bool tried;
} meteor;

static float rock_unit(uint32_t n)
{
    n = (n ^ 61u) ^ (n >> 16);
    n *= 9u;
    n ^= n >> 4;
    n *= 0x27d4eb2du;
    n ^= n >> 15;
    return (float)(n & 0xffffffu) / (float)0x1000000;
}

static void rock_normalise(float v[3])
{
    float l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int i = 0; i < 3 && l > 0; i++) {
        v[i] /= l;
    }
}

/* Value noise, -1 to 1. */
static float rock_noise(const float p[3])
{
    int c[3];
    float f[3], sum = 0;
    for (int i = 0; i < 3; i++) {
        float low = floorf(p[i]);
        c[i] = (int)low;
        f[i] = p[i] - low;
        f[i] = f[i] * f[i] * (3 - 2 * f[i]);
    }
    for (int k = 0; k < 8; k++) {
        uint32_t n = 0;
        float w = 1;
        for (int i = 0; i < 3; i++) {
            int up = (k >> i) & 1;
            n = n * 1103u + (uint32_t)(c[i] + up + 512);
            w *= up ? f[i] : 1 - f[i];
        }
        sum += w * rock_unit(n);
    }
    return sum * 2 - 1;
}

/* How far the rock's surface is from its middle in direction d, and how deep in a crater that is. */
static float rock_reach(const float d[3], float *hollow)
{
    float reach = 1;
    for (int o = 0; o < 3; o++) {
        float s = 1.35f * (float)(1 << o), p[3];
        for (int i = 0; i < 3; i++) {
            p[i] = d[i] * s + 7.3f * (float)(o + 1);
        }
        reach += rock_noise(p) * 0.26f / (float)(1 << o);
    }
    *hollow = 0;
    for (uint32_t k = 0; k < ROCK_CRATERS; k++) {
        float c[3] = { rock_unit(k * 3 + 11) - 0.5f, rock_unit(k * 3 + 12) - 0.5f, rock_unit(k * 3 + 13) - 0.5f };
        rock_normalise(c);
        float wide = 0.22f + 0.26f * rock_unit(k + 97), dot = c[0] * d[0] + c[1] * d[1] + c[2] * d[2];
        float x = acosf(SDL_clamp(dot, -1.0f, 1.0f)) / wide;
        if (x < 1) {
            reach -= wide * 0.42f * (1 - x * x); /* its bowl */
            *hollow = SDL_max(*hollow, 1 - x * x);
        } else if (x < 1.45f) {
            reach += wide * 0.09f * (1 - (x - 1) / 0.45f); /* and the rim round it */
        }
    }
    return reach;
}

static uint16_t rock_middle(RockPoint *p, uint16_t *count, uint32_t *edges, uint16_t *middles, int *nedges, uint16_t a,
                            uint16_t b)
{
    uint32_t key = a < b ? (uint32_t)a << 16 | b : (uint32_t)b << 16 | a;
    for (int i = 0; i < *nedges; i++) {
        if (edges[i] == key) {
            return middles[i];
        }
    }
    uint16_t at = (*count)++;
    for (int i = 0; i < 3; i++) {
        p[at].at[i] = p[a].at[i] + p[b].at[i];
    }
    rock_normalise(p[at].at);
    edges[*nedges] = key;
    middles[(*nedges)++] = at;
    return at;
}

/* The rock: an icosahedron split into a sphere, each point moved in or out, its normals from the faces round it. */
static bool rock_make(void)
{
    static const float g = 1.618034f;
    static const uint8_t faces[20][3] = {
        { 0, 11, 5 }, { 0, 5, 1 },  { 0, 1, 7 },   { 0, 7, 10 }, { 0, 10, 11 }, { 1, 5, 9 }, { 5, 11, 4 },
        { 11, 10, 2 }, { 10, 7, 6 }, { 7, 1, 8 },   { 3, 9, 4 },  { 3, 4, 2 },   { 3, 2, 6 }, { 3, 6, 8 },
        { 3, 8, 9 },  { 4, 9, 5 },  { 2, 4, 11 },  { 6, 2, 10 }, { 8, 6, 7 },   { 9, 8, 1 },
    };
    RockPoint *p = SDL_calloc(ROCK_POINTS, sizeof(*p));
    uint16_t(*f)[3] = SDL_malloc(sizeof(*f) * ROCK_FACES), (*split)[3] = SDL_malloc(sizeof(*split) * ROCK_FACES);
    uint32_t *edges = SDL_malloc(sizeof(*edges) * ROCK_FACES);
    uint16_t *middles = SDL_malloc(sizeof(*middles) * ROCK_FACES);
    bool ok = p && f && split && edges && middles;
    if (ok) {
        const float corner[12][3] = { { -1, g, 0 }, { 1, g, 0 }, { -1, -g, 0 }, { 1, -g, 0 }, { 0, -1, g }, { 0, 1, g },
                                      { 0, -1, -g }, { 0, 1, -g }, { g, 0, -1 }, { g, 0, 1 }, { -g, 0, -1 }, { -g, 0, 1 } };
        uint16_t count = 12;
        int n = 20;
        for (int i = 0; i < 12; i++) {
            SDL_memcpy(p[i].at, corner[i], sizeof(p[i].at));
            rock_normalise(p[i].at);
        }
        for (int i = 0; i < 20; i++) {
            for (int k = 0; k < 3; k++) {
                f[i][k] = faces[i][k];
            }
        }
        for (int s = 0; s < ROCK_SPLITS; s++) {
            int nedges = 0;
            for (int i = 0; i < n; i++) {
                uint16_t a = f[i][0], b = f[i][1], c = f[i][2];
                uint16_t ab = rock_middle(p, &count, edges, middles, &nedges, a, b);
                uint16_t bc = rock_middle(p, &count, edges, middles, &nedges, b, c);
                uint16_t ca = rock_middle(p, &count, edges, middles, &nedges, c, a);
                const uint16_t four[4][3] = { { a, ab, ca }, { b, bc, ab }, { c, ca, bc }, { ab, bc, ca } };
                SDL_memcpy(split[4 * i], four, sizeof(four));
            }
            n *= 4;
            SDL_memcpy(f, split, sizeof(*f) * (size_t)n);
        }
        for (int i = 0; i < count; i++) {
            float reach = rock_reach(p[i].at, &p[i].hollow);
            for (int k = 0; k < 3; k++) {
                p[i].at[k] *= reach * (k == 0 ? 1.18f : k == 1 ? 0.86f : 0.98f); /* longer one way */
            }
        }
        for (int i = 0; i < n; i++) {
            const float *a = p[f[i][0]].at, *b = p[f[i][1]].at, *c = p[f[i][2]].at;
            float u[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, v[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
            float across[3] = { u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0] };
            for (int k = 0; k < 9; k++) {
                p[f[i][k / 3]].normal[k % 3] += across[k % 3];
            }
        }
        for (int i = 0; i < count; i++) {
            rock_normalise(p[i].normal);
        }
        glGenVertexArrays(1, &meteor.vao);
        glGenBuffers(1, &meteor.vbo);
        glGenBuffers(1, &meteor.ibo);
        glBindVertexArray(meteor.vao);
        glBindBuffer(GL_ARRAY_BUFFER, meteor.vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(*p) * count), p, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, meteor.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(sizeof(*f) * (size_t)n), f, GL_STATIC_DRAW);
        static const struct { GLint size; size_t from; } in[] = {
            { 3, offsetof(RockPoint, at) }, { 3, offsetof(RockPoint, normal) }, { 1, offsetof(RockPoint, hollow) } };
        for (GLuint i = 0; i < SDL_arraysize(in); i++) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, in[i].size, GL_FLOAT, GL_FALSE, sizeof(*p), (const void *)in[i].from);
        }
    }
    SDL_free(p);
    SDL_free(f);
    SDL_free(split);
    SDL_free(edges);
    SDL_free(middles);
    return ok;
}

bool nw_meteor_ready(void)
{
    if (meteor.tried) {
        return meteor.rock && meteor.trail && meteor.vao;
    }
    meteor.tried = true;
    meteor.rock = nw_pc_program("meteorrock.vert.glsl", "meteorrock.frag.glsl", NULL, false);
    meteor.trail = nw_pc_program("meteortrail.vert.glsl", "meteortrail.frag.glsl", NULL, false);
    if (!meteor.rock || !meteor.trail) {
        return false; /* logged: the title goes on without its meteor */
    }
    meteor.r.lv = glGetUniformLocation(meteor.rock, "u_lv");
    meteor.r.at = glGetUniformLocation(meteor.rock, "u_at");
    meteor.r.dir = glGetUniformLocation(meteor.rock, "u_dir");
    meteor.r.turn = glGetUniformLocation(meteor.rock, "u_turn");
    meteor.r.sun = glGetUniformLocation(meteor.rock, "u_sun");
    meteor.t.lv = glGetUniformLocation(meteor.trail, "u_lv");
    meteor.t.at = glGetUniformLocation(meteor.trail, "u_at");
    meteor.t.dir = glGetUniformLocation(meteor.trail, "u_dir");
    meteor.t.eye = glGetUniformLocation(meteor.trail, "u_eye");
    meteor.t.shape = glGetUniformLocation(meteor.trail, "u_shape");
    GLint vao, buffer;
    glGetIntegerv(0x85B5 /* GL_VERTEX_ARRAY_BINDING */, &vao);
    glGetIntegerv(0x8894 /* GL_ARRAY_BUFFER_BINDING */, &buffer);
    bool ok = rock_make();
    glBindVertexArray((GLuint)vao);
    glBindBuffer(GL_ARRAY_BUFFER, (GLuint)buffer);
    return ok;
}

void nw_meteor_draw(const NwMeteor *m, const float lv[16], const float inv[16], const float sun[3])
{
    if (!m->on || !nw_meteor_ready() || SDL_fabsf(inv[11]) < 1e-12f) {
        return;
    }
    const float at[4] = { m->at[0], m->at[1], m->at[2], m->size };
    const float dir[4] = { m->dir[0], m->dir[1], m->dir[2], m->speed };
    glBindVertexArray(meteor.vao);

    nw_gl_colour_use(meteor.rock);
    glUniformMatrix4fv(meteor.r.lv, 1, GL_FALSE, lv);
    glUniform4fv(meteor.r.at, 1, at);
    glUniform4fv(meteor.r.dir, 1, dir);
    glUniformMatrix3fv(meteor.r.turn, 1, GL_FALSE, &m->turn[0][0]);
    glUniform4fv(meteor.r.sun, 1, (const float[4]){ sun[0], sun[1], sun[2], m->age });
    glDepthMask(GL_TRUE);
    glDrawElementsInstanced(GL_TRIANGLES, ROCK_FACES * 3, GL_UNSIGNED_SHORT, NULL, METEOR_ROCKS);
    glDepthMask(GL_FALSE);

    nw_gl_colour_use(meteor.trail);
    glUniformMatrix4fv(meteor.t.lv, 1, GL_FALSE, lv);
    glUniform4fv(meteor.t.at, 1, at);
    glUniform4fv(meteor.t.dir, 1, dir);
    /* the eye: where the view's lines meet, clip (0, 0, 1, 0) */
    glUniform4fv(meteor.t.eye, 1, (const float[4]){ inv[8] / inv[11], inv[9] / inv[11], inv[10] / inv[11], 0.0f });
    glUniform4fv(meteor.t.shape, 1, (const float[4]){ TRAIL_ROWS - 1, m->life, m->age, 0.0f });
    glDrawArrays(GL_TRIANGLE_STRIP, 0, TRAIL_ROWS * 2);
}

void nw_meteor_shutdown(void)
{
    nw_gl_colour_delete(meteor.rock);
    nw_gl_colour_delete(meteor.trail);
    glDeleteVertexArrays(1, &meteor.vao);
    glDeleteBuffers(1, &meteor.vbo);
    glDeleteBuffers(1, &meteor.ibo);
    SDL_zero(meteor);
}
