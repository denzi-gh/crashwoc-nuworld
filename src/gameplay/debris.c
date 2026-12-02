/* The game's particle API (gamelib/debris.c). Effects in mode pc (PTL 17, docs/ptl-spec.md) live in NuWorld's own
   runtime: their types and their keys go to src/port/ptlpcbridge.c, every other call to retail's code unchanged. A
   key of the PC runtime is never one of retail's (0 to 255), so a call is routed by its key or by its type. */
#include <stdbool.h>

#include "nu_types.h"
#include "numath/numathtypes.h"
#include "numath/numtx.h"
#include "gamelib/debris.h"
#include "gamelib/debris.retail.h"
#include "gameplay/hazards.h"
#include "gameplay/hitboxes.h"
#include "gameplay/submarine.h"

bool nw_ptlpc_pc_type(int type);
bool nw_ptlpc_pc_key(int key);
void nw_ptlpc_add(int *key, int type, float x, float y, float z);
void nw_ptlpc_finite(int key, int instances);
void nw_ptlpc_burst(int type, struct nuvec_s *pos, int count, const struct numtx_s *emit, const struct numtx_s *mtx);
void nw_ptlpc_free(int *key, bool instantly);
void nw_ptlpc_matrix(int key, int which, const struct numtx_s *m);
void nw_ptlpc_pos(int key, float x, float y, float z);
void nw_ptlpc_trigger(int key, int trigger, int id);
void nw_ptlpc_group(int key, int group);
void nw_ptlpc_offset(int key, int frames);
void nw_ptlpc_delay(int key, int frames);
int nw_ptlpc_find(int type, struct nuvec_s **list, int max, int skip, int activeonly, int found);
int nw_ptlpc_collide(struct nuvec_s *pos, float radius);
void nw_ptlpc_reset(void);
void nw_ptlpc_tick(int paused);
void nw_ptlpc_draw(int after);
enum { NW_PTLPC_SET_ORIENT, NW_PTLPC_SET_AIM, NW_PTLPC_SET_POS_ORIENT };

extern struct debkeydatatype_s debkeydata[256];
extern struct numtx_s numtx_identity;

s32 DebrisCollisionCheck(struct nuvec_s *pos, f32 radius)
{
    radius = nw_sub_particle(nw_hazards_particle(radius));
    nw_hitboxes_particle(pos, radius);
    s32 key = DebrisCollisionCheck__retail(pos, radius);
    return key != -1 ? key : nw_ptlpc_collide(pos, radius);
}

void DebrisSetup(void)
{
    nw_ptlpc_reset();
    DebrisSetup__retail();
}

void Debris(s32 paused)
{
    Debris__retail(paused);
    nw_ptlpc_tick(paused);
}

void DebrisDraw(void)
{
    nw_ptlpc_draw(0); /* PTL 20: the mode pc effects of order below 0 under the game's own */
    DebrisDraw__retail();
    nw_ptlpc_draw(1);
}

void AddDebrisEffect(s32 *key, s32 type, f32 x, f32 y, f32 z)
{
    if (type != -1 && nw_ptlpc_pc_type(type)) {
        if (*key != -1 && !nw_ptlpc_pc_key(*key)) {
            DebFreeInstantly__retail(key); /* a retail key given a mode pc type */
        }
        nw_ptlpc_add(key, type, x, y, z);
        return;
    }
    if (nw_ptlpc_pc_key(*key)) {
        nw_ptlpc_free(key, true); /* a PC key given a retail type */
    }
    AddDebrisEffect__retail(key, type, x, y, z);
}

void AddFiniteShotDebrisEffect(s32 *key, s32 type, struct nuvec_s *pos, s32 instances)
{
    AddDebrisEffect(key, type, pos->x, pos->y, pos->z);
    if (nw_ptlpc_pc_key(*key)) {
        nw_ptlpc_finite(*key, instances);
    } else if (*key != -1) {
        debkeydata[*key].instances = instances;
        debkeydata[*key].delay = 0;
    }
}

