/* The bridge of PTL 16 to 19 files (docs/ptl-spec.md) into the game. edptl.c (concern 99-ptlpc) asks for
   NAME_PC.PTL or NAME_PC.CPT before it opens the disc's file and fills its tables from here; debris.c samples the
   curves of those effects here when it builds their 64-step table, with the game's own float rules (this file is
   built with them, as the decomp is). Effects in mode retail live in the game's own runtime from there on; effects in
   mode pc (PTL 17) live in NuWorld's (src/port/ptlpc/sim.c): the game's particle API hands their calls here
   (src/gameplay/debris.c) and the PC render path draws them. The file's model and its values: src/port/ptlpc. */
#include <SDL3/SDL.h>

#include "nu_port.h"
#include "numath/numtx.h"
#include "gamelib/debris.h"
#include "gfx/packet.h"
#include "gfx/pcptl.h"
#include "platform/log.h"
#include "port/animpc_internal.h"
#include "port/ptlpc/ptlpc.h"
#include "vfs/vfs.h"

float nw_ee_lerp(float a, float dt, float range, float b);
extern int nw_rev; /* src/port/rev.c: 0 is --revision 1.03 */

typedef struct Loaded {
    NwPtlPCFile file;
    NwPtlPCRetailType *types;
    NwPtlPCRetailEmitter *emitters;
    uint32_t *images; /* mode pc: each effect's own image (gfx/pcptl.h), 0 the particle page */
} Loaded;

static struct {
    Loaded *files;
    int count, capacity;
    Loaded *current;                     /* the file just opened by nw_ptlpc_open */
    const NwPtlPCRetailType *slot[128]; /* the PC type of each of retail's effecttypes[], or NULL */
    int32_t mode[128];                   /* its file's mode */
    NwPtlPCLook look[128];               /* the PC render path's look of each slot (src/gfx/pcptl.c) */
    bool baked[128];
    const NwPtlPCEffect *fx[128];        /* the effect of each mode pc slot, or NULL */
    uint32_t image[128];                 /* its own image, 0 none */
    int32_t version[128];                /* its file's PTL version */
} ptl;

/* Mode pc: the runtime, and the keys the game holds for its emitters. A key is PC_KEY, a serial and the run's index:
   never one of retail's (0 to 255), never alive again once freed. */
#define PC_KEY 0x40000000
#define PC_INDEX 4096
static struct {
    NwPtlPCSim sim;
    uint32_t serial;
    int32_t burst[128]; /* the key of each slot's burst run, 0 none */
    int level;          /* the file (ptl.files) whose emitters the level places, -1 none */
    int32_t *placed;    /* their keys */
    uint32_t nplaced;
} pc = { .level = -1 };

static void pc_reset(void)
{
    NwPtlPCSimReset(&pc.sim);
    SDL_zeroa(pc.burst);
    SDL_free(pc.placed);
    pc.placed = NULL;
    pc.nplaced = 0;
}

static void forget_all(void)
{
    for (int i = 0; i < ptl.count; i++) {
        NwPtlPCFree(&ptl.files[i].file);
        SDL_free(ptl.files[i].images);
    }
    ptl.count = 0;
    ptl.current = NULL;
    SDL_zeroa(ptl.slot);
    SDL_zeroa(ptl.baked);
    SDL_zeroa(ptl.fx);
    SDL_zeroa(ptl.image);
    SDL_zeroa(ptl.version);
    pc_reset(); /* its emitters played the files' effects */
    pc.level = -1;
}

/* "levels\a\castle\castle.ptl" -> "levels\a\castle\castle_pc.ptl" */
/* PTL 18: an effect's own image, a PNG beside its file ("levels\a\castle\castle_pc.ptl" and "fx/fire.png" ->
   "levels\a\castle\fx\fire.png"), decoded once and kept for the process's life (gfx/pcptl.h): a level coming back
   finds its images there. 0: none, with a warning. */
