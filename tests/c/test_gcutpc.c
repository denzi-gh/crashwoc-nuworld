/* The PC cutscene reader (src/port/gcutpc) against docs/csp-spec.md.

     nuworld_test_gcutpc                          synthetic files: values, newer files, refused files
     nuworld_test_gcutpc --samples DIR NAME...    DIR/NAME.CSP against DIR/NAME.SAMPLES (crashWoCEditor's
                                                  pcf_tool.py samples: the reference evaluator's values) */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pcf_builder.h"
#include "port/gcutpc/internal.h"

#define PI_2 1.57079632679489661923
#define TOLERANCE 1e-5 /* relative to the value, absolute below 1: single precision's noise */

static int failures;

#define CHECK(x)                                                                                                     \
    do {                                                                                                             \
        if (!(x)) {                                                                                                  \
            fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #x);                                                 \
            failures++;                                                                                              \
        }                                                                                                            \
    } while (0)

static bool near(float a, float b)
{
    return fabsf(a - b) <= 1e-5f * fmaxf(1.0f, fabsf(a));
}

static const float IDENTITY[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

/* Building files. */

static void put_meta(PcfBuilder *b, float duration)
{
    PcfTable *meta = pcf_table(b, "META", "meta", 1);
    pcf_set_str(b, meta, 0, "name", "test");
    pcf_set(b, meta, 0, "duration", 0, duration);
    pcf_set(b, meta, 0, "units", 0, 1);
}

typedef struct Key {
    float t, v, a, b, c, d; /* hermite: a = slope; bezier: in_dt in_dv out_dt out_dv */
} Key;

typedef struct CurveSpec {
    int kind; /* 0 constant, 1 step, 2 linear, 3 hermite, 4 bezier */
    float constant;
    Key keys[4];
    int nkeys;
} CurveSpec;

static void put_curves(PcfBuilder *b, const CurveSpec *curves, int n)
{
    static const char *const tables[] = { NULL, "key_step", "key_linear", "key_hermite", "key_bezier" };
    uint32_t used[5] = { 0 };
    PcfTable *table = pcf_table(b, "CURV", "curve", (uint32_t)n);
    PcfTable *keys[5] = { NULL };
    for (int kind = 1; kind < 5; kind++) {
        keys[kind] = pcf_table(b, "CURV", tables[kind], 16);
    }
    for (int i = 0; i < n; i++) {
        const CurveSpec *c = &curves[i];
        pcf_set(b, table, (uint32_t)i, "kind", 0, c->kind);
        pcf_set(b, table, (uint32_t)i, "constant", 0, c->constant);
        pcf_set(b, table, (uint32_t)i, "first", 0, used[c->kind]);
        pcf_set(b, table, (uint32_t)i, "count", 0, c->nkeys);
        for (int k = 0; k < c->nkeys; k++) {
            PcfTable *kt = keys[c->kind];
            uint32_t r = used[c->kind]++;
            const Key *key = &c->keys[k];
            pcf_set(b, kt, r, "t", 0, key->t);
            pcf_set(b, kt, r, "v", 0, key->v);
            if (c->kind == 3) {
                pcf_set(b, kt, r, "slope", 0, key->a);
            } else if (c->kind == 4) {
                pcf_set(b, kt, r, "in_dt", 0, key->a);
                pcf_set(b, kt, r, "in_dv", 0, key->b);
                pcf_set(b, kt, r, "out_dt", 0, key->c);
                pcf_set(b, kt, r, "out_dv", 0, key->d);
            }
        }
    }
}

static void put_transform(PcfBuilder *b, PcfTable *transforms, PcfTable *channels, uint32_t index, int kind,
                          int flags, float length, const uint32_t *curves, uint32_t count, uint32_t first)
{
    pcf_set(b, transforms, index, "kind", 0, kind);
    pcf_set(b, transforms, index, "flags", 0, flags);
    pcf_set(b, transforms, index, "length", 0, length);
    pcf_set(b, transforms, index, "first", 0, first);
    pcf_set(b, transforms, index, "count", 0, count);
    for (uint32_t c = 0; c < count; c++) {
        pcf_set(b, channels, first + c, "curve", 0, curves[c]);
    }
}

enum { C_ZERO, C_TWO, C_QUARTER, C_TX, C_VISIBLE, C_HERMITE, C_BEZIER, C_SWITCHES, C_JUMP, C_COUNT };

#define KEY(time, value) { .t = (time), .v = (value) }
#define HERMITE(time, value, slope) { .t = (time), .v = (value), .a = (slope) }
#define BEZIER(time, value, in_dt, in_dv, out_dt, out_dv)                                                            \
    { .t = (time), .v = (value), .a = (in_dt), .b = (in_dv), .c = (out_dt), .d = (out_dv) }

static const CurveSpec scene_curves[C_COUNT] = {
    [C_ZERO] = { .kind = 0, .constant = 0 },
    [C_TWO] = { .kind = 0, .constant = 2 },
    [C_QUARTER] = { .kind = 0, .constant = (float)PI_2 },
    [C_TX] = { .kind = 2, .keys = { KEY(1, 0), KEY(11, 10) }, .nkeys = 2 },
    [C_VISIBLE] = { .kind = 1, .keys = { KEY(1, 0), KEY(5, 1) }, .nkeys = 2 },
    [C_HERMITE] = { .kind = 3, .keys = { HERMITE(0, 0, 0), HERMITE(2, 1, 0) }, .nkeys = 2 },
    [C_BEZIER] = { .kind = 4, .keys = { BEZIER(0, 0, 0, 0, 1, 0), BEZIER(3, 1, -1, 0, 0, 0) }, .nkeys = 2 },
    [C_SWITCHES] = { .kind = 1, .keys = { KEY(1, 0), KEY(5, 1) }, .nkeys = 2 },
    [C_JUMP] = { .kind = 1, .keys = { KEY(1, 0), KEY(5, 1), KEY(5, 3) }, .nkeys = 3 },
};

/* The scene of the tests below, the same as crashWoCEditor/tests/test_csp_eval.py's: a rigid whose tx rises 0..10
   over frames 1..11 and holds after its transform's length (6), turned a quarter about z, its x axis scaled by 2,
   moved to x 100; a still rigid; two cameras, switched at frame 5, the second on the rigid's transform's kind of
   channels but a camera's. */
static void put_scene(PcfBuilder *b, int camera_kind)
{
    pcf_spec_types(b);
    put_meta(b, 100);
    put_curves(b, scene_curves, C_COUNT);
    PcfTable *transforms = pcf_table(b, "XFRM", "transform", 2);
    PcfTable *channels = pcf_table(b, "XFRM", "channel", 8);
    const uint32_t rigid[7] = { C_TX, C_ZERO, C_ZERO, C_ZERO, C_ZERO, C_QUARTER, C_TWO };
    put_transform(b, transforms, channels, 0, 1, NUANIMPC_ROTATES | NUANIMPC_SCALES, 6, rigid, 7, 0);
    const uint32_t camera[1] = { C_TX };
    put_transform(b, transforms, channels, 1, camera_kind, NUANIMPC_ROTATES, 100, camera, 1, 7);

    PcfTable *sys = pcf_table(b, "CAMS", "camera_system", 1);
    pcf_set(b, sys, 0, "initial", 0, 0);
    pcf_set(b, sys, 0, "switches", 0, C_SWITCHES);
    PcfTable *cams = pcf_table(b, "CAMS", "camera", 2);
    for (uint32_t i = 0; i < 2; i++) {
        pcf_set(b, cams, i, "id", 0, i);
        pcf_set_str(b, cams, i, "name", NULL);
        pcf_set_matrix(b, cams, i, IDENTITY);
        pcf_set(b, cams, i, "transform", 0, i == 1 ? 1 : PCF_NONE);
    }
    float moved[16];
    memcpy(moved, IDENTITY, sizeof(moved));
    moved[12] = 100;
    PcfTable *rigids = pcf_table(b, "RIGS", "rigid", 2);
    for (uint32_t i = 0; i < 2; i++) {
        pcf_set_str(b, rigids, i, "name", i == 0 ? "a" : "b");
        pcf_set_str(b, rigids, i, "scene", NULL);
        pcf_set(b, rigids, i, "flags", 0, i == 0);
        pcf_set_matrix(b, rigids, i, moved);
        pcf_set(b, rigids, i, "transform", 0, i == 0 ? 0 : PCF_NONE);
        pcf_set(b, rigids, i, "visibility", 0, i == 0 ? C_VISIBLE : PCF_NONE);
    }
}

static NUGCUTPCSCENE_s *load(PcfBuilder *b, NUGCUTPCERROR_s *error)
{
    size_t size;
    uint8_t *data = pcf_finish(b, &size);
    NUGCUTPCSCENE_s *scene = NuGCutPCSceneLoad(data, size, error);
    memset(data, 0xAB, size); /* the definition keeps nothing of the bytes it was read from */
    free(data);
    pcf_free(b);
    return scene;
}

static NUGCUTPCSCENE_s *load_scene(void)
{
    PcfBuilder b = { 0 };
    put_scene(&b, 0);
    NUGCUTPCERROR_s error;
    NUGCUTPCSCENE_s *scene = load(&b, &error);
    if (!scene) {
        fprintf(stderr, "the test scene did not load: %s\n", error.text);
        exit(1);
    }
    return scene;
}

/* Values. */

/* Minimal, older records exercise absent optional fields as well as attachment to a model joint
   which has no animation track of its own. */
static void put_cast(PcfBuilder *b, uint32_t parent)
{
    put_scene(b, NUANIMPC_CAMERA);
    PCF_TYPE(b, "character", { "matrix", PCF_F32, 16 }, { "joint_count", PCF_U32, 1 }, { "animrate", PCF_F32, 1 });
    PCF_TYPE(b, "joint", { "name", PCF_STR, 1 });
    PCF_TYPE(b, "locator", { "matrix", PCF_F32, 16 }, { "flags", PCF_U8, 1 }, { "pivot", PCF_F32, 3 },
             { "parent_kind", PCF_U8, 1 }, { "parent", PCF_REF, 1 }, { "joint", PCF_REF, 1 });
    PcfTable *cast = pcf_table(b, "CHRS", "character", 1);
    PcfTable *joints = pcf_table(b, "CHRS", "joint", 1);
    pcf_set_str(b, joints, 0, "name", "shoulder");
    pcf_set(b, cast, 0, "joint_count", 0, 1);
    pcf_set(b, cast, 0, "animrate", 0, .5);
    pcf_set_matrix(b, cast, 0, IDENTITY);
    pcf_set(b, cast, 0, "matrix", 12, 5);
    PcfTable *loc = pcf_table(b, "LOCS", "locator", 1);
    pcf_set(b, loc, 0, "parent_kind", 0, NUGCUTPC_PARENT_CHARACTER);
    pcf_set(b, loc, 0, "parent", 0, parent);
    pcf_set(b, loc, 0, "joint", 0, 2);
    pcf_set_matrix(b, loc, 0, IDENTITY);
    pcf_set(b, loc, 0, "matrix", 13, 10);
    pcf_set(b, loc, 0, "flags", 0, 12);
    pcf_set(b, loc, 0, "pivot", 0, 2);
}

static void test_cast(void)
{
    PcfBuilder b = {0};
    put_cast(&b, 0);
    NUGCUTPCERROR_s error;
    NUGCUTPCSCENE_s *scene = load(&b, &error);
    CHECK(scene != NULL);
    if (!scene) return;
    NUGCUTPCCHARPOSE_s body;
    NUGCUTPCJOINTPOSE_s joint;
    NUGCUTPCLOCATORPOSE_s locator;
    CHECK(NuGCutPCCharacterCount(scene) == 1 && NuGCutPCLocatorCount(scene) == 1);
    CHECK(NuGCutPCCharacterSample(scene, 0, 5, &body) && !body.visible && body.animrate == .5f);
    CHECK(body.joint_count == 1 && body.weight_count == 0);
    CHECK(NuGCutPCJointSample(scene, 0, 0, 5, &joint) && !joint.animated && strcmp(joint.name, "shoulder") == 0);
    CHECK(NuGCutPCLocatorSample(scene, 0, 5, &locator) && locator.visible && locator.type_name == NULL);
    NUGCUTPCMTX_s out, palette[3] = {0};
    /* A quarter turn about Z: the local Y offset becomes negative X, the pivot's X becomes Y. */
    memcpy(palette[2].m, IDENTITY, sizeof(IDENTITY));
    palette[2].m[0] = palette[2].m[5] = 0;
    palette[2].m[1] = 1;
    palette[2].m[4] = -1;
    CHECK(!NuGCutPCLocatorMatrix(scene, 0, 5, NULL, 0, true, &out));
    CHECK(NuGCutPCLocatorMatrix(scene, 0, 5, palette, 3, true, &out) && out.m[12] == -5 && out.m[13] == 2);
    CHECK(NuGCutPCLocatorMatrix(scene, 0, 5, palette, 3, false, &out) && out.m[13] == 0);
    NuGCutPCSceneFree(scene);
    PcfBuilder bad = {0};
    put_cast(&bad, 2);
    scene = load(&bad, &error);
    CHECK(!scene && strstr(error.text, "parent"));
    NuGCutPCSceneFree(scene);
}

static NUGCUTPCSCENE_s *load_palette(uint32_t layer, uint32_t count, NUGCUTPCERROR_s *error)
{
    PcfBuilder b = {0};
    pcf_spec_types(&b);
    put_meta(&b, 11);
    put_curves(&b, scene_curves, C_COUNT);
    PCF_TYPE(&b, "character", { "joint_count", PCF_U32, 1 }, { "face", PCF_REF, 1 },
             { "extra_face_count", PCF_U32, 1 });
    PCF_TYPE(&b, "face_layer", { "transform", PCF_REF, 1 });
    PCF_TYPE(&b, "joint", { "transform", PCF_REF, 1 });
    PcfTable *cast = pcf_table(&b, "CHRS", "character", 1);
    pcf_set(&b, cast, 0, "joint_count", 0, 2);
    pcf_set(&b, cast, 0, "face", 0, 2);
    pcf_set(&b, cast, 0, "extra_face_count", 0, count);
    PcfTable *layers = pcf_table(&b, "CHRS", "face_layer", 1);
    pcf_set(&b, layers, 0, "transform", 0, layer);
    PcfTable *joints = pcf_table(&b, "CHRS", "joint", 2);
    pcf_set(&b, joints, 1, "transform", 0, 1);
    PcfTable *transforms = pcf_table(&b, "XFRM", "transform", 4);
    PcfTable *channels = pcf_table(&b, "XFRM", "channel", 10);
    const uint32_t root[] = { C_TX, C_ZERO, C_ZERO, C_ZERO, C_ZERO, C_ZERO, C_TWO };
    const uint32_t child[] = { C_TWO }, weights[] = { C_TX };
    put_transform(&b, transforms, channels, 0, NUANIMPC_JOINT, NUANIMPC_SCALES | NUANIMPC_JOINT_ORIENT,
                  11, root, 7, 0);
    put_transform(&b, transforms, channels, 1, NUANIMPC_JOINT, 0x10, 11, child, 1, 7);
    put_transform(&b, transforms, channels, 2, NUANIMPC_FACE, 0, 3, weights, 1, 8);
    const uint32_t second[] = { C_JUMP };
    put_transform(&b, transforms, channels, 3, NUANIMPC_FACE, 0, 11, second, 1, 9);
    return load(&b, error);
}

static void test_animated_palette(void)
{
    NUGCUTPCERROR_s error;
    NUGCUTPCSCENE_s *scene = load_palette(3, 1, &error);
    CHECK(scene != NULL);
    if (!scene) return;
    NUGCUTPCBONE_s bones[3] = {0};
    bones[0].parent = NUGCUTPC_NO_JOINT;
    bones[0].has_pivot = true;
    bones[0].pivot[0] = 1;
    bones[0].orientation.m[1] = 1;
    bones[0].orientation.m[4] = -1;
    bones[0].orientation.m[10] = 1;
    bones[2].parent = 1;
    memcpy(bones[2].bind_local.m, IDENTITY, sizeof(IDENTITY));
    bones[2].bind_local.m[14] = 3;
    NUGCUTPCMTX_s palette[3];
    float scale[3][3], weight;
    CHECK(NuGCutPCCharacterPalette(scene, 0, 3, bones, 3, 0, palette, scale));
    CHECK(near(palette[0].m[12], 1) && near(palette[0].m[13], 2) && near(scale[0][0], 2));
    CHECK(near(palette[1].m[1], 1) && near(palette[1].m[13], 6) && near(scale[1][0], 1));
    CHECK(near(palette[2].m[14], 3) && near(palette[2].m[13], 6));
    CHECK(NuGCutPCFaceWeight(scene, 0, 0, 9, &weight) && near(weight, 2));
    CHECK(!NuGCutPCFaceWeight(scene, 0, 1, 9, &weight));
    NUGCUTPCCHARPOSE_s pose;
    CHECK(NuGCutPCCharacterSample(scene, 0, 3, &pose) && pose.face_layer_count == 2);
    CHECK(NuGCutPCFaceWeightCount(scene, 0, 1) == 1);
    CHECK(NuGCutPCFaceLayerWeight(scene, 0, 0, 0, 2.5f, &weight) && near(weight, 1.5f));
    CHECK(NuGCutPCFaceLayerWeight(scene, 0, 1, 0, 2.5f, &weight) && near(weight, 0));
    CHECK(NuGCutPCFaceLayerWeight(scene, 0, 1, 0, 5, &weight) && near(weight, 3));
    CHECK(!NuGCutPCFaceLayerWeight(scene, 0, 2, 0, 1, &weight));
    bones[2].parent = 2;
    CHECK(!NuGCutPCCharacterPalette(scene, 0, 3, bones, 3, 0, palette, scale));
    NuGCutPCSceneFree(scene);
    CHECK(!load_palette(1, 1, &error)); /* joint transform used as a face */
    CHECK(!load_palette(3, 2, &error)); /* range extends past the face table */
}

static void test_sampled_palette(void)
{
    for (unsigned invalid = 0; invalid < 2; invalid++) {
        PcfBuilder b = {0};
        pcf_spec_types(&b);
        put_meta(&b, 10);
        PCF_TYPE(&b, "character", {"joint_count", PCF_U32, 1});
        PCF_TYPE(&b, "joint", {"transform", PCF_REF, 1});
        PCF_TYPE(&b, "palette_sample", {"character", PCF_U32, 1}, {"time", PCF_F32, 1},
                 {"first_matrix", PCF_U32, 1}, {"rig_lo", PCF_U32, 1}, {"rig_hi", PCF_U32, 1});
        PCF_TYPE(&b, "palette_matrix", {"m", PCF_F32, 16});
        PcfTable *cast = pcf_table(&b, "CHRS", "character", 1);
        pcf_set(&b, cast, 0, "joint_count", 0, 1);
        PcfTable *joints = pcf_table(&b, "CHRS", "joint", 1);
        pcf_set(&b, joints, 0, "transform", 0, PCF_NONE);
        PcfTable *samples = pcf_table(&b, "CHRS", "palette_sample", 1);
        pcf_set(&b, samples, 0, "time", 0, 4);
        pcf_set(&b, samples, 0, "first_matrix", 0, invalid);
        PcfTable *matrices = pcf_table(&b, "CHRS", "palette_matrix", 1);
        float matrix[16];
        memcpy(matrix, IDENTITY, sizeof(matrix));
        matrix[14] = -3.25f;
        for (unsigned col = 0; col < 16; col++) pcf_set(&b, matrices, 0, "m", col, matrix[col]);

        NUGCUTPCBONE_s bone = {.parent = NUGCUTPC_NO_JOINT};
        memcpy(bone.bind_local.m, IDENTITY, sizeof(IDENTITY));
        const char *names[] = {"head"};
        uint64_t rig = NuGCutPCRigSignature(&bone, names, 1);
        CHECK(rig == UINT64_C(0x10b17caba85bf3da)); /* editor codec fixture */
        pcf_set(&b, samples, 0, "rig_lo", 0, (uint32_t)rig);
        pcf_set(&b, samples, 0, "rig_hi", 0, (uint32_t)(rig >> 32));
        NUGCUTPCERROR_s error;
        NUGCUTPCSCENE_s *scene = load(&b, &error);
        if (invalid) {
            CHECK(!scene && strstr(error.text, "invalid matrix range"));
        } else {
            CHECK(scene);
            if (scene) {
                NUGCUTPCMTX_s result;
                float scale[1][3];
                CHECK(NuGCutPCCharacterPalette(scene, 0, 4, &bone, 1, rig, &result, scale));
                CHECK(memcmp(result.m, matrix, sizeof(matrix)) == 0);
                names[0] = "replacement";
                uint64_t swapped = NuGCutPCRigSignature(&bone, names, 1);
                CHECK(swapped != rig);
                CHECK(NuGCutPCCharacterPalette(scene, 0, 4, &bone, 1, swapped, &result, scale));
                CHECK(memcmp(result.m, IDENTITY, sizeof(IDENTITY)) == 0);
                CHECK(NuGCutPCCharacterPalette(scene, 0, 4, &bone, 1, 0, &result, scale));
                CHECK(memcmp(result.m, IDENTITY, sizeof(IDENTITY)) == 0);
                CHECK(NuGCutPCCharacterPalette(scene, 0, 4.5f, &bone, 1, rig, &result, scale));
                CHECK(memcmp(result.m, IDENTITY, sizeof(IDENTITY)) == 0);
            }
        }
        NuGCutPCSceneFree(scene);
    }
}

static void test_curves(void)
{
    NUGCUTPCSCENE_s *scene = load_scene();
    const NUANIMPCCURVE_s *c = scene->anim.curves;
    CHECK(NuAnimPCCurveEval(&c[C_TWO], 50) == 2);
    CHECK(NuAnimPCCurveEval(&c[C_TX], -5) == 0);    /* before the first key: the first */
    CHECK(NuAnimPCCurveEval(&c[C_TX], 500) == 10);  /* after the last: the last */
    CHECK(near(NuAnimPCCurveEval(&c[C_TX], 3.5f), 2.5f));
    CHECK(NuAnimPCCurveEval(&c[C_JUMP], 4.9f) == 0);
    CHECK(NuAnimPCCurveEval(&c[C_JUMP], 5) == 3);   /* two keys at one time: a jump to the later */
    CHECK(near(NuAnimPCCurveEval(&c[C_HERMITE], 1), 0.5f));
    CHECK(near(NuAnimPCCurveEval(&c[C_HERMITE], 0.5f), 0.15625f));
    CHECK(near(NuAnimPCCurveEval(&c[C_BEZIER], 1.5f), 0.5f));
    CHECK(NuAnimPCCurveEval(&c[C_BEZIER], 0.5f) < 0.5f / 3);
    NuGCutPCSceneFree(scene);
}

static void test_rigids(void)
{
    NUGCUTPCSCENE_s *scene = load_scene();
    NUGCUTPCMTX_s m;
    NuGCutPCRigidMatrix(scene, 0, 3, &m);
    const float expected[16] = { 0, 2, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 102, 0, 0, 1 };
    for (int i = 0; i < 16; i++) {
        CHECK(fabsf(m.m[i] - expected[i]) < 1e-5f);
    }
    NuGCutPCRigidMatrix(scene, 0, 50, &m);
    CHECK(near(m.m[12], 105)); /* held at the transform's length, then moved */
    NuGCutPCRigidMatrix(scene, 1, 3, &m);
    CHECK(m.m[12] == 100 && m.m[0] == 1);
    CHECK(!NuGCutPCRigidVisible(scene, 0, 1) && !NuGCutPCRigidVisible(scene, 0, 4.9f));
    CHECK(NuGCutPCRigidVisible(scene, 0, 5));
    CHECK(!NuGCutPCRigidVisible(scene, 1, 1)); /* no track: its flag */
    CHECK(NuGCutPCRigidCount(scene) == 2 && strcmp(NuGCutPCRigidName(scene, 1), "b") == 0);
    CHECK(strcmp(NuGCutPCSceneName(scene), "test") == 0 && NuGCutPCSceneDuration(scene) == 100);
    NuGCutPCSceneFree(scene);
}

/* rigid_sample: the object's matrix at its times, a blend inside a continuous segment, the curves elsewhere, and
   the rows the reader refuses. */
static void test_rigid_samples(void)
{
    for (unsigned malformed = 0; malformed < 4; malformed++) {
        PcfBuilder b = {0};
        put_scene(&b, 0);
        PCF_TYPE(&b, "rigid_sample", {"rigid", PCF_U32, 1}, {"time", PCF_F32, 1}, {"matrix", PCF_F32, 16},
                 {"blend_next", PCF_U8, 1});
        PcfTable *samples = pcf_table(&b, "RIGS", "rigid_sample", 3);
        float matrix[16];
        memcpy(matrix, IDENTITY, sizeof(matrix));
        matrix[12] = 38.125f;
        pcf_set(&b, samples, 0, "rigid", 0, 0);
        pcf_set(&b, samples, 0, "time", 0, 3);
        pcf_set(&b, samples, 0, "blend_next", 0, 1);
        pcf_set_matrix(&b, samples, 0, matrix);
        pcf_set(&b, samples, 1, "rigid", 0, malformed == 1 ? 2 : 0);
        pcf_set(&b, samples, 1, "time", 0, malformed == 2 ? 3 : 4);
        pcf_set(&b, samples, 1, "blend_next", 0, malformed == 3);
        pcf_set_matrix(&b, samples, 1, IDENTITY);
        pcf_set(&b, samples, 2, "rigid", 0, 1);
        pcf_set(&b, samples, 2, "time", 0, 9);
        pcf_set_matrix(&b, samples, 2, matrix);
        NUGCUTPCERROR_s error;
        NUGCUTPCSCENE_s *scene = load(&b, &error);
        CHECK((scene != NULL) == !malformed);
        if (scene && !malformed) {
            NUGCUTPCMTX_s m;
            NuGCutPCRigidMatrix(scene, 0, 3, &m);
            CHECK(memcmp(m.m, matrix, sizeof(matrix)) == 0);
            NuGCutPCRigidMatrix(scene, 0, 3.5f, &m);
            CHECK(near(m.m[12], 19.0625f) && m.m[0] == 1); /* halfway between the two samples */
            NuGCutPCRigidMatrix(scene, 0, 4, &m);
            CHECK(memcmp(m.m, IDENTITY, sizeof(IDENTITY)) == 0);
            NuGCutPCRigidMatrix(scene, 0, 50, &m);
            CHECK(near(m.m[12], 105)); /* past its samples: the curves, as without them */
            NuGCutPCRigidMatrix(scene, 1, 9, &m);
            CHECK(memcmp(m.m, matrix, sizeof(matrix)) == 0); /* an object with no transform */
            NuGCutPCRigidMatrix(scene, 1, 3, &m);
            CHECK(m.m[12] == 100);
        }
        if (malformed) CHECK(strstr(error.text, "rigid sample"));
        NuGCutPCSceneFree(scene);
    }
}

/* A scene's angle table: its rotations go through it, a quarter turn on for the cosine, and through sinf and cosf
   again without it; another scene keeps its own. */
static void test_angle_table(void)
{
    static float table[65536], halves[65536];
    for (int i = 0; i < 65536; i++) {
        table[i] = (float)sin(i * (2 * 3.14159265358979323846 / 65536));
        halves[i] = 0.5f; /* no sine at all: a table is used as it is */
    }
    NUGCUTPCSCENE_s *scene = load_scene(), *other = load_scene();
    NUGCUTPCMTX_s plain, stepped, m;
    NuGCutPCRigidMatrix(scene, 0, 3, &plain);
    NuGCutPCSceneAngleTable(scene, table);
    NuGCutPCRigidMatrix(scene, 0, 3, &stepped);
    for (int i = 0; i < 16; i++) {
        CHECK(fabsf(stepped.m[i] - plain.m[i]) < 2e-4f); /* a step is 1/65536 of a turn */
    }
    NuGCutPCSceneAngleTable(scene, halves);
    NuGCutPCRigidMatrix(scene, 0, 3, &m);
    CHECK(m.m[0] == 0.25f * 2 && m.m[2] == -0.5f * 2); /* cy*cz and -sy, by the X scale of 2 */
    NuGCutPCRigidMatrix(other, 0, 3, &m);
    CHECK(memcmp(m.m, plain.m, sizeof(plain.m)) == 0);
    NuGCutPCSceneAngleTable(scene, NULL);
    NuGCutPCRigidMatrix(scene, 0, 3, &m);
    CHECK(memcmp(m.m, plain.m, sizeof(plain.m)) == 0);
    NuGCutPCSceneFree(scene);
    NuGCutPCSceneFree(other);
}

static void test_cameras(void)
{
    NUGCUTPCSCENE_s *scene = load_scene();
    CHECK(NuGCutPCCameraCount(scene) == 2);
    CHECK(NuGCutPCCameraShown(scene, 1) == 0 && NuGCutPCCameraShown(scene, 5) == 1);
    NUGCUTPCMTX_s m;
    NuGCutPCCameraMatrix(scene, 1, 3, &m);
    CHECK(near(m.m[12], 2)); /* a camera has no base position */
    NuGCutPCCameraMatrix(scene, 0, 3, &m);
    CHECK(memcmp(m.m, IDENTITY, sizeof(IDENTITY)) == 0);
    NuGCutPCSceneFree(scene);
}

static void test_camera_samples(void)
{
    for (unsigned malformed = 0; malformed < 6; malformed++) {
        PcfBuilder b = {0};
        put_scene(&b, 0);
        PCF_TYPE(&b, "camera_sample", {"camera", PCF_U32, 1}, {"time", PCF_F32, 1}, {"matrix", PCF_F32, 16},
                 {"blend_next", PCF_U8, 1});
        PcfTable *samples = pcf_table(&b, "CAMS", "camera_sample", 2);
        float matrix[16];
        memcpy(matrix, IDENTITY, sizeof(matrix));
        matrix[12] = 38.125f;
        if (malformed == 3) {
            matrix[0] = matrix[5] = 0;
            matrix[1] = 1;
            matrix[4] = -1;
        }
        if (malformed == 4) matrix[1] = .5f;
        pcf_set(&b, samples, 0, "blend_next", 0, malformed == 3 || malformed == 4);
        pcf_set(&b, samples, 1, "blend_next", 0, malformed == 5);
        pcf_set(&b, samples, 0, "camera", 0, 1);
        pcf_set(&b, samples, 0, "time", 0, 5);
        pcf_set_matrix(&b, samples, 0, matrix);
        pcf_set(&b, samples, 1, "camera", 0, malformed == 1 ? 2 : 1);
        pcf_set(&b, samples, 1, "time", 0, malformed == 2 ? 5 : 6);
        pcf_set_matrix(&b, samples, 1, IDENTITY);

        NUGCUTPCERROR_s error;
        NUGCUTPCSCENE_s *scene = load(&b, &error);
        if (!malformed || malformed == 3 || malformed == 4) {
            CHECK(scene);
            if (scene) {
                instNUGCUTPCSCENE_s *inst = instNuGCutPCSceneCreate(scene);
                instNuGCutPCSceneStart(inst);
                instNuGCutPCSceneUpdate(inst, 4);
                NUGCUTPCMTX_s out;
                CHECK(instNuGCutPCSceneCamera(inst, &out) == 1);
                CHECK(memcmp(out.m, matrix, sizeof(matrix)) == 0);
                instNuGCutPCSceneUpdate(inst, .5f);
                CHECK(instNuGCutPCSceneCamera(inst, &out) == 1);
                CHECK(near(out.m[12], malformed == 3 ? 19.0625f : 4.5f));
                if (malformed == 3) {
                    CHECK(near(out.m[0], sqrtf(.5f)) && near(out.m[1], sqrtf(.5f)));
                }
                instNuGCutPCSceneUpdate(inst, .5f);
                CHECK(instNuGCutPCSceneCamera(inst, &out) == 1);
                CHECK(memcmp(out.m, IDENTITY, sizeof(IDENTITY)) == 0);
                instNuGCutPCSceneDestroy(inst);
            }
        } else {
            CHECK(!scene && strstr(error.text, "camera sample"));
        }
        NuGCutPCSceneFree(scene);
    }
}

static void test_signals(void)
{
    for (unsigned invalid = 0; invalid < 3; invalid++) {
        PcfBuilder b = {0};
        put_scene(&b, 0);
        PCF_TYPE(&b, "signal", {"name", PCF_STR, 1}, {"curve", PCF_REF, 1});
        PcfTable *signals = pcf_table(&b, "SIGS", "signal", 2);
        pcf_set_str(&b, signals, 0, "name", "sky.light");
        pcf_set_str(&b, signals, 1, "name", invalid == 1 ? "sky.light" : "earth.mix");
        pcf_set(&b, signals, 0, "curve", 0, invalid == 2 ? PCF_NONE : C_TWO);
        pcf_set(&b, signals, 1, "curve", 0, C_TX);
        NUGCUTPCERROR_s error;
        NUGCUTPCSCENE_s *scene = load(&b, &error);
        if (invalid) {
            CHECK(!scene);
        } else {
            CHECK(scene);
            float value = -1;
            CHECK(NuGCutPCSignalCount(scene) == 2);
            const char *name = NuGCutPCSignalName(scene, 0);
            CHECK(name && !strcmp(name, "earth.mix"));
            CHECK(NuGCutPCSignalAt(scene, 0, 4, &value) && near(value, 3));
            CHECK(!NuGCutPCSignalAt(scene, 2, 4, &value) && near(value, 3));
            CHECK(NuGCutPCSignalSample(scene, "earth.mix", 4, &value) && near(value, 3));
            CHECK(NuGCutPCSignalSample(scene, "sky.light", 4, &value) && near(value, 2));
            CHECK(!NuGCutPCSignalSample(scene, "Earth.mix", 4, &value) && near(value, 2));
        }
        NuGCutPCSceneFree(scene);
    }
}

static void test_instance(void)
{
    NUGCUTPCSCENE_s *scene = load_scene();
    instNUGCUTPCSCENE_s *inst = instNuGCutPCSceneCreate(scene);
    NUGCUTPCMTX_s m;
    instNuGCutPCSceneStart(inst);
    CHECK(instNuGCutPCSceneTime(inst) == 1 && instNuGCutPCSceneCamera(inst, &m) == 0);
    instNuGCutPCSceneUpdate(inst, 4);
    CHECK(instNuGCutPCSceneCamera(inst, &m) == 1 && near(m.m[12], 4));
    CHECK(instNuGCutPCSceneRigid(inst, 0, &m) && near(m.m[12], 104));
    instNuGCutPCSceneUpdate(inst, 200);
    CHECK(instNuGCutPCSceneIsFinished(inst) && instNuGCutPCSceneTime(inst) == 100);
    instNuGCutPCSceneSetLooping(inst, true);
    instNuGCutPCSceneStart(inst);
    instNuGCutPCSceneUpdate(inst, 104);
    CHECK(!instNuGCutPCSceneIsFinished(inst) && near(instNuGCutPCSceneTime(inst), 6));
    instNuGCutPCSceneDestroy(inst);
    NuGCutPCSceneFree(scene);
}

/* A newer writer: a field, a record type and a section this reader does not know; an older one: a field missing. */
static void test_newer_and_older_files(void)
{
    PcfBuilder b = { 0 };
    PCF_TYPE(&b, "rigid", { "lod", PCF_U32, 1 }, { "visibility", PCF_REF, 1 }, { "name", PCF_STR, 1 },
             { "flags", PCF_U8, 1 }, { "matrix", PCF_F32, 16 }, { "transform", PCF_REF, 1 });
    PCF_TYPE(&b, "meta", { "name", PCF_STR, 1 }, { "duration", PCF_F32, 1 }); /* no units */
    PCF_TYPE(&b, "future_thing", { "x", PCF_F32, 1 });
    PcfTable *meta = pcf_table(&b, "META", "meta", 1);
    pcf_set(&b, meta, 0, "duration", 0, 10);
    pcf_set_str(&b, meta, 0, "name", NULL);
    PcfTable *rigids = pcf_table(&b, "RIGS", "rigid", 1);
    pcf_set(&b, rigids, 0, "lod", 0, 3);
    pcf_set(&b, rigids, 0, "visibility", 0, PCF_NONE);
    pcf_set(&b, rigids, 0, "transform", 0, PCF_NONE);
    pcf_set_str(&b, rigids, 0, "name", "box");
    pcf_set(&b, rigids, 0, "flags", 0, 1);
    pcf_set_matrix(&b, rigids, 0, IDENTITY);
    pcf_table(&b, "RIGS", "future_thing", 2);
    static const uint8_t anything[] = "anything";
    pcf_raw(&b, "WHAT", anything, sizeof(anything));
    NUGCUTPCERROR_s error;
    NUGCUTPCSCENE_s *scene = load(&b, &error);
    CHECK(scene != NULL);
    if (!scene) {
        fprintf(stderr, "  %s\n", error.text);
        return;
    }
    CHECK(scene->units == 1 && scene->name == NULL);
    CHECK(NuGCutPCRigidCount(scene) == 1 && strcmp(NuGCutPCRigidName(scene, 0), "box") == 0);
    CHECK(scene->rigids.rigids[0].scene == NULL && NuGCutPCRigidVisible(scene, 0, 1));
    CHECK(NuGCutPCCameraCount(scene) == 0 && NuGCutPCCameraShown(scene, 1) == NUGCUTPC_NO_CAMERA);
    NuGCutPCSceneFree(scene);
}

/* Refused files: each is the test scene with one thing wrong, and the reason names it. */

typedef void (*Spoil)(PcfBuilder *b);

static void refused(const char *what, Spoil spoil, int camera_kind, const char *reason)
{
    PcfBuilder b = { 0 };
    put_scene(&b, camera_kind);
    if (spoil) {
        spoil(&b);
    }
    NUGCUTPCERROR_s error;
    NUGCUTPCSCENE_s *scene = load(&b, &error);
    if (scene || !strstr(error.text, reason)) {
        fprintf(stderr, "test_refused: %s: %s (expected \"%s\")\n", what, scene ? "loaded" : error.text, reason);
        failures++;
    }
    NuGCutPCSceneFree(scene);
}

static PcfTable *table_of(PcfBuilder *b, const char *section, const char *type)
{
    PcfSection *s = pcf_section(b, section);
    int t = pcf_type_named(b, type);
    for (int i = 0; i < s->ntables; i++) {
        if (s->tables[i].type == t) {
            return &s->tables[i];
        }
    }
    return NULL;
}

static void spoil_ref(PcfBuilder *b)
{
    pcf_set(b, table_of(b, "RIGS", "rigid"), 0, "visibility", 0, 99);
}

static void spoil_visibility_kind(PcfBuilder *b)
{
    pcf_set(b, table_of(b, "RIGS", "rigid"), 0, "visibility", 0, C_TX);
}

static void spoil_key_order(PcfBuilder *b)
{
    pcf_set(b, table_of(b, "CURV", "key_linear"), 1, "t", 0, -3);
}

static void spoil_key_range(PcfBuilder *b)
{
    pcf_set(b, table_of(b, "CURV", "curve"), C_TX, "first", 0, 15);
}

static void spoil_curve_kind(PcfBuilder *b)
{
    pcf_set(b, table_of(b, "CURV", "curve"), 0, "kind", 0, 9);
}

static void spoil_field_type(PcfBuilder *b)
{
    b->types[pcf_type_named(b, "rigid")].fields[2].type = PCF_U32; /* flags written as a u32 */
}

static void spoil_channels(PcfBuilder *b)
{
    pcf_set(b, table_of(b, "XFRM", "transform"), 0, "count", 0, 12);
}

static void test_refused(void)
{
    refused("a reference past its table", spoil_ref, 0, "curve 99");
    refused("a visibility that is no step", spoil_visibility_kind, 0, "not a step curve");
    refused("keys out of order", spoil_key_order, 0, "comes before");
    refused("keys outside their table", spoil_key_range, 0, "not in its table");
    refused("an unknown curve kind", spoil_curve_kind, 0, "kind 9");
    refused("a field of another type", spoil_field_type, 0, "rigid.flags");
    refused("channels past their table", spoil_channels, 0, "outside their table");
    refused("a camera on a rigid's transform", NULL, 1, "is a rigid, not a camera");
}

static void test_refused_containers(void)
{
    NUGCUTPCERROR_s error;
    CHECK(!NuGCutPCSceneLoad("CUTP", 4, &error) && strstr(error.text, "shorter"));
    uint8_t other[32] = "NOPE";
    CHECK(!NuGCutPCSceneLoad(other, sizeof(other), &error) && strstr(error.text, "signature"));

    PcfBuilder b = { 0 };
    put_scene(&b, 0);
    b.major = 2;
    CHECK(!load(&b, &error) && strstr(error.text, "version 2"));

    PcfBuilder c = { 0 };
    put_scene(&c, 0);
    size_t size;
    uint8_t *data = pcf_finish(&c, &size);
    pcf_put_u32(data + 32 + 8, (uint32_t)size); /* the first section starts at the end of the file */
    CHECK(!NuGCutPCSceneLoad(data, size, &error) && strstr(error.text, "past the end"));
    for (size_t cut = 0; cut < size; cut += 7) { /* every truncation is refused, none read out of bounds */
        NUGCUTPCSCENE_s *s = NuGCutPCSceneLoad(data, cut, &error);
        CHECK(s == NULL);
        NuGCutPCSceneFree(s);
    }
    free(data);
    pcf_free(&c);
}

/* Against the reference evaluator's samples. */

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = malloc(n > 0 ? (size_t)n : 1);
    *size = data ? fread(data, 1, (size_t)n, f) : 0;
    fclose(f);
    return data;
}