void AddVariableShotDebrisEffectMtx2(s32 type, struct nuvec_s *pos, s32 count, struct numtx_s *emitmtx,
                                     struct numtx_s *mtx)
{
    if (type != -1 && nw_ptlpc_pc_type(type)) {
        nw_ptlpc_burst(type, pos, count, emitmtx, mtx);
        return;
    }
    AddVariableShotDebrisEffectMtx2__retail(type, pos, count, emitmtx, mtx);
}

void DebFree(s32 *key)
{
    if (nw_ptlpc_pc_key(*key)) {
        nw_ptlpc_free(key, false);
        return;
    }
    DebFree__retail(key);
}

void DebFreeInstantly(s32 *key)
{
    if (nw_ptlpc_pc_key(*key)) {
        nw_ptlpc_free(key, true);
        return;
    }
    DebFreeInstantly__retail(key);
}

void DebrisStartOffset(s32 key, s32 offset)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_offset(key, offset);
        return;
    }
    DebrisStartOffset__retail(key, offset);
}

static void rotation(struct numtx_s *m, s16 rotz, s16 roty)
{
    *m = numtx_identity;
    NuMtxRotateZ(m, rotz);
    NuMtxRotateY(m, roty);
}

void DebrisOrientation(s32 key, s16 rotz, s16 roty)
{
    if (nw_ptlpc_pc_key(key)) {
        struct numtx_s m;
        rotation(&m, rotz, roty);
        nw_ptlpc_matrix(key, NW_PTLPC_SET_ORIENT, &m);
        return;
    }
    DebrisOrientation__retail(key, rotz, roty);
}

void DebrisOrientationMtx(s32 key, struct numtx_s *mtx)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_matrix(key, NW_PTLPC_SET_ORIENT, mtx);
        return;
    }
    DebrisOrientationMtx__retail(key, mtx);
}

void DebrisPosOrientationMtx(s32 key, struct numtx_s *mtx)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_matrix(key, NW_PTLPC_SET_POS_ORIENT, mtx);
        return;
    }
    DebrisPosOrientationMtx__retail(key, mtx);
}

void DebrisEmitterOrientation(s32 key, s16 rotz, s16 roty)
{
    if (nw_ptlpc_pc_key(key)) {
        struct numtx_s m;
        rotation(&m, rotz, roty);
        nw_ptlpc_matrix(key, NW_PTLPC_SET_AIM, &m);
        return;
    }
    DebrisEmitterOrientation__retail(key, rotz, roty);
}

void DebrisEmitterOrientationMtx(s32 key, struct numtx_s *mtx)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_matrix(key, NW_PTLPC_SET_AIM, mtx);
        return;
    }
    DebrisEmitterOrientationMtx__retail(key, mtx);
}

void DebrisEmiterPos(s32 key, f32 x, f32 y, f32 z)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_pos(key, x, y, z);
        return;
    }
    DebrisEmiterPos__retail(key, x, y, z);
}

void DebrisReflectionOrientation(s32 key, s16 a, s16 b, f32 x, f32 y)
{
    if (!nw_ptlpc_pc_key(key)) { /* mode pc has no bounce shapes */
        DebrisReflectionOrientation__retail(key, a, b, x, y);
    }
}

void DebrisSetTrigger(s32 key, s32 trigger, s32 param, f32 value)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_trigger(key, trigger, param);
        return;
    }
    DebrisSetTrigger__retail(key, trigger, param, value);
}

void DebrisSetGroupID(s32 key, s16 groupid)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_group(key, groupid);
        return;
    }
    DebrisSetGroupID__retail(key, groupid);
}

s32 DebrisFindAllOfType(s32 type, struct nuvec_s **list, s32 max, s32 skip, s32 activeonly)
{
    if (type != -1 && nw_ptlpc_pc_type(type)) {
        return nw_ptlpc_find(type, list, max, skip, activeonly, 0) - skip;
    }
    return DebrisFindAllOfType__retail(type, list, max, skip, activeonly);
}

/* WaterCrunch's punches (concern 99-ptlpc, game/ai.c) set the delay of the emitter they just made. */
void nw_debris_delay(s32 key, s32 frames)
{
    if (nw_ptlpc_pc_key(key)) {
        nw_ptlpc_delay(key, frames);
    } else if (key != -1) {
        debkeydata[key].delay = frames;
    }
}
