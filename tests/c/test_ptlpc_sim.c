/* Mode pc (PTL 17 and 18, docs/ptl-spec.md): the reader's checks of the new words (PTL 18: an effect's own image and
   its flipbook; PTL 19: smooth curves and each particle's own values), and NuWorld's particle runtime
   (src/port/ptlpc/sim.c): births at their exact time within a step, from where the emitter was then; world and local
   space; cycles on the common clock; finite shots; bursts; caps; collision spheres. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "port/ptlpc/ptlpc.h"

static int failures;

#define CHECK(x)                                                                                                     \
    do {                                                                                                             \
        if (!(x)) {                                                                                                  \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #x);                                                 \
            failures++;                                                                                              \
        }                                                                                                            \
    } while (0)

#define NEAR(a, b, e) (fabs((double)(a) - (double)(b)) <= (e))

/* What every effect needs to be seen: its rectangle, its blend and its four look curves. */
#define LOOK                                                                                                         \
    "    rect 0 0 32 32\n"                                                                                           \
    "    blend add\n"                                                                                                \
    "    colour {\n        key 0  1 1 1\n    }\n"                                                                    \
    "    alpha {\n        key 0  1\n        key 1  0\n    }\n"                                                       \
    "    width {\n        key 0  0.1\n    }\n"                                                                       \
    "    height {\n        key 0  0.1\n    }\n"

static const char FILE17[] =
    "PTL 17\n"
    "mode pc\n"
    "\n"
    "effect {\n"
    "    name \"TRAIL\"\n"
    "    life 1\n"
    "    rate 30\n"
    "    emit_range 0 1000\n"
    "    shape box\n"
    LOOK
    "}\n"
    "\n"
    "effect {\n"
    "    name \"HALO\"\n"
    "    life 0.5\n"
    "    rate 120\n"
    "    cycle 0.25 0.75\n"
    "    max 10\n"
    "    space local\n"
    "    shape box\n"
    "    start 1 0 0  1 0 0\n"
    LOOK
    "}\n"
    "\n"
    "effect {\n"
    "    name \"BALL\"\n"
    "    life 2\n"
    "    rate 1\n"
    "    cycle 1 1\n"
    "    shape box\n"
    "    push 3\n"
    "    spheres 1\n"
    "    sphere_radius {\n"
    "        key 0  0.5\n"
    "        key 1  0.5\n"
    "    }\n"
    LOOK
    "}\n"
    "\n"
    "emitter {\n"
    "    name a\n"
    "    effect \"HALO\"\n"
    "    pos 1 2 3\n"
    "    delay 0.5\n"
    "}\n";

static const NwPtlPCEffect *find(const NwPtlPCFile *f, const char *name)
{
    for (uint32_t i = 0; i < f->effect_count; i++) {
        if (!strcmp(f->effects[i].name, name)) {
            return &f->effects[i];
        }
    }
    return NULL;
}

static bool read_text(NwPtlPCFile *f, const char *text, NUCOREPCERROR_s *error)
{
    memset(f, 0, sizeof(*f));
    memset(error, 0, sizeof(*error));
    return NwPtlPCRead(f, text, strlen(text), "test", error);
}

