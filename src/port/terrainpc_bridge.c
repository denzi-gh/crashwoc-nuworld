/* The one bridge between NOME_PC.TER (src/port/terrainpc) and the game's terrain (docs/ter-pc-spec.md, paragraphs
   5 and 7): the file's pieces written as the records, groups and walls ReadTerrain makes of the disc's .TER, in the
   same order, so that terraininit and the collision code find what they found before. The editor's ter_convert.py
   (game_view) is the reference this file follows. */
#include "port/terrainpc_bridge.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdarg.h>

#include "nu3d/nugscn.h"
#include "nu3d/nuhgobj.h"
#include "game/creature.h"
#include "game/gametypes.h"
#include "numath/numtx.h"
#include "numath/nuvec.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/heap.h"
#include "port/terrain.h"
#include "port/terrainpc/nuterrpc.h"
#include "port/terrainpc_scan.h"
#include "vfs/vfs.h"

/* What the game's structures hold (road A): past these the file is refused, not cut. */
enum {
    ROAD_A_PLATFORMS = 128,       /* platdata[128] */
    ROAD_A_GROUP_RECORDS = 0x7FFF, /* TerrainGroupType.count, an s16 */
    ROAD_A_WALL_POINTS = 0xFFFF,  /* WallSplineType.count, a u16 */
};

#define GROUP_END_BYTES 4u /* the start of -1 that closes a piece's groups */
#define SHAPE_MODEL_BYTES (sizeof(TerrainGroupType) + sizeof(tertype) + GROUP_END_BYTES)
#define CRUSH_BIT 0x80u    /* info[2] of a crushing record, after terraininit */
#define CRUSH_FILE 0xFFu   /* info[0] of a crushing record in the .TER: its surface is in info[1] */
#define SURFACES_KEY "TERRAIN/SURFACES.TXT"
#define SURFACES_ASSET "surfaces.txt"

struct nw_embed_file {
    const char *name;
    const unsigned char *data;
    size_t size;
};
extern const struct nw_embed_file nw_terrain_assets[];
extern const size_t nw_terrain_assets_count;

extern void *crashdata;

NwTerrainExtension *nw_terrain_extensions;

typedef struct NwFiniteWall {
    const WallSplineType *wall;
    float bottom, top;
} NwFiniteWall;

typedef struct NwSkinBone {
    struct nuinstance_s *instance;
    struct numtx_s inverse_bind, previous, matrix;
    bool changed, valid;
} NwSkinBone;

typedef struct NwSkinPiece {
    uint32_t piece;
    int situation;
    int (*bones)[NUTERRPC_SKIN_INFLUENCES];
    struct nuvec_s *bind_points;
    float (*points)[3];
    int actor, character;
    const struct NUHGOBJ_s *rig;
    struct numtx_s *palette;
    bool palette_valid[256];
    bool rig_valid;
} NwSkinPiece;

typedef struct NwTerPCLevel {
    NwTerrainExtension extension;
    bool has_edges;
    const char *shape_models;
    NUTERRPCSHAPE_s *shapes;
    uint32_t shape_count;
    NUTERRPC_s *skin_source;
    NwSkinPiece *skin_pieces;
    NwSkinBone *skin_bones;
    uint32_t skin_count;
    int skin_bone_count, skin_cell;
    const char *models, *models_end;
    uint32_t finite_walls;
    NwFiniteWall walls[];
} NwTerPCLevel;

int nw_terpc_has_edges(const TerrainSetType *terrain)
{
    const NwTerPCLevel *level = (const NwTerPCLevel *)TerrainExtension(terrain);
    return level && level->has_edges;
}

NwTerrainExtension *nw_terrain_extension_find(const TerrainSetType *terrain)
{
    for (NwTerrainExtension *ext = nw_terrain_extensions; ext; ext = ext->next) {
        if (ext->owner == terrain) {
            return ext;
        }
    }
    return NULL;
}

static NUTERRPCPOSE_s shape_pose(const float matrix[16])
{
    return (NUTERRPCPOSE_s){
        .axis = { { matrix[0], matrix[1], matrix[2] }, { matrix[4], matrix[5], matrix[6] },
                  { matrix[8], matrix[9], matrix[10] } },
        .origin = { matrix[12], matrix[13], matrix[14] },
    };
}

static const NUTERRPCSHAPE_s *shape_model(TerrainSetType *terrain, int situation)
{
    const NwTerPCLevel *level = (const NwTerPCLevel *)TerrainExtension(terrain);
    if (!level || !level->shape_count || situation < 0 || situation >= TerrainPieceCapacity(terrain)) {
        return NULL;
    }
    const TerrainSituType *sit = &terrain->terr[situation];
    uintptr_t model = (uintptr_t)sit->model, first = (uintptr_t)level->shape_models;
    if (model < first || model - first >= level->shape_count * SHAPE_MODEL_BYTES ||
        (model - first) % SHAPE_MODEL_BYTES != 0) {
        return NULL;
    }
    return &level->shapes[(model - first) / SHAPE_MODEL_BYTES];
}

static const NUTERRPCSHAPE_s *shape_at(TerrainSetType *terrain, int situation, float inv_y,
                                      NUTERRPCPOSE_s *pose)
{
    const NUTERRPCSHAPE_s *shape = shape_model(terrain, situation);
    if (!shape) {
        return NULL;
    }
    const TerrainSituType *sit = &terrain->terr[situation];
    *pose = shape_pose(shape->matrix);
    if (sit->type == 1) {
        const TerrainPlatformType *platform = &TerrainPlatforms(terrain)[sit->info];
        if (platform->curmtx && platform->status.bit.rotate) {
            struct numtx_s local, world;
            float m[16];
            SDL_memcpy(&local, shape->matrix, sizeof(local));
            NuMtxMul(&world, &local, platform->curmtx);
            SDL_memcpy(m, &world, sizeof(m));
            *pose = shape_pose(m);
        } else {
            pose->origin[0] += sit->Location.x;
            pose->origin[1] += sit->Location.y;
            pose->origin[2] += sit->Location.z;
        }
    }
    for (int i = 0; i < 3; i++) {
        pose->axis[i][1] *= inv_y;
    }
    pose->origin[1] *= inv_y;
    return shape;
}

static int save_contact(const NUTERRPCCONTACT_s *contact, float *time, struct nuvec_s *normal)
{
    *time = contact->time;
    *normal = (struct nuvec_s){ contact->normal[0], contact->normal[1], contact->normal[2] };
    return contact->overlap ? 0x11 : 1;
}

int nw_terpc_wall_hit(const struct nuvec_s *wall, const struct nuvec_s *pos, const struct nuvec_s *vel,
                      float inv_y, float radius, float *time, struct nuvec_s *normal)
{
    const float a[] = { wall[0].x, wall[0].y * inv_y, wall[0].z };
    const float b[] = { wall[1].x, wall[1].y * inv_y, wall[1].z };
    const float start[] = { pos->x, pos->y, pos->z }, move[] = { vel->x, vel->y, vel->z };
    NUTERRPCCONTACT_s contact;
    return NuTerrPCWallSweep(a, b, start, move, radius, *time, &contact) ? save_contact(&contact, time, normal) : 0;
}

int nw_terpc_shape_hit(TerrainSetType *terrain, int situation, const struct nuvec_s *pos, const struct nuvec_s *vel,
                       float inv_y, float radius, float *time, struct nuvec_s *normal)
{
    NUTERRPCPOSE_s pose;
    const NUTERRPCSHAPE_s *shape = shape_at(terrain, situation, inv_y, &pose);
    if (!shape) {
        return -1;
    }
    if (terrain->terr[situation].type == -1) {
        return 0;
    }
    const float start[] = { pos->x, pos->y, pos->z }, move[] = { vel->x, vel->y, vel->z };
    NUTERRPCCONTACT_s contact;
    return NuTerrPCShapeSweep(shape, &pose, start, move, radius, *time, &contact) ? save_contact(&contact, time, normal) : 0;
}

