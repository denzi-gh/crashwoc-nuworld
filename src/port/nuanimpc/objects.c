/* A level's animated objects as text (docs/anm-spec.md), read into NUANIMPCOBJECTS_s: the vocabulary, a small
   function a word, in the order of the spec's tables. The words, their values and their order are the same as
   crashWoCEditor/anm_txt.py's VOCABULARY. */
#include "port/nuanimpc/nuanimpc_objects.h"
#include "port/nucorepc/nucorepc_txt.h"
#include <math.h>
#include <string.h>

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

static bool word_amt_every(NUCOREPCTXT_s *txt, void *t)
{
    if (!word_every(txt, t)) {
        return false;
    }
    float frames = SOUND(t)->timing;
    return (isfinite(frames) && frames >= 1.0f && frames < 0x1p31f) ||
           NuCorePCTxtFail(txt, "every must be at least one frame and below 2^31 frames");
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
        object->speed = 1;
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
    WORD(name, sound_name), WORD(every, amt_every), WORD(at, at), WORD(pos, sound_pos),
};
static const NUCOREPCVOCABULARY_s sound_vocabulary = VOCABULARY(sound_words);

static const NUCOREPCWORD_s object_words[] = {
    WORD(name, name), WORD(trigger, trigger), WORD(switch, switch), WORD(distance, distance), WORD(delay, delay),
    BLOCK(particle, particle_vocabulary), BLOCK(sound, sound_vocabulary), WORD(bounce, bounce),
};
static const NUCOREPCVOCABULARY_s object_vocabulary = VOCABULARY(object_words);

static const NUCOREPCWORD_s file_words[] = { BLOCK(object, object_vocabulary) };
static const NUCOREPCVOCABULARY_s file_vocabulary = VOCABULARY(file_words);

#define OBJ_VALUE(word, field, reader) \
    static bool word_##word(NUCOREPCTXT_s *txt, void *target) { return reader(txt, &OBJECT(target)->field); }
OBJ_VALUE(scene, scene, NuCorePCTxtString)
OBJ_VALUE(instance, instance, NuCorePCTxtString)
OBJ_VALUE(collision, collision, NuCorePCTxtString)
OBJ_VALUE(legacy_record, legacy_record, NuCorePCTxtInt)
OBJ_VALUE(speed, speed, NuCorePCTxtFloat)
OBJ_VALUE(start_offset, start_offset, NuCorePCTxtFloat)
OBJ_VALUE(pause, pause, NuCorePCTxtFloat)
OBJ_VALUE(contact_hold, contact_hold, NuCorePCTxtFloat)
OBJ_VALUE(initial_contact_hold, initial_contact_hold, NuCorePCTxtFloat)
#undef OBJ_VALUE

static bool word_obj(NUCOREPCTXT_s *txt, void *target)
{
    return NuCorePCTxtInt(txt, &((NUANIMPCOBJECTS_s *)target)->version);
}

static bool word_source_hz(NUCOREPCTXT_s *txt, void *target)
{
    return NuCorePCTxtInt(txt, &((NUANIMPCOBJECTS_s *)target)->source_hz);
}

static bool word_origin(NUCOREPCTXT_s *txt, void *target)
{
    OBJECT(target)->has_origin = true;
    return read_vector(txt, OBJECT(target)->origin);
}

static bool word_motion(NUCOREPCTXT_s *txt, void *target)
{
    NUANIMPCOBJECT_s *object = target;
    object->has_motion = true;
    if (NuCorePCTxtOption(txt, "static")) {
        return true;
    }
    return (NuCorePCTxtOption(txt, "path") && NuCorePCTxtString(txt, &object->path)) ||
           NuCorePCTxtFail(txt, "expected motion static or motion path ID");
}

static bool word_playback(NUCOREPCTXT_s *txt, void *target)
{
    NUANIMPCOBJECT_s *object = target;
    object->oscillates = NuCorePCTxtOption(txt, "ping_pong");
    object->repeats = NuCorePCTxtOption(txt, "loop");
    return object->repeats || NuCorePCTxtOption(txt, "once") || NuCorePCTxtFail(txt, "expected once or loop");
}

static bool word_direction(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const values[] = { "forward", "both" };
    return NuCorePCTxtChoice(txt, values, 2, &SOUND(target)->direction);
}

static bool word_clock(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const values[] = { "path", "level" };
    return NuCorePCTxtChoice(txt, values, 2, &SOUND(target)->clock);
}

static const NUCOREPCWORD_s obt_sound_words[] = {
    WORD(name, sound_name), WORD(every, every), WORD(at, at), WORD(pos, sound_pos),
    WORD(direction, direction), WORD(clock, clock),
};
static const NUCOREPCVOCABULARY_s obt_sound_vocabulary = VOCABULARY(obt_sound_words);
static const NUCOREPCWORD_s obt_object_words[] = {
    WORD(scene, scene), WORD(legacy_record, legacy_record), WORD(legacy_special, name),
    WORD(instance, instance), WORD(collision, collision),
    WORD(origin, origin), WORD(motion, motion), WORD(trigger, trigger), WORD(playback, playback),
    WORD(speed, speed), WORD(start_offset, start_offset), WORD(pause, pause), WORD(switch, switch),
    WORD(distance, distance), WORD(delay, delay), WORD(contact_hold, contact_hold),
    WORD(initial_contact_hold, initial_contact_hold), WORD(bounce, bounce),
    BLOCK(particle, particle_vocabulary), BLOCK(sound, obt_sound_vocabulary),
};
static const NUCOREPCVOCABULARY_s obt_object_vocabulary = VOCABULARY(obt_object_words);
static const NUCOREPCWORD_s obt_words[] = {
    WORD(obj, obj), WORD(source_hz, source_hz), BLOCK(object, obt_object_vocabulary),
};
static const NUCOREPCVOCABULARY_s obt_vocabulary = VOCABULARY(obt_words);

