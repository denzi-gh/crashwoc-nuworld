#include "port/objpc.h"

#include <SDL3/SDL.h>
#include <limits.h>
#include <math.h>

#include "gamelib/terrain.h"
#include "nu3d/nugscn.h"
#include "numath/numtx.h"
#include "numath/nuvec.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/game.h"
#include "port/nuanimpc/nuanimpc_objects.h"
#include "port/nuanimpc/paths.h"
#include "vfs/vfs.h"

extern unsigned char object_switches[128];
extern struct numtx_s numtx_identity;
extern TerrainSetType *CurTerr;
extern struct nuvec_s *edmainQueryLocVec(void);
extern int LookupDebrisEffect(char *name);
extern int edbitsLookupSoundFX(char *name);
extern void edbitsSoundPlay(struct nuvec_s *pos, int id);
extern void AddVariableShotDebrisEffectMtx2(int effect, struct nuvec_s *pos, int count,
                                          struct numtx_s *orientation, struct numtx_s *unused);

enum { GSP_INSTANCE, GSP_COLLISION };

typedef struct GspBinding {
    const char *scene, *id, *special;
    uint8_t kind;
} GspBinding;

typedef struct NativeObject {
    struct nuinstance_s *instance;
    const NuAnimPCPath *path;
    int platform;
    double phase, duration, hold, delay;
    bool started, stopped, gate, entered;
} NativeObject;

static struct {
    NUANIMPCOBJECTS_s *controls;
    NuAnimPCPaths paths;
    NativeObject *objects;
    double clock;
    int last_contact;
    bool has_contact;
} native;

void nw_objpc_native_reset(void)
{
    SDL_free(native.objects);
    NuAnimPCPathsFree(&native.paths);
    NuAnimPCObjectsFree(native.controls);
    SDL_zero(native);
}

bool nw_objpc_native_configured(int record)
{
    return native.controls && record >= 0 && (uint32_t)record < native.controls->count;
}

static bool read_bindings(void *bytes, size_t size, NUCOREPCARENA_s *arena, void **rows,
                          uint32_t *count, NUCOREPCERROR_s *error)
{
    static const NUCOREPCFORMAT_s format = { "GSCP", "GSP", 1 };
    static const NUCOREPCFIELD_s fields[] = {
        NUCOREPC_FIELD(GspBinding, scene, NUCOREPC_STR, 1, 0),
        NUCOREPC_FIELD(GspBinding, id, NUCOREPC_STR, 1, 0),
        NUCOREPC_FIELD(GspBinding, special, NUCOREPC_STR, 1, 0),
        NUCOREPC_FIELD(GspBinding, kind, NUCOREPC_U8, 1, GSP_INSTANCE),
    };
    static const NUCOREPCRECORD_s record = NUCOREPC_RECORD("binding", GspBinding, fields);
    NUCOREPCFILE_s file;
    return bytes && NuCorePCFileOpen(&file, &format, bytes, size, arena, error) &&
           NuCorePCSchemaRead(&file, NuCorePCFileSection(&file, "SCHM")) &&
           NuCorePCTableRead(&file, "BIND", &record, rows, count);
}

/* The current level scene comes from GSC. Resolve the names after it is loaded;
   the persistent keys used by OBT never depend on the GSC array indices. */
static struct nuinstance_s *resolve(const struct nugscn_s *scene, const GspBinding *bindings,
                                    uint32_t count, const char *scope, const char *id, uint8_t kind)
{
    const char *name = NULL;
    for (uint32_t i = 0; i < count; i++) {
        const GspBinding *binding = &bindings[i];
        if (binding->kind == kind && binding->id && binding->scene &&
            !strcmp(binding->scene, scope) && !strcmp(binding->id, id)) {
            if (name || !binding->special || !binding->special[0]) {
                return NULL;
            }
            name = binding->special;
        }
    }
    struct nuinstance_s *instance = NULL;
    for (int i = 0; name && i < scene->numspecial; i++) {
        const struct nuspecial_s *special = &scene->specials[i];
        if (special->name && !SDL_strcasecmp(special->name, name)) {
            if (instance || !special->instance) {
                return NULL;
            }
            instance = special->instance;
        }
    }
    return instance;
}

static const NuAnimPCPath *resolve_path(const char *id)
{
    const NuAnimPCPath *path = NULL;
    for (uint32_t i = 0; i < native.paths.count; i++) {
        if (!strcmp(native.paths.paths[i].id, id)) {
            if (path) {
                return NULL;
            }
            path = &native.paths.paths[i];
        }
    }
    return path;
}