static uint32_t own_image(const char *file, const char *name)
{
    static struct {
        char path[NW_VFS_PATH_MAX];
        uint32_t id;
    } *known;
    static uint32_t nknown;
    char path[NW_VFS_PATH_MAX];
    const char *slash = SDL_strrchr(file, '\\');
    size_t dir = slash ? (size_t)(slash - file) + 1 : 0;
    if (dir + SDL_strlen(name) >= sizeof(path)) {
        return 0;
    }
    SDL_memcpy(path, file, dir);
    SDL_strlcpy(path + dir, name, sizeof(path) - dir);
    for (char *c = path + dir; *c; c++) {
        *c = *c == '/' ? '\\' : *c;
    }
    for (uint32_t i = 0; i < nknown; i++) {
        if (!SDL_strcasecmp(known[i].path, path)) {
            return known[i].id;
        }
    }
    uint32_t id = 0;
    size_t size;
    void *bytes = nw_animpc_read(path, &size);
    SDL_IOStream *io = bytes ? SDL_IOFromConstMem(bytes, size) : NULL;
    SDL_Surface *png = io ? SDL_LoadPNG_IO(io, true) : NULL;
    SDL_Surface *rgba = png ? SDL_ConvertSurface(png, SDL_PIXELFORMAT_RGBA32) : NULL;
    if (rgba) {
        const size_t row = (size_t)rgba->w * 4;
        uint8_t *pixels = SDL_malloc(row * (size_t)rgba->h);
        for (int y = 0; pixels && y < rgba->h; y++) {
            SDL_memcpy(pixels + (size_t)y * row, (const uint8_t *)rgba->pixels + (size_t)y * (size_t)rgba->pitch, row);
        }
        id = pixels ? nw_pcptl_texture_add(pixels, rgba->w, rgba->h) : 0;
        SDL_free(pixels);
    }
    if (!id) {
        nw_log_warn(NW_LOG_LOAD, "ptlpc: %s: %s", path, !bytes ? "not found" : !rgba ? "not a PNG" : "too large");
    }
    SDL_DestroySurface(rgba);
    SDL_DestroySurface(png);
    SDL_free(bytes);
    void *grown = SDL_realloc(known, (nknown + 1) * sizeof(*known));
    if (grown) {
        known = grown;
        SDL_strlcpy(known[nknown].path, path, sizeof(known[nknown].path));
        known[nknown++].id = id;
    }
    return id;
}

static bool pc_name(const char *disc, char *out, size_t size)
{
    const char *dot = SDL_strrchr(disc, '.');
    const char *slash = SDL_strrchr(disc, '\\');
    if (!dot || (slash && dot < slash) || (size_t)(dot - disc) + 3 + SDL_strlen(dot) >= size) {
        return false;
    }
    SDL_memcpy(out, disc, (size_t)(dot - disc));
    SDL_snprintf(out + (dot - disc), size - (size_t)(dot - disc), "_pc%s", dot);
    return true;
}

int nw_ptlpc_open(const char *disc, int merge, int used)
{
    if (!merge) {
        forget_all();
    }
    ptl.current = NULL;
    const char *setting = SDL_getenv("NUWORLD_PTLPC");
    char path[NW_VFS_PATH_MAX];
    if (!disc || (setting && !SDL_strcmp(setting, "off")) || !pc_name(disc, path, sizeof(path))) {
        return -1;
    }
    /* The PC files are converted from the files the default revision reads (docs/ptl-spec.md, paragraph 9):
       --revision 1.03 keeps the PAL disc's own. */
    if (!nw_rev) {
        return -1;
    }
    size_t size;
    char *bytes = nw_animpc_read(path, &size);
    if (!bytes) {
        return -1;
    }
    if (ptl.count == ptl.capacity) {
        int capacity = ptl.capacity ? ptl.capacity * 2 : 4;
        Loaded *files = SDL_realloc(ptl.files, (size_t)capacity * sizeof(*files));
        if (!files) {
            SDL_free(bytes);
            return -1;
        }
        ptl.files = files;
        ptl.capacity = capacity;
    }
    Loaded *l = &ptl.files[ptl.count];
    SDL_zerop(l);
    NUCOREPCERROR_s error = { { 0 } };
    bool ok = NwPtlPCRead(&l->file, bytes, size, path, &error) &&
              NwPtlPCRetail(&l->file, &l->types, &l->emitters, &error);
    SDL_free(bytes);
    if (ok && used + (int)l->file.effect_count > 128) {
        ok = NuCorePCFail(&error, "%s: %u effects after %d: the game holds 127", path, l->file.effect_count,
                          used - 1);
    }
    if (ok && merge && l->file.emitter_count) {
        ok = NuCorePCFail(&error, "%s: emitters only in a level's or a cutscene's PTL", path);
    }
    if (!ok) {
        nw_log_warn(NW_LOG_LOAD, "ptlpc: %s; the disc's file applies", error.text[0] ? error.text : "out of memory");
        NwPtlPCFree(&l->file);
        return -1;
    }
    if (l->file.mode == NW_PTLPC_MODE_PC && l->file.effect_count) {
        l->images = SDL_calloc(l->file.effect_count, sizeof(*l->images));
        for (uint32_t i = 0; l->images && i < l->file.effect_count; i++) {
            const NwPtlPCEffect *e = &l->file.effects[i];
            l->images[i] = e->texture ? own_image(path, e->texture_path) : 0;
        }
    }
    ptl.count++;
    ptl.current = l;
    nw_log_info(NW_LOG_LOAD, "ptlpc: %s loaded %u effects, %u emitters (PTL %d, mode %s)", path,
                l->file.effect_count, l->file.emitter_count, (int)l->file.version,
                l->file.mode == NW_PTLPC_MODE_PC ? "pc" : "retail");
    return (int)l->file.effect_count;
}

