/* A level's NAME.AMT (docs/anm-spec.md) in place of its NAME.ANM.

   The game loads a level's .ANM with edanimFileLoad (gamelib/edanim.c), which fills its table of animated
   objects. That is wrapped here: when the text is there beside the .ANM (in the game, in the data folder or in
   an overlay) the table is filled from it instead, and the game goes on as it always did. The table is the
   game's, with its sizes: more objects, particles or sounds than it holds are refused with the reason. */
#include <SDL3/SDL.h>

#include "gamelib/terrain.h"
#include "platform/log.h"
#include "port/animpc.h"
#include "port/animpc_internal.h"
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

/* What the game's table cannot hold; the reason in the log. */
static bool fits(const NUANIMPCOBJECTS_s *objects, const char *txt)
{
    if (objects->count > TABLE_OBJECTS) {
        nw_log_warn(NW_LOG_LOAD, "animpc: %s: %u objects, the game's table holds %d", txt, objects->count,
                    TABLE_OBJECTS);
        return false;
    }
    for (uint32_t i = 0; i < objects->count; i++) {
        const NUANIMPCOBJECT_s *object = &objects->objects[i];
        if (object->particle_count > TABLE_EFFECTS || object->sound_count > TABLE_EFFECTS) {
            nw_log_warn(NW_LOG_LOAD, "animpc: %s: %s has more than %d particles or sounds, which the game's table holds",
                        txt, object->name, TABLE_EFFECTS);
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
static void set_entry(struct edanimparam_s *entry, const NUANIMPCOBJECT_s *object)
{
    SDL_memset(entry, 0, sizeof(*entry));
    entry->id = edanimLookupSpecial((char *)object->name);
    entry->particle_count = (int)object->particle_count;
    entry->sound_count = (int)object->sound_count;
    entry->switch_type = object->trigger;
    entry->switch_id = object->switch_number;
    entry->switch_var = object->distance;
    entry->switch_delay = object->delay;
    for (uint32_t i = 0; i < object->particle_count; i++) {
        set_particle(entry, (int)i, &object->particles[i]);
    }
    entry->sound_last_time = SOUND_NOT_PLAYED_YET;
    for (uint32_t i = 0; i < object->sound_count; i++) {
        set_sound(entry, (int)i, &object->sounds[i]);
    }
    entry->bouncy_instance = FindPlatInst(edanimLookupInstanceIndex(entry->id));
    entry->bouncy_player_grav = object->bounce[0];
    entry->bouncy_tension = object->bounce[1];
    entry->bouncy_damping = object->bounce[2];
    if (entry->bouncy_instance != -1) {
        PlatInstBounce(entry->bouncy_instance, object->bounce[0], object->bounce[1], object->bounce[2]);
    }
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
    } else if (!fits(objects, txt)) {
        NuAnimPCObjectsFree(objects);
        objects = NULL;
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
    char txt[256];
    NUANIMPCOBJECTS_s *objects = read_objects(filename, txt, sizeof(txt));
    if (!objects) {
        return edanimFileLoad__retail(filename);
    }
    int loaded = 1;
    if (nw_animpc_comparing()) {
        loaded = compare_tables(filename, objects, txt);
    } else {
        for (uint32_t i = 0; i < objects->count; i++) {
            set_entry(&AnimParams[i], &objects->objects[i]);
        }
        edanim_next_param = (int)objects->count;
        nw_log_info(NW_LOG_LOAD, "animpc: %s gives the level its %u animated objects", txt, objects->count);
    }
    NuAnimPCObjectsFree(objects);
    return loaded;
}
