/* A level's NAME.AMT (docs/anm-spec.md) in place of its NAME.ANM.

   The game loads a level's .ANM with edanimFileLoad (gamelib/edanim.c), which fills its table of animated
   objects. That is wrapped here: when the text is there beside the .ANM (in the game, in the data folder or in
   an overlay), the game uses its controls. Files that exceed the retail table use host-owned arrays. */
#include <SDL3/SDL.h>
#include <limits.h>
#include <math.h>

#include "gamelib/terrain.h"
#include "nu3d/nuanim.h"
#include "nu3d/nugscn.h"
#include "numath/numtx.h"
#include "numath/nuvec.h"
#include "platform/log.h"
#include "port/animpc.h"
#include "port/animpc_internal.h"
#include "port/game.h"
#include "port/nuanimpc/nuanimpc_objects.h"

#define TABLE_OBJECTS 64
#define TABLE_EFFECTS 8
#define EFFECT_NAME 16
#define NOT_LOOKED_UP (-1)           /* a particle or sound type the game finds by its name the first time */
#define SOUND_NOT_PLAYED_YET 0.99f   /* what the game's loader starts sound_last_time at */
#define DEGREES_TO_TURNS (65536.0f / 360.0f)

/* An entry of the game's table: struct edanimparam_s, which gamelib/edanim.c keeps to itself. */
struct edanimparam_s {
    int id, particle_count, sound_count, switch_type, switch_id;
    float switch_var, switch_delay;
    char particle_name[TABLE_EFFECTS][EFFECT_NAME];
    int particle_type[TABLE_EFFECTS], particle_rate[TABLE_EFFECTS], particle_switch[TABLE_EFFECTS];
    struct nuvec_s particle_pos[TABLE_EFFECTS];
    short particle_rotz[TABLE_EFFECTS], particle_roty[TABLE_EFFECTS];
    float sound_last_time;
    char sound_name[TABLE_EFFECTS][EFFECT_NAME];
    int sound_type[TABLE_EFFECTS], sound_switch[TABLE_EFFECTS];
    float sound_timing[TABLE_EFFECTS];
    struct nuvec_s sound_pos[TABLE_EFFECTS];
    int bouncy_instance;
    float bouncy_player_grav, bouncy_tension, bouncy_damping;
};
_Static_assert(sizeof(struct edanimparam_s) == 720, "struct edanimparam_s is not the game's any more");

extern struct edanimparam_s AnimParams[TABLE_OBJECTS];
extern int edanim_next_param;
int edanimFileLoad__retail(char *filename);
int edanimLookupSpecial(char *name);
int edanimLookupInstanceIndex(int special);
extern struct numtx_s numtx_identity;
extern unsigned char object_switches[128];
extern struct nuvec_s *edmainQueryLocVec(void);
extern int LookupDebrisEffect(char *name);
extern int edbitsLookupSoundFX(char *name);
extern void edbitsSoundPlay(struct nuvec_s *pos, int id);
extern void AddVariableShotDebrisEffectMtx2(int effect, struct nuvec_s *pos, int count,
                                          struct numtx_s *orientation, struct numtx_s *unused);

static NUANIMPCOBJECTS_s *dynamic_amt;
static struct edanimparam_s *dynamic_entries;
typedef struct AmtActivation {
    float remaining_ticks;
    bool initialized, active, pending, started;
} AmtActivation;

static AmtActivation *activations;
static uint32_t activation_count;
static int amt_contact = -1;
static int pending_contact = -1;

void nw_animpc_amt_reset(void)
{
    NuAnimPCObjectsFree(dynamic_amt);
    SDL_free(dynamic_entries);
    SDL_free(activations);
    dynamic_amt = NULL;
    dynamic_entries = NULL;
    activations = NULL;
    activation_count = 0;
    amt_contact = pending_contact = -1;
}

void nw_animpc_amt_contact(int platform)
{
    pending_contact = platform;
}

bool nw_animpc_amt_begin_update(void)
{
    amt_contact = pending_contact;
    pending_contact = -1;
    return activations != NULL;
}

/* Contacts and delayed starts are AMT controls. Zero-delay retail triggers
   continue through the existing scene update switch. */
struct edanimparam_s *nw_animpc_amt_entry(int index);

