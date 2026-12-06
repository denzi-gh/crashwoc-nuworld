/* PTL 22 (docs/formats/ptl.md): the PC text of particle effects, NAME_PC.PTL and NAME_PC.CPT. Pure C: the reader gives
   the file's model, retail.c the values the game's particle tables take in mode retail. Nothing of the decomp here. */
#ifndef NUWORLD_PTLPC_H
#define NUWORLD_PTLPC_H

#include <stdbool.h>
#include <stdint.h>

#include "port/nucorepc/nucorepc.h"

/* The one version, PTL 22: mode retail the disc's effects on the game's runtime, mode pc NuWorld's own. */
#define NW_PTLPC_VERSION 22
enum { NW_PTLPC_MODE_RETAIL, NW_PTLPC_MODE_PC };
enum { NW_PTLPC_WORLD, NW_PTLPC_LOCAL };
enum { NW_PTLPC_FLIP_FIRST, NW_PTLPC_FLIP_RANDOM };
enum { NW_PTLPC_BOX, NW_PTLPC_RADIAL, NW_PTLPC_ROTOR, NW_PTLPC_ELLIPSOID, NW_PTLPC_BOUNCE_FLOOR, NW_PTLPC_BOUNCE_WALL };
enum { NW_PTLPC_ADD, NW_PTLPC_ALPHA, NW_PTLPC_SUBTRACT, NW_PTLPC_OPAQUE };
enum { NW_PTLPC_WRITE_OFF, NW_PTLPC_WRITE_ON, NW_PTLPC_WRITE_CUTOUT };
enum { NW_PTLPC_SOUND_START, NW_PTLPC_SOUND_STOP, NW_PTLPC_SOUND_PARTICLE, NW_PTLPC_SOUND_REPEAT };
/* The curves of an effect: the five envelopes the game samples 64 times, the radius of the collision spheres, and
   (mode pc) the second colour each particle picks a point towards. */
enum { NW_PTLPC_COLOUR, NW_PTLPC_ALPHA_CURVE, NW_PTLPC_WIDTH, NW_PTLPC_HEIGHT, NW_PTLPC_ANGLE, NW_PTLPC_SPHERE,
       NW_PTLPC_COLOUR_VAR, NW_PTLPC_CURVES };
#define NW_PTLPC_ENVELOPES 5
#define NW_PTLPC_DEFAULT_SAMPLES 64
#define NW_PTLPC_MAX_SAMPLES 128

/* The reference camera's scales (docs/formats/ptl.md), the same doubles as tools/ptl_convert.py. */
#define NW_PTLPC_K_X 0x1.e7c59e18dd2fcp+11 /* 1536 cot(0.375): GS units per game unit, horizontal */
#define NW_PTLPC_K_Y 0x1.452e6965e8ca8p+12 /* 2048 cot(0.375): vertical */

/* The words of an effect block, as bits of NwPtlPCEffect.given. */
enum {
    NW_PTLPC_W_NAME, NW_PTLPC_W_LIFE, NW_PTLPC_W_RATE, NW_PTLPC_W_CYCLE, NW_PTLPC_W_MAX, NW_PTLPC_W_EMIT_RANGE,
    NW_PTLPC_W_DRAW_RANGE, NW_PTLPC_W_SHAPE, NW_PTLPC_W_START, NW_PTLPC_W_VELOCITY, NW_PTLPC_W_PUSH,
    NW_PTLPC_W_GRAVITY, NW_PTLPC_W_RADIUS, NW_PTLPC_W_TILT, NW_PTLPC_W_TURN, NW_PTLPC_W_TILT_SPREAD,
    NW_PTLPC_W_TURN_SPREAD, NW_PTLPC_W_TILT_STEP, NW_PTLPC_W_TURN_STEP, NW_PTLPC_W_SPEED, NW_PTLPC_W_AXES,
    NW_PTLPC_W_TEXTURE, NW_PTLPC_W_RECT, NW_PTLPC_W_BLEND, NW_PTLPC_W_DEPTH_TEST, NW_PTLPC_W_DEPTH_WRITE,
    NW_PTLPC_W_FILTER, NW_PTLPC_W_WOBBLE_X, NW_PTLPC_W_WOBBLE_Y, NW_PTLPC_W_SPHERES, NW_PTLPC_W_SPACE,
    NW_PTLPC_W_FLIPBOOK, NW_PTLPC_W_FLIPBOOK_RATE, NW_PTLPC_W_FLIPBOOK_START, NW_PTLPC_W_LIFE_VAR,
    NW_PTLPC_W_SIZE_VAR, NW_PTLPC_W_ROTATION_START, NW_PTLPC_W_SPIN, NW_PTLPC_W_ORDER, NW_PTLPC_W_SOFT,
    NW_PTLPC_W_LIT, NW_PTLPC_W_TRAIL, NW_PTLPC_W_REPEAT, NW_PTLPC_W_ON_DEATH, NW_PTLPC_W_CURVE_SAMPLES,
    NW_PTLPC_W_CURVE /* + the curve's index */
};

