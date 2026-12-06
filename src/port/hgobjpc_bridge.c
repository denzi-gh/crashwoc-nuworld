/* The one bridge between a PC model (.HGP) and the game's struct NUHGOBJ_s (docs/formats/hgp.md, section 7). It
   makes the records the model loader (src/port/nuhgobj.c) makes of a .GHG, in the same order, from the PC model's
   tables. A part becomes the mesh or the skin the renderer draws today, filled from the part's streams. */
#include "port/hgobjpc_bridge.h"

#include <SDL3/SDL.h>
#include <math.h>
#include <stdarg.h>

#include "gfx/modelpc.h"
#include "gfx/rndr.h"
#include "gfx/vif.h"
#include "nu3d/nugobj.h"
#include "nu3d/nuhgobj.h"
#include "nu3d/numtl.h"
#include "nu3d/nutex.h"
#include "nu3d/nutexanm.h"
#include "nw_convert.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "vfs/sha256.h"
#include "vfs/vfs.h"

#define NONE NUHGOBJPC_NONE
#define GS_NEVER 0       /* the alpha test that no pixel passes */
#define GS_ALWAYS 1      /* the alpha test that every pixel passes */
#define GS_GEQUAL 5      /* the alpha test's "at least" */
#define GS_AFAIL_KEEP 0  /* a failing pixel is not drawn */
#define GS_AFAIL_RGB 3   /* a failing pixel writes its colour, not its depth */
#define MTL_K (-90)      /* every disc material's mip constants */
#define CHECK_LINES 12   /* differences logged per model, the rest counted */

/* Declared by no header. */
void NuDisableVBlank(void);
void NuEnableVBlank(void);
extern NuMtlReadEventFunc NuMtlReadEvent;

NwHgpMode nw_hgp_mode(void)
{
    const char *setting = SDL_getenv("NUWORLD_MODELPC");
    if (setting && !SDL_strcmp(setting, "off")) {
        return NW_HGP_OFF;
    }
    if (setting && !SDL_strcmp(setting, "check")) {
        return NW_HGP_CHECK;
    }
    if (setting && !SDL_strcmp(setting, "bridge")) {
        return NW_HGP_BRIDGE;
    }
    if (setting && !SDL_strcmp(setting, "on")) {
        return NW_HGP_ON;
    }
    return NW_HGP_PARTS; /* parts, alone, unset */
}

bool nw_hgp_alone(void)
{
    const char *setting = SDL_getenv("NUWORLD_MODELPC");
    return setting && !SDL_strcmp(setting, "alone");
}

/* --- Reading ------------------------------------------------------------------------------------------------------ */

NUHGOBJPC_s *nw_hgp_read(const char *filename, const void *ghg, size_t ghg_size)
{
    char file[NW_VFS_PATH_MAX];
    size_t n = SDL_strlen(filename);
    if (n < 4 || n >= sizeof(file) || SDL_strcasecmp(filename + n - 4, ".ghg")) {
        return NULL;
    }
    SDL_memcpy(file, filename, n - 4);
    SDL_strlcpy(file + n - 4, ".hgp", sizeof(file) - (n - 4));
    size_t size = 0;
    void *bytes = nw_animpc_read(file, &size);
    if (!bytes) {
        return NULL;
    }
    NUCOREPCERROR_s error = { { 0 } };
    NUHGOBJPC_s *pc = NuHGobjPCIsFile(bytes, size) ? NuHGobjPCLoad(bytes, size, file, 4, &error) : NULL;
    SDL_free(bytes);
    if (!pc) {
        nw_log_warn(NW_LOG_LOAD, "hgp: %s: %s", file, error.text[0] ? error.text : "not an HGP0 file");
        return NULL;
    }
    if (ghg && pc->origin == NUGSCNPC_ORIGIN_CONVERTED) {
        uint8_t digest[NW_SHA256_SIZE];
        nw_sha256(ghg, ghg_size, digest);
        if (SDL_memcmp(digest, pc->sha256, NW_SHA256_SIZE)) {
            nw_log_warn(NW_LOG_LOAD, "hgp: %s was made of other bytes than the %s the game serves (another "
                        "revision?): the .GHG is used", file, filename);
            NuHGobjPCFree(pc);
            return NULL;
        }
    }
    return pc;
}

/* --- A part as the renderer's mesh or skin ------------------------------------------------------------------------- */

/* An element of a vertex as floats (n of them); false when the format has none. */
static bool element(const NUHGOBJPCFORMAT_s *f, const NUHGOBJPCPART_s *p, uint8_t use, uint32_t vertex, float *out,
                    int n)
{
    const NUGSCNPCELEMENT_s *e = NuHGobjPCElement(f, use);
    if (!e) {
        return false;
    }
    const uint8_t *q = p->stream[e->stream] + (size_t)vertex * f->stride[e->stream] + e->offset;
    float v[4] = { 0, 0, 0, 0 };
    switch (e->type) {
    case NUGSCNPC_F32X2:
    case NUGSCNPC_F32X3:
    case NUGSCNPC_F32X4:
        for (int i = 0; i < e->type + 1; i++) {
            v[i] = NuCorePCReadF32(q + 4 * i);
        }
        break;
    case NUGSCNPC_F16X2:
    case NUGSCNPC_F16X4:
        for (int i = 0; i < (e->type == NUGSCNPC_F16X2 ? 2 : 4); i++) {
            v[i] = NuGScnPCHalf(NuCorePCRead16(q + 2 * i));
        }
        break;
    case NUGSCNPC_SNORM16X4:
        for (int i = 0; i < 4; i++) {
            v[i] = SDL_max((float)(int16_t)NuCorePCRead16(q + 2 * i) / 32767.0f, -1.0f);
        }
        break;
    case NUGSCNPC_SNORM16X2_OCT: { /* an octahedral normal */
        float x = SDL_max((float)(int16_t)NuCorePCRead16(q) / 32767.0f, -1.0f);
        float y = SDL_max((float)(int16_t)NuCorePCRead16(q + 2) / 32767.0f, -1.0f);
        float z = 1.0f - SDL_fabsf(x) - SDL_fabsf(y), t = SDL_max(-z, 0.0f);
        x += x >= 0 ? -t : t;
        y += y >= 0 ? -t : t;
        float len = SDL_sqrtf(x * x + y * y + z * z);
        v[0] = x / len;
        v[1] = y / len;
        v[2] = z / len;
        break;
    }
    case NUGSCNPC_UNORM8X4:
        for (int i = 0; i < 4; i++) {
            v[i] = (float)q[i] / 255.0f;
        }
        break;
    default:
        return false;
    }
    for (int i = 0; i < n; i++) {
        out[i] = v[i];
    }
    return true;
}

static uint32_t index_of(const NUHGOBJPCPART_s *p, uint32_t k)
{
    return p->index_size == 2 ? NuCorePCRead16(p->index + 2 * (size_t)k) : NuCorePCRead32(p->index + 4 * (size_t)k);
}

static int16_t fixed12(float v)
{
    return (int16_t)SDL_clamp(SDL_lroundf(v * 4096.0f), -32768, 32767);
}

static uint32_t *triangles(const NUHGOBJPCPART_s *p)
{
    uint32_t *tris = SDL_malloc(p->indices ? p->indices * sizeof(*tris) : 1);
    for (uint32_t i = 0; tris && i < p->indices; i++) {
        tris[i] = index_of(p, i);
    }
    return tris;
}