/* The emitters edptl.c places in edpp_ptls; a mode pc file's are NuWorld's (nw_ptlpc_start_placed). */
int nw_ptlpc_emitter_count(void)
{
    if (ptl.current && ptl.current->file.mode == NW_PTLPC_MODE_PC) {
        pc.level = (int)(ptl.current - ptl.files);
        return 0;
    }
    return ptl.current ? (int)ptl.current->file.emitter_count : 0;
}

/* Retail's slots from first to last no longer hold PC types (a disc file or a copy of effecttypes[0] went there). */
void nw_ptlpc_forget(int first, int last)
{
    for (int i = SDL_max(first, 0); i <= last && i < 128; i++) {
        ptl.slot[i] = NULL;
        ptl.baked[i] = false;
        ptl.fx[i] = NULL;
        ptl.image[i] = 0;
    }
}

/* effecttypes[slot] from the file's effect index, as FileLoadSingleEffectType fills it from a disc file. */
void nw_ptlpc_type(int index, int slot, struct debinfo_s *dt, signed char list)
{
    const NwPtlPCRetailType *t = &ptl.current->types[index];
    SDL_zerop(dt);
    SDL_memcpy(dt->id, t->id, sizeof(dt->id));
    dt->listid = list;
    dt->generate = t->generate;
    dt->debnum = t->debnum > 0 ? t->debnum : 1;
    dt->ival_on = t->ival_on;
    dt->ival_on_ran = t->ival_on_ran;
    dt->ival_off = t->ival_off;
    dt->ival_off_ran = t->ival_off_ran;
    dt->gensort = t->gensort;
    dt->mat = t->mat;
    dt->cuton = t->cuton;
    dt->cutoff = t->cutoff;
    dt->drawcutoff = t->drawcutoff;
    dt->emitmag = t->emitmag;
    SDL_memcpy(&dt->variable_emit, t->variable_emit, sizeof(dt->variable_emit));
    SDL_memcpy(&dt->variable_emit_ranscale, t->variable_emit_ranscale, sizeof(dt->variable_emit_ranscale));
    SDL_memcpy(&dt->variable_start, t->variable_start, sizeof(dt->variable_start));
    SDL_memcpy(&dt->variable_start_ranscale, t->variable_start_ranscale, sizeof(dt->variable_start_ranscale));
    dt->grav = t->grav;
    dt->etime = t->etime;
    dt->jibxfreq = t->jibxfreq;
    dt->jibxamp = t->jibxamp;
    dt->jibyfreq = t->jibyfreq;
    dt->jibyamp = t->jibyamp;
    dt->u1 = t->u1;
    dt->v1 = t->v1;
    dt->u2 = t->u2;
    dt->v2 = t->v2;
    for (int i = 0; i < 8; i++) {
        dt->sphereslot[i].t = t->sphereslot[i][0];
        dt->sphereslot[i].value = t->sphereslot[i][1];
    }
    dt->numspheres = t->numspheres;
    for (int i = 0; i < 4; i++) {
        dt->sounds[i].id = t->sounds[i][0];
        dt->sounds[i].type = t->sounds[i][1];
        dt->sounds[i].delay = t->sounds[i][2];
    }
    dt->variable_key = -1;
    if (slot >= 0 && slot < 128) {
        ptl.slot[slot] = t;
        ptl.mode[slot] = ptl.current->file.mode;
        ptl.baked[slot] = false;
        ptl.fx[slot] = ptl.current->file.mode == NW_PTLPC_MODE_PC ? &ptl.current->file.effects[index] : NULL;
        ptl.image[slot] = ptl.current->images ? ptl.current->images[index] : 0;
        ptl.version[slot] = ptl.current->file.version;
    }
}