int nw_terpc_shape_column(TerrainSetType *terrain, int situation, const struct nuvec_s *pos, float height[2],
                          struct nuvec_s normal[2])
{
    NUTERRPCPOSE_s pose;
    const NUTERRPCSHAPE_s *shape = shape_at(terrain, situation, 1, &pose);
    if (!shape) {
        return -1;
    }
    if (terrain->terr[situation].type == -1) {
        return 0;
    }
    float extent[3];
    NuTerrPCShapeExtent(shape, &pose, extent);
    const float span = extent[1] + fmaxf(0.001f, fabsf(pose.origin[1]) * 2e-7f);
    int hits = 0;
    for (int i = 0; i < 2; i++) {
        const float side = i == 0 ? 1 : -1;
        const float start[] = { pos->x, pose.origin[1] + span * side, pos->z };
        const float move[] = { 0, -2 * span * side, 0 };
        NUTERRPCCONTACT_s contact;
        if (NuTerrPCShapeSweep(shape, &pose, start, move, 0, 2, &contact) && side * contact.normal[1] > 0) {
            hits |= 1 << i;
            height[i] = start[1] + move[1] * contact.time;
            normal[i] = (struct nuvec_s){ contact.normal[0], contact.normal[1], contact.normal[2] };
        }
    }
    return hits;
}

int nw_terpc_is_shape(TerrainSetType *terrain, int situation)
{
    return shape_model(terrain, situation) != NULL;
}

int nw_terpc_shape_bounds(TerrainSetType *terrain, int situation, float min[3], float max[3])
{
    NUTERRPCPOSE_s pose;
    const NUTERRPCSHAPE_s *shape = shape_at(terrain, situation, 1, &pose);
    if (!shape) {
        return 0;
    }
    float extent[3];
    NuTerrPCShapeExtent(shape, &pose, extent);
    for (int i = 0; i < 3; i++) {
        min[i] = pose.origin[i] - extent[i];
        max[i] = pose.origin[i] + extent[i];
    }
    return 1;
}

static int wall_address_order(const void *p, const void *q)
{
    uintptr_t a = (uintptr_t)((const NwFiniteWall *)p)->wall;
    uintptr_t b = (uintptr_t)((const NwFiniteWall *)q)->wall;
    return (a > b) - (a < b);
}

void nw_terpc_wall_heights(const TerrainSetType *terrain, const struct nuvec_s *segment, float heights[2])
{
    const NwTerPCLevel *level = (const NwTerPCLevel *)TerrainExtension(terrain);
    heights[0] = heights[1] = NAN;
    uint32_t first_index = 0, end_index = level ? level->finite_walls : 0;
    const uintptr_t address = (uintptr_t)segment;
    while (first_index < end_index) {
        uint32_t k = first_index + (end_index - first_index) / 2;
        const NwFiniteWall *entry = &level->walls[k];
        uintptr_t first = (uintptr_t)entry->wall->spl;
        uintptr_t end = first + entry->wall->count * sizeof(*segment);
        if (address < first) {
            end_index = k;
        } else if (address >= end) {
            first_index = k + 1;
        } else {
            heights[0] = entry->bottom;
            heights[1] = entry->top;
            return;
        }
    }
}

static void release_terrain_extension(void *user)
{
    NwTerrainExtension **link = &nw_terrain_extensions;
    while (*link && *link != user) {
        link = &(*link)->next;
    }
    if (*link) {
        NwTerPCLevel *level = (NwTerPCLevel *)*link;
        NuTerrPCFree(level->skin_source);
        *link = (*link)->next;
    }
}

int nw_terpc_clone_reserve(TerrainSetType *terrain, int pieces, int platforms)
{
    int old_pieces = TerrainPieceCapacity(terrain);
    int old_platforms = TerrainPlatformCapacity(terrain);
    if (pieces <= old_pieces && platforms <= old_platforms) {
        return 1;
    }
    if (!nw_terpc_bvh_enabled() || pieces > NW_TER_BVH_SITUS || platforms > NW_TER_BVH_SITUS) {
        return 0;
    }

    NwHeapSide *side = nw_heap_side_for(terrain);
    if (!side) {
        return 0;
    }
    NwTerrainExtension *ext = TerrainExtension(terrain);
    if (!ext) {
        NwTerPCLevel *level = nw_heap_side_new(side, sizeof(*level), _Alignof(NwTerPCLevel));
        ext = &level->extension;
        ext->owner = terrain;
        ext->piece_capacity = old_pieces;
        ext->platform_capacity = old_platforms;
        ext->next = nw_terrain_extensions;
        nw_terrain_extensions = ext;
        nw_heap_side_cleanup(side, release_terrain_extension, ext);
    }
    if (pieces > old_pieces) {
        int capacity = SDL_max(pieces, SDL_min(old_pieces * 2, NW_TER_BVH_SITUS));
        TerrainSituType *grown = nw_heap_side_new(side, (capacity + NW_TER_PICKUPS) * sizeof(*grown),
                                                 _Alignof(TerrainSituType));
        memcpy(grown, terrain->terr, old_pieces * sizeof(*grown));
        memcpy(grown + capacity, terrain->terr + old_pieces, NW_TER_PICKUPS * sizeof(*grown));
        terrain->terr = grown;
        if (capacity > 4096) {
            s16 *list = nw_heap_side_new(side, capacity * sizeof(*list), _Alignof(s16));
            memcpy(list, TerrainPieceList(terrain), SDL_max(old_pieces, 4096) * sizeof(*list));
            ext->pieces = list;
        }
        ext->piece_capacity = capacity;
    }
    if (platforms > old_platforms) {
        int capacity = SDL_max(platforms, SDL_min(old_platforms * 2, NW_TER_BVH_SITUS));
        TerrainPlatformType *grown = nw_heap_side_new(side, capacity * sizeof(*grown), _Alignof(TerrainPlatformType));
        memcpy(grown, TerrainPlatforms(terrain), old_platforms * sizeof(*grown));
        ext->platforms = grown;
        ext->platform_capacity = capacity;
    }
    return 1;
}

static struct {
    struct nugscn_s *scene;
    short *endstore;
    NUTERRPCSURFACES_s *surfaces; /* read once */
    bool surfaces_tried;
    SDL_AtomicInt loaded_files;
} bridge;

unsigned nw_terpc_loaded_files(void)
{
    return (unsigned)SDL_GetAtomicInt(&bridge.loaded_files);
}

/* --- Mode, level, surface names ----------------------------------------------------------------------------------- */

NwTerPCMode nw_terpc_mode(void)
{
    const char *setting = SDL_getenv("NUWORLD_TERPC");
    if (!setting || !*setting || !SDL_strcmp(setting, "on")) {
        return NW_TERPC_ON;
    }
    if (!SDL_strcmp(setting, "check")) {
        return NW_TERPC_CHECK;
    }
    return NW_TERPC_OFF;
}

void nw_terpc_level(struct nugscn_s *scene, short *endstore)
{
    bridge.scene = scene;
    bridge.endstore = endstore;
}

/* TERRAIN/SURFACES.TXT of the data folder, or the one built into the game. */
static const NUTERRPCSURFACES_s *surface_table(void)
{
    if (bridge.surfaces_tried) {
        return bridge.surfaces;
    }
    bridge.surfaces_tried = true;
    size_t size = 0;
    char *text = nw_animpc_read(SURFACES_KEY, &size);
    NUCOREPCERROR_s error = { { 0 } };
    NUTERRPCSURFACES_s *defaults = NULL;
    for (size_t i = 0; i < nw_terrain_assets_count; i++) {
        if (!SDL_strcmp(nw_terrain_assets[i].name, SURFACES_ASSET)) {
            defaults = NuTerrPCSurfacesLoad((const char *)nw_terrain_assets[i].data, nw_terrain_assets[i].size,
                                            "assets/terrain/surfaces.txt", &error);
            break;
        }
    }
    bridge.surfaces = defaults;
    if (text && defaults) {
        NUTERRPCSURFACES_s *custom = NuTerrPCSurfacesOverlay(text, size, SURFACES_KEY, defaults, &error);
        if (custom) {
            bridge.surfaces = custom;
            nw_log_info(NW_LOG_LOAD, "terpc: terrain materials loaded from %s", SURFACES_KEY);
        } else {
            nw_log_warn(NW_LOG_LOAD, "terpc: %s; using built-in terrain materials", error.text);
        }
    } else if (!defaults) {
        nw_log_warn(NW_LOG_LOAD, "terpc: %s", error.text[0] ? error.text : "no built-in surfaces.txt");
    }
    SDL_free(text);
    return bridge.surfaces;
}

void nw_terpc_surfaces_init(void)
{
    extern struct tersurface_s TerSurface[], TerLayer[];
    const NUTERRPCSURFACES_s *table = surface_table();
    if (!table) {
        return;
    }
    for (int layer = 0; layer < 2; layer++) {
        struct tersurface_s *rows = layer ? TerLayer : TerSurface;
        int max = layer ? NUTERRPC_LAYER_MAX : NUTERRPC_SURFACE_MAX;
        for (int n = 0; n <= max; n++) {
            const NUTERRPCMATERIAL_s *m = &table->material[layer][n];
            rows[n].friction = m->friction;
            rows[n].flags = m->flags & 0x7Fu;
        }
    }
}