/* What the reader takes and refuses of PTL 17. */
static void test_reader(void)
{
    NwPtlPCFile f;
    NUCOREPCERROR_s error;
    CHECK(read_text(&f, FILE17, &error));
    if (error.text[0]) {
        fprintf(stderr, "  %s\n", error.text);
    }
    CHECK(f.version == 17 && f.mode == NW_PTLPC_MODE_PC && f.effect_count == 3 && f.emitter_count == 1);
    const NwPtlPCEffect *halo = find(&f, "HALO");
    CHECK(halo && halo->space == NW_PTLPC_LOCAL);
    CHECK(find(&f, "TRAIL") && find(&f, "TRAIL")->space == NW_PTLPC_WORLD);
    NwPtlPCRetailType *types = NULL;
    NwPtlPCRetailEmitter *emitters = NULL;
    CHECK(NwPtlPCRetail(&f, &types, &emitters, &error)); /* the look and the debinfo the game's tables hold */
    NwPtlPCFree(&f);

    /* mode pc needs PTL 17; space is mode pc's */
    static const char OLD[] = "PTL 16\nmode pc\neffect {\n    name \"X\"\n    life 1\n}\n";
    CHECK(!read_text(&f, OLD, &error));
    NwPtlPCFree(&f);
    static const char SPACE[] = "PTL 16\nmode retail\neffect {\n    name \"X\"\n    life 1\n    space local\n}\n";
    CHECK(!read_text(&f, SPACE, &error));
    NwPtlPCFree(&f);
    static const char BOUNCE[] = "PTL 17\nmode pc\neffect {\n    name \"X\"\n    life 1\n    shape bounce_floor\n}\n";
    CHECK(!read_text(&f, BOUNCE, &error));
    NwPtlPCFree(&f);
}

static const float I3[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };

/* 30 a second over steps of 1/60: one birth every other step, each at its exact time; a moving emitter leaves its
   particles where it was when each was born. */
static void test_births(const NwPtlPCFile *f)
{
    NwPtlPCSim sim = { 0 };
    NwPtlPCRun *r = NwPtlPCSimAdd(&sim, find(f, "TRAIL"), 7, 1);
    CHECK(r && r->key == 7);
    for (int i = 0; i < 6; i++) {
        r = &sim.runs[0];
        r->pos[0] = (float)(i + 1); /* it moves 1 a step, from 0 */
        NwPtlPCSimStep(&sim, 1.0f / 60.0f, NULL);
    }
    r = &sim.runs[0];
    CHECK(r->count == 3);
    for (uint32_t k = 0; k < r->count; k++) {
        double birth = (k + 1) / 30.0;
        CHECK(NEAR(r->parts[k].birth, birth, 1e-6));
        /* born at birth, the emitter at 60 birth, minus nothing of the box (start 0) */
        CHECK(NEAR(r->parts[k].pos[0], birth * 60.0, 1e-4));
        CHECK(NEAR(r->parts[k].rate, 64.0, 1e-6));
    }

    /* the same 0.1 s in one step of 0.1: the same particles at the same times */
    NwPtlPCSim one = { 0 };
    NwPtlPCRun *q = NwPtlPCSimAdd(&one, find(f, "TRAIL"), 8, 1);
    q->pos[0] = 6.0f;
    NwPtlPCSimStep(&one, 0.1f, NULL);
    q = &one.runs[0];
    CHECK(q->count == 3);
    for (uint32_t k = 0; k < q->count && k < r->count; k++) {
        CHECK(NEAR(q->parts[k].birth, r->parts[k].birth, 1e-6));
        CHECK(NEAR(q->parts[k].pos[0], r->parts[k].pos[0], 1e-4));
    }

    /* life 1: gone at 62.9 of 64 */
    for (int i = 0; i < 60; i++) {
        NwPtlPCSimStep(&sim, 1.0f / 60.0f, NULL);
    }
    r = &sim.runs[0];
    for (uint32_t k = 0; k < r->count; k++) {
        CHECK((sim.clock - r->parts[k].birth) * 64.0 <= NW_PTLPC_GONE);
    }
    CHECK(r->count == 30 || r->count == 29);
    NwPtlPCSimReset(&sim);
    NwPtlPCSimReset(&one);
}

/* Local space: particles kept in the emitter's frame; the cap gives the oldest's place; the cycle follows the common
   clock with the emitter's delay. */
