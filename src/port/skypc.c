/* The sky profile's bridge (port/skypc.h, docs/formats/sky.md). */
#include "port/skypc.h"

#include <SDL3/SDL.h>
#include <math.h>

#include "gfx/pcsky.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/game.h"
#include "port/gscnpc_bridge.h"
#include "port/level.h"
#include "port/lightpc.h"
#include "port/signals.h"
#include "port/skypc/nuskypc.h"
#include "vfs/vfs.h"

enum { DRIVES = 32 };

static struct {
    NUSKYPC_s *profile;
    uint32_t generation; /* the lights' (nw_lightpc_generation) the profile was read with */
    int level;
    char file[NW_VFS_PATH_MAX];
    const float *signal[DRIVES]; /* each drive's, once its owner has made it */
    uint32_t warned;             /* bit i: drive i's missing signal has been said */
    bool warned_crossed, warned_lights;
    NUSKYPCSTATE_s state;
    bool applies;                /* this frame: the option, and PC lighting when the profile holds the sun */
    uint64_t edge;
    bool evaluated;
} sky;

/* The game's fog as submitted, and the signals' storage: it never moves. */
static struct {
    float near, far, r, g, b, opacity;
    float haze_r, haze_g, haze_b, haze_opacity;
    float applied; /* the fog's opacity as the game's own blend applies it (see nw_skypc_submitted) */
    bool bound;
} game;

static SDL_AtomicInt option = { 1 };

void nw_skypc_set_option(bool on)
{
    SDL_SetAtomicInt(&option, on);
}

static bool enabled(void)
{
    const char *env = SDL_getenv("NUWORLD_SKYPC");
    if (env && !SDL_strcmp(env, "off")) {
        return false;
    }
    if (env && !SDL_strcmp(env, "on")) {
        return true;
    }
    return SDL_GetAtomicInt(&option) != 0;
}

static void unload(void)
{
    if (sky.profile) {
        nw_log_info(NW_LOG_LOAD, "skypc: %s released", sky.file);
        nw_lightpc_sun_hold(NULL);
    }
    NuSkyPCFree(sky.profile);
    uint32_t generation = sky.generation;
    int level = sky.level;
    SDL_zero(sky);
    sky.generation = generation;
    sky.level = level;
}

/* The references a profile makes outside itself. Nothing of the profile shows before all of them hold. */
static bool bind(const NUSKYPC_s *p, char *why, size_t size)
{
    if (p->background.present && p->background.model == NUSKYPC_BACKGROUND_GRADIENT && !nw_gsp_scene_count()) {
        SDL_snprintf(why, size, "%s:%d: a gradient background takes the place of a PC scene's sky nodes, and the "
                     "level has no PC scene", sky.file, p->background.line);
        return false;
    }
    if (p->sun.present) {
        if (!nw_lightpc_from_file()) {
            SDL_snprintf(why, size, "%s:%d: the sun needs the level's NAME_PC.LGT, and none is loaded", sky.file,
                         p->sun.line);
            return false;
        }
        if (!nw_lightpc_global_sun(p->sun.light)) {
            SDL_snprintf(why, size, "%s:%d: \"%s\" is not the global directional light of the level's lights",
                         sky.file, p->sun.line, p->sun.light);
            return false;
        }
    }
    return true;
}

static void load(const char *stem)
{
    /* Read whatever the player's option says now: it is asked again every frame (nw_skypc_frame), so that turning
       it on in the middle of a level finds the level's profile there. */
    if (!stem || !stem[0] || SDL_snprintf(sky.file, sizeof(sky.file), "%s_pc.sky", stem) >= (int)sizeof(sky.file)) {
        return;
    }
    size_t size;
    char *bytes = nw_animpc_read(sky.file, &size);
    if (!bytes) {
        return;
    }
    NUCOREPCERROR_s error = { 0 };
    char why[sizeof(error.text) + 64] = "";
    NUSKYPC_s *p = NuSkyPCLoad(bytes, size, sky.file, &error);
    SDL_free(bytes);
    if (!p) {
        SDL_strlcpy(why, error.text[0] ? error.text : "out of memory", sizeof(why));
    } else if (!bind(p, why, sizeof(why))) {
        NuSkyPCFree(p);
        p = NULL;
    }
    if (!p) {
        nw_log_warn(NW_LOG_LOAD, "skypc: %s; the level keeps its own sky, fog and haze", why);
        return;
    }
    sky.profile = p;
    nw_log_info(NW_LOG_LOAD, "skypc: %s loaded (sky %d:%s%s%s, %u drives)", sky.file, p->version,
                p->background.present && p->background.model == NUSKYPC_BACKGROUND_GRADIENT ? " gradient" : "",
                p->sun.present ? " sun" : "", p->fog.present ? " fog" : "", p->drive_count);
}

