/* CHRS stores animation channels. The model supplies the bind pose, joint hierarchy and morph geometry. */
#include "port/gcutpc/internal.h"

enum { CHARACTER_VISIBLE = 6, CHARACTER_ANIMIX, CHARACTER_BLENDFRAMES, CHARACTER_ANIMRATE };
enum { COMPENSATE_PARENT_SCALE = 0x10, RESET_ROOT_SCALE = 0x40 };

typedef struct JointRecord {
    const char *name;
    uint32_t transform;
    const NUGCUTPCTRANSFORM_s *track;
} JointRecord;

typedef struct FaceLayer {
    uint32_t transform;
    const NUGCUTPCTRANSFORM_s *track;
} FaceLayer;

static const NUGCUTPCFIELD_s face_fields[] = {
    NUGCUTPC_FIELD(FaceLayer, transform, NUGCUTPC_REF, 1, 0),
};
static const NUGCUTPCRECORD_s face_record = NUGCUTPC_RECORD("face_layer", FaceLayer, face_fields);

typedef struct CharacterRecord {
    const char *name;
    uint8_t flags, type, animix, blendframes;
    float animrate;
    NUGCUTPCMTX_s matrix;
    uint32_t body, face, first_joint, joint_count;
    uint32_t first_extra_face, extra_face_count;
    const NUGCUTPCTRANSFORM_s *body_track, *face_track;
} CharacterRecord;

static const NUGCUTPCFIELD_s joint_fields[] = {
    NUGCUTPC_FIELD(JointRecord, name, NUGCUTPC_STR, 1, 0),
    NUGCUTPC_FIELD(JointRecord, transform, NUGCUTPC_REF, 1, 0),
};
static const NUGCUTPCRECORD_s joint_record = NUGCUTPC_RECORD("joint", JointRecord, joint_fields);

static const NUGCUTPCFIELD_s character_fields[] = {
    NUGCUTPC_FIELD(CharacterRecord, name, NUGCUTPC_STR, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, flags, NUGCUTPC_U8, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, type, NUGCUTPC_U8, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, animix, NUGCUTPC_U8, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, blendframes, NUGCUTPC_U8, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, animrate, NUGCUTPC_F32, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, matrix, NUGCUTPC_F32, 16, 0),
    NUGCUTPC_FIELD(CharacterRecord, body, NUGCUTPC_REF, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, face, NUGCUTPC_REF, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, first_joint, NUGCUTPC_U32, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, joint_count, NUGCUTPC_U32, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, first_extra_face, NUGCUTPC_U32, 1, 0),
    NUGCUTPC_FIELD(CharacterRecord, extra_face_count, NUGCUTPC_U32, 1, 0),
};
static const NUGCUTPCRECORD_s character_record = NUGCUTPC_RECORD("character", CharacterRecord, character_fields);

bool NuGCutPCCharacterSysLoad(NUGCUTPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    uint32_t joint_count, face_count;
    void *characters, *joints, *faces;
    if (!NuGCutPCTableRead(file, "CHRS", &character_record, &characters, &scene->character_count) ||
        !NuGCutPCTableRead(file, "CHRS", &joint_record, &joints, &joint_count) ||
        !NuGCutPCTableRead(file, "CHRS", &face_record, &faces, &face_count)) {
        return false;
    }
    scene->characters = characters;
    scene->joints = joints;
    scene->extra_faces = faces;
    for (uint32_t i = 0; i < face_count; i++) {
        FaceLayer *layer = &scene->extra_faces[i];
        if (layer->transform == NUGCUTPC_NONE)
            return NuGCutPCFail(file->error, "face layer %u has no transform", i);
        if (!NuGCutPCTransformRef(file, scene, layer->transform, NUGCUTPC_FACE, "a face layer", &layer->track))
            return false;
    }
    for (uint32_t i = 0; i < joint_count; i++) {
        JointRecord *j = &scene->joints[i];
        if (!NuGCutPCTransformRef(file, scene, j->transform, NUGCUTPC_JOINT, "a joint", &j->track)) {
            return false;
        }
    }
    for (uint32_t i = 0; i < scene->character_count; i++) {
        CharacterRecord *c = &scene->characters[i];
        if (c->first_extra_face > face_count || c->extra_face_count > face_count - c->first_extra_face ||
            (c->extra_face_count && (c->face == NUGCUTPC_NONE || c->extra_face_count == UINT32_MAX))) {
            return NuGCutPCFail(file->error, "character %u: invalid face layer range", i);
        }
        if (c->first_joint > joint_count || c->joint_count > joint_count - c->first_joint) {
            return NuGCutPCFail(file->error, "character %u: joints outside their table", i);
        }
        if (!NuGCutPCTransformRef(file, scene, c->body, NUGCUTPC_CHARACTER, "a character body", &c->body_track) ||
            !NuGCutPCTransformRef(file, scene, c->face, NUGCUTPC_FACE, "a character face", &c->face_track)) {
            return false;
        }
    }
    return true;
}

uint32_t NuGCutPCCharacterCount(const NUGCUTPCSCENE_s *scene)
{
    return scene->character_count;
}

bool NuGCutPCCharacterBase(const NUGCUTPCSCENE_s *scene, uint32_t character, NUGCUTPCMTX_s *out)
{
    *out = scene->characters[character].matrix;
    return scene->characters[character].body_track != NULL;
}