/* After UpdateTotalPtls, as edppLoadEffects calls it: the file's max, when it gives one. */
void nw_ptlpc_max(int index, struct debinfo_s *dt)
{
    if (ptl.current->types[index].debnum > 0) {
        dt->debnum = ptl.current->types[index].debnum;
    }
}

/* An edpp_ptls entry's fields, in their order in edppptl_s. */
void nw_ptlpc_emitter(int index, struct nuvec_s *pos, short rot[4], int *offset, char name[16], int sw[2],
                      float *switchvar, short ref[2], float bounce[2], short *group)
{
    const NwPtlPCRetailEmitter *e = &ptl.current->emitters[index];
    pos->x = e->pos[0];
    pos->y = e->pos[1];
    pos->z = e->pos[2];
    rot[0] = e->rotz;
    rot[1] = e->roty;
    rot[2] = e->emitrotz;
    rot[3] = e->emitroty;
    *offset = e->offset;
    SDL_memcpy(name, e->name, 16);
    sw[0] = e->switchtype;
    sw[1] = e->switchid;
    *switchvar = e->switchvar;
    ref[0] = e->refrotz;
    ref[1] = e->refroty;
    bounce[0] = e->bounceoffset;
    bounce[1] = e->bouncefactor;
    *group = e->group;
}

/* The PC type behind a debinfo, for GenericDebinfoDmaTypeUpdate. */
const void *nw_ptlpc_envelopes(const struct debinfo_s *info)
{
    extern struct debinfo_s effecttypes[128];
    ptrdiff_t slot = info - effecttypes;
    return slot >= 0 && slot < 128 ? ptl.slot[slot] : NULL;
}

/* A curve at age t (docs/ptl-spec.md, paragraph 4) with the game's arithmetic, as retail interpolates its slots. */
void nw_ptlpc_sample(const void *type, int curve, float t, float out[3])
{
    const NwPtlPCRetailType *rt = type;
    const NwPtlPCRetailKey *keys = rt->envelope[curve];
    uint32_t a = 0;
    int32_t k = NwPtlPCCurveFind(keys, rt->envelope_count[curve], t, &a);
    int values = curve == NW_PTLPC_COLOUR ? 3 : 1;
    if (k >= 0) {
        for (int c = 0; c < values; c++) {
            out[c] = keys[k].v[c];
        }
        return;
    }
    float dt = t - keys[a].t;
    float range = keys[a + 1].t - keys[a].t;
    for (int c = 0; c < values; c++) {
        out[c] = nw_ee_lerp(keys[a].v[c], dt, range, keys[a + 1].v[c]);
    }
}

/* The look of the effect a particle group's list belongs to, for the PC render path; NULL when its effect came from a
   disc file (the legacy path draws it). Game thread: NuRndrParticleGroup. */
_Static_assert(sizeof(NwPtlPCLook) == sizeof(NwPcPtl) && NW_PTLPC_AGES == NW_PCPTL_AGES &&
                   offsetof(NwPtlPCLook, colour) == offsetof(NwPcPtl, colour) &&
                   offsetof(NwPtlPCLook, rules) == offsetof(NwPcPtl, rules) &&
                   offsetof(NwPtlPCLook, flip) == offsetof(NwPcPtl, flip) &&
                   offsetof(NwPtlPCLook, own) == offsetof(NwPcPtl, own) &&
                   offsetof(NwPtlPCLook, vary) == offsetof(NwPcPtl, vary) &&
                   offsetof(NwPtlPCLook, wobble) == offsetof(NwPcPtl, wobble) &&
                   offsetof(NwPtlPCLook, colour2) == offsetof(NwPcPtl, colour2) &&
                   offsetof(NwPtlPCLook, soft) == offsetof(NwPcPtl, soft),
               "the PC path reads NwPtlPCLook as its NwPcPtl");