static const NUTERRPCMATERIAL_s *material_at(int layer, int index)
{
    const NUTERRPCSURFACES_s *table = surface_table();
    if (table && layer && index >= NUTERRPC_LAYER_BIT_BASE &&
        index < NUTERRPC_LAYER_BIT_BASE + NUTERRPC_LAYER_BITS) {
        const NUTERRPCLAYERBIT_s *bit = &table->layer_bits[index - NUTERRPC_LAYER_BIT_BASE];
        index = bit->name ? bit->profile : -1;
    }
    const int max = layer ? NUTERRPC_LAYER_MAX : NUTERRPC_SURFACE_MAX;
    return table && index >= 0 && index <= max ? &table->material[layer != 0][index] : NULL;
}

int nw_terpc_material_flags(int layer, int index)
{
    const NUTERRPCMATERIAL_s *m = material_at(layer, index);
    return m ? m->flags : layer && index >= NUTERRPC_LAYER_BIT_BASE ? 0x40 : 0;
}

u64 nw_terpc_layer_mask(const char *name)
{
    const NUTERRPCSURFACES_s *table = surface_table();
    return table ? NuTerrPCLayerMask(table, name) : 0;
}

u64 nw_terpc_query_mask(unsigned query, u64 fallback)
{
    const NUTERRPCSURFACES_s *table = surface_table();
    return table && query < NUTERRPC_QUERY_COUNT && (table->query_present & (1u << query))
         ? table->queries[query] : fallback;
}

int nw_terpc_footstep(int surface, int layer, int right)
{
    const NUTERRPCMATERIAL_s *m = material_at(1, layer);
    if (m && m->step[right != 0] != -2) {
        return m->step[right != 0];
    }
    m = material_at(0, surface >= 0 && surface <= NUTERRPC_SURFACE_MAX ? surface : 0);
    return m ? m->step[right != 0] : 0x8D + (right != 0);
}

int nw_terpc_material_sound(int layer, int index, int event)
{
    const NUTERRPCMATERIAL_s *m = material_at(layer, index);
    if (event == NW_TERPC_SOUND_BOUNCE) {
        return m ? m->bounce : 2;
    }
    if (!m && !layer) {
        m = material_at(0, 0);
    }
    return m ? (event == NW_TERPC_SOUND_ENTER ? m->enter : m->exit) : -1;
}

int nw_terpc_material_dust(int layer, int index, int idle, int level, int *period, float *height)
{
    const NUTERRPCMATERIAL_s *m = material_at(layer, index);
    if (!m || m->dust < 0 || (m->moving && idle) || (m->excluded_level >= 0 && m->excluded_level == level)) {
        *period = 1;
        return -1;
    }
    *period = m->period;
    *height += m->dust_height;
    return m->dust;
}

/* --- Reading NOME_PC.TER ------------------------------------------------------------------------------------------ */

/* A file read and everything the game needs from it worked out: the game's surface and layer numbers, each piece's
   instance. Kept only while the pieces are written. */
typedef struct Loaded {
    NUTERRPC_s *terr;
    int32_t *surfaces; /* the game's number of each surface row */
    int32_t *layers;   /* of each layer row + 1; [0] = 0 */
    int32_t *instances; /* of each piece and then each shape: its special's instance */
    size_t shape_offset;
    size_t store_bytes;
    uint32_t platform_count;
    uint32_t skin_count;
    char file[NW_VFS_PATH_MAX];
} Loaded;

static void loaded_free(Loaded *ld)
{
    NuTerrPCFree(ld->terr);
    SDL_free(ld->surfaces);
    SDL_free(ld->layers);
    SDL_free(ld->instances);
    SDL_zerop(ld);
}

static bool fail(NUCOREPCERROR_s *error, const char *file, const char *format, ...)
{
    char text[NUCOREPC_ERROR_SIZE];
    va_list args;
    va_start(args, format);
    SDL_vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return NuCorePCFail(error, "%s: %s", file, text);
}

static bool name_numbers(Loaded *ld, NUCOREPCERROR_s *error)
{
    const NUTERRPCSURFACES_s *table = surface_table();
    const NUTERRPC_s *terr = ld->terr;
    ld->surfaces = SDL_calloc(terr->surface_count + 1, sizeof(*ld->surfaces));
    ld->layers = SDL_calloc(terr->layer_count + 1, sizeof(*ld->layers));
    if (!table || !ld->surfaces || !ld->layers) {
        return fail(error, ld->file, table ? "out of memory" : "no surface names (surfaces.txt)");
    }
    for (uint32_t k = 0; k < terr->surface_count; k++) {
        if ((ld->surfaces[k] = NuTerrPCSurfaceNumber(table, terr->surfaces[k])) < 0) {
            return fail(error, ld->file, "surface '%s' is not in surfaces.txt", terr->surfaces[k]);
        }
    }
    for (uint32_t k = 0; k < terr->layer_count; k++) {
        if ((ld->layers[k + 1] = NuTerrPCLayerNumber(table, terr->layers[k])) < 0) {
            return fail(error, ld->file, "layer '%s' is not in surfaces.txt", terr->layers[k]);
        }
    }
    return true;
}

/* The instance of the scene's one special called name, case aside as NuSpecialFind compares them. */
static bool special_instance(const char *name, int32_t *instance)
{
    const struct nugscn_s *scene = bridge.scene;
    int found = 0;
    for (int k = 0; scene && k < scene->numspecial; k++) {
        const struct nuspecial_s *sp = &scene->specials[k];
        if (sp->name && !SDL_strcasecmp(sp->name, name) && sp->instance) {
            *instance = (int32_t)(sp->instance - scene->instances);
            found++;
        }
    }
    return found == 1;
}

static bool skin_matrix(const struct numtx_s *m)
{
    float a[16];
    SDL_memcpy(a, m, sizeof(a));
    for (int i = 0; i < 16; i++) {
        if (!isfinite(a[i]) || fabsf(a[i]) >= 2e8f) {
            return false;
        }
    }
    double det = a[0] * ((double)a[5] * a[10] - (double)a[6] * a[9]) -
                 a[1] * ((double)a[4] * a[10] - (double)a[6] * a[8]) +
                 a[2] * ((double)a[4] * a[9] - (double)a[5] * a[8]);
    return fabs(det) > 1e-8;
}

static bool skin_instance(const char *name, int32_t *instance)
{
    return special_instance(name, instance) && *instance >= 0 && *instance < bridge.scene->numinstance &&
           *instance <= INT16_MAX && skin_matrix(&bridge.scene->instances[*instance].mtx);
}

static int skin_actor(const char *name, int *character)
{
    if (strncmp(name, "npc:", 4)) {
        return 0;
    }
    char *end;
    long slot = SDL_strtol(name + 4, &end, 10);
    if (slot < 1 || slot > 8 || *end != ':') {
        return -1;
    }
    const char *start = end + 1;
    long model = SDL_strtol(start, &end, 10);
    if (end == start || *end || model < 0 || model > 255) {
        return -1;
    }
    *character = (int)model;
    return (int)slot;
}

static bool piece_instances(Loaded *ld, NUCOREPCERROR_s *error)
{
    const NUTERRPC_s *terr = ld->terr;
    ld->instances = SDL_calloc((size_t)terr->piece_count + terr->shape_count + 1, sizeof(*ld->instances));
    if (!ld->instances) {
        return fail(error, ld->file, "out of memory");
    }
    for (uint32_t k = 0; k < terr->piece_count; k++) {
        const NUTERRPCPIECE_s *p = &terr->pieces[k];
        if (p->kind == NUTERRPC_PLATFORM) {
            if (!special_instance(p->special, &ld->instances[k])) {
                return fail(error, ld->file, "platform %u: the scene has no special '%s' of its own", k, p->special);
            }
            if (ld->instances[k] < 0 || ld->instances[k] > INT16_MAX) {
                return fail(error, ld->file, "platform %u: instance is outside the runtime ID range", k);
            }
        }
        if (p->kind == NUTERRPC_SKINNED) {
            ld->skin_count++;
            int character;
            int actor = skin_actor(p->special, &character);
            if (actor < 0) {
                return fail(error, ld->file, "SKIN piece %u: expected npc:<slot 1..8>:<character ID>", k);
            }
            if (actor > 0) {
                continue;
            }
            if (!skin_instance(p->special, &ld->instances[k])) {
                return fail(error, ld->file, "SKIN piece %u: invalid or missing rig root '%s'", k, p->special);
            }
            const NUTERRPCMESH_s *mesh = &terr->meshes[p->mesh];
            for (uint32_t j = 0; j < mesh->vertices; j++) {
                const NUTERRPCSKINVERT_s *v = &terr->skin[mesh->first_vertex + j];
                for (int b = 0; b < NUTERRPC_SKIN_INFLUENCES; b++) {
                    int32_t bone;
                    if (v->bone[b] && !skin_instance(v->bone[b], &bone)) {
                        return fail(error, ld->file, "SKIN piece %u: invalid or missing bone '%s'", k, v->bone[b]);
                    }
                }
            }
        }
    }
    for (uint32_t k = 0; k < terr->shape_count; k++) {
        const NUTERRPCSHAPE_s *s = &terr->shapes[k];
        int32_t *instance = &ld->instances[terr->piece_count + k];
        if (s->special && (!special_instance(s->special, instance) || *instance < 0 || *instance > INT16_MAX)) {
            return fail(error, ld->file, "shape %u: the scene has no special '%s' of its own", k, s->special);
        }
    }
    return true;
}