/* A rigid part as the mesh the VU path draws: the vertex of gfx/vif.h. A converted part gives back the display
   list's own numbers (the normal's x whole in the position's fourth word, the rest in 1/4096; colours in 1/128). */
static bool rigid_mesh(const NUHGOBJPC_s *pc, const NUHGOBJPCPART_s *p, NwVifMesh *mesh)
{
    const NUHGOBJPCFORMAT_s *f = &pc->formats[p->format];
    SDL_zerop(mesh);
    mesh->verts = SDL_calloc(p->vertices ? p->vertices : 1, sizeof(*mesh->verts));
    mesh->tris = triangles(p);
    if (!mesh->verts || !mesh->tris) {
        nw_vif_free(mesh);
        return SDL_OutOfMemory();
    }
    for (uint32_t v = 0; v < p->vertices; v++) {
        NwVifVertex *o = &mesh->verts[v];
        float n[3] = { 0, 0, 0 }, uv[2] = { 0, 0 }, c[4] = { 1, 1, 1, 1 };
        element(f, p, NUGSCNPC_USE_POSITION, v, o->pos, 3);
        element(f, p, NUGSCNPC_USE_NORMAL, v, n, 3);
        element(f, p, NUGSCNPC_USE_UV0, v, uv, 2);
        bool half = element(f, p, NUGSCNPC_USE_COLOUR, v, c, 4) &&
                    NuHGobjPCElement(f, NUGSCNPC_USE_COLOUR)->type == NUGSCNPC_F16X4;
        o->pos[3] = n[0];
        o->tex[0] = fixed12(uv[0]);
        o->tex[1] = fixed12(uv[1]);
        o->tex[2] = fixed12(n[1]);
        o->tex[3] = fixed12(n[2]);
        for (int i = 0; i < 4; i++) {
            /* 0x80 is 1: a half float holds the game's own scale, a byte colour is 0..1 */
            o->col[i] = (uint8_t)SDL_clamp(SDL_lroundf(c[i] * 128.0f), 0, half ? 255 : 128);
        }
    }
    mesh->nverts = mesh->vcap = p->vertices;
    mesh->ntris = mesh->tcap = p->indices / 3;
    mesh->nbatches = 1;
    mesh->uvrow = (p->flags & NUHGOBJPC_PART_UV_ANIM) != 0;
    return true;
}

/* A skinned part as the skin the VU path draws. layer_first: the part's row less its layer's first, to find the
   shapes' deltas for it; a delta's fourth number is its shape, as the game's blend adds them. */
static bool skin_mesh(const NUHGOBJPC_s *pc, uint32_t part, NwVifSkin *skin)
{
    const NUHGOBJPCPART_s *p = &pc->parts[part];
    const NUHGOBJPCFORMAT_s *f = &pc->formats[p->format];
    const NUHGOBJPCLAYER_s *layer = &pc->layers[p->layer];
    SDL_zerop(skin);
    uint32_t ndeltas = 0;
    for (uint32_t s = 0; s < layer->shapes; s++) {
        const NUHGOBJPCSHAPE_s *shape = &pc->shapes[layer->first_shape + s];
        for (uint32_t r = 0; r < shape->range_count; r++) {
            ndeltas += shape->ranges[r].part == part ? shape->ranges[r].delta_count : 0;
        }
    }
    skin->verts = SDL_calloc(p->vertices ? p->vertices : 1, sizeof(*skin->verts));
    skin->tris = triangles(p);
    skin->deltas = SDL_calloc(ndeltas ? ndeltas : 1, sizeof(*skin->deltas));
    uint32_t *fill = SDL_calloc(p->vertices ? p->vertices : 1, sizeof(*fill));
    if (!skin->verts || !skin->tris || !skin->deltas || !fill) {
        SDL_free(fill);
        nw_vif_skin_free(skin);
        return SDL_OutOfMemory();
    }
    for (uint32_t v = 0; v < p->vertices; v++) {
        NwVifSkinVertex *o = &skin->verts[v];
        uint32_t joints[8], nj = NuHGobjPCNormalJoint(pc, p, v), n = 0, heaviest = 0;
        float weights[8], most = -1.0f;
        element(f, p, NUGSCNPC_USE_POSITION, v, o->pos, 3);
        element(f, p, NUGSCNPC_USE_NORMAL, v, o->nrm, 3);
        element(f, p, NUGSCNPC_USE_UV0, v, o->uv, 2);
        uint32_t count = NuHGobjPCInfluences(pc, p, v, joints, weights);
        for (uint32_t i = 0; i < count; i++) {
            if (weights[i] <= 0) {
                continue;
            }
            o->joint[n] = (uint8_t)joints[i];
            o->weight[n++] = (uint16_t)SDL_clamp(SDL_lroundf(weights[i] * 32768.0f), 0, 65535);
            if (weights[i] > most) {
                most = weights[i];
                heaviest = joints[i];
            }
            skin->maxjoint = SDL_max(skin->maxjoint, (uint8_t)joints[i]);
        }
        /* no joint of its own for the normal: the VU path turns it by one, so by the heaviest */
        o->nrmjoint = (uint8_t)(nj != NONE ? nj : heaviest);
        skin->maxjoint = SDL_max(skin->maxjoint, o->nrmjoint);
    }
    /* each vertex's deltas together, in shape order: count them, give each vertex its run, fill */
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t s = 0; s < layer->shapes; s++) {
            const NUHGOBJPCSHAPE_s *shape = &pc->shapes[layer->first_shape + s];
            for (uint32_t r = 0; r < shape->range_count; r++) {
                const NUHGOBJPCRANGE_s *range = &shape->ranges[r];
                for (uint32_t d = 0; range->part == part && d < range->delta_count; d++) {
                    NwVifSkinVertex *o = &skin->verts[range->deltas[d].vertex];
                    if (!pass) {
                        o->ndeltas++;
                    } else {
                        float *out = skin->deltas[o->delta + fill[range->deltas[d].vertex]++];
                        SDL_memcpy(out, range->deltas[d].position, 3 * sizeof(float));
                        out[3] = (float)s;
                    }
                }
            }
        }
        for (uint32_t v = 0, at = 0; !pass && v < p->vertices; v++) {
            skin->verts[v].delta = at;
            at += skin->verts[v].ndeltas;
        }
    }
    SDL_free(fill);
    skin->nverts = skin->vcap = p->vertices;
    skin->ntris = skin->tcap = p->indices / 3;
    skin->ndeltas = skin->dcap = ndeltas;
    skin->nbatches = 1;
    return true;
}

/* --- Materials ----------------------------------------------------------------------------------------------------- */