/* PTL 19 (mode pc): each particle's own size, angle, spin and colour, and the colour blended between ages. */
static void pc19_look(const NwPtlPCEffect *e, const NwPtlPCRetailType *t, NwPtlPCLook *look)
{
    const bool size = e->given & 1ull << NW_PTLPC_W_SIZE_VAR, start = e->given & 1ull << NW_PTLPC_W_ROTATION_START;
    const bool spin = e->given & 1ull << NW_PTLPC_W_SPIN;
    look->vary[0] = size ? e->size_var[0] : 1.0f;
    look->vary[1] = size ? e->size_var[1] : 1.0f;
    look->vary[2] = start ? (float)e->rotation_start[0] : 0.0f;
    look->vary[3] = start ? (float)e->rotation_start[1] : 0.0f;
    look->vary[4] = spin ? (float)e->spin[0] : 0.0f;
    look->vary[5] = spin ? (float)e->spin[1] : 0.0f;
    look->vary[6] = spin && e->spin_both ? 1.0f : 0.0f;
    const NwPtlPCCurve *c2 = &e->curves[NW_PTLPC_COLOUR_VAR];
    look->vary[7] = c2->given ? 2.0f : 1.0f;
    look->wobble[0] = t->jibxamp * (640.0f / 256.0f);
    look->wobble[1] = t->jibxfreq;
    look->wobble[2] = t->jibyamp;
    look->wobble[3] = t->jibyfreq;
    for (int i = 0; c2->given && i < NW_PTLPC_AGES; i++) {
        for (int ch = 0; ch < 3; ch++) {
            double v = NwPtlPCCurveAt(c2, ch, (float)i / (float)NW_PTLPC_AGES);
            look->colour2[i][ch] = (float)SDL_clamp(v, 0.0, 255.0 / 128.0); /* 1 the game's 0x80, as colour */
        }
        look->colour2[i][3] = look->colour[i][3];
    }
}

static const NwPcPtl *look_of(int slot)
{
    if (!ptl.baked[slot]) {
        NwPtlPCLook *look = &ptl.look[slot];
        NwPtlPCBakeLook(ptl.slot[slot], ptl.mode[slot], look);
        const NwPtlPCEffect *e = ptl.fx[slot];
        if (e && (e->given & 1ull << NW_PTLPC_W_FLIPBOOK)) {
            look->flip[0] = (float)e->flipbook[0];
            look->flip[1] = (float)e->flipbook[1];
            look->flip[2] = (float)e->flipbook[2];
            look->flip[3] = e->flipbook_rate;
            look->own[2] = e->flipbook_start == NW_PTLPC_FLIP_RANDOM ? 1.0f : 0.0f;
        }
        if (e && ptl.image[slot]) {
            look->own[0] = (float)ptl.image[slot];
            look->own[1] = e->filter == 1 ? 1.0f : 0.0f; /* filter nearest */
        }
        if (e && ptl.version[slot] >= 19) {
            pc19_look(e, ptl.slot[slot], look);
        }
        if (e && ptl.version[slot] >= 20 && (e->given & 1ull << NW_PTLPC_W_SOFT)) {
            look->soft[0] = e->soft;
        }
        ptl.baked[slot] = true;
    }
    return (const NwPcPtl *)&ptl.look[slot];
}

const NwPcPtl *nw_ptlpc_look(const struct debdma_s *list)
{
    extern struct debinfo_s effecttypes[128];
    static int off = -1; /* NUWORLD_PCPTL=off: every group through the legacy path */
    if (off < 0) {
        const char *setting = SDL_getenv("NUWORLD_PCPTL");
        off = setting && !SDL_strcmp(setting, "off");
    }
    if (!list || off) {
        return NULL;
    }
    for (int i = 0; i < 128; i++) {
        if (effecttypes[i].DmaDebTypePointer != list) {
            continue;
        }
        if (!ptl.slot[i]) {
            return NULL;
        }
        return look_of(i);
    }
    return NULL;
}

/* ---- Mode pc: the game's particle API on NuWorld's runtime (src/gameplay/debris.c hands the calls here) ---- */

extern struct numtl_s *DebMat[8];
extern u8 object_switches[];
extern s32 render_debris_enabled; /* debris.c's, exposed (port/units.toml) */
extern s32 debris_render_group;
extern s32 debris_sfx;
extern struct numtx_s numtx_identity;
f32 CameraEmitterDistance(struct nuvec_s *pos);
void edbitsSoundPlay(struct nuvec_s *pos, int sfx);
void nw_rndr_pc_particles(const void *src, const void *obj, const NwPtl *parts, uint32_t n, struct numtl_s *mtl,
                          struct numtx_s *mtx, float grav, float time, const int32_t uv[8], const NwPcPtl *look);

_Static_assert(sizeof(NwPtlPCParticle) == sizeof(NwPtl) && offsetof(NwPtlPCParticle, mom) == offsetof(NwPtl, mom),
               "the render path reads the runtime's particles as they are");

static float pc_distance(void *user, const float pos[3])
{
    (void)user;
    struct nuvec_s v = { pos[0], pos[1], pos[2] };
    return CameraEmitterDistance(&v);
}