typedef struct Compare {
    long samples, wrong;
    double worst;
} Compare;

static void compare_matrix(Compare *c, const NUGCUTPCMTX_s *have, const float want[16], const char *line)
{
    double worst = 0;
    for (int i = 0; i < 16; i++) {
        double error = fabs((double)have->m[i] - want[i]) / fmax(1.0, fabs(want[i]));
        worst = isfinite(error) ? fmax(worst, error) : INFINITY;
    }
    c->samples++;
    c->worst = fmax(c->worst, worst);
    if (worst > TOLERANCE && c->wrong++ < 5) {
        fprintf(stderr, "  off by %.3g: %.80s\n", worst, line);
    }
}

static bool read_matrix(const char *text, float m[16])
{
    char *end;
    for (int i = 0; i < 16; i++) {
        m[i] = strtof(text, &end);
        if (end == text) {
            return false;
        }
        text = end;
    }
    return true;
}

static void compare_line(const NUGCUTPCSCENE_s *scene, Compare *c, const char *line)
{
    unsigned index;
    int shown, visible, used;
    float t, want[16];
    NUGCUTPCMTX_s have;
    unsigned characters, locators;
    if (sscanf(line, "counts %u %u", &characters, &locators) == 2) {
        c->samples++;
        c->wrong += characters != NuGCutPCCharacterCount(scene) || locators != NuGCutPCLocatorCount(scene);
    } else if (sscanf(line, "camera %f %d", &t, &shown) == 2) {
        c->samples++;
        if (NuGCutPCCameraShown(scene, t) != shown && c->wrong++ < 5) {
            fprintf(stderr, "  camera %d expected: %.80s\n", NuGCutPCCameraShown(scene, t), line);
        }
    } else if (sscanf(line, "cammtx %u %f%n", &index, &t, &used) == 2 && read_matrix(line + used, want)) {
        NuGCutPCCameraMatrix(scene, index, t, &have);
        compare_matrix(c, &have, want, line);
    } else if (sscanf(line, "rigid %u %f %d%n", &index, &t, &visible, &used) == 3 && read_matrix(line + used, want)) {
        NuGCutPCRigidMatrix(scene, index, t, &have);
        compare_matrix(c, &have, want, line);
        if (NuGCutPCRigidVisible(scene, index, t) != (visible != 0) && c->wrong++ < 5) {
            fprintf(stderr, "  visibility: %.80s\n", line);
        }
    } else {
        unsigned part, count, weights;
        float a, b, d;
        NUGCUTPCCHARPOSE_s ch;
        NUGCUTPCJOINTPOSE_s j;
        NUGCUTPCLOCATORPOSE_s l;
        if (sscanf(line, "body %u %f %d %f %f %f %u %u%n", &index, &t, &visible, &a, &b, &d,
                   &count, &weights, &used) == 8 && read_matrix(line + used, want)) {
            if (!NuGCutPCCharacterSample(scene, index, t, &ch)) { c->wrong++; return; }
            compare_matrix(c, &ch.matrix, want, line);
            c->wrong += ch.visible != (visible != 0) || !near(ch.animix, a) || !near(ch.animrate, b) ||
                        !near(ch.blendframes, d) || ch.joint_count != count || ch.weight_count != weights;
        } else if (sscanf(line, "joint %u %u %f %d%n", &index, &part, &t, &visible, &used) == 4) {
            c->samples++;
            if (!NuGCutPCJointSample(scene, index, part, t, &j) || j.animated != (visible >= 0)) {
                c->wrong++;
            } else if (j.animated) {
                if (!read_matrix(line + used, want)) {
                    c->wrong++;
                    return;
                }
                c->wrong += j.flags != visible;
                compare_matrix(c, &j.local, want, line);
            }
        } else if (sscanf(line, "face_layer %u %u %u %f %f", &index, &part, &weights, &t, &a) == 5) {
            c->samples++;
            c->wrong += !NuGCutPCFaceLayerWeight(scene, index, part, weights, t, &b) || !near(a, b);
        } else if (sscanf(line, "weight %u %u %f %f", &index, &part, &t, &a) == 4) {
            c->samples++;
            c->wrong += !NuGCutPCFaceWeight(scene, index, part, t, &b) || !near(a, b);
        } else if (sscanf(line, "locator %u %f %d %f%n", &index, &t, &visible, &a, &used) == 4 &&
                   read_matrix(line + used, want)) {
            if (!NuGCutPCLocatorSample(scene, index, t, &l)) { c->wrong++; return; }
            compare_matrix(c, &l.local, want, line);
            c->wrong += l.visible != (visible != 0) || !near(l.value, a);
        } else if (strncmp(line, "csp-samples 1", 13) != 0) {
            fprintf(stderr, "unknown or incomplete sample: %.80s\n", line);
            c->wrong++;
        }
    }
}

