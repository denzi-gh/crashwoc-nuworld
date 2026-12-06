/* The PC animation clips (src/port/nuanimpc, docs/anp-spec.md): loading an ANP, binding it to a model, sampling
   joints, weights and the pose.

     nuworld_test_nuanimpc                          synthetic files, built by the spec's rules
     nuworld_test_nuanimpc --samples DIR NAME...    DIR/NAME.ANP against DIR/NAME.SAMPLES (crashWoCEditor's
                                                    anp_tool.py samples: the reference evaluator's values) */
#define _USE_MATH_DEFINES
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pcf_builder.h"
#include "port/nuanimpc/nuanimpc.h"

#define TOLERANCE 1e-5 /* relative to the value, absolute below 1: single precision's noise */
#define MAX_WEIGHTS 256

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

enum { C_ZERO, C_ONE, C_TWO, C_RISE, C_HALF, C_COUNT }; /* C_RISE: 0 at frame 1 to 10 at frame 11 */
enum { T_ROOT, T_HEAD, T_FACE, T_COUNT };

/* What a test changes in the file before it is loaded. */
typedef struct Spec {
    const char *signature;
    float duration, fps;
    const char *root_name, *head_name, *layer_name; /* NULL: the table has no names */
    uint32_t head_transform, layer_transform;
    bool no_fps_field, no_layers;
    int head_kind; /* the kind of the head's transform */
} Spec;

static const Spec plain = { "ANIP", 11, 25, "root", "head", "face", T_HEAD, T_FACE, false, false, NUANIMPC_JOINT };

static void put_types(PcfBuilder *b, const Spec *spec)
{
    if (spec->no_fps_field) {
        PCF_TYPE(b, "anim", { "name", PCF_STR, 1 }, { "duration", PCF_F32, 1 });
    } else {
        PCF_TYPE(b, "anim", { "name", PCF_STR, 1 }, { "duration", PCF_F32, 1 }, { "fps", PCF_F32, 1 });
    }
    PCF_TYPE(b, "curve", { "kind", PCF_U8, 1 }, { "constant", PCF_F32, 1 }, { "first", PCF_U32, 1 },
             { "count", PCF_U32, 1 });
    PCF_TYPE(b, "key_linear", { "t", PCF_F32, 1 }, { "v", PCF_F32, 1 });
    PCF_TYPE(b, "transform", { "kind", PCF_U8, 1 }, { "flags", PCF_U8, 1 }, { "length", PCF_F32, 1 },
             { "first", PCF_U32, 1 }, { "count", PCF_U32, 1 });
    PCF_TYPE(b, "channel", { "curve", PCF_REF, 1 });
    PCF_TYPE(b, "joint", { "name", PCF_STR, 1 }, { "transform", PCF_REF, 1 });
    PCF_TYPE(b, "shape_layer", { "name", PCF_STR, 1 }, { "transform", PCF_REF, 1 });
}

