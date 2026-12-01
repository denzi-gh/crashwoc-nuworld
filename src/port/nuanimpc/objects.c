/* A level's animated objects as text (docs/anm-spec.md), read into NUANIMPCOBJECTS_s: the vocabulary, a small
   function a word, in the order of the spec's tables. The words, their values and their order are the same as
   crashWoCEditor/anm_txt.py's VOCABULARY. */
#include "port/nuanimpc/nuanimpc_objects.h"
#include "port/nucorepc/nucorepc_txt.h"

#define OBJECT(target) ((NUANIMPCOBJECT_s *)(target))
#define PARTICLE(target) ((NUANIMPCPARTICLE_s *)(target))
#define SOUND(target) ((NUANIMPCSOUND_s *)(target))

static bool read_vector(NUCOREPCTXT_s *txt, float v[3])
{
    return NuCorePCTxtFloat(txt, &v[0]) && NuCorePCTxtFloat(txt, &v[1]) && NuCorePCTxtFloat(txt, &v[2]);
}

/* The particle block. */

static bool word_particle_name(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtString(txt, &PARTICLE(t)->name);
}

static bool word_rate(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtInt(txt, &PARTICLE(t)->rate);
}

static bool word_only_moving(NUCOREPCTXT_s *txt, void *t)
{
    (void)txt;
    PARTICLE(t)->only_moving = true;
    return true;
}

static bool word_particle_pos(NUCOREPCTXT_s *txt, void *t)
{
    return read_vector(txt, PARTICLE(t)->pos);
}

static bool word_rot_y(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtFloat(txt, &PARTICLE(t)->rot_y);
}

static bool word_rot_z(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtFloat(txt, &PARTICLE(t)->rot_z);
}

/* The sound block. */

static bool word_sound_name(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtString(txt, &SOUND(t)->name);
}

static bool word_every(NUCOREPCTXT_s *txt, void *t)
{
    SOUND(t)->repeats = SOUND(t)->has_every = true;
    return NuCorePCTxtFloat(txt, &SOUND(t)->timing);
}

static bool word_at(NUCOREPCTXT_s *txt, void *t)
{
    SOUND(t)->has_at = true;
    return NuCorePCTxtFloat(txt, &SOUND(t)->timing);
}

static bool word_sound_pos(NUCOREPCTXT_s *txt, void *t)
{
    return read_vector(txt, SOUND(t)->pos);
}

/* The object block. */

static bool word_name(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtString(txt, &OBJECT(t)->name);
}

static bool word_trigger(NUCOREPCTXT_s *txt, void *t)
{
    static const char *const kinds[NUANIMPC_TRIGGERS] = {
        "none", "switch", "switch_once", "switch_loop", "proximity", "proximity_once", "proximity_loop",
        "terrain", "terrain_once", "terrain_loop", "no_anim", "play", "play_loop",
    };
    return NuCorePCTxtChoice(txt, kinds, NUANIMPC_TRIGGERS, &OBJECT(t)->trigger);
}

static bool word_switch(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtInt(txt, &OBJECT(t)->switch_number);
}

static bool word_distance(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtFloat(txt, &OBJECT(t)->distance);
}

static bool word_delay(NUCOREPCTXT_s *txt, void *t)
{
    return NuCorePCTxtFloat(txt, &OBJECT(t)->delay);
}

static bool word_bounce(NUCOREPCTXT_s *txt, void *t)
{
    return read_vector(txt, OBJECT(t)->bounce);
}

static void *open_particle(NUCOREPCTXT_s *txt, void *t)
{
    return NUCOREPC_PUSH(txt, OBJECT(t)->particles, OBJECT(t)->particle_count);
}

static void *open_sound(NUCOREPCTXT_s *txt, void *t)
{
    return NUCOREPC_PUSH(txt, OBJECT(t)->sounds, OBJECT(t)->sound_count);
}

static void *open_object(NUCOREPCTXT_s *txt, void *t)
{
    NUANIMPCOBJECTS_s *objects = t;
    NUANIMPCOBJECT_s *object = NUCOREPC_PUSH(txt, objects->objects, objects->count);
    if (object) {
        object->switch_number = NUANIMPC_NO_SWITCH;
    }
    return object;
}

#define WORD(word, handler) { .name = #word, .read = word_##handler }
#define BLOCK(word, vocabulary) { .name = #word, .open = open_##word, .block = &vocabulary, .repeat = true }
#define VOCABULARY(words) { words, sizeof(words) / sizeof(*(words)) }

static const NUCOREPCWORD_s particle_words[] = {
    WORD(name, particle_name), WORD(rate, rate), WORD(only_moving, only_moving), WORD(pos, particle_pos),
    WORD(rot_y, rot_y), WORD(rot_z, rot_z),
};
static const NUCOREPCVOCABULARY_s particle_vocabulary = VOCABULARY(particle_words);

static const NUCOREPCWORD_s sound_words[] = {
    WORD(name, sound_name), WORD(every, every), WORD(at, at), WORD(pos, sound_pos),
};
static const NUCOREPCVOCABULARY_s sound_vocabulary = VOCABULARY(sound_words);

static const NUCOREPCWORD_s object_words[] = {
    WORD(name, name), WORD(trigger, trigger), WORD(switch, switch), WORD(distance, distance), WORD(delay, delay),
    BLOCK(particle, particle_vocabulary), BLOCK(sound, sound_vocabulary), WORD(bounce, bounce),
};
static const NUCOREPCVOCABULARY_s object_vocabulary = VOCABULARY(object_words);

static const NUCOREPCWORD_s file_words[] = { BLOCK(object, object_vocabulary) };
static const NUCOREPCVOCABULARY_s file_vocabulary = VOCABULARY(file_words);

/* What an object must have, checked when the whole file is read: the reason names the object, not a line. */
static bool check_object(const NUANIMPCOBJECT_s *object, uint32_t number, const char *where, NUCOREPCERROR_s *error)
{
    if (!object->name) {
        return NuCorePCFail(error, "%s: object %u (no name): no name", where, number);
    }
    for (uint32_t i = 0; i < object->particle_count; i++) {
        if (!object->particles[i].name) {
            return NuCorePCFail(error, "%s: object %u (%s): particle %u has no name", where, number, object->name, i + 1);
        }
    }
    for (uint32_t i = 0; i < object->sound_count; i++) {
        const NUANIMPCSOUND_s *sound = &object->sounds[i];
        if (!sound->name) {
            return NuCorePCFail(error, "%s: object %u (%s): sound %u has no name", where, number, object->name, i + 1);
        }
        if (sound->has_every == sound->has_at) {
            return NuCorePCFail(error, "%s: object %u (%s): sound %u needs one of every and at", where, number,
                                object->name, i + 1);
        }
    }
    return true;
}

NUANIMPCOBJECTS_s *NuAnimPCObjectsRead(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    NUCOREPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    where = where ? where : "<txt>";
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUANIMPCOBJECTS_s *objects = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*objects)) : NULL;
    if (!objects) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    objects->arena = arena;
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where, .arena = arena, .error = error };
    bool ok = NuCorePCTxtRead(&txt, &file_vocabulary, objects);
    for (uint32_t i = 0; ok && i < objects->count; i++) {
        ok = check_object(&objects->objects[i], i + 1, where, error);
    }
    if (!ok) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return objects;
}

void NuAnimPCObjectsFree(NUANIMPCOBJECTS_s *objects)
{
    if (objects) {
        NuCorePCArenaDestroy(objects->arena); /* the list lives in its own arena */
    }
}