static void test_local(const NwPtlPCFile *f)
{
    NwPtlPCSim sim = { 0 };
    sim.clock = 10.1; /* a clock already running */
    NwPtlPCRun *r = NwPtlPCSimAdd(&sim, find(f, "HALO"), 1, 2);
    r->pos[0] = r->prev[0] = 100.0f;
    NwPtlPCSimOffset(&sim, r, 0.5);
    /* period 1: (10.1 - 0.5) mod 1 = 0.6 into it, the next cycle in 0.4 */
    CHECK(NEAR(r->delay, 0.4, 1e-5));
    NwPtlPCSimStep(&sim, 0.39f, NULL);
    CHECK(sim.runs[0].count == 0);
    NwPtlPCSimStep(&sim, 0.11f, NULL); /* 0.1 on: 12 births, a cap of 10 */
    r = &sim.runs[0];
    CHECK(r->count == 10);
    CHECK(NEAR(r->parts[0].pos[0], 1.0, 1e-6)); /* start 1 0 0, never the emitter's 100 */
    CHECK(r->parts[0].birth > 10.5f);           /* the two oldest gave their place */
    NwPtlPCSimReset(&sim);
}

/* Finite shots end themselves and free their run once their particles are gone; bursts live in the world, framed. */
static void test_finite_burst(const NwPtlPCFile *f)
{
    NwPtlPCSim sim = { 0 };
    NwPtlPCRun *r = NwPtlPCSimAdd(&sim, find(f, "TRAIL"), 3, 3);
    r->instances = 3; /* TRAIL has no cycle: the default one, a frame on; 30 a second: 1.5 particles in 3 frames */
    for (int i = 0; i < 4; i++) {
        NwPtlPCSimStep(&sim, 1.0f / 60.0f, NULL);
    }
    CHECK(sim.runs[0].instances == -1 && sim.runs[0].used && sim.runs[0].count == 1);
    for (int i = 0; i < 90; i++) {
        NwPtlPCSimStep(&sim, 1.0f / 60.0f, NULL);
    }
    CHECK(!sim.runs[0].used);

    NwPtlPCRun *b = NwPtlPCSimAdd(&sim, find(f, "HALO"), 4, 4);
    b->burst = true;
    float at[3] = { 5, 0, 0 }, turn[9];
    NwPtlPCSimAim(turn, 0.0, acos(-1.0) / 2.0); /* a quarter turn about Y: x goes to -z */
    NwPtlPCSimBurst(&sim, b, at, I3, turn, 4);
    CHECK(b->count == 4);
    CHECK(NEAR(b->parts[0].pos[0], 5.0, 1e-5) && NEAR(b->parts[0].pos[2], -1.0, 1e-5));
    NwPtlPCSimStep(&sim, 1.0f / 60.0f, NULL);
    CHECK(sim.runs[0].count == 4); /* never emits */
    NwPtlPCSimReset(&sim);
}

/* A collision sphere goes up with push and is found by the key of its emitter. */
static void test_spheres(const NwPtlPCFile *f)
{
    NwPtlPCSim sim = { 0 };
    NwPtlPCSimAdd(&sim, find(f, "BALL"), 42, 5);
    NwPtlPCSimStep(&sim, 0.5f, NULL);
    const float near[3] = { 0, 3.0f * 0.5f, 0 }, far[3] = { 10, 0, 0 };
    CHECK(NwPtlPCSimCollide(&sim, near, 0.1f) == 42);
    CHECK(NwPtlPCSimCollide(&sim, far, 0.1f) == -1);
    NwPtlPCSimReset(&sim);
}

/* Emitters on switches and groups: nothing born while off. */
static bool switch_value;
static bool switch_on(void *user, int32_t id)
{
    (void)user;
    return id == 9 && switch_value;
}

static void test_switch_group(const NwPtlPCFile *f)
{
    NwPtlPCSim sim = { 0 };
    NwPtlPCRun *r = NwPtlPCSimAdd(&sim, find(f, "TRAIL"), 1, 6);
    r->switched = true;
    r->switch_id = 9;
    switch_value = false;
    NwPtlPCSimStep(&sim, 0.5f, switch_on);
    CHECK(sim.runs[0].count == 0);
    switch_value = true;
    NwPtlPCSimStep(&sim, 0.5f, switch_on);
    CHECK(sim.runs[0].count == 15);
    sim.runs[0].group = 2;
    sim.group = 3;
    uint32_t before = sim.runs[0].count;
    NwPtlPCSimStep(&sim, 0.1f, switch_on);
    CHECK(sim.runs[0].count <= before);
    NwPtlPCSimReset(&sim);
}