static void pc_sound(void *user, const float pos[3], int32_t id)
{
    (void)user;
    struct nuvec_s v = { pos[0], pos[1], pos[2] };
    debris_sfx = 1;
    edbitsSoundPlay(&v, id);
}

static bool pc_switch(void *user, int32_t id)
{
    (void)user;
    return object_switches[id] != 0;
}

bool nw_ptlpc_pc_type(int type)
{
    return type >= 0 && type < 128 && ptl.fx[type];
}

bool nw_ptlpc_pc_key(int key)
{
    return key != -1 && (key & PC_KEY);
}

static NwPtlPCRun *run_of(int key)
{
    if (!nw_ptlpc_pc_key(key)) {
        return NULL;
    }
    uint32_t i = (uint32_t)key & (PC_INDEX - 1);
    NwPtlPCRun *r = i < pc.sim.nruns ? &pc.sim.runs[i] : NULL;
    return r && r->used && r->key == key ? r : NULL;
}

static NwPtlPCRun *run_new(int type)
{
    pc.sim.distance = pc_distance;
    pc.sim.sound = pc_sound;
    NwPtlPCRun *r = NwPtlPCSimAdd(&pc.sim, ptl.fx[type], -1, ++pc.serial);
    if (!r) {
        return NULL;
    }
    uint32_t i = (uint32_t)(r - pc.sim.runs);
    if (i >= PC_INDEX) {
        NwPtlPCSimFree(&pc.sim, r);
        return NULL;
    }
    r->key = (int32_t)(PC_KEY | (pc.serial & 0x3FFFFu) << 12 | i);
    r->tag = type;
    return r;
}

static void frame_of(const struct numtx_s *m, float out[9])
{
    const float rows[9] = { m->_00, m->_01, m->_02, m->_10, m->_11, m->_12, m->_20, m->_21, m->_22 };
    SDL_memcpy(out, rows, sizeof(rows));
}

/* AddDebrisEffect: a new emitter of a mode pc type at x y z, its cycle on the common clock. */
void nw_ptlpc_add(int *key, int type, float x, float y, float z)
{
    NwPtlPCRun *old = run_of(*key);
    if (old) {
        NwPtlPCSimFree(&pc.sim, old);
    }
    NwPtlPCRun *r = run_new(type);
    *key = r ? r->key : -1;
    if (r) {
        r->pos[0] = r->prev[0] = x;
        r->pos[1] = r->prev[1] = y;
        r->pos[2] = r->prev[2] = z;
        NwPtlPCSimOffset(&pc.sim, r, 0.0);
    }
}

/* AddFiniteShotDebrisEffect: instances cycles from now, then it ends itself. */
void nw_ptlpc_finite(int key, int instances)
{
    NwPtlPCRun *r = run_of(key);
    if (r) {
        r->instances = instances;
        r->delay = 0.0f;
        r->phase = -1.0f;
    }
}

/* AddVariableShotDebrisEffectMtx2: count particles at once at pos, aimed by emit, framed by mtx. */
void nw_ptlpc_burst(int type, struct nuvec_s *pos, int count, const struct numtx_s *emit, const struct numtx_s *mtx)
{
    const NwPtlPCEffect *fx = ptl.fx[type];
    float dist = CameraEmitterDistance(pos);
    if (count <= 0 || dist < fx->emit_range[0] || fx->emit_range[1] < dist) {
        return;
    }
    NwPtlPCRun *r = run_of(pc.burst[type]);
    if (!r) {
        r = run_new(type);
        if (!r) {
            return;
        }
        r->burst = true;
        pc.burst[type] = r->key;
    }
    float at[3] = { pos->x, pos->y, pos->z }, e[9], o[9];
    frame_of(emit, e);
    frame_of(mtx, o);
    NwPtlPCSimBurst(&pc.sim, r, at, e, o, count);
}

/* DebFree: no more births, its particles live their life out; DebFreeInstantly: gone with them. */
void nw_ptlpc_free(int *key, bool instantly)
{
    NwPtlPCRun *r = run_of(*key);
    if (r && instantly) {
        NwPtlPCSimFree(&pc.sim, r);
    } else if (r) {
        r->instances = -1;
        r->on = false;
    }
    *key = -1;
}

enum { NW_PTLPC_SET_ORIENT, NW_PTLPC_SET_AIM, NW_PTLPC_SET_POS_ORIENT };

