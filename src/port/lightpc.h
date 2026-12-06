/* A level's lights from NAME_PC.LGT, the text that replaces the retail .lgt (docs/formats/lgt.md), or from the disc's
   .lgt in memory; in mode retail they fill retail's table, in mode pc NuWorld lights objects itself (lightpc_eval.c). */
#ifndef NW_PORT_LIGHTPC_H
#define NW_PORT_LIGHTPC_H

#include <stdbool.h>
#include <stdint.h>

#include "numath/numathtypes.h"
#include "port/lightpc_option.h"

struct lights_s;
struct Nearest_Light_s;
struct NwPcLights;

typedef enum NwLightPCType {
    NW_LIGHTPC_AMBIENT,     /* retail type 0 */
    NW_LIGHTPC_DIRECTIONAL, /* retail type 1 */
    NW_LIGHTPC_POINT,       /* retail type 2 */
    NW_LIGHTPC_SHADE,       /* retail type 3, the "negative" light */
    NW_LIGHTPC_SPOT,        /* mode pc: a point light in a cone */
} NwLightPCType;

/* How a light's intensity moves in mode pc (docs/formats/lgt.md, paragraph 7, phase 4). */
typedef enum NwLightPCAnimate {
    NW_LIGHTPC_STEADY,
    NW_LIGHTPC_FLICKER, /* smooth noise */
    NW_LIGHTPC_PULSE,   /* a cosine */
    NW_LIGHTPC_STROBE,  /* on half the period, down by amount the other half */
    NW_LIGHTPC_CURVE,   /* the keys, looped */
} NwLightPCAnimate;

typedef enum NwLightPCFalloff {
    NW_LIGHTPC_SMOOTH, /* (1 - (d/r)^2)^2 */
    NW_LIGHTPC_LINEAR, /* 1 - d/r, retail's */
} NwLightPCFalloff;

typedef struct NwLightPC {
    const char *name;
    int32_t type, global, falloff;
    struct nuvec_s pos, dir;
    float radius, colour[3], intensity;
    uint32_t given; /* the words the file wrote, for the checks by type */
    int32_t line;   /* of the light's block, for messages; 0 when built from the disc's .lgt */
    /* Phase 4, mode pc only. */
    struct nuvec_s aim;   /* spot: the way the cone points, length 1 */
    float cone[2];        /* spot: the half angles in degrees where it starts to fall and where it ends */
    int32_t shadow;       /* spot, point: 1 casts shadows */
    int32_t animate;      /* NwLightPCAnimate */
    float speed, amount;  /* cycles a second; how far the intensity goes down, 0-1 */
    float (*keys)[2];     /* curve: time in seconds and intensity factor, time rising from 0 */
    uint32_t nkeys;
    const char *signal;   /* while or unless: the signal's name (port/signals.h) */
    int32_t unless;       /* 1: lit while the signal is 0 */
    const float *signal_value;
    float live;           /* this frame's factor of the intensity: animation times signal (nw_lightpc_animate) */
} NwLightPC;

/* The level block of mode pc (docs/formats/lgt.md, paragraph 7), with its defaults filled in. */
typedef struct NwLightPCLevel {
    float sun_scale, wrap, rim, specular, smoothing;
    int32_t points;
    int32_t chosen;           /* 1: the file wrote points: an object's lights are those chosen at its centre everywhere,
                                 and never the level's lights in the world, per pixel */
    int32_t shadows;         /* phase 3: the sun's shadow maps, 1 on */
    struct nuvec_s shadow_dir; /* towards the light; the sun's when the file leaves it out */
    float shadow_colour[3];   /* what the level darkens to under a moving object's shadow */
    int32_t shadow_size;      /* each map's side in texels: 1024, 2048 or 4096 */
    float shadow_range;       /* how far from the camera shadows reach, game units */
    /* Phase 5. */
    int32_t bloom, auto_exposure;
    float bloom_strength, bloom_threshold, bloom_knee;
    float exposure_key, exposure_min, exposure_max, exposure_speed;
    int32_t hdr;              /* 1: linear light, exposure and the tone curve; default 1 in a mode pc file */
    float exposure;           /* stops: the light times 2^exposure before the curve */
    int32_t indirect;         /* 1: a scene's irradiance volume lights (a converted scene's only with the option) */
} NwLightPCLevel;

/* The level's sun this frame: its global directional light as the file wrote it, or as the level's sky profile
   holds it (docs/formats/sky.md). One answer for the objects' lights, the world's, the sun's shadow maps and the
   sky's disc: the light's own intensity and live factor, a profile's strength and tint and the level's sun_scale
   are in colour once. */
typedef struct NwLightPCSun {
    bool present;              /* the level has a global directional light */
    bool lit;                  /* it lights and casts; false when a profile holds it at or under the horizon */
    struct nuvec_s dir;        /* towards it */
    float colour[3];           /* 0 0 0 when not lit */
    struct nuvec_s shadow_dir; /* the file's shadow_dir when it wrote one, else dir */
} NwLightPCSun;
void nw_lightpc_sun(NwLightPCSun *out);