/* The game's material of a PC material: the fields the game's code and the VU path read. tid: the game's texture. */
static void material(const NUGSCNPCMATERIAL_s *m, int tid, struct numtl_s *mtl)
{
    mtl->attrib.alpha = m->alpha;
    mtl->attrib.filter = m->filter;
    mtl->attrib.utc = m->wrap[0] == NUGSCNPC_WRAP_CLAMP;
    mtl->attrib.vtc = m->wrap[1] == NUGSCNPC_WRAP_CLAMP;
    mtl->attrib.shade = 1;
    /* A blended material's test is always on in the game's state (ate follows the blend): none is GS ALWAYS, never
       the GS's NEVER with nothing kept (the disc's 21 such materials, all of N. Tropy). */
    if (m->test == NUGSCNPC_TEST_DEPTH_CUTOFF || m->test == NUGSCNPC_TEST_MASK) {
        mtl->attrib.atst = GS_GEQUAL;
        mtl->attrib.aref = (unsigned)SDL_clamp(SDL_lroundf(m->cutoff * 128.0f), 0, 255);
        mtl->attrib.afail = m->test == NUGSCNPC_TEST_DEPTH_CUTOFF ? GS_AFAIL_RGB : GS_AFAIL_KEEP;
    } else if (m->test == NUGSCNPC_TEST_NEVER) {
        mtl->attrib.atst = GS_NEVER;
        mtl->attrib.afail = GS_AFAIL_KEEP;
    } else if (m->alpha != NUGSCNPC_OPAQUE) {
        mtl->attrib.atst = GS_ALWAYS;
    }
    mtl->ambient = (struct nucolour3_s){ m->ambient[0], m->ambient[1], m->ambient[2] };
    mtl->diffuse = (struct nucolour3_s){ m->diffuse[0], m->diffuse[1], m->diffuse[2] };
    SDL_memcpy(&mtl->fx1, &m->fx_params[0], sizeof(float));
    SDL_memcpy(&mtl->fx2, &m->fx_params[1], sizeof(float));
    SDL_memcpy(&mtl->fx3, &m->fx_params[2], sizeof(float));
    SDL_memcpy(&mtl->fx4, &m->fx_params[3], sizeof(float));
    mtl->alpha = m->diffuse[3];
    mtl->tid = tid;
    mtl->sort_pri = m->order;
    mtl->K = MTL_K;
    mtl->uanmmode = m->uv_mode[0];
    mtl->vanmmode = m->uv_mode[1];
    mtl->du = m->uv_d[0];
    mtl->dv = m->uv_d[1];
    mtl->su = m->uv_s[0];
    mtl->sv = m->uv_s[1];
    mtl->fxid = m->game_fx;
    mtl->special_id = m->game_id;
}

/* The row's own fields for the renderer of PC models (gfx/modelpcmtl.h), which draws from them and not from the
   game's attributes above. Every row says itself: the disc's 21 materials the game never draws until its code changes
   them are test `never`. */
/* The row's shading in the renderer's words. The game's own material stays lambert whatever the row says: its
   programs are the ones the game's two model paths take (a skinned part has no other), and the renderer picks the
   formula from this. */
static uint8_t shading_of(uint8_t shading)
{
    switch (shading) {
    case NUGSCNPC_BAKED: return NW_PCMTL_SHADE_BAKED;
    case NUGSCNPC_LAMBERT_ADD: return NW_PCMTL_SHADE_LAMBERT_ADD;
    case NUGSCNPC_LAMBERT_ALPHA: return NW_PCMTL_SHADE_LAMBERT_ALPHA;
    case NUGSCNPC_ENV: return NW_PCMTL_SHADE_ENV;
    case NUGSCNPC_LIT: return NW_PCMTL_SHADE_LIT;
    case NUGSCNPC_UNLIT: return NW_PCMTL_SHADE_UNLIT;
    default: return NW_PCMTL_SHADE_LAMBERT;
    }
}

static void material_look(const NUGSCNPCMATERIAL_s *m, const short *tids, struct numtl_s *mtl)
{
    NwPcMtl look = { .alpha = m->alpha, .test = m->test, .filter = m->filter, .mip = m->mip,
                     .wrap = { m->wrap[0], m->wrap[1] }, .shading = shading_of(m->shading), .cutoff = m->cutoff };
    /* physical: `lit` with a PBRM row (the reader marks a material with an ORM map physical too, as GSP does) */
    if (m->shading == NUGSCNPC_LIT && m->physical) {
        look.physical = true;
        look.roughness = m->roughness;
        look.metallic = m->metallic;
        SDL_memcpy(look.emissive, m->emissive, sizeof(look.emissive));
        static const int slots[3] = { NUGSCNPC_TEX_NORMAL, NUGSCNPC_TEX_EMISSIVE, NUGSCNPC_TEX_ORM };
        for (int k = 0; k < 3; k++) {
            look.maps[k] = m->tex[slots[k]] == NONE ? 0 : tids[m->tex[slots[k]]];
        }
    }
    nw_rndr_mtl_pc(mtl, &look);
}

/* --- Building ----------------------------------------------------------------------------------------------------- */

static void matrix4(const float m[12], struct numtx_s *out)
{
    float *o = (float *)out;
    for (int r = 0; r < 4; r++) {
        SDL_memcpy(o + 4 * r, m + 3 * r, 3 * sizeof(float));
        o[4 * r + 3] = r == 3 ? 1.0f : 0.0f;
    }
}

/* How many slots of a kind the model's table has: one past the highest. */
static uint32_t slots(const NUHGOBJPC_s *pc, uint8_t kind)
{
    uint32_t n = 0;
    for (uint32_t k = 0; k < pc->role_count; k++) {
        if (pc->roles[k].kind == kind) {
            n = SDL_max(n, pc->roles[k].slot + 1);
        }
    }
    return n;
}

bool nw_hgp_fits(const NUHGOBJPC_s *pc, const char *file)
{
    const char *why = NULL;
    /* The game reads a joint's parent as a byte, 0xFF none (nurndr.c), and holds a pose in 256 matrices: 255
       joints. Only the port's own walks once took the byte as signed. */
    if (pc->joint_count > 255) {
        why = "more than 255 joints";
    } else if (pc->layer_count > 255 || pc->locator_count > 254 || pc->texture_count > 0x7FFF) {
        why = "more layers, locators or textures than the game's records count";
    } else if (slots(pc, NUHGOBJPC_ROLE_JOINT) > 255 || slots(pc, NUHGOBJPC_ROLE_LOCATOR) > 255) {
        why = "a slot number past 254";
    }
    for (uint32_t k = 0; k < pc->texture_count && !why; k++) {
        const NUGSCNPCTEXTURE_s *t = &pc->textures[k].t;
        if (t->format != NUGSCNPC_FMT_RGBA8 && t->format != NUGSCNPC_FMT_BC1 && t->format != NUGSCNPC_FMT_BC3 &&
            t->format != NUGSCNPC_FMT_BC7 && t->format != NUGSCNPC_FMT_RGBA16F) {
            why = "a texture format the game's table does not take";
        }
    }
    for (uint32_t k = 0; k < pc->proxy_count && !why; k++) {
        if (pc->proxies[k].uses & NUHGOBJPC_PROXY_COLLISION) {
            why = "collision proxies (not bridged yet)";
        }
    }
    if (why) {
        nw_log_warn(NW_LOG_LOAD, "hgp: %s: %s; the .GHG is used", file, why);
    }
    return !why;
}

#define NEW(a, type, n) ((type *)(a)->bytes((a)->user, (size_t)(n) * sizeof(type), _Alignof(type)))

