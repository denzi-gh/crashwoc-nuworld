/* NuAnimPC: the PC animation data, shared by the cutscenes (CSP) and the animation clips (ANP).

   Curves (docs/csp-spec.md, CURV) and the transforms made of them (XFRM): loaded from an opened file into a set,
   and sampled at any fractional frame. Everything is in the game's space: no mirroring, angles plain floats.

   It stands apart from the PS2 animation code (nu3d/nuanim, src/port/nuanim.c): nothing here includes or calls the
   legacy code. Pure C on top of NuCorePC. */
#ifndef NUANIMPC_H
#define NUANIMPC_H

#include "port/nucorepc/nucorepc.h"

#define NUANIMPC_FIRST_FRAME 1.0f /* time is in frames and starts at 1 */

/* A 4x4 matrix by rows, as the game keeps one: rows 0-2 the local axes in the world, row 3 the position. */
typedef struct NUANIMPCMTX_s {
    float m[16];
} NUANIMPCMTX_s;

typedef enum NuAnimPCCurveKind {
    NUANIMPC_CONSTANT,
    NUANIMPC_STEP,
    NUANIMPC_LINEAR,
    NUANIMPC_HERMITE,
    NUANIMPC_BEZIER,
    NUANIMPC_CURVE_KINDS,
} NuAnimPCCurveKind;

typedef struct NUANIMPCKEY_s {
    float t, v;
    float slope;                          /* hermite */
    float in_dt, in_dv, out_dt, out_dv;   /* bezier handles, relative to the key */
} NUANIMPCKEY_s;

typedef struct NUANIMPCCURVE_s {
    NuAnimPCCurveKind kind;
    float constant;
    const NUANIMPCKEY_s *keys;
    uint32_t key_count;
} NUANIMPCCURVE_s;

typedef enum NuAnimPCTransformKind {
    NUANIMPC_CAMERA,
    NUANIMPC_RIGID,
    NUANIMPC_CHARACTER,
    NUANIMPC_LOCATOR,
    NUANIMPC_JOINT,
    NUANIMPC_FACE,
    NUANIMPC_TRANSFORM_KINDS,
} NuAnimPCTransformKind;

/* NUANIMPCTRANSFORM_s.flags */
#define NUANIMPC_ROTATES 0x1
#define NUANIMPC_SCALES 0x8
#define NUANIMPC_COMPENSATE_PARENT_SCALE 0x10 /* a joint: takes away the scale its parent hands down */
#define NUANIMPC_JOINT_ORIENT 0x20
#define NUANIMPC_RESET_ROOT_SCALE 0x40        /* a root joint: hands down a scale of 1 */

/* The channels of the camera, rigid, character, locator and joint kinds, in their order (docs/csp-spec.md). */
typedef enum NuAnimPCChannel {
    NUANIMPC_TX, NUANIMPC_TY, NUANIMPC_TZ,
    NUANIMPC_RX, NUANIMPC_RY, NUANIMPC_RZ,
    NUANIMPC_SX, NUANIMPC_SY, NUANIMPC_SZ,
} NuAnimPCChannel;

typedef struct NUANIMPCTRANSFORM_s {
    NuAnimPCTransformKind kind;
    uint8_t flags;
    float length;
    const NUANIMPCCURVE_s *const *channels;
    uint32_t channel_count;
} NUANIMPCTRANSFORM_s;

/* The curves and transforms of one file, in its arena. */
typedef struct NUANIMPCSET_s {
    const NUANIMPCCURVE_s *curves;
    uint32_t curve_count;
    const NUANIMPCTRANSFORM_s *transforms;
    uint32_t transform_count;
} NUANIMPCSET_s;

/* The file's CURV section, then its XFRM section (which cites the curves). A file without them gives none. */
bool NuAnimPCCurvesLoad(NUCOREPCFILE_s *file, NUANIMPCSET_s *set);
bool NuAnimPCTransformsLoad(NUCOREPCFILE_s *file, NUANIMPCSET_s *set);