/* The tops of the structures of today, and the superbuffer bytes the pieces take. */
static bool runtime_limits(Loaded *ld, s32 situ, NUCOREPCERROR_s *error)
{
    const NUTERRPC_s *terr = ld->terr;
    uint32_t platforms = 0;
    ld->store_bytes = 0;
    for (uint32_t k = 0; k < terr->piece_count; k++) {
        const NUTERRPCPIECE_s *p = &terr->pieces[k];
        const NUTERRPCMESH_s *m = &terr->meshes[p->mesh];
        platforms += p->kind == NUTERRPC_PLATFORM;
        for (uint32_t g = 0; g < m->group_count; g++) {
            if (m->group_sizes[g] > ROAD_A_GROUP_RECORDS) {
                return fail(error, ld->file, "mesh '%s': a group of %u records, the game holds %u", m->name,
                            m->group_sizes[g], ROAD_A_GROUP_RECORDS);
            }
        }
        ld->store_bytes += sizeof(TerrainGroupType) * m->group_count + sizeof(tertype) * m->record_count +
                           GROUP_END_BYTES;
    }
    ld->shape_offset = ld->store_bytes;
    ld->store_bytes += (size_t)terr->shape_count * SHAPE_MODEL_BYTES;
    for (uint32_t k = 0; k < terr->shape_count; k++) {
        const NUTERRPCSHAPE_s *s = &terr->shapes[k];
        platforms += s->special != NULL;
        if (s->size[0] >= 200000000.0f || s->size[1] >= 200000000.0f || s->size[2] >= 200000000.0f) {
            return fail(error, ld->file, "shape %u is outside the runtime terrain coordinate range", k);
        }
        NUTERRPCPOSE_s pose = shape_pose(s->matrix);
        float extent[3];
        NuTerrPCShapeExtent(s, &pose, extent);
        for (int i = 0; i < 3; i++) {
            if (fabsf(pose.origin[i]) + 3 * extent[i] >= 200000000.0f) {
                return fail(error, ld->file, "shape %u is outside the runtime terrain coordinate range", k);
            }
        }
    }
    bool bvh = nw_terpc_bvh_enabled();
    int piece_limit = bvh ? NW_TER_BVH_SITUS : NW_TER_SITUS;
    if (situ < 0 || situ > piece_limit || terr->piece_count + terr->shape_count > (uint32_t)(piece_limit - situ)) {
        return fail(error, ld->file, "%u pieces and shapes, the runtime holds %d", terr->piece_count + terr->shape_count,
                    piece_limit);
    }
    if (!bvh && platforms > ROAD_A_PLATFORMS) {
        return fail(error, ld->file, "%u platforms, the game holds %d", platforms, ROAD_A_PLATFORMS);
    }
    for (uint32_t k = 0; k < terr->wall_count; k++) {
        if (terr->walls[k].points > ROAD_A_WALL_POINTS) {
            return fail(error, ld->file, "wall %u: %u points, the game holds %u", k, terr->walls[k].points,
                        ROAD_A_WALL_POINTS);
        }
    }
    ld->platform_count = platforms;
    return true;
}

/* NOME_PC.TER of the level name: false without a word when there is none, false with error set when it is wrong. */
static bool load(const char *name, s32 situ, Loaded *ld, NUCOREPCERROR_s *error)
{
    SDL_zerop(ld);
    error->text[0] = '\0';
    if (SDL_snprintf(ld->file, sizeof(ld->file), "%s_pc.ter", name) >= (int)sizeof(ld->file)) {
        return false;
    }
    size_t size = 0;
    void *bytes = nw_animpc_read(ld->file, &size);
    if (!bytes) {
        return false;
    }
    ld->terr = NuTerrPCLoad(bytes, size, ld->file, error);
    SDL_free(bytes);
    if (!ld->terr || !name_numbers(ld, error) || !piece_instances(ld, error) || !runtime_limits(ld, situ, error)) {
        loaded_free(ld);
        return false;
    }
    return true;
}

/* --- Writing the game's structures -------------------------------------------------------------------------------- */

static void write_geometry(const NUTERRPCRECORD_s *rec, tertype *out)
{
    out->minx = rec->box[0], out->maxx = rec->box[1];
    out->miny = rec->box[2], out->maxy = rec->box[3];
    out->minz = rec->box[4], out->maxz = rec->box[5];
    for (int k = 0; k < 4; k++) {
        out->pnts[k] = (struct nuvec_s){ rec->pnts[k][0], rec->pnts[k][1], rec->pnts[k][2] };
    }
    for (int k = 0; k < 2; k++) {
        out->norm[k] = (struct nuvec_s){ rec->norm[k][0], rec->norm[k][1], rec->norm[k][2] };
    }
}

static void write_record(const Loaded *ld, const NUTERRPCRECORD_s *rec, tertype *out)
{
    write_geometry(rec, out);
    out->info[0] = (unsigned char)ld->surfaces[rec->surface];
    out->info[1] = (unsigned char)ld->layers[rec->layer];
    out->info[2] = rec->crush ? CRUSH_BIT : 0;
    out->info[3] = rec->has_edges ? NW_TERPC_EDGE_TAG | rec->internal_edges : 0;
}

/* A group's bounds: the smallest minx, largest maxx, smallest minz, largest maxz of its records. */
static void group_bounds(const tertype *records, uint32_t count, float bounds[4])
{
    bounds[0] = records[0].minx, bounds[1] = records[0].maxx;
    bounds[2] = records[0].minz, bounds[3] = records[0].maxz;
    for (uint32_t k = 1; k < count; k++) {
        bounds[0] = NuTerrPCLess(records[k].minx, bounds[0]) ? records[k].minx : bounds[0];
        bounds[1] = NuTerrPCLess(bounds[1], records[k].maxx) ? records[k].maxx : bounds[1];
        bounds[2] = NuTerrPCLess(records[k].minz, bounds[2]) ? records[k].minz : bounds[2];
        bounds[3] = NuTerrPCLess(bounds[3], records[k].maxz) ? records[k].maxz : bounds[3];
    }
}

/* One piece's groups and records at at, closed by a start of -1; the byte after them. */
static char *write_piece(const Loaded *ld, const NUTERRPCPIECE_s *piece, char *at)
{
    const NUTERRPCMESH_s *m = &ld->terr->meshes[piece->mesh];
    uint32_t record = 0;
    for (uint32_t g = 0; g < m->group_count; g++) {
        TerrainGroupType *group = (TerrainGroupType *)at;
        tertype *records = (tertype *)(group + 1);
        for (uint32_t k = 0; k < m->group_sizes[g]; k++, record++) {
            NUTERRPCRECORD_s rec;
            NuTerrPCPieceRecord(ld->terr, piece, record, &rec);
            if (piece->kind == NUTERRPC_SKINNED) {
                rec.has_edges = false; /* a pose can change the fold at a seam */
            }
            write_record(ld, &rec, &records[k]);
        }
        group->start = 0;
        group->count = (s16)m->group_sizes[g];
        group_bounds(records, m->group_sizes[g], group->bounds);
        at = (char *)(records + m->group_sizes[g]);
    }
    SDL_memset(at, 0xFF, GROUP_END_BYTES);
    return at + GROUP_END_BYTES;
}