/* DebrisOrientation(Mtx), DebrisEmitterOrientation(Mtx), DebrisPosOrientationMtx. */
void nw_ptlpc_matrix(int key, int which, const struct numtx_s *m)
{
    NwPtlPCRun *r = run_of(key);
    if (!r) {
        return;
    }
    frame_of(m, which == NW_PTLPC_SET_AIM ? r->emit : r->orient);
    if (which == NW_PTLPC_SET_POS_ORIENT) {
        r->pos[0] = m->_30;
        r->pos[1] = m->_31;
        r->pos[2] = m->_32;
    }
}

void nw_ptlpc_pos(int key, float x, float y, float z)
{
    NwPtlPCRun *r = run_of(key);
    if (r) {
        r->pos[0] = x;
        r->pos[1] = y;
        r->pos[2] = z;
    }
}

/* DebrisSetTrigger: type 1 follows an object switch, as Debris does. */
void nw_ptlpc_trigger(int key, int trigger, int id)
{
    NwPtlPCRun *r = run_of(key);
    if (r) {
        r->switched = trigger == 1 && id != -1;
        r->switch_id = id;
    }
}

void nw_ptlpc_group(int key, int group)
{
    NwPtlPCRun *r = run_of(key);
    if (r) {
        r->group = group;
    }
}

/* DebrisStartOffset: frames of the game's clock, its cycle offset on the common clock. */
void nw_ptlpc_offset(int key, int frames)
{
    NwPtlPCRun *r = run_of(key);
    if (r) {
        NwPtlPCSimOffset(&pc.sim, r, frames / 60.0);
    }
}

/* debkeydata[key].delay as WaterCrunch's punches set it: frames before its first cycle. */
void nw_ptlpc_delay(int key, int frames)
{
    NwPtlPCRun *r = run_of(key);
    if (r) {
        r->delay = frames > 0 ? frames / 60.0f : 0.0f;
        r->phase = -1.0f;
    }
}

/* DebrisFindAllOfType: the places of a type's emitters (activeonly: those with particles), after retail's found. */
int nw_ptlpc_find(int type, struct nuvec_s **list, int max, int skip, int activeonly, int found)
{
    for (uint32_t i = 0; i < pc.sim.nruns && found - skip < max; i++) {
        NwPtlPCRun *r = &pc.sim.runs[i];
        if (!r->used || r->burst || r->tag != type || r->instances < 0 || (activeonly && !r->count)) {
            continue;
        }
        if (found - skip >= 0) {
            list[found - skip] = (struct nuvec_s *)r->pos;
        }
        found++;
    }
    return found;
}

int nw_ptlpc_collide(struct nuvec_s *pos, float radius)
{
    const float at[3] = { pos->x, pos->y, pos->z };
    return NwPtlPCSimCollide(&pc.sim, at, radius);
}

/* DebrisSetup: every emitter goes, as the game's keys do. */
void nw_ptlpc_reset(void)
{
    pc_reset();
}

/* Debris: one step of the game's 60 Hz. */
void nw_ptlpc_tick(int paused)
{
    if (!render_debris_enabled || paused || !pc.sim.nruns) {
        return;
    }
    pc.sim.group = debris_render_group;
    NwPtlPCSimStep(&pc.sim, 1.0f / 60.0f, pc_switch);
}

/* The drawing order (PTL 20): by order, lower first; in one order the emitters of older files first, in the order
   the runtime holds them (as before PTL 20), then PTL 20's, far before near. */
typedef struct Drawn {
    uint32_t run;
    int32_t order;
    bool sorted; /* a PTL 20 effect's: by distance */
    float distance;
} Drawn;

static int drawn_cmp(const void *pa, const void *pb)
{
    const Drawn *a = pa, *b = pb;
    if (a->order != b->order) {
        return a->order < b->order ? -1 : 1;
    }
    if (a->sorted != b->sorted) {
        return a->sorted ? 1 : -1;
    }
    if (a->sorted && a->distance != b->distance) {
        return a->distance > b->distance ? -1 : 1;
    }
    return a->run < b->run ? -1 : a->run > b->run;
}

/* DebrisDraw: each emitter's particles through the PC render path; local ones framed by the emitter. after 0: the
   effects of order below 0, before the game's own particles; 1: the others, after them. */
