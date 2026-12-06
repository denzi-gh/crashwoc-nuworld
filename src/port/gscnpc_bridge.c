/* The one bridge between a PC scene (.GSP) and the game's struct nugscn_s (docs/gsp-spec.md, section 5). It makes
   the records the scene loader (src/port/nugscn.c) makes of a .GSC, in the same order, from the PC scene's tables:
   the game's code finds the same instances, specials, splines, animation state and object bounds. */
#include "port/gscnpc_bridge.h"

#include <SDL3/SDL.h>
#include <stdarg.h>

#include "gfx/packet.h"
#include "gfx/pcsky.h"
#include "gfx/pcvolume.h"
#include "gfx/scenepc.h"
#include "nu3d/nuanim.h"
#include "nu3d/nugobj.h"
#include "nu3d/nugscn.h"
#include "nu3d/nucamera.h"
#include "nu3d/numtl.h"
#include "game/visidat.h"
#include "nw_convert.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/skypc.h"
#include "port/nugscn.h"
#include "shim/shim.h"
#include "vfs/sha256.h"
#include "vfs/vfs.h"

#define PS2_POINTER 4u      /* a pointer's bytes in the game's heap */
#define REGISTRY_MAX 64u    /* scenes alive at once: world_scene[32], the cutscenes' and the hub's */
#define CHECK_REPORTS 12u   /* differences a check writes out before it only counts them */
#define GS_GEQUAL 5u        /* the alpha test of every transparent material of the disc */
#define GS_RGB_ONLY 3u
#define GS_KEEP 0u
#define GS_NEVER 0u
#define GS_ALWAYS 1u
#define LIGHTING_LAMBERT 0u /* attrib.lighting: TRI / TRIC by attrib.colour */
#define LIGHTING_ENV 1u
#define LIGHTING_BAKED 2u
#define LIGHTING_ALPHA 3u
#define FILTER_NEAREST 0u
#define FILTER_LINEAR 1u
#define FILTER_MIPMAP 2u
#define K_UNIT 16.0f        /* the GS's K is in sixteenths of a level */
#define SPECIAL_FLAG_DROPPED 1 /* the loader clears it */

typedef struct Entry {
    struct nugscn_s *scene;
    NUGSCNPC_s *pc;
    NwGpuScenePC *gpu;
    uint32_t *instance_node; /* the node of each instance */
    struct visidata_s *vis;  /* the game's visibility table made of the scene's (nw_gsp_visibility), one block */
    NUGSCNPCVIS_s *cells;
    struct numtx_s *cell_matrices; /* initial instance poses: externally moved objects bypass static cell culling */
    bool cell_trace;
    NwPcVolume volume;       /* IRRV + IRRP for the PC lighting; serial 0: the scene has none */
    uint8_t *sky_object;     /* per object: 1 when every node that shows it is sky artwork (NUGSCNPC_NODE_SKY) */
} Entry;

static Entry registry[REGISTRY_MAX];

NwGspMode nw_gsp_mode(void)
{
    const char *setting = SDL_getenv("NUWORLD_SCENEPC");
    if (setting && !SDL_strcmp(setting, "off")) {
        return NW_GSP_OFF;
    }
    if (setting && !SDL_strcmp(setting, "check")) {
        return NW_GSP_CHECK;
    }
    return NW_GSP_ON;
}

/* --- Reading ------------------------------------------------------------------------------------------------------ */

/* Whether pc was made of the .GSC the game would load, as the VFS serves it (its revision's bytes). */
static bool made_of_served(const NUGSCNPC_s *pc, const char *filename)
{
    if (pc->origin == NUGSCNPC_ORIGIN_AUTHORED) return true;
    char key[NW_VFS_PATH_MAX];
    NwVfsDevice device;
    const NwVfs *vfs = nw_shim_file_vfs();
    if (!vfs || !nw_vfs_map(filename, &device, key)) {
        return false;
    }
    NwVfsFile *file = nw_vfs_open(vfs, key, NW_VFS_READ);
    int64_t n = file ? nw_vfs_size(file) : -1;
    void *bytes = n >= 0 ? SDL_malloc(n ? (size_t)n : 1) : NULL;
    bool ok = bytes && nw_vfs_read(file, bytes, (size_t)n) == n;
    nw_vfs_close(file);
    uint8_t digest[NW_SHA256_SIZE];
    if (ok) {
        nw_sha256(bytes, (size_t)n, digest);
    }
    SDL_free(bytes);
    return ok && SDL_memcmp(digest, pc->sha256, NW_SHA256_SIZE) == 0;
}

NUGSCNPC_s *nw_gsp_read(const char *filename)
{
    char file[NW_VFS_PATH_MAX];
    size_t n = SDL_strlen(filename);
    if (n < 4 || n >= sizeof(file)) {
        return NULL;
    }
    SDL_memcpy(file, filename, n - 4);
    SDL_strlcpy(file + n - 4, ".gsp", sizeof(file) - (n - 4));
    size_t size = 0;
    void *bytes = nw_animpc_read(file, &size);
    if (!bytes) {
        return NULL;
    }
    NUCOREPCERROR_s error = { { 0 } };
    NUGSCNPC_s *pc = NuGScnPCIsFile(bytes, size) ? NuGScnPCLoad(bytes, size, file, &error) : NULL;
    if (!pc) {
        nw_log_warn(NW_LOG_LOAD, "gsp: %s: %s", file,
                    error.text[0] ? error.text : "not a GSP0 file");
    } else if (!made_of_served(pc, filename)) {
        nw_log_warn(NW_LOG_LOAD, "gsp: %s was made of other bytes than the %s the game serves (another revision?): "
                    "the .GSC is used", file, filename);
        NuGScnPCFree(pc);
        pc = NULL;
    }
    SDL_free(bytes);
    return pc;
}

/* --- Building ----------------------------------------------------------------------------------------------------- */

typedef struct Build {
    const NUGSCNPC_s *pc;
    const NwGspAlloc *alloc;
    bool ok;
    uint32_t *instance_of; /* each node's instance, or NUGSCNPC_NONE */
    uint32_t instances;
    char *names;           /* the name table: specials' and splines' names, as the loader keeps them (lower case) */
    uint32_t *special_name, *spline_name;
} Build;

static void *rec(Build *b, size_t ps2, size_t size, size_t align)
{
    if (!size) {
        return NULL;
    }
    void *p = b->alloc->record(b->alloc->user, ps2, size, align);
    b->ok &= p != NULL;
    return p;
}