static void write_pieces(const Loaded *ld, s32 situ, char *base, TerrainSetType *terrset)
{
    char *at = base;
    for (uint32_t k = 0; k < ld->terr->piece_count; k++) {
        const NUTERRPCPIECE_s *p = &ld->terr->pieces[k];
        TerrainSituType *t = &terrset->terr[situ + (s32)k];
        bool moved = p->kind == NUTERRPC_STATIC && !NuTerrPCTranslationOnly(p->matrix);
        t->id = -1;
        t->type = p->kind;
        t->info = (s16)ld->instances[k];
        t->Location = moved ? (struct nuvec_s){ 0, 0, 0 } : (struct nuvec_s){ p->matrix[12], p->matrix[13],
                                                                             p->matrix[14] };
        t->model = (s16 *)at;
        t->flags = p->flags;
        at = write_piece(ld, p, at);
    }
}

static void skin_bind(const Loaded *ld, int first, NwTerPCLevel *level, NwHeapSide *side)
{
    level->skin_source = ld->terr;
    level->skin_cell = -1;
    level->skin_bone_count = bridge.scene ? bridge.scene->numinstance : 0;
    if (level->skin_bone_count) {
        level->skin_bones = nw_heap_side_new(side, level->skin_bone_count * sizeof(*level->skin_bones),
                                            _Alignof(NwSkinBone));
    }
    level->skin_pieces = nw_heap_side_new(side, ld->skin_count * sizeof(*level->skin_pieces), _Alignof(NwSkinPiece));
    for (uint32_t i = 0; i < ld->terr->piece_count; i++) {
        const NUTERRPCPIECE_s *p = &ld->terr->pieces[i];
        if (p->kind != NUTERRPC_SKINNED) {
            continue;
        }
        NwSkinPiece *work = &level->skin_pieces[level->skin_count++];
        const NUTERRPCMESH_s *mesh = &ld->terr->meshes[p->mesh];
        work->piece = i;
        work->situation = first + (int)i;
        const char *model = (const char *)level->extension.owner->terr[work->situation].model;
        if (!level->models) {
            level->models = model;
        }
        level->models_end = model + mesh->group_count * sizeof(TerrainGroupType) +
                            mesh->record_count * sizeof(tertype) + GROUP_END_BYTES;
        work->actor = skin_actor(p->special, &work->character);
        if (work->actor) {
            work->palette = nw_heap_side_new(side, 256 * sizeof(*work->palette), _Alignof(struct numtx_s));
        }
        work->bones = nw_heap_side_new(side, mesh->vertices * sizeof(*work->bones), _Alignof(int));
        work->bind_points = nw_heap_side_new(side, mesh->vertices * sizeof(*work->bind_points), _Alignof(struct nuvec_s));
        work->points = nw_heap_side_new(side, mesh->vertices * sizeof(*work->points), _Alignof(float));
        struct numtx_s local, bind_world;
        SDL_memcpy(&local, p->matrix, sizeof(local));
        bind_world = local;
        if (!work->actor) {
            NuMtxMul(&bind_world, &local, &bridge.scene->instances[ld->instances[i]].mtx);
        }
        for (uint32_t j = 0; j < mesh->vertices; j++) {
            uint32_t vertex = mesh->first_vertex + j;
            const float *point = ld->terr->vertices[vertex];
            struct nuvec_s input = { point[0], point[1], point[2] };
            NuVecMtxTransform(&work->bind_points[j], &input, &bind_world);
            for (int b = 0; b < NUTERRPC_SKIN_INFLUENCES; b++) {
                const char *name = ld->terr->skin[vertex].bone[b];
                int32_t index = -1;
                if (!work->actor && name && special_instance(name, &index)) {
                    NwSkinBone *bone = &level->skin_bones[index];
                    if (!bone->instance) {
                        bone->instance = &bridge.scene->instances[index];
                        NuMtxInv(&bone->inverse_bind, &bone->instance->mtx);
                    }
                }
                work->bones[j][b] = index;
            }
        }
    }
}

static int named_joint(const struct NUHGOBJ_s *rig, const char *name)
{
    int found = -1;
    for (int j = 0; j < rig->num_joints; j++) {
        if (rig->joints[j].name && strcmp(rig->joints[j].name, name) == 0) {
            if (found >= 0) {
                return -1;
            }
            found = j;
        }
    }
    return found;
}

void NuHGobjEval(struct NUHGOBJ_s *, int, struct NUJOINTANIM_s *, struct numtx_s *);
void NuHGobjEvalAnim(struct NUHGOBJ_s *, struct nuanimdata_s *, float, int, struct NUJOINTANIM_s *, struct numtx_s *);
void NuHGobjEvalAnimBlend(struct NUHGOBJ_s *, struct nuanimdata_s *, float, struct nuanimdata_s *, float, float, int,
                         struct NUJOINTANIM_s *, struct numtx_s *);

static bool skin_actor_palette(const NwTerPCLevel *level, NwSkinPiece *work, const NUTERRPCMESH_s *mesh)
{
    struct creature_s *c = &Character[work->actor];
    struct CharacterModel *model = c->obj.model;
    if (!c->used || !c->on || c->obj.dead || c->obj.vehicle != -1 || !model || model->character != work->character ||
        !model->obj || !model->obj->num_joints || !model->obj->INV_WT || !model->obj->joints || !model->obj->T ||
        !isfinite(c->obj.SCALE) || fabsf(c->obj.SCALE) >= 2e8f) {
        work->rig = NULL;
        return false;
    }
    struct NUHGOBJ_s *rig = model->obj;
    if (rig != work->rig) {
        work->rig = rig;
        work->rig_valid = true;
        for (uint32_t j = 0; j < mesh->vertices; j++) {
            const NUTERRPCSKINVERT_s *v = &level->skin_source->skin[mesh->first_vertex + j];
            for (int b = 0; b < NUTERRPC_SKIN_INFLUENCES; b++) {
                int joint = v->bone[b] ? named_joint(rig, v->bone[b]) : -1;
                if (v->bone[b] && joint < 0) {
                    nw_log_warn(NW_LOG_LOAD, "terpc: SKIN npc:%d:%d has no unique joint '%s'",
                                work->actor, work->character, v->bone[b]);
                    work->rig_valid = false;
                    return false;
                }
                work->bones[j][b] = joint;
            }
        }
    }
    if (!work->rig_valid) {
        return false;
    }
    AnimPacket *a = &c->obj.anim;
    const u16 src = (u16)a->blend_src_action, dst = (u16)a->blend_dst_action, action = (u16)a->action;
    struct numtx_s pose[256], world;
    if (a->blend && a->blend_frames > 0 && src < 118 && dst < 118 && model->anmdata[src] && model->anmdata[dst]) {
        NuHGobjEvalAnimBlend(rig, model->anmdata[src], a->blend_src_time, model->anmdata[dst], a->blend_dst_time,
                             (float)a->blend_frame / a->blend_frames, 0, NULL, pose);
    } else if (!a->blend && action < 118 && model->anmdata[action]) {
        NuHGobjEvalAnim(rig, model->anmdata[action], a->anim_time, 0, NULL, pose);
    } else {
        NuHGobjEval(rig, 0, NULL, pose);
    }
    struct nuvec_s scale = { c->obj.SCALE, c->obj.SCALE, c->obj.SCALE };
    if (c->obj.flags & 0x10000) {
        scale.y = -scale.y;
    }
    NuMtxSetScale(&world, &scale);
    NuMtxRotateY(&world, (u16)(c->obj.hdg + 0x8000));
    NuMtxRotateZ(&world, c->obj.zrot);
    NuMtxRotateX(&world, c->obj.xrot);
    NuMtxTranslate(&world, &c->obj.pos);
    for (int j = 0; j < rig->num_joints; j++) {
        struct numtx_s local;
        NuMtxMul(&local, &rig->INV_WT[j], &pose[j]);
        NuMtxMul(&work->palette[j], &local, &world);
        work->palette_valid[j] = skin_matrix(&work->palette[j]);
    }
    return true;
}

