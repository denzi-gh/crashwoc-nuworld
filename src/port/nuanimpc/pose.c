/* A skeleton's pose (docs/anp-spec.md, paragraph 6): each joint's channels, sampled from a track or blended from
   two, made its local matrix with the model's bone, and composed parent before child. The cutscenes' characters
   and the animation clips both pose through here. */
#include <math.h>
#include <string.h>

#include "port/nuanimpc/nuanimpc.h"

#define PI 3.14159265358979323846f

static bool is_rotation(uint32_t channel)
{
    return channel >= NUANIMPC_RX && channel <= NUANIMPC_RZ;
}

static bool is_scale(uint32_t channel)
{
    return channel >= NUANIMPC_SX && channel <= NUANIMPC_SZ;
}

void NuAnimPCJointSample(const NUANIMPCTRANSFORM_s *track, float time, NUANIMPCJOINT_s *out)
{
    out->flags = track->flags;
    for (uint32_t c = 0; c < NUANIMPC_JOINT_CHANNELS; c++) {
        out->v[c] = NuAnimPCChannelValue(track, c, time, is_scale(c) ? 1.0f : 0.0f);
    }
    time = fminf(time, track->length);
    float vector[NUANIMPC_VECTOR_MAX];
    if (track->translation) {
        NuAnimPCVectorEval(track->translation, time, vector);
        memcpy(&out->v[NUANIMPC_TX], vector, 3 * sizeof(float));
    }
    if (track->scale) {
        NuAnimPCVectorEval(track->scale, time, vector);
        memcpy(&out->v[NUANIMPC_SX], vector, 3 * sizeof(float));
        out->flags |= NUANIMPC_SCALES;
    }
    out->turned = track->rotation != NULL;
    if (out->turned) {
        NuAnimPCVectorEval(track->rotation, time, out->q);
        out->flags |= NUANIMPC_ROTATES;
    }
    out->placed = track->translation ? 1.0f : 0.0f;
}

/* A joint's rotation as a quaternion, whichever way it holds it. */
static void joint_quat(const NUANIMPCJOINT_s *joint, float q[4])
{
    if (joint->turned) {
        memcpy(q, joint->q, 4 * sizeof(float));
    } else if (joint->flags & NUANIMPC_ROTATES) {
        NuAnimPCEulerQuat(&joint->v[NUANIMPC_RX], q);
    } else {
        q[0] = q[1] = q[2] = 0;
        q[3] = 1;
    }
}

/* Two angles a turn apart are the same angle: the nearer of the two ways round is taken. */
static float blend_angle(float a, float b, float blend)
{
    if (a - b > PI) {
        a -= 2 * PI;
    } else if (b - a > PI) {
        b -= 2 * PI;
    }
    return a + (b - a) * blend;
}

void NuAnimPCJointBlend(const NUANIMPCJOINT_s *a, const NUANIMPCJOINT_s *b, float blend, NUANIMPCJOINT_s *out)
{
    out->flags = a->flags | b->flags;
    for (uint32_t c = 0; c < NUANIMPC_JOINT_CHANNELS; c++) {
        out->v[c] = is_rotation(c) ? blend_angle(a->v[c], b->v[c], blend) : a->v[c] + (b->v[c] - a->v[c]) * blend;
    }
    out->placed = a->placed + (b->placed - a->placed) * blend;
    out->turned = a->turned || b->turned; /* one a quaternion: the two blended as quaternions */
    if (out->turned) {
        float qa[4], qb[4];
        joint_quat(a, qa);
        joint_quat(b, qb);
        NuAnimPCQuatSlerp(qa, qb, blend, out->q);
    }
}

/* The rows of the rotation for rx ry rz (radians), as docs/formats/cut-nxg.md writes them. */
static void rotation(const float *r, float m[3][3])
{
    float sx = sinf(r[0]), cx = cosf(r[0]), sy = sinf(r[1]), cy = cosf(r[1]), sz = sinf(r[2]), cz = cosf(r[2]);
    m[0][0] = cy * cz;                m[0][1] = cy * sz;                m[0][2] = -sy;
    m[1][0] = sx * sy * cz - cx * sz; m[1][1] = sx * sy * sz + cx * cz; m[1][2] = sx * cy;
    m[2][0] = cx * sy * cz + sx * sz; m[2][1] = cx * sy * sz - sx * cz; m[2][2] = cx * cy;
}

