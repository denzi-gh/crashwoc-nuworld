/* .gsc loader override: host records beside the buffer, which still advances by each carved record's PS2 size. */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "gfx/packet.h"
#include "gfx/rndr.h"
#include "gfx/scenepc.h"
#include "game/visidat.retail.h"
#include "nu3d/nugscn.retail.h"
#include "nw_convert.h"
#include "port/cloudscn.h"
#include "platform/log.h"
#include "port/gscnpc_bridge.h"
#include "port/heap.h"
#include "port/nuanim.h"
#include "port/nutexanm.h"
#include "port/nugscn.h"
#include "port/nw_newlib.h"
#include "port/silhouette.h"
#include "port/xfile.h"

#define nugscn_srcfile "..\\nu2crash.ps2\\nu3d\\nugscn.c"
#define NW_GSCN_VERSION 6 /* scene_version */

struct nugscnload_s {
    int size;
    char *filebuffer;
    char **buffer;
    char *bufferend;
    char *filename;
    NUGSCNPC_s *pc; /* a level's PC scene standing in for its .GSC (NUWORLD_SCENEPC on, src/port/gscnpc_bridge.c) */
};

/* Declared by no header. */
int NuFileLoadBuffer(char *filename, void *mem, int buffsize);
int NuFileLoadBuffer(char *filename, void *mem, int buffsize);
int NuFileRead(int fh, void *data, int size);
int NuFileReadInt(int fh);
float NuFileReadFloat(int fh);
int NuFileSeek(int fh, int offset, int origin);
int NuFileBeginBlkRead(int fh, int id);
void NuFileEndBlkRead(int fh);
int NuMemFileOpen(char *start, int size, int mode);
void NuMemFileClose(int fh);
void *NuMemFileAddr(int fh);
int NuMemFileSeek(int fh, int offset, int origin);
void timeUserReset(void);
void NuDisableVBlank(void);
void NuEnableVBlank(void);
void NuRndrSplineSearch(void *scene);
extern NuMtlReadEventFunc NuMtlReadEvent;
extern int nugscn_mtlupdate_enabled;
extern int in_protected_bit;

static char **buffer_freeptr;
static char *buffer_tmpptr;   /* the buffer's end (no temp workspace) */
static struct nugscn_s *gscene;
static struct nugscnload_s gsc_load_context;
static NwHeapSide *gscene_side;

static void *GScnBufferAlloc(size_t size, size_t align)
{
    char *ptr = (char *)(((uintptr_t)*buffer_freeptr + align - 1) & ~(uintptr_t)(align - 1));
    if (ptr < buffer_tmpptr && size < (size_t)(buffer_tmpptr - ptr)) {
        *buffer_freeptr = ptr + size;
        return ptr;
    }
    NuErrorProlog(nugscn_srcfile, 0x184)("NuGScnBufferAllocAligned failed, scene buffer overrun. ");
    return 0;
}

static const char *nw_gscn_lo, *nw_gscn_hi;

/* Fatal for a count or offset outside the scene file (a damaged or modded file). */
static void *nw_gscn_in(const void *p, long long n, size_t each)
{
    const char *at = p;
    if (n < 0 || at < nw_gscn_lo || at > nw_gscn_hi || (unsigned long long)n > (size_t)(nw_gscn_hi - at) / each) {
        NuErrorProlog(nugscn_srcfile, 0xB95)("\"%s\": %lld records past the file's end", gsc_load_context.filename, n);
    }
    return (void *)p;
}

static int nw_gscn_ix(long long ix, int count)
{
    if (ix < 0 || ix >= count) {
        NuErrorProlog(nugscn_srcfile, 0xB95)("\"%s\": index %lld of %d", gsc_load_context.filename, ix, count);
    }
    return (int)ix;
}

/* Advances the buffer by ps2size and returns size bytes of host records beside it. */
static void *nw_gscn_new(size_t ps2size, size_t size, size_t align)
{
    return nw_heap_side_at(gscene_side, size, align, GScnBufferAlloc(ps2size, 4));
}