/* References from other sections: NUCOREPC_NONE gives NULL when optional, an index past the table is an error. */
bool NuAnimPCCurveRef(NUCOREPCFILE_s *file, const NUANIMPCSET_s *set, uint32_t ref, bool optional, const char *what,
                      const NUANIMPCCURVE_s **out);
bool NuAnimPCTransformRef(NUCOREPCFILE_s *file, const NUANIMPCSET_s *set, uint32_t ref, NuAnimPCTransformKind kind,
                          const char *what, const NUANIMPCTRANSFORM_s **out);

/* Evaluation. */
float NuAnimPCCurveEval(const NUANIMPCCURVE_s *curve, float time);
float NuAnimPCChannelValue(const NUANIMPCTRANSFORM_s *t, uint32_t channel, float time, float fallback);
void NuAnimPCTransformMatrix(const NUANIMPCTRANSFORM_s *transform, float time, NUANIMPCMTX_s *out);
NUANIMPCMTX_s NuAnimPCCompose(const NUANIMPCMTX_s *local, const NUANIMPCMTX_s *parent);

/* pose.c: a skeleton's pose. */

#define NUANIMPC_NO_JOINT UINT32_MAX

/* A joint of the model, in game space; parents precede children. Only the orientation's 3x3 is used. */
typedef struct NUANIMPCBONE_s {
    uint32_t parent; /* NUANIMPC_NO_JOINT for a root */
    NUANIMPCMTX_s bind_local, orientation;
    bool has_pivot;
    float pivot[3];
} NUANIMPCBONE_s;

#define NUANIMPC_JOINT_CHANNELS 9 /* tx ty tz rx ry rz sx sy sz */

/* A joint's channels at one time, and the flags that say which of them count. */
typedef struct NUANIMPCJOINT_s {
    float v[NUANIMPC_JOINT_CHANNELS];
    uint8_t flags;
} NUANIMPCJOINT_s;

/* A track's channels at time (held at its length): the ones it lacks at rest, rotation 0 and scale 1. */
void NuAnimPCJointSample(const NUANIMPCTRANSFORM_s *track, float time, NUANIMPCJOINT_s *out);
/* Between two joints: blend 0 is a, 1 is b. Angles go the nearer way round; the flags are those of either. */
void NuAnimPCJointBlend(const NUANIMPCJOINT_s *a, const NUANIMPCJOINT_s *b, float blend, NUANIMPCJOINT_s *out);

/* A joint of the model as it is now; false for a joint left at its bind pose. */
typedef bool (*NuAnimPCJointOf)(const void *owner, uint32_t joint, NUANIMPCJOINT_s *out);

/* The model-space matrix of every joint. Caller-owned arrays of count entries; scale_scratch holds the scale each
   joint hands down during this evaluation. False when a parent does not precede its child. */
bool NuAnimPCPoseJoints(NuAnimPCJointOf joint_of, const void *owner, const NUANIMPCBONE_s *bones, uint32_t count,
                        NUANIMPCMTX_s *palette, float (*scale_scratch)[3]);

/* The track that moves a joint of the model, NULL for a joint left at its bind pose. */
typedef const NUANIMPCTRANSFORM_s *(*NuAnimPCTrackOf)(const void *owner, uint32_t joint);

/* NuAnimPCPoseJoints with every joint sampled from its track at time. */
bool NuAnimPCPosePalette(NuAnimPCTrackOf track_of, const void *owner, float time, const NUANIMPCBONE_s *bones,
                         uint32_t count, NUANIMPCMTX_s *palette, float (*scale_scratch)[3]);

/* clip.c: an animation clip, a loaded .ANP (docs/anp-spec.md). Read only: any number of characters can play it,
   each keeping its own time. */

typedef struct NUANIMPCCLIP_s NUANIMPCCLIP_s;

/* The ANP in data (size bytes, which the clip does not keep), or NULL with the reason in error. */
NUANIMPCCLIP_s *NuAnimPCClipLoad(const void *data, size_t size, NUCOREPCERROR_s *error);
void NuAnimPCClipFree(NUANIMPCCLIP_s *clip);