typedef struct NwPtlPCKey {
    float t;
    double v[3];
} NwPtlPCKey;

typedef struct NwPtlPCCurve {
    NwPtlPCKey *keys;
    uint32_t count;
    int32_t values; /* per key: 3 for colour, 1 otherwise */
    int32_t line;
    bool given;
    bool smooth; /* mode pc: the monotone cubic through the keys (NwPtlPCPchip), not straight lines */
} NwPtlPCCurve;

typedef struct NwPtlPCSound {
    int32_t id, event;
    float interval;
    bool has_interval;
} NwPtlPCSound;

typedef struct NwPtlPCEffect {
    const char *name;
    int32_t line;
    uint64_t given; /* bits of the words given, by their index in the effect's vocabulary */
    float life, rate, cycle[4];
    int32_t cycle_values;
    int32_t max;
    float emit_range[2], draw_range;
    int32_t shape;
    double start[6], velocity[6], speed[2], tilt_spread[2], turn_spread[2];
    double tilt, turn, tilt_step, turn_step;
    float radius, axes[3], push, gravity;
    int32_t texture;          /* 0 the particle page; 1 the image texture_path names (mode pc) */
    const char *texture_path; /* a PNG, its path from the file's own folder */
    float rect[4];
    int32_t blend, depth_test, depth_write, filter;
    float wobble_freq[2];
    double wobble_amp[2];
    NwPtlPCCurve curves[NW_PTLPC_CURVES];
    int32_t spheres;
    int32_t space; /* mode pc: NW_PTLPC_WORLD (the default) or NW_PTLPC_LOCAL */
    int32_t curve_samples; /* mode pc visual curves: 64 or 128 */
    /* mode pc: the rect a grid of cols x rows cells, frames of them shown in reading order; at rate frames a
       second, looping, or (rate 0) once over the particle's life; from the first or from a random one. */
    int32_t flipbook[3]; /* cols, rows, frames */
    float flipbook_rate;
    int32_t flipbook_start;
    /* mode pc: each particle's own life (a factor of life), size (a factor of width and height), first angle
       and turning speed (radians, radians a second; both: either way round), each picked between the two values. */
    float life_var[2], size_var[2];
    double rotation_start[2], spin[2];
    bool spin_both;
    /* mode pc: the drawing order (lower first; below 0 before the game's own particles; the same order far
       before near), and the depth over which a sprite fades out into the geometry behind it (0 none). */
    int32_t order;
    float soft;
    /* mode pc: how much the level's lights light the particles, 0 to 1 (0 unlit, the default). */
    float lit;
    /* mode pc. trail: copies of each particle that follow it, each later by trail_time seconds, fading;
       repeat: the box (x y z, game units) the particles repeat in round the camera, as rain or snow, 0 none;
       on_death: the effect that bursts where a particle ends its life, on_death_count particles of it. */
    int32_t trail_count;
    float trail_time;
    float repeat[3];
    const char *on_death;
    int32_t on_death_count;
    NwPtlPCSound *sounds;
    uint32_t sound_count;
} NwPtlPCEffect;

typedef struct NwPtlPCEmitter {
    const char *name, *effect;
    int32_t line;
    uint32_t given;
    float pos[3], delay, bounce[2];
    double aim[2], orient[2], bounce_rot[2];
    int32_t switch_id, group;
} NwPtlPCEmitter;