static int compare_samples(const char *dir, const char *name)
{
    char path[1024];
    size_t size, text_size;
    snprintf(path, sizeof(path), "%s/%s.CSP", dir, name);
    uint8_t *data = read_file(path, &size);
    snprintf(path, sizeof(path), "%s/%s.SAMPLES", dir, name);
    char *text = (char *)read_file(path, &text_size);
    NUGCUTPCERROR_s error = { "" };
    NUGCUTPCSCENE_s *scene = data ? NuGCutPCSceneLoad(data, size, &error) : NULL;
    if (!scene || !text) {
        fprintf(stderr, "%s: %s\n", name, scene ? "no samples" : error.text[0] ? error.text : "no .CSP");
        free(data);
        free(text);
        NuGCutPCSceneFree(scene);
        return 1;
    }
    text = realloc(text, text_size + 1);
    text[text_size] = '\0';
    Compare c = { 0 };
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        compare_line(scene, &c, line);
    }
    printf("%-10s %8ld samples, worst %.1e, %ld wrong\n", name, c.samples, c.worst, c.wrong);
    NuGCutPCSceneFree(scene);
    free(data);
    free(text);
    return c.wrong != 0 || c.samples == 0;
}

int main(int argc, char **argv)
{
    if (argc >= 3 && strcmp(argv[1], "--samples") == 0) {
        int wrong = 0;
        for (int i = 3; i < argc; i++) {
            wrong += compare_samples(argv[2], argv[i]);
        }
        printf("%d of %d match the reference evaluator\n", argc - 3 - wrong, argc - 3);
        return wrong != 0;
    }
    test_curves();
    test_cast();
    test_animated_palette();
    test_sampled_palette();
    test_rigids();
    test_rigid_samples();
    test_angle_table();
    test_cameras();
    test_camera_samples();
    test_signals();
    test_instance();
    test_newer_and_older_files();
    test_refused();
    test_refused_containers();
    if (failures) {
        fprintf(stderr, "gcutpc: %d checks failed\n", failures);
        return 1;
    }
    printf("gcutpc: all checks passed\n");
    return 0;
}
