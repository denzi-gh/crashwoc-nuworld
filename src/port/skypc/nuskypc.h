/* NuSkyPC: a level's sky and atmosphere, NAME_PC.SKY (docs/formats/sky.md, `sky 1`).

   file.c reads the text into a NUSKYPC_s and checks everything the guide asks. eval.c is what a profile means at a
   moment: its drives read their signals, and the background's colour along a ray, the sun's direction and disc and
   the fog's opacity follow. The game (port/skypc.c) and the irradiance baker (tools/irrv_bake.c) share both;
   lgtsun.c gives the baker the level's sun from its lights' text.

   Pure C: no files, no SDL, no GL, no game state. Colours are written display-referred, 0 to 1; everything here
   that is called linear has been decoded once, with gamma 2.2. */
#ifndef NUSKYPC_H
#define NUSKYPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "port/nucorepc/nucorepc.h"

enum { NUSKYPC_BACKGROUND_SCENE, NUSKYPC_BACKGROUND_GRADIENT };
enum { NUSKYPC_FOG_GAME, NUSKYPC_FOG_FILE };
enum { NUSKYPC_FOG_OFF, NUSKYPC_FOG_COSINE, NUSKYPC_FOG_EXPONENTIAL };
enum { NUSKYPC_LINEAR, NUSKYPC_SMOOTH, NUSKYPC_STEP };

/* What a drive moves. The RGB ones take keys of three values. */
typedef enum NuSkyPCTarget {
    NUSKYPC_BACKGROUND_ZENITH,
    NUSKYPC_BACKGROUND_HORIZON,
    NUSKYPC_BACKGROUND_GROUND,
    NUSKYPC_BACKGROUND_POWER,
    NUSKYPC_SUN_AZIMUTH,
    NUSKYPC_SUN_ELEVATION,
    NUSKYPC_SUN_STRENGTH,
    NUSKYPC_SUN_TINT,
    NUSKYPC_FOG_NEAR,
    NUSKYPC_FOG_FAR,
    NUSKYPC_FOG_COLOUR,
    NUSKYPC_FOG_OPACITY,
    NUSKYPC_FOG_DENSITY,
    NUSKYPC_TARGETS,
} NuSkyPCTarget;

typedef struct NUSKYPCKEY_s {
    float input;
    float value[3]; /* as written: a scalar in value[0] */
    int32_t values; /* how many the line gave after the input */
    int32_t line;
} NUSKYPCKEY_s;

typedef struct NUSKYPCDRIVE_s {
    int32_t target; /* NuSkyPCTarget */
    const char *signal;
    int32_t interpolation;
    NUSKYPCKEY_s *keys;
    uint32_t key_count;
    int32_t line;
    uint32_t given;
} NUSKYPCDRIVE_s;

typedef struct NUSKYPC_s {
    NUCOREPCARENA_s *arena;
    int32_t version;
    struct {
        bool present;
        int32_t model;
        float zenith[3], horizon[3], ground[3]; /* as written */
        float power;
        uint32_t given;
        int32_t line;
    } background;
    struct {
        bool present;
        const char *light;
        bool has_azimuth, has_elevation; /* written: otherwise the light's own direction gives the angle */
        float azimuth, elevation;        /* degrees */
        float diameter, glow, strength;
        float tint[3];
        uint32_t given;
        int32_t line;
    } sun;
    struct {
        bool present;
        int32_t source, model;
        float near, far, colour[3], opacity, density;
        int32_t affect_sky;
        uint32_t given;
        int32_t line;
    } fog;
    struct {
        bool present;
        float scale;
        int32_t sun;
        uint32_t given;
        int32_t line;
    } bake;
    NUSKYPCDRIVE_s *drives;
    uint32_t drive_count;
} NUSKYPC_s;

/* file.c: the text is copied into the profile's arena. NULL with the reason (file, line) when anything is wrong:
   a profile is taken whole or not at all. */
NUSKYPC_s *NuSkyPCLoad(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error);
void NuSkyPCFree(NUSKYPC_s *sky);
const char *NuSkyPCTargetName(int32_t target);

/* eval.c */

/* A signal's value by name; false when nobody has made it. */
typedef bool (*NuSkyPCSignal)(void *user, const char *name, float *value);

