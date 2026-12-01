#include "port/objpc.h"

#include <SDL3/SDL.h>
#include <fenv.h>
#include <limits.h>
#include <math.h>

#include "numath/numtx.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/nuanimpc/paths.h"
#include "port/nuanimpc/nuanimpc_objects.h"
#include "port/objpc_retail.h"
#include "shim/shim.h"
#include "vfs/sha256.h"
#include "vfs/vfs.h"

static NuAnimPCPaths paths;
static NUANIMPCOBJECTS_s *controls;
static const NuAnimPCPath *active[64];
static bool configured[64];
static float contact_frames[64];
static int active_record = -1;
static NwObjPCEffectObserver effect_observer;

void nw_objpc_effect_observer(NwObjPCEffectObserver observer)
{
    effect_observer = observer;
}

bool nw_objpc_dispatch_effect(int object, bool sound, int resource, int count, const struct nuvec_s *position)
{
    return !effect_observer || effect_observer(object, sound, resource, count, position);
}

void nw_objpc_reset(void)
{
    nw_objpc_native_reset();
    SDL_zeroa(active);
    SDL_zeroa(configured);
    active_record = -1;
    NuAnimPCObjectsFree(controls);
    controls = NULL;
    NuAnimPCPathsFree(&paths);
}

int nw_objpc_record(void)
{
    return active_record;
}

bool nw_objpc_configured(int record)
{
    return nw_objpc_native_configured(record) ||
           (record >= 0 && record < (int)SDL_arraysize(configured) && configured[record]);
}

static bool matching_source(const char *obj, const char *expected)
{
    const NwVfs *vfs = nw_shim_file_vfs();
    NwVfsFile *file = vfs && expected ? nw_vfs_open(vfs, obj, NW_VFS_READ) : NULL;
    if (!file) {
        return false;
    }
    NwSha256 sha;
    nw_sha256_init(&sha);
    uint8_t bytes[4096], digest[NW_SHA256_SIZE];
    char hex[NW_SHA256_HEX];
    int64_t n;
    while ((n = nw_vfs_read(file, bytes, sizeof(bytes))) > 0) {
        nw_sha256_update(&sha, bytes, (size_t)n);
    }
    nw_vfs_close(file);
    nw_sha256_final(&sha, digest);
    nw_sha256_hex(digest, hex);
    return n == 0 && SDL_strcmp(hex, expected) == 0;
}

bool nw_objpc_begin(const char *obj)
{
    nw_objpc_reset();
    const char *enabled = SDL_getenv("NUWORLD_OBJPC");
    if (!enabled || SDL_strcmp(enabled, "on") != 0) {
        return false;
    }
    char path[NW_VFS_PATH_MAX];
    size_t n = SDL_strlen(obj);
    if (n < 4 || n >= sizeof(path) || SDL_strcasecmp(obj + n - 4, ".obj") != 0) {
        return false;
    }
    SDL_memcpy(path, obj, n - 4);
    SDL_memcpy(path + n - 4, ".obt", sizeof(".obt"));
    size_t size;
    void *bytes = nw_animpc_read(path, &size);
    if (!bytes) {
        return false;
    }
    NUCOREPCERROR_s error = {0};
    controls = NuAnimPCObjectsReadOBT(bytes, size, path, &error);
    SDL_free(bytes);
    if (!controls) {
        nw_log_warn(NW_LOG_LOAD, "objpc: %s", error.text);
        return false;
    }
    if (controls->version != 1) {
        nw_objpc_reset();
        return false;
    }
    SDL_memcpy(path + n - 4, ".obp", sizeof(".obp"));
    bytes = nw_animpc_read(path, &size);
    if (!bytes) {
        return true; /* Records without motion can be driven by OBT alone. */
    }
    bool ok = NuAnimPCPathsRead(&paths, bytes, size, &error);
    SDL_free(bytes);
    if (!ok) {
        nw_log_warn(NW_LOG_LOAD, "objpc: %s: %s", path, error.text);
    } else if (!matching_source(obj, paths.source_sha256) || paths.sample_hz != controls->source_hz) {
        nw_log_warn(NW_LOG_LOAD, "objpc: %s: source OBJ checksum differs", path);
        nw_objpc_reset();
        return false;
    }
    if (!ok) {
        nw_objpc_reset();
    }
    return ok;
}

