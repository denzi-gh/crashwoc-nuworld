#include "port/terrainpc_scan.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <SDL3/SDL.h>

#include "port/terrainpc/nuterrpc.h"
#include "port/terrainpc_bridge.h"

enum { CACHE_SIZE = 4096, INLINE_SLOTS = 512, RETAIL_WRITE_END = 1 + 0x1FC };

typedef NUTERRPCBOX_s (*ScanBox)(const void *items, const TerrainSetType *terrain, int i);

typedef struct ScanIndex {
    const void *items;
    ScanBox box;
    int count;
    NUTERRPCBVH_s *tree;
} ScanIndex;

typedef struct HitList {
    struct HitList *next;
    tertype **inline_data;
    tertype **data;
    size_t capacity;
} HitList;

static ScanIndex cache[CACHE_SIZE];
static NUTERRPCHITS_s hits;
static char level[128];
static int mode = -1;
static uint64_t comparisons, mismatches;
static HitList *hit_lists;
static HitList *handles, **next_handle = &handles, *building_handle;
static bool reported_storage_failure;
extern struct nuvec_s WallSplList[128];
extern s32 WallSplCount;
extern TerrainSetType *CurTerr;
static struct nuvec_s *wall_points;
static size_t wall_capacity;

typedef struct ScaleBlock {
    struct ScaleBlock *next;
    tertype items[INLINE_SLOTS];
} ScaleBlock;

extern tertype ScaleTerrainT1[INLINE_SLOTS];
static ScaleBlock *scale_blocks[2];

static bool storage_failure(int wall)
{
    if (!reported_storage_failure) {
        reported_storage_failure = true;
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "terpc broadphase %s: could not grow the candidate list", level);
    }
    return nw_terpc_scan_slot(0, wall);
}

bool nw_terpc_bvh_enabled(void)
{
    return mode == 1;
}

void *nw_terpc_grid_memory(size_t bytes)
{
    static void *memory;
    static size_t capacity;
    if (bytes > capacity) {
        void *grown = SDL_realloc(memory, bytes);
        if (!grown) {
            storage_failure(0);
            return NULL;
        }
        memory = grown;
        capacity = bytes;
    }
    return memory;
}

void nw_terpc_handles_rewind(void)
{
    next_handle = &handles;
    building_handle = NULL;
}

short *nw_terpc_handle_begin(tertype ***limit)
{
    HitList *list = *next_handle;
    if (!list) {
        list = SDL_calloc(1, sizeof(*list));
        if (list) {
            list->data = SDL_malloc(INLINE_SLOTS * sizeof(*list->data));
        }
        if (!list || !list->data) {
            SDL_free(list);
            storage_failure(0);
            return NULL;
        }
        list->capacity = INLINE_SLOTS;
        *next_handle = list;
    }
    building_handle = list;
    next_handle = &list->next;
    *limit = list->data + list->capacity - 2;
    return (short *)list->data;
}

bool nw_terpc_handle_room(short **base, tertype ***write, short **header, tertype ***limit, short **platform)
{
    HitList *list = building_handle;
    size_t used = (size_t)(*write - list->data);
    size_t header_at = (size_t)((tertype **)*header - list->data);
    size_t platform_at = platform && *platform ? (size_t)((tertype **)*platform - list->data) : SIZE_MAX;
    if (list->capacity > SIZE_MAX / 2 / sizeof(*list->data)) {
        return storage_failure(0);
    }
    size_t capacity = list->capacity * 2;
    tertype **grown = SDL_realloc(list->data, capacity * sizeof(*grown));
    if (!grown) {
        return storage_failure(0);
    }
    list->data = grown;
    list->capacity = capacity;
    *base = (short *)grown;
    *write = grown + used;
    *header = (short *)(grown + header_at);
    *limit = grown + capacity - 2;
    if (platform_at != SIZE_MAX) {
        *platform = (short *)(grown + platform_at);
    }
    return true;
}

static HitList *find_list(tertype **inline_data)
{
    for (HitList *list = hit_lists; list; list = list->next) {
        if (list->inline_data == inline_data) {
            return list;
        }
    }
    return NULL;
}

tertype **nw_terpc_hit_list(tertype **inline_data, tertype ***limit)
{
    HitList *list = mode == 1 ? find_list(inline_data) : NULL;
    tertype **data = list ? list->data : inline_data;
    if (limit) {
        /* Reserve the final slot for the next piece header or the list terminator. */
        *limit = data + (list ? list->capacity - 1 : RETAIL_WRITE_END);
    }
    return data;
}

