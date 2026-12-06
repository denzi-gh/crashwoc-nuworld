/* nuworld_irrv_bake: a scene's irradiance volume, from its .GSP to an .irrv file whose tables a scene writer embeds
   as IRRV and IRRP (docs/gsp-spec.md, section 4; docs/formats/lgt.md). The bake itself is
   src/port/irrvbake; this spreads its probes over the processor's threads and writes the file.

   nuworld_irrv_bake <scene.GSP> -o <scene.irrv> [--sky r g b | --sky-file NAME_PC.SKY [--signal name value]...]
                     [--cell c] [--rays n] [--max-probes n] [--threads n] [--converted | --authored]
                     [--responses | --no-responses]

   --sky-file: the level's sky profile (docs/formats/sky.md) is what a ray that hits nothing sees: its gradient
   along the ray, times its bake.scale, and with `bake { sun on }` the sun's disc and halo in the colour of the
   global directional light of the NAME_PC.LGT beside the profile. A bake is one moment: every signal the profile's
   drives read is given its value here, by name.

   The responses (IRRM and IRRR after the volume): what each of the profile's colours gave every probe, so that the
   game weighs them again when a drive changes a colour and the indirect light follows. They are kept when a drive
   of the profile moves one of those colours, and --responses or --no-responses says otherwise. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "port/gsp/nugscnpc.h"
#include "port/irrvbake/nuirrvbake.h"
#include "port/skypc/nuskypc.h"

enum { CHUNK = 256 };

typedef struct Work {
    const NUIRRVBAKE_s *bake;
    float (*probes)[16];
    float (*responses)[16]; /* NULL: none kept */
    SDL_AtomicInt next;
    SDL_AtomicInt done;
} Work;

static int worker(void *data)
{
    Work *w = data;
    uint32_t total = NuIrrvBakeInfo(w->bake)->probes;
    for (;;) {
        uint32_t first = (uint32_t)SDL_AddAtomicInt(&w->next, CHUNK);
        if (first >= total) {
            return 0;
        }
        uint32_t count = SDL_min(CHUNK, total - first);
        NuIrrvBakeResponses(w->bake, first, count, w->probes + first, w->responses ? w->responses + first : NULL);
        SDL_AddAtomicInt(&w->done, (int)count);
    }
}

/* A number an option gives, whole: "0.5x", "abc" and nan are not numbers here. */
static bool number(const char *text, float *out)
{
    char *end;
    *out = strtof(text, &end);
    return end != text && !*end && isfinite(*out);
}

static bool whole(const char *text, uint32_t *out)
{
    char *end;
    const unsigned long long v = strtoull(text, &end, 10);
    *out = (uint32_t)v;
    return end != text && !*end && text[0] != '-' && v <= UINT32_MAX;
}

static int usage(void)
{
    fprintf(stderr, "usage: nuworld_irrv_bake <scene.GSP> -o <scene.irrv> [--sky r g b | --sky-file NAME_PC.SKY\n"
                    "                         [--signal name value]...] [--threads n] [--cell c] [--rays n] [--max-probes n]\n"
                    "                         [--converted | --authored] [--responses | --no-responses]\n"
                    "  --sky: what a ray that hits nothing sees, in the game's units: the level's global ambient\n"
                    "         (its NAME_PC.LGT ambient light with scope global); 0.5 0.5 0.5 when not given\n"
                    "  --sky-file: the level's sky profile instead: its gradient along each ray, and its sun when\n"
                    "         its bake block says `sun on` (from the NAME_PC.LGT beside it)\n"
                    "  --signal: the value of a signal the profile's drives read, for this bake\n"
                    "  --responses: with --sky-file, keep what each colour of the sky gave every probe, so that\n"
                    "         the game's indirect light follows the profile's drives; kept without asking when\n"
                    "         a drive moves one of those colours, and never with --no-responses\n");
    return 2;
}

/* -- A sky profile as the bake's sky ------------------------------------------------------------------------------ */

enum { SIGNALS = 32 };

typedef struct Signals {
    const char *name[SIGNALS];
    float value[SIGNALS];
    bool read[SIGNALS];
    int count;
} Signals;