static const NuAnimPCPath *find_path(const char *id, float last_frame)
{
    for (uint32_t i = 0; i < paths.count; i++) {
        const NuAnimPCPath *candidate = &paths.paths[i];
        const NUANIMPCTRANSFORM_s *transform = &paths.set.transforms[candidate->transform];
        if (SDL_strcmp(candidate->id, id) == 0) {
            return transform->length == last_frame && transform->channel_count == 6 &&
                   transform->flags == NUANIMPC_ROTATES ? candidate : NULL;
        }
    }
    return NULL;
}

static bool effects_fit(const NUANIMPCOBJECT_s *object)
{
    if (object->particle_count > 8 || object->sound_count > 8 || object->switch_number >= 128) {
        return false;
    }
    for (uint32_t i = 0; i < object->particle_count; i++) {
        const NUANIMPCPARTICLE_s *particle = &object->particles[i];
        if (SDL_strlen(particle->name) >= 16 || particle->rate == INT_MIN ||
            fabsf(particle->rot_y) > 180 || fabsf(particle->rot_z) > 180) {
            return false;
        }
    }
    for (uint32_t i = 0; i < object->sound_count; i++) {
        const NUANIMPCSOUND_s *sound = &object->sounds[i];
        if (SDL_strlen(sound->name) >= 16 || (sound->repeats ?
            sound->clock != 1 || sound->timing * controls->source_hz < 0.5f ||
            sound->timing * controls->source_hz >= (float)INT_MAX :
            sound->clock != 0 || sound->direction != object->oscillates)) {
            return false;
        }
    }
    return true;
}

/* Preserve the retail float when the text still carries its exported time.
   The normalized seconds can be one rounding step away after multiplication. */
static float frame_time(float seconds, float hz, float origin, float retail)
{
    int rounding = fegetround();
    fesetround(FE_TONEAREST);
    volatile float exported = (float)(((double)retail - origin) / hz);
    volatile float restored = (float)((double)seconds * hz + origin);
    fesetround(rounding);
    return seconds == exported ? retail : restored;
}

static void apply_effects(struct edobject_s *retail, const NUANIMPCOBJECT_s *object, float hz)
{
    int old_sounds = retail->num_sounds;
    retail->num_particles = (int)object->particle_count;
    for (int i = 0; i < retail->num_particles; i++) {
        const NUANIMPCPARTICLE_s *p = &object->particles[i];
        SDL_strlcpy(retail->particle_name[i], p->name, sizeof(retail->particle_name[i]));
        retail->particle_type[i] = -1;
        retail->particle_rate[i] = p->rate;
        retail->particle_switch[i] = p->only_moving;
        SDL_memcpy(&retail->particle_pos[i], p->pos, sizeof(p->pos));
        retail->particle_roty[i] = (short)(int)SDL_roundf(p->rot_y * (65536.0f / 360.0f));
        retail->particle_rotz[i] = (short)(int)SDL_roundf(p->rot_z * (65536.0f / 360.0f));
    }
    retail->num_sounds = (int)object->sound_count;
    for (int i = 0; i < retail->num_sounds; i++) {
        const NUANIMPCSOUND_s *s = &object->sounds[i];
        bool same_sound = i < old_sounds && retail->sound_type[i] == s->repeats &&
                          SDL_strncmp(retail->sound_name[i], s->name, sizeof(retail->sound_name[i])) == 0;
        float at = same_sound ? frame_time(s->timing, hz, 1, retail->sound_timing[i]) : 1 + s->timing * hz;
        SDL_strlcpy(retail->sound_name[i], s->name, sizeof(retail->sound_name[i]));
        retail->sound_id[i] = -1;
        retail->sound_type[i] = s->repeats;
        retail->sound_timing[i] = s->repeats ? SDL_roundf(s->timing * hz) : at;
        SDL_memcpy(&retail->sound_pos[i], s->pos, sizeof(s->pos));
    }
}

