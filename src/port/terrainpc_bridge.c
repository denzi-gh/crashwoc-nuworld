/* The one bridge between NOME_PC.TER (src/port/terrainpc) and the game's terrain (docs/ter-pc-spec.md, paragraphs
   5 and 7): the file's pieces written as the records, groups and walls ReadTerrain makes of the disc's .TER, in the
   same order, so that terraininit and the collision code find what they found before. The editor's ter_convert.py
   (game_view) is the reference this file follows. */
#include "port/terrainpc_bridge.h"

#include <SDL3/SDL.h>
#include <stdarg.h>

#include "nu3d/nugscn.h"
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

NwTerrainExtension *nw_terrain_extension_find(const TerrainSetType *terrain)
{
    for (NwTerrainExtension *ext = nw_terrain_extensions; ext; ext = ext->next) {
        if (ext->owner == terrain) {
            return ext;
        }
    }
    return NULL;
}

static void release_terrain_extension(void *user)
{
    NwTerrainExtension **link = &nw_terrain_extensions;
    while (*link && *link != user) {
        link = &(*link)->next;
    }
    if (*link) {
        *link = (*link)->next;
    }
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
    if (!setting || !SDL_strcmp(setting, "off")) {
        return NW_TERPC_OFF;
    }
    if (!SDL_strcmp(setting, "on")) {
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
    const char *where = SURFACES_KEY;
    const void *bytes = text;
    for (size_t i = 0; !bytes && i < nw_terrain_assets_count; i++) {
        if (!SDL_strcmp(nw_terrain_assets[i].name, SURFACES_ASSET)) {
            bytes = nw_terrain_assets[i].data;
            size = nw_terrain_assets[i].size;
            where = "assets/terrain/surfaces.txt";
        }
    }
    NUCOREPCERROR_s error = { { 0 } };
    bridge.surfaces = bytes ? NuTerrPCSurfacesLoad(bytes, size, where, &error) : NULL;
    if (!bridge.surfaces) {
        nw_log_warn(NW_LOG_LOAD, "terpc: %s", bytes ? error.text : "no surfaces.txt");
    }
    SDL_free(text);
    return bridge.surfaces;
}

/* --- Reading NOME_PC.TER ------------------------------------------------------------------------------------------ */

/* A file read and everything the game needs from it worked out: the game's surface and layer numbers, each piece's
   instance. Kept only while the pieces are written. */
typedef struct Loaded {
    NUTERRPC_s *terr;
    int32_t *surfaces; /* the game's number of each surface row */
    int32_t *layers;   /* of each layer row + 1; [0] = 0 */
    int32_t *instances; /* of each piece: its special's instance, 0 for a fixed piece */
    size_t store_bytes;
    uint32_t platform_count;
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

static bool piece_instances(Loaded *ld, NUCOREPCERROR_s *error)
{
    const NUTERRPC_s *terr = ld->terr;
    ld->instances = SDL_calloc(terr->piece_count + 1, sizeof(*ld->instances));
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
    bool bvh = nw_terpc_bvh_enabled();
    int piece_limit = bvh ? NW_TER_BVH_SITUS : NW_TER_SITUS;
    if (situ < 0 || situ > piece_limit || terr->piece_count > (uint32_t)(piece_limit - situ)) {
        return fail(error, ld->file, "%u pieces, the runtime holds %d", terr->piece_count, piece_limit);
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

static void write_record(const Loaded *ld, const NUTERRPCRECORD_s *rec, tertype *out)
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
    out->info[0] = (unsigned char)ld->surfaces[rec->surface];
    out->info[1] = (unsigned char)ld->layers[rec->layer];
    out->info[2] = rec->crush ? CRUSH_BIT : 0;
    out->info[3] = 0;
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

/* A wall with the link before it, as the .TER loader keeps them; alloc gives the memory. */
typedef void *(*WallAlloc)(void *user, size_t size);

static bool write_walls(const Loaded *ld, TerrainSetType *terrset, WallAlloc alloc, void *user)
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
    }
    nw_ter_wall_boxes(terrset);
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
    uint32_t pieces = (uint32_t)situ + ld.terr->piece_count;
    if (pieces > NW_TER_SITUS || ld.platform_count > ROAD_A_PLATFORMS) {
        NwTerrainExtension *ext = nw_heap_side_new(side, sizeof(*ext), _Alignof(NwTerrainExtension));
        ext->owner = terrset;
        ext->piece_capacity = NW_TER_SITUS;
        ext->platform_capacity = ROAD_A_PLATFORMS;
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
    (void)write_walls(&ld, terrset, side_alloc, side); /* the side heap does not fail: it stops the game */
    *store = (short *)(base + ld.store_bytes);
    nw_heap_side_own(side, base, base + ld.store_bytes);
    *count = (s32)ld.terr->piece_count;
    SDL_AddAtomicInt(&bridge.loaded_files, 1);
    nw_log_info(NW_LOG_LOAD, "terpc: %s loaded (%u pieces, %u platforms, %u triangles, %u walls)", ld.file,
                ld.terr->piece_count, ld.platform_count, ld.terr->triangle_count, ld.terr->wall_count);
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
    TerrainSetType *pc = SDL_calloc(1, sizeof(*pc));
    TerrainSituType *terr = SDL_calloc(SDL_max(NW_TER_SITUS, (uint32_t)situ + ld.terr->piece_count), sizeof(*terr));
    char *store = SDL_malloc(ld.store_bytes ? ld.store_bytes : 1);
    Aside aside = { NULL, 0 };
    char why[256] = "out of memory";
    bool same = false;
    if (pc && terr && store) {
        pc->terr = terr;
        write_pieces(&ld, situ, store, pc);
        same = write_walls(&ld, pc, aside_alloc, &aside) &&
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