bool nw_animpc_amt_trigger(int index, struct nuinstanim_s *anim, float dt, struct nuspecial_s *special)
{
    if ((uint32_t)index >= activation_count) {
        return false;
    }
    const struct edanimparam_s *entry = nw_animpc_amt_entry(index);
    int trigger = entry->switch_type;
    bool terrain = trigger >= NUANIMPC_TRIGGER_TERRAIN && trigger <= NUANIMPC_TRIGGER_TERRAIN_LOOP;
    if (!terrain && (!(entry->switch_delay > 0) || trigger == NUANIMPC_TRIGGER_NONE ||
                     trigger == NUANIMPC_TRIGGER_NO_ANIM)) {
        return false;
    }

    AmtActivation *state = &activations[index];
    bool gated = trigger == NUANIMPC_TRIGGER_SWITCH || trigger == NUANIMPC_TRIGGER_PROXIMITY ||
                 trigger == NUANIMPC_TRIGGER_TERRAIN;
    bool once = trigger == NUANIMPC_TRIGGER_SWITCH_ONCE || trigger == NUANIMPC_TRIGGER_PROXIMITY_ONCE ||
                trigger == NUANIMPC_TRIGGER_TERRAIN_ONCE;
    bool active = true;
    if (terrain) {
        active = entry->bouncy_instance >= 0 && entry->bouncy_instance == amt_contact;
    } else if (trigger <= NUANIMPC_TRIGGER_SWITCH_LOOP) {
        active = entry->switch_id >= 0 && entry->switch_id < 128 && object_switches[entry->switch_id];
    } else if (trigger <= NUANIMPC_TRIGGER_PROXIMITY_LOOP) {
        struct nuvec_s *player = edmainQueryLocVec();
        float distance = player ? NuVecDist((struct nuvec_s *)&special->mtx._30, player, 0) : 0;
        active = distance < entry->switch_var;
    }

    bool entered = active && !state->active;
    state->active = active;
    if (!state->initialized || (gated && !active)) {
        state->initialized = true;
        state->pending = false;
        anim->playing = 0;
        anim->waiting = 0;
    }
    if (state->pending) {
        state->remaining_ticks -= dt;
    } else if (active && !anim->playing &&
               (trigger != NUANIMPC_TRIGGER_TERRAIN_ONCE || entered) &&
               (trigger < NUANIMPC_TRIGGER_PLAY || !state->started)) {
        state->remaining_ticks = entry->switch_delay / (float)nw_game_tick_seconds();
        state->pending = true;
    }
    if (state->pending && state->remaining_ticks <= 0) {
        state->pending = false;
        state->started = true;
        if (once) {
            anim->repeating = 0;
        } else if (trigger == NUANIMPC_TRIGGER_SWITCH_LOOP || trigger == NUANIMPC_TRIGGER_PROXIMITY_LOOP ||
                   trigger == NUANIMPC_TRIGGER_TERRAIN_LOOP || trigger == NUANIMPC_TRIGGER_PLAY_LOOP) {
            anim->repeating = 1;
        }
        if (!gated) {
            anim->ltime = 1.0f;
            anim->backwards = 0;
        }
        anim->waiting = 0;
        anim->playing = 1;
    }
    return true;
}

int nw_animpc_amt_count(void)
{
    return dynamic_amt ? (int)dynamic_amt->count : TABLE_OBJECTS;
}

struct edanimparam_s *nw_animpc_amt_entry(int index)
{
    return dynamic_amt ? &dynamic_entries[index] : &AnimParams[index];
}

/* What the game's table cannot hold; the reason in the log. */
static bool fits(const NUANIMPCOBJECTS_s *objects)
{
    if (objects->count > TABLE_OBJECTS) {
        return false;
    }
    for (uint32_t i = 0; i < objects->count; i++) {
        const NUANIMPCOBJECT_s *object = &objects->objects[i];
        if (object->particle_count > TABLE_EFFECTS || object->sound_count > TABLE_EFFECTS) {
            return false;
        }
    }
    return true;
}