typedef struct NwPtlPCFile {
    NUCOREPCARENA_s *arena;
    int32_t version, mode;
    NwPtlPCEffect *effects;
    uint32_t effect_count;
    NwPtlPCEmitter *emitters;
    uint32_t emitter_count;
} NwPtlPCFile;

/* Reads and checks a file (where names it in messages); on failure the error says file, line and reason. */
bool NwPtlPCRead(NwPtlPCFile *file, const char *text, size_t size, const char *where, NUCOREPCERROR_s *error);
void NwPtlPCFree(NwPtlPCFile *file);

/* STUFF\PTLNAMES_PC.TXT (names.c), the effect each of the game's own places that start one by name starts,
   and in which levels. */
#define NW_PTLPC_GAME_NAMES 170 /* the game's places (its GDeb table) */

/* mode pc: the shortest on phase of a cycle (s) and the most births a second, so a step's work has a bound */
#define NW_PTLPC_MIN_ON 0.001f
#define NW_PTLPC_MAX_RATE 100000.0f
typedef struct NwPtlPCName {
    const char *slot;       /* the places of this name, or NULL: the one at index */
    int32_t index;          /* -1 with a name */
    const char *effect;     /* NULL: off */
    bool levels_given, all; /* levels: all of them, or the level_count named */
    const char **levels;
    uint32_t level_count;
    int32_t line;
} NwPtlPCName;
typedef struct NwPtlPCNames {
    NUCOREPCARENA_s *arena;
    int32_t version;
    NwPtlPCName *names;
    uint32_t count;
} NwPtlPCNames;
bool NwPtlPCNamesRead(NwPtlPCNames *out, const char *text, size_t size, const char *where, NUCOREPCERROR_s *error);
void NwPtlPCNamesFree(NwPtlPCNames *names);

/* Mode retail (docs/formats/ptl.md): the values of the game's debinfo_s and edpp_ptls entries. */
typedef struct NwPtlPCRetailKey {
    float t, v[3];
} NwPtlPCRetailKey;

typedef struct NwPtlPCRetailType {
    char id[16];
    int16_t generate, debnum; /* debnum -1: the game's own count (UpdateTotalPtls) */
    int16_t ival_on, ival_on_ran, ival_off, ival_off_ran;
    int8_t gensort, mat;
    float cuton, cutoff, drawcutoff, emitmag;
    float variable_emit[3], variable_emit_ranscale[3], variable_start[3], variable_start_ranscale[3];
    float grav, etime;
    float jibxfreq, jibxamp, jibyfreq, jibyamp;
    float u1, v1, u2, v2;
    float sphereslot[8][2];
    int8_t numspheres;
    int32_t sounds[4][3];
    const NwPtlPCRetailKey *envelope[NW_PTLPC_ENVELOPES]; /* game units, sampled by the game at the 64 ages */
    uint32_t envelope_count[NW_PTLPC_ENVELOPES];
    bool envelope_smooth[NW_PTLPC_ENVELOPES]; /* mode pc: sampled by NwPtlPCPchip; never in mode retail */
    int32_t curve_samples;
} NwPtlPCRetailType;

typedef struct NwPtlPCRetailEmitter {
    float pos[3];
    int16_t rotz, roty, emitrotz, emitroty;
    int32_t offset;
    char name[16];
    int32_t switchtype, switchid;
    float switchvar;
    int16_t refrotz, refroty;
    float bounceoffset, bouncefactor;
    int16_t group;
} NwPtlPCRetailEmitter;

/* The file's values in the game's units, allocated in its arena: rounded once, to the nearest float, after scaling
   in double precision (docs/formats/ptl.md). */
bool NwPtlPCRetail(const NwPtlPCFile *file, NwPtlPCRetailType **types, NwPtlPCRetailEmitter **emitters,
                   NUCOREPCERROR_s *error);

/* The value of a curve at age t (docs/formats/ptl.md): the index of the key whose value it is, or -1 when
   it lies between keys *a and *a + 1. Shared by every reader so that the rule is written once. */