/* What an object must have, checked when the whole file is read: the reason names the object, not a line. */
static bool check_object(const NUANIMPCOBJECT_s *object, uint32_t number, const char *where, NUCOREPCERROR_s *error)
{
    const char *name = object->instance ? object->instance : object->name;
    if (!name) {
        return NuCorePCFail(error, "%s: object %u (no name): no name", where, number);
    }
    for (uint32_t i = 0; i < object->particle_count; i++) {
        if (!object->particles[i].name) {
            return NuCorePCFail(error, "%s: object %u (%s): particle %u has no name", where, number, name, i + 1);
        }
    }
    for (uint32_t i = 0; i < object->sound_count; i++) {
        const NUANIMPCSOUND_s *sound = &object->sounds[i];
        if (!sound->name) {
            return NuCorePCFail(error, "%s: object %u (%s): sound %u has no name", where, number, name, i + 1);
        }
        if (sound->has_every == sound->has_at) {
            return NuCorePCFail(error, "%s: object %u (%s): sound %u needs one of every and at", where, number,
                                name, i + 1);
        }
    }
    return true;
}

static bool finite_vector(const float v[3])
{
    return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]);
}

static bool check_obt(const NUANIMPCOBJECT_s *object, uint32_t i, bool native)
{
    if (!object->scene || !object->scene[0] || !object->has_motion ||
        !isfinite(object->speed) || object->speed <= 0 ||
        !isfinite(object->start_offset) || !isfinite(object->pause) || object->pause < 0 ||
        !isfinite(object->delay) || object->delay < 0 || !isfinite(object->distance) ||
        !isfinite(object->contact_hold) || object->contact_hold < 0 ||
        !isfinite(object->initial_contact_hold) || object->initial_contact_hold < 0 ||
        object->switch_number < -1 || object->trigger == NUANIMPC_TRIGGER_NO_ANIM ||
        !finite_vector(object->origin) || !finite_vector(object->bounce)) {
        return false;
    }
    if (native) {
        bool terrain = object->trigger >= NUANIMPC_TRIGGER_TERRAIN &&
                       object->trigger <= NUANIMPC_TRIGGER_TERRAIN_LOOP;
        if (!object->instance || !object->instance[0] || object->legacy_record || object->name ||
            object->has_origin ||
            (object->collision ? !object->collision[0] : terrain) ||
            (object->path && !object->path[0])) {
            return false;
        }
    } else if (strcmp(object->scene, "main") || object->legacy_record != (int32_t)i + 1 ||
               !object->name || object->instance || object->collision) {
        return false;
    }
    for (uint32_t j = 0; j < object->particle_count; j++) {
        const NUANIMPCPARTICLE_s *p = &object->particles[j];
        if (!finite_vector(p->pos) || !isfinite(p->rot_y) || !isfinite(p->rot_z) ||
            (native && p->rate == INT32_MIN)) {
            return false;
        }
    }
    for (uint32_t j = 0; j < object->sound_count; j++) {
        const NUANIMPCSOUND_s *s = &object->sounds[j];
        if (!finite_vector(s->pos) || !isfinite(s->timing) || (s->repeats && s->timing <= 0)) {
            return false;
        }
    }
    return true;
}

static NUANIMPCOBJECTS_s *read_objects(const char *text, size_t size, const char *where,
                                     NUCOREPCERROR_s *error, bool obt)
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
    bool ok = NuCorePCTxtRead(&txt, obt ? &obt_vocabulary : &file_vocabulary, objects);
    if (ok && obt) {
        if (objects->version == 2 && !objects->source_hz) {
            objects->source_hz = 60;
        }
        if ((objects->version != 1 && objects->version != 2) ||
            (objects->source_hz != 50 && objects->source_hz != 60)) {
            ok = NuCorePCFail(error, "%s: expected obj 1 or 2 and a valid particle tick rate", where);
        }
    }
    for (uint32_t i = 0; ok && i < objects->count; i++) {
        const NUANIMPCOBJECT_s *object = &objects->objects[i];
        ok = check_object(object, i + 1, where, error);
        if (ok && obt && !check_obt(object, i, objects->version == 2)) {
            ok = NuCorePCFail(error, "%s: invalid OBT object %u", where, i + 1);
        }
    }
    if (!ok) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return objects;
}

NUANIMPCOBJECTS_s *NuAnimPCObjectsRead(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    return read_objects(text, size, where, error, false);
}

NUANIMPCOBJECTS_s *NuAnimPCObjectsReadOBT(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    return read_objects(text, size, where, error, true);
}

void NuAnimPCObjectsFree(NUANIMPCOBJECTS_s *objects)
{
    if (objects) {
        NuCorePCArenaDestroy(objects->arena); /* the list lives in its own arena */
    }
}
