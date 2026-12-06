/* The irradiance volume that follows the sky (gfx/pcvolume.c, docs/formats/lgt.md): the render thread's pass that
   weighs the probes again, read back from the textures the shaders are given and held against the pure formula
   (nw_pcvolume_weigh), probe by probe; and when the pass runs, and when the textures are the bake's own. No game
   data. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "gfx/packet.h"
#include "gfx/pcprog.h"
#include "gfx/pcvolume.h"

#define CHECK(c)                                                                                             \
    do {                                                                                                     \
        if (!(c)) {                                                                                          \
            fprintf(stderr, "pcvolume-gl:%d: %s\n", __LINE__, #c);                                           \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (0)

#define GL_TEXTURE_BINDING_3D 0x806A

enum { NX = 5, NY = 4, NZ = 3, PROBES = NX * NY * NZ };

/* The frame being built is the test's own. */
static NwPacket packet;

NwPacket *nw_packet_building(void)
{
    return &packet;
}

static float probe[PROBES][16], response[PROBES][16];
static float read_back[4][PROBES][4];
static GLuint lit;               /* the objects' program, which reads the volume */
static NwPcVolumeLocations where; /* its volume uniforms */

/* Values a half float holds exactly, so that what the textures give is the formula's own numbers up to the last
   rounding of the sum. */
static float sixty_fourths(uint32_t *seed, int lo, int hi)
{
    *seed = *seed * 1664525u + 1013904223u;
    return (float)(lo + (int)((*seed >> 8) % (uint32_t)(hi - lo + 1))) / 64.0f;
}

static void fill(void)
{
    uint32_t seed = 12345u;
    for (int i = 0; i < PROBES; i++) {
        const float w = i % 7 == 3 ? 0.0f : i % 5 == 1 ? 0.5f : 1.0f;
        for (int k = 0; k < 16; k++) {
            probe[i][k] = (k & 3) == 3 ? 0.0f : w * sixty_fourths(&seed, k < 4 ? 0 : -64, 128);
            response[i][k] = w * sixty_fourths(&seed, (k & 3) ? -128 : 0, 128);
        }
        probe[i][3] = w;
    }
}

/* The textures a shader is given this frame, units 7 to 10, into read_back; false when none is bound. */
static bool bound(void)
{
    glUseProgram(lit);
    nw_pcvolume_bind(&where);
    bool any = false;
    for (int k = 0; k < 4; k++) {
        GLint name = 0;
        glActiveTexture(GL_TEXTURE0 + 7 + (GLenum)k);
        glGetIntegerv(GL_TEXTURE_BINDING_3D, &name);
        if (name) {
            glGetTexImage(GL_TEXTURE_3D, 0, GL_RGBA, GL_FLOAT, read_back[k]);
            any = true;
        }
    }
    glActiveTexture(GL_TEXTURE0);
    return any;
}

/* How far read_back is from the probes weighed for these colours (NULL: as baked), past what a half float's
   rounding allows; and how many of its numbers differ from the bake's at all. */
static double apart(const NwPcVolume *v, const float colour[NW_PCVOLUME_COLOURS][3], uint32_t *moved)
{
    double worst = 0.0;
    *moved = 0;
    for (int i = 0; i < PROBES; i++) {
        float want[16];
        if (colour) {
            nw_pcvolume_weigh(probe[i], response[i], v->moment, colour, want);
        } else {
            memcpy(want, probe[i], sizeof(want));
        }
        for (int k = 0; k < 16; k++) {
            const float got = read_back[k >> 2][i][k & 3];
            worst = fmax(worst, fabs((double)got - want[k]) - 1e-3 * fabs((double)want[k]) - 1e-6);
            *moved += got != probe[i][k];
        }
    }
    return worst;
}

/* The game's next step with the sky it had: a hand-over of its own, unlike a packet drawn a second time. */
static void step(void)
{
    float same[NW_PCVOLUME_COLOURS][3];
    memcpy(same, packet.pcvolume.colour, sizeof(same));
    nw_rndr_pc_volume_sky(same);
}

