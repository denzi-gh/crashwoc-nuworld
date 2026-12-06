#include "port/grasspc.h"

#include <SDL3/SDL.h>
#include <limits.h>
#include <math.h>

#include "gamelib/terrain.h"
#include "numath/numathtypes.h"
#include "nu3d/nugscn.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/game.h"
#include "port/nucorepc/nucorepc_txt.h"
#include "vfs/vfs.h"

extern void NuWindInit(void);
extern int NuWindGCount, NuWindMtxIndex;
extern int edbitsLookupInstance(char *name);

typedef struct GrassPatch {
    const char *id, *model;
    struct nuinstance_s *instance;
    struct nuvec_s centre;
    float radius, density, wind, height, scale[2], yaw[2];
    int32_t count, seed, reactive, project;
} GrassPatch;

static struct {
    NUCOREPCARENA_s *arena;
    GrassPatch *patches;
    struct nuvec4_s *points;
    float *angles;
    uint32_t count;
    int32_t version, retail;
} grass;

#define GRASS_FIELD(name, field, read) \
    static bool grass_##name(NUCOREPCTXT_s *txt, void *target) { return read(txt, &((GrassPatch *)target)->field); }
GRASS_FIELD(id, id, NuCorePCTxtString)
GRASS_FIELD(model, model, NuCorePCTxtString)
GRASS_FIELD(radius, radius, NuCorePCTxtFloat)
GRASS_FIELD(density, density, NuCorePCTxtFloat)
GRASS_FIELD(wind, wind, NuCorePCTxtFloat)
GRASS_FIELD(height, height, NuCorePCTxtFloat)
GRASS_FIELD(count, count, NuCorePCTxtInt)
GRASS_FIELD(seed, seed, NuCorePCTxtInt)
GRASS_FIELD(reactive, reactive, NuCorePCTxtInt)
GRASS_FIELD(project, project, NuCorePCTxtInt)
#undef GRASS_FIELD

static bool grass_centre(NUCOREPCTXT_s *txt, void *target)
{
    struct nuvec_s *c = &((GrassPatch *)target)->centre;
    return NuCorePCTxtFloat(txt, &c->x) && NuCorePCTxtFloat(txt, &c->y) && NuCorePCTxtFloat(txt, &c->z);
}

static bool grass_scale(NUCOREPCTXT_s *txt, void *target)
{
    float *v = ((GrassPatch *)target)->scale;
    return NuCorePCTxtFloat(txt, &v[0]) && NuCorePCTxtFloat(txt, &v[1]);
}

static bool grass_yaw(NUCOREPCTXT_s *txt, void *target)
{
    float *v = ((GrassPatch *)target)->yaw;
    return NuCorePCTxtFloat(txt, &v[0]) && NuCorePCTxtFloat(txt, &v[1]);
}

static bool grass_version(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    return NuCorePCTxtInt(txt, &grass.version);
}

static bool grass_layout(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    static const char *const layouts[] = { "pc", "woc" };
    return NuCorePCTxtChoice(txt, layouts, SDL_arraysize(layouts), &grass.retail);
}

static void *grass_open(NUCOREPCTXT_s *txt, void *target)
{
    (void)target;
    GrassPatch *patch = NUCOREPC_PUSH(txt, grass.patches, grass.count);
    if (patch) {
        *patch = (GrassPatch){ .count = -1, .density = -1, .wind = 0.2f, .height = 1,
                               .reactive = 1, .scale = { 1, 1 }, .yaw = { 0, 360 } };
    }
    return patch;
}

#define WORD(field) { .name = #field, .read = grass_##field }
static const NUCOREPCWORD_s patch_words[] = {
    WORD(id), WORD(model), WORD(centre), WORD(radius), WORD(count), WORD(density),
    WORD(wind), WORD(height), WORD(reactive), WORD(seed), WORD(scale), WORD(yaw), WORD(project),
};
#undef WORD
static const NUCOREPCVOCABULARY_s patch_vocabulary = { patch_words, SDL_arraysize(patch_words) };
static const NUCOREPCWORD_s file_words[] = {
    { .name = "grass", .read = grass_version },
    { .name = "layout", .read = grass_layout },
    { .name = "patch", .open = grass_open, .block = &patch_vocabulary, .repeat = true },
};
static const NUCOREPCVOCABULARY_s file_vocabulary = { file_words, SDL_arraysize(file_words) };

void nw_grass_reset(void)
{
    SDL_free(grass.points);
    SDL_free(grass.angles);
    NuCorePCArenaDestroy(grass.arena);
    SDL_zero(grass);
    nw_wind_capacity(0, 0);
}