bool nw_terpc_hit_room(tertype **inline_data, tertype ***write, short **header, tertype ***limit)
{
    return nw_terpc_motion_room(inline_data, write, header, limit, NULL);
}

bool nw_terpc_motion_room(tertype **inline_data, tertype ***write, short **header, tertype ***limit, short **platform)
{
    if (*write < *limit) {
        return true;
    }
    if (mode != 1) {
        return nw_terpc_scan_slot(0, 0);
    }
    HitList *list = find_list(inline_data);
    tertype **base = list ? list->data : inline_data;
    size_t used = (size_t)(*write - base);
    size_t header_at = (size_t)((tertype **)*header - base);
    size_t platform_at = platform && *platform ? (size_t)((tertype **)*platform - base) : SIZE_MAX;
    size_t capacity = list ? list->capacity : INLINE_SLOTS;
    if (capacity > SIZE_MAX / 2 / sizeof(*base)) {
        return storage_failure(0);
    }
    if (!list) {
        list = SDL_calloc(1, sizeof(*list));
        if (!list) {
            return storage_failure(0);
        }
    }
    tertype **grown = SDL_realloc(list->data, capacity * 2 * sizeof(*grown));
    if (!grown) {
        if (!list->data) {
            SDL_free(list);
        }
        return storage_failure(0);
    }
    if (!list->inline_data) {
        SDL_memcpy(grown, base, used * sizeof(*grown));
        list->inline_data = inline_data;
        list->next = hit_lists;
        hit_lists = list;
    }
    list->data = grown;
    list->capacity = capacity * 2;
    *write = grown + used;
    *header = (short *)(grown + header_at);
    *limit = grown + list->capacity - 1;
    if (platform_at != SIZE_MAX) {
        *platform = (short *)(grown + platform_at);
    }
    return true;
}

tertype *nw_terpc_scale_item(tertype *inline_data, int index)
{
    if (index < INLINE_SLOTS) {
        return inline_data + index;
    }
    ScaleBlock **block = &scale_blocks[inline_data != ScaleTerrainT1];
    for (int k = index / INLINE_SLOTS; k > 0; k--) {
        if (!*block) {
            *block = SDL_calloc(1, sizeof(**block));
            if (!*block) {
                storage_failure(0);
                return NULL;
            }
        }
        if (k == 1) {
            return &(*block)->items[index % INLINE_SLOTS];
        }
        block = &(*block)->next;
    }
    return NULL;
}

bool nw_terpc_copy_hits(tertype **inline_data, short **output, const short *input)
{
    const short *end = input;
    while (*end > 0) {
        end += (sizeof(tertype *) / sizeof(short)) * (1 + *end);
    }
    size_t slots = (size_t)((const tertype *const *)end - (const tertype *const *)input) + 1;
    tertype **limit;
    short *base = (short *)nw_terpc_hit_list(inline_data, &limit);
    tertype **write = (tertype **)base;
    while (slots > (size_t)(limit - write) + 1) {
        /* Grow from the current allocation end without reading or writing beyond it. */
        write = limit;
        if (!nw_terpc_hit_room(inline_data, &write, &base, &limit)) {
            return false;
        }
        write = (tertype **)base;
    }
    SDL_memcpy(base, input, slots * sizeof(tertype *));
    *output = base;
    return true;
}

struct nuvec_s *nw_terpc_wall_points(void)
{
    return wall_points ? wall_points : WallSplList;
}

bool nw_terpc_wall_add(const struct nuvec_s *segment, int retail_limit)
{
    if (mode != 1 && WallSplCount >= retail_limit) {
        return nw_terpc_scan_slot(0, 1);
    }
    if (WallSplCount > INT32_MAX - 2) {
        return storage_failure(1);
    }
    size_t count = (size_t)WallSplCount;
    size_t capacity = wall_points ? wall_capacity : SDL_arraysize(WallSplList);
    if (count + 2 > capacity) {
        size_t next = capacity + capacity / 2;
        if (next < capacity || next > SIZE_MAX / sizeof(*wall_points)) {
            return storage_failure(1);
        }
        struct nuvec_s *grown = SDL_realloc(wall_points, next * sizeof(*grown));
        if (!grown) {
            return storage_failure(1);
        }
        if (!wall_points) {
            SDL_memcpy(grown, WallSplList, count * sizeof(*grown));
        }
        wall_points = grown;
        wall_capacity = next;
    }
    struct nuvec_s *points = nw_terpc_wall_points();
    points[count] = segment[0];
    points[count + 1] = segment[1];
    float heights[2];
    nw_terpc_wall_heights(CurTerr, segment, heights);
    points[count].y = heights[0];
    points[count + 1].y = heights[1];
    WallSplCount += 2;
    return true;
}