#define NW_GSCN_NEW(tag, n) \
    ((struct tag *)nw_gscn_new((size_t)(n) * sizeof(nw_ps2_##tag), (size_t)(n) * sizeof(struct tag), \
                               _Alignof(struct tag)))

/* Pointers are 4 bytes on the EE. */
#define NW_GSCN_PTRS(type, n) \
    ((type **)nw_gscn_new((size_t)(n) * sizeof(uint32_t), (size_t)(n) * sizeof(type *), _Alignof(type *)))

/* Host copies of records retail fixes in place in the file, at at. */
#define NW_GSCN_COPY(type, n, at) \
    ((type *)nw_heap_side_at(gscene_side, (size_t)(n) * sizeof(type), _Alignof(type), (at)))

/* RELOCATE: a self-relative pointer of the file image, NULL for 0. */
static char *nw_gscn_rel(char *field)
{
    int32_t off;
    memcpy(&off, field, 4);
    return off ? field + off : 0;
}

/* Owned by the scene's heap range. */
static void *nw_gscn_gpu_add(void *obj, bool ok, NwGpuOp upload, NwGpuOp free)
{
    if (!ok) {
        NuErrorProlog(nugscn_srcfile, 0xB95)("\"%s\": %s", gsc_load_context.filename, SDL_GetError());
    }
    nw_heap_side_gpu(gscene_side, free, obj);
    nw_gpu_queue(upload, obj);
    return obj;
}

static NwGpuMesh *nw_gscn_mesh(void *stream, int size, bool ot)
{
    NwGpuMesh *mesh = SDL_calloc(1, sizeof(*mesh));
    bool ok = mesh && (ot ? nw_vif_otbatch(&mesh->mesh, stream, (size_t)size)
                          : nw_vif_decode(&mesh->mesh, stream, (size_t)size));
    return nw_gscn_gpu_add(mesh, ok, NW_GPU_UPLOAD_MESH, NW_GPU_FREE_MESH);
}

static NwGpuSprites *nw_gscn_sprites(void *stream, int size)
{
    NwGpuSprites *sprites = SDL_calloc(1, sizeof(*sprites));
    bool ok = sprites && nw_vif_sprites(&sprites->sprites, stream, (size_t)size);
    return nw_gscn_gpu_add(sprites, ok, NW_GPU_UPLOAD_SPRITES, NW_GPU_FREE_SPRITES);
}

/* nu3d/nucvtgeo (port/units.toml override): a geom's mesh is its scene's or its hgobj's, freed with them. */
void NuPs2DestroyRenderStream(struct nugobj_s *gobj)
{
    (void)gobj;
}

void nw_gscn_remove(struct nugscn_s *scene)
{
    nw_texanim_release_list(&scene->texanims);
    NuGScnRemove(scene);
    for (int i = 0; i < scene->numtid; i++) {
        nw_rndr_texture_free(scene->tids[i]);
    }
    nw_heap_release(scene);
}

struct nugscn_s *NuGScnLoadFix(void);

/* The animation library on the anim v1 walk: self-relative pointers, node_names keeps its file value. */
static char *nw_gscn_anim_at(NwAnimFile *f, char *field, size_t size)
{
    (void)f, (void)size;
    return nw_gscn_rel(field);
}

static void *nw_gscn_anim_new(NwAnimFile *f, size_t size, size_t align, const void *ps2)
{
    (void)f;
    return nw_heap_side_at(gscene_side, size, align, ps2);
}

void ReadAnimationLibrary(int fh)
{
    NwAnimFile file = { nw_gscn_anim_at, nw_gscn_anim_new, 0 };
    int count = NuFileReadInt(fh);
    NuFileReadInt(fh);
    char *table = NuMemFileAddr(fh);
    gscene->instanimdata = NW_GSCN_COPY(struct nuanimdata_s *, count, table);
    for (int i = 0; i < count; i++) {
        char *p = nw_gscn_rel(table + 4 * i);
        gscene->instanimdata[i] = p ? nw_anim_data(&file, p) : 0;
    }
}

int NuGScnLoad(char **buffer, char *bufend, char *filename)
{
    buffer_freeptr = buffer;
    buffer_tmpptr = bufend;
    gsc_load_context.pc = NULL;
    if (nw_gsp_mode() == NW_GSP_ON) {
        NUGSCNPC_s *pc = nw_gsp_read(filename);
        if (pc) {
            gsc_load_context = (struct nugscnload_s){ 1, NULL, buffer, bufend, filename, pc };
            return 1;
        }
    }
    char *filebuf = (char *)(((uintptr_t)*buffer_freeptr + 0x7F) & ~(uintptr_t)0x7F);
    if (filebuf < buffer_tmpptr) {
        *buffer_freeptr = filebuf;
    } else {
        NuErrorProlog(nugscn_srcfile, 0x184)("NuGScnBufferAllocAligned failed, scene buffer overrun. ");
        filebuf = 0;
    }
    int size = NuFileLoadBuffer(filename, filebuf, (int)(bufend - *buffer));
    gsc_load_context.size = size;
    gsc_load_context.filebuffer = filebuf;
    gsc_load_context.buffer = buffer;
    gsc_load_context.bufferend = bufend;
    gsc_load_context.filename = filename;
    return size;
}

void ReadTextureSet(int fh)
{
    int ntex = NuFileReadInt(fh);
    NuFileReadInt(fh);
    gscene->tids = GScnBufferAlloc((size_t)ntex * sizeof(int), 4);
    memset(gscene->tids, 0, ntex * sizeof(int));
    gscene->numtid = ntex;
    for (int i = 0; i < ntex; i++) {
        int size = NuFileReadInt(fh);
        int skip = NuFileReadInt(fh);
        if (skip == 0) {
            NuFileReadInt(fh);
            NuFileReadInt(fh);
        } else {
            NuFileSeek(fh, skip, 1);
        }
        void *data = NuMemFileAddr(fh);
        NuMemFileSeek(fh, size, 1);
        gscene->tids[i] = NuTexCreateNative(data);
    }
}

void ReadMaterialSet(int fh)
{
    int nmtls = NuFileReadInt(fh);
    NuFileReadInt(fh);
    gscene->mtls = NW_GSCN_PTRS(struct numtl_s, nmtls);
    gscene->nummtl = nmtls;
    for (int i = 0; i < nmtls; i++) {
        struct numtl_s *mtl = NW_GSCN_COPY(struct numtl_s, 1, NuMemFileAddr(fh));
        NW_FILE_X(numtl_s, mtl, NuMemFileAddr(fh));
        NuMemFileSeek(fh, sizeof(nw_ps2_numtl_s), 1);
        gscene->mtls[i] = mtl;
        if (mtl->tid == -1) {
            mtl->tid = 0;
        } else {
            mtl->tid = gscene->tids[nw_gscn_ix(mtl->tid, gscene->numtid)];
        }
        if (NW_FILE_IX(mtl->next) == -1) {
            mtl->next = 0;
        }
        struct numtl_s *next = mtl->next;
        if (nugscn_mtlupdate_enabled) {
            NuDisableVBlank();
            in_protected_bit = 1;
            NuMtlAdd(mtl);
            mtl->next = next;
            if (!NuMtlReadEvent(mtl)) {
                NuMtlUpdate(mtl);
            }
            in_protected_bit = 0;
            NuEnableVBlank();
        }
    }
    for (int i = 0; i < nmtls; i++) {
        struct numtl_s *mtl = gscene->mtls[i];
        unsigned int ix = (unsigned int)(uintptr_t)mtl->next;
        if (ix == 0xFFFFFFFF) {
            mtl->next = 0;
        } else if (ix >= 1 && ix <= 0xFFFF) {
            mtl->next = gscene->mtls[nw_gscn_ix((long long)ix - 1, nmtls)];
        }
    }
}

#define DIST2(dx, dy, dz) ((dx) * (dx) + (dy) * (dy) + (dz) * (dz))
#define KEEP_MAX(dst, val) ((dst) = ((val) < (dst)) ? (dst) : (val))


void nw_gscn_gobj_bounds(struct nugobj_s *gobj)
{
    gobj->cntr.x = (gobj->min.x + gobj->max.x) * 0.5f;
    gobj->cntr.y = (gobj->min.y + gobj->max.y) * 0.5f;
    gobj->cntr.z = (gobj->min.z + gobj->max.z) * 0.5f;
    gobj->r2 = DIST2(gobj->min.x, gobj->min.y, gobj->min.z);
    KEEP_MAX(gobj->r2, DIST2(gobj->max.x, gobj->min.y, gobj->min.z));
    KEEP_MAX(gobj->r2, DIST2(gobj->min.x, gobj->max.y, gobj->min.z));
    KEEP_MAX(gobj->r2, DIST2(gobj->max.x, gobj->max.y, gobj->min.z));
    KEEP_MAX(gobj->r2, DIST2(gobj->min.x, gobj->min.y, gobj->max.z));
    KEEP_MAX(gobj->r2, DIST2(gobj->max.x, gobj->min.y, gobj->max.z));
    KEEP_MAX(gobj->r2, DIST2(gobj->min.x, gobj->max.y, gobj->max.z));
    KEEP_MAX(gobj->r2, DIST2(gobj->max.x, gobj->max.y, gobj->max.z));
    gobj->r = sqrt(gobj->r); /* retail: r stays 0 */
    float lx = gobj->min.x - gobj->cntr.x, ly = gobj->min.y - gobj->cntr.y, lz = gobj->min.z - gobj->cntr.z;
    float hx = gobj->max.x - gobj->cntr.x, hy = gobj->max.y - gobj->cntr.y, hz = gobj->max.z - gobj->cntr.z;
    gobj->cntr_r2 = DIST2(lx, ly, lz);
    KEEP_MAX(gobj->cntr_r2, DIST2(hx, ly, lz));
    KEEP_MAX(gobj->cntr_r2, DIST2(lx, hy, lz));
    KEEP_MAX(gobj->cntr_r2, DIST2(hx, hy, lz));
    KEEP_MAX(gobj->cntr_r2, DIST2(lx, ly, hz));
    KEEP_MAX(gobj->cntr_r2, DIST2(hx, ly, hz));
    KEEP_MAX(gobj->cntr_r2, DIST2(lx, hy, hz));
    KEEP_MAX(gobj->cntr_r2, DIST2(hx, hy, hz));
    gobj->cntr_r = sqrt(gobj->cntr_r2);
}

void ReadObjSet(int fh)
{
    struct nuvec_s origin;
    memset(&origin, 0, sizeof(origin));
    int ngobjs = NuFileReadInt(fh);
    int colourref = NuFileReadInt(fh);
    gscene->gobjs = NW_GSCN_PTRS(struct nugobj_s, ngobjs);
    gscene->numgobj = ngobjs;
    for (int i = 0; i < ngobjs; i++) {
        int nsub = NuFileReadInt(fh);
        NuFileReadInt(fh);
        NuFileReadInt(fh);
        NuFileReadInt(fh);
        /* one host record even for none: the fields below are written either way */
        struct nugobj_s *gobj = nw_gscn_new((size_t)nsub * sizeof(nw_ps2_nugobj_s),
                                            (size_t)(nsub > 0 ? nsub : 1) * sizeof(struct nugobj_s),
                                            _Alignof(struct nugobj_s));
        gscene->gobjs[i] = gobj;
        gobj->ngobjs = nsub;
        for (int j = 0; j < nsub; j++) {
            int count, size;
            switch (gobj->type = NuFileReadInt(fh)) {
            case 0: {
                count = NuFileReadInt(fh);
                NuFileRead(fh, &gobj->origin, sizeof(struct nuvec_s));
                struct nugeom_s *geom = NW_GSCN_NEW(nugeom_s, count);
                int tricount = NuFileReadInt(fh);
                NuFileReadInt(fh);
                NuFileReadInt(fh);
                gobj->geom = geom;
                for (int k = 0; k < count; k++, geom++) {
                    if (k != count - 1) {
                        geom->next = geom + 1;
                    }
                    NuFileReadInt(fh);
                    int skip = NuFileReadInt(fh);
                    geom->mtl = gscene->mtls[nw_gscn_ix(NuFileReadInt(fh), gscene->nummtl)];
                    NuMemFileSeek(fh, skip, 1);
                    size = NuFileReadInt(fh);
                    if (size & 0xF) {
                        NuErrorProlog(nugscn_srcfile, 0xB95)("invalid qwc");
                    }
                    nw_gscn_in(NuMemFileAddr(fh), size, 1);
                    /* No in-place block->data = block->qw: a host pointer does not fit the 32-bit field. */
                    if (geom->mtl->attrib.ot == 1) {
                        geom->tristream = NuMemFileAddr(fh);
                    }
                    nw_heap_side_hole(gscene_side, NuMemFileAddr(fh), (size_t)size, "geometry DMA chain");
                    geom->dmastream = nw_gscn_mesh(NuMemFileAddr(fh), size, geom->tristream != NULL);
                    NuMemFileSeek(fh, size, 1);
                }
                gobj->tricount = tricount;
                break;
            }
            case 1: {
                count = NuFileReadInt(fh);
                NuFileReadInt(fh);
                NuFileReadInt(fh);
                gobj->origin = origin;
                struct nufaceongeom_s *fgeom = NW_GSCN_NEW(nufaceongeom_s, count);
                gobj->faceon_geom = fgeom;
                for (int k = 0; k < count; k++, fgeom++) {
                    if (k != count - 1) {
                        fgeom->next = fgeom + 1;
                    }
                    fgeom->mtl = gscene->mtls[nw_gscn_ix(NuFileReadInt(fh), gscene->nummtl)];
                    fgeom->faceon_type = NuFileReadInt(fh);
                    fgeom->faceon_radius = NuFileReadFloat(fh);
                    size = NuFileReadInt(fh);
                    nw_gscn_in(NuMemFileAddr(fh), size, 1);
                    nw_heap_side_hole(gscene_side, NuMemFileAddr(fh), (size_t)size, "face-on DMA chain");
                    fgeom->dmastream = nw_gscn_sprites(NuMemFileAddr(fh), size);
                    NuMemFileSeek(fh, size, 1);
                }
                break;
            }
            default:
                NuErrorProlog(nugscn_srcfile, 0xBD2)("Unknown geom type");
                break;
            }
            NuFileRead(fh, &gobj->min, sizeof(struct nuvec_s));
            NuFileRead(fh, &gobj->max, sizeof(struct nuvec_s));
            NuFileReadInt(fh);
            NuFileReadInt(fh);
            nw_gscn_gobj_bounds(gobj);
            gobj++;
        }
        gscene->gobjs[i]->blend = 0;
        gscene->gobjs[i]->faceon_blend = 0;
        if (colourref == 1) {
            gscene->gobjs[i]->tricount = NuFileReadInt(fh);
            NuFileReadInt(fh);
            NuFileReadInt(fh);
            NuFileReadInt(fh);
            /* Retail's colour references feed NuGobjColourBlendGobj, which nothing reaches; no retail scene has any. */
            if (gscene->gobjs[i]->tricount != 0) {
                gscene->gobjs[i]->blend = NuMemFileAddr(fh);
                NuMemFileSeek(fh, gscene->gobjs[i]->tricount, 1);
            }
        }
    }
}

void ReadTexAnimSet(int fh)
{
    gscene->numtexanims = NuFileReadInt(fh);
    NuFileReadInt(fh);
    char *src = nw_gscn_in(NuMemFileAddr(fh), gscene->numtexanims, sizeof(nw_ps2_nutexanim_s));
    NuMemFileSeek(fh, gscene->numtexanims * sizeof(nw_ps2_nutexanim_s), 1);
    NuFileReadInt(fh);
    short *tidtab = NuMemFileAddr(fh);
    gscene->texanims = NW_GSCN_COPY(struct nutexanim_s, gscene->numtexanims, src);

    for (int i = 0; i < gscene->numtexanims; i++) {
        struct nutexanim_s *tex = &gscene->texanims[i];
        NW_FILE_X(nutexanim_s, tex, src + i * sizeof(nw_ps2_nutexanim_s));
        tex->succ = 0;
        tex->prev = 0;
        tex->tids = nw_gscn_in(tidtab + NW_FILE_IX(tex->tids), tex->numtids, sizeof(short));
        for (int j = 0; j < tex->numtids; j++) {
            tex->tids[j] = gscene->tids[nw_gscn_ix(tex->tids[j], gscene->numtid)];
        }
        tex->ntaname = gscene->nametable + NW_FILE_IX(tex->ntaname);
        char *scriptname = nw_gscn_in(gscene->nametable + NW_FILE_IX(tex->scriptname), 1, 1);
        tex->scriptname = scriptname;
        tex->mtl = gscene->mtls[nw_gscn_ix(NW_FILE_IX(tex->mtl), gscene->nummtl)];
        tex->dynalloc = 0;
        struct nutexanimprog_s *prog = NuTexAnimProgFind(scriptname);
        union variptr_u buff;
        buff.voidptr = NW_GSCN_COPY(struct nutexanimenv_s, 1,
                                    (char *)(((uintptr_t)*buffer_freeptr + 0xF) & ~(uintptr_t)0xF));
        tex->env = NuTexAnimEnvCreate(&buff, tex->mtl, tex->tids, prog);
        GScnBufferAlloc(sizeof(nw_ps2_nutexanimenv_s), 0x10);
    }

    for (int i = 0; i < gscene->numtexanims - 1; i++) {
        gscene->texanims[i].succ = &gscene->texanims[i] + 1;
        gscene->texanims[i + 1].prev = &gscene->texanims[i];
    }
    if (!nw_texanim_own_list(gscene_side, &gscene->texanims))
        NuErrorProlog(nugscn_srcfile, 0xB95)("%s: %s", gsc_load_context.filename, nw_texanim_error()->message);
    NuTexAnimAddList(gscene->texanims);
}

void NuSceneReAssignTexAnims(struct nutexanim_s *anims, int count)
{
    for (int i = 0; anims && i < count; i++)
        if (!nw_texanim_bind(&anims[i], NuTexAnimProgFind(anims[i].scriptname)))
            NuErrorProlog(nugscn_srcfile, 0xB95)("%s", nw_texanim_error()->message);
}

/* Read in place instead of retail's temp copy. */
void ReadSplineSet(int fh)
{
    gscene->numsplines = NuFileReadInt(fh);
    int size = NuFileReadInt(fh);
    gscene->splines = NW_GSCN_NEW(nugspline_s, gscene->numsplines);
    char *data = NuMemFileAddr(fh);
    NuMemFileSeek(fh, size, 1);
    for (int i = 0; i < gscene->numsplines; i++) {
        struct nugspline_s *spline = &gscene->splines[i];
        unsigned short len;
        int name;
        memcpy(&len, data, sizeof(len));
        memcpy(&name, data + 4, sizeof(name));
        data += 8;
        spline->len = len;
        spline->name = gscene->nametable + name;
        spline->ptsize = FindSplinePtSize(spline->name);
        spline->pts = GScnBufferAlloc((size_t)spline->ptsize * spline->len, 4);
        char *pts = spline->pts;
        for (int j = 0; j < spline->len; j++) {
            memcpy(pts, data, sizeof(struct nuvec_s));
            data += sizeof(struct nuvec_s);
            pts += spline->ptsize;
        }
    }
}

/* The loader's records for the bridge: beside the scene's heap range, which advances by the PS2 sizes. */
static void *nw_gsp_record(void *user, size_t ps2size, size_t size, size_t align)
{
    (void)user;
    void *rec = nw_gscn_new(ps2size, size, align);
    if (rec) {
        memset(rec, 0, size);
    }
    return rec;
}

static void *nw_gsp_bytes(void *user, size_t size, size_t align)
{
    (void)user;
    void *bytes = GScnBufferAlloc(size, align);
    if (bytes) {
        memset(bytes, 0, size);
    }
    return bytes;
}

/* A PC scene's materials join the game's material list as a .GSC's do (ReadMaterialSet): drawn in its order, given
   to the game's effects (fxid), animated (NuMtlAnimate), removed with the scene. */
static void nw_gscn_add_materials(struct nugscn_s *scene)
{
    if (!nugscn_mtlupdate_enabled) {
        return;
    }
    for (int i = 0; i < scene->nummtl; i++) {
        struct numtl_s *mtl = scene->mtls[i];
        struct numtl_s *next = mtl->next;
        NuDisableVBlank();
        in_protected_bit = 1;
        NuMtlAdd(mtl);
        mtl->next = next;
        if (!NuMtlReadEvent(mtl)) {
            NuMtlUpdate(mtl);
        }
        in_protected_bit = 0;
        NuEnableVBlank();
    }
}

/* The scene's textures as retail numbers them (ReadTextureSet), slots without pixels (the PC renderer holds them), and
   each material's tid from them: the game's material order sorts by tid (NuMtlAdd), and NuGScnRemove frees them. */
static void nw_gscn_reserve_textures(struct nugscn_s *scene, const NUGSCNPC_s *pc)
{
    scene->tids = nw_gsp_bytes(NULL, (size_t)pc->texture_count * sizeof(int) + 4, 4);
    scene->numtid = scene->tids ? (int)pc->texture_count : 0;
    for (int i = 0; i < scene->numtid; i++) {
        scene->tids[i] = nw_texture_reserve((int)pc->textures[i].width, (int)pc->textures[i].height);
    }
    for (int i = 0; i < scene->nummtl && i < (int)pc->material_count; i++) {
        uint32_t base = pc->materials[i].tex[NUGSCNPC_TEX_BASE];
        scene->mtls[i]->tid = base < (uint32_t)scene->numtid ? scene->tids[base] : 0;
    }
}

/* A PC scene's texture animations (TXAN, TXAF) as ReadTexAnimSet makes a .GSC's: each on its material, its frames
   the scene's textures by their game numbers, its program the ATS script of that name; listed for NuTexAnimAddList
   and owned by the scene's heap range. */
static void nw_gscn_texanims_pc(struct nugscn_s *scene, const NUGSCNPC_s *pc)
{
    uint32_t count = scene->tids ? pc->texanim_count : 0;
    scene->numtexanims = 0;
    /* Host records beside the scene buffer, owned by the scene's heap range, as ReadTexAnimSet's (NW_GSCN_COPY): the
       buffer itself is overwritten by the next loads before a range the game never removes (STUFF's) is freed. */
    scene->texanims = count ? NW_GSCN_NEW(nutexanim_s, count) : NULL;
    if (!scene->texanims) {
        return;
    }
    memset(scene->texanims, 0, count * sizeof(*scene->texanims));
    for (uint32_t i = 0; i < count; i++) {
        const NUGSCNPCTEXANIM_s *src = &pc->texanims[i];
        struct nutexanim_s *tex = &scene->texanims[i];
        tex->numtids = (short)src->frames;
        tex->tids = nw_gscn_new(src->frames * sizeof(short) + 2, src->frames * sizeof(short) + 2, 4);
        for (uint32_t j = 0; tex->tids && j < src->frames; j++) {
            uint32_t k = pc->frame_textures[src->first + j];
            tex->tids[j] = (short)(k < (uint32_t)scene->numtid ? scene->tids[k] : 0);
        }
        tex->mtl = src->material < (uint32_t)scene->nummtl ? scene->mtls[src->material] : NULL;
        tex->ntaname = (char *)(src->name ? src->name : "");
        tex->scriptname = (char *)src->script;
        union variptr_u buff;
        buff.voidptr = nw_gscn_new(sizeof(nw_ps2_nutexanimenv_s), sizeof(struct nutexanimenv_s), 16);
        if (buff.voidptr) {
            memset(buff.voidptr, 0, sizeof(struct nutexanimenv_s));
        }
        if (!tex->tids || !tex->mtl || !buff.voidptr) {
            NuErrorProlog(nugscn_srcfile, 0xB95)("\"%s\": texture animation %u: no memory or no material",
                                                 gsc_load_context.filename, i);
            return;
        }
        /* a missing script leaves the animation still, as ReadTexAnimSet does for a .GSC (logos' "fade") */
        tex->env = NuTexAnimEnvCreate(&buff, tex->mtl, tex->tids, NuTexAnimProgFind(tex->scriptname));
        if (i) {
            tex->prev = tex - 1;
            tex[-1].succ = tex;
        }
    }
    scene->numtexanims = (int)count;
    nw_log_info(NW_LOG_LOAD, "gsp: %s: %u texture animations", gsc_load_context.filename, count);
    if (!nw_texanim_own_list(gscene_side, &scene->texanims)) {
        NuErrorProlog(nugscn_srcfile, 0xB95)("%s: %s", gsc_load_context.filename, nw_texanim_error()->message);
    }
    NuTexAnimAddList(scene->texanims);
}

/* A level's PC scene: the records the game reads made by the bridge; the PC scene lives as long as they do. */
static struct nugscn_s *nw_gscn_load_pc(NUGSCNPC_s *pc)
{
    char **buffer = gsc_load_context.buffer;
    char *lo = (char *)(((uintptr_t)*buffer + 0xF) & ~(uintptr_t)0xF);
    gscene_side = nw_heap_side();
    NwGspAlloc alloc = { nw_gsp_record, nw_gsp_bytes, NULL };
    struct nugscn_s *scene = nw_gsp_build(pc, &alloc);
    if (scene) {
        nw_gscn_reserve_textures(scene, pc);
        nw_gscn_texanims_pc(scene, pc);
    }
    *buffer = (char *)(((uintptr_t)*buffer + 0xF) & ~(uintptr_t)0xF);
    if (!scene) {
        NuGScnPCFree(pc);
        NuErrorProlog(nugscn_srcfile, 0xF00)("\"%s\": its PC scene could not be made", gsc_load_context.filename);
        return 0;
    }
    nw_heap_side_own(gscene_side, lo, *buffer);
    NwGpuScenePC *gpu = nw_scenepc_create(pc, scene->tids);
    if (gpu) {
        nw_heap_side_gpu(gscene_side, NW_GPU_FREE_SCENEPC, gpu);
        nw_gpu_queue(NW_GPU_UPLOAD_SCENEPC, gpu);
    } else {
        nw_log_warn(NW_LOG_LOAD, "gsp: %s: no memory for the renderer's copy: the scene is not drawn",
                    gsc_load_context.filename);
    }
    nw_gsp_register(scene, pc, gpu);
    nw_heap_side_cleanup(gscene_side, nw_gsp_unregister, pc);
    nw_gscn_add_materials(scene);
    NuRndrSplineSearch(scene);
    nw_log_info(NW_LOG_LOAD, "gsp: %s: %d instances, %d objects, %d specials, %d splines from the PC scene",
                gsc_load_context.filename, scene->numinstance, scene->numgobj, scene->numspecial, scene->numsplines);
    return scene;
}

struct nugscn_s *NuGScnLoadFix(void)
{
    gscene = 0;
    timeUserReset();
    if (gsc_load_context.pc) {
        NUGSCNPC_s *pc = gsc_load_context.pc;
        gsc_load_context.pc = NULL;
        return nw_gscn_load_pc(pc);
    }
    int size = gsc_load_context.size;
    char **buffer = gsc_load_context.buffer;
    char *filename = gsc_load_context.filename;
    if (size > 0) {
        char *data = GScnBufferAlloc(size, 0x10);
        if (data == 0) {
            NuErrorProlog(nugscn_srcfile, 0xF00)("GSC File too large, \"%s\" ", filename);
        }
        gscene_side = nw_heap_side();
        nw_heap_side_own(gscene_side, data, data + size);
        nw_gscn_lo = data;
        nw_gscn_hi = data + size;
        gscene = NW_GSCN_NEW(nugscn_s, 1);
        if (gscene != 0) {
            int fh = NuMemFileOpen(data, size, 0);
            if (fh != 0) {
                NuFileBeginBlkRead(fh, 0x3032554E);
                int version = NuFileReadInt(fh);
                NuFileReadInt(fh);
                if (version < NW_GSCN_VERSION) {
                    NuErrorProlog(nugscn_srcfile, 0xF0C)("GSC File out of date - need newer \"%s\" file", filename);
                }
                if (version > NW_GSCN_VERSION) {
                    NuErrorProlog(nugscn_srcfile, 0xF0F)("Loader out of date - need newer 3D");
                }
                int blk;
                while ((blk = NuFileBeginBlkRead(fh, 0)) != 0) {
                    DbgBlkType(blk);
                    switch (blk) {
                    case 0x32545354:
                    case 0x30545354:
                        ReadTextureSet(fh);
                        break;
                    case 0x3230534D:
                    case 0x3030534D:
                        ReadMaterialSet(fh);
                        break;
                    case 0x304A424F:
                        ReadObjSet(fh);
                        break;
                    case 0x54534E49: {
                        gscene->numinstance = NuFileReadInt(fh);
                        NuFileReadInt(fh);
                        char *src = nw_gscn_in(NuMemFileAddr(fh), gscene->numinstance, sizeof(nw_ps2_nuinstance_s));
                        NuMemFileSeek(fh, gscene->numinstance * sizeof(nw_ps2_nuinstance_s), 1);
                        gscene->instances = NW_GSCN_COPY(struct nuinstance_s, gscene->numinstance, src);
                        for (int i = 0; i < gscene->numinstance; i++) {
                            NW_FILE_X(nuinstance_s, &gscene->instances[i], src + i * sizeof(nw_ps2_nuinstance_s));
                            gscene->instances[i].flags.visitest = -1; /* the signed 1-bit field's set bit */
                        }
                        break;
                    }
                    case 0x4C42544E: {
                        int count = NuFileReadInt(fh);
                        gscene->nametable = nw_gscn_in(NuMemFileAddr(fh), count, 1);
                        NuMemFileSeek(fh, count, 1);
                        for (int j = 0; j < count; j++) {
                            char c = gscene->nametable[j];
                            gscene->nametable[j] = c >= 'A' && c <= 'Z' ? c + 0x20 : c;
                        }
                        break;
                    }
                    case 0x43455053: {
                        gscene->numspecial = NuFileReadInt(fh);
                        NuFileReadInt(fh);
                        char *src = nw_gscn_in(NuMemFileAddr(fh), gscene->numspecial, sizeof(nw_ps2_nuspecial_s));
                        NuMemFileSeek(fh, gscene->numspecial * sizeof(nw_ps2_nuspecial_s), 1);
                        gscene->specials = NW_GSCN_COPY(struct nuspecial_s, gscene->numspecial, src);
                        struct nuspecial_s *special = gscene->specials;
                        for (int k = 0; k < gscene->numspecial; k++, special++) {
                            NW_FILE_X(nuspecial_s, special, src + k * sizeof(nw_ps2_nuspecial_s));
                            int ix = nw_gscn_ix(NW_FILE_IX(special->instance), gscene->numinstance);
                            special->mtx = gscene->instances[ix].mtx;
                            special->instance = &gscene->instances[ix];
                            special->name = gscene->nametable + NW_FILE_IX(special->name);
                            special->flags &= ~1;
                        }
                        break;
                    }
                    case 0x30545353:
                        ReadSplineSet(fh);
                        break;
                    case 0x4C424149: {
                        NuFileReadInt(fh);
                        NuFileReadInt(fh);
                        gscene->instanimblock = NuMemFileAddr(fh);
                        struct nuinstanim_s *anim = gscene->instanimblock;
                        if (gscene->instanimblock != 0) {
                            int animated = 0;
                            for (int m = 0; m < gscene->numinstance; m++) {
                                animated += gscene->instances[m].anim != 0;
                            }
                            nw_gscn_in(anim, animated, sizeof(*anim));
                            for (int m = 0; m < gscene->numinstance; m++) {
                                if (gscene->instances[m].anim != 0) {
                                    gscene->instances[m].anim = anim++;
                                    gscene->instances[m].anim->mtx = gscene->instances[m].mtx;
                                }
                            }
                        }
                        break;
                    }
                    case 0x42494C41:
                        ReadAnimationLibrary(fh);
                        break;
                    case 0x44494E49:
                        gscene->numinstanceixs = NuFileReadInt(fh);
                        NuFileReadInt(fh);
                        gscene->instanceixs = NuMemFileAddr(fh);
                        break;
                    case 0x30534154:
                        ReadTexAnimSet(fh);
                        break;
                    }
                    NuFileEndBlkRead(fh);
                }
                NuFileEndBlkRead(fh);
                NuMemFileClose(fh);
            }
            *buffer = (char *)(((uintptr_t)*buffer + 0xF) & ~(uintptr_t)0xF);
            nw_heap_side_own(gscene_side, data, *buffer);
            NuRndrSplineSearch(gscene);
            nw_cloudscn_mark(gscene, filename);
            nw_silhouette_mark(gscene, filename);
            if (nw_gsp_mode() == NW_GSP_CHECK) {
                nw_gsp_check(gscene, filename, NuGScnUpdate__retail);
            }
        }
    }
    return gscene;
}

/* nu3d/nugscn's NuGScnUpdate (port/units.toml wrap): a PC scene's objects move by the bridge. */
void NuGScnUpdate(struct nugscn_s *scene, float dt)
{
    const NUGSCNPC_s *pc = nw_gsp_of(scene);
    if (pc) {
        nw_gsp_update(scene, pc, dt);
        return;
    }
    NuGScnUpdate__retail(scene, dt);
}

/* game/visidat's visiLoadData (port/units.toml wrap): a PC scene's visibility is its own (the .VIS folded into the
   .GSP), the same table; with NUWORLD_SCENEPC=check the .VIS's table is compared with the one the .GSP gives. */
struct visidata_s *visiLoadData(char *fname, struct nugscn_s *sc, union variptr_u *buff)
{
    if (nw_gsp_of(sc)) {
        return nw_gsp_visibility(sc);
    }
    struct visidata_s *vd = visiLoadData__retail(fname, sc, buff);
    size_t n = fname ? SDL_strlen(fname) : 0;
    if (sc && nw_gsp_mode() == NW_GSP_CHECK && n > 4 && n < 256) {
        char gsc[256];
        SDL_memcpy(gsc, fname, n - 4);
        SDL_strlcpy(gsc + n - 4, ".gsc", sizeof(gsc) - (n - 4));
        nw_gsp_check_visibility(sc, vd, gsc);
    }
    return vd;
}
