/* nu3d/numtl override (port/units.toml): material state kept for the renderer instead of retail's DMA packet. */
#include <stdbool.h>
#include <string.h>

#include "gfx/pcsky.h"
#include "gfx/rndr.h"
#include "nu3d/numtl.h"
#include "nu3d/nustream.h"
#include "nu3d/nutex.h"

extern struct nutexslot_s *tinfo;
#define TexList tinfo
extern int numtl_force_mipmap;
extern int sys_mm_k;
extern int sys_mm_l;
extern struct rndrstream_s *rndrstream_mtl_sort;

_Static_assert(sizeof(NwStateBlock) <= sizeof(((struct numtl_s *)0)->sbdata), "the state block fits sbdata");

/* The PC models' materials (nw_rndr_mtl_pc), by address: each one's fields as its file has them, and the attributes
   the bridge gave the game for them. Kept apart from the material, whose state block NuMtlUpdate clears. */
#define NW_MTL_PCS 8192u /* a power of two; the disc's models have 4,498 materials in all */
#define NW_MTL_PC_GONE ((const struct numtl_s *)(uintptr_t)1)
static struct {
    const struct numtl_s *mtl;
    NwPcMtl look;
    uint32_t attrib[2];
} nw_mtl_pcs[NW_MTL_PCS];

static uint32_t nw_mtl_pc_slot(const struct numtl_s *mtl)
{
    return (uint32_t)(((uintptr_t)mtl >> 4) * 0x9E3779B1u) & (NW_MTL_PCS - 1);
}

void nw_rndr_mtl_pc(struct numtl_s *mtl, const NwPcMtl *look)
{
    uint32_t free = NW_MTL_PCS;
    for (uint32_t n = 0, i = nw_mtl_pc_slot(mtl); n < NW_MTL_PCS; n++, i = (i + 1) & (NW_MTL_PCS - 1)) {
        if (nw_mtl_pcs[i].mtl == mtl) {
            free = i;
            break;
        }
        if (free == NW_MTL_PCS && (!nw_mtl_pcs[i].mtl || nw_mtl_pcs[i].mtl == NW_MTL_PC_GONE)) {
            free = i;
        }
        if (!nw_mtl_pcs[i].mtl) {
            break;
        }
    }
    if (free == NW_MTL_PCS) {
        return; /* full: the material is read from the game's state */
    }
    if (!look) {
        if (nw_mtl_pcs[free].mtl == mtl) {
            nw_mtl_pcs[free].mtl = NW_MTL_PC_GONE;
        }
        return;
    }
    nw_mtl_pcs[free].mtl = mtl;
    nw_mtl_pcs[free].look = *look;
    memcpy(nw_mtl_pcs[free].attrib, &mtl->attrib, sizeof(nw_mtl_pcs[free].attrib));
}

/* The file's fields of a material the game still has as the bridge made it; set false: none, or changed. */
static NwPcMtl nw_mtl_pc_of(const struct numtl_s *mtl, const uint32_t attrib[2])
{
    for (uint32_t n = 0, i = nw_mtl_pc_slot(mtl); n < NW_MTL_PCS && nw_mtl_pcs[i].mtl; n++, i = (i + 1) & (NW_MTL_PCS - 1)) {
        if (nw_mtl_pcs[i].mtl == mtl) {
            NwPcMtl look = nw_mtl_pcs[i].look;
            look.set = memcmp(attrib, nw_mtl_pcs[i].attrib, 2 * sizeof(uint32_t)) == 0;
            return look;
        }
    }
    return (NwPcMtl){ 0 };
}