static bool signal_of(void *user, const char *name, float *value)
{
    uint32_t *at = user;
    uint32_t i = (*at)++; /* NuSkyPCEvaluate asks in the drives' order, each once */
    if (i < DRIVES && !sky.signal[i]) {
        sky.signal[i] = nw_signal_find(name); /* never made here: its owner binds it */
    }
    const float *s = i < DRIVES ? sky.signal[i] : nw_signal_find(name);
    if (!s) {
        return false;
    }
    *value = *s;
    return true;
}

void nw_skypc_frame(void)
{
    const NUSKYPC_s *p = sky.profile;
    /* Lights loaded again since the profile bound to them: it is the level before's until nw_skypc_submitted reads
       this one's, and nothing of it shows meanwhile (the lights' reset has dropped its hold on the sun). */
    if (!p || sky.generation != nw_lightpc_generation()) {
        sky.applies = false;
        return;
    }
    uint64_t edge = nw_game_step_edges(); /* one moment for the whole frame, the lights' own */
    if (sky.evaluated && edge == sky.edge) {
        return;
    }
    sky.edge = edge;
    sky.evaluated = true;
    sky.applies = false;
    if (!enabled()) {
        nw_lightpc_sun_hold(NULL);
        return;
    }
    const NwLightPC *light = p->sun.present ? nw_lightpc_global_sun(p->sun.light) : NULL;
    if (p->sun.present && (!light || !nw_lightpc_pc())) {
        /* The player's lights are the game's own: the profile cannot move their sun, so none of it applies. */
        if (!sky.warned_lights) {
            sky.warned_lights = true;
            nw_log_warn(NW_LOG_LOAD, "skypc: %s holds the sun, which needs the PC lights: the level keeps its own "
                        "sky, fog and haze while they are off", sky.file);
        }
        nw_lightpc_sun_hold(NULL);
        return;
    }
    uint32_t asked = 0;
    NuSkyPCEvaluate(p, signal_of, &asked, &sky.state);
    for (uint32_t i = 0; i < p->drive_count; i++) {
        if ((sky.state.missing & ~sky.warned) & (1u << i)) {
            nw_log_warn(NW_LOG_LOAD, "skypc: %s:%d: no signal \"%s\" (or not a number): %s keeps the file's value",
                        sky.file, p->drives[i].line, p->drives[i].signal, NuSkyPCTargetName(p->drives[i].target));
        }
    }
    sky.warned |= sky.state.missing;
    if (sky.state.crossed && !sky.warned_crossed) {
        sky.warned_crossed = true;
        nw_log_warn(NW_LOG_LOAD, "skypc: %s:%d: the driven fog.near reached fog.far: the fog keeps the file's range "
                    "for such frames", sky.file, p->fog.line);
    }
    sky.applies = true;
    if (!light) {
        return;
    }
    /* The sun: the light's own direction unless the profile gives an angle, each angle apart. */
    NwLightPCSunHold hold = { .strength = sky.state.strength, .lit = true };
    float azimuth, elevation, towards[3] = { light->dir.x, light->dir.y, light->dir.z };
    NuSkyPCSunAngles(towards, &azimuth, &elevation);
    if (sky.state.sun_azimuth || sky.state.sun_elevation) {
        azimuth = sky.state.sun_azimuth ? sky.state.azimuth : azimuth;
        elevation = sky.state.sun_elevation ? sky.state.elevation : elevation;
        NuSkyPCSunDirection(azimuth, elevation, towards);
        hold.has_dir = true;
        hold.dir = (struct nuvec_s){ towards[0], towards[1], towards[2] };
    }
    hold.lit = elevation > 0.0f;
    for (int k = 0; k < 3; k++) {
        hold.tint[k] = NuSkyPCEncode(sky.state.tint[k]); /* as written: the lights' colours are display values */
    }
    nw_lightpc_sun_hold(&hold);
}

bool nw_skypc_active(void)
{
    nw_skypc_frame();
    return sky.applies;
}

void nw_skypc_submitted(float near, float far, uint32_t fog, uint32_t haze)
{
    if (!game.bound) {
        game.bound = true;
        static const struct { const char *name; float *value; } signals[] = {
            { "game.fog.near", &game.near },       { "game.fog.far", &game.far },
            { "game.fog.r", &game.r },             { "game.fog.g", &game.g },
            { "game.fog.b", &game.b },             { "game.fog.opacity", &game.opacity },
            { "game.haze.r", &game.haze_r },       { "game.haze.g", &game.haze_g },
            { "game.haze.b", &game.haze_b },       { "game.haze.opacity", &game.haze_opacity },
        };
        for (size_t i = 0; i < SDL_arraysize(signals); i++) {
            if (!nw_signal_bind(signals[i].name, signals[i].value)) {
                nw_log_warn(NW_LOG_LOAD, "skypc: the signal %s is someone else's", signals[i].name);
            }
        }
    }
    game.near = near;
    game.far = far;
    game.r = (float)(fog & 0xFF) / 255.0f;
    game.g = (float)(fog >> 8 & 0xFF) / 255.0f;
    game.b = (float)(fog >> 16 & 0xFF) / 255.0f;
    game.opacity = SDL_min((float)(fog >> 24) / 128.0f, 1.0f);
    /* The game's fog blend takes the alpha as seven bits, and its ramp tops at 255/256: what `source game` draws
       with, so that a converted level's fog is as dense as the game's. Past 1 the game's fog overshoots, as its
       blend does. */
    game.applied = (float)(fog >> 25) * (255.0f / (128.0f * 128.0f));
    game.haze_r = (float)(haze & 0xFF) / 255.0f;
    game.haze_g = (float)(haze >> 8 & 0xFF) / 255.0f;
    game.haze_b = (float)(haze >> 16 & 0xFF) / 255.0f;
    game.haze_opacity = SDL_min((float)(haze >> 24) / 128.0f, 1.0f);

    int level = nw_level_current();
    uint32_t generation = nw_lightpc_generation();
    if (sky.profile && level != sky.level) {
        unload(); /* the level is left: nothing of its sky outlives it */
    }
    if (generation != sky.generation) {
        /* A level's lights were loaded: its scenes are there too, and the profile can bind. */
        unload();
        sky.generation = generation;
        sky.level = level;
        load(nw_lightpc_stem());
    }
}