int32_t NwPtlPCCurveFind(const NwPtlPCRetailKey *keys, uint32_t count, float t, uint32_t *a);

/* Smooth curves: the monotone piecewise cubic (pchip, Fritsch-Carlson tangents) between keys 1 and 2 at x,
   keys 0 and 3 its neighbours (a NAN time where there is none). It never goes beyond its keys' values; with two keys
   it is the straight line. */
double NwPtlPCPchip(const double t[4], const double v[4], double x);

/* Value v of curve c at age t (0 to 1), straight or smooth as the curve says: the mode pc runtime's and the bridge's. */
double NwPtlPCCurveAt(const NwPtlPCCurve *c, int v, float t);

/* The PC render path (docs/formats/ptl.md; src/gfx/pcptl.c): an effect sampled over its life,
   computed from the file's curves with the PC's own arithmetic (round to nearest, the C library's sin and
   cos), never with the game's. corner: the sprite's three corners as the game's particle program places them, in
   GS units, x already widened by 640/256 (v0 x y, v1 x y, v2 x y); colour: r g b a, 1 the game's 0x80; rules: x 1
   for an effect in mode retail, whose colour and alpha the PC path rounds as the game's renderer does (docs/formats/ptl.md),
   0 otherwise. */
typedef struct NwPtlPCLook {
    float corner[NW_PTLPC_MAX_SAMPLES][6];
    float colour[NW_PTLPC_MAX_SAMPLES][4];
    int32_t curve_samples;
    uint32_t curve_hash;
    float rules[4];
    float flip[4]; /* mode pc's flipbook: cols, rows, frames (0 none), frames a second (0 once over the life) */
    float own[4];  /* x the id of the effect's own image (src/gfx/pcptl.c, 0 the material's), y 1 nearest, z 1 a random
                      first frame */
    /* mode pc. vary: size factor from, to; first angle from, to; spin from, to (radians, a second); 1 either
       way round; colour: 0 a step an age, 1 blended between ages, 2 blended and each particle towards colour2.
       wobble: the corners' wobble (x amplitude, already widened; x cycles; y amplitude; y cycles), which the shader
       keeps out of a particle's own turn and size. */
    float vary[8];
    float wobble[4];
    float colour2[NW_PTLPC_MAX_SAMPLES][4];
    float soft[4]; /* x the depth a sprite fades over into the geometry behind it, 0 none */
    /* mode pc: the level's lights on the particles (the bridge's, each frame, for each lit emitter). lit: x how
       much of the light (0 unlit), y the points given, z 1 linear light (the level's tone on), w the exposure as a
       factor. frame: the particles' space to the world's, rows x, y, z, then the position. ambient, dir and col: the
       ambient, the sun and two zones (dir towards the light); point: position and 1/radius, colour and falloff (0
       smooth, 1 linear); cone: a spot's scaled aim and cos outer, 0 0 0 -1 a point light (gfx/pclit.h). */
    float lit[4];
    float lit_frame[4][4];
    float lit_ambient[4];
    float lit_dir[3][4];
    float lit_col[3][4];
    float lit_point[8][2][4];
    float lit_cone[8][4];
    /* mode pc: trail x the copies, y the seconds between two; repeat xyz the box round the camera the particles
       repeat in, w 1 on. */
    float trail[4];
    float repeat[4];
} NwPtlPCLook;

void NwPtlPCBakeLook(const NwPtlPCRetailType *type, int32_t mode, NwPtlPCLook *out);

/* Mode pc (docs/formats/ptl.md): NuWorld's own particle runtime, for effects that are not the game's. Seconds,
   no frame clock; particles born at their exact time within a step (the emitter moved to where it was then); pools
   that grow; one random sequence an emitter, never the game's. The game's API reaches it through the bridge
   (src/port/ptlpcbridge.c), which hands it the emitter's position and matrices as the game sets them. */
typedef struct NwPtlPCParticle {
    float pos[3], birth; /* in the emitter's space (local) or the world's; birth on the runtime's clock */
    float mom[3], rate;  /* velocity; ages a second, 64 / life (the render path's layout) */
} NwPtlPCParticle;