/* PTL 18: an effect's own image and its flipbook, in mode pc only. */
static const char FILE18[] =
    "PTL 18\n"
    "mode pc\n"
    "effect {\n"
    "    name \"SMOKE\"\n"
    "    life 2\n"
    "    rate 10\n"
    "    shape box\n"
    "    texture \"fx/smoke sheet.png\"\n"
    "    filter nearest\n"
    "    flipbook 4 2 6\n"
    "    flipbook_rate 12\n"
    "    flipbook_start random\n"
    LOOK
    "}\n"
    "effect {\n"
    "    name \"SPARK\"\n"
    "    life 1\n"
    "    rate 10\n"
    "    shape box\n"
    "    texture particle\n"
    "    flipbook 2 2\n"
    LOOK
    "}\n";

/* One effect in a file of the given head, with the given words: whether the reader takes it. */
static bool takes(const char *head, const char *words)
{
    char text[2048];
    snprintf(text, sizeof(text), "%seffect {\n    name \"X\"\n    life 1\n    rate 1\n    shape box\n%s" LOOK "}\n",
             head, words);
    NwPtlPCFile f;
    NUCOREPCERROR_s error;
    bool ok = read_text(&f, text, &error);
    NwPtlPCFree(&f);
    return ok;
}

static void test_pc18(void)
{
    NwPtlPCFile f;
    NUCOREPCERROR_s error;
    CHECK(read_text(&f, FILE18, &error));
    if (error.text[0]) {
        fprintf(stderr, "  %s\n", error.text);
    }
    const NwPtlPCEffect *smoke = find(&f, "SMOKE"), *spark = find(&f, "SPARK");
    CHECK(f.version == 18 && smoke && spark);
    if (smoke && spark) {
        CHECK(smoke->texture == 1 && !strcmp(smoke->texture_path, "fx/smoke sheet.png"));
        CHECK(smoke->flipbook[0] == 4 && smoke->flipbook[1] == 2 && smoke->flipbook[2] == 6);
        CHECK(smoke->flipbook_rate == 12.0f && smoke->flipbook_start == NW_PTLPC_FLIP_RANDOM);
        CHECK(spark->texture == 0 && !spark->texture_path);
        CHECK(spark->flipbook[2] == 4 && spark->flipbook_rate == 0.0f && spark->flipbook_start == NW_PTLPC_FLIP_FIRST);
    }
    NwPtlPCRetailType *types = NULL;
    NwPtlPCRetailEmitter *emitters = NULL;
    if (NwPtlPCRetail(&f, &types, &emitters, &error)) {
        NwPtlPCLook look;
        NwPtlPCBakeLook(&types[0], f.mode, &look);
        CHECK(look.flip[2] == 0.0f && look.own[0] == 0.0f); /* the bridge's to fill, from the effect */
    } else {
        CHECK(!"NwPtlPCRetail");
        fprintf(stderr, "  %s\n", error.text);
    }
    NwPtlPCFree(&f);

    const char *pc18 = "PTL 18\nmode pc\n";
    CHECK(takes(pc18, "    texture \"a.PNG\"\n"));
    /* on its own image the rect is from 0 to 4096 texels (the shader's 16 bits of 1/16) */
    static const char WIDE[] = "PTL 18\nmode pc\neffect {\n    name \"X\"\n    life 1\n    rate 1\n    shape box\n"
                               "    texture \"a.png\"\n    rect 0 0 4096 16\n    blend add\n"
                               "    colour {\n        key 0  1 1 1\n    }\n    alpha {\n        key 0  1\n    }\n"
                               "    width {\n        key 0  0.1\n    }\n    height {\n        key 0  0.1\n    }\n}\n";
    CHECK(!read_text(&f, WIDE, &error) && strstr(error.text, "4096"));
    NwPtlPCFree(&f);
    CHECK(takes("PTL 16\nmode retail\n", "    texture particle\n"));
    CHECK(!takes("PTL 17\nmode pc\n", "    texture \"a.png\"\n"));     /* an image needs PTL 18 */
    CHECK(!takes("PTL 18\nmode retail\n", "    flipbook 2 2\n"));       /* and mode pc */
    CHECK(!takes("PTL 17\nmode pc\n", "    flipbook 2 2\n"));
    CHECK(!takes(pc18, "    texture \"a.tga\"\n"));
    CHECK(!takes(pc18, "    texture \"C:/a.png\"\n"));
    CHECK(!takes(pc18, "    texture \"/a.png\"\n"));
    CHECK(!takes(pc18, "    flipbook 0 2\n"));
    CHECK(!takes(pc18, "    flipbook 65 1\n"));
    CHECK(!takes(pc18, "    flipbook 2 2 5\n"));
    CHECK(!takes(pc18, "    flipbook 2 2 0\n"));
    CHECK(!takes(pc18, "    flipbook_rate 10\n"));
    CHECK(!takes(pc18, "    flipbook_start random\n"));
    CHECK(!takes(pc18, "    flipbook 2 2\n    flipbook_rate -1\n"));
    CHECK(!takes("PTL 21\nmode pc\n", ""));
}