static void build_materials(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, const NwHgpAlloc *a)
{
    hobj->numtid = (int)pc->texture_count;
    hobj->tids = NEW(a, short, pc->texture_count + 1);
    for (uint32_t k = 0; k < pc->texture_count; k++) {
        const NUGSCNPCTEXTURE_s *t = &pc->textures[k].t;
        /* RGBA8: the file's bytes are the game's own, r, g, b and an alpha where 0x80 is 1 (alpha scale 255/128);
           a compressed or half-float texture goes to the GPU as the file holds it */
        if (t->flags & NUGSCNPC_TEX_CUBE) {
            hobj->tids[k] = 0; /* an environment (ENVM): the renderer's own, never the game's (modelpc) */
            continue;
        }
        hobj->tids[k] = (short)nw_texture_pc(t);
        if (!hobj->tids[k]) {
            NuErrorProlog("..\\nu2crash.ps2\\nu3d\\nuhgobj.c", 0x622)("%s: texture %u: %s", pc->name ? pc->name : "hgp",
                                                                        k, SDL_GetError());
        }
    }
    hobj->nummtl = (int)pc->material_count;
    hobj->mtls = NEW(a, struct numtl_s *, pc->material_count + 1);
    for (uint32_t k = 0; k < pc->material_count; k++) {
        const NUGSCNPCMATERIAL_s *m = &pc->materials[k];
        struct numtl_s *mtl = hobj->mtls[k] = NEW(a, struct numtl_s, 1);
        material(m, m->tex[NUGSCNPC_TEX_BASE] == NONE ? 0 : hobj->tids[m->tex[NUGSCNPC_TEX_BASE]], mtl);
        material_look(m, hobj->tids, mtl);
        NuDisableVBlank();
        NuMtlAdd(mtl);
        if (!NuMtlReadEvent(mtl)) {
            NuMtlUpdate(mtl);
        }
        NuEnableVBlank();
    }
}

static void build_skeleton(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, const NwHgpAlloc *a)
{
    hobj->scale = pc->scale;
    hobj->num_joints = (u8)pc->joint_count;
    hobj->joints = NEW(a, struct NUJOINTDATA_s, pc->joint_count);
    hobj->T = NEW(a, struct numtx_s, pc->joint_count);
    hobj->INV_WT = NEW(a, struct numtx_s, pc->joint_count);
    for (uint32_t j = 0; j < pc->joint_count; j++) {
        const NUHGOBJPCJOINT_s *in = &pc->joints[j];
        struct NUJOINTDATA_s *joint = &hobj->joints[j];
        matrix4(in->orient, &joint->orient);
        joint->locator_offset = (struct nuvec_s){ in->pivot[0], in->pivot[1], in->pivot[2] };
        joint->name = (char *)in->name;
        joint->parent_ix = (char)(in->parent == NONE ? 0xFF : in->parent);
        joint->flags = (u8)in->flags;
        matrix4(in->bind, &hobj->T[j]);
        matrix4(in->inverse_bind, &hobj->INV_WT[j]);
    }
    for (int kind = 0; kind < 2; kind++) {
        uint32_t n = slots(pc, (uint8_t)kind);
        u8 *table = n ? NEW(a, u8, n) : NULL;
        for (uint32_t s = 0; s < n; s++) {
            uint32_t target = NuHGobjPCRole(pc, (uint8_t)kind, s);
            table[s] = target == NONE ? 0xFF : (u8)target;
        }
        if (kind == NUHGOBJPC_ROLE_JOINT) {
            hobj->num_joint_ixs = (u8)n;
            hobj->joint_ixs = table;
        } else {
            hobj->num_poi_ixs = (u8)n;
            hobj->poi_ixs = table;
        }
    }
    hobj->num_pois = (u8)pc->locator_count;
    hobj->pois = pc->locator_count ? NEW(a, struct NUPOINTOFINTEREST_s, pc->locator_count) : NULL;
    for (uint32_t k = 0; k < pc->locator_count; k++) {
        matrix4(pc->locators[k].matrix, &hobj->pois[k].offset);
        hobj->pois[k].name = (char *)pc->locators[k].name;
        hobj->pois[k].parent_joint = pc->locators[k].joint == NONE ? 0xFF : (u8)pc->locators[k].joint;
    }
    hobj->sphere_radius = pc->sphere[0];
    hobj->sphere_y = pc->sphere[1];
    hobj->bbox_min = (struct nuvec_s){ pc->box[0], pc->box[1], pc->box[2] };
    hobj->bbox_max = (struct nuvec_s){ pc->box[3], pc->box[4], pc->box[5] };
    hobj->cyl_y = pc->cylinder[0];
    hobj->cyl_height = pc->cylinder[1];
    hobj->cyl_radius = pc->cylinder[2];
}

/* A part as one more piece of a game object, which is made at its first: the game draws the pieces of a joint, and
   those of a skinned chain, as the geoms of one object (a second object in a chain is another thing to it). */
static void build_part(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, uint32_t part, const NwHgpAlloc *a,
                       const NwGpuModelPC *model, struct nugobj_s **object)
{
    const NUHGOBJPCPART_s *p = &pc->parts[part];
    struct nugobj_s *gobj = *object;
    struct nuvec_s lo = { p->box[0], p->box[1], p->box[2] }, hi = { p->box[3], p->box[4], p->box[5] };
    if (!gobj) {
        gobj = *object = NEW(a, struct nugobj_s, 1);
        gobj->min = lo;
        gobj->max = hi;
    }
    gobj->min = (struct nuvec_s){ SDL_min(gobj->min.x, lo.x), SDL_min(gobj->min.y, lo.y), SDL_min(gobj->min.z, lo.z) };
    gobj->max = (struct nuvec_s){ SDL_max(gobj->max.x, hi.x), SDL_max(gobj->max.y, hi.y), SDL_max(gobj->max.z, hi.z) };
    gobj->cntr = (struct nuvec_s){ (gobj->min.x + gobj->max.x) * 0.5f, (gobj->min.y + gobj->max.y) * 0.5f,
                                   (gobj->min.z + gobj->max.z) * 0.5f };
    float dx = gobj->max.x - gobj->cntr.x, dy = gobj->max.y - gobj->cntr.y, dz = gobj->max.z - gobj->cntr.z;
    gobj->cntr_r2 = dx * dx + dy * dy + dz * dz;
    gobj->cntr_r = SDL_sqrtf(gobj->cntr_r2);
    gobj->tricount += (int)(p->indices / 3);
    struct nugeom_s *geom = NEW(a, struct nugeom_s, 1), **link = &gobj->geom;
    geom->mtl = hobj->mtls[p->material];
    /* Without the old meshes a piece is only the name of its part: no vertices of the VU path's are made. */
    bool bare = model && nw_hgp_mode() == NW_HGP_PARTS;
    bool ok;
    if (p->joint != NONE) {
        NwGpuMesh *mesh = SDL_calloc(1, sizeof(*mesh));
        ok = mesh && (bare || rigid_mesh(pc, p, &mesh->mesh));
        if (ok) {
            mesh->mesh.uvrow = (p->flags & NUHGOBJPC_PART_UV_ANIM) != 0;
            mesh->pc = model;
            mesh->pc_part = part;
            a->gpu(a->user, mesh, NW_GPU_UPLOAD_MESH, NW_GPU_FREE_MESH);
            geom->dmastream = mesh;
        }
    } else {
        NwGpuSkin *skin = SDL_calloc(1, sizeof(*skin));
        ok = skin && (bare || skin_mesh(pc, part, &skin->skin));
        if (ok) {
            skin->pc = model;
            skin->pc_part = part;
            a->gpu(a->user, skin, NW_GPU_UPLOAD_SKIN, NW_GPU_FREE_SKIN);
            geom->skindma = (struct SkinDmaTag *)skin;
        }
    }
    if (!ok) {
        NuErrorProlog("..\nu2crash.ps2\nu3d\nuhgobj.c", 0x622)("out of memory for the parts of \"%s\"",
                                                                    pc->name ? pc->name : "hgp");
    }
    while (*link) {
        link = &(*link)->next;
    }
    *link = geom;
}