static int tests(void)
{
    fill();
    NwPcVolume v = { .origin = { 0.0f, 0.0f, 0.0f }, .cell = 2.0f, .n = { NX, NY, NZ }, .probe = probe, .serial = 1,
                     .response = response,
                     .moment = { { 0.25f, 0.5f, 1.0f }, { 0.75f, 0.75f, 0.5f }, { 0.25f, 0.125f, 0.0f }, { 4.0f, 3.0f, 2.0f } } };
    const float dusk[NW_PCVOLUME_COLOURS][3] = { { 0.0625f, 0.0625f, 0.25f }, { 1.0f, 0.375f, 0.125f },
                                                 { 0.125f, 0.0625f, 0.0f }, { 1.5f, 0.5f, 0.0f } };
    const float night[NW_PCVOLUME_COLOURS][3] = { { 0.0f, 0.0f, 0.0625f }, { 0.0f, 0.03125f, 0.0625f },
                                                  { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } };
    uint32_t moved;
    packet.pcworld.on = true;
    packet.pcworld.indirect = 2;

    /* No sky this frame: the bake, and nothing drawn. */
    nw_rndr_pc_volume(&v);
    CHECK(!nw_pcvolume_frame(&packet) && nw_pcvolume_active() && bound());
    CHECK(apart(&v, NULL, &moved) <= 0.0 && moved == 0);
    /* The sky as the bake had it: the same. */
    nw_rndr_pc_volume_sky(v.moment);
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, NULL, &moved) <= 0.0 && moved == 0);
    /* The same to the last digits of a float, as the game's products give it: still the bake. */
    float digits[NW_PCVOLUME_COLOURS][3];
    for (int t = 0; t < NW_PCVOLUME_COLOURS; t++) {
        for (int c = 0; c < 3; c++) {
            digits[t][c] = nextafterf(v.moment[t][c], (t + c) & 1 ? 8.0f : -8.0f);
        }
    }
    nw_rndr_pc_volume_sky(digits);
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, NULL, &moved) <= 0.0 && moved == 0);
    /* Another sky: drawn once, and every probe is the formula's. */
    nw_rndr_pc_volume_sky(dusk);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, dusk, &moved) <= 0.0 && moved > PROBES * 6);
    printf("pcvolume-gl: %u of %u numbers moved by the dusk sky\n", moved, PROBES * 16);
    /* The same sky the frame after: not drawn again. */
    step();
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, dusk, &moved) <= 0.0);
    /* A sky a hair from it, as a drive gives frame after frame: not worth a draw while it moves, and met exactly
       the frame it rests. */
    float hair[NW_PCVOLUME_COLOURS][3];
    memcpy(hair, dusk, sizeof(hair));
    hair[NW_PCVOLUME_HORIZON][0] *= 1.0f + 1.0f / 1024.0f;
    hair[NW_PCVOLUME_SUN][1] *= 1.0f - 1.0f / 512.0f;
    nw_rndr_pc_volume_sky(hair);
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, dusk, &moved) <= 0.0);
    /* The same packet drawn again between two steps of the game is not a sky at rest: a sky that moves at every
       step would be weighed at every step. */
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, dusk, &moved) <= 0.0);
    step();
    CHECK(nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, hair, &moved) <= 0.0);
    step();
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    /* Under a wireframe view the probes are still whole. */
    float wire[NW_PCVOLUME_COLOURS][3];
    memcpy(wire, night, sizeof(wire));
    wire[NW_PCVOLUME_ZENITH][0] = 0.5f;
    glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    nw_rndr_pc_volume_sky(wire);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    CHECK(apart(&v, wire, &moved) <= 0.0);
    nw_rndr_pc_volume_sky(hair);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    /* One that moved enough to show is met at once. */
    hair[NW_PCVOLUME_ZENITH][2] *= 1.0f + 1.0f / 128.0f;
    nw_rndr_pc_volume_sky(hair);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, hair, &moved) <= 0.0);
    /* A third sky, then the bake's own again, then the third: each is what the shaders get. */
    nw_rndr_pc_volume_sky(night);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, night, &moved) <= 0.0 && apart(&v, dusk, &moved) > 1e-3);
    nw_rndr_pc_volume_sky(v.moment);
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, NULL, &moved) <= 0.0 && moved == 0);
    nw_rndr_pc_volume_sky(night);
    CHECK(!nw_pcvolume_frame(&packet) && bound()); /* still there from two frames ago */
    CHECK(apart(&v, night, &moved) <= 0.0);
    /* A frame whose sky says nothing (the profile off): the bake. */
    packet.pcvolume.sky = false;
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, NULL, &moved) <= 0.0 && moved == 0);
    /* The level's lights do not take the volume: nothing is bound, nothing drawn. */
    nw_rndr_pc_volume_sky(dusk);
    packet.pcworld.indirect = 0;
    CHECK(!nw_pcvolume_frame(&packet) && !nw_pcvolume_active() && !bound());
    packet.pcworld.indirect = 2;

    /* Another volume, with other responses: weighed afresh although the sky is the one before. */
    for (int i = 0; i < PROBES; i++) {
        for (int k = 0; k < 16; k++) {
            response[i][k] = -0.5f * response[i][k];
        }
    }
    v.serial = 2;
    nw_rndr_pc_volume(&v);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, dusk, &moved) <= 0.0 && moved > PROBES * 6);
    /* A volume without responses is one moment whatever the sky. */
    v.serial = 3;
    v.response = NULL;
    nw_rndr_pc_volume(&v);
    nw_rndr_pc_volume_sky(dusk);
    CHECK(!nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, NULL, &moved) <= 0.0 && moved == 0);
    /* And the one before it again, as a scene's volume comes back with its own serial: its textures are new ones,
       and the pass must draw into those. */
    v.serial = 2;
    v.response = response;
    nw_rndr_pc_volume(&v);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, dusk, &moved) <= 0.0 && moved > PROBES * 6);
    /* A third. */
    v.serial = 4;
    nw_rndr_pc_volume(&v);
    CHECK(nw_pcvolume_frame(&packet) && bound());
    CHECK(apart(&v, dusk, &moved) <= 0.0 && moved > PROBES * 6);
    CHECK(glGetError() == 0);
    return 0;
}