/* PTL 19: smooth curves and each particle's own values, in mode pc only. */
static const char FILE19[] =
    "PTL 19\n"
    "mode pc\n"
    "effect {\n"
    "    name \"PUFF\"\n"
    "    life 1\n"
    "    rate 600\n"
    "    shape box\n"
    "    life_var 0.5 2\n"
    "    size_var 0.8 1.2\n"
    "    rotation_start 0 6.283\n"
    "    spin 1 3 both\n"
    "    rect 0 0 32 32\n"
    "    blend add\n"
    "    colour {\n        smooth\n        key 0  1 1 1\n        key 0.5  1 0.5 0\n        key 1  0 0 0\n    }\n"
    "    colour_var {\n        key 0  0 0 1\n    }\n"
    "    alpha {\n        key 0  1\n        key 1  0\n    }\n"
    "    width {\n        smooth\n        key 0  0\n        key 0.5  1\n        key 1  0\n    }\n"
    "    height {\n        key 0  0.1\n    }\n"
    "}\n";

static void test_pc19(void)
{
    NwPtlPCFile f;
    NUCOREPCERROR_s error;
    CHECK(read_text(&f, FILE19, &error));
    if (error.text[0]) {
        fprintf(stderr, "  %s\n", error.text);
    }
    const NwPtlPCEffect *e = find(&f, "PUFF");
    CHECK(f.version == 19 && e);
    if (!e) {
        NwPtlPCFree(&f);
        return;
    }
    CHECK(e->life_var[0] == 0.5f && e->life_var[1] == 2.0f && e->size_var[0] == 0.8f && e->size_var[1] == 1.2f);
    CHECK(e->rotation_start[1] == 6.283 && e->spin[0] == 1.0 && e->spin[1] == 3.0 && e->spin_both);
    CHECK(e->curves[NW_PTLPC_COLOUR].smooth && e->curves[NW_PTLPC_WIDTH].smooth && !e->curves[NW_PTLPC_ALPHA_CURVE].smooth);
    CHECK(e->curves[NW_PTLPC_COLOUR_VAR].given && e->curves[NW_PTLPC_COLOUR_VAR].values == 3);

    /* the smooth curve: through its keys, never past them, rounder than the straight line, flat at its peak */
    const NwPtlPCCurve *w = &e->curves[NW_PTLPC_WIDTH];
    CHECK(NwPtlPCCurveAt(w, 0, 0.0f) == 0.0 && NwPtlPCCurveAt(w, 0, 0.5f) == 1.0 && NwPtlPCCurveAt(w, 0, 1.0f) == 0.0);
    double peak = 0.0;
    for (int i = 0; i <= 1000; i++) {
        double v = NwPtlPCCurveAt(w, 0, (float)i / 1000.0f);
        CHECK(v >= 0.0 && v <= 1.0);
        peak = v > peak ? v : peak;
    }
    CHECK(peak == 1.0);
    CHECK(NwPtlPCCurveAt(w, 0, 0.25f) > 0.5);              /* the line gives 0.5 */
    CHECK(NEAR(NwPtlPCCurveAt(w, 0, 0.49f), 1.0, 1e-3));     /* flat at the peak: 0.98 on the line */
    const double t2[4] = { NAN, 0.0, 1.0, NAN }, v2[4] = { 0.0, 2.0, 4.0, 0.0 };
    CHECK(NEAR(NwPtlPCPchip(t2, v2, 0.25), 2.5, 1e-12)); /* two keys: the line */
    const double t3[4] = { 0.0, 1.0, 2.0, 3.0 }, v3[4] = { 0.0, 1.0, 1.0, 5.0 };
    for (int i = 0; i <= 10; i++) {
        CHECK(NEAR(NwPtlPCPchip(t3, v3, 1.0 + i / 10.0), 1.0, 1e-12)); /* a flat stretch stays flat */
    }

    /* the look: the smooth envelope at the 64 ages, every other value as PTL 17's */
    NwPtlPCRetailType *types = NULL;
    NwPtlPCRetailEmitter *emitters = NULL;
    if (NwPtlPCRetail(&f, &types, &emitters, &error)) {
        CHECK(types[0].envelope_smooth[NW_PTLPC_WIDTH] && !types[0].envelope_smooth[NW_PTLPC_HEIGHT]);
        NwPtlPCLook look;
        NwPtlPCBakeLook(&types[0], f.mode, &look);
        CHECK(look.vary[0] == 1.0f && look.vary[7] == 0.0f); /* the bridge's to fill */
        /* corner v1 (the height edge) is height x cos(angle): constant; v0's x is -width/2 at angle 0 */
        double w16 = NwPtlPCCurveAt(w, 0, 16.0f / 64.0f) * NW_PTLPC_K_X * 0.5 * (640.0 / 256.0);
        CHECK(NEAR(-look.corner[16][0], w16, w16 * 1e-5));
    } else {
        CHECK(!"NwPtlPCRetail");
        fprintf(stderr, "  %s\n", error.text);
    }

    /* life_var: each particle its own life, between 0.5 and 2 s; the gone ones leave the pool whatever their order */
    NwPtlPCSim sim = { 0 };
    NwPtlPCRun *r = NwPtlPCSimAdd(&sim, e, 1, 3);
    float lo = 1e9f, hi = 0.0f;
    for (int step = 0; step < 150; step++) {
        NwPtlPCSimStep(&sim, 1.0f / 60.0f, NULL);
        r = &sim.runs[0];
        for (uint32_t k = 0; k < r->count; k++) {
            float life = 64.0f / r->parts[k].rate;
            lo = life < lo ? life : lo;
            hi = life > hi ? life : hi;
            CHECK((sim.clock - r->parts[k].birth) * r->parts[k].rate <= NW_PTLPC_GONE);
            CHECK(!k || r->parts[k].birth >= r->parts[k - 1].birth);
        }
    }
    CHECK(lo >= 0.5f && lo < 0.55f && hi <= 2.0f && hi > 1.9f);
    NwPtlPCSimReset(&sim);
    NwPtlPCFree(&f);

    const char *pc19 = "PTL 19\nmode pc\n";
    CHECK(takes(pc19, "    life_var 1 1\n    size_var 0 2\n    rotation_start -1 1\n    spin -2 2\n"));
    CHECK(!takes("PTL 18\nmode pc\n", "    life_var 0.5 2\n"));
    CHECK(!takes("PTL 19\nmode retail\n", "    size_var 1 2\n"));
    CHECK(!takes("PTL 18\nmode pc\n", "    spin 1 2\n"));
    CHECK(!takes(pc19, "    life_var 0 1\n"));
    CHECK(!takes(pc19, "    life_var 2 1\n"));
    CHECK(!takes(pc19, "    size_var -1 1\n"));
    CHECK(!takes(pc19, "    rotation_start 1 0\n"));
    CHECK(!takes(pc19, "    spin 2 1\n"));
    CHECK(!takes(pc19, "    spin 1 2 sideways\n"));
    static const char SMOOTH18[] = "PTL 18\nmode pc\neffect {\n    name \"X\"\n    life 1\n    rate 1\n    shape box\n"
                                   "    rect 0 0 32 32\n    blend add\n"
                                   "    colour {\n        key 0  1 1 1\n    }\n    alpha {\n        smooth\n"
                                   "        key 0  1\n    }\n"
                                   "    width {\n        key 0  0.1\n    }\n    height {\n        key 0  0.1\n    }\n}\n";
    CHECK(!read_text(&f, SMOOTH18, &error));
    NwPtlPCFree(&f);
}