/* A profile at a moment, its drives applied. Colours are linear except where the name says display. */
typedef struct NUSKYPCSTATE_s {
    bool gradient;
    float zenith[3], horizon[3], ground[3], power;
    bool sun;
    bool sun_azimuth, sun_elevation; /* the profile gives the angle (written or driven) */
    float azimuth, elevation;        /* degrees */
    float diameter, glow, strength, tint[3];
    bool fog;                        /* the profile has a fog block */
    int32_t fog_source, fog_model;
    float fog_near, fog_far, fog_opacity, fog_density;
    float fog_colour[3], fog_colour_display[3];
    bool fog_affect_sky;
    uint32_t missing; /* bit i: drive i's signal is not there or not finite; its target keeps the file's value */
    bool crossed;     /* driven fog near and far crossed: the fog keeps the file's values this frame */
} NUSKYPCSTATE_s;

void NuSkyPCEvaluate(const NUSKYPC_s *sky, NuSkyPCSignal signal, void *user, NUSKYPCSTATE_s *out);
/* A drive's value for an input (scalars in out[0]); RGB targets interpolate decoded, so out is linear. */
void NuSkyPCDriveValue(const NUSKYPCDRIVE_s *drive, float input, float out[3]);

/* Display to linear and back, gamma 2.2, for values from 0 up. */
float NuSkyPCDecode(float c);
float NuSkyPCEncode(float c);

/* The gradient along the unit world direction d (Y up), linear. */
void NuSkyPCBackground(const NUSKYPCSTATE_s *state, const float d[3], float out[3]);
/* Unit vector towards the sun for an azimuth (from +Z towards +X) and an elevation, in degrees; and back. */
void NuSkyPCSunDirection(float azimuth, float elevation, float out[3]);
void NuSkyPCSunAngles(const float direction[3], float *azimuth, float *elevation);
/* How much of the sun's colour the disc and its halo show along d: 1 inside the disc, the halo's glow falling to 0
   at four radii, 0 beyond. edge: the angle a pixel covers, for the disc's antialiased rim (0: a hard rim). */
float NuSkyPCSunDisc(const NUSKYPCSTATE_s *state, const float towards_sun[3], const float d[3], float edge);
/* The fog's opacity: cosine fog takes the view depth, exponential fog the distance from the camera. model, near,
   far, opacity and density as the state has them (or as the game submitted them). 0 when far <= near. */
float NuSkyPCFogAlpha(int32_t model, float near, float far, float opacity, float density, float depth,
                      float distance);
/* The game's own fog (`source game`, or a level with no profile) as the game's blend reaches it, at a view depth.
   opacity is the drawn one, floor(alpha / 2) * 255 / 16384. steps: on an 8-bit frame, where the game holds the
   curve in 128 steps (whole only from far on), the opacity in 64ths and their product in 128ths, so a fog of
   almost no opacity lays nothing. Without steps it is NuSkyPCFogAlpha's cosine. */
float NuSkyPCGameFogAlpha(float near, float far, float opacity, float depth, bool steps);

/* A light's colour (colour x intensity, the lights' display units) as linear radiance: pctone.glsl's pc_decode,
   where what is past 1 is intensity and stays linear. */
void NuSkyPCLight(const float light[3], float out[3]);
/* What the sun's disc and halo add to the background's colour along d, linear: the disc shows the sun's colour in
   the background's place, the halo adds its share of it. sun: the lights' sun, linear (NuSkyPCLight). A hard rim. */
void NuSkyPCSunAdds(const NUSKYPCSTATE_s *state, const float towards_sun[3], const float sun[3], const float d[3],
                    const float background[3], float out[3]);

/* The same two as sums of the profile's colours, for a bake that keeps each colour's share apart so that the game
   can weigh them again when the colours change (docs/formats/sky.md, "Irradiance bake integration").
   NuSkyPCBackgroundWeights: what the zenith's, the horizon's and the ground's colours weigh along d; the background
   is their sum. NuSkyPCSunWeights: what NuSkyPCSunAdds is made of: out[0..2] times those three colours (the disc
   hides the background behind it), out[3] times the sun's. */
void NuSkyPCBackgroundWeights(const NUSKYPCSTATE_s *state, const float d[3], float out[3]);
void NuSkyPCSunWeights(const NUSKYPCSTATE_s *state, const float towards_sun[3], const float d[3], float out[4]);

/* lgtsun.c: the level's sun as its NAME_PC.LGT text gives it, for tools without the game around them. name: the
   profile's sun.light, which must be the file's first global directional light. */
typedef struct NUSKYPCLGTSUN_s {
    float dir[3];    /* towards the sun */
    float colour[3]; /* colour x intensity x the level's sun_scale, the lights' display units */
} NUSKYPCLGTSUN_s;

bool NuSkyPCLgtSun(const char *text, size_t size, const char *where, const char *name, NUSKYPCLGTSUN_s *out,
                   NUCOREPCERROR_s *error);

#endif /* NUSKYPC_H */