typedef struct NwPtlPCSphere {
    float origin[3], dir[3], born; /* collision spheres: from origin along dir, born on the runtime's clock */
} NwPtlPCSphere;

typedef struct NwPtlPCRun {
    const NwPtlPCEffect *fx;
    int32_t key;              /* the game's handle of this emitter (the bridge's), -1 none */
    int32_t tag;              /* the caller's own value (the bridge: the effect's slot) */
    bool used, burst;         /* burst: a type's one-off particles (the game's "variable shots"), never emitting */
    bool switched;            /* emits only while switch_on(switch_id) */
    int32_t switch_id;
    int32_t instances;        /* cycles left before it ends itself (finite shots); 0 runs until freed */
    float pos[3], prev[3];    /* where it is now and at the last step */
    float emit[9], orient[9]; /* the aim of what it emits and the frame of its particles, 3x3, row vectors */
    float delay;              /* seconds before its first cycle */
    float phase;              /* seconds left in the phase */
    bool on;
    double carry;             /* the fraction of a particle owed to the next birth */
    double tilt_rotor, turn_rotor;
    uint32_t rng;
    int32_t group;
    float sound_next[4];
    float sphere_next;
    NwPtlPCSphere spheres[8];
    NwPtlPCParticle *parts;
    uint32_t count, cap;      /* alive particles first, oldest first */
} NwPtlPCRun;

/* a particle of an effect with on_death ended its life at pos, in the world, at time when; the run's tag. */
typedef struct NwPtlPCDeath {
    const NwPtlPCEffect *fx;
    int32_t tag;
    float pos[3];
    double when;
} NwPtlPCDeath;

typedef struct NwPtlPCSim {
    NwPtlPCRun *runs;
    uint32_t nruns, cap;
    double clock;             /* seconds since the level's effects were loaded */
    int32_t group;            /* the group the game draws, 0 all: other groups' emitters (not 0) give nothing */
    float (*distance)(void *user, const float pos[3]); /* from the camera, for emit_range */
    void (*sound)(void *user, const float pos[3], int32_t id);
    void *user;
    /* the deaths of the last step, for the caller to start their on_death effects (after the step, as a new
       run may move the runs); the next step starts the list again. */
    NwPtlPCDeath *deaths;
    uint32_t ndeaths, deathcap;
} NwPtlPCSim;

void NwPtlPCSimReset(NwPtlPCSim *sim);                 /* frees every emitter and particle */
NwPtlPCRun *NwPtlPCSimAdd(NwPtlPCSim *sim, const NwPtlPCEffect *fx, int32_t key, uint32_t seed);
void NwPtlPCSimFree(NwPtlPCSim *sim, NwPtlPCRun *run); /* its particles go with it */
/* Particles a one-off burst adds at once, at pos with the aim emit and the frame orient (a burst run of the type);
   they live in the world. */
void NwPtlPCSimBurst(NwPtlPCSim *sim, NwPtlPCRun *run, const float pos[3], const float emit[9], const float orient[9],
                     int32_t count);
/* the seconds a particle of fx is kept after its life, for its trail's last copy. */
double NwPtlPCTrailTail(const NwPtlPCEffect *fx);
/* The emitter's cycle as the common clock sets it, offset seconds late: it waits for its next cycle (docs/formats/ptl.md,
   the emitter's delay). An effect without cycle or with a random part starts at once. */
void NwPtlPCSimOffset(const NwPtlPCSim *sim, NwPtlPCRun *run, double offset);
/* A 3x3 frame of row vectors: a rotation of tilt radians about Z, then of turn about Y (the game's rotz, roty). */
void NwPtlPCSimAim(float m[9], double tilt, double turn);
/* One step of dt seconds. switch_on(user, id) says whether a switch is on. */
void NwPtlPCSimStep(NwPtlPCSim *sim, float dt, bool (*switch_on)(void *user, int32_t id));
/* The key of the first emitter whose collision sphere reaches pos within radius, -1 none. */
int32_t NwPtlPCSimCollide(const NwPtlPCSim *sim, const float pos[3], float radius);
/* The age at which a particle is gone: the render path's 62.9 of 64. */
#define NW_PTLPC_GONE 62.9f

#endif /* NUWORLD_PTLPC_H */