static bool signal_of(void *user, const char *name, float *value)
{
    Signals *s = user;
    for (int i = 0; i < s->count; i++) {
        if (!strcmp(s->name[i], name)) {
            s->read[i] = true;
            *value = s->value[i];
            return true;
        }
    }
    return false;
}

/* The profile at the bake's moment. Read by every thread, written by none. */
typedef struct Sky {
    NUSKYPCSTATE_s state;
    float scale;
    float sun_dir[3], sun[3]; /* towards it; its colour, linear */
} Sky;

static void sky_at(void *user, const float d[3], float out[3])
{
    const Sky *sky = user;
    NuSkyPCBackground(&sky->state, d, out);
    for (int k = 0; k < 3; k++) {
        out[k] *= sky->scale;
    }
}

static void sun_at(void *user, const float d[3], float out[3])
{
    const Sky *sky = user;
    float background[3];
    NuSkyPCBackground(&sky->state, d, background);
    NuSkyPCSunAdds(&sky->state, sky->sun_dir, sky->sun, d, background, out);
    for (int k = 0; k < 3; k++) {
        out[k] *= sky->scale;
    }
}

/* The same sky as a sum of the profile's colours (the bake's responses). The scale is the colours', not the
   weights': the moment has it. */
static void sky_weights(void *user, const float d[3], float w[NUIRRVBAKE_TERMS])
{
    const Sky *sky = user;
    NuSkyPCBackgroundWeights(&sky->state, d, w);
    w[NUIRRVBAKE_SUN] = 0.0f;
}

static void sun_weights(void *user, const float d[3], float w[NUIRRVBAKE_TERMS])
{
    const Sky *sky = user;
    NuSkyPCSunWeights(&sky->state, sky->sun_dir, d, w);
}

/* NAME_PC.SKY's sibling NAME_PC.LGT; false when the profile's name does not end as a profile's does. */
static bool lights_beside(const char *sky_file, char *out, size_t size)
{
    size_t n = strlen(sky_file);
    if (n < 7 || n + 1 > size || SDL_strcasecmp(sky_file + n - 7, "_PC.SKY") != 0) {
        return false;
    }
    memcpy(out, sky_file, n + 1);
    memcpy(out + n - 3, sky_file[n - 1] == 'y' ? "lgt" : "LGT", 3);
    return true;
}

/* Reads the profile, gives its drives the signals of the command line and fills the bake's options. Says why not.
   responses: 1 kept, 0 not, -1 kept when a drive moves a colour the responses answer. moment: the bake's, when
   the responses are kept (o->sky_weights says so). */