static bool skin_points(const NwTerPCLevel *level, NwSkinPiece *work, const NUTERRPCMESH_s *mesh)
{
    for (uint32_t j = 0; j < mesh->vertices; j++) {
        const float *weight = level->skin_source->skin[mesh->first_vertex + j].weight;
        double pos[3] = { 0 }, total = 0;
        for (int b = 0; b < NUTERRPC_SKIN_INFLUENCES; b++) {
            int index = work->bones[j][b];
            if (index < 0) {
                continue;
            }
            if (work->actor ? !work->palette_valid[index] : !level->skin_bones[index].valid) {
                return false;
            }
            struct numtx_s m = work->actor ? work->palette[index] : level->skin_bones[index].matrix;
            struct nuvec_s v;
            NuVecMtxTransform(&v, &work->bind_points[j], &m);
            pos[0] += (double)v.x * weight[b];
            pos[1] += (double)v.y * weight[b];
            pos[2] += (double)v.z * weight[b];
            total += weight[b];
        }
        if (total <= 0) {
            return false;
        }
        for (int axis = 0; axis < 3; axis++) {
            double value = pos[axis] / total;
            if (!isfinite(value) || fabs(value) >= 2e8) {
                return false;
            }
            work->points[j][axis] = (float)value;
        }
    }
    return true;
}

static bool skin_face(const float a[3], const float b[3], const float c[3])
{
    double u[3], v[3];
    for (int i = 0; i < 3; i++) {
        u[i] = (double)b[i] - a[i];
        v[i] = (double)c[i] - a[i];
    }
    return u[1] * v[2] != u[2] * v[1] || u[2] * v[0] != u[0] * v[2] || u[0] * v[1] != u[1] * v[0];
}

static bool skin_record_faces(NUTERRPCRECORD_s *rec)
{
    const bool first = skin_face(rec->pnts[0], rec->pnts[1], rec->pnts[2]);
    const bool paired = rec->norm[1][1] != NUTERRPC_SINGLE_Y;
    const bool second = paired && skin_face(rec->pnts[3], rec->pnts[2], rec->pnts[1]);
    if (!first && second) {
        SDL_memcpy(rec->pnts[0], rec->pnts[3], sizeof(rec->pnts[0]));
        float point[3];
        SDL_memcpy(point, rec->pnts[1], sizeof(point));
        SDL_memcpy(rec->pnts[1], rec->pnts[2], sizeof(point));
        SDL_memcpy(rec->pnts[2], point, sizeof(point));
        SDL_memcpy(rec->norm[0], rec->norm[1], sizeof(rec->norm[0]));
    }
    if (!first || !second) {
        SDL_zeroa(rec->pnts[3]);
        SDL_zeroa(rec->norm[1]);
        rec->norm[1][1] = NUTERRPC_SINGLE_Y;
    }
    return first || second;
}

static void skin_records(const NwTerPCLevel *level, NwSkinPiece *work, NUTERRPCMESH_s mesh, TerrainSituType *sit)
{
    static const NUTERRPCPIECE_s identity = {
        .matrix = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }
    };
    NUTERRPC_s view = *level->skin_source;
    view.meshes = &mesh;
    view.vertices = work->points;
    view.normals = NULL;
    view.edge_masks = NULL;
    mesh.first_vertex = 0;
    struct nuvec_s lo = { 2e8f, 2e8f, 2e8f }, hi = { -2e8f, -2e8f, -2e8f };
    TerrainGroupType *group = (TerrainGroupType *)sit->model;
    unsigned record = 0;
    for (; group->start >= 0;) {
        tertype *records = (tertype *)(group + 1);
        for (int r = 0; r < group->count; r++, record++) {
            NUTERRPCRECORD_s rec;
            NuTerrPCPieceRecord(&view, &identity, record, &rec);
            records[r].info[3] = skin_record_faces(&rec) ? 0 : NW_TERPC_SKIN_EMPTY;
            write_geometry(&rec, &records[r]);
            lo.x = fminf(lo.x, rec.box[0]); hi.x = fmaxf(hi.x, rec.box[1]);
            lo.y = fminf(lo.y, rec.box[2]); hi.y = fmaxf(hi.y, rec.box[3]);
            lo.z = fminf(lo.z, rec.box[4]); hi.z = fmaxf(hi.z, rec.box[5]);
        }
        group_bounds(records, group->count, group->bounds);
        group = (TerrainGroupType *)(records + group->count);
    }
    sit->min = lo;
    sit->max = hi;
    sit->Location = (struct nuvec_s){ 0 };
    sit->type = 0;
}

static void skin_step(TerrainSetType *terrain, bool include_actors)
{
    NwTerPCLevel *level = (NwTerPCLevel *)TerrainExtension(terrain);
    if (!level || !level->skin_count || level->skin_cell < 0) {
        return;
    }
    bool changed = false;
    for (int i = 0; i < level->skin_bone_count; i++) {
        NwSkinBone *bone = &level->skin_bones[i];
        if (!bone->instance) {
            continue;
        }
        struct nuinstance_s *inst = bone->instance;
        struct numtx_s *m = inst->anim ? &inst->anim->mtx : &inst->mtx;
        bone->changed = memcmp(m, &bone->previous, sizeof(*m)) != 0;
        if (bone->changed) {
            bone->previous = *m;
            bone->valid = skin_matrix(m);
            if (bone->valid) {
                NuMtxMul(&bone->matrix, &bone->inverse_bind, m);
            }
            changed = true;
        }
    }
    bool actors = false;
    for (uint32_t i = 0; i < level->skin_count; i++) {
        actors |= include_actors && level->skin_pieces[i].actor != 0;
    }
    if (!changed && !actors) {
        return;
    }
    float bounds[] = { 2e8f, 2e8f, -2e8f, -2e8f };
    bool enabled = false;
    for (uint32_t i = 0; i < level->skin_count; i++) {
        NwSkinPiece *piece = &level->skin_pieces[i];
        const NUTERRPCMESH_s *mesh = &level->skin_source->meshes[level->skin_source->pieces[piece->piece].mesh];
        TerrainSituType *sit = &terrain->terr[piece->situation];
        if ((!piece->actor || (include_actors && skin_actor_palette(level, piece, mesh))) &&
            skin_points(level, piece, mesh)) {
            skin_records(level, piece, *mesh, sit);
            if (piece->actor) {
                sit->id = -32760 - piece->actor; /* the owner cannot sweep against its own skin */
            }
            bounds[0] = fminf(bounds[0], sit->min.x);
            bounds[1] = fminf(bounds[1], sit->min.z);
            bounds[2] = fmaxf(bounds[2], sit->max.x);
            bounds[3] = fmaxf(bounds[3], sit->max.z);
            enabled = true;
        } else {
            sit->type = -1;
        }
    }
    TerrainGroupType *cell = &terrain->terrgroup[level->skin_cell];
    if (enabled) {
        SDL_memcpy(cell->bounds, bounds, sizeof(bounds));
    } else {
        SDL_zeroa(cell->bounds);
    }
    nw_terpc_scan_skin_dirty(terrain, cell, level->models, level->models_end);
}

void nw_terpc_skin_step(TerrainSetType *terrain)
{
    skin_step(terrain, true);
}

int nw_terpc_skin_situation(const TerrainSetType *terrain, int situation)
{
    const NwTerPCLevel *level = (const NwTerPCLevel *)TerrainExtension(terrain);
    for (uint32_t i = 0; level && i < level->skin_count; i++) {
        if (level->skin_pieces[i].situation == situation) {
            return 1;
        }
    }
    return 0;
}

void nw_terpc_skin_grid(TerrainSetType *terrain, s32 *write)
{
    NwTerPCLevel *level = (NwTerPCLevel *)TerrainExtension(terrain);
    if (!level || !level->skin_count) {
        return;
    }
    level->skin_cell = terrain->terrgroupcnt++;
    TerrainGroupType *cell = &terrain->terrgroup[level->skin_cell];
    cell->start = (s16)*write;
    cell->count = (s16)level->skin_count;
    s16 *indices = TerrainPieceList(terrain);
    for (uint32_t i = 0; i < level->skin_count; i++) {
        int index = level->skin_pieces[i].situation;
        indices[(*write)++] = (s16)index;
        terrain->terr[index].type = -1;
    }
    skin_step(terrain, false);
    for (uint32_t i = 0; i < level->skin_count; i++) {
        const TerrainSituType *sit = &terrain->terr[level->skin_pieces[i].situation];
        if (sit->type == 0 && sit->min.y < terrain->miny) {
            terrain->miny = (s32)sit->min.y;
        }
    }
}