static bool bind_objects(const struct nugscn_s *scene, const GspBinding *bindings, uint32_t count,
                         NUCOREPCERROR_s *error)
{
    for (uint32_t i = 0; i < native.controls->count; i++) {
        const NUANIMPCOBJECT_s *def = &native.controls->objects[i];
        NativeObject *object = &native.objects[i];
        object->instance = resolve(scene, bindings, count, def->scene, def->instance, GSP_INSTANCE);
        if (!object->instance || (def->path && object->instance->anim) || def->switch_number >= 128) {
            return NuCorePCFail(error, "%s/%s: unresolved instance, existing scene animation or invalid switch",
                                def->scene, def->instance);
        }
        object->platform = -1;
        if (def->collision) {
            struct nuinstance_s *collision = resolve(scene, bindings, count, def->scene,
                                                      def->collision, GSP_COLLISION);
            if (!collision || !CurTerr || !CurTerr->terr ||
                (object->platform = FindPlatInst((int)(collision - scene->instances))) < 0) {
                return NuCorePCFail(error, "%s/%s: unresolved terrain collision", def->scene, def->collision);
            }
        }
        for (uint32_t j = 0; j < i; j++) {
            if (native.objects[j].instance == object->instance ||
                (object->platform >= 0 && native.objects[j].platform == object->platform)) {
                return NuCorePCFail(error, "%s/%s: multiple controllers for the instance or collision",
                                    def->scene, def->instance);
            }
        }
        if (def->path) {
            object->path = resolve_path(def->path);
            if (!object->path) {
                return NuCorePCFail(error, "%s: missing or ambiguous OBP path %s", def->instance, def->path);
            }
            const NUANIMPCTRANSFORM_s *track = &native.paths.set.transforms[object->path->transform];
            object->duration = ((double)track->length - 1) / native.paths.sample_hz;
            if (object->duration <= 0 || !native.paths.relative || (track->flags & NUANIMPC_SCALES)) {
                return NuCorePCFail(error, "%s: native path must be relative, rigid and have positive duration",
                                    def->path);
            }
        }
        object->hold = def->initial_contact_hold;
    }
    return true;
}

static void publish_pose(NativeObject *object, double time)
{
    const NuAnimPCPath *path = object->path;
    NUANIMPCMTX_s matrix;
    const NUANIMPCTRANSFORM_s *track = &native.paths.set.transforms[path->transform];
    NuAnimPCTransformMatrix(track, (float)(1 + time * native.paths.sample_hz), &matrix);
    for (int axis = 0; axis < 3; axis++) {
        matrix.m[12 + axis] += path->origin[axis];
    }
    for (int i = 0; i < 16; i++) {
        if (!isfinite(matrix.m[i])) {
            return;
        }
    }
    SDL_memcpy(&object->instance->mtx, &matrix, sizeof(matrix));
}