static bool sky_profile(const char *file, Signals *signals, Sky *sky, NUIRRVBAKEOPTIONS_s *o, int responses,
                        NUIRRVBAKEMOMENT_s *moment)
{
    size_t size = 0;
    char *text = SDL_LoadFile(file, &size);
    if (!text) {
        fprintf(stderr, "%s: %s\n", file, SDL_GetError());
        return false;
    }
    NUCOREPCERROR_s error = { { 0 } };
    NUSKYPC_s *p = NuSkyPCLoad(text, size, file, &error);
    SDL_free(text);
    if (!p) {
        fprintf(stderr, "%s\n", error.text[0] ? error.text : "out of memory");
        return false;
    }
    bool ok = true;
    if (!p->background.present || p->background.model != NUSKYPC_BACKGROUND_GRADIENT) {
        fprintf(stderr, "%s: a bake needs a gradient background: `background model scene` is the scene's own "
                        "painted sky, which is no light a ray can see\n", file);
        ok = false;
    }
    NuSkyPCEvaluate(p, signal_of, signals, &sky->state);
    for (uint32_t i = 0; ok && i < p->drive_count; i++) {
        if (sky->state.missing & (1u << i)) {
            fprintf(stderr, "%s:%d: the drive of %s reads the signal \"%s\": give its value for this bake with "
                            "--signal %s <value>\n", file, p->drives[i].line, NuSkyPCTargetName(p->drives[i].target),
                    p->drives[i].signal, p->drives[i].signal);
            ok = false;
        }
    }
    for (int i = 0; ok && i < signals->count; i++) {
        if (!signals->read[i]) {
            fprintf(stderr, "%s: no drive reads the signal \"%s\" given with --signal\n", file, signals->name[i]);
            ok = false;
        }
    }
    sky->scale = p->bake.present ? p->bake.scale : 1.0f;
    const bool sun = ok && p->bake.present && p->bake.sun;
    if (sun) {
        /* The sun is the level's lights': their file beside the profile, never a guess. */
        char lights[1024];
        NUSKYPCLGTSUN_s light;
        size_t n = 0;
        char *lgt = lights_beside(file, lights, sizeof(lights)) ? SDL_LoadFile(lights, &n) : NULL;
        if (!lgt) {
            fprintf(stderr, "%s:%d: bake: sun on needs the level's lights beside the profile, NAME_PC.LGT beside "
                            "NAME_PC.SKY, and they cannot be read\n", file, p->bake.line);
            ok = false;
        } else if (!NuSkyPCLgtSun(lgt, n, lights, p->sun.light, &light, &error)) {
            fprintf(stderr, "%s\n", error.text);
            ok = false;
        }
        SDL_free(lgt);
        if (ok) {
            /* As the game holds it (port/skypc.c): the light's direction unless the profile gives an angle, each
               angle apart; the light's colour times the profile's strength and tint. Under the horizon, no sun. */
            float azimuth, elevation, colour[3];
            NuSkyPCSunAngles(light.dir, &azimuth, &elevation);
            memcpy(sky->sun_dir, light.dir, sizeof(sky->sun_dir));
            if (sky->state.sun_azimuth || sky->state.sun_elevation) {
                azimuth = sky->state.sun_azimuth ? sky->state.azimuth : azimuth;
                elevation = sky->state.sun_elevation ? sky->state.elevation : elevation;
                NuSkyPCSunDirection(azimuth, elevation, sky->sun_dir);
            }
            for (int k = 0; k < 3; k++) {
                colour[k] = light.colour[k] * sky->state.strength * NuSkyPCEncode(sky->state.tint[k]);
            }
            NuSkyPCLight(colour, sky->sun);
            if (elevation > 0.0f) {
                const float radius = 0.5f * sky->state.diameter * (3.14159265358979323846f / 180.0f);
                o->sun_at = sun_at;
                memcpy(o->sun_dir, sky->sun_dir, sizeof(o->sun_dir));
                o->sun_disc = radius;
                o->sun_halo = sky->state.glow > 0.0f ? 4.0f * radius : radius;
                printf("%s: sun \"%s\" at azimuth %g, elevation %g, in the bake\n", file, p->sun.light, azimuth,
                       elevation);
            } else {
                printf("%s: sun \"%s\" is under the horizon (elevation %g): none in the bake\n", file, p->sun.light,
                       elevation);
            }
        }
    }
    if (ok) {
        o->sky_at = sky_at;
        o->sky_user = sky;
        /* The drives the responses answer: the gradient's colours, and with a sun in the bake its strength, its
           tint and an elevation that takes it under the horizon. One that turns the sun finds its part of the bake
           where the bake had it. */
        bool moved = false, turned = false;
        for (uint32_t i = 0; i < p->drive_count; i++) {
            const int32_t t = p->drives[i].target;
            moved |= t == NUSKYPC_BACKGROUND_ZENITH || t == NUSKYPC_BACKGROUND_HORIZON || t == NUSKYPC_BACKGROUND_GROUND;
            moved |= o->sun_at && (t == NUSKYPC_SUN_STRENGTH || t == NUSKYPC_SUN_TINT || t == NUSKYPC_SUN_ELEVATION);
            turned |= o->sun_at && (t == NUSKYPC_SUN_AZIMUTH || t == NUSKYPC_SUN_ELEVATION);
        }
        if (responses > 0 || (responses < 0 && moved)) {
            o->sky_weights = sky_weights;
            o->sun_weights = o->sun_at ? sun_weights : NULL;
            memset(moment, 0, sizeof(*moment));
            for (int k = 0; k < 3; k++) {
                moment->colour[NUIRRVBAKE_ZENITH][k] = sky->state.zenith[k] * sky->scale;
                moment->colour[NUIRRVBAKE_HORIZON][k] = sky->state.horizon[k] * sky->scale;
                moment->colour[NUIRRVBAKE_GROUND][k] = sky->state.ground[k] * sky->scale;
                if (o->sun_at) {
                    moment->colour[NUIRRVBAKE_SUN][k] = sky->sun[k] * sky->scale;
                    moment->sun_dir[k] = sky->sun_dir[k];
                }
            }
            moment->power = sky->state.power;
            printf("%s: responses kept: the indirect light follows the sky's colours%s\n", file,
                   o->sun_at ? " and the sun's" : "");
            if (turned) {
                printf("%s: a drive turns the sun: its part of the indirect light stays where this bake has it, and "
                       "goes when the sun sets\n", file);
            }
            for (uint32_t i = 0; i < p->drive_count; i++) {
                if (p->drives[i].target == NUSKYPC_BACKGROUND_POWER) {
                    printf("%s:%d: the drive of background.power changes the gradient's shape, which the responses "
                           "hold as this bake has it\n", file, p->drives[i].line);
                }
            }
        }
    }
    NuSkyPCFree(p);
    return ok;
}

