/* NuSkyPC (src/port/skypc, docs/formats/sky.md): the guide's examples read, everything the guide calls an error
   refused with its line, and the formulas at known points. No GL, no game. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "port/skypc/nuskypc.h"

static int failures;

#define CHECK(c)                                                                                                       \
    do {                                                                                                               \
        if (!(c)) {                                                                                                    \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c);                                                    \
            failures++;                                                                                                \
        }                                                                                                              \
    } while (0)

static const char example[] =
    "sky 1\n"
    "background {\n    model gradient\n    zenith 0.12 0.32 0.70\n    horizon 0.65 0.76 0.90\n"
    "    ground 0.18 0.12 0.08\n    power 0.6\n}\n"
    "sun {\n    light \"sun\"\n    azimuth 140\n    elevation 35\n    diameter 0.8\n    glow 0.15\n    strength 1\n"
    "    tint 1 1 1\n}\n"
    "fog {\n    source file\n    model cosine\n    near 3\n    far 16\n    colour 0.32 0.20 0\n    opacity 0.5\n}\n"
    "bake {\n    scale 1\n    sun off\n}\n"
    "drive {\n    target \"sun.elevation\"\n    signal \"weather.sun_height\"\n    interpolation smooth\n"
    "    key 0 -8\n    key 1 55\n}\n";

#define GRADIENT "background {\n model gradient\n zenith 0 0 1\n horizon 1 1 1\n ground 0 0 0\n}\n"
#define SUN "sun {\n light \"sun\"\n}\n"
#define FILE_FOG "fog {\n source file\n near 3\n far 16\n colour 0.5 0.5 0.5\n}\n"

/* Each is wrong in one way; the second string is a piece of the reason the reader must give. */
static const char *const bad[][2] = {
    { "background {\n model scene\n}\n", "expected sky 1" },
    { "sky 2\n", "expected sky 1" },
    { "sky 1\nsky 1\n", "twice" },
    { "sky 1\nclouds {\n}\n", "unknown word" },
    { "sky 1\nfog {\n source game\n", "not closed" },
    { "sky 1\nfog {\n source game extra\n}\n", "unexpected" },
    { "sky 1\nfog {\n}\nfog {\n}\n", "twice" },
    { "sky 1\nbackground {\n zenith 0 0 1\n}\n", "go with model gradient" },
    { "sky 1\nbackground {\n model gradient\n zenith 0 0 1\n horizon 1 1 1\n}\n", "needs zenith, horizon and ground" },
    { "sky 1\nbackground {\n model gradient\n zenith 0 0 2\n horizon 1 1 1\n ground 0 0 0\n}\n", "from 0 to 1" },
    { "sky 1\nbackground {\n model gradient\n zenith 0 0 nan\n horizon 1 1 1\n ground 0 0 0\n}\n", "" },
    { "sky 1\nbackground {\n model gradient\n zenith 0 0 1\n horizon 1 1 1\n ground 0 0 0\n power 0\n}\n", "above 0" },
    { "sky 1\nbackground {\n model gradient\n zenith 0 0 1\n horizon 1 1 1\n ground 0 0 0\n power 9\n}\n", "up to 8" },
    { "sky 1\n" SUN, "needs background model gradient" },
    { "sky 1\n" GRADIENT "sun {\n azimuth 10\n}\n", "light is needed" },
    { "sky 1\n" GRADIENT "sun {\n light \"sun\"\n elevation 91\n}\n", "-90 to 90" },
    { "sky 1\n" GRADIENT "sun {\n light \"sun\"\n diameter 0\n}\n", "diameter" },
    { "sky 1\n" GRADIENT "sun {\n light \"sun\"\n glow 2\n}\n", "glow" },
    { "sky 1\n" GRADIENT "sun {\n light \"sun\"\n strength 65\n}\n", "0 to 64" },
    { "sky 1\nfog {\n source game\n near 3\n}\n", "go with source file" },
    { "sky 1\nfog {\n source game\n model exponential\n}\n", "exponential needs source file" },
    { "sky 1\nfog {\n source file\n near 3\n far 16\n}\n", "needs colour" },
    { "sky 1\nfog {\n source file\n colour 1 1 1\n near 3\n}\n", "needs near and far" },
    { "sky 1\nfog {\n source file\n colour 1 1 1\n near 16\n far 3\n}\n", "near is below far" },
    { "sky 1\nfog {\n source file\n colour 1 1 1\n near 0\n far 3\n}\n", "above 0" },
    { "sky 1\nfog {\n source file\n colour 1 1 1\n near 3\n far 16\n density 1\n}\n", "density goes with" },
    { "sky 1\nfog {\n source file\n model exponential\n colour 1 1 1\n}\n", "needs density" },
    { "sky 1\nfog {\n source file\n model exponential\n colour 1 1 1\n density 0.1\n near 3\n}\n", "go with model cosine" },
    { "sky 1\nfog {\n source file\n model off\n colour 1 1 1\n}\n", "model off takes no" },
    { "sky 1\nfog {\n source file\n colour 1 1 1\n near 3\n far 16\n opacity 1.5\n}\n", "0 to 1" },
    { "sky 1\nbake {\n}\n", "needs background model gradient" },
    { "sky 1\n" GRADIENT "bake {\n scale 65\n}\n", "0 to 64" },
    { "sky 1\n" GRADIENT "bake {\n sun on\n}\n", "needs a sun block" },
    { "sky 1\n" GRADIENT "drive {\n signal \"a\"\n key 0 1\n key 1 2\n}\n", "needs a target and a signal" },
    { "sky 1\n" GRADIENT "drive {\n target \"background.power\"\n key 0 1\n key 1 2\n}\n", "needs a target and a signal" },
    { "sky 1\n" GRADIENT "drive {\n target \"sun.glow\"\n signal \"a\"\n key 0 1\n key 1 2\n}\n", "not a value a drive" },
    { "sky 1\n" GRADIENT "drive {\n target \"sun.elevation\"\n signal \"a\"\n key 0 1\n key 1 2\n}\n", "needs a sun block" },
    { "sky 1\nfog {\n source game\n}\ndrive {\n target \"fog.near\"\n signal \"a\"\n key 0 1\n key 1 2\n}\n",
      "needs fog with source file" },
    { "sky 1\n" FILE_FOG "drive {\n target \"fog.density\"\n signal \"a\"\n key 0 1\n key 1 2\n}\n",
      "needs fog model exponential" },
    { "sky 1\n" GRADIENT "drive {\n target \"background.power\"\n signal \"a\"\n key 0 1\n}\n", "at least two keys" },
    { "sky 1\n" GRADIENT "drive {\n target \"background.power\"\n signal \"a\"\n key 0 1\n key 0 2\n}\n", "rising" },
    { "sky 1\n" GRADIENT "drive {\n target \"background.power\"\n signal \"a\"\n key 0 1\n key 1 9\n}\n", "up to 8" },
    { "sky 1\n" GRADIENT "drive {\n target \"background.power\"\n signal \"a\"\n key 0 1 1 1\n key 1 2\n}\n", "one value" },
    { "sky 1\n" GRADIENT "drive {\n target \"background.zenith\"\n signal \"a\"\n key 0 1\n key 1 2\n}\n", "three values" },
    { "sky 1\n" GRADIENT "drive {\n target \"background.power\"\n signal \"a\"\n key 0 1\n key 1 2\n}\n"
      "drive {\n target \"background.power\"\n signal \"b\"\n key 0 1\n key 1 2\n}\n", "already driven" },
};