/* A layer's parts where the game looks for them: the rigid ones under their joint, the skinned ones in a chain,
   those with shapes in the chain the game blends. Row order is drawing order within each. */
static void build_layers(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, const NwHgpAlloc *a)
{
    /* The renderer's copy of the parts, which every piece's old mesh names. Without one (the bridge mode, no
       memory) the old meshes draw alone. */
    NwGpuModelPC *model = nw_hgp_mode() == NW_HGP_BRIDGE ? NULL : nw_modelpc_create(pc);
    if (model) {
        a->gpu(a->user, model, NW_GPU_UPLOAD_MODELPC, NW_GPU_FREE_MODELPC);
    }
    hobj->num_layers = (u8)pc->layer_count;
    hobj->layers = NEW(a, struct NULAYERDATA_s, pc->layer_count);
    for (uint32_t k = 0; k < pc->layer_count; k++) {
        const NUHGOBJPCLAYER_s *in = &pc->layers[k];
        struct NULAYERDATA_s *layer = &hobj->layers[k];
        layer->name = (char *)in->name;
        for (uint32_t i = 0; i < in->parts; i++) {
            uint32_t part = in->first_part + i;
            const NUHGOBJPCPART_s *p = &pc->parts[part];
            if (p->joint != NONE) {
                if (!layer->gobjs) {
                    layer->gobjs = NEW(a, struct nugobj_s *, pc->joint_count);
                }
                build_part(hobj, pc, part, a, model, &layer->gobjs[p->joint]);
            } else {
                build_part(hobj, pc, part, a, model,
                           p->flags & NUHGOBJPC_PART_SHAPES ? &layer->blend_skin_gobj : &layer->skin_gobj);
            }
        }
    }
}

/* The game's kind of shadow shape a proxy is drawn as: a sphere is an ellipsoid. */
static uint32_t volume_kind(const NUHGOBJPCPROXY_s *p)
{
    return p->kind == NUHGOBJPC_SPHERE ? NUHGOBJPC_ELLIPSOID : p->kind;
}

/* The stencil shadow shapes: a record per joint that has any, as the .GHG's, ended by joint 0xFF. */
static void build_shadow(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, const NwHgpAlloc *a)
{
    uint32_t records = 0, last = NONE;
    for (uint32_t k = 0; k < pc->proxy_count; k++) {
        if ((pc->proxies[k].uses & NUHGOBJPC_PROXY_VOLUME) && pc->proxies[k].joint != last) {
            last = pc->proxies[k].joint;
            records++;
        }
    }
    if (!records) {
        return;
    }
    struct NUSHADOWDATA_s *rec = hobj->shadow = NEW(a, struct NUSHADOWDATA_s, records + 1);
    for (uint32_t k = 0; k < pc->proxy_count; rec++) {
        while (k < pc->proxy_count && !(pc->proxies[k].uses & NUHGOBJPC_PROXY_VOLUME)) {
            k++;
        }
        if (k == pc->proxy_count) {
            break;
        }
        uint32_t joint = pc->proxies[k].joint, end = k, count[4] = { 0, 0, 0, 0 };
        for (; end < pc->proxy_count && pc->proxies[end].joint == joint; end++) {
            if (pc->proxies[end].uses & NUHGOBJPC_PROXY_VOLUME) {
                count[volume_kind(&pc->proxies[end])]++;
            }
        }
        rec->joint = (u8)joint;
        rec->nellipsoids = (u8)count[NUHGOBJPC_ELLIPSOID];
        rec->ncylinders = (u8)count[NUHGOBJPC_CYLINDER];
        rec->nshadow_meshes = (u8)count[NUHGOBJPC_MESH];
        rec->ellipsoids = count[NUHGOBJPC_ELLIPSOID] ? NEW(a, struct NUELLIPSOID_s, count[NUHGOBJPC_ELLIPSOID]) : NULL;
        rec->cylinders = count[NUHGOBJPC_CYLINDER] ? NEW(a, struct NUCYLINDER_s, count[NUHGOBJPC_CYLINDER]) : NULL;
        rec->shadow_meshes = count[NUHGOBJPC_MESH] ? NEW(a, struct NUSHADOWMESH_s, count[NUHGOBJPC_MESH]) : NULL;
        uint32_t at[4] = { 0, 0, 0, 0 };
        for (; k < end; k++) {
            const NUHGOBJPCPROXY_s *p = &pc->proxies[k];
            if (!(p->uses & NUHGOBJPC_PROXY_VOLUME)) {
                continue;
            }
            uint32_t i = at[volume_kind(p)]++;
            if (p->kind == NUHGOBJPC_SPHERE) {
                /* an ellipsoid of three equal half-axes: the game has no sphere volume */
                struct NUELLIPSOID_s *e = &rec->ellipsoids[i];
                float r = p->x[0];
                SDL_memcpy(&e->centre, p->centre, sizeof(e->centre));
                e->x_axis = (struct nuvec_s){ r, 0.0f, 0.0f };
                e->y_axis = (struct nuvec_s){ 0.0f, r, 0.0f };
                e->z_axis = (struct nuvec_s){ 0.0f, 0.0f, r };
            } else if (p->kind == NUHGOBJPC_ELLIPSOID) {
                struct NUELLIPSOID_s *e = &rec->ellipsoids[i];
                SDL_memcpy(&e->centre, p->centre, sizeof(e->centre));
                SDL_memcpy(&e->y_axis, p->y, sizeof(e->y_axis));
                SDL_memcpy(&e->x_axis, p->x, sizeof(e->x_axis));
                SDL_memcpy(&e->z_axis, p->z, sizeof(e->z_axis));
            } else if (p->kind == NUHGOBJPC_CYLINDER) {
                struct NUCYLINDER_s *c = &rec->cylinders[i];
                SDL_memcpy(&c->centre, p->centre, sizeof(c->centre));
                /* "rounded ends" is the low bit of the centre's first word, where the game reads it */
                c->flags = (p->flags & NUHGOBJPC_PROXY_ROUND_CAPS) ? c->flags | 1 : c->flags & ~1;
                SDL_memcpy(&c->y_axis, p->y, sizeof(c->y_axis));
                SDL_memcpy(&c->x_axis, p->x, 3 * sizeof(float));
                SDL_memcpy(&c->z_axis, p->z, 3 * sizeof(float));
            } else {
                /* the game's two lists: the faces (a normal, its number of vertices) and the vertices, the
                   first of which says how many faces there are */
                struct nushadowvtx_s *faces = NEW(a, struct nushadowvtx_s, p->face_count + 1);
                struct nushadowvtx_s *verts = NEW(a, struct nushadowvtx_s, p->vertex_count + 1);
                for (uint32_t n = 0; n < p->face_count; n++) {
                    SDL_memcpy(&faces[n].pos, p->faces[n].v, sizeof(faces[n].pos));
                    faces[n].count = (int)p->faces[n].count;
                }
                for (uint32_t n = 0; n < p->vertex_count; n++) {
                    SDL_memcpy(&verts[n].pos, p->vertices[n].v, sizeof(verts[n].pos));
                    verts[n].count = (int)p->vertices[n].count;
                }
                verts[0].count = (int)p->face_count;
                rec->shadow_meshes[i].normal_counts = faces;
                rec->shadow_meshes[i].vert_counts = verts;
            }
        }
    }
    rec->joint = 0xFF;
}

