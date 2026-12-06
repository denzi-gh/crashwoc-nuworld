/* The one bridge between NOME_PC.TER (src/port/terrainpc, NuTerrPC) and the game's terrain (docs/ter-pc-spec.md,
   paragraphs 5 and 7). src/port/terrain.c, the .TER loader, asks it before and after reading the disc's file. */
#ifndef NUWORLD_PORT_TERRAINPC_BRIDGE_H
#define NUWORLD_PORT_TERRAINPC_BRIDGE_H

#include <stdbool.h>

#include "nu_types.h"
#include "gamelib/terrain.h"

struct nugscn_s;

/* NUWORLD_TERPC: on (the default: NOME_PC.TER when valid), off (disc .TER), check (both: the game
   plays the .TER and the log says whether NOME_PC.TER gives the same). */
typedef enum NwTerPCMode {
    NW_TERPC_OFF,
    NW_TERPC_ON,
    NW_TERPC_CHECK,
} NwTerPCMode;

NwTerPCMode nw_terpc_mode(void);

/* terraininit's scene (the platforms' specials) and the end of its buffer, while it runs; NULL after. */
void nw_terpc_level(struct nugscn_s *scene, short *endstore);

/* Mode on: the level's NOME_PC.TER read into terrset->terr[situ...], its walls and *store, as ReadTerrain would read
   the .TER. False when there is no NOME_PC.TER or it cannot be read (the log says why): then the .TER applies. */
bool nw_terpc_read(const char *name, s32 situ, short **store, TerrainSetType *terrset, s32 *count);

/* How many NOME_PC.TER the game has loaded in place of a .TER since it started. */
unsigned nw_terpc_loaded_files(void);
void nw_terpc_surfaces_init(void);

/* Wall scan candidates keep their vertical interval in the two spare Y coordinates. */
void nw_terpc_wall_heights(const TerrainSetType *terrain, const struct nuvec_s *segment, float heights[2]);


/* Mode check: NOME_PC.TER read aside and compared with what ReadTerrain read from the .TER; one log line. */
void nw_terpc_check(const char *name, s32 situ, const TerrainSetType *terrset, s32 count);

/* The same comparison, for tests: true when the game reads the same from both; why says where they part. */
bool nw_terpc_same(const TerrainSetType *disc, const TerrainSetType *pc, s32 situ, s32 count, s32 pc_count,
                   char *why, size_t size);

#endif