void nw_objpc_apply(int record, const char *name, struct edobject_s *retail)
{
    if (!controls || record < 0 || record >= (int)SDL_arraysize(active) ||
        (uint32_t)record >= controls->count) {
        return;
    }
    const NUANIMPCOBJECT_s *object = &controls->objects[record];
    bool moving = retail->num_waypoints > 1;
    if (SDL_strncmp(name, object->name, 20) != 0 || moving != (object->path != NULL) || !effects_fit(object)) {
        nw_log_warn(NW_LOG_LOAD, "objpc: incompatible OBT record %d (%s)", record + 1, name);
        return;
    }
    if (moving) {
        float last = 1;
        for (int i = 0; i < retail->num_waypoints - 1; i++) {
            last += retail->waypoint_time[i];
        }
        active[record] = find_path(object->path, last);
        if (!active[record]) {
            nw_log_warn(NW_LOG_LOAD, "objpc: no compatible OBP for record %d (%s)", record + 1, name);
            return;
        }
    }
    float hz = (float)controls->source_hz;
    float start = SDL_roundf(1 + object->start_offset * hz);
    if (!(fabsf(start) < (float)INT_MAX)) {
        active[record] = NULL;
        return;
    }
    configured[record] = true;
    retail->anim_speed = object->speed;
    retail->anim_start_offset = (int)start;
    retail->anim_pause = frame_time(object->pause, hz, 0, retail->anim_pause);
    retail->oscillate = object->oscillates;
    retail->repeating = object->repeats;
    retail->switch_type = object->trigger >= NUANIMPC_TRIGGER_PLAY ? 0 : object->trigger;
    retail->switch_id = object->switch_number;
    if (retail->switch_type == NUANIMPC_TRIGGER_TERRAIN) {
        retail->switch_var = frame_time(object->initial_contact_hold, hz, 0, SDL_max(0, retail->switch_var));
        contact_frames[record] = frame_time(object->contact_hold, hz, 0, 10.0f);
    } else {
        retail->switch_var = object->distance;
    }
    retail->switch_delay = frame_time(object->delay, hz, 0, retail->switch_delay);
    retail->bouncy_player_grav = object->bounce[0];
    retail->bouncy_tension = object->bounce[1];
    retail->bouncy_damping = object->bounce[2];
    if (retail->num_waypoints) {
        SDL_memcpy(&retail->waypoints[0], object->origin, sizeof(object->origin));
    }
    apply_effects(retail, object, hz);
}

float nw_objpc_contact_hold(int record)
{
    return configured[record] ? contact_frames[record] : 10.0f;
}

void nw_objpc_note_platform(int record)
{
    if (active_record < 0 && active[record]) {
        active_record = record;
    }
}

bool nw_objpc_pose(int record, float frame, struct numtx_s *pose)
{
    const NuAnimPCPath *path = active[record];
    if (!path) {
        return false;
    }
    const NUANIMPCTRANSFORM_s *active = &paths.set.transforms[path->transform];
    /* Reuse the game's angle table and its order of quantization and basis conversion. */
    const float units = 10430.378f;
    float rx = -NuAnimPCChannelValue(active, NUANIMPC_RX, frame, 0) * units;
    float ry = -NuAnimPCChannelValue(active, NUANIMPC_RY, frame, 0) * units;
    float rz = NuAnimPCChannelValue(active, NUANIMPC_RZ, frame, 0) * units;
    const float *origin = paths.relative ? controls->objects[record].origin : path->origin;
    float x = NuAnimPCChannelValue(active, NUANIMPC_TX, frame, 0) + origin[0];
    float y = NuAnimPCChannelValue(active, NUANIMPC_TY, frame, 0) + origin[1];
    float z = NuAnimPCChannelValue(active, NUANIMPC_TZ, frame, 0) + origin[2];
    if (!(fabsf(rx) < (float)INT_MAX && fabsf(ry) < (float)INT_MAX && fabsf(rz) < (float)INT_MAX) ||
        !isfinite(x) || !isfinite(y) || !isfinite(z)) {
        return false;
    }
    struct nuangvec_s angles = { (int)rx, (int)ry, (int)rz };
    NuMtxSetRotateXYZ(pose, &angles);
    pose->_02 = -pose->_02;
    pose->_12 = -pose->_12;
    pose->_20 = -pose->_20;
    pose->_21 = -pose->_21;
    pose->_23 = -pose->_23;
    pose->_30 = x;
    pose->_31 = y;
    pose->_32 = z;
    return true;
}