static void build_texanims(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, const NwHgpAlloc *a)
{
    hobj->numtexanims = (int)pc->texanim_count;
    if (!pc->texanim_count) {
        return;
    }
    hobj->texanims = NEW(a, struct nutexanim_s, pc->texanim_count);
    for (uint32_t k = 0; k < pc->texanim_count; k++) {
        const NUHGOBJPCTEXANIM_s *in = &pc->texanims[k];
        struct nutexanim_s *anim = &hobj->texanims[k];
        anim->numtids = (short)in->frame_count;
        anim->tids = NEW(a, short, in->frame_count + 1);
        for (uint32_t f = 0; f < in->frame_count; f++) {
            anim->tids[f] = hobj->tids[in->frames[f]];
        }
        anim->mtl = hobj->mtls[in->material];
        anim->scriptname = (char *)(in->script ? in->script : "");
        anim->ntaname = (char *)(in->name ? in->name : "");
    }
}

void nw_hgp_build(struct NUHGOBJ_s *hobj, const NUHGOBJPC_s *pc, const NwHgpAlloc *alloc)
{
    build_materials(hobj, pc, alloc);
    build_skeleton(hobj, pc, alloc);
    build_layers(hobj, pc, alloc);
    build_shadow(hobj, pc, alloc);
    build_texanims(hobj, pc, alloc);
}

const NwVifMesh *nw_hgp_piece_mesh(const NwGpuMesh *piece, NwVifMesh *scratch)
{
    SDL_zerop(scratch);
    const NUHGOBJPC_s *pc = piece ? nw_modelpc_source(piece->pc) : NULL;
    if (!piece || piece->mesh.nverts || !pc || piece->pc_part >= pc->part_count) {
        return piece ? &piece->mesh : NULL;
    }
    return rigid_mesh(pc, &pc->parts[piece->pc_part], scratch) ? scratch : NULL;
}

const NwVifSkin *nw_hgp_piece_skin(const NwGpuSkin *piece, NwVifSkin *scratch)
{
    SDL_zerop(scratch);
    const NUHGOBJPC_s *pc = piece ? nw_modelpc_source(piece->pc) : NULL;
    if (!piece || piece->skin.nverts || !pc || piece->pc_part >= pc->part_count) {
        return piece ? &piece->skin : NULL;
    }
    return skin_mesh(pc, piece->pc_part, scratch) ? scratch : NULL;
}

/* --- NUWORLD_MODELPC=check ---------------------------------------------------------------------------------------- */

typedef struct Check {
    const char *file;
    uint32_t differences;
} Check;

static void differ(Check *c, const char *format, ...)
{
    if (c->differences++ < CHECK_LINES) {
        char line[256];
        va_list args;
        va_start(args, format);
        SDL_vsnprintf(line, sizeof(line), format, args);
        va_end(args);
        nw_log_warn(NW_LOG_LOAD, "hgp check: %s: %s", c->file, line);
    }
}

/* The twelve numbers bit for bit; the fourth column 0, 0, 0, 1 by value (the disc writes -0 in places). */
static bool same_matrix(const struct numtx_s *game, const float m[12])
{
    const float *g = (const float *)game;
    for (int r = 0; r < 4; r++) {
        if (SDL_memcmp(g + 4 * r, m + 3 * r, 3 * sizeof(float)) || g[4 * r + 3] != (r == 3 ? 1.0f : 0.0f)) {
            return false;
        }
    }
    return true;
}

static bool same_name(const char *a, const char *b)
{
    return SDL_strcmp(a ? a : "", b ? b : "") == 0;
}

static void check_skeleton(Check *c, const struct NUHGOBJ_s *h, const NUHGOBJPC_s *pc)
{
    if (h->num_joints != pc->joint_count || h->num_pois != pc->locator_count || h->num_layers != pc->layer_count) {
        differ(c, "%u joints, %u locators, %u layers; the .GHG has %u, %u, %u", pc->joint_count, pc->locator_count,
               pc->layer_count, h->num_joints, h->num_pois, h->num_layers);
        return;
    }
    for (uint32_t j = 0; j < pc->joint_count; j++) {
        const NUHGOBJPCJOINT_s *in = &pc->joints[j];
        const struct NUJOINTDATA_s *joint = &h->joints[j];
        if (!same_name(joint->name, in->name) || (u8)joint->parent_ix != (in->parent == NONE ? 0xFFu : in->parent) ||
            joint->flags != in->flags || SDL_memcmp(&joint->locator_offset, in->pivot, 12)) {
            differ(c, "joint %u (%s): name, parent, flags or pivot", j, in->name);
        }
        if (!same_matrix(&joint->orient, in->orient) || !same_matrix(&h->T[j], in->bind) ||
            !same_matrix(&h->INV_WT[j], in->inverse_bind)) {
            differ(c, "joint %u (%s): a matrix", j, in->name);
        }
    }
    for (uint32_t k = 0; k < pc->locator_count; k++) {
        const struct NUPOINTOFINTEREST_s *poi = &h->pois[k];
        if (!same_name(poi->name, pc->locators[k].name) || !same_matrix(&poi->offset, pc->locators[k].matrix) ||
            poi->parent_joint != (pc->locators[k].joint == NONE ? 0xFF : pc->locators[k].joint)) {
            differ(c, "locator %u (%s)", k, pc->locators[k].name);
        }
    }
    for (int kind = 0; kind < 2; kind++) {
        uint32_t n = kind ? h->num_poi_ixs : h->num_joint_ixs, limit = kind ? pc->locator_count : pc->joint_count;
        const u8 *table = kind ? h->poi_ixs : h->joint_ixs;
        if (n != slots(pc, (uint8_t)kind)) {
            differ(c, "%s slots: %u, the .GHG has %u", kind ? "locator" : "joint", slots(pc, (uint8_t)kind), n);
            continue;
        }
        for (uint32_t s = 0; s < n; s++) {
            uint32_t target = NuHGobjPCRole(pc, (uint8_t)kind, s);
            /* a number past the table is an empty slot to the game too */
            uint32_t game = table[s] < limit ? table[s] : NONE;
            if (target != game) {
                differ(c, "%s slot %u: %u, the .GHG says %u", kind ? "locator" : "joint", s, target, table[s]);
            }
        }
    }
    float bounds[12] = { h->sphere_radius, h->sphere_y, h->bbox_min.x, h->bbox_min.y, h->bbox_min.z, h->bbox_max.x,
                         h->bbox_max.y, h->bbox_max.z, h->cyl_y, h->cyl_height, h->cyl_radius, h->scale };
    float mine[12] = { pc->sphere[0], pc->sphere[1], pc->box[0], pc->box[1], pc->box[2], pc->box[3], pc->box[4],
                       pc->box[5], pc->cylinder[0], pc->cylinder[1], pc->cylinder[2], pc->scale };
    if (SDL_memcmp(bounds, mine, sizeof(bounds))) {
        differ(c, "bounds or scale");
    }
}