/* keep leaves the VU 0x14-0x15 words (NuMtlAnimate's offset); the row is zeroed either way, as retail's STROW. */
int CreateStateBlock(struct numtl_s *mtl, int keep)
{
    NwStateBlock *sb = (NwStateBlock *)mtl->sbdata;
    uint32_t attrib[2];
    memcpy(attrib, &mtl->attrib, sizeof(attrib));
    int k = numtl_force_mipmap ? sys_mm_k : mtl->K;
    int l = numtl_force_mipmap ? sys_mm_l : mtl->L;
    uint32_t levels = mtl->tid > 0 ? TexList[mtl->tid - 1].ps2tex.mipcount : 0;
    sb->gs = nw_mtl_state(attrib, (int16_t)k, (uint8_t)l, levels);
    sb->pc = nw_mtl_pc_of(mtl, attrib);
    sb->diffuse[0] = mtl->diffuse.r * 128.0f;
    sb->diffuse[1] = mtl->diffuse.g * 128.0f;
    sb->diffuse[2] = mtl->diffuse.b * 128.0f;
    sb->diffuse[3] = mtl->alpha * 128.0f;
    if (!keep) {
        memset(sb->vuattr, 0, 8 * sizeof(uint32_t));
    }
    memset(sb->vuattr + 8, 0, 5 * sizeof(uint32_t));
    mtl->vuattr.u32 = sb->vuattr;
    return 1;
}

const NwStateBlock *nw_rndr_state(const struct numtl_s *mtl)
{
    return (const NwStateBlock *)mtl->sbdata;
}

/* The port's per-material fades and effects (port/opening.c), keyed by the material's address. Each holds only while
   it is set again (the opening does every frame it draws them): NW_MTL_HOLD frames after that it goes, so a scene
   freed and another allocated at the same addresses (a load, a level, the warp room) never inherits them. */
#define NW_MTL_HOLD 2u
static uint32_t nw_mtl_frame; /* the frames the renderer has snapped (nw_rndr_mtl_frame) */

void nw_rndr_mtl_frame(void)
{
    nw_mtl_frame++;
}

static struct {
    const struct numtl_s *mtl;
    float fx[NW_MTL_FX_LEN];
    uint32_t set;
} nw_mtl_fxs[48];

void nw_rndr_mtl_fx(struct numtl_s *mtl, const float fx[NW_MTL_FX_LEN])
{
    int slot = -1;
    for (int i = 0; i < 48; i++) {
        if (nw_mtl_fxs[i].mtl == mtl) {
            slot = i;
            break;
        }
        if ((!nw_mtl_fxs[i].mtl || nw_mtl_frame - nw_mtl_fxs[i].set > NW_MTL_HOLD) && slot < 0) {
            slot = i;
        }
    }
    if (slot < 0) {
        return;
    }
    nw_mtl_fxs[slot].mtl = fx ? mtl : NULL;
    nw_mtl_fxs[slot].set = nw_mtl_frame;
    if (fx) {
        memcpy(nw_mtl_fxs[slot].fx, fx, sizeof(nw_mtl_fxs[slot].fx));
    }
}

void nw_rndr_mtl_fx_of(const struct numtl_s *mtl, float fx[NW_MTL_FX_LEN])
{
    for (int i = 0; i < 48; i++) {
        if (nw_mtl_fxs[i].mtl == mtl) {
            if (nw_mtl_frame - nw_mtl_fxs[i].set > NW_MTL_HOLD) {
                nw_mtl_fxs[i].mtl = NULL; /* not set again: gone */
                break;
            }
            memcpy(fx, nw_mtl_fxs[i].fx, sizeof(nw_mtl_fxs[i].fx));
            return;
        }
    }
    memset(fx, 0, NW_MTL_FX_LEN * sizeof(float));
}

/* Where the first material that blends has something to draw (or past them all) the scene's opaque part ends: the
   fog's place when it is staged (gfx/pcsky.h). */
void NuMtlBuildRenderList(void)
{
    bool stage = nw_pcfog_layers();
    for (struct numtl_s *mtl = NuMtlIterate(1); mtl; mtl = mtl->snext) {
        if (stage && mtl->attrib.alpha && mtl->rs.t_base.voidptr) {
            nw_rndr_pc_fog_stage(rndrstream_mtl_sort);
            stage = false;
        }
        nw_rndr_splice(rndrstream_mtl_sort, &mtl->rs);
        NuRndrStreamResetStream(&mtl->rs, 1);
        mtl->rs.mtl = mtl;
    }
    if (stage) {
        nw_rndr_pc_fog_stage(rndrstream_mtl_sort);
    }
}
