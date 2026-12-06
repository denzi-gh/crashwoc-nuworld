/* NUWORLD_TERPC_STATS=1: how the game's terrain gathers its candidates (road B's first step, docs/formats/ter.md):
   calls and time of each gathering function, peak output, filled lists and actual rejected records and walls.
   One log line per level when the next one loads, and at exit. Check mode also enables these counters. */
#include <SDL3/SDL.h>
#include <stdlib.h>

#include "nu_types.h"
#include "gamelib/terrain.h"
#include "gamelib/terrain.retail.h"
#include "platform/log.h"

/* As gamelib/terrain.c declares it there (the unit keeps it private): only hitdata's place is read here. */
typedef struct StatsTerTempInfo {
    struct nuvec_s origpos, origvel, curpos, curvel;
    short id, scanmode;
    float stopflag, vellen;
    unsigned char *flags;
    float ax, ay, len, size, sizesq, sizediv, yscale, yscalesq, inyscale, inyscalesq;
    short hitcnt, hitterrno;
    float csx, csy, csz, cex, cey, cez;
    short hittype, plathit;
    short *PlatScanStart;
    tertype *hitter;
    float hittime, timeadj, impactadj;
    struct nuvec_s hitnorm, uhitnorm, tempvec[2];
    tertype rotter;
    tertype *hitdata[512];
    tertype **listdata;
} StatsTerTempInfo;

extern StatsTerTempInfo *TerI;
extern TerrainSetType *CurTerr;

#define LIST_SLOTS 0x1FC /* the records and headers a list holds after its first header */
#define SLOT_SHORTS ((int)(sizeof(tertype *) / sizeof(short)))

enum { ST_SCAN, ST_HANDEL, ST_PLATFORM, ST_NEWSCAN, ST_NEWSCANROT, ST_NEWCAST, ST_HANDEL_FULL, ST_HANDEL_SUBSET,
       ST_FUNCTIONS };
static const char *const names[ST_FUNCTIONS] = { "ScanTerrain", "ScanTerrainHandel", "ScanTerrainPlatform", "NewScan",
                                                 "NewScanRot", "NewCast", "NewScanHandelFull", "NewScanHandelSubset" };

typedef struct Counter {
    uint64_t calls, ticks, full, candidates, clipped, dropped_records, dropped_walls;
    uint32_t most;
} Counter;

static struct {
    int on; /* -1 not asked yet */
    Counter c[ST_FUNCTIONS];
    char level[64];
} stats = { .on = -1 };
static Counter *active;
static bool clipped;

int nw_terpc_scan_slot(int available, int wall)
{
    if (!available && active) {
        clipped = true;
        if (wall) {
            active->dropped_walls++;
        } else {
            active->dropped_records++;
        }
    }
    return available;
}

static bool stats_on(void)
{
    if (stats.on < 0) {
        const char *v = SDL_getenv("NUWORLD_TERPC_STATS");
        const char *broadphase = SDL_getenv("NUWORLD_TERPC_BROADPHASE");
        stats.on = (v && *v && SDL_strcmp(v, "0") != 0) || (broadphase && !SDL_strcmp(broadphase, "check"));
    }
    return stats.on > 0;
}

/* A list of (count, terrain) headers each followed by count pointers, closed by a count of 0: the records it holds
   and whether it reached its end. */
static void walk(const short *list, Counter *c)
{
    uint32_t used = 0, records = 0;
    const short *p = list;
    while (p && *p > 0) {
        records += (uint32_t)p[0];
        used += 1u + (uint32_t)p[0];
        p += SLOT_SHORTS * (1 + p[0]);
    }
    c->candidates += records;
    c->most = records > c->most ? records : c->most;
    c->full += used >= LIST_SLOTS;
}

static void report(void)
{
    if (!stats_on() || !stats.level[0]) {
        return;
    }
    char line[2048];
    int at = SDL_snprintf(line, sizeof(line), "terpc stats %s:", stats.level);
    for (int k = 0; k < ST_FUNCTIONS; k++) {
        const Counter *c = &stats.c[k];
        if (!c->calls) {
            continue;
        }
        /* microseconds in integers: the game's units go through softdouble, which has no 64-bit int to double */
        uint64_t us = c->ticks * 1000000u / SDL_GetPerformanceFrequency();
        at += SDL_snprintf(line + at, sizeof(line) - (size_t)at,
                           " %s calls=%llu us=%llu most=%u full=%llu clipped=%llu records=%llu walls=%llu",
                           names[k], (unsigned long long)c->calls, (unsigned long long)us, c->most,
                           (unsigned long long)c->full, (unsigned long long)c->clipped,
                           (unsigned long long)c->dropped_records, (unsigned long long)c->dropped_walls);
    }
    nw_log_info(NW_LOG_LOAD, "%s", line);
    SDL_Log("%s", line);
    SDL_zeroa(stats.c);
}