int main(int argc, char **argv)
{
    const char *in = NULL, *out = NULL, *sky_file = NULL;
    NUIRRVBAKEOPTIONS_s o = { .sky = { 0.5f, 0.5f, 0.5f }, .converted = -1 };
    bool sky = false;
    int threads = 0, responses = -1;
    NUIRRVBAKEMOMENT_s moment;
    static Signals signals;
    static Sky profile;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) {
            out = argv[++i];
        } else if (!strcmp(argv[i], "--sky") && i + 3 < argc) {
            for (int k = 0; k < 3; k++) {
                if (!number(argv[++i], &o.sky[k]) || o.sky[k] < 0.0f) {
                    fprintf(stderr, "--sky: three numbers, 0 or more\n");
                    return 2;
                }
            }
            sky = true;
        } else if (!strcmp(argv[i], "--sky-file") && i + 1 < argc && !sky_file) {
            sky_file = argv[++i];
        } else if (!strcmp(argv[i], "--signal") && i + 2 < argc) {
            char *end;
            float value = strtof(argv[i + 2], &end);
            if (signals.count == SIGNALS || end == argv[i + 2] || *end || !isfinite(value)) {
                fprintf(stderr, "--signal %s %s: a name and a finite number, %d at most\n", argv[i + 1], argv[i + 2],
                        SIGNALS);
                return 2;
            }
            for (int k = 0; k < signals.count; k++) {
                if (!strcmp(signals.name[k], argv[i + 1])) {
                    fprintf(stderr, "--signal %s: given twice\n", argv[i + 1]);
                    return 2;
                }
            }
            signals.name[signals.count] = argv[i + 1];
            signals.value[signals.count++] = value;
            i += 2;
        } else if (!strcmp(argv[i], "--cell") && i + 1 < argc) {
            if (!number(argv[++i], &o.cell)) {
                fprintf(stderr, "--cell: a number\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--rays") && i + 1 < argc) {
            if (!whole(argv[++i], &o.rays)) {
                fprintf(stderr, "--rays: a whole number\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--max-probes") && i + 1 < argc) {
            if (!whole(argv[++i], &o.max_probes)) {
                fprintf(stderr, "--max-probes: a whole number\n");
                return 2;
            }
        } else if (!strcmp(argv[i], "--threads") && i + 1 < argc) {
            uint32_t n;
            if (!whole(argv[++i], &n) || n > 4096) {
                fprintf(stderr, "--threads: a whole number\n");
                return 2;
            }
            threads = (int)n;
        } else if (!strcmp(argv[i], "--converted")) {
            o.converted = 1;
        } else if (!strcmp(argv[i], "--authored")) {
            o.converted = 0;
        } else if (!strcmp(argv[i], "--responses")) {
            responses = 1;
        } else if (!strcmp(argv[i], "--no-responses")) {
            responses = 0;
        } else if (argv[i][0] != '-' && !in) {
            in = argv[i];
        } else {
            return usage();
        }
    }
    if (!in || !out) {
        return usage();
    }
    if (sky && sky_file) {
        fprintf(stderr, "--sky and --sky-file are two answers to one question: what a ray that hits nothing sees\n");
        return 2;
    }
    if (signals.count && !sky_file) {
        fprintf(stderr, "--signal gives a sky profile's drives their values: it needs --sky-file\n");
        return 2;
    }
    if (responses > 0 && !sky_file) {
        fprintf(stderr, "--responses keeps what each colour of a sky profile gave: it needs --sky-file\n");
        return 2;
    }
    if (sky_file && !sky_profile(sky_file, &signals, &profile, &o, responses, &moment)) {
        return 1;
    }
    size_t size = 0;
    void *bytes = SDL_LoadFile(in, &size);
    if (!bytes) {
        fprintf(stderr, "%s: %s\n", in, SDL_GetError());
        return 1;
    }
    NUCOREPCERROR_s error = { { 0 } };
    NUGSCNPC_s *scene = NuGScnPCLoad(bytes, size, in, &error);
    SDL_free(bytes);
    if (!scene) {
        fprintf(stderr, "%s\n", error.text);
        return 1;
    }
    char message[256];
    NUIRRVBAKE_s *bake = NuIrrvBakeBegin(scene, &o, message, sizeof(message));
    NuGScnPCFree(scene);
    if (!bake) {
        fprintf(stderr, "%s: %s\n", in, message);
        return 1;
    }
    const NUIRRVBAKEINFO_s *info = NuIrrvBakeInfo(bake);
    printf("%s: %u triangles, %u x %u x %u probes every %g (origin %g %g %g), %s%s\n", in, info->triangles,
           info->n[0], info->n[1], info->n[2], info->cell, info->origin[0], info->origin[1], info->origin[2],
           info->flags & 1 ? "converted" : "authored", sky ? "" : sky_file ? ", the profile's sky" : ", sky 0.5 (no --sky)");
    if (info->skipped_textures) {
        printf("  %u meshes on textures the bake does not read (mid grey taken)\n", info->skipped_textures);
    }
    Work w = { .bake = bake, .probes = malloc((size_t)info->probes * sizeof(*w.probes)),
               .responses = info->responses ? malloc((size_t)info->probes * sizeof(*w.responses)) : NULL };
    if (!w.probes || (info->responses && !w.responses)) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }
    threads = SDL_clamp(threads > 0 ? threads : SDL_GetNumLogicalCPUCores(), 1, 64);
    SDL_Thread *t[64];
    Uint64 start = SDL_GetTicks();
    for (int i = 0; i < threads; i++) {
        t[i] = SDL_CreateThread(worker, "irrv", &w);
    }
    for (int i = 0; i < threads; i++) {
        if (t[i]) {
            SDL_WaitThread(t[i], NULL);
        } else {
            worker(&w); /* a thread that did not start: its share is done here */
        }
    }
    const float (*probes)[16] = (const float (*)[16])w.probes, (*kept)[16] = (const float (*)[16])w.responses;
    size_t need = kept ? NuIrrvBakeWriteResponses(info, probes, &moment, kept, NULL, 0)
                       : NuIrrvBakeWrite(info, probes, NULL, 0);
    uint8_t *file = malloc(need);
    bool ok = file && (kept ? NuIrrvBakeWriteResponses(info, probes, &moment, kept, file, need)
                            : NuIrrvBakeWrite(info, probes, file, need)) == need &&
              SDL_SaveFile(out, file, need);
    if (ok) {
        uint32_t valid = 0;
        for (uint32_t i = 0; i < info->probes; i++) {
            valid += w.probes[i][3] > 0.0f;
        }
        printf("  %u of %u probes outside geometry, %.1f s on %d threads; %s, %zu bytes\n", valid, info->probes,
               (double)(SDL_GetTicks() - start) / 1000.0, threads, out, need);
    } else {
        fprintf(stderr, "%s: %s\n", out, file ? SDL_GetError() : "out of memory");
    }
    free(file);
    free(w.probes);
    free(w.responses);
    NuIrrvBakeEnd(bake);
    return ok ? 0 : 1;
}
