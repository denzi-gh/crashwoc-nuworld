#ifndef NUWORLD_TERRAINPC_SCAN_H
#define NUWORLD_TERRAINPC_SCAN_H

#include <stdbool.h>
#include <stdint.h>

#include "gamelib/terrain.h"

typedef struct NwTerScan {
    const uint32_t *indices;
    uint32_t count;
} NwTerScan;

/* The retail loop applies its exact half-open bounds and layer rules. */
NwTerScan nw_terpc_record_scan(const tertype *records, int count,
                             float minx, float miny, float minz, float maxx, float maxy, float maxz);
NwTerScan nw_terpc_piece_scan(const TerrainSetType *terrain, const s16 *pieces, int count,
                            float minx, float miny, float minz, float maxx, float maxy, float maxz);
NwTerScan nw_terpc_cell_scan(const TerrainSetType *terrain, float minx, float minz, float maxx, float maxz);
NwTerScan nw_terpc_wall_scan(const WallSplineType *wall, float minx, float minz, float maxx, float maxz);
void nw_terpc_scan_reset(const char *level);
void nw_terpc_scan_skin_dirty(TerrainSetType *terrain, const TerrainGroupType *cell,
                              const void *models, const void *models_end);
int nw_terpc_scan_slot(int available, int wall);
struct nuvec_s *nw_terpc_wall_points(void);
bool nw_terpc_wall_add(const struct nuvec_s *segment, int retail_limit);
tertype **nw_terpc_hit_list(tertype **inline_data, tertype ***limit);
bool nw_terpc_hit_room(tertype **inline_data, tertype ***write, short **header, tertype ***limit);
bool nw_terpc_motion_room(tertype **inline_data, tertype ***write, short **header, tertype ***limit,
                         short **platform);
bool nw_terpc_bvh_enabled(void);
void nw_terpc_handles_rewind(void);
short *nw_terpc_handle_begin(tertype ***limit);
bool nw_terpc_handle_room(short **base, tertype ***write, short **header, tertype ***limit, short **platform);
tertype *nw_terpc_scale_item(tertype *inline_data, int index);
bool nw_terpc_copy_hits(tertype **inline_data, short **output, const short *input);
void *nw_terpc_grid_memory(size_t bytes);

#endif