/* What weighing a level-sized volume costs: `--bench nx ny nz`. */
static void bench(int nx, int ny, int nz)
{
    const size_t count = (size_t)nx * ny * nz;
    float (*p)[16] = calloc(count, sizeof(*p)), (*r)[16] = calloc(count, sizeof(*r));
    for (size_t i = 0; p && r && i < count; i++) {
        for (int k = 0; k < 16; k++) {
            p[i][k] = (float)((i + (size_t)k) % 17) / 16.0f;
            r[i][k] = (float)((i * 3 + (size_t)k) % 13) / 16.0f;
        }
    }
    NwPcVolume v = { .cell = 2.0f, .n = { (uint32_t)nx, (uint32_t)ny, (uint32_t)nz }, .probe = p, .serial = 100,
                     .response = r };
    float colour[NW_PCVOLUME_COLOURS][3] = { { 0 } };
    void (*finish)(void) = (void (*)(void))SDL_GL_GetProcAddress("glFinish");
    packet.pcworld.on = true;
    packet.pcworld.indirect = 2;
    nw_rndr_pc_volume(&v);
    colour[0][0] = 0.5f;
    nw_rndr_pc_volume_sky(colour);
    nw_pcvolume_frame(&packet); /* the upload, the program */
    finish();
    enum { FRAMES = 200 };
    Uint64 start = SDL_GetTicksNS();
    for (int f = 0; f < FRAMES; f++) {
        colour[0][0] = 0.5f + (float)(f + 1) / 64.0f; /* far enough each time to be weighed */
        nw_rndr_pc_volume_sky(colour);
        nw_pcvolume_frame(&packet);
        finish();
    }
    printf("pcvolume-gl: %d x %d x %d (%zu probes): %.3f ms a sky\n", nx, ny, nz, count,
           (double)(SDL_GetTicksNS() - start) / 1e6 / FRAMES);
    free(p);
    free(r);
}

int main(int argc, char **argv)
{
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return 77;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_Window *w = SDL_CreateWindow("volume test", 32, 32, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    SDL_GLContext context = w ? SDL_GL_CreateContext(w) : NULL;
    if (!context || !nw_gl_load()) {
        return 77;
    }
    printf("pcvolume-gl: %s\n", glGetString(GL_RENDERER));
    lit = nw_pc_program("pclit.vert.glsl", "pclit.frag.glsl", "pcshadow.glsl pcvolume.glsl pctone.glsl pcworld.glsl",
                        false);
    if (!lit) {
        fprintf(stderr, "pcvolume-gl: the objects' program did not build\n");
        return 1;
    }
    nw_pcvolume_locate(lit, &where);
    int result = 0;
    if (argc > 4 && !strcmp(argv[1], "--bench")) {
        bench(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]));
    } else {
        result = tests();
        if (!result) {
            printf("pcvolume-gl: ok\n");
        }
    }
    nw_pcvolume_shutdown();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(w);
    SDL_Quit();
    return result;
}