static NUTERRPCBOX_s record_box(const void *items, const TerrainSetType *terrain, int i)
{
    (void)terrain;
    const tertype *record = (const tertype *)items + i;
    return (NUTERRPCBOX_s){ {record->minx, record->miny, record->minz},
                           {record->maxx, record->maxy, record->maxz} };
}

static NUTERRPCBOX_s piece_box(const void *items, const TerrainSetType *terrain, int i)
{
    const s16 *pieces = items;
    const TerrainSituType *piece = &terrain->terr[pieces[i]];
    return (NUTERRPCBOX_s){ {piece->min.x, piece->min.y, piece->min.z},
                           {piece->max.x, piece->max.y, piece->max.z} };
}

static NUTERRPCBOX_s wall_box(const void *items, const TerrainSetType *terrain, int i)
{
    (void)terrain;
    const WallSplineType *wall = items;
    const struct nuvec_s *span = &wall->spl[i * 16];
    if (span[0].y == 2147483648.0f) {
        /* Retail evaluates the tail of the spline from a boxless span. */
        return (NUTERRPCBOX_s){ {-FLT_MAX, -FLT_MAX, -FLT_MAX}, {FLT_MAX, FLT_MAX, FLT_MAX} };
    }
    return (NUTERRPCBOX_s){ {span[0].y, -FLT_MAX, span[2].y}, {span[1].y, FLT_MAX, span[3].y} };
}

static NUTERRPCBOX_s cell_box(const void *items, const TerrainSetType *terrain, int i)
{
    (void)items;
    const float *bounds = terrain->terrgroup[i].bounds;
    return (NUTERRPCBOX_s){ {bounds[0], -FLT_MAX, bounds[1]}, {bounds[2], FLT_MAX, bounds[3]} };
}

void nw_terpc_scan_skin_dirty(TerrainSetType *terrain, const TerrainGroupType *cell,
                              const void *models, const void *models_end)
{
    const void *pieces = TerrainPieceList(terrain) + cell->start;
    for (size_t i = 0; i < SDL_arraysize(cache); i++) {
        ScanIndex *entry = &cache[i];
        uintptr_t address = (uintptr_t)entry->items;
        if (entry->items == terrain->terrgroup || entry->items == pieces ||
            (address >= (uintptr_t)models && address < (uintptr_t)models_end)) {
            NuTerrPCBvhFree(entry->tree);
            SDL_zerop(entry);
        }
    }
    for (size_t i = 0; i < SDL_arraysize(terrain->pollist); i++) {
        terrain->pollist[i].timer = 0;
    }
}

static bool valid_box(const NUTERRPCBOX_s *box)
{
    for (int axis = 0; axis < 3; axis++) {
        if (!isfinite(box->min[axis]) || !isfinite(box->max[axis]) || box->min[axis] > box->max[axis]) {
            return false;
        }
    }
    return true;
}

static NUTERRPCBVH_s *tree_for(const void *items, const TerrainSetType *terrain, int count, ScanBox box)
{
    uintptr_t address = (uintptr_t)items;
    ScanIndex *entry = &cache[((address >> 2) ^ (address >> 14)) % CACHE_SIZE];
    if (entry->items == items && entry->count == count && entry->box == box) {
        return entry->tree;
    }
    NUTERRPCBOX_s *boxes = SDL_malloc((size_t)count * sizeof(*boxes));
    if (!boxes) {
        return NULL;
    }
    bool valid = true;
    for (int i = 0; i < count; i++) {
        boxes[i] = box(items, terrain, i);
        valid = valid && valid_box(&boxes[i]);
    }
    NUTERRPCBVH_s *tree = valid ? NuTerrPCBvhBuild(boxes, (uint32_t)count) : NULL;
    SDL_free(boxes);
    NuTerrPCBvhFree(entry->tree);
    *entry = (ScanIndex){items, box, count, tree};
    return tree;
}