/* The joint's matrix before the bone's part: its rotation, each row by its own scale, its position. */
static void joint_matrix(const NUANIMPCJOINT_s *joint, NUANIMPCMTX_s *out)
{
    float r[3][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    if (joint->turned) {
        NuAnimPCQuatRows(joint->q, r);
    } else if (joint->flags & NUANIMPC_ROTATES) {
        rotation(&joint->v[NUANIMPC_RX], r);
    }
    for (int i = 0; i < 3; i++) {
        float scale = joint->flags & NUANIMPC_SCALES ? joint->v[NUANIMPC_SX + i] : 1.0f;
        for (int j = 0; j < 3; j++) {
            out->m[4 * i + j] = r[i][j] * scale;
        }
        out->m[4 * i + 3] = 0;
        out->m[12 + i] = joint->v[NUANIMPC_TX + i];
    }
    out->m[15] = 1;
}

static void orient_axes(NUANIMPCMTX_s *local, const NUANIMPCMTX_s *orientation)
{
    for (int i = 0; i < 3; i++) {
        float *r = &local->m[4 * i];
        const float x = r[0], y = r[1], z = r[2];
        for (int col = 0; col < 3; col++) {
            r[col] = x * orientation->m[col] + y * orientation->m[4 + col] + z * orientation->m[8 + col];
        }
    }
}

/* The scale a joint hands down to its children: the one it inherited, times its own, less the parent's when the
   joint takes it away. The local matrix loses the parent's scale too. */
static void apply_scale(const NUANIMPCJOINT_s *joint, const NUANIMPCBONE_s *bone, const float inherited[3],
                        NUANIMPCMTX_s *local, float scale[3])
{
    for (int axis = 0; axis < 3; axis++) {
        if (joint->flags & NUANIMPC_SCALES) {
            scale[axis] *= joint->v[NUANIMPC_SX + axis];
        }
        if (joint->flags & NUANIMPC_COMPENSATE_PARENT_SCALE) {
            float inverse = inherited[axis] != 0 ? 1 / inherited[axis] : 1;
            for (int row = 0; row < 3; row++) {
                local->m[4 * row + axis] *= inverse;
            }
            scale[axis] *= inverse;
        }
        if (bone->parent == NUANIMPC_NO_JOINT && (joint->flags & NUANIMPC_RESET_ROOT_SCALE)) {
            scale[axis] = 1;
        }
    }
}

/* The joint turns about its pivot: the position moves with the turn, as much as it is not already placed. */
static void apply_pivot(const NUANIMPCBONE_s *bone, float weight, NUANIMPCMTX_s *local)
{
    for (int col = 0; col < 3; col++) {
        local->m[12 + col] += weight * (bone->pivot[0] * local->m[col] + bone->pivot[1] * local->m[4 + col] +
                                        bone->pivot[2] * local->m[8 + col] - bone->pivot[col]);
    }
}

static NUANIMPCMTX_s bone_local(const NUANIMPCJOINT_s *joint, const NUANIMPCBONE_s *bone, const float inherited[3],
                                float scale[3])
{
    memcpy(scale, inherited, 3 * sizeof(float));
    if (!joint) {
        return bone->bind_local;
    }
    NUANIMPCMTX_s local;
    joint_matrix(joint, &local);
    if (joint->flags & NUANIMPC_JOINT_ORIENT) {
        orient_axes(&local, &bone->orientation);
    }
    apply_scale(joint, bone, inherited, &local, scale);
    if (bone->has_pivot && joint->placed < 1) {
        apply_pivot(bone, 1 - joint->placed, &local);
    }
    return local;
}

bool NuAnimPCPoseJoints(NuAnimPCJointOf joint_of, const void *owner, const NUANIMPCBONE_s *bones, uint32_t count,
                        NUANIMPCMTX_s *palette, float (*scale_scratch)[3])
{
    if (count && (!bones || !palette || !scale_scratch)) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (bones[i].parent != NUANIMPC_NO_JOINT && bones[i].parent >= i) {
            return false;
        }
    }
    const float unit[3] = { 1, 1, 1 };
    for (uint32_t i = 0; i < count; i++) {
        uint32_t parent = bones[i].parent;
        bool root = parent == NUANIMPC_NO_JOINT;
        NUANIMPCJOINT_s joint;
        bool moved = joint_of(owner, i, &joint);
        NUANIMPCMTX_s m = bone_local(moved ? &joint : NULL, &bones[i], root ? unit : scale_scratch[parent],
                                     scale_scratch[i]);
        palette[i] = root ? m : NuAnimPCCompose(&m, &palette[parent]);
    }
    return true;
}

/* The pose of tracks at one time: each joint sampled from its track. */
typedef struct TrackPose {
    NuAnimPCTrackOf track_of;
    const void *owner;
    float time;
} TrackPose;

static bool track_joint(const void *owner, uint32_t joint, NUANIMPCJOINT_s *out)
{
    const TrackPose *pose = owner;
    const NUANIMPCTRANSFORM_s *track = pose->track_of(pose->owner, joint);
    if (!track) {
        return false;
    }
    NuAnimPCJointSample(track, pose->time, out);
    return true;
}

bool NuAnimPCPosePalette(NuAnimPCTrackOf track_of, const void *owner, float time, const NUANIMPCBONE_s *bones,
                         uint32_t count, NUANIMPCMTX_s *palette, float (*scale_scratch)[3])
{
    const TrackPose pose = { track_of, owner, time };
    return NuAnimPCPoseJoints(track_joint, &pose, bones, count, palette, scale_scratch);
}