void nw_ptlpc_draw(int after)
{
    static Drawn *drawn;
    static uint32_t cap;
    if (!render_debris_enabled) {
        return;
    }
    if (cap < pc.sim.nruns) {
        Drawn *grown = SDL_realloc(drawn, pc.sim.nruns * sizeof(*drawn));
        if (!grown) {
            return;
        }
        drawn = grown;
        cap = pc.sim.nruns;
    }
    uint32_t n = 0;
    for (uint32_t i = 0; i < pc.sim.nruns; i++) {
        NwPtlPCRun *r = &pc.sim.runs[i];
        if (!r->used || !r->count) {
            continue;
        }
        const NwPtlPCEffect *fx = r->fx;
        const bool pc20 = ptl.version[r->tag] >= 20;
        const int32_t order = pc20 ? fx->order : 0;
        if ((order < 0) == (after != 0)) {
            continue;
        }
        struct nuvec_s at = { r->pos[0], r->pos[1], r->pos[2] };
        float distance = (!r->burst && fx->draw_range > 0.0f) || pc20 ? CameraEmitterDistance(&at) : 0.0f;
        if (!r->burst && fx->draw_range > 0.0f && distance > NW_WIDE_SCALE(fx->draw_range, nw_wide.draw)) {
            continue;
        }
        drawn[n++] = (Drawn){ i, order, pc20, distance };
    }
    SDL_qsort(drawn, n, sizeof(*drawn), drawn_cmp);
    for (uint32_t d = 0; d < n; d++) {
        NwPtlPCRun *r = &pc.sim.runs[drawn[d].run];
        const NwPtlPCEffect *fx = r->fx;
        struct numtx_s m = numtx_identity;
        if (fx->space == NW_PTLPC_LOCAL && !r->burst) {
            const float *o = r->orient;
            m._00 = o[0], m._01 = o[1], m._02 = o[2];
            m._10 = o[3], m._11 = o[4], m._12 = o[5];
            m._20 = o[6], m._21 = o[7], m._22 = o[8];
            m._30 = r->pos[0], m._31 = r->pos[1], m._32 = r->pos[2];
        }
        const NwPtlPCRetailType *t = ptl.slot[r->tag];
        /* the file's rect in 1/16 texel, exact: the game's list, and its bias, are not between */
        const int32_t u1 = (int32_t)SDL_lround(fx->rect[0] * 16.0), v1 = (int32_t)SDL_lround(fx->rect[1] * 16.0);
        const int32_t u2 = (int32_t)SDL_lround(fx->rect[2] * 16.0), v2 = (int32_t)SDL_lround(fx->rect[3] * 16.0);
        const int32_t uv[8] = { u1, v1, u2, v1, u1, v2, u2, v2 };
        nw_rndr_pc_particles((const void *)(uintptr_t)(uint32_t)r->key, fx, (const NwPtl *)r->parts, r->count,
                             DebMat[t->mat], &m, t->grav, (float)pc.sim.clock, uv, look_of(r->tag));
    }
}

/* After edppRestartAllEffectsInLevel: the emitters of the level's mode pc file, started anew. */
void nw_ptlpc_start_placed(void)
{
    for (uint32_t i = 0; i < pc.nplaced; i++) {
        NwPtlPCRun *r = run_of(pc.placed[i]);
        if (r) {
            NwPtlPCSimFree(&pc.sim, r);
        }
    }
    pc.nplaced = 0;
    if (pc.level < 0 || pc.level >= ptl.count) {
        return;
    }
    const NwPtlPCFile *f = &ptl.files[pc.level].file;
    SDL_free(pc.placed);
    pc.placed = SDL_calloc(f->emitter_count ? f->emitter_count : 1, sizeof(*pc.placed));
    if (!pc.placed) {
        return;
    }
    for (uint32_t i = 0; i < f->emitter_count; i++) {
        const NwPtlPCEmitter *e = &f->emitters[i];
        int type = -1;
        for (int s = 1; s < 128 && type < 0; s++) {
            type = ptl.fx[s] && !SDL_strcmp(ptl.fx[s]->name, e->effect) ? s : -1;
        }
        if (type < 0) {
            nw_log_warn(NW_LOG_LOAD, "ptlpc: emitter %s: no effect %s", e->name ? e->name : "?", e->effect);
            continue;
        }
        int key = -1;
        nw_ptlpc_add(&key, type, e->pos[0], e->pos[1], e->pos[2]);
        NwPtlPCRun *r = run_of(key);
        if (!r) {
            break;
        }
        NwPtlPCSimAim(r->emit, e->aim[0], e->aim[1]);
        NwPtlPCSimAim(r->orient, e->orient[0], e->orient[1]);
        NwPtlPCSimOffset(&pc.sim, r, e->delay);
        r->switched = e->switch_id >= 0;
        r->switch_id = e->switch_id;
        r->group = e->group;
        pc.placed[pc.nplaced++] = key;
    }
}