static void write_shapes(const Loaded *ld, s32 situ, char *base, TerrainSetType *terrset, NwTerPCLevel *level)
{
    const NUTERRPC_s *terr = ld->terr;
    level->shape_models = base;
    for (uint32_t k = 0; k < terr->shape_count; k++) {
        const NUTERRPCSHAPE_s *shape = &terr->shapes[k];
        level->shapes[k] = *shape;
        level->shapes[k].special = NULL;
        TerrainSituType *sit = &terrset->terr[situ + (s32)(terr->piece_count + k)];
        sit->id = -1;
        sit->type = shape->special ? NUTERRPC_PLATFORM : NUTERRPC_STATIC;
        sit->info = (s16)ld->instances[terr->piece_count + k];
        sit->flags = shape->special ? NUTERRPC_PIECE_ROTATES : 0;
        sit->Location = (struct nuvec_s){ 0 };
        if (shape->special) {
            const struct nuinstance_s *instance = &bridge.scene->instances[sit->info];
            const struct numtx_s *m = instance->anim ? &instance->anim->mtx : &instance->mtx;
            sit->Location = (struct nuvec_s){ m->_30, m->_31, m->_32 };
        }
        sit->model = (s16 *)base;
        TerrainGroupType *group = (TerrainGroupType *)base;
        tertype *record = (tertype *)(group + 1);
        SDL_zerop(record);
        NUTERRPCPOSE_s pose = shape_pose(shape->matrix);
        float e[3];
        NuTerrPCShapeExtent(shape, &pose, e);
        for (int i = 0; i < 3; i++) {
            e[i] += 1e-5f;
        }
        const float *o = pose.origin;
        record->minx = o[0] - e[0];
        record->maxx = o[0] + e[0];
        record->miny = o[1] - e[1];
        record->maxy = o[1] + e[1];
        record->minz = o[2] - e[2];
        record->maxz = o[2] + e[2];
        /* Bound shapes use an enclosing tetrahedron for the scans that rotate
           the record's four points before culling. Fixed scans use the box. */
        const float kx = shape->special ? 3 * e[0] : e[0];
        const float ky = shape->special ? 3 * e[1] : e[1];
        const float kz = shape->special ? 3 * e[2] : e[2];
        record->pnts[0] = (struct nuvec_s){ o[0] + kx, o[1] + ky, o[2] + kz };
        record->pnts[1] = (struct nuvec_s){ o[0] + kx, o[1] - ky, o[2] - kz };
        record->pnts[2] = (struct nuvec_s){ o[0] - kx, o[1] + ky, o[2] - kz };
        record->pnts[3] = (struct nuvec_s){ o[0] - kx, o[1] - ky, o[2] + kz };
        record->norm[0].y = 1;
        record->norm[1].y = -1;
        record->info[0] = (u8)ld->surfaces[shape->surface];
        record->info[1] = (u8)ld->layers[shape->layer];
        record->info[3] = NW_TERPC_SHAPE_RECORD;
        group->start = 0;
        group->count = 1;
        group_bounds(record, 1, group->bounds);
        SDL_memset(record + 1, 0xFF, GROUP_END_BYTES);
        base += SHAPE_MODEL_BYTES;
    }
}

/* A wall with the link before it, as the .TER loader keeps them; alloc gives the memory. */
typedef void *(*WallAlloc)(void *user, size_t size);

static bool write_walls(const Loaded *ld, TerrainSetType *terrset, WallAlloc alloc, void *user, NwTerPCLevel *level)
{
    const NUTERRPC_s *terr = ld->terr;
    for (uint32_t k = 0; k < terr->wall_count; k++) {
        const NUTERRPCWALL_s *w = &terr->walls[k];
        size_t size = sizeof(void *) + offsetof(WallSplineType, spl) + w->points * sizeof(struct nuvec_s);
        char *link = alloc(user, size);
        if (!link) {
            return false;
        }
        SDL_memcpy(link, &terrset->wallinfo, sizeof(void *));
        WallSplineType *wall = (WallSplineType *)(link + sizeof(void *));
        wall->count = (u16)w->points;
        wall->val = 0;
        for (uint32_t p = 0; p < w->points; p++) {
            const float *xz = terr->wall_points[w->first_point + p];
            wall->spl[p] = (struct nuvec_s){ xz[0], 0.0f, xz[1] };
        }
        terrset->wallinfo = wall;
        wall->count--;
        if (level && (!isnan(w->bottom) || !isnan(w->top))) {
            level->walls[level->finite_walls++] = (NwFiniteWall){ wall, w->bottom, w->top };
        }
    }
    nw_ter_wall_boxes(terrset);
    if (level && level->finite_walls > 1) {
        SDL_qsort(level->walls, level->finite_walls, sizeof(*level->walls), wall_address_order);
    }
    return true;
}

static void *side_alloc(void *user, size_t size)
{
    return nw_heap_side_new(user, size, _Alignof(void *));
}

/* The bytes left in the superbuffer from p: its end as terraininit knows it, or as the load buffers do. */
static bool room_for(const void *p, size_t bytes)
{
    size_t room = SIZE_MAX, known;
    if (bridge.endstore && (const char *)bridge.endstore >= (const char *)p) {
        room = (size_t)((const char *)bridge.endstore - (const char *)p);
    }
    if (nw_load_buffer_room(p, &known) && known < room) {
        room = known;
    }
    return bytes <= room;
}

bool nw_terpc_read(const char *name, s32 situ, short **store, TerrainSetType *terrset, s32 *count)
{
    Loaded ld;
    NUCOREPCERROR_s error;
    if (!load(name, situ, &ld, &error)) {
        if (error.text[0]) {
            nw_log_warn(NW_LOG_LOAD, "terpc: %s; the disc's .ter applies", error.text);
        }
        return false;
    }
    if (!room_for(*store, ld.store_bytes)) {
        nw_log_warn(NW_LOG_LOAD, "terpc: %s needs %zu bytes of superbuffer it does not have; the disc's .ter "
                    "applies", ld.file, ld.store_bytes);
        loaded_free(&ld);
        return false;
    }
    char *base = (char *)*store;
    NwHeapSide *side = nw_heap_side();
    uint32_t pieces = (uint32_t)situ + ld.terr->piece_count + ld.terr->shape_count;
    uint32_t finite_walls = 0;
    for (uint32_t k = 0; k < ld.terr->wall_count; k++) {
        const NUTERRPCWALL_s *w = &ld.terr->walls[k];
        finite_walls += !isnan(w->bottom) || !isnan(w->top);
    }
    NwTerPCLevel *level = NULL;
    if (finite_walls || ld.terr->shape_count || ld.terr->edge_masks || ld.skin_count ||
        pieces > NW_TER_SITUS || ld.platform_count > ROAD_A_PLATFORMS) {
        level = nw_heap_side_new(side, sizeof(*level) + finite_walls * sizeof(*level->walls), _Alignof(NwTerPCLevel));
        NwTerrainExtension *ext = &level->extension;
        ext->owner = terrset;
        ext->piece_capacity = NW_TER_SITUS;
        ext->platform_capacity = ROAD_A_PLATFORMS;
        level->has_edges = ld.terr->edge_masks != NULL;
        level->shape_count = ld.terr->shape_count;
        if (level->shape_count) {
            level->shapes = nw_heap_side_new(side, level->shape_count * sizeof(*level->shapes),
                                             _Alignof(NUTERRPCSHAPE_s));
        }
        if (pieces > NW_TER_SITUS) {
            uint32_t capacity = SDL_min(pieces + 128, NW_TER_BVH_SITUS);
            TerrainSituType *grown = nw_heap_side_new(side, (capacity + NW_TER_PICKUPS) * sizeof(*grown),
                                                      _Alignof(TerrainSituType));
            SDL_memcpy(grown, terrset->terr, (size_t)situ * sizeof(*grown));
            terrset->terr = grown;
            ext->piece_capacity = (s32)capacity;
            if (capacity > SDL_arraysize(terrset->terrlist)) {
                ext->pieces = nw_heap_side_new(side, capacity * sizeof(*ext->pieces), _Alignof(s16));
            }
        }
        if (ld.platform_count > ROAD_A_PLATFORMS) {
            uint32_t capacity = SDL_min(ld.platform_count + 128, NW_TER_BVH_SITUS);
            ext->platforms = nw_heap_side_new(side, capacity * sizeof(*ext->platforms), _Alignof(TerrainPlatformType));
            ext->platform_capacity = (s32)capacity;
        }
        ext->next = nw_terrain_extensions;
        nw_terrain_extensions = ext;
        nw_heap_side_cleanup(side, release_terrain_extension, ext);
    }
    terrset->wallinfo = 0;
    crashdata = 0;
    write_pieces(&ld, situ, base, terrset);
    if (ld.skin_count) {
        skin_bind(&ld, situ, level, side);
    }
    if (ld.terr->shape_count) {
        write_shapes(&ld, situ, base + ld.shape_offset, terrset, level);
    }
    (void)write_walls(&ld, terrset, side_alloc, side, level); /* the side heap does not fail: it stops the game */
    *store = (short *)(base + ld.store_bytes);
    nw_heap_side_own(side, base, base + ld.store_bytes);
    *count = (s32)(ld.terr->piece_count + ld.terr->shape_count);
    SDL_AddAtomicInt(&bridge.loaded_files, 1);
    nw_log_info(NW_LOG_LOAD, "terpc: %s loaded (%u pieces, %u platforms, %u triangles, %u walls, %u shapes)", ld.file,
                ld.terr->piece_count, ld.platform_count, ld.terr->triangle_count, ld.terr->wall_count, ld.terr->shape_count);
    if (ld.skin_count) {
        nw_log_info(NW_LOG_LOAD, "terpc: %s uses %u skinned pieces", ld.file, ld.skin_count);
        ld.terr = NULL; /* retained with the terrain's side heap */
    }
    loaded_free(&ld);
    return true;
}