static struct nuinstance_s *grass_instance(const struct nugscn_s *scene, const char *name)
{
    if (grass.retail) {
        int index = edbitsLookupInstance((char *)name);
        return index >= 0 && index < scene->numspecial ? scene->specials[index].instance : NULL;
    }
    struct nuinstance_s *found = NULL;
    for (int i = 0; i < scene->numspecial; i++) {
        const struct nuspecial_s *special = &scene->specials[i];
        if (special->name && !SDL_strcasecmp(special->name, name)) {
            if (found || !special->instance) {
                return NULL;
            }
            found = special->instance;
        }
    }
    return found;
}

static bool grass_validate(const struct nugscn_s *scene, NUCOREPCERROR_s *error)
{
    if (grass.version != 1 || grass.count > INT_MAX) {
        return NuCorePCFail(error, "expected grass 1 and a supported patch count");
    }
    int total = 0, largest = 0, groups = 0;
    for (uint32_t i = 0; i < grass.count; i++) {
        GrassPatch *p = &grass.patches[i];
        if (!p->id || !p->id[0] || !p->model || !p->model[0] ||
            !isfinite(p->centre.x) || !isfinite(p->centre.y) || !isfinite(p->centre.z) ||
            !isfinite(p->wind) || p->wind < 0 || !isfinite(p->height) || p->height < 0 ||
            !isfinite(p->radius) || p->radius < 0 || !isfinite(p->density) ||
            (p->reactive != 0 && p->reactive != 1) || (p->project != 0 && p->project != 1) ||
            !isfinite(p->scale[0]) || !isfinite(p->scale[1]) || p->scale[0] <= 0 || p->scale[1] < p->scale[0] ||
            !isfinite(p->yaw[0]) || !isfinite(p->yaw[1]) || p->yaw[1] < p->yaw[0]) {
            return NuCorePCFail(error, "patch %u has an invalid ID, model or parameter", i + 1);
        }
        for (uint32_t j = 0; j < i; j++) {
            if (!SDL_strcmp(p->id, grass.patches[j].id)) {
                return NuCorePCFail(error, "duplicate grass patch %s", p->id);
            }
        }
        if (p->density >= 0 && !grass.retail && p->count == -1) {
            double count = 3.141592653589793 * p->radius * p->radius * p->density;
            if (!(count < INT_MAX)) {
                return NuCorePCFail(error, "patch %s density exceeds the instance count range", p->id);
            }
            p->count = (int)count;
        } else if (p->density != -1 || p->count < 0) {
            return NuCorePCFail(error, "patch %s needs exactly one count or PC density", p->id);
        }
        p->instance = grass_instance(scene, p->model);
        if (!p->instance || p->instance->objid < 0 || p->instance->objid >= scene->numgobj) {
            return NuCorePCFail(error, "patch %s cannot bind model %s", p->id, p->model);
        }
        if (p->count > INT_MAX - total) {
            return NuCorePCFail(error, "grass instance count exceeds the supported range");
        }
        total += p->count;
        largest = SDL_max(largest, p->count);
        groups += p->count > 0;
    }
    grass.points = largest ? SDL_calloc((size_t)largest, sizeof(*grass.points)) : NULL;
    grass.angles = largest && !grass.retail ? SDL_calloc((size_t)largest, sizeof(*grass.angles)) : NULL;
    if ((largest && !grass.points) || (largest && !grass.retail && !grass.angles) ||
        !nw_wind_capacity(groups, total)) {
        return NuCorePCFail(error, "could not allocate grass instances");
    }
    return true;
}

static float grass_random(uint32_t *state)
{
    *state += UINT32_C(0x9e3779b9);
    uint32_t v = *state;
    v = (v ^ (v >> 16)) * UINT32_C(0x85ebca6b);
    v = (v ^ (v >> 13)) * UINT32_C(0xc2b2ae35);
    return (float)((v ^ (v >> 16)) >> 8) * 0x1p-24f;
}

void *nw_grass_allocate(unsigned int count, unsigned int size)
{
    return SDL_calloc(count, size);
}

void nw_grass_free(void *memory)
{
    SDL_free(memory);
}

void nw_grass_yaw(struct numtx_s *m, float yaw)
{
    m->_00 = m->_22 = SDL_cosf(yaw);
    m->_20 = SDL_sinf(yaw);
    m->_02 = -m->_20;
}

float nw_grass_wind_step(float *time)
{
    float tick = (float)nw_game_tick_seconds();
    *time += tick;
    return 1.0f - SDL_expf(-11.0f * tick);
}