bool NuGCutPCCharacterSample(const NUGCUTPCSCENE_s *scene, uint32_t character, float time, NUGCUTPCCHARPOSE_s *out)
{
    if (character >= scene->character_count || !out) {
        return false;
    }
    const CharacterRecord *c = &scene->characters[character];
    const NUGCUTPCTRANSFORM_s *body = c->body_track;
    *out = (NUGCUTPCCHARPOSE_s){
        .name = c->name, .matrix = c->matrix, .type = c->type, .joint_count = c->joint_count,
        .weight_count = c->face_track ? c->face_track->channel_count : 0,
        .face_layer_count = c->face_track ? 1 + c->extra_face_count : 0,
        .visible = NuGCutPCChannelValue(body, CHARACTER_VISIBLE, time, c->flags & 1) != 0,
        .animix = NuGCutPCChannelValue(body, CHARACTER_ANIMIX, time, c->animix),
        .blendframes = NuGCutPCChannelValue(body, CHARACTER_BLENDFRAMES, time, c->blendframes),
        .animrate = NuGCutPCChannelValue(body, CHARACTER_ANIMRATE, time, c->animrate),
    };
    if (body) {
        NuGCutPCTransformMatrix(body, time, &out->matrix);
    }
    return true;
}

bool NuGCutPCJointSample(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t joint, float time,
                         NUGCUTPCJOINTPOSE_s *out)
{
    if (character >= scene->character_count || joint >= scene->characters[character].joint_count || !out) {
        return false;
    }
    const JointRecord *j = &scene->joints[scene->characters[character].first_joint + joint];
    *out = (NUGCUTPCJOINTPOSE_s){ .name = j->name, .animated = j->track != NULL };
    if (j->track) {
        out->flags = j->track->flags;
        NuGCutPCTransformMatrix(j->track, time, &out->local);
    }
    return true;
}

static const NUGCUTPCTRANSFORM_s *face_track(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer)
{
    if (character >= scene->character_count) return NULL;
    const CharacterRecord *c = &scene->characters[character];
    if (!layer) return c->face_track;
    if (layer > c->extra_face_count) return NULL;
    return scene->extra_faces[c->first_extra_face + (layer - 1)].track;
}

uint32_t NuGCutPCFaceWeightCount(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer)
{
    const NUGCUTPCTRANSFORM_s *face = face_track(scene, character, layer);
    return face ? face->channel_count : 0;
}

bool NuGCutPCFaceLayerWeight(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer, uint32_t weight,
                             float time, float *out)
{
    const NUGCUTPCTRANSFORM_s *face = face_track(scene, character, layer);
    if (!out || !face || weight >= face->channel_count) {
        return false;
    }
    *out = NuGCutPCChannelValue(face, weight, time, 0);
    return true;
}

bool NuGCutPCFaceWeight(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t weight, float time, float *out)
{
    return NuGCutPCFaceLayerWeight(scene, character, 0, weight, time, out);
}

static void orient_axes(NUGCUTPCMTX_s *local, const NUGCUTPCMTX_s *orientation)
{
    for (int i = 0; i < 3; i++) {
        float *r = &local->m[4 * i];
        const float x = r[0], y = r[1], z = r[2];
        for (int col = 0; col < 3; col++) {
            r[col] = x * orientation->m[col] + y * orientation->m[4 + col] + z * orientation->m[8 + col];
        }
    }
}

static NUGCUTPCMTX_s bone_local(const NUGCUTPCTRANSFORM_s *track, const NUGCUTPCBONE_s *bone, float time,
                                const float inherited[3], float scale[3])
{
    memcpy(scale, inherited, 3 * sizeof(float));
    if (!track) {
        return bone->bind_local;
    }
    NUGCUTPCMTX_s local;
    NuGCutPCTransformMatrix(track, time, &local);
    if (track->flags & NUGCUTPC_JOINT_ORIENT) {
        orient_axes(&local, &bone->orientation);
    }
    for (int axis = 0; axis < 3; axis++) {
        if (track->flags & NUGCUTPC_SCALES) {
            scale[axis] *= NuGCutPCChannelValue(track, NUGCUTPC_SX + axis, time, 1);
        }
        if (track->flags & COMPENSATE_PARENT_SCALE) {
            float inverse = inherited[axis] != 0 ? 1 / inherited[axis] : 1;
            for (int row = 0; row < 3; row++) {
                local.m[4 * row + axis] *= inverse;
            }
            scale[axis] *= inverse;
        }
        if (bone->parent == NUGCUTPC_NO_JOINT && (track->flags & RESET_ROOT_SCALE)) {
            scale[axis] = 1;
        }
    }
    if (bone->has_pivot) {
        for (int col = 0; col < 3; col++) {
            local.m[12 + col] += bone->pivot[0] * local.m[col] + bone->pivot[1] * local.m[4 + col] +
                                bone->pivot[2] * local.m[8 + col] - bone->pivot[col];
        }
    }
    return local;
}

bool NuGCutPCCharacterPalette(const NUGCUTPCSCENE_s *scene, uint32_t character, float time,
                              const NUGCUTPCBONE_s *bones, uint32_t count, NUGCUTPCMTX_s *palette,
                              float (*scale_scratch)[3])
{
    if (character >= scene->character_count || (count && (!bones || !palette || !scale_scratch))) {
        return false;
    }
    const CharacterRecord *c = &scene->characters[character];
    if (c->joint_count > count) {
        return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        if (bones[i].parent != NUGCUTPC_NO_JOINT && bones[i].parent >= i) {
            return false;
        }
    }
    const float unit[3] = {1, 1, 1};
    for (uint32_t i = 0; i < count; i++) {
        uint32_t parent = bones[i].parent;
        bool root = parent == NUGCUTPC_NO_JOINT;
        const NUGCUTPCTRANSFORM_s *track = i < c->joint_count ? scene->joints[c->first_joint + i].track : NULL;
        NUGCUTPCMTX_s m = bone_local(track, &bones[i], time, root ? unit : scale_scratch[parent], scale_scratch[i]);
        palette[i] = root ? m : NuGCutPCCompose(&m, &palette[parent]);
    }
    return true;
}