static NUSKYPC_s *load(const char *text, NUCOREPCERROR_s *error)
{
    return NuSkyPCLoad(text, strlen(text), "test_pc.sky", error);
}

typedef struct Signals {
    const char *name[4];
    float value[4];
    int count;
} Signals;

static bool find(void *user, const char *name, float *value)
{
    const Signals *s = user;
    for (int i = 0; i < s->count; i++) {
        if (!strcmp(s->name[i], name)) {
            *value = s->value[i];
            return true;
        }
    }
    return false;
}

static bool near(float a, float b, float tolerance)
{
    return fabsf(a - b) <= tolerance;
}

int main(void)
{
    NUCOREPCERROR_s error = { { 0 } };
    NUSKYPC_s *s = load(example, &error);
    CHECK(s);
    if (!s) {
        fprintf(stderr, "%s\n", error.text);
        return 1;
    }
    CHECK(s->background.model == NUSKYPC_BACKGROUND_GRADIENT && s->background.power == 0.6f);
    CHECK(!strcmp(s->sun.light, "sun") && s->sun.has_azimuth && s->sun.has_elevation && s->sun.diameter == 0.8f);
    CHECK(s->fog.source == NUSKYPC_FOG_FILE && s->fog.model == NUSKYPC_FOG_COSINE && s->fog.far == 16.0f);
    CHECK(s->bake.present && s->bake.scale == 1.0f && !s->bake.sun);
    CHECK(s->drive_count == 1 && s->drives[0].target == NUSKYPC_SUN_ELEVATION && s->drives[0].key_count == 2);

    /* The drive: no signal, the file's elevation and the drive reported missing; then its ends and its middle. */
    NUSKYPCSTATE_s st;
    Signals none = { .count = 0 }, sig = { { "weather.sun_height" }, { 0.5f }, 1 };
    NuSkyPCEvaluate(s, find, &none, &st);
    CHECK(st.missing == 1 && st.elevation == 35.0f && st.gradient && st.sun && st.fog);
    NuSkyPCEvaluate(s, NULL, NULL, &st);
    CHECK(st.missing == 1 && st.elevation == 35.0f);
    NuSkyPCEvaluate(s, find, &sig, &st);
    CHECK(st.missing == 0 && near(st.elevation, 23.5f, 1e-4f)); /* smooth is 0.5 at 0.5 */
    sig.value[0] = 0.25f;
    NuSkyPCEvaluate(s, find, &sig, &st);
    CHECK(near(st.elevation, -8.0f + 63.0f * 0.15625f, 1e-4f)); /* u u (3 - 2u) at 0.25 */
    sig.value[0] = -3.0f;
    NuSkyPCEvaluate(s, find, &sig, &st);
    CHECK(st.elevation == -8.0f);
    sig.value[0] = 7.0f;
    NuSkyPCEvaluate(s, find, &sig, &st);
    CHECK(st.elevation == 55.0f);
    sig.value[0] = NAN;
    NuSkyPCEvaluate(s, find, &sig, &st);
    CHECK(st.missing == 1 && st.elevation == 35.0f);
    /* The same state twice: nothing accumulates. */
    NUSKYPCSTATE_s again;
    sig.value[0] = 0.5f;
    NuSkyPCEvaluate(s, find, &sig, &st);
    NuSkyPCEvaluate(s, find, &sig, &again);
    CHECK(!memcmp(&st, &again, sizeof(st)));
    /* Colours are decoded once. */
    CHECK(near(st.zenith[2], powf(0.70f, 2.2f), 1e-6f) && near(st.fog_colour[0], powf(0.32f, 2.2f), 1e-6f));
    CHECK(st.fog_colour_display[0] == 0.32f && st.tint[0] == 1.0f);
    NuSkyPCFree(s);

    s = load("sky 1\nfog {\n    source game\n}\n", &error);
    CHECK(s && s->fog.present && s->fog.source == NUSKYPC_FOG_GAME && s->fog.model == NUSKYPC_FOG_COSINE &&
          !s->background.present && !s->sun.present);
    NuSkyPCFree(s);
    s = load("; nothing but the version\nsky 1\n", &error);
    CHECK(s && !s->fog.present);
    NuSkyPCFree(s);

    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        error.text[0] = '\0';
        s = load(bad[i][0], &error);
        if (s || !strstr(error.text, bad[i][1]) || !strstr(error.text, "test_pc.sky")) {
            fprintf(stderr, "bad fixture %u: %s\n", (unsigned)i, s ? "accepted" : error.text);
            failures++;
        }
        NuSkyPCFree(s);
    }

    /* Step, linear, colour keys and crossing fog ends. */
    s = load("sky 1\n" GRADIENT FILE_FOG
             "drive {\n target \"background.power\"\n signal \"p\"\n interpolation step\n key 0 1\n key 1 2\n key 2 4\n}\n"
             "drive {\n target \"background.zenith\"\n signal \"c\"\n key 0 0 0 0\n key 1 1 0.5 0\n}\n"
             "drive {\n target \"fog.near\"\n signal \"n\"\n key 0 3\n key 1 30\n}\n",
             &error);
    CHECK(s);
    if (s) {
        Signals v = { { "p", "c", "n" }, { 1.5f, 0.5f, 0.0f }, 3 };
        NuSkyPCEvaluate(s, find, &v, &st);
        CHECK(st.power == 2.0f && !st.crossed && st.fog_near == 3.0f);
        CHECK(near(st.zenith[0], 0.5f, 1e-6f) && near(st.zenith[1], 0.5f * powf(0.5f, 2.2f), 1e-6f));
        v.value[0] = 2.0f;
        v.value[2] = 1.0f; /* near 30 past far 16 */
        NuSkyPCEvaluate(s, find, &v, &st);
        CHECK(st.power == 4.0f && st.crossed && st.fog_near == 3.0f && st.fog_far == 16.0f);
        /* The gradient: zenith up, ground down, the horizon between; power 1 here. */
        float c[3];
        NUSKYPCSTATE_s plain;
        NuSkyPCEvaluate(s, NULL, NULL, &plain);
        NuSkyPCBackground(&plain, (const float[3]){ 0, 1, 0 }, c);
        CHECK(c[0] == 0.0f && c[2] == 1.0f);
        NuSkyPCBackground(&plain, (const float[3]){ 1, 0, 0 }, c);
        CHECK(c[0] == 1.0f && c[1] == 1.0f && c[2] == 1.0f);
        NuSkyPCBackground(&plain, (const float[3]){ 0, -1, 0 }, c);
        CHECK(c[0] == 0.0f && c[2] == 0.0f);
        NuSkyPCBackground(&plain, (const float[3]){ 0.8660254f, 0.5f, 0 }, c);
        CHECK(near(c[0], 0.5f, 1e-6f) && near(c[2], 1.0f, 1e-6f));
        NuSkyPCBackground(&plain, (const float[3]){ 0.8660254f, -0.5f, 0 }, c);
        CHECK(near(c[0], 0.5f, 1e-6f) && near(c[2], 0.5f, 1e-6f));
    }
    NuSkyPCFree(s);

    /* The sun: +Z at azimuth 0, +X at 90, up at elevation 90; angles and direction agree both ways. */
    float d[3], a, e;
    NuSkyPCSunDirection(0.0f, 0.0f, d);
    CHECK(near(d[0], 0, 1e-6f) && near(d[1], 0, 1e-6f) && near(d[2], 1, 1e-6f));
    NuSkyPCSunDirection(90.0f, 0.0f, d);
    CHECK(near(d[0], 1, 1e-6f) && near(d[2], 0, 1e-6f));
    NuSkyPCSunDirection(140.0f, 35.0f, d);
    NuSkyPCSunAngles(d, &a, &e);
    CHECK(near(a, 140.0f, 1e-3f) && near(e, 35.0f, 1e-3f));
    NuSkyPCSunAngles((const float[3]){ 0, 2, 0 }, &a, &e);
    CHECK(a == 0.0f && near(e, 90.0f, 1e-4f));
    /* The disc: full inside its radius, the halo's glow at its rim falling to nothing at four radii. */
    NUSKYPCSTATE_s sun = { .diameter = 2.0f, .glow = 0.5f };
    const float up[3] = { 0, 1, 0 };
    CHECK(NuSkyPCSunDisc(&sun, up, up, 0.0f) == 1.0f);
    NuSkyPCSunDirection(0.0f, 90.0f - 0.9f, d);
    CHECK(NuSkyPCSunDisc(&sun, up, d, 0.0f) == 1.0f);
    NuSkyPCSunDirection(0.0f, 90.0f - 1.1f, d);
    CHECK(near(NuSkyPCSunDisc(&sun, up, d, 0.0f), 0.5f, 0.01f));
    NuSkyPCSunDirection(0.0f, 90.0f - 2.5f, d);
    CHECK(near(NuSkyPCSunDisc(&sun, up, d, 0.0f), 0.25f, 1e-3f)); /* halfway through the halo */
    NuSkyPCSunDirection(0.0f, 90.0f - 4.1f, d);
    CHECK(NuSkyPCSunDisc(&sun, up, d, 0.0f) == 0.0f);

    /* The fog: nothing before near, all its opacity from far, half of it halfway; no range, no fog. */
    CHECK(NuSkyPCFogAlpha(NUSKYPC_FOG_COSINE, 3, 16, 0.5f, 0, 2.0f, 0) == 0.0f);
    CHECK(near(NuSkyPCFogAlpha(NUSKYPC_FOG_COSINE, 3, 16, 0.5f, 0, 9.5f, 0), 0.25f, 1e-6f));
    CHECK(near(NuSkyPCFogAlpha(NUSKYPC_FOG_COSINE, 3, 16, 0.5f, 0, 99.0f, 0), 0.5f, 1e-6f));
    CHECK(NuSkyPCFogAlpha(NUSKYPC_FOG_COSINE, 16, 16, 1, 0, 99.0f, 0) == 0.0f);
    CHECK(near(NuSkyPCFogAlpha(NUSKYPC_FOG_EXPONENTIAL, 0, 0, 1, 0.1f, 0, 10.0f), 1.0f - expf(-1.0f), 1e-6f));
    CHECK(NuSkyPCFogAlpha(NUSKYPC_FOG_OFF, 3, 16, 1, 1, 99.0f, 99.0f) == 0.0f);
    /* The game's own: the same cosine; in steps on an 8-bit frame, whole only from far on, where an opacity of
       one step lays nothing before the curve's half and a 128th from there. */
    const float full = 64.0f * 255.0f / 16384.0f, one = 255.0f / 16384.0f;
    CHECK(NuSkyPCGameFogAlpha(3, 16, full, 3.0f, false) == 0.0f);
    CHECK(near(NuSkyPCGameFogAlpha(3, 16, full, 9.5f, false), full * 0.5f, 1e-6f));
    CHECK(NuSkyPCGameFogAlpha(3, 16, full, 99.0f, false) == full);
    CHECK(NuSkyPCGameFogAlpha(16, 16, full, 99.0f, false) == 0.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, full, 99.0f, true) == 127.0f / 128.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, full, 16.0f, true) == 127.0f / 128.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, full, 15.99f, true) == 126.0f / 128.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, full, 9.55f, true) == 63.0f / 128.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, one, 9.0f, true) == 0.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, one, 10.0f, true) == 1.0f / 128.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, one, 99.0f, true) == 1.0f / 128.0f);
    CHECK(NuSkyPCGameFogAlpha(3, 16, 0.0f, 99.0f, true) == 0.0f);

    /* A light's colour as linear radiance: decoded under 1, the excess past 1 kept as intensity. */
    float lit[3];
    NuSkyPCLight((const float[3]){ 0.5f, 1.0f, 0.0f }, lit);
    CHECK(near(lit[0], powf(0.5f, 2.2f), 1e-6f) && lit[1] == 1.0f && lit[2] == 0.0f);
    NuSkyPCLight((const float[3]){ 2.0f, 1.0f, 0.5f }, lit);
    CHECK(lit[0] == 2.0f && near(lit[1], powf(0.5f, 2.2f) * 2.0f, 1e-6f) && near(lit[2], powf(0.25f, 2.2f) * 2.0f, 1e-6f));
    /* What the sun adds to the sky, the shader's mix(background + sun x halo, sun, disc) less the background. */
    const float sun_colour[3] = { 4.0f, 2.0f, 1.0f }, sky_colour[3] = { 0.5f, 0.5f, 0.5f };
    float adds[3];
    NuSkyPCSunAdds(&sun, up, sun_colour, up, sky_colour, adds);
    CHECK(adds[0] == 3.5f && adds[1] == 1.5f && adds[2] == 0.5f);
    NuSkyPCSunDirection(0.0f, 90.0f - 2.5f, d);
    NuSkyPCSunAdds(&sun, up, sun_colour, d, sky_colour, adds);
    CHECK(near(adds[0], 4.0f * 0.25f, 4e-3f) && near(adds[2], 0.25f, 1e-3f));
    NuSkyPCSunDirection(0.0f, 90.0f - 4.1f, d);
    NuSkyPCSunAdds(&sun, up, sun_colour, d, sky_colour, adds);
    CHECK(adds[0] == 0.0f && adds[1] == 0.0f && adds[2] == 0.0f);
    /* The same sky as a sum of its colours, for a bake that keeps each colour's share: the weights times the colours
       are the background and what the sun adds, in the disc, in the halo and outside, above and below the horizon. */
    NUSKYPCSTATE_s sum = { .gradient = true, .zenith = { 0.1f, 0.2f, 0.9f }, .horizon = { 0.8f, 0.7f, 0.6f },
                           .ground = { 0.3f, 0.2f, 0.1f }, .power = 1.7f, .diameter = 6.0f, .glow = 0.5f };
    float towards[3];
    NuSkyPCSunDirection(40.0f, 25.0f, towards);
    for (int i = 0; i < 400; i++) {
        float e[3], w[4], back[3], want[3];
        /* (every fourth direction near the sun, so that the disc and the halo are met) */
        if (i % 4 == 0) {
            NuSkyPCSunDirection(40.0f + (float)(i % 28) - 14.0f, 25.0f + (float)(i % 36) * 0.5f - 9.0f, e);
        } else {
            NuSkyPCSunDirection((float)i * 37.0f, (float)(i % 19) * 10.0f - 90.0f, e);
        }
        NuSkyPCBackground(&sum, e, back);
        NuSkyPCBackgroundWeights(&sum, e, w);
        for (int k = 0; k < 3; k++) {
            CHECK(near(w[0] * sum.zenith[k] + w[1] * sum.horizon[k] + w[2] * sum.ground[k], back[k], 1e-6f));
        }
        CHECK(near(w[0] + w[1] + w[2], 1.0f, 1e-6f) && (e[1] >= 0.0f ? w[2] : w[0]) == 0.0f);
        NuSkyPCSunAdds(&sum, towards, sun_colour, e, back, want);
        NuSkyPCSunWeights(&sum, towards, e, w);
        for (int k = 0; k < 3; k++) {
            CHECK(near(w[0] * sum.zenith[k] + w[1] * sum.horizon[k] + w[2] * sum.ground[k] + w[3] * sun_colour[k],
                       want[k], 2e-6f));
        }
    }

    /* The level's sun from its lights' text, for a bake: the first global directional light, by the profile's
       name; its colour times its intensity and the level's sun_scale, whose default is the game's. */
    static const char lights[] =
        "lgt 2\nmode pc ; the PC's own lights\n"
        "light {\n name \"amb\"\n type ambient\n scope global\n colour 0.2 0.2 0.2\n}\n"
        "light {\n name \"lamp\"\n type point\n pos 1 2 3\n radius 4\n colour 1 1 1\n}\n"
        "light {\n    name \"sun\"\n    type directional\n    scope global\n    dir 0 0.6 0.8\n"
        "    colour 1 0.5 0.25\n    intensity 2 ; twice\n}\n"
        "light {\n name \"moon\"\n type directional\n scope global\n dir 0 1 0\n colour 0 0 1\n}\n";
    char text[1024];
    NUSKYPCLGTSUN_s light;
    NUCOREPCERROR_s why = { { 0 } };
    CHECK(NuSkyPCLgtSun(lights, strlen(lights), "t.lgt", "sun", &light, &why));
    CHECK(light.dir[0] == 0.0f && light.dir[1] == 0.6f && light.dir[2] == 0.8f);
    CHECK(light.colour[0] == 2.0f && light.colour[1] == 1.0f && light.colour[2] == 0.5f);
    snprintf(text, sizeof(text), "%slevel {\n shadows on\n sun_scale 0.5\n}\n", lights);
    CHECK(NuSkyPCLgtSun(text, strlen(text), "t.lgt", "sun", &light, &why) && light.colour[0] == 1.0f &&
          light.colour[2] == 0.25f);
    /* Not a mode pc file: the game's sum over the three slots, one of them held by the lamp. */
    snprintf(text, sizeof(text), "lgt 1\nmode retail\n%s", strstr(lights, "light {"));
    CHECK(NuSkyPCLgtSun(text, strlen(text), "t.lgt", "sun", &light, &why) &&
          near(light.colour[0], 2.0f * 1.66f, 1e-5f));
    CHECK(!NuSkyPCLgtSun(lights, strlen(lights), "t.lgt", "moon", &light, &why) && strstr(why.text, "\"sun\""));
    CHECK(!NuSkyPCLgtSun(lights, 40, "t.lgt", "sun", &light, &why) && strstr(why.text, "no global directional"));
    snprintf(text, sizeof(text), "lgt 2\nmode pc\nlight {\n name \"sun\"\n type directional\n scope global\n"
                                 " dir 0 2 0\n colour 1 1 1\n}\n");
    CHECK(!NuSkyPCLgtSun(text, strlen(text), "t.lgt", "sun", &light, &why) && strstr(why.text, "length 1"));
    snprintf(text, sizeof(text), "lgt 2\nmode pc\nlight {\n name \"sun\"\n type directional\n scope global\n"
                                 " dir 0 1 0\n colour 1 x 1\n}\n");
    CHECK(!NuSkyPCLgtSun(text, strlen(text), "t.lgt", "sun", &light, &why) && strstr(why.text, "t.lgt:8"));
    /* A very small sun, as the bake aims at it: rays inside the disc count as inside, those just past it as outside,
       although the cosine of so small an angle is 1 to a float. */
    {
        NUSKYPCSTATE_s tiny;
        memset(&tiny, 0, sizeof(tiny));
        tiny.sun = true;
        tiny.diameter = 0.04f;
        const double len = sqrt(0.7 * 0.7 + 0.1 * 0.1 + 0.7 * 0.7), radius = 0.02 * 3.14159265358979323846 / 180.0;
        const double n[3] = { -0.7 / len, 0.1 / len, 0.7 / len }, ul = sqrt(n[2] * n[2] + n[0] * n[0]);
        const double u[3] = { n[2] / ul, 0.0, -n[0] / ul };
        const double v[3] = { n[1] * u[2] - n[2] * u[1], n[2] * u[0] - n[0] * u[2], n[0] * u[1] - n[1] * u[0] };
        const float to[3] = { (float)n[0], (float)n[1], (float)n[2] };
        int inside = 0, outside = 0;
        for (int i = 0; i < 64; i++) {
            const double phi = 2.39996322972865332 * i;
            for (int past = 0; past < 2; past++) {
                const double a = radius * (past ? 1.05 : sqrt((i + 0.5) / 64.0));
                float d[3], w[4];
                for (int k = 0; k < 3; k++) {
                    d[k] = (float)(cos(a) * n[k] + sin(a) * (cos(phi) * u[k] + sin(phi) * v[k]));
                }
                NuSkyPCSunWeights(&tiny, to, d, w);
                inside += !past && w[3] == 1.0f;
                outside += past && w[3] == 0.0f;
            }
        }
        CHECK(inside == 64 && outside == 64);
    }
    /* Finite words whose product is not: refused, not baked as an infinite sun. */
    snprintf(text, sizeof(text), "lgt 2\nmode pc\nlight {\n name \"sun\"\n type directional\n scope global\n"
                                 " dir 0 1 0\n colour 1e38 1 1\n intensity 8\n}\n");
    CHECK(!NuSkyPCLgtSun(text, strlen(text), "t.lgt", "sun", &light, &why) && strstr(why.text, "past what"));

    printf("skypc: %u bad fixtures refused; %s\n", (unsigned)(sizeof(bad) / sizeof(*bad)), failures ? "FAILED" : "ok");
    return failures != 0;
}