static void set_particle(struct edanimparam_s *entry, int slot, const NUANIMPCPARTICLE_s *particle)
{
    SDL_strlcpy(entry->particle_name[slot], particle->name, EFFECT_NAME);
    entry->particle_type[slot] = NOT_LOOKED_UP;
    entry->particle_rate[slot] = particle->rate;
    entry->particle_switch[slot] = particle->only_moving;
    SDL_memcpy(&entry->particle_pos[slot], particle->pos, sizeof(particle->pos));
    entry->particle_rotz[slot] = (short)SDL_lroundf(particle->rot_z * DEGREES_TO_TURNS);
    entry->particle_roty[slot] = (short)SDL_lroundf(particle->rot_y * DEGREES_TO_TURNS);
}

static void set_sound(struct edanimparam_s *entry, int slot, const NUANIMPCSOUND_s *sound)
{
    SDL_strlcpy(entry->sound_name[slot], sound->name, EFFECT_NAME);
    entry->sound_type[slot] = NOT_LOOKED_UP;
    entry->sound_switch[slot] = sound->repeats;
    entry->sound_timing[slot] = sound->timing;
    SDL_memcpy(&entry->sound_pos[slot], sound->pos, sizeof(sound->pos));
}

/* One entry of the game's table, as edanimFileLoad fills it. */
static void set_controls(struct edanimparam_s *entry, const NUANIMPCOBJECT_s *object)
{
    SDL_memset(entry, 0, sizeof(*entry));
    entry->id = edanimLookupSpecial((char *)object->name);
    entry->particle_count = (int)object->particle_count;
    entry->sound_count = (int)object->sound_count;
    entry->switch_type = object->trigger;
    entry->switch_id = object->switch_number;
    entry->switch_var = object->distance;
    entry->switch_delay = object->delay;
    entry->sound_last_time = SOUND_NOT_PLAYED_YET;
    entry->bouncy_instance = entry->id >= 0 ? FindPlatInst(edanimLookupInstanceIndex(entry->id)) : -1;
    entry->bouncy_player_grav = object->bounce[0];
    entry->bouncy_tension = object->bounce[1];
    entry->bouncy_damping = object->bounce[2];
}

static void apply_bounce(const struct edanimparam_s *entry)
{
    if (entry->bouncy_instance >= 0) {
        PlatInstBounce(entry->bouncy_instance, entry->bouncy_player_grav, entry->bouncy_tension, entry->bouncy_damping);
    }
}

static void set_entry(struct edanimparam_s *entry, const NUANIMPCOBJECT_s *object)
{
    set_controls(entry, object);
    for (uint32_t i = 0; i < object->particle_count; i++) {
        set_particle(entry, (int)i, &object->particles[i]);
    }
    for (uint32_t i = 0; i < object->sound_count; i++) {
        set_sound(entry, (int)i, &object->sounds[i]);
    }
    apply_bounce(entry);
}

static bool load_dynamic(NUANIMPCOBJECTS_s *objects, const char *txt)
{
    if (objects->count > INT_MAX) {
        return false;
    }
    struct edanimparam_s *entries = SDL_calloc(objects->count, sizeof(*entries));
    if (!entries) {
        return false;
    }
    for (uint32_t i = 0; i < objects->count; i++) {
        const NUANIMPCOBJECT_s *def = &objects->objects[i];
        set_controls(&entries[i], def);
        if (entries[i].id < 0 || def->switch_number < -1 || def->switch_number >= 128) {
            nw_log_warn(NW_LOG_LOAD, "animpc: %s: %s has an unresolved special or invalid switch", txt, def->name);
            SDL_free(entries);
            return false;
        }
    }
    for (uint32_t i = 0; i < objects->count; i++) {
        apply_bounce(&entries[i]);
    }
    dynamic_entries = entries;
    dynamic_amt = objects;
    return true;
}

/* The patched update uses the same scene-animation triggers for both AMT paths. Larger files
   iterate their authored effect lists here while the retail editor keeps its original table. */