/* PTL 20: the drawing order and the soft edge, in mode pc only. */
static void test_pc20(void)
{
    static const char FILE20[] = "PTL 20\nmode pc\neffect {\n    name \"FOG\"\n    life 1\n    rate 1\n    shape box\n"
                                 "    order -3\n    soft 0.75\n" LOOK "}\n";
    NwPtlPCFile f;
    NUCOREPCERROR_s error;
    CHECK(read_text(&f, FILE20, &error));
    const NwPtlPCEffect *e = find(&f, "FOG");
    CHECK(f.version == 20 && e && e->order == -3 && e->soft == 0.75f);
    NwPtlPCRetailType *types = NULL;
    NwPtlPCRetailEmitter *emitters = NULL;
    if (e && NwPtlPCRetail(&f, &types, &emitters, &error)) {
        NwPtlPCLook look;
        NwPtlPCBakeLook(&types[0], f.mode, &look);
        CHECK(look.soft[0] == 0.0f); /* the bridge's to fill */
    }
    NwPtlPCFree(&f);
    const char *pc20 = "PTL 20\nmode pc\n";
    CHECK(takes(pc20, "    order 1000\n"));
    CHECK(!takes("PTL 19\nmode pc\n", "    order 1\n"));
    CHECK(!takes("PTL 20\nmode retail\n", "    soft 1\n"));
    CHECK(!takes(pc20, "    order 1001\n"));
    CHECK(!takes(pc20, "    soft 0\n"));
    CHECK(!takes(pc20, "    soft -1\n"));
    static const char OPAQUE[] = "PTL 20\nmode pc\neffect {\n    name \"X\"\n    life 1\n    rate 1\n    shape box\n"
                                 "    soft 1\n    rect 0 0 32 32\n    blend opaque\n"
                                 "    colour {\n        key 0  1 1 1\n    }\n    alpha {\n        key 0  1\n    }\n"
                                 "    width {\n        key 0  0.1\n    }\n    height {\n        key 0  0.1\n    }\n}\n";
    CHECK(!read_text(&f, OPAQUE, &error) && strstr(error.text, "opaque"));
    NwPtlPCFree(&f);
}

int main(void)
{
    test_reader();
    test_pc18();
    test_pc19();
    test_pc20();
    NwPtlPCFile f;
    NUCOREPCERROR_s error;
    if (!read_text(&f, FILE17, &error)) {
        fprintf(stderr, "%s\n", error.text);
        return 1;
    }
    test_births(&f);
    test_local(&f);
    test_finite_burst(&f);
    test_spheres(&f);
    test_switch_group(&f);
    NwPtlPCFree(&f);
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    printf("ptlpc sim: ok\n");
    return 0;
}