bool nw_objpc_load_native(const char *obj, struct nugscn_s *scene)
{
    char file[NW_VFS_PATH_MAX];
    size_t stem = SDL_strlen(obj);
    const char *setting = SDL_getenv("NUWORLD_OBJPC");
    if (!scene || stem < 4 || stem >= sizeof(file) || (setting && !strcmp(setting, "off"))) {
        return false;
    }
    stem -= 4;
    SDL_memcpy(file, obj, stem);
    SDL_memcpy(file + stem, ".obt", 5);
    size_t size = 0;
    void *bytes = nw_animpc_read(file, &size);
    if (!bytes) {
        return false;
    }
    NUCOREPCERROR_s error = {0};
    NUANIMPCOBJECTS_s *controls = NuAnimPCObjectsReadOBT(bytes, size, file, &error);
    SDL_free(bytes);
    if (!controls || controls->version != 2) {
        if (!controls) {
            nw_log_warn(NW_LOG_LOAD, "objpc: %s", error.text);
        }
        NuAnimPCObjectsFree(controls);
        return false;
    }

    nw_objpc_native_reset();
    native.controls = controls;
    bool needs_path = false;
    for (uint32_t i = 0; i < controls->count; i++) {
        needs_path |= controls->objects[i].path != NULL;
    }
    bool ok = controls->count <= INT_MAX;
    if (ok && needs_path) {
        SDL_memcpy(file + stem, ".obp", 5);
        bytes = nw_animpc_read(file, &size);
        ok = bytes && NuAnimPCPathsRead(&native.paths, bytes, size, &error);
        SDL_free(bytes);
    }
    if (ok && controls->count) {
        void *bindings = NULL;
        uint32_t count = 0;
        NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
        native.objects = SDL_calloc(controls->count, sizeof(*native.objects));
        SDL_memcpy(file + stem, ".gsp", 5);
        bytes = nw_animpc_read(file, &size);
        ok = native.objects && arena && read_bindings(bytes, size, arena, &bindings, &count, &error) &&
             bind_objects(scene, bindings, count, &error);
        SDL_free(bytes);
        NuCorePCArenaDestroy(arena);
    }
    if (!ok) {
        nw_log_warn(NW_LOG_LOAD, "objpc: %s: %s", file, error.text[0] ? error.text : "missing data or allocation failed");
        nw_objpc_native_reset();
        return false;
    }
    for (uint32_t i = 0; i < controls->count; i++) {
        NativeObject *object = &native.objects[i];
        const NUANIMPCOBJECT_s *def = &controls->objects[i];
        if (object->path) {
            object->instance->flags.visible = -1;
            publish_pose(object, SDL_clamp(def->start_offset, 0, object->duration));
        }
        if (object->platform >= 0) {
            /* TER can keep a previously hidden platform as a template for an OBJ. */
            CurTerr->terr[CurTerr->platdata[object->platform].terrno].type = 1;
            struct nuinstanim_s *anim = object->instance->anim;
            UpdatePlatinst(object->platform, anim ? &anim->mtx : &object->instance->mtx);
            if (object->path) {
                PlatInstRotate(object->platform,
                               (native.paths.set.transforms[object->path->transform].flags & NUANIMPC_ROTATES) != 0);
            }
            PlatInstBounce(object->platform, def->bounce[0], def->bounce[1], def->bounce[2]);
        }
    }
    nw_log_info(NW_LOG_LOAD, "objpc: loaded %u native objects and %u paths", controls->count, native.paths.count);
    return true;
}

static bool trigger_active(const NUANIMPCOBJECT_s *def, NativeObject *object, double dt, int contact)
{
    switch (def->trigger) {
    case NUANIMPC_TRIGGER_SWITCH:
    case NUANIMPC_TRIGGER_SWITCH_ONCE:
    case NUANIMPC_TRIGGER_SWITCH_LOOP:
        return def->switch_number >= 0 && object_switches[def->switch_number];
    case NUANIMPC_TRIGGER_PROXIMITY:
    case NUANIMPC_TRIGGER_PROXIMITY_ONCE:
    case NUANIMPC_TRIGGER_PROXIMITY_LOOP: {
        const struct nuvec_s *player = edmainQueryLocVec();
        if (!player) {
            return false;
        }
        const struct numtx_s *m = object->instance->anim ? &object->instance->anim->mtx : &object->instance->mtx;
        double x = (double)player->x - m->_30, y = (double)player->y - m->_31, z = (double)player->z - m->_32;
        return def->distance >= 0 && x*x + y*y + z*z < (double)def->distance * def->distance;
    }
    case NUANIMPC_TRIGGER_TERRAIN:
        object->hold = contact == object->platform ? def->contact_hold : SDL_max(0, object->hold - dt);
        return contact == object->platform || object->hold > 0;
    case NUANIMPC_TRIGGER_TERRAIN_ONCE:
    case NUANIMPC_TRIGGER_TERRAIN_LOOP:
        return contact == object->platform;
    default:
        return true;
    }
}

static bool gated(int trigger)
{
    return trigger == NUANIMPC_TRIGGER_SWITCH || trigger == NUANIMPC_TRIGGER_PROXIMITY ||
           trigger == NUANIMPC_TRIGGER_TERRAIN;
}

static bool repeat_crossing(double before, double after, double interval, double offset)
{
    return after >= offset &&
           floor((before - offset) / interval) < floor((after - offset) / interval);
}

static bool cue_crossed(const NUANIMPCSOUND_s *sound, const NUANIMPCOBJECT_s *def, const NativeObject *object,
                        double before, double after, double clock_before)
{
    if (sound->clock == 1) {
        return sound->repeats ? repeat_crossing(clock_before, native.clock, sound->timing, sound->timing) :
                               clock_before < sound->timing && sound->timing <= native.clock;
    }
    if (!object->path || before == after) {
        return false;
    }
    double duration = object->duration, at = sound->timing;
    if (sound->repeats) {
        return repeat_crossing(before, after, at, at);
    }
    if (at < 0 || at > duration) {
        return false;
    }
    double leg = duration + def->pause;
    double period = def->oscillates ? 2 * leg : leg;
    bool forward = (!object->entered && at == 0 && before <= 0 && after >= 0) ||
                   (def->repeats ? repeat_crossing(before, after, period, at) : before < at && at <= after);
    double back = leg + duration - at;
    return forward || (def->oscillates && sound->direction && at > 0 && at < duration &&
                       (def->repeats ? repeat_crossing(before, after, period, back) : before < back && back <= after));
}