static void check_materials(Check *c, const struct NUHGOBJ_s *h, const NUHGOBJPC_s *pc)
{
    if (h->nummtl != (int)pc->material_count || h->numtid != (int)pc->texture_count) {
        differ(c, "%u materials, %u textures; the .GHG has %d, %d", pc->material_count, pc->texture_count, h->nummtl,
               h->numtid);
        return;
    }
    for (uint32_t k = 0; k < pc->texture_count; k++) {
        const NwGpuTex *t = nw_rndr_texture(h->tids[k]);
        if (t && (t->tex.levels[0].width != pc->textures[k].t.width || t->tex.levels[0].height != pc->textures[k].t.height)) {
            differ(c, "texture %u: %u x %u, the .GHG's is %u x %u", k, pc->textures[k].t.width,
                   pc->textures[k].t.height, t->tex.levels[0].width, t->tex.levels[0].height);
        }
    }
    for (uint32_t k = 0; k < pc->material_count; k++) {
        const NUGSCNPCMATERIAL_s *m = &pc->materials[k];
        const struct numtl_s *g = h->mtls[k];
        struct numtl_s mine;
        SDL_zero(mine);
        if (m->game_fx && !(m->game_fx & 0x80)) {
            /* the game's read handler has remade this one (glass, environment, highlight): only what says so is
               still the file's. The bridge hands the handler the same material, so the result is the same. */
            if (g->fxid != m->game_fx || g->special_id != m->game_id) {
                differ(c, "material %u (%s): its game effect", k, m->name);
            }
            continue;
        }
        int tid = m->tex[NUGSCNPC_TEX_BASE] == NONE ? 0 : h->tids[m->tex[NUGSCNPC_TEX_BASE]];
        material(m, tid, &mine);
        /* what the game draws with: an opaque material's alpha test does nothing; filter 3 is 0's */
        bool tested = g->attrib.alpha && g->attrib.atst;
        bool attrib = g->attrib.alpha == mine.attrib.alpha && (g->attrib.filter % 3 != 0) == (mine.attrib.filter != 0) &&
                      g->attrib.utc == mine.attrib.utc && g->attrib.vtc == mine.attrib.vtc &&
                      tested == (mine.attrib.atst != 0) &&
                      (!tested || (g->attrib.atst == mine.attrib.atst && g->attrib.aref == mine.attrib.aref &&
                                   g->attrib.afail == mine.attrib.afail));
        if (!attrib || g->tid != mine.tid || g->sort_pri != mine.sort_pri || g->uanmmode != mine.uanmmode ||
            g->vanmmode != mine.vanmmode || g->fxid != mine.fxid || g->special_id != mine.special_id) {
            differ(c, "material %u (%s): blend, test, filter, wrap, texture, order, UV modes or game bytes", k, m->name);
        }
        if (SDL_memcmp(&g->ambient, &mine.ambient, 12) || SDL_memcmp(&g->diffuse, &mine.diffuse, 12) ||
            SDL_memcmp(&g->alpha, &mine.alpha, 4) || SDL_memcmp(&g->du, &mine.du, 16) ||
            SDL_memcmp(&g->fx1, &mine.fx1, 4) || SDL_memcmp(&g->fx2, &mine.fx2, 4) ||
            SDL_memcmp(&g->fx3, &mine.fx3, 4) || SDL_memcmp(&g->fx4, &mine.fx4, 4)) {
            differ(c, "material %u (%s): a colour, opacity, UV or effect number", k, m->name);
        }
    }
}

/* A skin vertex as what moves it: position, normal, UV, the pairs that weigh, the normal's joint, its deltas. */
typedef struct SkinKey {
    float pos[3], nrm[3], uv[2];
    uint16_t weight[8];
    uint8_t joint[8], nrmjoint;
} SkinKey;

static void skin_key(const NwVifSkinVertex *v, SkinKey *k)
{
    SDL_zerop(k);
    SDL_memcpy(k->pos, v->pos, sizeof(k->pos));
    SDL_memcpy(k->nrm, v->nrm, sizeof(k->nrm));
    SDL_memcpy(k->uv, v->uv, sizeof(k->uv));
    k->nrmjoint = v->nrmjoint;
    for (int i = 0, n = 0; i < 8; i++) {
        if (v->weight[i]) { /* a pair of weight 0 moves nothing */
            k->weight[n] = v->weight[i];
            k->joint[n++] = v->joint[i];
        }
    }
}

/* Whether two skin vertices have the same deltas: the non-zero ones, whatever their order. */
static bool same_deltas(const NwVifSkin *a, const NwVifSkinVertex *va, const NwVifSkin *b, const NwVifSkinVertex *vb)
{
    static const float zero[3] = { 0, 0, 0 };
    uint32_t na = 0;
    for (uint32_t i = 0; i < va->ndeltas; i++) {
        const float *d = a->deltas[va->delta + i];
        if (!SDL_memcmp(d, zero, sizeof(zero))) {
            continue;
        }
        na++;
        bool found = false;
        for (uint32_t k = 0; k < vb->ndeltas && !found; k++) {
            found = SDL_memcmp(d, b->deltas[vb->delta + k], 4 * sizeof(float)) == 0;
        }
        if (!found) {
            return false;
        }
    }
    uint32_t nb = 0;
    for (uint32_t k = 0; k < vb->ndeltas; k++) {
        nb += SDL_memcmp(b->deltas[vb->delta + k], zero, sizeof(zero)) != 0;
    }
    return na == nb;
}

static bool same_skin_vertex(const NwVifSkin *a, uint32_t ia, const NwVifSkin *b, uint32_t ib)
{
    SkinKey ka, kb;
    skin_key(&a->verts[ia], &ka);
    skin_key(&b->verts[ib], &kb);
    return !SDL_memcmp(&ka, &kb, sizeof(ka)) && same_deltas(a, &a->verts[ia], b, &b->verts[ib]);
}

/* A disc piece against a part: triangle by triangle in order, the disc's degenerate strip triangles left out. */
static void check_piece(Check *c, const struct NUHGOBJ_s *h, const NUHGOBJPC_s *pc, const struct nugeom_s *geom,
                        uint32_t joint, uint32_t part)
{
    const NUHGOBJPCPART_s *p = &pc->parts[part];
    if (geom->mtl != h->mtls[p->material] || p->joint != joint) {
        differ(c, "part %u: material or joint", part);
        return;
    }
    uint32_t at = 0, want = p->indices / 3;
    bool equal = true;
    if (geom->dmastream) {
        const NwVifMesh *g = &((const NwGpuMesh *)geom->dmastream)->mesh;
        NwVifMesh mine;
        if (!rigid_mesh(pc, p, &mine)) {
            return;
        }
        equal = g->uvrow == mine.uvrow;
        for (uint32_t t = 0; t < g->ntris && equal; t++) {
            const NwVifVertex *v[3] = { &g->verts[g->tris[3 * t]], &g->verts[g->tris[3 * t + 1]],
                                        &g->verts[g->tris[3 * t + 2]] };
            if (!SDL_memcmp(v[0], v[1], sizeof(**v)) || !SDL_memcmp(v[1], v[2], sizeof(**v)) ||
                !SDL_memcmp(v[0], v[2], sizeof(**v))) {
                continue;
            }
            equal = at < want;
            for (int i = 0; i < 3 && equal; i++) {
                equal = SDL_memcmp(v[i], &mine.verts[mine.tris[3 * at + i]], sizeof(**v)) == 0;
            }
            at++;
        }
        nw_vif_free(&mine);
    } else {
        const NwVifSkin *g = &((const NwGpuSkin *)geom->skindma)->skin;
        NwVifSkin mine;
        if (!skin_mesh(pc, part, &mine)) {
            return;
        }
        for (uint32_t t = 0; t < g->ntris && equal; t++) {
            const uint32_t *i3 = &g->tris[3 * t];
            if (same_skin_vertex(g, i3[0], g, i3[1]) || same_skin_vertex(g, i3[1], g, i3[2]) ||
                same_skin_vertex(g, i3[0], g, i3[2])) {
                continue;
            }
            equal = at < want;
            for (int i = 0; i < 3 && equal; i++) {
                equal = same_skin_vertex(g, i3[i], &mine, mine.tris[3 * at + i]);
            }
            at++;
        }
        nw_vif_skin_free(&mine);
    }
    if (!equal || at != want) {
        differ(c, "part %u: its triangles are not the .GHG piece's (triangle %u of %u)", part, at, want);
    }
}