bool nw_animpc_amt_effects(int index, int tick, float dt, struct nugscn_s *scene)
{
    if (!dynamic_amt) {
        return false;
    }
    struct edanimparam_s *entry = &dynamic_entries[index];
    const NUANIMPCOBJECT_s *def = &dynamic_amt->objects[index];
    struct nuspecial_s *special = &scene->specials[entry->id];
    struct nuinstance_s *instance = special->instance;
    struct nuinstanim_s *anim = instance->anim;
    struct numtx_s inverse, world;
    NuMtxInvRSS(&inverse, &special->mtx);
    NuMtxMul(&world, &inverse, anim ? &anim->mtx : &instance->mtx);
    bool moving = anim && anim->playing && scene->instanimdata &&
                  scene->instanimdata[anim->anim_ix] && anim->ltime < scene->instanimdata[anim->anim_ix]->time;
    for (int step = 0; step < (int)dt; step++) {
        for (uint32_t i = 0; i < def->particle_count; i++) {
            const NUANIMPCPARTICLE_s *particle = &def->particles[i];
            int rate = particle->rate;
            if (!rate || (particle->only_moving && !moving) ||
                (rate < 0 && ((int64_t)tick + step) % -(int64_t)rate != 0)) {
                continue;
            }
            int id = LookupDebrisEffect((char *)particle->name);
            if (id >= 0) {
                struct nuvec_s pos = { particle->pos[0], particle->pos[1], particle->pos[2] };
                struct numtx_s orient = numtx_identity;
                NuVecMtxTransform(&pos, &pos, &world);
                NuMtxRotateZ(&orient, (int)SDL_lroundf(SDL_fmodf(particle->rot_z, 360) * DEGREES_TO_TURNS));
                NuMtxRotateY(&orient, (int)SDL_lroundf(SDL_fmodf(particle->rot_y, 360) * DEGREES_TO_TURNS));
                NuMtxMul(&orient, &orient, &world);
                AddVariableShotDebrisEffectMtx2(id, &pos, rate < 0 ? 1 : rate, &orient, &numtx_identity);
            }
        }
    }
    for (uint32_t i = 0; i < def->sound_count; i++) {
        const NUANIMPCSOUND_s *sound = &def->sounds[i];
        double at = sound->timing;
        bool play = sound->repeats ? at >= 1 && floor(tick / at) < floor((tick + dt) / at) :
                    anim && ((entry->sound_last_time < at && at <= anim->ltime) ||
                             (anim->oscillate && anim->ltime <= at && at < fabsf(entry->sound_last_time)));
        int id = play ? edbitsLookupSoundFX((char *)sound->name) : -1;
        if (id >= 0) {
            struct nuvec_s pos = { sound->pos[0], sound->pos[1], sound->pos[2] };
            NuVecMtxTransform(&pos, &pos, &world);
            edbitsSoundPlay(&pos, id);
        }
    }
    if (anim) {
        entry->sound_last_time = anim->oscillate ? -anim->ltime : anim->ltime;
    }
    return true;
}

static char *read_object_text(const char *anm, char *path, size_t capacity, size_t *size)
{
    size_t length = SDL_strlen(anm);
    if (!nw_animpc_enabled() || length < 4 || length >= capacity ||
        SDL_strcasecmp(anm + length - 4, ".anm") != 0) {
        return NULL;
    }
    SDL_memcpy(path, anm, length - 4);
    SDL_memcpy(path + length - 4, ".amt", sizeof(".amt"));
    return nw_animpc_read(path, size);
}

/* The level's objects from its text; NULL when there is none or it cannot be used. */
static NUANIMPCOBJECTS_s *read_objects(const char *anm, char *txt, size_t txt_size)
{
    size_t size;
    char *text = read_object_text(anm, txt, txt_size, &size);
    if (!text) {
        return NULL;
    }
    NUCOREPCERROR_s error;
    NUANIMPCOBJECTS_s *objects = NuAnimPCObjectsRead(text, size, txt, &error);
    SDL_free(text);
    if (!objects) {
        nw_log_warn(NW_LOG_LOAD, "animpc: %s", error.text);
        return NULL;
    }
    for (uint32_t i = 0; i < objects->count; i++) {
        const NUANIMPCOBJECT_s *def = &objects->objects[i];
        if (!isfinite(def->delay) || def->switch_number < -1 || def->switch_number >= 128) {
            nw_log_warn(NW_LOG_LOAD, "animpc: %s: %s has an invalid delay or switch", txt, def->name);
            NuAnimPCObjectsFree(objects);
            return NULL;
        }
    }
    return objects;
}