void nw_terpc_stats_level(const char *name)
{
    if (!stats_on()) {
        return;
    }
    static bool registered;
    if (!registered) {
        registered = true;
        atexit(report);
    }
    report();
    SDL_strlcpy(stats.level, name ? name : "?", sizeof(stats.level));
}

#define TIMED(kind, call)                                                                           \
    do {                                                                                            \
        if (!stats_on()) {                                                                           \
            call;                                                                                    \
            break;                                                                                   \
        }                                                                                            \
        Counter *previous = active;                                                                 \
        bool previous_clipped = clipped;                                                            \
        Uint64 t0 = SDL_GetPerformanceCounter();                                                    \
        active = &stats.c[kind];                                                                     \
        clipped = false;                                                                            \
        call;                                                                                       \
        if (active) {                                                                               \
            active->calls++;                                                                        \
            active->ticks += SDL_GetPerformanceCounter() - t0;                                      \
            active->clipped += clipped;                                                             \
        }                                                                                           \
        active = previous;                                                                          \
        clipped = previous_clipped;                                                                 \
    } while (0)

void ScanTerrain(s32 platscan, u64 extramask)
{
    TIMED(ST_SCAN, ScanTerrain__retail(platscan, extramask));
    if (stats.on > 0) {
        walk((const short *)(TerI->listdata ? TerI->listdata : TerI->hitdata), &stats.c[ST_SCAN]);
    }
}

void ScanTerrainHandel(u64 extramask, short *Handel)
{
    TIMED(ST_HANDEL, ScanTerrainHandel__retail(extramask, Handel));
    if (stats.on > 0) {
        walk((const short *)(TerI->listdata ? TerI->listdata : TerI->hitdata), &stats.c[ST_HANDEL]);
    }
}

void ScanTerrainPlatform(s32 msituid, u64 extramask)
{
    TIMED(ST_PLATFORM, ScanTerrainPlatform__retail(msituid, extramask));
    if (stats.on > 0) {
        walk((const short *)(TerI->listdata ? TerI->listdata : TerI->hitdata), &stats.c[ST_PLATFORM]);
    }
}

void NewScan(struct nuvec_s *ppos, u64 extramask, s32 platscan)
{
    TIMED(ST_NEWSCAN, NewScan__retail(ppos, extramask, platscan));
    if (stats.on > 0) {
        walk((const short *)(TerI->listdata ? TerI->listdata : TerI->hitdata), &stats.c[ST_NEWSCAN]);
    }
}

void NewScanRot(struct nuvec_s *ppos, u64 extramask)
{
    TIMED(ST_NEWSCANROT, NewScanRot__retail(ppos, extramask));
    if (stats.on > 0) {
        walk((const short *)(TerI->listdata ? TerI->listdata : TerI->hitdata), &stats.c[ST_NEWSCANROT]);
    }
}

float NewCast(struct nuvec_s *pos, float ytol)
{
    float y;
    TIMED(ST_NEWCAST, y = NewCast__retail(pos, ytol));
    return y;
}

short *NewScanHandelFull(struct nuvec_s *vpos, struct nuvec_s *vvel, s32 platscan, u64 extramask, f32 size)
{
    short *h;
    TIMED(ST_HANDEL_FULL, h = NewScanHandelFull__retail(vpos, vvel, platscan, extramask, size));
    if (stats.on > 0) {
        walk(h, &stats.c[ST_HANDEL_FULL]);
    }
    return h;
}

short *NewScanHandelSubset(short *handel, struct nuvec_s *vpos, struct nuvec_s *vvel, u64 extramask, f32 size)
{
    short *h;
    TIMED(ST_HANDEL_SUBSET, h = NewScanHandelSubset__retail(handel, vpos, vvel, extramask, size));
    if (stats.on > 0) {
        walk(h, &stats.c[ST_HANDEL_SUBSET]);
    }
    return h;
}