#define REC(b, tag, n) \
    ((struct tag *)rec((b), (size_t)(n) * sizeof(nw_ps2_##tag), (size_t)(n) * sizeof(struct tag), _Alignof(struct tag)))
#define PTRS(b, type, n) ((type **)rec((b), (size_t)(n) * PS2_POINTER, (size_t)(n) * sizeof(type *), _Alignof(type *)))

static void matrix4(const float m[12], struct numtx_s *out)
{
    *out = (struct numtx_s){ m[0], m[1], m[2], 0.0f, m[3], m[4], m[5], 0.0f,
                             m[6], m[7], m[8], 0.0f, m[9], m[10], m[11], 1.0f };
}

static uint32_t append_name(char *table, uint32_t *at, const char *name)
{
    uint32_t start = *at;
    for (const char *c = name; *c; c++) {
        table[(*at)++] = (char)(*c >= 'A' && *c <= 'Z' ? *c + 0x20 : *c);
    }
    table[(*at)++] = 0;
    return start;
}

static void build_names(Build *b)
{
    const NUGSCNPC_s *pc = b->pc;
    size_t size = 1;
    for (uint32_t k = 0; k < pc->special_count; k++) {
        size += SDL_strlen(pc->specials[k].name) + 1;
    }
    for (uint32_t k = 0; k < pc->spline_count; k++) {
        size += SDL_strlen(pc->splines[k].name) + 1;
    }
    b->names = rec(b, size, size, 1);
    b->special_name = SDL_calloc(pc->special_count + 1, sizeof(uint32_t));
    b->spline_name = SDL_calloc(pc->spline_count + 1, sizeof(uint32_t));
    if (!b->names || !b->special_name || !b->spline_name) {
        b->ok = false;
        return;
    }
    uint32_t at = 1;
    for (uint32_t k = 0; k < pc->special_count; k++) {
        b->special_name[k] = append_name(b->names, &at, pc->specials[k].name);
    }
    for (uint32_t k = 0; k < pc->spline_count; k++) {
        b->spline_name[k] = append_name(b->names, &at, pc->splines[k].name);
    }
}

static unsigned lighting_of(uint8_t shading, unsigned *colour)
{
    *colour = 1;
    switch (shading) {
    case NUGSCNPC_LAMBERT:
        *colour = 0;
        return LIGHTING_LAMBERT;
    case NUGSCNPC_LAMBERT_ADD:
        return LIGHTING_LAMBERT;
    case NUGSCNPC_LAMBERT_ALPHA:
        return LIGHTING_ALPHA;
    case NUGSCNPC_ENV:
        return LIGHTING_ENV;
    default:
        return LIGHTING_BAKED;
    }
}

/* L of a lod scale 2^L (0-3). */
static unsigned char lod_shift(float scale)
{
    unsigned char l = 0;
    while (l < 3 && scale >= 2.0f) {
        scale *= 0.5f;
        l++;
    }
    return l;
}

/* The game-facing part of a material: what the game's code reads (attributes, fxid, special_id, colours, the UV
   animation's numbers). It is never drawn: no state block, no texture, not in the material lists. */
static void build_material(const NUGSCNPCMATERIAL_s *m, bool ot, struct numtl_s *mtl)
{
    unsigned colour;
    mtl->attrib.alpha = m->alpha;
    mtl->attrib.filter = m->mip ? FILTER_MIPMAP : m->filter ? FILTER_LINEAR : FILTER_NEAREST;
    mtl->attrib.utc = m->wrap[0] == NUGSCNPC_WRAP_CLAMP;
    mtl->attrib.vtc = m->wrap[1] == NUGSCNPC_WRAP_CLAMP;
    mtl->attrib.lighting = lighting_of(m->shading, &colour);
    mtl->attrib.colour = colour;
    /* A blended material's test is always on in the game's state (ate follows the blend): none is GS ALWAYS, mask
       drops what fails, never is the GS's NEVER with nothing kept. Every transparent material of the disc is a depth
       cutoff. */
    if (m->test == NUGSCNPC_TEST_DEPTH_CUTOFF || m->test == NUGSCNPC_TEST_MASK) {
        mtl->attrib.atst = GS_GEQUAL;
        mtl->attrib.aref = (unsigned)SDL_lroundf(m->cutoff * 128.0f);
        mtl->attrib.afail = m->test == NUGSCNPC_TEST_DEPTH_CUTOFF ? GS_RGB_ONLY : GS_KEEP;
    } else if (m->test == NUGSCNPC_TEST_NEVER) {
        mtl->attrib.atst = GS_NEVER;
        mtl->attrib.afail = GS_KEEP;
    } else if (m->alpha != NUGSCNPC_OPAQUE) {
        mtl->attrib.atst = GS_ALWAYS;
    }
    mtl->attrib.ot = ot;
    mtl->attrib.shade = 1;
    mtl->diffuse = (struct nucolour3_s){ m->diffuse[0], m->diffuse[1], m->diffuse[2] };
    mtl->alpha = m->diffuse[3];
    mtl->ambient = (struct nucolour3_s){ m->ambient[0], m->ambient[1], m->ambient[2] };
    mtl->tid = 0;
    mtl->sort_pri = m->order;
    mtl->K = (short)SDL_lroundf(m->lod_base * K_UNIT);
    mtl->L = lod_shift(m->lod_scale);
    mtl->uanmmode = m->uv_mode[0];
    mtl->vanmmode = m->uv_mode[1];
    mtl->du = m->uv_d[0];
    mtl->dv = m->uv_d[1];
    mtl->su = m->uv_s[0];
    mtl->sv = m->uv_s[1];
    mtl->fxid = m->game_fx;
    mtl->special_id = m->game_id;
    mtl->fx1.f32 = m->fx_params[0];
    mtl->fx2.f32 = m->fx_params[1];
    mtl->fx3.f32 = m->fx_params[2];
    mtl->fx4.f32 = m->fx_params[3];
}

static void build_materials(Build *b, struct nugscn_s *scene)
{
    const NUGSCNPC_s *pc = b->pc;
    scene->nummtl = (int)pc->material_count;
    scene->mtls = PTRS(b, struct numtl_s, pc->material_count);
    struct numtl_s *mtls = REC(b, numtl_s, pc->material_count);
    if (!b->ok) {
        return;
    }
    for (uint32_t k = 0; k < pc->material_count; k++) {
        bool ot = false;
        for (uint32_t m = 0; m < pc->mesh_count && !ot; m++) {
            ot = pc->meshes[m].material == k && (pc->meshes[m].flags & NUGSCNPC_MESH_SORTED);
        }
        build_material(&pc->materials[k], ot, &mtls[k]);
        scene->mtls[k] = &mtls[k];
    }
}

/* One game object an object: its bounds, no geoms. All in one array, so that the bridge knows its own. */
static void build_objects(Build *b, struct nugscn_s *scene)
{
    const NUGSCNPC_s *pc = b->pc;
    scene->numgobj = (int)pc->object_count;
    scene->gobjs = PTRS(b, struct nugobj_s, pc->object_count);
    struct nugobj_s *gobjs = REC(b, nugobj_s, pc->object_count);
    if (!b->ok) {
        return;
    }
    for (uint32_t k = 0; k < pc->object_count; k++) {
        const NUGSCNPCOBJECT_s *o = &pc->objects[k];
        struct nugobj_s *g = &gobjs[k];
        g->ngobjs = 1;
        g->type = o->sets ? 1 : 0;
        g->min = (struct nuvec_s){ o->box[0], o->box[1], o->box[2] };
        g->max = (struct nuvec_s){ o->box[3], o->box[4], o->box[5] };
        nw_gscn_gobj_bounds(g);
        scene->gobjs[k] = g;
    }
}

static void build_instances(Build *b, struct nugscn_s *scene)
{
    const NUGSCNPC_s *pc = b->pc;
    uint32_t animated = 0;
    for (uint32_t n = 0; n < pc->node_count; n++) {
        b->instance_of[n] = pc->nodes[n].object == NUGSCNPC_NONE ? NUGSCNPC_NONE : b->instances++;
        animated += pc->nodes[n].object != NUGSCNPC_NONE && pc->nodes[n].anim != NUGSCNPC_NONE;
    }
    scene->numinstance = (int)b->instances;
    scene->instances = REC(b, nuinstance_s, b->instances);
    struct nuinstanim_s *anims = REC(b, nuinstanim_s, animated);
    scene->instanimblock = anims;
    scene->instanimdata = PTRS(b, struct nuanimdata_s, pc->clip_count);
    struct nuanimdata_s *data = REC(b, nuanimdata_s, pc->clip_count);
    if (!b->ok) {
        return;
    }
    for (uint32_t c = 0; c < pc->clip_count; c++) {
        data[c].time = pc->clips[c].length; /* what the game's code reads of a clip (edanim, animpc_objects) */
        scene->instanimdata[c] = &data[c];
    }
    for (uint32_t n = 0; n < pc->node_count; n++) {
        if (b->instance_of[n] == NUGSCNPC_NONE) {
            continue;
        }
        const NUGSCNPCNODE_s *node = &pc->nodes[n];
        struct nuinstance_s *inst = &scene->instances[b->instance_of[n]];
        float world[12];
        NuGScnPCNodeWorld(pc, n, NULL, world);
        matrix4(world, &inst->mtx);
        inst->objid = (int)node->object;
        inst->flags.visible = node->flags & NUGSCNPC_NODE_VISIBLE ? -1 : 0;
        inst->flags.visitest = -1;
        if (node->anim != NUGSCNPC_NONE) {
            const NUGSCNPCPLAYER_s *p = &pc->players[node->anim];
            struct nuinstanim_s *anim = anims++;
            anim->mtx = inst->mtx;
            anim->tfactor = p->speed;
            anim->tfirst = p->wait;
            anim->tinterval = p->pause;
            anim->ltime = p->start;
            anim->flagword = (int)p->flags;
            anim->anim_ix = (unsigned char)p->clip;
            inst->anim = anim;
        }
    }
}

static void build_specials(Build *b, struct nugscn_s *scene)
{
    const NUGSCNPC_s *pc = b->pc;
    scene->numspecial = (int)pc->special_count;
    scene->specials = REC(b, nuspecial_s, pc->special_count);
    for (uint32_t k = 0; b->ok && k < pc->special_count; k++) {
        uint32_t instance = b->instance_of[pc->specials[k].node];
        if (instance == NUGSCNPC_NONE) {
            nw_log_warn(NW_LOG_LOAD, "gsp: special %s: its node has no object", pc->specials[k].name);
            b->ok = false;
            return;
        }
        struct nuspecial_s *s = &scene->specials[k];
        s->instance = &scene->instances[instance];
        s->mtx = s->instance->mtx;
        s->name = b->names + b->special_name[k];
        s->flags = pc->specials[k].flags & ~SPECIAL_FLAG_DROPPED;
    }
}

static void build_splines(Build *b, struct nugscn_s *scene)
{
    const NUGSCNPC_s *pc = b->pc;
    scene->numsplines = (int)pc->spline_count;
    scene->splines = REC(b, nugspline_s, pc->spline_count);
    for (uint32_t k = 0; b->ok && k < pc->spline_count; k++) {
        const NUGSCNPCSPLINE_s *src = &pc->splines[k];
        struct nugspline_s *s = &scene->splines[k];
        s->len = (short)src->count;
        s->name = b->names + b->spline_name[k];
        s->ptsize = (short)FindSplinePtSize(s->name);
        s->pts = b->alloc->bytes(b->alloc->user, (size_t)s->ptsize * s->len, 4);
        if (!s->pts && s->len) {
            b->ok = false;
            return;
        }
        for (uint32_t i = 0; i < src->count; i++) {
            SDL_memcpy(s->pts + (size_t)i * s->ptsize, pc->points[src->first + i], sizeof(struct nuvec_s));
        }
    }
}

struct nugscn_s *nw_gsp_build(const NUGSCNPC_s *pc, const NwGspAlloc *alloc)
{
    Build b = { .pc = pc, .alloc = alloc, .ok = true };
    b.instance_of = SDL_calloc(pc->node_count + 1, sizeof(uint32_t));
    struct nugscn_s *scene = REC(&b, nugscn_s, 1);
    if (scene && b.instance_of) {
        build_names(&b);
        scene->nametable = b.names;
        build_materials(&b, scene);
        build_objects(&b, scene);
        if (b.ok) {
            build_instances(&b, scene);
        }
        if (b.ok) {
            build_specials(&b, scene);
            build_splines(&b, scene);
        }
    }
    SDL_free(b.instance_of);
    SDL_free(b.special_name);
    SDL_free(b.spline_name);
    return b.ok && scene ? scene : NULL;
}

/* --- The scenes alive --------------------------------------------------------------------------------------------- */

/* Each instance's node: the nodes with an object, in order (build_instances). */
static uint32_t *instance_nodes(const struct nugscn_s *scene, const NUGSCNPC_s *pc)
{
    uint32_t *instance_node = SDL_calloc((size_t)scene->numinstance + 1, sizeof(uint32_t));
    uint32_t at = 0;
    for (uint32_t n = 0; instance_node && n < pc->node_count; n++) {
        if (pc->nodes[n].object != NUGSCNPC_NONE) {
            instance_node[at++] = n;
        }
    }
    return instance_node;
}

/* The objects only sky nodes show: the game may draw them at a matrix of its own (a dome that follows the camera),
   so the object tells, not the instance. NULL: the scene has no sky artwork. */
static uint8_t *sky_objects(const NUGSCNPC_s *pc)
{
    bool any = false;
    for (uint32_t n = 0; n < pc->node_count && !any; n++) {
        any = pc->nodes[n].object != NUGSCNPC_NONE && (pc->nodes[n].flags & NUGSCNPC_NODE_SKY);
    }
    uint8_t *sky = any ? SDL_calloc(pc->object_count ? pc->object_count : 1, 1) : NULL;
    for (uint32_t n = 0; sky && n < pc->node_count; n++) {
        if (pc->nodes[n].object < pc->object_count && (pc->nodes[n].flags & NUGSCNPC_NODE_SKY)) {
            sky[pc->nodes[n].object] = 1;
        }
    }
    for (uint32_t n = 0; sky && n < pc->node_count; n++) {
        if (pc->nodes[n].object < pc->object_count && !(pc->nodes[n].flags & NUGSCNPC_NODE_SKY)) {
            sky[pc->nodes[n].object] = 0;
        }
    }
    return sky;
}

void nw_gsp_register(struct nugscn_s *scene, NUGSCNPC_s *pc, NwGpuScenePC *gpu)
{
    for (uint32_t k = 0; k < REGISTRY_MAX; k++) {
        if (!registry[k].pc) {
            registry[k] = (Entry){ .scene=scene, .pc=pc, .gpu=gpu, .instance_node=instance_nodes(scene,pc),
                                   .cells=NuGScnPCVisCreate(pc), .sky_object=sky_objects(pc) };
            if (registry[k].cells) {
                registry[k].cell_matrices=SDL_malloc((size_t)scene->numinstance*sizeof(struct numtx_s));
                for (int i=0;registry[k].cell_matrices && i<scene->numinstance;i++)
                    registry[k].cell_matrices[i]=scene->instances[i].mtx;
            }
            if (pc->has_volume) {
                /* The probes live with the PC scene; the lighting copies them when the serial is new to it. */
                static uint32_t serial;
                const NUGSCNPCVOLUME_s *v = &pc->volume;
                NwPcVolume *to = &registry[k].volume;
                SDL_memcpy(to->origin, v->origin, sizeof(to->origin));
                to->cell = v->cell;
                SDL_memcpy(to->n, v->n, sizeof(to->n));
                to->flags = v->flags;
                to->probe = (const float(*)[16])v->probes;
                to->response = (const float(*)[16])v->responses;
                SDL_memcpy(to->moment, v->moment, sizeof(to->moment));
                to->serial = ++serial ? serial : ++serial;
            }
            return;
        }
    }
    nw_log_error(NW_LOG_LOAD, "gsp: more than %u PC scenes at once", REGISTRY_MAX);
}

void nw_gsp_unregister(void *pc)
{
    for (uint32_t k = 0; k < REGISTRY_MAX; k++) {
        if (registry[k].pc == pc) {
            SDL_free(registry[k].instance_node);
            SDL_free(registry[k].vis);
            NuGScnPCVisFree(registry[k].cells);
            SDL_free(registry[k].cell_matrices);
            SDL_free(registry[k].sky_object);
            registry[k] = (Entry){ 0 };
        }
    }
    NuGScnPCFree(pc);
}

uint32_t nw_gsp_scene_count(void)
{
    uint32_t n = 0;
    for (uint32_t k = 0; k < REGISTRY_MAX; k++) {
        n += registry[k].pc != NULL;
    }
    return n;
}

static const Entry *entry_of(const struct nugscn_s *scene)
{
    for (uint32_t k = 0; scene && k < REGISTRY_MAX; k++) {
        if (registry[k].scene == scene) {
            return &registry[k];
        }
    }
    return NULL;
}

const NUGSCNPC_s *nw_gsp_of(const struct nugscn_s *scene)
{
    const Entry *e = entry_of(scene);
    return e ? e->pc : NULL;
}

/* A converted scene's node N is the .GSC's instance N ("node%04d", docs/gsp-spec.md section 5.6). */
static struct nuinstance_s *converted_node(const struct nugscn_s *scene, const char *name)
{
    if (SDL_strncmp(name, "node", 4) != 0 || SDL_strlen(name) < 8) {
        return NULL;
    }
    int n = 0;
    for (const char *c = name + 4; *c; c++) {
        if (*c < '0' || *c > '9' || n > 9999999) {
            return NULL;
        }
        n = n * 10 + (*c - '0');
    }
    char again[16];
    SDL_snprintf(again, sizeof(again), "node%04d", n);
    return !SDL_strcmp(again, name) && n < scene->numinstance ? &scene->instances[n] : NULL;
}

struct nuinstance_s *nw_gsp_node_instance(const struct nugscn_s *scene, const char *name, bool *named)
{
    *named = false;
    if (!scene || !name || !name[0]) {
        return NULL;
    }
    const Entry *e = entry_of(scene);
    if (!e) {
        struct nuinstance_s *inst = converted_node(scene, name);
        *named = inst != NULL;
        return inst;
    }
    struct nuinstance_s *found = NULL;
    for (uint32_t n = 0; n < e->pc->node_count; n++) {
        if (e->pc->nodes[n].name && !SDL_strcmp(e->pc->nodes[n].name, name)) {
            *named = true;
        }
    }
    for (int i = 0; e->instance_node && i < scene->numinstance; i++) {
        const char *node = e->pc->nodes[e->instance_node[i]].name;
        if (node && !SDL_strcmp(node, name)) {
            if (found) {
                return NULL;
            }
            found = &scene->instances[i];
        }
    }
    return found;
}

/* The scene whose objects hold gobj (one array a scene), and its row. */
static Entry *entry_of_object(const struct nugobj_s *gobj, uint32_t *object)
{
    for (uint32_t k = 0; gobj && k < REGISTRY_MAX; k++) {
        Entry *e = &registry[k];
        if (!e->pc || !e->scene->numgobj) {
            continue;
        }
        const struct nugobj_s *first = e->scene->gobjs[0];
        if (gobj >= first && gobj < first + e->scene->numgobj) {
            *object = (uint32_t)(gobj - first);
            return e;
        }
    }
    return NULL;
}

bool nw_gsp_object(const struct nugobj_s *gobj, const NUGSCNPC_s **pc, uint32_t *object)
{
    const Entry *e = entry_of_object(gobj, object);
    if (e) {
        *pc = e->pc;
    }
    return e != NULL;
}

bool nw_gsp_object_has_mtl(const struct nugobj_s *gobj, bool (*test)(const struct numtl_s *mtl))
{
    uint32_t object;
    const Entry *e = entry_of_object(gobj, &object);
    if (!e) {
        return false;
    }
    const NUGSCNPCOBJECT_s *o = &e->pc->objects[object];
    for (uint32_t m = 0; m < o->meshes; m++) {
        if (test(e->scene->mtls[e->pc->meshes[o->first_mesh + m].material])) {
            return true;
        }
    }
    for (uint32_t k = 0; k < o->sets; k++) {
        if (test(e->scene->mtls[e->pc->sprite_sets[o->first_set + k].material])) {
            return true;
        }
    }
    return false;
}

bool nw_gsp_draw_object(struct nugobj_s *gobj, struct numtx_s *wm, int *clip)
{
    uint32_t object;
    Entry *e = entry_of_object(gobj, &object);
    if (!e) {
        return false;
    }
    /* A level's sky profile with a gradient (docs/formats/sky.md) draws in the place of the scene's sky nodes: the
       first one a view draws gives the gradient its place among the frame's draws, and none of them draws itself.
       The instance, its animation and its name stay the game's. */
    if (e->sky_object && e->sky_object[object]) {
        NwPcSky sky;
        if (nw_skypc_background(&sky)) {
            uint32_t parts[4], row = 0, triangles = 0;
            if (e->gpu && nw_scenepc_object_parts(e->gpu, object, parts) && parts[1] + parts[3]) {
                nw_scenepc_part_info(e->gpu, parts[1] ? parts[0] : nw_scenepc_mesh_count(e->gpu) + parts[2], &row,
                                     &triangles);
                nw_rndr_pc_sky(&sky, e->scene->mtls[row]);
            }
            *clip = 1;
            return true;
        }
    }
    bool hidden=false;
    const char *option=SDL_getenv("NUWORLD_ROOMVIS");
    if (e->cells && e->cell_matrices && (!option || SDL_strcmp(option,"off"))) {
        uintptr_t base=(uintptr_t)e->scene->instances, at=(uintptr_t)wm;
        size_t bytes=(size_t)e->scene->numinstance*sizeof(*e->scene->instances);
        if (at>=base && at-base<bytes && (at-base)%sizeof(*e->scene->instances)==0 && e->instance_node) {
            uint32_t instance=(uint32_t)((at-base)/sizeof(*e->scene->instances));
            struct nuvec_s eye;
            NuCameraGetTrans(&eye);
            if (!e->scene->instances[instance].anim && !SDL_memcmp(wm,&e->cell_matrices[instance],sizeof(*wm)) &&
                NuGScnPCVisAt(e->pc,e->cells,&eye.x)) hidden=!NuGScnPCVisNode(e->cells,e->instance_node[instance]);
        }
    }
    if (hidden && option && !SDL_strcmp(option,"trace") && !e->cell_trace) {
        nw_log_info(NW_LOG_LOAD,"gsp: portal/PVS colour culling active; shadow casters retained");
        e->cell_trace=true;
    }
    *clip = e->gpu ? nw_scenepc_object(e->gpu, object, e->scene->mtls, e->pc->objects[object].box, gobj, wm, hidden) : 0;
    /* The scene's irradiance volume goes to the PC lighting in each frame the scene draws (section 5.5); a frame
       starts with none, and the first scene with one that draws gives it. Whether it lights is the lighting's call. */
    if (e->volume.serial && !nw_packet_building()->pcvolume.serial) {
        nw_rndr_pc_volume(&e->volume);
        /* One that has its responses follows the level's sky profile (docs/formats/sky.md). */
        float colour[4][3];
        if (e->volume.response && nw_skypc_volume(colour)) {
            nw_rndr_pc_volume_sky(colour);
        }
    }
    if ((e->pc->has_environment || e->pc->probe_count) && !nw_packet_building()->pcenvironment)
        nw_packet_building()->pcenvironment=e->gpu;
    return true;
}

bool nw_gsp_portal_open(struct nugscn_s *scene,const char *name,bool open)
{
    if (!name) return false;
    for (uint32_t k=0;k<REGISTRY_MAX;k++) if (registry[k].scene==scene && registry[k].pc) {
        Entry *e=&registry[k];
        for (uint32_t p=0;p<e->pc->portal_count;p++)
            if (e->pc->portals[p].name && !SDL_strcmp(name,e->pc->portals[p].name))
                return NuGScnPCPortalOpen(e->pc,e->cells,p,open);
    }
    return false;
}

/* --- Animations --------------------------------------------------------------------------------------------------- */

/* The PS2's two habits that change a pose, imitated only by the check (section 9.4) so that it can tell them from a real
   difference; the game's PC path has neither. NuAnimDataCalcTime reads a clip at length - 0.01 from its last frame
   on. And NuGScnUpdate never sets the frame of a clip still waiting: register $f20 keeps the frame of the instance it
   updated before (the loop goes down), so a waiting clip shows that one; the first of a pass shows the caller's
   register, which nothing can tell (unknown[i]). */
typedef struct Habits {
    bool have;    /* a frame was set in this pass */
    float frame;  /* the last one */
    bool *unknown;
} Habits;

/* NuGScnUpdate's loop, the PC way: the step on the state the game holds (and changes: edanim, AMT, OBT), the matrix
   from the clip under the node's parents (the position the game adds). instance_node gives each instance's node. */
static void step_instances(struct nugscn_s *scene, const NUGSCNPC_s *pc, const uint32_t *instance_node, float dt,
                           Habits *habits)
{
    if (habits) {
        habits->have = false;
    }
    for (int i = scene->numinstance - 1; instance_node && i >= 0; i--) {
        struct nuinstance_s *inst = &scene->instances[i];
        struct nuinstanim_s *anim = inst->anim;
        if (!(inst->flags.visible & inst->flags.visitest) || !anim || anim->anim_ix >= pc->clip_count) {
            continue;
        }
        const NUGSCNPCCLIP_s *clip = &pc->clips[anim->anim_ix];
        NUGSCNPCPLAYER_s player = { anim->anim_ix, anim->tfactor, anim->tfirst, anim->tinterval, anim->ltime, 0 };
        NUGSCNPCPLAYSTATE_s state = { anim->ltime, (uint32_t)anim->flagword & NUGSCNPC_PLAYER_FLAGS };
        float frame = NuGScnPCPlayerStep(&player, clip, &state, dt);
        anim->ltime = state.time;
        anim->flagword = (int)(((uint32_t)anim->flagword & ~(uint32_t)NUGSCNPC_PLAYER_FLAGS) | state.flags);
        if (habits) {
            bool waiting = (state.flags & (NUGSCNPC_PLAY | NUGSCNPC_WAITING)) == (NUGSCNPC_PLAY | NUGSCNPC_WAITING);
            habits->unknown[i] = waiting && !habits->have;
            frame = waiting && habits->have ? habits->frame : frame;
            habits->frame = frame;
            habits->have = true;
            float length = clip->length;
            frame = frame >= length && length != 1.0f ? length - 0.01f : frame;
        }
        float local[12], world[12];
        NuGScnPCClipMatrix(clip, frame, local);
        NuGScnPCNodeWorld(pc, instance_node[i], local, world);
        matrix4(world, &anim->mtx);
    }
}

void nw_gsp_update(struct nugscn_s *scene, const NUGSCNPC_s *pc, float dt)
{
    const Entry *e = entry_of(scene);
    if (e) {
        step_instances(scene, pc, e->instance_node, dt, NULL);
    }
}

/* --- Check -------------------------------------------------------------------------------------------------------- */

typedef struct CheckMemory {
    void **blocks;
    size_t count, cap;
} CheckMemory;

static void *check_keep(CheckMemory *m, void *p)
{
    if (p && m->count == m->cap) {
        size_t cap = m->cap ? m->cap * 2 : 64;
        void **blocks = SDL_realloc(m->blocks, cap * sizeof(*blocks));
        if (!blocks) {
            SDL_free(p);
            return NULL;
        }
        m->blocks = blocks;
        m->cap = cap;
    }
    if (p) {
        m->blocks[m->count++] = p;
    }
    return p;
}

static void *check_record(void *user, size_t ps2size, size_t size, size_t align)
{
    (void)ps2size, (void)align;
    return check_keep(user, SDL_calloc(1, size));
}

static void *check_bytes(void *user, size_t size, size_t align)
{
    (void)align;
    return check_keep(user, SDL_calloc(1, size ? size : 1));
}

typedef struct Report {
    const char *file;
    uint32_t differences;
} Report;

static void differ(Report *r, const char *format, ...)
{
    if (r->differences++ < CHECK_REPORTS) {
        char text[256];
        va_list args;
        va_start(args, format);
        SDL_vsnprintf(text, sizeof(text), format, args);
        va_end(args);
        nw_log_warn(NW_LOG_LOAD, "gsp check %s: %s", r->file, text);
    }
}

static bool same(const void *a, const void *b, size_t n)
{
    return SDL_memcmp(a, b, n) == 0;
}

/* The first element that differs, -1 none: bit for bit, but the fourth column by value. The disc has -0 there in
   some instances; the GSP's 3 x 4 matrix leaves the column out (docs/gsp-spec.md, section 8.3), and the game only
   reads it in sums and products where -0 and +0 give the same value. */
static int matrix_difference(const struct numtx_s *a, const struct numtx_s *b)
{
    const float *x = (const float *)a, *y = (const float *)b;
    for (int k = 0; k < 16; k++) {
        bool fourth = (k & 3) == 3;
        if (fourth ? x[k] != y[k] : !same(&x[k], &y[k], sizeof(float))) {
            return k;
        }
    }
    return -1;
}

static void check_instances(Report *r, const struct nugscn_s *a, const struct nugscn_s *b)
{
    for (int i = 0; i < a->numinstance && i < b->numinstance; i++) {
        const struct nuinstance_s *x = &a->instances[i], *y = &b->instances[i];
        int at = matrix_difference(&x->mtx, &y->mtx);
        if (at >= 0) {
            differ(r, "instance %d: matrix element %d, %g against %g", i, at, ((const float *)&x->mtx)[at],
                   ((const float *)&y->mtx)[at]);
            continue;
        }
        if (x->objid != y->objid || x->flags.visible != y->flags.visible || (x->anim == NULL) != (y->anim == NULL)) {
            differ(r, "instance %d: object %d/%d, visible %d/%d, animated %d/%d", i, x->objid, y->objid,
                   x->flags.visible, y->flags.visible, x->anim != NULL, y->anim != NULL);
            continue;
        }
        if (x->anim) {
            const struct nuinstanim_s *p = x->anim, *q = y->anim;
            if (matrix_difference(&p->mtx, &q->mtx) >= 0 || p->tfactor != q->tfactor || p->tfirst != q->tfirst ||
                p->tinterval != q->tinterval || p->ltime != q->ltime ||
                (p->flagword & NUGSCNPC_PLAYER_FLAGS) != (q->flagword & NUGSCNPC_PLAYER_FLAGS) ||
                !a->instanimdata || !a->instanimdata[p->anim_ix] ||
                a->instanimdata[p->anim_ix]->time != b->instanimdata[q->anim_ix]->time) {
                differ(r, "instance %d: its animation's state or length", i);
            }
        }
    }
}

static void check_specials(Report *r, const struct nugscn_s *a, const struct nugscn_s *b)
{
    for (int k = 0; k < a->numspecial && k < b->numspecial; k++) {
        const struct nuspecial_s *x = &a->specials[k], *y = &b->specials[k];
        if (SDL_strcmp(x->name, y->name) || x->instance - a->instances != y->instance - b->instances ||
            x->flags != y->flags || matrix_difference(&x->mtx, &y->mtx) >= 0) {
            differ(r, "special %d %s: name, instance, flags or matrix", k, x->name);
        }
    }
}

static void check_splines(Report *r, const struct nugscn_s *a, const struct nugscn_s *b)
{
    for (int k = 0; k < a->numsplines && k < b->numsplines; k++) {
        const struct nugspline_s *x = &a->splines[k], *y = &b->splines[k];
        if (SDL_strcmp(x->name, y->name) || x->len != y->len || x->ptsize != y->ptsize) {
            differ(r, "spline %d %s: name, length %d/%d or point size", k, x->name, x->len, y->len);
            continue;
        }
        for (int i = 0; i < x->len; i++) {
            const float *p = (const float *)(x->pts + (size_t)i * x->ptsize);
            const float *q = (const float *)(y->pts + (size_t)i * y->ptsize);
            if (!same(p, q, sizeof(struct nuvec_s))) {
                differ(r, "spline %d %s: point %d (%g %g %g / %g %g %g)", k, x->name, i, p[0], p[1], p[2], q[0], q[1],
                       q[2]);
                break;
            }
        }
    }
}

static void check_objects(Report *r, const struct nugscn_s *a, const struct nugscn_s *b)
{
    for (int k = 0; k < a->numgobj && k < b->numgobj; k++) {
        const struct nugobj_s *x = a->gobjs[k], *y = b->gobjs[k];
        if (!same(&x->min, &y->min, sizeof(x->min)) || !same(&x->max, &y->max, sizeof(x->max)) ||
            !same(&x->cntr, &y->cntr, sizeof(x->cntr)) || x->cntr_r != y->cntr_r || x->r2 != y->r2 ||
            x->type != y->type || x->ngobjs != y->ngobjs) {
            differ(r, "object %d: bounds, type or sub-objects", k);
        }
    }
}

/* What the bridge sets of a material; a material the game's effects took (fxid) may have been changed by them. */
static void check_materials(Report *r, const struct nugscn_s *a, const struct nugscn_s *b)
{
    for (int k = 0; k < a->nummtl && k < b->nummtl; k++) {
        const struct numtl_s *x = a->mtls[k], *y = b->mtls[k];
        const struct numtlattrib_s *p = &x->attrib, *q = &y->attrib;
        bool attrib = p->alpha == q->alpha && p->filter == q->filter && p->utc == q->utc && p->vtc == q->vtc &&
                      p->lighting == q->lighting && (p->lighting != LIGHTING_LAMBERT || p->colour == q->colour) &&
                      (!p->alpha || (p->atst == q->atst && p->aref == q->aref && p->afail == q->afail)) &&
                      p->ot == q->ot;
        bool values = x->fxid == y->fxid && x->special_id == y->special_id && x->sort_pri == y->sort_pri &&
                      x->uanmmode == y->uanmmode && x->vanmmode == y->vanmmode && x->du == y->du && x->dv == y->dv &&
                      x->su == y->su && x->sv == y->sv && same(&x->diffuse, &y->diffuse, sizeof(x->diffuse)) &&
                      x->alpha == y->alpha && same(&x->ambient, &y->ambient, sizeof(x->ambient)) &&
                      x->fx1.u32 == y->fx1.u32 && x->fx2.u32 == y->fx2.u32 && x->fx3.u32 == y->fx3.u32 &&
                      x->fx4.u32 == y->fx4.u32;
        if (!attrib || !values) {
            differ(r, "material %d (fxid %d): %s", k, x->fxid, attrib ? "values" : "attributes");
        }
    }
}

/* The scene animations over time: the game's own step (legacy_update) on the .GSC's instances, the bridge's on the
   PC scene's, side by side through two runs of game ticks (1 a tick, as the game's loop; then a scene rate below 1, as
   sceneman's), every instance animated as if on screen. The state (time, flags) must be the same bit for bit, the
   matrices within MOTION_EPSILON (the clips' curves are the disc's within 1e-5, docs/gsp-spec.md section 9.1). The
   game's scene is put back as it was. */
enum { MOTION_TICKS = 3600, MOTION_SLOW_TICKS = 2400 };
#define MOTION_SLOW 0.35f
#define MOTION_EPSILON 1e-3f

typedef struct Saved {
    struct nuinstanim_s anim, made; /* each scene's own starting state */
    struct nuinstflags_s flags;
} Saved;

static float matrix_gap(const struct numtx_s *a, const struct numtx_s *b)
{
    const float *x = (const float *)a, *y = (const float *)b;
    float gap = 0;
    for (int k = 0; k < 16; k++) {
        float d = SDL_fabsf(x[k] - y[k]) / SDL_max(1.0f, SDL_fabsf(x[k]));
        gap = d > gap || d != d ? d : gap;
    }
    return gap;
}

static void check_motion(Report *r, struct nugscn_s *legacy, struct nugscn_s *made, const NUGSCNPC_s *pc,
                         void (*legacy_update)(struct nugscn_s *scene, float dt))
{
    int n = SDL_min(legacy->numinstance, made->numinstance);
    uint32_t *instance_node = instance_nodes(made, pc);
    Saved *saved = SDL_calloc((size_t)n + 1, sizeof(*saved));
    bool *bad = SDL_calloc((size_t)n + 1, sizeof(*bad));
    Habits habits = { false, 0.0f, SDL_calloc((size_t)made->numinstance + 1, sizeof(bool)) };
    if (!legacy_update || !instance_node || !saved || !bad || !habits.unknown) {
        SDL_free(instance_node), SDL_free(saved), SDL_free(bad), SDL_free(habits.unknown);
        return;
    }
    int unknown = 0;
    int animated = 0;
    for (int i = 0; i < n; i++) {
        struct nuinstance_s *x = &legacy->instances[i], *y = &made->instances[i];
        saved[i].flags = x->flags;
        if (x->anim) {
            saved[i].anim = *x->anim;
            animated++;
        }
        if (y->anim) {
            saved[i].made = *y->anim;
        }
        x->flags.visitest = y->flags.visitest = -1;
    }
    float worst = 0;
    for (int run = 0; run < 2; run++) {
        int ticks = run ? MOTION_SLOW_TICKS : MOTION_TICKS;
        float dt = run ? MOTION_SLOW : 1.0f;
        for (int i = 0; run && i < n; i++) {
            /* The second run from the start again, on both. */
            if (legacy->instances[i].anim && made->instances[i].anim) {
                *legacy->instances[i].anim = saved[i].anim;
                *made->instances[i].anim = saved[i].made;
            }
        }
        for (int t = 0; t <= ticks; t++) {
            float step = t ? dt : 0.0f; /* the level's first update is 0, as the game's */
            legacy_update(legacy, step);
            step_instances(made, pc, instance_node, step, &habits);
            for (int i = 0; i < n; i++) {
                const struct nuinstanim_s *a = legacy->instances[i].anim, *b = made->instances[i].anim;
                if (!a || !b || bad[i]) {
                    if (!a != !b && !bad[i]) {
                        bad[i] = true;
                        differ(r, "instance %d: animated in one scene only", i);
                    }
                    continue;
                }
                /* A waiting clip first in its pass: the PS2 showed a register nothing can tell. */
                unknown += habits.unknown[i];
                float gap = habits.unknown[i] ? 0.0f : matrix_gap(&a->mtx, &b->mtx);
                worst = gap > worst ? gap : worst;
                uint32_t fa = (uint32_t)a->flagword & NUGSCNPC_PLAYER_FLAGS;
                uint32_t fb = (uint32_t)b->flagword & NUGSCNPC_PLAYER_FLAGS;
                if (!same(&a->ltime, &b->ltime, sizeof(float)) || fa != fb || !(gap <= MOTION_EPSILON)) {
                    bad[i] = true;
                    differ(r, "instance %d over time (dt %g, tick %d): time %.9g/%.9g, flags %x/%x, matrix off by %g",
                           i, (double)dt, t, (double)a->ltime, (double)b->ltime, fa, fb, (double)gap);
                }
            }
        }
    }
    for (int i = 0; i < n; i++) {
        legacy->instances[i].flags = saved[i].flags;
        if (legacy->instances[i].anim) {
            *legacy->instances[i].anim = saved[i].anim;
        }
    }
    if (animated) {
        nw_log_info(NW_LOG_LOAD,
                    "gsp check %s: %d animated instances over %d + %d ticks, matrices within %g (%d waiting poses unknown)",
                    r->file, animated, MOTION_TICKS, MOTION_SLOW_TICKS, (double)worst, unknown);
    }
    SDL_free(instance_node), SDL_free(saved), SDL_free(bad), SDL_free(habits.unknown);
}

void nw_gsp_check(struct nugscn_s *legacy, const char *filename, void (*legacy_update)(struct nugscn_s *scene, float dt))
{
    NUGSCNPC_s *pc = legacy ? nw_gsp_read(filename) : NULL;
    if (!pc) {
        return;
    }
    CheckMemory memory = { 0 };
    NwGspAlloc alloc = { check_record, check_bytes, &memory };
    struct nugscn_s *made = nw_gsp_build(pc, &alloc);
    Report report = { filename, 0 };
    if (!made) {
        differ(&report, "the bridge could not make the scene");
    } else {
        if (made->numinstance != legacy->numinstance || made->numspecial != legacy->numspecial ||
            made->numsplines != legacy->numsplines || made->numgobj != legacy->numgobj ||
            made->nummtl != legacy->nummtl) {
            differ(&report, "counts: instances %d/%d, specials %d/%d, splines %d/%d, objects %d/%d, materials %d/%d",
                   legacy->numinstance, made->numinstance, legacy->numspecial, made->numspecial, legacy->numsplines,
                   made->numsplines, legacy->numgobj, made->numgobj, legacy->nummtl, made->nummtl);
        }
        check_instances(&report, legacy, made);
        check_specials(&report, legacy, made);
        check_splines(&report, legacy, made);
        check_objects(&report, legacy, made);
        check_materials(&report, legacy, made);
        check_motion(&report, legacy, made, pc, legacy_update);
    }
    if (report.differences) {
        nw_log_warn(NW_LOG_LOAD, "gsp check %s: %u differences", filename, report.differences);
    } else {
        nw_log_info(NW_LOG_LOAD, "gsp check %s: the same (%d instances, %d specials, %d splines, %d objects)",
                    filename, made->numinstance, made->numspecial, made->numsplines, made->numgobj);
    }
    for (size_t i = 0; i < memory.count; i++) {
        SDL_free(memory.blocks[i]);
    }
    SDL_free(memory.blocks);
    NuGScnPCFree(pc);
}

/* --- Visibility ------------------------------------------------------------------------------------------------- */

/* The game's visibility table (game/visidat.c, visiLoadData) made of a PC scene's zones and associations instead of
   the .VIS: the same bits by the same steps. A zone holds the instances of its nodes; for every spline that has
   associations, each point gets the instances of the zones whose association covers it (its range cut at the
   spline's length, as the game's); a point keeps a set only where the set changes from the point before, and
   visiSetSplineKnot (the game's) walks back to the last one. One block: the table, the splines' rows, the sets.
   NULL: the scene has no visibility, or out of memory. */
static struct visidata_s *build_visibility(struct nugscn_s *scene, const NUGSCNPC_s *pc, const uint32_t *instance_node)
{
    if (!pc->has_vis || scene->numsplines < 0 || (uint32_t)scene->numsplines != pc->spline_count) {
        return NULL;
    }
    int words = (scene->numinstance + 63) / 64;
    uint32_t *instance_of = SDL_malloc(((size_t)pc->node_count + 1) * sizeof(uint32_t));
    uint64_t *zone = SDL_calloc((size_t)pc->zone_count * words + 1, sizeof(uint64_t));
    size_t longest = 0, rows = 0;
    for (int o = 0; o < scene->numsplines; o++) {
        size_t len = scene->splines[o].len > 0 ? (size_t)scene->splines[o].len : 0;
        longest = SDL_max(longest, len);
        rows += len;
    }
    uint64_t *at = SDL_calloc((longest + 1) * words + 1, sizeof(uint64_t));
    size_t size = sizeof(struct visidata_s) + (size_t)scene->numsplines * sizeof(uint64_t **) +
                  rows * sizeof(uint64_t *) + rows * words * sizeof(uint64_t);
    char *block = instance_of && zone && at ? SDL_calloc(1, size) : NULL;
    if (!block) {
        SDL_free(instance_of), SDL_free(zone), SDL_free(at);
        return NULL;
    }
    for (uint32_t n = 0; n < pc->node_count; n++) {
        instance_of[n] = NUGSCNPC_NONE;
    }
    for (int i = 0; instance_node && i < scene->numinstance; i++) {
        instance_of[instance_node[i]] = (uint32_t)i;
    }
    for (uint32_t z = 0; z < pc->zone_count; z++) {
        const NUGSCNPCZONE_s *zn = &pc->zones[z];
        for (uint32_t k = 0; k < zn->nodes; k++) {
            uint32_t i = instance_of[pc->zone_nodes[zn->first_node + k]];
            if (i != NUGSCNPC_NONE) {
                zone[(size_t)z * words + i / 64] |= (uint64_t)1 << (i % 64);
            }
        }
    }
    struct visidata_s *vd = (struct visidata_s *)block;
    char *cursor = block + sizeof(*vd);
    vd->sc = scene;
    vd->binfosize = words;
    vd->curspline = -1;
    vd->curknot = -1;
    vd->vspline = (uint64_t ***)cursor;
    cursor += (size_t)scene->numsplines * sizeof(uint64_t **);
    for (int o = 0; o < scene->numsplines; o++) {
        size_t len = scene->splines[o].len > 0 ? (size_t)scene->splines[o].len : 0;
        bool used = false;
        SDL_memset(at, 0, ((len + 1) * words + 1) * sizeof(uint64_t));
        for (uint32_t k = 0; k < pc->assoc_count; k++) {
            const NUGSCNPCASSOC_s *a = &pc->assocs[k];
            if (a->spline != (uint32_t)o) {
                continue;
            }
            used = true;
            size_t from = SDL_min((size_t)a->start, len), to = SDL_min((size_t)a->end, len);
            for (size_t m = from; m <= to; m++) {
                for (int w = 0; w < words; w++) {
                    at[m * words + w] |= zone[(size_t)a->zone * words + w];
                }
            }
        }
        if (!used) {
            continue;
        }
        uint64_t **points = (uint64_t **)cursor;
        cursor += len * sizeof(uint64_t *);
        vd->vspline[o] = points;
        for (size_t n = 0; n < len; n++) {
            uint64_t change = 0;
            for (int w = 0; w < words; w++) {
                change |= n ? at[(n - 1) * words + w] ^ at[n * words + w] : at[w];
            }
            if (change) {
                points[n] = (uint64_t *)cursor;
                SDL_memcpy(cursor, &at[n * words], (size_t)words * sizeof(uint64_t));
                cursor += (size_t)words * sizeof(uint64_t);
            }
        }
    }
    SDL_free(instance_of), SDL_free(zone), SDL_free(at);
    return vd;
}

struct visidata_s *nw_gsp_visibility(struct nugscn_s *scene)
{
    for (uint32_t k = 0; scene && k < REGISTRY_MAX; k++) {
        Entry *e = &registry[k];
        if (e->scene == scene) {
            if (!e->vis) {
                e->vis = build_visibility(scene, e->pc, e->instance_node);
            }
            if (e->vis) {
                e->vis->curspline = e->vis->curknot = -1;
            }
            return e->vis;
        }
    }
    return NULL;
}

void nw_gsp_check_visibility(struct nugscn_s *legacy, const struct visidata_s *vd, const char *filename)
{
    NUGSCNPC_s *pc = legacy ? nw_gsp_read(filename) : NULL;
    if (!pc) {
        return;
    }
    Report report = { filename, 0 };
    uint32_t *instance_node = SDL_calloc((size_t)legacy->numinstance + 1, sizeof(uint32_t));
    uint32_t at = 0;
    for (uint32_t n = 0; instance_node && n < pc->node_count && at < (uint32_t)legacy->numinstance; n++) {
        if (pc->nodes[n].object != NUGSCNPC_NONE) {
            instance_node[at++] = n;
        }
    }
    struct visidata_s *made = instance_node ? build_visibility(legacy, pc, instance_node) : NULL;
    uint32_t sets = 0;
    if (!vd != !made) {
        differ(&report, "visibility: %s from the .VIS, %s from the .GSP", vd ? "a table" : "none",
               made ? "a table" : "none");
    } else if (vd) {
        for (int o = 0; o < legacy->numsplines; o++) {
            if (!vd->vspline[o] != !made->vspline[o]) {
                differ(&report, "visibility: spline %d has points in one table only", o);
                continue;
            }
            for (int n = 0; vd->vspline[o] && n < legacy->splines[o].len; n++) {
                const uint64_t *x = vd->vspline[o][n], *y = made->vspline[o][n];
                sets += x != NULL;
                if (!x != !y || (x && !same(x, y, (size_t)vd->binfosize * sizeof(uint64_t)))) {
                    differ(&report, "visibility: spline %d point %d differs", o, n);
                }
            }
        }
    }
    if (vd && !report.differences) {
        nw_log_info(NW_LOG_LOAD, "gsp check %s: visibility the same (%u sets)", filename, sets);
    }
    SDL_free(made), SDL_free(instance_node);
    NuGScnPCFree(pc);
}