/* What a sky profile does to the sun for the frames that follow (port/skypc.c); NULL: nothing. The lights loaded
   are never rewritten, and loading lights again forgets it. */
typedef struct NwLightPCSunHold {
    bool has_dir;       /* dir takes the place of the light's own */
    struct nuvec_s dir; /* towards the sun, length 1 */
    float strength;     /* times the light's intensity */
    float tint[3];      /* times its colour, as the profile wrote it (display) */
    bool lit;
} NwLightPCSunHold;
void nw_lightpc_sun_hold(const NwLightPCSunHold *hold);
/* The level's global directional light by name, NULL when there is none of that name, scope and type. */
const NwLightPC *nw_lightpc_global_sun(const char *name);
/* The stem LoadLights last asked lights for (LevelFileName), "" before any: the level's other PC files go by it. */
const char *nw_lightpc_stem(void);

/* Reads LEVEL_pc.lgt (LEVEL as LevelFileName, without extension). False when there is none, when NUWORLD_LIGHTPC is
   off, or when it is invalid: then the reason is in the log and the retail .lgt applies. */
bool nw_lightpc_load(const char *level);
/* The disc's lights as retail's LoadLights left them, as the model mode pc evaluates when there is no PC file. */
bool nw_lightpc_from_retail(const struct lights_s *lights, int count);
void nw_lightpc_reset(void);
/* A file was read: true also for a valid file with no lights, which takes all lights away. */
bool nw_lightpc_loaded(void);
/* A NAME_PC.LGT was read (not the disc's .lgt), and whether it says mode pc. */
bool nw_lightpc_from_file(void);
bool nw_lightpc_file_pc(void);
const NwLightPC *nw_lightpc_lights(uint32_t *count);
const NwLightPCLevel *nw_lightpc_level(void);

/* mode retail: the lights in retail's table, in file order (docs/formats/lgt.md, paragraph 4). Returns LIGHTCOUNT and
   writes AMBIENTCOUNT, DIRECTCOUNT and POINTCOUNT as SaveLights counts them. */
int nw_lightpc_fill_retail(struct lights_s *lights, int32_t counts[3]);

/* Mode pc: each light's live factor at the game's time now (once a frame; again in the same frame does nothing). */
void nw_lightpc_animate(void);
/* The factor of one light at time seconds, signal included: what nw_lightpc_animate writes into live. */
float nw_lightpc_live(const NwLightPC *l, int index, float seconds);

/* Mode pc is in effect: lights loaded, and the file says pc or the option asks for it. */
bool nw_lightpc_pc(void);

/* lightpc_eval.c, mode pc (docs/formats/lgt.md, paragraph 7). */
void nw_lightpc_eval_reset(void);
/* GetLights's place: the lights at pos for the object whose state nl is, smoothed across frames, kept here (nl itself
   is left as it is). frame: the game's frame counter. */
void nw_lightpc_get(const struct nuvec_s *pos, struct Nearest_Light_s *nl, int frame);
/* nl's object's lights, times fade, as the PC render path takes them (gfx/pclit.h); false for an object
   nw_lightpc_get has not seen. */
bool nw_lightpc_block(const struct Nearest_Light_s *nl, float fade, struct NwPcLights *out);
/* The lights at pos as one object there would get them, without smoothing and whatever the player's choice of lights:
   for things lit where they are that are not objects (PTL 21's lit particles). false when the level has no lights. */
bool nw_lightpc_at(const float pos[3], struct NwPcLights *out);
/* SetLights's place for nl's object: nw_lightpc_block to the renderer. */
void nw_lightpc_apply(const struct Nearest_Light_s *nl, float fade);
/* SetLevelLights's place: every lit draw until the next lights takes the lights at its own position; with shadows,
   this frame's sun shadows too. */
void nw_lightpc_world(void);
/* Mode pc with the sun's shadows on (the level's shadows word, NUWORLD_PCSHADOW not off): retail's stencil shadow of
   the player steps aside. Its disc stays: in a jump it shows where the player lands. */
bool nw_lightpc_shadows(void);
/* The player's shadows (lightpc_option.h) with NUWORLD_PCSHADOW: 0 off, 1 low, 2 high. */
int nw_lightpc_shadow_quality(void);
/* Phase 5, mode pc: linear light with the tone curve, from the level, the player's option and NUWORLD_PCHDR. */
bool nw_lightpc_hdr(void);
bool nw_lightpc_bloom(void);
bool nw_lightpc_auto_exposure(void);
uint32_t nw_lightpc_generation(void);
/* Which irradiance volumes light: 0 none, 1 a new scene's, 2 also a converted scene's (the player's option);
   NUWORLD_PCINDIRECT=off gives 0, =on 2. */
int nw_lightpc_indirect(void);

#endif