static void put_curves(PcfBuilder *b)
{
    static const float constants[C_COUNT] = { [C_ONE] = 1, [C_TWO] = 2, [C_HALF] = 0.5f };
    PcfTable *curves = pcf_table(b, "CURV", "curve", C_COUNT);
    for (int i = 0; i < C_COUNT; i++) {
        pcf_set(b, curves, (uint32_t)i, "constant", 0, constants[i]);
    }
    pcf_set(b, curves, C_RISE, "kind", 0, NUANIMPC_LINEAR);
    pcf_set(b, curves, C_RISE, "count", 0, 2);
    PcfTable *keys = pcf_table(b, "CURV", "key_linear", 2);
    pcf_set(b, keys, 0, "t", 0, 1);
    pcf_set(b, keys, 1, "t", 0, 11);
    pcf_set(b, keys, 1, "v", 0, 10);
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

/* A row's name, or none: a field left alone would read as the file's first string. */
static void put_name(PcfBuilder *b, PcfTable *table, uint32_t record, const char *name)
{
    if (name) {
        pcf_set_str(b, table, record, "name", name);
    } else {
        pcf_set(b, table, record, "name", 0, PCF_NONE);
    }
}

/* The clip of the tests below. root: tx rises 0..10, its x scaled by 2, no rotation flag (its rx curve is not
   read). head: 2 along y, takes away its parent's scale. face: two weights, the first rising and held after frame
   6 (its transform's length), the second a half. */
static uint8_t *build(const Spec *spec, size_t *size)
{
    PcfBuilder b = { .signature = spec->signature };
    put_types(&b, spec);
    PcfTable *anim = pcf_table(&b, "META", "anim", 1);
    pcf_set_str(&b, anim, 0, "name", "test");
    pcf_set(&b, anim, 0, "duration", 0, spec->duration);
    if (!spec->no_fps_field) {
        pcf_set(&b, anim, 0, "fps", 0, spec->fps);
    }
    put_curves(&b);
    PcfTable *transforms = pcf_table(&b, "XFRM", "transform", T_COUNT);
    PcfTable *channels = pcf_table(&b, "XFRM", "channel", 9 + 2 + 2);
    const uint32_t root[] = { C_RISE, C_ZERO, C_ZERO, C_TWO, C_ZERO, C_ZERO, C_TWO, C_ONE, C_ONE };
    const uint32_t head[] = { C_ZERO, C_TWO }, face[] = { C_RISE, C_HALF };
    put_transform(&b, transforms, channels, T_ROOT, NUANIMPC_JOINT, NUANIMPC_SCALES, 11, root, 9, 0);
    put_transform(&b, transforms, channels, T_HEAD, spec->head_kind, NUANIMPC_COMPENSATE_PARENT_SCALE, 11, head, 2,
                  9);
    put_transform(&b, transforms, channels, T_FACE, NUANIMPC_FACE, 0, 6, face, 2, 11);
    PcfTable *joints = pcf_table(&b, "JNTS", "joint", 3);
    put_name(&b, joints, 0, spec->root_name);
    put_name(&b, joints, 1, spec->head_name);
    put_name(&b, joints, 2, spec->root_name ? "tail" : NULL);
    pcf_set(&b, joints, 0, "transform", 0, T_ROOT);
    pcf_set(&b, joints, 1, "transform", 0, spec->head_transform);
    pcf_set(&b, joints, 2, "transform", 0, PCF_NONE); /* left at its bind pose */
    if (!spec->no_layers) {
        PcfTable *layers = pcf_table(&b, "SHPS", "shape_layer", 1);
        put_name(&b, layers, 0, spec->layer_name);
        pcf_set(&b, layers, 0, "transform", 0, spec->layer_transform);
    }
    uint8_t *data = pcf_finish(&b, size);
    pcf_free(&b);
    return data;
}

static NUANIMPCCLIP_s *load(const Spec *spec, NUCOREPCERROR_s *error)
{
    size_t size;
    uint8_t *data = build(spec, &size);
    NUANIMPCCLIP_s *clip = NuAnimPCClipLoad(data, size, error);
    memset(data, 0xAB, size); /* the clip keeps nothing of the bytes it was read from */
    free(data);
    return clip;
}

/* The clip. */

static void test_clip(void)
{
    NUCOREPCERROR_s error;
    NUANIMPCCLIP_s *clip = load(&plain, &error);
    CHECK(clip != NULL);
    if (!clip) {
        fprintf(stderr, "  %s\n", error.text);
        return;
    }
    CHECK(strcmp(NuAnimPCClipName(clip), "test") == 0);
    CHECK(NuAnimPCClipDuration(clip) == 11 && NuAnimPCClipFps(clip) == 25);
    CHECK(NuAnimPCClipTime(clip, -3) == 1 && NuAnimPCClipTime(clip, 4.5f) == 4.5f && NuAnimPCClipTime(clip, 99) == 11);
    CHECK(NuAnimPCClipJointCount(clip) == 3 && NuAnimPCClipLayerCount(clip) == 1);
    CHECK(strcmp(NuAnimPCClipJointName(clip, 1), "head") == 0 && NuAnimPCClipJointName(clip, 9) == NULL);
    CHECK(strcmp(NuAnimPCClipLayerName(clip, 0), "face") == 0);

    float v[NUANIMPC_JOINT_CHANNELS];
    CHECK(NuAnimPCClipJointValues(clip, 0, 6, v));
    CHECK(near(v[NUANIMPC_TX], 5) && near(v[NUANIMPC_SX], 2) && near(v[NUANIMPC_SY], 1));
    CHECK(v[NUANIMPC_RX] == 0); /* no rotation flag: the curve of 2 is not read */
    CHECK(NuAnimPCClipJointValues(clip, 0, 99, v) && near(v[NUANIMPC_TX], 10)); /* held at the last frame */
    CHECK(NuAnimPCClipJointValues(clip, 1, 6, v));
    CHECK(near(v[NUANIMPC_TY], 2) && v[NUANIMPC_TZ] == 0 && v[NUANIMPC_SX] == 1); /* channels it lacks rest */
    CHECK(!NuAnimPCClipJointValues(clip, 2, 6, v)); /* bind pose */
    CHECK(!NuAnimPCClipJointValues(clip, 3, 6, v));

    CHECK(NuAnimPCClipLayerWeightCount(clip, 0) == 2 && NuAnimPCClipLayerWeightCount(clip, 1) == 0);
    CHECK(near(NuAnimPCClipLayerWeight(clip, 0, 0, 3), 2) && near(NuAnimPCClipLayerWeight(clip, 0, 1, 3), 0.5f));
    CHECK(near(NuAnimPCClipLayerWeight(clip, 0, 0, 9), 5)); /* held after its transform's length */
    CHECK(NuAnimPCClipLayerWeight(clip, 0, 2, 3) == 0 && NuAnimPCClipLayerWeight(clip, 4, 0, 3) == 0);
    NuAnimPCClipFree(clip);
    NuAnimPCClipFree(NULL);
}

static void test_older_and_smaller_files(void)
{
    Spec spec = plain;
    spec.no_fps_field = true; /* a file written before the field existed takes the default */
    spec.no_layers = true;
    NUANIMPCCLIP_s *clip = load(&spec, NULL);
    CHECK(clip != NULL);
    if (clip) {
        CHECK(NuAnimPCClipFps(clip) == 30 && NuAnimPCClipLayerCount(clip) == 0);
        NuAnimPCClipFree(clip);
    }
}

static void refused(const char *what, const Spec *spec, const char *reason)
{
    NUCOREPCERROR_s error;
    NUANIMPCCLIP_s *clip = load(spec, &error);
    if (clip || !strstr(error.text, reason)) {
        fprintf(stderr, "refused %s: %s\n", what, clip ? "was loaded" : error.text);
        failures++;
    }
    NuAnimPCClipFree(clip);
}

static void test_refused(void)
{
    Spec spec = plain;
    spec.signature = "CUT2";
    refused("an NXG CUT", &spec, "not a ANP file");
    spec = plain;
    spec.duration = 0.5f;
    refused("a clip that ends before frame 1", &spec, "duration");
    spec = plain;
    spec.fps = 0;
    refused("no frames a second", &spec, "frames a second");
    spec = plain;
    spec.head_name = NULL;
    refused("some joints without a name", &spec, "all or none");
    spec = plain;
    spec.head_name = "root";
    refused("a name twice", &spec, "two joints named");
    spec = plain;
    spec.head_transform = T_FACE;
    refused("a joint on a face transform", &spec, "not a joint");
    spec = plain;
    spec.layer_transform = T_ROOT;
    refused("a layer on a joint transform", &spec, "not a face");
    spec = plain;
    spec.layer_transform = PCF_NONE;
    refused("a layer without a transform", &spec, "no transform");
    spec = plain;
    spec.head_kind = NUANIMPC_CAMERA; /* even when no joint cites it */
    spec.head_transform = PCF_NONE;
    refused("a cutscene's transform", &spec, "not a kind an ANP holds");
    spec = plain;
    spec.head_transform = 7;
    refused("a transform that is not there", &spec, "transform 7");
}

/* Binding and the pose. */

/* A model whose joints are in another order than the clip's, with one the clip does not have. */
static const char *const model_joints[] = { "root", "extra", "tail", "head" };
static const char *const model_layers[] = { "body", "face" };
static const uint32_t model_shapes[] = { 1, 3 };
static const NUANIMPCMODEL_s model = { model_joints, 4, model_layers, model_shapes, 2 };

static void model_bones(NUANIMPCBONE_s bones[4])
{
    memset(bones, 0, 4 * sizeof(*bones));
    for (int i = 0; i < 4; i++) {
        memcpy(bones[i].bind_local.m, IDENTITY, sizeof(IDENTITY));
        memcpy(bones[i].orientation.m, IDENTITY, sizeof(IDENTITY));
        bones[i].parent = i ? 0 : NUANIMPC_NO_JOINT;
    }
    bones[1].bind_local.m[14] = 3; /* "extra", which the clip does not move */
    bones[2].bind_local.m[14] = 4; /* "tail", which the clip leaves at its bind pose */
}

static void test_bind_by_name(void)
{
    NUCOREPCERROR_s error;
    NUANIMPCCLIP_s *clip = load(&plain, &error);
    NUANIMPCBIND_s *bind = clip ? NuAnimPCBindCreate(clip, &model, &error) : NULL;
    CHECK(bind != NULL);
    if (!bind) {
        fprintf(stderr, "  %s\n", error.text);
        NuAnimPCClipFree(clip);
        return;
    }
    NUANIMPCBONE_s bones[4];
    NUANIMPCMTX_s palette[4];
    float scale[4][3], weights[4] = { 9, 9, 9, 9 };
    model_bones(bones);
    CHECK(NuAnimPCBindPalette(bind, 6, bones, 4, palette, scale));
    CHECK(near(palette[0].m[12], 5) && near(palette[0].m[0], 2) && near(scale[0][0], 2));
    CHECK(near(palette[1].m[12], 5) && near(palette[1].m[14], 3)); /* bind pose under the moved root */
    CHECK(near(palette[2].m[14], 4));
    CHECK(near(palette[3].m[13], 2) && near(palette[3].m[12], 5)); /* the clip's "head" is the model's joint 3 */
    CHECK(near(palette[3].m[0], 1) && near(scale[3][0], 1));       /* and has taken its parent's scale away */
    CHECK(NuAnimPCBindPalette(bind, 99, bones, 4, palette, scale) && near(palette[0].m[12], 10));
    CHECK(!NuAnimPCBindPalette(bind, 6, bones, 3, palette, scale)); /* not the model it was bound to */
    bones[1].parent = 2;
    CHECK(!NuAnimPCBindPalette(bind, 6, bones, 4, palette, scale)); /* a parent after its child */

    CHECK(NuAnimPCBindWeights(bind, 1, 3, weights, 4) == 3);
    CHECK(near(weights[0], 2) && near(weights[1], 0.5f) && weights[2] == 0 && weights[3] == 9);
    CHECK(NuAnimPCBindWeights(bind, 0, 3, weights, 4) == 1 && weights[0] == 0); /* a layer the clip does not move */
    CHECK(NuAnimPCBindWeights(bind, 1, 3, weights, 1) == 1 && NuAnimPCBindWeights(bind, 2, 3, weights, 4) == 0);
    NuAnimPCBindFree(bind);
    NuAnimPCBindFree(NULL);
    NuAnimPCClipFree(clip);
}

static void test_bind_by_position(void)
{
    Spec spec = plain;
    spec.root_name = spec.head_name = spec.layer_name = NULL;
    static const uint32_t roomy_shapes[] = { 2, 3 }; /* the clip's layer 0 has two weights */
    NUANIMPCMODEL_s roomy = model;
    roomy.layer_shapes = roomy_shapes;
    NUCOREPCERROR_s error;
    NUANIMPCCLIP_s *clip = load(&spec, &error);
    NUANIMPCBIND_s *bind = clip ? NuAnimPCBindCreate(clip, &roomy, &error) : NULL;
    CHECK(bind != NULL);
    if (bind) {
        NUANIMPCBONE_s bones[4];
        NUANIMPCMTX_s palette[4];
        float scale[4][3], weights[2];
        model_bones(bones);
        CHECK(NuAnimPCBindPalette(bind, 6, bones, 4, palette, scale));
        CHECK(near(palette[1].m[13], 2) && near(palette[3].m[13], 0)); /* the clip's joint 1 is the model's 1 */
        CHECK(NuAnimPCBindWeights(bind, 0, 3, weights, 2) == 2 && near(weights[0], 2)); /* and its layer 0 */
    }
    NuAnimPCBindFree(bind);
    NuAnimPCClipFree(clip);
}

static void unbound(const char *what, const Spec *spec, const NUANIMPCMODEL_s *to, const char *reason)
{
    NUCOREPCERROR_s error = { "" };
    NUANIMPCCLIP_s *clip = load(spec, &error);
    NUANIMPCBIND_s *bind = clip ? NuAnimPCBindCreate(clip, to, &error) : NULL;
    if (!clip || bind || !strstr(error.text, reason)) {
        fprintf(stderr, "unbound %s: %s\n", what, bind ? "was bound" : error.text);
        failures++;
    }
    NuAnimPCBindFree(bind);
    NuAnimPCClipFree(clip);
}

static void test_unbound(void)
{
    static const char *const two[] = { "root", "head" };
    static const uint32_t one_shape[] = { 1, 1 };
    Spec by_position = plain;
    by_position.root_name = by_position.head_name = by_position.layer_name = NULL;
    NUANIMPCMODEL_s other = model;
    other.joint_names = two;
    other.joint_count = 2;
    unbound("a joint the model lacks", &plain, &other, "no joint named \"tail\"");
    unbound("more joints than the model", &by_position, &other, "the model has only 2");
    other = model;
    other.layer_count = 1;
    unbound("a layer the model lacks", &plain, &other, "no shape layer named \"face\"");
    other = model;
    other.layer_shapes = one_shape;
    unbound("more weights than shapes", &plain, &other, "2 weights for the model's 1 shapes");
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
    uint8_t *data = malloc(n > 0 ? (size_t)n + 1 : 1);
    *size = data ? fread(data, 1, (size_t)n, f) : 0;
    fclose(f);
    return data;
}

typedef struct Compare {
    long samples, wrong;
    double worst;
} Compare;

static void compare_values(Compare *c, const float *have, const double *want, int count, const char *line)
{
    double worst = 0;
    for (int i = 0; i < count; i++) {
        double error = fabs((double)have[i] - want[i]) / fmax(1.0, fabs(want[i]));
        worst = isfinite(error) ? fmax(worst, error) : INFINITY;
    }
    c->samples++;
    c->worst = fmax(c->worst, worst);
    if (worst > TOLERANCE && c->wrong++ < 5) {
        fprintf(stderr, "  off by %.3g: %.80s\n", worst, line);
    }
}

/* The numbers that follow on a line, at most max of them. */
static int read_numbers(const char *text, double *out, int max)
{
    int count = 0;
    char *end;
    for (; count < max; count++, text = end) {
        out[count] = strtod(text, &end);
        if (end == text) {
            break;
        }
    }
    return count;
}

static void compare_line(const NUANIMPCCLIP_s *clip, Compare *c, const char *line)
{
    unsigned index;
    float t;
    int used = 0;
    double want[MAX_WEIGHTS];
    float have[MAX_WEIGHTS];
    if (sscanf(line, "joint %u %f %n", &index, &t, &used) == 2 && used) {
        int count = read_numbers(line + used, want, NUANIMPC_JOINT_CHANNELS);
        if (count != NUANIMPC_JOINT_CHANNELS || !NuAnimPCClipJointValues(clip, index, t, have)) {
            c->samples++;
            c->wrong++;
            return;
        }
        float q[4];
        if (NuAnimPCClipJointQuat(clip, index, t, q)) {
            /* Turned by a quaternion: its angles are only a reading of it, ill-conditioned near a quarter turn
               about y; the rotation is compared as the quaternion (the jointq line). */
            for (int i = NUANIMPC_RX; i <= NUANIMPC_RZ; i++) have[i] = (float)want[i];
        }
        compare_values(c, have, want, count, line);
    } else if (sscanf(line, "jointq %u %f %n", &index, &t, &used) == 2 && used) {
        int count = read_numbers(line + used, want, 4);
        if (count != 4 || !NuAnimPCClipJointQuat(clip, index, t, have)) {
            c->samples++;
            c->wrong++;
            return;
        }
        double dot = 0;
        for (int i = 0; i < 4; i++) dot += have[i] * want[i];
        if (dot < 0) { /* q and -q: the same rotation */
            for (int i = 0; i < 4; i++) have[i] = -have[i];
        }
        compare_values(c, have, want, count, line);
    } else if (sscanf(line, "layer %u %f %n", &index, &t, &used) == 2 && used) {
        int count = read_numbers(line + used, want, MAX_WEIGHTS);
        if (count == 0 || (uint32_t)count != NuAnimPCClipLayerWeightCount(clip, index)) {
            c->samples++;
            c->wrong++;
            return;
        }
        for (int i = 0; i < count; i++) {
            have[i] = NuAnimPCClipLayerWeight(clip, index, (uint32_t)i, t);
        }
        compare_values(c, have, want, count, line);
    } else if (strncmp(line, "anp-samples 1", 13) != 0) {
        c->samples++;
        c->wrong++;
    }
}

static int compare_samples(const char *dir, const char *name)
{
    char path[1024];
    size_t size, text_size;
    snprintf(path, sizeof(path), "%s/%s.ANP", dir, name);
    uint8_t *data = read_file(path, &size);
    snprintf(path, sizeof(path), "%s/%s.SAMPLES", dir, name);
    char *text = (char *)read_file(path, &text_size);
    NUCOREPCERROR_s error = { "" };
    NUANIMPCCLIP_s *clip = data ? NuAnimPCClipLoad(data, size, &error) : NULL;
    if (!clip || !text) {
        fprintf(stderr, "%s: %s\n", name, clip ? "no samples" : error.text[0] ? error.text : "no .ANP");
        free(data);
        free(text);
        NuAnimPCClipFree(clip);
        return 1;
    }
    text[text_size] = '\0';
    Compare c = { 0 };
    for (char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        compare_line(clip, &c, line);
    }
    printf("%-12s %8ld samples, worst %.1e, %ld wrong\n", name, c.samples, c.worst, c.wrong);
    NuAnimPCClipFree(clip);
    free(data);
    free(text);
    return c.wrong != 0 || c.samples == 0;
}

/* Vector curves (format 1.3): a joint's rotation as a quaternion, its position as three values with tangents. */

typedef struct VectorSpec {
    int rotation_size;     /* 4; 3 to be refused */
    int bad;               /* 0, or what is wrong: 1 a kind unknown, 2 keys out of order, 3 a rotation of length 0 */
} VectorSpec;

/* Joints: 0 turns about z from nothing to a quarter turn over frames 1..11 (linear: spherical) and moves along a
   cubic; 1 the same quarter turn about y as a constant quaternion; 2 the same as rx ry rz channels. */
static uint8_t *build_vectors(const VectorSpec *spec, size_t *size)
{
    PcfBuilder b = { .signature = "ANIP" };
    PCF_TYPE(&b, "anim", { "name", PCF_STR, 1 }, { "duration", PCF_F32, 1 }, { "fps", PCF_F32, 1 });
    PCF_TYPE(&b, "curve", { "kind", PCF_U8, 1 }, { "constant", PCF_F32, 1 }, { "first", PCF_U32, 1 },
             { "count", PCF_U32, 1 });
    PCF_TYPE(&b, "vector_curve", { "kind", PCF_U8, 1 }, { "size", PCF_U8, 1 }, { "constant", PCF_F32, 4 },
             { "first", PCF_U32, 1 }, { "count", PCF_U32, 1 });
    PCF_TYPE(&b, "key_vector", { "t", PCF_F32, 1 }, { "v", PCF_F32, 4 }, { "in", PCF_F32, 4 }, { "out", PCF_F32, 4 });
    PCF_TYPE(&b, "transform", { "kind", PCF_U8, 1 }, { "flags", PCF_U8, 1 }, { "length", PCF_F32, 1 },
             { "first", PCF_U32, 1 }, { "count", PCF_U32, 1 }, { "translation", PCF_REF, 1 },
             { "rotation", PCF_REF, 1 }, { "scale", PCF_REF, 1 });
    PCF_TYPE(&b, "channel", { "curve", PCF_REF, 1 });
    PCF_TYPE(&b, "joint", { "name", PCF_STR, 1 }, { "transform", PCF_REF, 1 });
    PcfTable *anim = pcf_table(&b, "META", "anim", 1);
    pcf_set_str(&b, anim, 0, "name", "vectors");
    pcf_set(&b, anim, 0, "duration", 0, 11);
    pcf_set(&b, anim, 0, "fps", 0, 30);
    PcfTable *curves = pcf_table(&b, "CURV", "curve", 2); /* 0: zero, 1: a quarter turn */
    pcf_set(&b, curves, 1, "constant", 0, M_PI / 2);
    PcfTable *vectors = pcf_table(&b, "CURV", "vector_curve", 3);
    float s = sqrtf(0.5f);
    /* 0: the turn about z, two keys */
    pcf_set(&b, vectors, 0, "kind", 0, spec->bad == 1 ? 9 : NUANIMPC_VECTOR_LINEAR);
    pcf_set(&b, vectors, 0, "size", 0, spec->rotation_size);
    pcf_set(&b, vectors, 0, "first", 0, 0);
    pcf_set(&b, vectors, 0, "count", 0, 2);
    /* 1: the cubic position, two keys */
    pcf_set(&b, vectors, 1, "kind", 0, NUANIMPC_VECTOR_CUBIC);
    pcf_set(&b, vectors, 1, "size", 0, 3);
    pcf_set(&b, vectors, 1, "first", 0, 2);
    pcf_set(&b, vectors, 1, "count", 0, 2);
    /* 2: the quarter turn about y, a constant */
    pcf_set(&b, vectors, 2, "size", 0, 4);
    pcf_set(&b, vectors, 2, "constant", 1, s);
    pcf_set(&b, vectors, 2, "constant", 3, spec->bad == 3 ? 0 : s);
    if (spec->bad == 3) {
        pcf_set(&b, vectors, 2, "constant", 1, 0);
    }
    PcfTable *keys = pcf_table(&b, "CURV", "key_vector", 4);
    pcf_set(&b, keys, 0, "t", 0, spec->bad == 2 ? 12 : 1);
    pcf_set(&b, keys, 0, "v", 3, 1);                       /* no turn */
    pcf_set(&b, keys, 1, "t", 0, 11);
    pcf_set(&b, keys, 1, "v", 2, s);
    pcf_set(&b, keys, 1, "v", 3, s);                       /* a quarter turn about z */
    pcf_set(&b, keys, 2, "t", 0, 1);
    pcf_set(&b, keys, 2, "out", 0, 1);                     /* x leaves at 1 a frame */
    pcf_set(&b, keys, 3, "t", 0, 11);
    pcf_set(&b, keys, 3, "v", 0, 4);
    pcf_set(&b, keys, 3, "in", 0, 0);                      /* and arrives at 4 standing still */
    PcfTable *transforms = pcf_table(&b, "XFRM", "transform", 3);
    PcfTable *channels = pcf_table(&b, "XFRM", "channel", 6);
    for (uint32_t t = 0; t < 3; t++) {
        pcf_set(&b, transforms, t, "kind", 0, NUANIMPC_JOINT);
        pcf_set(&b, transforms, t, "length", 0, 11);
        pcf_set(&b, transforms, t, "translation", 0, t == 0 ? 1 : PCF_NONE);
        pcf_set(&b, transforms, t, "rotation", 0, t == 0 ? 0 : t == 1 ? 2 : PCF_NONE);
        pcf_set(&b, transforms, t, "scale", 0, PCF_NONE);
    }
    pcf_set(&b, transforms, 2, "flags", 0, NUANIMPC_ROTATES);
    pcf_set(&b, transforms, 2, "first", 0, 0);
    pcf_set(&b, transforms, 2, "count", 0, 6);
    const uint32_t euler[6] = { 0, 0, 0, 0, 1, 0 }; /* ry a quarter turn */
    for (uint32_t c = 0; c < 6; c++) pcf_set(&b, channels, c, "curve", 0, euler[c]);
    PcfTable *joints = pcf_table(&b, "JNTS", "joint", 3);
    const char *names[3] = { "spin", "quat", "euler" };
    for (uint32_t j = 0; j < 3; j++) {
        pcf_set_str(&b, joints, j, "name", names[j]);
        pcf_set(&b, joints, j, "transform", 0, j);
    }
    uint8_t *data = pcf_finish(&b, size);
    pcf_free(&b);
    return data;
}

static NUANIMPCCLIP_s *load_vectors(const VectorSpec *spec, NUCOREPCERROR_s *error)
{
    size_t size;
    uint8_t *data = build_vectors(spec, &size);
    NUANIMPCCLIP_s *clip = NuAnimPCClipLoad(data, size, error);
    free(data);
    return clip;
}

static bool same_matrix(const NUANIMPCMTX_s *a, const NUANIMPCMTX_s *b)
{
    for (int i = 0; i < 16; i++) {
        if (fabsf(a->m[i] - b->m[i]) > 1e-5f) {
            return false;
        }
    }
    return true;
}

static void test_vector_curves(void)
{
    NUCOREPCERROR_s error;
    NUANIMPCCLIP_s *clip = load_vectors(&(VectorSpec){ 4, 0 }, &error);
    CHECK(clip != NULL);
    if (!clip) {
        fprintf(stderr, "%s\n", error.text);
        return;
    }
    const NUANIMPCTRANSFORM_s *spin = NuAnimPCClipJointTrack(clip, 0), *quat = NuAnimPCClipJointTrack(clip, 1),
                              *euler = NuAnimPCClipJointTrack(clip, 2);
    CHECK(spin->rotation && spin->translation && quat->rotation && !euler->rotation);
    /* A quarter turn about y: as a quaternion, the same matrix as the channels make. */
    NUANIMPCMTX_s a, b;
    NuAnimPCTransformMatrix(quat, 5, &a);
    NuAnimPCTransformMatrix(euler, 5, &b);
    CHECK(same_matrix(&a, &b));
    /* About z, spherical: halfway is an eighth of a turn; the x axis is then (cos, sin, 0). */
    NuAnimPCTransformMatrix(spin, 6, &a);
    CHECK(near(a.m[0], cosf((float)M_PI / 4)) && near(a.m[1], sinf((float)M_PI / 4)) && near(a.m[2], 0));
    CHECK(near(a.m[10], 1));
    /* The cubic: 0 to 4 over ten frames, leaving at 1 a frame and arriving still: at u the hermite's value. */
    for (int k = 0; k <= 10; k++) {
        float u = k / 10.0f;
        float want = (u * u * u - 2 * u * u + u) * 10 * 1 + (-2 * u * u * u + 3 * u * u) * 4;
        NuAnimPCTransformMatrix(spin, 1 + 10 * u, &a);
        CHECK(near(a.m[12], want) && near(a.m[13], 0) && near(a.m[14], 0));
    }
    NuAnimPCTransformMatrix(spin, 50, &a); /* past its length: held at the last key */
    CHECK(near(a.m[12], 4) && near(a.m[1], 1));
    /* A joint sampled: the quaternion carried; blended with the channels' joint, both ways the same rotation. */
    NUANIMPCJOINT_s jq, je, mixed;
    NuAnimPCJointSample(quat, 3, &jq);
    NuAnimPCJointSample(euler, 3, &je);
    CHECK(jq.turned && !je.turned && (jq.flags & NUANIMPC_ROTATES));
    NuAnimPCJointBlend(&je, &jq, 0.5f, &mixed);
    float q[4];
    NuAnimPCEulerQuat(&je.v[NUANIMPC_RX], q);
    CHECK(mixed.turned && near(fabsf(q[0] * mixed.q[0] + q[1] * mixed.q[1] + q[2] * mixed.q[2] + q[3] * mixed.q[3]), 1));
    /* Angles to a quaternion and back. */
    const float angles[3] = { 0.3f, -0.7f, 1.9f };
    float back[3];
    NuAnimPCEulerQuat(angles, q);
    NuAnimPCQuatEuler(q, back);
    CHECK(near(back[0], angles[0]) && near(back[1], angles[1]) && near(back[2], angles[2]));
    NuAnimPCClipFree(clip);

    const VectorSpec refused[] = { { 3, 0 }, { 4, 1 }, { 4, 2 }, { 4, 3 } };
    for (size_t i = 0; i < sizeof(refused) / sizeof(*refused); i++) {
        clip = load_vectors(&refused[i], &error);
        CHECK(clip == NULL && error.text[0]);
        if (clip) NuAnimPCClipFree(clip);
    }
    printf("nuanimpc vectors: quaternions spherical and as the channels, cubic positions, the refused\n");
}

/* A joint with a pivot: a translation vector curve is its final position, the turn about the pivot included. */

static const NUANIMPCTRANSFORM_s *pivot_track(const void *owner, uint32_t joint)
{
    (void)joint;
    return owner;
}

static void test_pivot_placed(void)
{
    static const NUANIMPCCURVE_s zero = { NUANIMPC_CONSTANT, 0, NULL, 0 },
                                 quarter = { NUANIMPC_CONSTANT, (float)M_PI / 2, NULL, 0 };
    static const NUANIMPCCURVE_s *const euler[6] = { &zero, &zero, &zero, &zero, &zero, &quarter };
    const float s = sqrtf(0.5f);
    const NUANIMPCVCURVE_s turn = { NUANIMPC_VECTOR_CONSTANT, 4, { 0, 0, s, s }, NULL, 0 };
    /* Pivot (0 1 0) turned a quarter about z goes to (-1 0 0): the joint's position is (-1 0 0) - (0 1 0). */
    const NUANIMPCVCURVE_s placed = { NUANIMPC_VECTOR_CONSTANT, 3, { -1, -1, 0, 0 }, NULL, 0 };
    const NUANIMPCTRANSFORM_s channels = { NUANIMPC_JOINT, NUANIMPC_ROTATES, 10, euler, 6, NULL, NULL, NULL };
    const NUANIMPCTRANSFORM_s vectors = { NUANIMPC_JOINT, 0, 10, NULL, 0, &placed, &turn, NULL };
    NUANIMPCBONE_s bone = { .parent = NUANIMPC_NO_JOINT, .has_pivot = true, .pivot = { 0, 1, 0 } };
    for (int i = 0; i < 4; i++) bone.orientation.m[5 * i] = bone.bind_local.m[5 * i] = 1;
    NUANIMPCMTX_s a, b;
    float scales[1][3];
    CHECK(NuAnimPCPosePalette(pivot_track, &channels, 5, &bone, 1, &a, scales));
    CHECK(NuAnimPCPosePalette(pivot_track, &vectors, 5, &bone, 1, &b, scales));
    CHECK(same_matrix(&a, &b) && near(b.m[12], -1) && near(b.m[13], -1));
    /* Blended half and half, each with its own way of keeping the position: the same place. */
    NUANIMPCJOINT_s ja, jb, mixed;
    NuAnimPCJointSample(&channels, 5, &ja);
    NuAnimPCJointSample(&vectors, 5, &jb);
    CHECK(ja.placed == 0 && jb.placed == 1);
    NuAnimPCJointBlend(&ja, &jb, 0.5f, &mixed);
    CHECK(near(mixed.placed, 0.5f));
    CHECK(near(mixed.v[NUANIMPC_TX], -0.5f) && near(mixed.v[NUANIMPC_TY], -0.5f));
    printf("nuanimpc pivot: a vector position is the final one, blends with channels\n");
}

int main(int argc, char **argv)
{
    (void)pcf_spec_types; /* the builder's NXG CUT helpers, not needed for an ANP */
    (void)pcf_set_matrix;
    if (argc >= 3 && strcmp(argv[1], "--samples") == 0) {
        int wrong = 0;
        for (int i = 3; i < argc; i++) {
            wrong += compare_samples(argv[2], argv[i]);
        }
        printf("%d of %d match the reference evaluator\n", argc - 3 - wrong, argc - 3);
        return wrong != 0;
    }
    test_clip();
    test_older_and_smaller_files();
    test_refused();
    test_bind_by_name();
    test_bind_by_position();
    test_unbound();
    test_vector_curves();
    test_pivot_placed();
    if (failures) {
        fprintf(stderr, "nuanimpc: %d checks failed\n", failures);
        return 1;
    }
    printf("nuanimpc: all checks passed\n");
    return 0;
}