float nw_grass_radius(float squared)
{
    return SDL_sqrtf(squared);
}

void nw_grass_wind_bend(struct numtx_s *m, const struct nuvec_s *player, float wind, float height,
                        int reactive, float time, float response)
{
    float phase = time * 2.0f + (m->_30 + m->_32) * 0.8f;
    float x = wind * SDL_sinf(phase);
    float z = wind * SDL_cosf(phase * 0.8f);
    if (reactive && player && player->y >= m->_31 - 1.0f && player->y <= m->_31 + height * m->_33) {
        float dx = m->_30 - player->x, dz = m->_32 - player->z;
        float distance = SDL_sqrtf(dx * dx + dz * dz);
        if (distance < 0.45f) {
            float push = (0.45f - distance) * 2.0f;
            x += distance > 0 ? dx * (push / distance) : push;
            z += distance > 0 ? dz * (push / distance) : 0;
        }
    }
    m->_10 += (x - m->_10) * response;
    m->_12 += (z - m->_12) * response;
    float bend = SDL_sqrtf(m->_10 * m->_10 + m->_12 * m->_12);
    m->_11 = m->_33 * SDL_max(0.2f, 1.0f - bend * 0.35f);
}

static void grass_points(const GrassPatch *patch)
{
    uint32_t state = (uint32_t)patch->seed;
    for (int i = 0; i < patch->count; i++) {
        struct nuvec4_s *p = &grass.points[i];
        float angle = grass_random(&state) * (2 * SDL_PI_F);
        float radius = SDL_sqrtf(grass_random(&state)) * patch->radius;
        p->x = patch->centre.x + SDL_cosf(angle) * radius;
        p->y = patch->centre.y;
        p->z = patch->centre.z + SDL_sinf(angle) * radius;
        p->w = patch->scale[0] + grass_random(&state) * (patch->scale[1] - patch->scale[0]);
        grass.angles[i] = (patch->yaw[0] + grass_random(&state) * (patch->yaw[1] - patch->yaw[0])) *
                          (SDL_PI_F / 180);
        if (patch->project) {
            struct nuvec_s pos = { p->x, p->y, p->z };
            float ground = NewShadow(&pos, 0);
            if (isfinite(ground) && ground < 2000000.0f) {
                p->y = ground;
            }
        }
    }
}

bool nw_grass_rebuild(void)
{
    if (!grass.arena) {
        return false;
    }
    NuWindInit();
    for (uint32_t i = 0; i < grass.count; i++) {
        const GrassPatch *p = &grass.patches[i];
        if (p->count == 0) {
            continue;
        }
        if (grass.retail) {
            nw_grass_retail_points(grass.points, p->count, &p->centre, p->radius);
        } else {
            grass_points(p);
        }
        nw_wind_grass_group(p->instance, grass.points, p->count, p->wind, p->height, p->reactive, grass.angles);
    }
    return true;
}

bool nw_grass_load(const char *gra, struct nugscn_s *scene)
{
    nw_grass_reset();
    char file[NW_VFS_PATH_MAX];
    size_t stem = SDL_strlen(gra);
    const char *setting = SDL_getenv("NUWORLD_GRASSPC");
    if (!scene || stem < 4 || stem >= sizeof(file) || (setting && !SDL_strcmp(setting, "off"))) {
        return false;
    }
    SDL_memcpy(file, gra, stem - 4);
    SDL_memcpy(file + stem - 4, ".grt", 5);
    size_t size;
    char *bytes = nw_animpc_read(file, &size);
    if (!bytes) {
        return false;
    }
    NUCOREPCERROR_s error = {0};
    grass.arena = NuCorePCArenaCreate();
    NUCOREPCTXT_s txt = { .text = bytes, .size = size, .where = file, .arena = grass.arena, .error = &error };
    bool ok = grass.arena && NuCorePCTxtRead(&txt, &file_vocabulary, NULL) && grass_validate(scene, &error);
    SDL_free(bytes);
    if (!ok) {
        nw_log_warn(NW_LOG_LOAD, "grasspc: %s: %s", file, error.text[0] ? error.text : "out of memory");
        nw_grass_reset();
        return false;
    }
    nw_grass_rebuild();
    nw_log_info(NW_LOG_LOAD, "grasspc: %s loaded %d/%u patches, %d instances (%s layout)", file,
                NuWindGCount, grass.count, NuWindMtxIndex, grass.retail ? "WoC" : "PC");
    return true;
}