static bool search_agrees(const void *items, const TerrainSetType *terrain, int count, ScanBox bounds,
                          const NUTERRPCBOX_s *query, const NUTERRPCHITS_s *result)
{
    uint32_t next = 0;
    for (int i = 0; i < count; i++) {
        NUTERRPCBOX_s box = bounds(items, terrain, i);
        if (box.min[0] <= query->max[0] && box.max[0] >= query->min[0] &&
            box.min[1] <= query->max[1] && box.max[1] >= query->min[1] &&
            box.min[2] <= query->max[2] && box.max[2] >= query->min[2]) {
            if (next == result->count || result->items[next++] != (uint32_t)i) {
                return false;
            }
        }
    }
    return next == result->count;
}

static NwTerScan scan(const void *items, const TerrainSetType *terrain, int count, ScanBox bounds,
                      NUTERRPCBOX_s query, NUTERRPCHITS_s *result)
{
    NwTerScan retail = {NULL, count > 0 ? (uint32_t)count : 0};
    if (mode <= 0 || count < 2 || !valid_box(&query)) {
        return retail;
    }
    NUTERRPCBVH_s *tree = tree_for(items, terrain, count, bounds);
    if (!tree || !NuTerrPCBvhQuery(tree, &query, result)) {
        return retail;
    }
    if (mode == 2) {
        comparisons++;
        if (!search_agrees(items, terrain, count, bounds, &query, result) && ++mismatches == 1) {
            SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "terpc broadphase: candidate order or bounds differ (%d items)",
                         count);
        }
        return retail;
    }
    return (NwTerScan){result->items, result->count};
}

NwTerScan nw_terpc_record_scan(const tertype *records, int count,
                             float minx, float miny, float minz, float maxx, float maxy, float maxz)
{
    return scan(records, NULL, count, record_box, (NUTERRPCBOX_s){{minx, miny, minz}, {maxx, maxy, maxz}}, &hits);
}

NwTerScan nw_terpc_piece_scan(const TerrainSetType *terrain, const s16 *pieces, int count,
                            float minx, float miny, float minz, float maxx, float maxy, float maxz)
{
    static NUTERRPCHITS_s piece_hits; /* a piece query stays live while its records are queried */
    return scan(pieces, terrain, count, piece_box, (NUTERRPCBOX_s){{minx, miny, minz}, {maxx, maxy, maxz}}, &piece_hits);
}

NwTerScan nw_terpc_cell_scan(const TerrainSetType *terrain, float minx, float minz, float maxx, float maxz)
{
    static NUTERRPCHITS_s cell_hits;
    return scan(terrain->terrgroup, terrain, terrain->terrgroupcnt, cell_box,
                (NUTERRPCBOX_s){{minx, -FLT_MAX, minz}, {maxx, FLT_MAX, maxz}}, &cell_hits);
}

NwTerScan nw_terpc_wall_scan(const WallSplineType *wall, float minx, float minz, float maxx, float maxz)
{
    return scan(wall, NULL, (wall->count + 15) / 16, wall_box,
                (NUTERRPCBOX_s){{minx, -FLT_MAX, minz}, {maxx, FLT_MAX, maxz}}, &hits);
}

static void report(void)
{
    if (level[0] && mode == 2) {
        SDL_Log("terpc broadphase %s: comparisons=%llu mismatches=%llu", level,
                (unsigned long long)comparisons, (unsigned long long)mismatches);
    }
}

void nw_terpc_scan_reset(const char *name)
{
    if (mode < 0) {
        const char *value = SDL_getenv("NUWORLD_TERPC_BROADPHASE");
        if (!value || !*value || !SDL_strcmp(value, "bvh")) {
            mode = 1;
        } else {
            mode = !SDL_strcmp(value, "check") ? 2 : 0;
        }
        if (mode == 2) {
            atexit(report);
        }
    }
    report();
    comparisons = mismatches = 0;
    reported_storage_failure = false;
    SDL_strlcpy(level, name ? name : "?", sizeof(level));
    for (size_t i = 0; i < SDL_arraysize(cache); i++) {
        NuTerrPCBvhFree(cache[i].tree);
    }
    SDL_zeroa(cache);
    while (hit_lists) {
        HitList *list = hit_lists;
        hit_lists = list->next;
        SDL_free(list->data);
        SDL_free(list);
    }
    while (handles) {
        HitList *list = handles;
        handles = list->next;
        SDL_free(list->data);
        SDL_free(list);
    }
    nw_terpc_handles_rewind();
    for (size_t lane = 0; lane < SDL_arraysize(scale_blocks); lane++) {
        while (scale_blocks[lane]) {
            ScaleBlock *block = scale_blocks[lane];
            scale_blocks[lane] = block->next;
            SDL_free(block);
        }
    }
}