static void emit_effects(const NUANIMPCOBJECT_s *def, NativeObject *object, int index, double before,
                         double after, double clock_before, bool moving)
{
    struct numtx_s *pose = object->instance->anim ? &object->instance->anim->mtx : &object->instance->mtx;
    for (uint32_t i = 0; i < def->sound_count; i++) {
        const NUANIMPCSOUND_s *sound = &def->sounds[i];
        if (cue_crossed(sound, def, object, before, after, clock_before)) {
            int id = edbitsLookupSoundFX((char *)sound->name);
            struct nuvec_s pos = { sound->pos[0], sound->pos[1], sound->pos[2] };
            NuVecMtxTransform(&pos, &pos, pose);
            if (id >= 0 && nw_objpc_dispatch_effect(index, true, id, 1, &pos)) {
                edbitsSoundPlay(&pos, id);
            }
        }
    }
    double hz = native.controls->source_hz;
    double old_tick = floor(clock_before * hz), tick = floor(native.clock * hz);
    for (uint32_t i = 0; i < def->particle_count; i++) {
        const NUANIMPCPARTICLE_s *particle = &def->particles[i];
        int rate = particle->rate;
        if (!rate || (particle->only_moving && !moving) || old_tick == tick ||
            (rate < 0 && !repeat_crossing(old_tick, tick, -(double)rate, 0))) {
            continue;
        }
        int id = LookupDebrisEffect((char *)particle->name);
        struct nuvec_s pos = { particle->pos[0], particle->pos[1], particle->pos[2] };
        NuVecMtxTransform(&pos, &pos, pose);
        int number = rate < 0 ? 1 : rate;
        if (id >= 0 && nw_objpc_dispatch_effect(index, false, id, number, &pos)) {
            struct numtx_s local = numtx_identity, orientation;
            NuMtxRotateZ(&local, (int)(SDL_fmodf(particle->rot_z, 360) * (65536.0f / 360)));
            NuMtxRotateY(&local, (int)(SDL_fmodf(particle->rot_y, 360) * (65536.0f / 360)));
            NuMtxMul(&orientation, &local, pose);
            AddVariableShotDebrisEffectMtx2(id, &pos, number, &orientation, &numtx_identity);
        }
    }
}

void nw_objpc_native_contact(int platform)
{
    native.last_contact = platform;
    native.has_contact = true;
}

void nw_objpc_native_update(float dt)
{
    if (!native.controls) {
        return;
    }
    int contact = native.has_contact ? native.last_contact : -1;
    native.has_contact = false;
    double seconds = dt * nw_game_tick_seconds();
    double clock_before = native.clock;
    native.clock += seconds;
    for (uint32_t i = 0; i < native.controls->count; i++) {
        NativeObject *object = &native.objects[i];
        const NUANIMPCOBJECT_s *def = &native.controls->objects[i];
        double before = object->phase, after = before;
        bool moving = false;
        if (object->path) {
            bool gate = trigger_active(def, object, seconds, contact);
            if (gate && (!object->started || (object->stopped && !object->gate))) {
                object->phase = def->start_offset;
                object->delay = def->delay;
                object->started = true;
                object->stopped = false;
                object->entered = false;
            }
            object->gate = gate;
            if (object->started && !object->stopped && (!gated(def->trigger) || gate)) {
                double leg = object->duration + def->pause;
                double period = def->oscillates ? 2 * leg : leg;
                before = object->phase;
                double advance = seconds * def->speed;
                double waiting = SDL_min(advance, object->delay);
                object->delay -= waiting;
                after = before + (advance - waiting);
                if (!def->repeats && after >= period) {
                    after = period;
                    object->stopped = true;
                }
                object->phase = after;
                double phase = def->repeats && after >= 0 ? SDL_fmod(after, period) : after;
                bool backwards = def->oscillates && phase >= leg;
                double local = backwards ? phase - leg : phase;
                double time = SDL_clamp(local, 0, object->duration);
                moving = before != after && local >= 0 && local < object->duration;
                publish_pose(object, backwards ? object->duration - time : time);
            }
        }
        if (seconds > 0) {
            emit_effects(def, object, (int)i, before, after, clock_before, moving);
        }
        object->entered |= after > before && after >= 0;
    }
}