static void game_fog(NwPcFog *out)
{
    out->model = NW_PCFOG_GAME;
    out->near = game.near;
    out->far = game.far;
    out->opacity = game.applied;
    out->colour[0] = NuSkyPCDecode(game.r);
    out->colour[1] = NuSkyPCDecode(game.g);
    out->colour[2] = NuSkyPCDecode(game.b);
}

void nw_skypc_game_fog(NwPcFog *out)
{
    SDL_zerop(out);
    if (game.far > game.near) {
        game_fog(out);
        out->sky = true; /* the game's fog lies whole on what is past its range, the sky with it */
        out->on = out->opacity > 0.0f;
    }
}

bool nw_skypc_fog(NwPcFog *out)
{
    SDL_zerop(out);
    if (!nw_skypc_active() || !sky.state.fog) {
        return false;
    }
    const NUSKYPCSTATE_s *s = &sky.state;
    if (s->fog_model == NUSKYPC_FOG_OFF) {
        return true;
    }
    if (s->fog_source == NUSKYPC_FOG_GAME) {
        if (!(game.far > game.near)) {
            return true; /* the game's way of saying no fog */
        }
        game_fog(out);
    } else {
        out->model = s->fog_model == NUSKYPC_FOG_EXPONENTIAL ? NW_PCFOG_EXPONENTIAL : NW_PCFOG_COSINE;
        out->near = s->fog_near;
        out->far = s->fog_far;
        out->opacity = s->fog_opacity;
        out->density = s->fog_density;
        SDL_memcpy(out->colour, s->fog_colour, sizeof(out->colour));
    }
    out->sky = s->fog_affect_sky;
    out->on = out->opacity > 0.0f;
    return true;
}

bool nw_skypc_volume(float colour[4][3])
{
    if (!nw_skypc_active() || !sky.state.gradient) {
        return false;
    }
    const NUSKYPC_s *p = sky.profile;
    const NUSKYPCSTATE_s *s = &sky.state;
    const float scale = p->bake.present ? p->bake.scale : 1.0f;
    float sun[3] = { 0.0f, 0.0f, 0.0f };
    if (p->bake.present && p->bake.sun && s->sun) {
        NwLightPCSun light;
        nw_lightpc_sun(&light);
        if (light.present && light.lit) {
            NuSkyPCLight(light.colour, sun);
        }
    }
    for (int k = 0; k < 3; k++) {
        colour[0][k] = s->zenith[k] * scale;
        colour[1][k] = s->horizon[k] * scale;
        colour[2][k] = s->ground[k] * scale;
        colour[3][k] = sun[k] * scale;
    }
    return true;
}

bool nw_skypc_background(NwPcSky *out)
{
    SDL_zerop(out);
    if (!nw_skypc_active() || !sky.state.gradient) {
        return false;
    }
    const NUSKYPCSTATE_s *s = &sky.state;
    out->on = true;
    SDL_memcpy(out->zenith, s->zenith, sizeof(out->zenith));
    SDL_memcpy(out->horizon, s->horizon, sizeof(out->horizon));
    SDL_memcpy(out->ground, s->ground, sizeof(out->ground));
    out->power = s->power;
    NwLightPCSun sun;
    nw_lightpc_sun(&sun);
    if (s->sun && sun.present && sun.lit) {
        /* The disc is the lights' sun: one direction and one colour for the shading, the shadows and the sky. */
        out->sun = true;
        out->sun_dir[0] = sun.dir.x;
        out->sun_dir[1] = sun.dir.y;
        out->sun_dir[2] = sun.dir.z;
        SDL_memcpy(out->sun_col, sun.colour, sizeof(out->sun_col));
        out->sun_radius = 0.5f * s->diameter * (SDL_PI_F / 180.0f);
        out->sun_glow = s->glow;
    }
    return true;
}