/* The .GHG's pieces in the order the game draws them, each against the next part of the layer. */
static void check_layers(Check *c, const struct NUHGOBJ_s *h, const NUHGOBJPC_s *pc)
{
    for (uint32_t k = 0; k < pc->layer_count && k < h->num_layers; k++) {
        const struct NULAYERDATA_s *layer = &h->layers[k];
        uint32_t part = pc->layers[k].first_part, end = part + pc->layers[k].parts, pieces = 0;
        for (int set = 0; set < 4; set++) {
            struct nugobj_s **joints = set == 0 ? layer->gobjs : set == 1 ? layer->blend_gobjs : NULL;
            uint32_t chains = set < 2 ? (joints ? pc->joint_count : 0) : 1;
            for (uint32_t j = 0; j < chains; j++) {
                const struct nugobj_s *gobj = set < 2 ? joints[j] : set == 2 ? layer->skin_gobj : layer->blend_skin_gobj;
                for (; gobj; gobj = gobj->next_gobj) {
                    for (const struct nugeom_s *geom = gobj->geom; geom; geom = geom->next) {
                        /* the game draws a geom's mesh under a joint and its skin in a chain, never the other */
                        if (set < 2 ? !geom->dmastream : !geom->skindma) {
                            continue;
                        }
                        pieces++;
                        if (part < end) {
                            check_piece(c, h, pc, geom, set < 2 ? j : NONE, part++);
                        }
                    }
                }
            }
        }
        if (pieces != pc->layers[k].parts) {
            differ(c, "layer %u: %u parts, the .GHG has %u pieces", k, pc->layers[k].parts, pieces);
        }
    }
}

static void *check_bytes(void *user, size_t size, size_t align)
{
    (void)align;
    void **list = user, **block = SDL_calloc(1, sizeof(void *) * 2 + size); /* a list to free, 16 bytes ahead */
    if (!block) {
        SDL_Log("hgp check: out of memory");
        SDL_TriggerBreakpoint();
        return NULL;
    }
    block[0] = *list;
    *list = block;
    return block + 2;
}

static void check_shadow(Check *c, const struct NUHGOBJ_s *h, const NUHGOBJPC_s *pc)
{
    void *blocks = NULL;
    NwHgpAlloc scratch = { check_bytes, NULL, &blocks };
    struct NUHGOBJ_s mine;
    SDL_zero(mine);
    build_shadow(&mine, pc, &scratch);
    const struct NUSHADOWDATA_s *a = h->shadow, *b = mine.shadow;
    if (!a != !b) {
        differ(c, "shadow shapes: one has them, the other not");
    }
    for (; a && b && (a->joint != 0xFF || b->joint != 0xFF); a++, b++) {
        if (a->joint != b->joint || a->nellipsoids != b->nellipsoids || a->ncylinders != b->ncylinders ||
            (a->nshadow_meshes != 0) != (b->nshadow_meshes != 0)) {
            differ(c, "shadow shapes of joint %u: counts (the .GHG's joint %u)", b->joint, a->joint);
            break;
        }
        bool equal = !a->nellipsoids || !SDL_memcmp(a->ellipsoids, b->ellipsoids, a->nellipsoids * sizeof(*a->ellipsoids));
        for (uint32_t i = 0; i < a->ncylinders && equal; i++) {
            const struct NUCYLINDER_s *x = &a->cylinders[i], *y = &b->cylinders[i];
            equal = !SDL_memcmp(&x->centre, &y->centre, 12) && !SDL_memcmp(&x->y_axis, &y->y_axis, 12) &&
                    !SDL_memcmp(&x->x_axis, &y->x_axis, 12) && !SDL_memcmp(&x->z_axis, &y->z_axis, 12);
        }
        if (equal && a->nshadow_meshes) {
            const struct nushadowvtx_s *fa = a->shadow_meshes[0].normal_counts, *fb = b->shadow_meshes[0].normal_counts;
            const struct nushadowvtx_s *va = a->shadow_meshes[0].vert_counts, *vb = b->shadow_meshes[0].vert_counts;
            int faces = va[0].count, verts = 0;
            equal = faces == vb[0].count;
            for (int i = 0; i < faces && equal; i++) {
                equal = !SDL_memcmp(&fa[i], &fb[i], sizeof(fa[i]));
                verts += fa[i].count;
            }
            for (int i = 0; i < verts && equal; i++) {
                equal = !SDL_memcmp(&va[i].pos, &vb[i].pos, sizeof(va[i].pos));
            }
        }
        if (!equal) {
            differ(c, "shadow shapes of joint %u: a number", a->joint);
        }
    }
    for (void **block = blocks, **next; block; block = next) {
        next = block[0];
        SDL_free(block);
    }
}

static void check_texanims(Check *c, const struct NUHGOBJ_s *h, const NUHGOBJPC_s *pc)
{
    if (h->numtexanims != (int)pc->texanim_count) {
        differ(c, "%u texture animations, the .GHG has %d", pc->texanim_count, h->numtexanims);
        return;
    }
    for (uint32_t k = 0; k < pc->texanim_count; k++) {
        const NUHGOBJPCTEXANIM_s *in = &pc->texanims[k];
        const struct nutexanim_s *anim = &h->texanims[k];
        bool equal = anim->numtids == (int)in->frame_count && anim->mtl == h->mtls[in->material] &&
                     same_name(anim->scriptname, in->script) && same_name(anim->ntaname, in->name);
        for (uint32_t f = 0; f < in->frame_count && equal; f++) {
            equal = anim->tids[f] == h->tids[in->frames[f]];
        }
        if (!equal) {
            differ(c, "texture animation %u (%s)", k, in->name ? in->name : "");
        }
    }
}

uint32_t nw_hgp_check(const struct NUHGOBJ_s *legacy, const NUHGOBJPC_s *pc, const char *file)
{
    Check c = { file, 0 };
    check_skeleton(&c, legacy, pc);
    check_materials(&c, legacy, pc);
    if (legacy->num_joints == pc->joint_count && legacy->nummtl == (int)pc->material_count) {
        check_layers(&c, legacy, pc);
        check_shadow(&c, legacy, pc);
        check_texanims(&c, legacy, pc);
    }
    if (c.differences > CHECK_LINES) {
        nw_log_warn(NW_LOG_LOAD, "hgp check: %s: %u differences in all", file, c.differences);
    } else if (!c.differences) {
        nw_log_info(NW_LOG_LOAD, "hgp check: %s: equal (%u parts, %u joints)", file, pc->part_count, pc->joint_count);
    }
    return c.differences;
}