/* Whether two entries of the table say the same: names as text, the rest as it is. */
static bool same_entry(const struct edanimparam_s *a, const struct edanimparam_s *b)
{
    bool same = a->id == b->id && a->particle_count == b->particle_count && a->sound_count == b->sound_count &&
                a->switch_type == b->switch_type && a->switch_id == b->switch_id && a->switch_var == b->switch_var &&
                a->switch_delay == b->switch_delay && a->bouncy_instance == b->bouncy_instance &&
                a->bouncy_player_grav == b->bouncy_player_grav && a->bouncy_tension == b->bouncy_tension &&
                a->bouncy_damping == b->bouncy_damping;
    for (int i = 0; same && i < a->particle_count && i < TABLE_EFFECTS; i++) {
        same = !SDL_strncmp(a->particle_name[i], b->particle_name[i], EFFECT_NAME) &&
               a->particle_rate[i] == b->particle_rate[i] && !a->particle_switch[i] == !b->particle_switch[i] &&
               !SDL_memcmp(&a->particle_pos[i], &b->particle_pos[i], sizeof(a->particle_pos[i])) &&
               a->particle_rotz[i] == b->particle_rotz[i] && a->particle_roty[i] == b->particle_roty[i];
    }
    for (int i = 0; same && i < a->sound_count && i < TABLE_EFFECTS; i++) {
        same = !SDL_strncmp(a->sound_name[i], b->sound_name[i], EFFECT_NAME) &&
               a->sound_switch[i] == b->sound_switch[i] && a->sound_timing[i] == b->sound_timing[i] &&
               !SDL_memcmp(&a->sound_pos[i], &b->sound_pos[i], sizeof(a->sound_pos[i]));
    }
    return same;
}

/* Compare: the game loads its .ANM; the table the text would make is put beside it, and the log says how many
   objects are the same. The game keeps its own. */
static int compare_tables(char *filename, const NUANIMPCOBJECTS_s *objects, const char *txt)
{
    int loaded = edanimFileLoad__retail(filename);
    unsigned same = 0;
    for (uint32_t i = 0; i < objects->count && (int)i < edanim_next_param; i++) {
        struct edanimparam_s game = AnimParams[i];
        set_entry(&AnimParams[i], &objects->objects[i]);
        same += same_entry(&game, &AnimParams[i]);
        AnimParams[i] = game;
    }
    nw_log_info(NW_LOG_LOAD, "animpc: %s: %u of its %u objects are the game's %d, field for field", txt, same,
                objects->count, edanim_next_param);
    return loaded;
}

/* Asked by the game where it decides whether a level has animated objects to load (game/main.c, through a
   patch): whether the level's text is there, so that the .anm need not be. */
int nw_animpc_has_objects(const char *anm)
{
    char txt[256];
    size_t size;
    char *text = read_object_text(anm, txt, sizeof(txt), &size);
    bool found = text != NULL;
    SDL_free(text);
    return found;
}

int edanimFileLoad(char *filename)
{
    nw_animpc_amt_reset();
    char txt[256];
    NUANIMPCOBJECTS_s *objects = read_objects(filename, txt, sizeof(txt));
    if (!objects) {
        return edanimFileLoad__retail(filename);
    }
    int loaded = 1;
    if (nw_animpc_comparing()) {
        loaded = fits(objects) ? compare_tables(filename, objects, txt) : edanimFileLoad__retail(filename);
    } else if (objects->count && !(activations = SDL_calloc(objects->count, sizeof(*activations)))) {
        loaded = edanimFileLoad__retail(filename);
    } else if (!fits(objects)) {
        if (load_dynamic(objects, txt)) {
            activation_count = objects->count;
            nw_log_info(NW_LOG_LOAD, "animpc: %s gives the level %u dynamically allocated animated objects",
                        txt, objects->count);
            return 1;
        }
        nw_animpc_amt_reset();
        nw_log_warn(NW_LOG_LOAD, "animpc: %s: could not load dynamic AMT data", txt);
        loaded = edanimFileLoad__retail(filename);
    } else {
        activation_count = objects->count;
        for (uint32_t i = 0; i < objects->count; i++) {
            set_entry(&AnimParams[i], &objects->objects[i]);
        }
        edanim_next_param = (int)objects->count;
        nw_log_info(NW_LOG_LOAD, "animpc: %s gives the level its %u animated objects", txt, objects->count);
    }
    NuAnimPCObjectsFree(objects);
    return loaded;
}