const char *NuAnimPCClipName(const NUANIMPCCLIP_s *clip); /* NULL when the file has none */
float NuAnimPCClipDuration(const NUANIMPCCLIP_s *clip);   /* its last frame; the first is 1 */
float NuAnimPCClipFps(const NUANIMPCCLIP_s *clip);        /* frames a second at speed 1 */
float NuAnimPCClipTime(const NUANIMPCCLIP_s *clip, float time); /* time held between frame 1 and the last */

uint32_t NuAnimPCClipJointCount(const NUANIMPCCLIP_s *clip);
const char *NuAnimPCClipJointName(const NUANIMPCCLIP_s *clip, uint32_t joint); /* NULL: bound by position */
const NUANIMPCTRANSFORM_s *NuAnimPCClipJointTrack(const NUANIMPCCLIP_s *clip, uint32_t joint); /* NULL: bind pose */
/* The joint's nine channels at time, the parts its flags leave out at rest (rotation 0, scale 1). False for a
   joint the clip leaves at its bind pose. */
bool NuAnimPCClipJointValues(const NUANIMPCCLIP_s *clip, uint32_t joint, float time,
                             float out[NUANIMPC_JOINT_CHANNELS]);

uint32_t NuAnimPCClipLayerCount(const NUANIMPCCLIP_s *clip);
const char *NuAnimPCClipLayerName(const NUANIMPCCLIP_s *clip, uint32_t layer); /* NULL: bound by position */
uint32_t NuAnimPCClipLayerWeightCount(const NUANIMPCCLIP_s *clip, uint32_t layer);
float NuAnimPCClipLayerWeight(const NUANIMPCCLIP_s *clip, uint32_t layer, uint32_t weight, float time);

/* bind.c: a clip bound to a model (docs/anp-spec.md, paragraph 5), once, when the two meet. */

typedef struct NUANIMPCBIND_s NUANIMPCBIND_s;

/* What a model gives to bind a clip: its joints' names, its shape layers' names and how many shapes each has. */
typedef struct NUANIMPCMODEL_s {
    const char *const *joint_names;
    uint32_t joint_count;
    const char *const *layer_names;
    const uint32_t *layer_shapes;
    uint32_t layer_count;
} NUANIMPCMODEL_s;

/* NULL with the reason in error: a named joint or layer the model does not have, more of them than the model has,
   a layer with more weights than the model's layer has shapes. The clip must outlive the binding. */
NUANIMPCBIND_s *NuAnimPCBindCreate(const NUANIMPCCLIP_s *clip, const NUANIMPCMODEL_s *model, NUCOREPCERROR_s *error);
void NuAnimPCBindFree(NUANIMPCBIND_s *bind);

/* The track a joint of the model is bound to, NULL for its bind pose. */
const NUANIMPCTRANSFORM_s *NuAnimPCBindTrack(const NUANIMPCBIND_s *bind, uint32_t joint);
const NUANIMPCCLIP_s *NuAnimPCBindClip(const NUANIMPCBIND_s *bind);
/* The model's joint palette at time (see NuAnimPCPosePalette); count is the model's joint count. */
bool NuAnimPCBindPalette(const NUANIMPCBIND_s *bind, float time, const NUANIMPCBONE_s *bones, uint32_t count,
                         NUANIMPCMTX_s *palette, float (*scale_scratch)[3]);
/* The weights of a model's layer at time, one a shape: 0 for the shapes the clip does not move. Returns how many
   were written (the layer's shapes, at most capacity). */
uint32_t NuAnimPCBindWeights(const NUANIMPCBIND_s *bind, uint32_t layer, float time, float *out, uint32_t capacity);

/* Angles. Rotations use sinf and cosf, unless the host gives a sine table of 65536 steps a turn: then every
   angle is taken to a whole step (towards zero) and looked up there, with the cosine a quarter turn on. The PS2
   engine built its rotations so, with its own table: given that table, a clip made from one of its animations
   shows the engine's own matrices. NULL (the default) puts sinf and cosf back. The table is borrowed. */
void NuAnimPCAngleTable(const float *table);
void NuAnimPCSinCos(float angle, float *sine, float *cosine);

#endif /* NUANIMPC_H */