/* --- Comparing ---------------------------------------------------------------------------------------------------- */

/* A record as the game reads it after terraininit: the 0xFF of a crushing record undone, info[2] only for its 0x80. */
static void record_as_read(const tertype *in, tertype *out)
{
    *out = *in;
    if (out->info[0] == CRUSH_FILE) {
        out->info[0] = out->info[1];
        out->info[1] = 0;
        out->info[2] |= CRUSH_BIT;
    }
    out->info[2] &= CRUSH_BIT;
}

static bool differ(char *why, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    SDL_vsnprintf(why, size, format, args);
    va_end(args);
    return false;
}

static bool same_model(const s16 *a, const s16 *b, s32 piece, char *why, size_t size)
{
    for (int g = 0;; g++) {
        const TerrainGroupType *ga = (const TerrainGroupType *)a, *gb = (const TerrainGroupType *)b;
        if ((ga->start < 0) != (gb->start < 0)) {
            return differ(why, size, "piece %d: %s groups", piece, ga->start < 0 ? "fewer" : "more");
        }
        if (ga->start < 0) {
            return true;
        }
        if (ga->count != gb->count || SDL_memcmp(ga->bounds, gb->bounds, sizeof(ga->bounds))) {
            return differ(why, size, "piece %d group %d: %d records in (%g %g %g %g) against %d in (%g %g %g %g)",
                          piece, g, ga->count, ga->bounds[0], ga->bounds[1], ga->bounds[2], ga->bounds[3], gb->count,
                          gb->bounds[0], gb->bounds[1], gb->bounds[2], gb->bounds[3]);
        }
        const tertype *ra = (const tertype *)(ga + 1), *rb = (const tertype *)(gb + 1);
        for (int k = 0; k < ga->count; k++) {
            tertype x, y;
            record_as_read(&ra[k], &x);
            record_as_read(&rb[k], &y);
            if (SDL_memcmp(&x, &y, sizeof(x))) {
                return differ(why, size, "piece %d group %d record %d", piece, g, k);
            }
        }
        a = (const s16 *)(ra + ga->count);
        b = (const s16 *)(rb + gb->count);
    }
}

/* Two walls as the scan reads them: the count, every point's x and z, the y of the stretches' boxes. */
static bool same_wall(const WallSplineType *a, const WallSplineType *b, int wall, char *why, size_t size)
{
    if (a->count != b->count) {
        return differ(why, size, "wall %d: %d points against %d", wall, a->count + 1, b->count + 1);
    }
    for (int k = 0; k <= a->count; k++) {
        if (SDL_memcmp(&a->spl[k].x, &b->spl[k].x, sizeof(float)) ||
            SDL_memcmp(&a->spl[k].z, &b->spl[k].z, sizeof(float))) {
            return differ(why, size, "wall %d point %d", wall, k);
        }
    }
    for (int s = 0; s < a->count; s += 16) {
        int read = a->spl[s].y == NW_TER_NO_BOX ? 1 : 4;
        for (int k = 0; k < read; k++) {
            if (SDL_memcmp(&a->spl[s + k].y, &b->spl[s + k].y, sizeof(float))) {
                return differ(why, size, "wall %d: the box of the stretch at point %d", wall, s);
            }
        }
    }
    return true;
}

bool nw_terpc_same(const TerrainSetType *disc, const TerrainSetType *pc, s32 situ, s32 count, s32 pc_count,
                   char *why, size_t size)
{
    if (count != pc_count) {
        return differ(why, size, "%d pieces against %d", count, pc_count);
    }
    for (s32 k = situ; k < situ + count; k++) {
        const TerrainSituType *a = &disc->terr[k], *b = &pc->terr[k];
        if (a->type != b->type || a->info != b->info || a->flags != b->flags ||
            SDL_memcmp(&a->Location, &b->Location, sizeof(a->Location))) {
            return differ(why, size, "piece %d: type, instance, flags or place", k - situ);
        }
        if (!same_model(a->model, b->model, k - situ, why, size)) {
            return false;
        }
    }
    const WallSplineType *wa = disc->wallinfo, *wb = pc->wallinfo;
    for (int k = 0; wa || wb; k++) {
        if (!wa || !wb) {
            return differ(why, size, "%s walls", wa ? "fewer" : "more");
        }
        if (!same_wall(wa, wb, k, why, size)) {
            return false;
        }
        wa = ((WallSplineType *const *)wa)[-1];
        wb = ((WallSplineType *const *)wb)[-1];
    }
    return true;
}

/* Check mode: the file's pieces written aside, in memory of their own. */
typedef struct Aside {
    void **blocks;
    size_t count;
} Aside;

static void *aside_alloc(void *user, size_t size)
{
    Aside *aside = user;
    void **grown = SDL_realloc(aside->blocks, (aside->count + 1) * sizeof(*grown));
    void *block = grown ? SDL_calloc(1, size) : NULL;
    if (grown) {
        aside->blocks = grown;
    }
    if (!block) {
        SDL_SetError("out of memory");
        return NULL;
    }
    aside->blocks[aside->count++] = block;
    return block;
}

void nw_terpc_check(const char *name, s32 situ, const TerrainSetType *terrset, s32 count)
{
    Loaded ld;
    NUCOREPCERROR_s error;
    if (!load(name, situ, &ld, &error)) {
        nw_log_info(NW_LOG_LOAD, "terpc: check %s_pc.ter: %s", name, error.text[0] ? error.text : "no file");
        return;
    }
    bool modified = ld.terr->shape_count != 0 || ld.terr->edge_masks != NULL || ld.skin_count != 0;
    for (uint32_t k = 1; k <= ld.terr->layer_count; k++) {
        modified |= ld.layers[k] >= NUTERRPC_LAYER_BIT_BASE;
    }
    for (uint32_t k = 0; k < ld.terr->wall_count; k++) {
        const NUTERRPCWALL_s *w = &ld.terr->walls[k];
        modified |= !isnan(w->bottom) || !isnan(w->top);
    }
    if (modified) {
        nw_log_info(NW_LOG_LOAD, "terpc: check %s: uses collision extensions and can differ from the disc's .ter", ld.file);
        loaded_free(&ld);
        return;
    }
    TerrainSetType *pc = SDL_calloc(1, sizeof(*pc));
    TerrainSituType *terr = SDL_calloc(SDL_max(NW_TER_SITUS, (uint32_t)situ + ld.terr->piece_count), sizeof(*terr));
    char *store = SDL_malloc(ld.store_bytes ? ld.store_bytes : 1);
    Aside aside = { NULL, 0 };
    char why[256] = "out of memory";
    bool same = false;
    if (pc && terr && store) {
        pc->terr = terr;
        write_pieces(&ld, situ, store, pc);
        same = write_walls(&ld, pc, aside_alloc, &aside, NULL) &&
               nw_terpc_same(terrset, pc, situ, count, (s32)ld.terr->piece_count, why, sizeof(why));
    }
    if (same) {
        nw_log_info(NW_LOG_LOAD, "terpc: check %s: same as the disc's .ter (%u pieces, %u triangles, %u walls)",
                    ld.file, ld.terr->piece_count, ld.terr->triangle_count, ld.terr->wall_count);
    } else {
        nw_log_warn(NW_LOG_LOAD, "terpc: check %s: DIFFERENT from the disc's .ter: %s", ld.file, why);
    }
    for (size_t k = 0; k < aside.count; k++) {
        SDL_free(aside.blocks[k]);
    }
    SDL_free(aside.blocks);
    SDL_free(store);
    SDL_free(terr);
    SDL_free(pc);
    loaded_free(&ld);
}
