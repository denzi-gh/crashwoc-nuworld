/* CHRS stores animation channels. The model supplies the bind pose, joint hierarchy and morph geometry. */
#include <math.h>

#include "port/gcutpc/internal.h"

enum { CHARACTER_VISIBLE = 6, CHARACTER_ANIMIX, CHARACTER_BLENDFRAMES, CHARACTER_ANIMRATE };

typedef struct JointRecord {
    const char *name;
    uint32_t transform;
    const NUANIMPCTRANSFORM_s *track;
} JointRecord;

typedef struct FaceLayer {
    uint32_t transform;
    const NUANIMPCTRANSFORM_s *track;
} FaceLayer;

static const NUCOREPCFIELD_s face_fields[] = {
    NUCOREPC_FIELD(FaceLayer, transform, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCRECORD_s face_record = NUCOREPC_RECORD("face_layer", FaceLayer, face_fields);

typedef struct PaletteSample {
    uint32_t character, first_matrix, rig_lo, rig_hi;
    float time;
} PaletteSample;

static const NUCOREPCFIELD_s palette_sample_fields[] = {
    NUCOREPC_FIELD(PaletteSample, character, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(PaletteSample, first_matrix, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(PaletteSample, time, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(PaletteSample, rig_lo, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(PaletteSample, rig_hi, NUCOREPC_U32, 1, 0),
};
static const NUCOREPCRECORD_s palette_sample_record = NUCOREPC_RECORD("palette_sample", PaletteSample,
                                                                     palette_sample_fields);
static const NUCOREPCFIELD_s palette_matrix_fields[] = {
    NUCOREPC_FIELD(NUGCUTPCMTX_s, m, NUCOREPC_F32, 16, 0),
};
static const NUCOREPCRECORD_s palette_matrix_record = NUCOREPC_RECORD("palette_matrix", NUGCUTPCMTX_s,
                                                                     palette_matrix_fields);

typedef struct CharacterRecord {
    const char *name;
    uint8_t flags, type, animix, blendframes;
    float animrate;
    NUGCUTPCMTX_s matrix;
    uint32_t body, face, first_joint, joint_count;
    uint32_t first_extra_face, extra_face_count;
    const NUANIMPCTRANSFORM_s *body_track, *face_track;
    const PaletteSample *samples;
    uint32_t sample_count;
} CharacterRecord;

static const NUCOREPCFIELD_s joint_fields[] = {
    NUCOREPC_FIELD(JointRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(JointRecord, transform, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCRECORD_s joint_record = NUCOREPC_RECORD("joint", JointRecord, joint_fields);

static const NUCOREPCFIELD_s character_fields[] = {
    NUCOREPC_FIELD(CharacterRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, flags, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, type, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, animix, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, blendframes, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, animrate, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, matrix, NUCOREPC_F32, 16, 0),
    NUCOREPC_FIELD(CharacterRecord, body, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, face, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, first_joint, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, joint_count, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, first_extra_face, NUCOREPC_U32, 1, 0),
    NUCOREPC_FIELD(CharacterRecord, extra_face_count, NUCOREPC_U32, 1, 0),
};
static const NUCOREPCRECORD_s character_record = NUCOREPC_RECORD("character", CharacterRecord, character_fields);

static bool load_palettes(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    void *samples, *matrices;
    uint32_t sample_count, matrix_count;
    if (!NuCorePCTableRead(file, "CHRS", &palette_sample_record, &samples, &sample_count) ||
        !NuCorePCTableRead(file, "CHRS", &palette_matrix_record, &matrices, &matrix_count)) return false;
    scene->palette_matrices = matrices;
    const PaletteSample *rows = samples;
    for (uint32_t i = 0; i < sample_count; i++) {
        const PaletteSample *sample = &rows[i];
        if (sample->character >= scene->character_count || !(sample->time >= 1 && sample->time <= scene->duration)) {
            return NuCorePCFail(file->error, "palette sample %u: invalid character index or time", i);
        }
        if (i && (sample->character < rows[i - 1].character ||
                  (sample->character == rows[i - 1].character && sample->time <= rows[i - 1].time))) {
            return NuCorePCFail(file->error, "palette sample %u: expected increasing character indices and times", i);
        }
        CharacterRecord *character = &scene->characters[sample->character];
        if (sample->first_matrix > matrix_count || !character->joint_count ||
            character->joint_count > matrix_count - sample->first_matrix) {
            return NuCorePCFail(file->error, "palette sample %u: invalid matrix range", i);
        }
        if (!character->sample_count) character->samples = sample;
        character->sample_count++;
    }
    for (uint32_t i = 0; i < matrix_count; i++) {
        for (unsigned j = 0; j < 16; j++) {
            if (!isfinite(scene->palette_matrices[i].m[j])) {
                return NuCorePCFail(file->error, "palette matrix %u: non-finite value", i);
            }
        }
    }
    return true;
}

bool NuGCutPCCharacterSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    uint32_t joint_count, face_count;
    void *characters, *joints, *faces;
    if (!NuCorePCTableRead(file, "CHRS", &character_record, &characters, &scene->character_count) ||
        !NuCorePCTableRead(file, "CHRS", &joint_record, &joints, &joint_count) ||
        !NuCorePCTableRead(file, "CHRS", &face_record, &faces, &face_count)) {
        return false;
    }
    scene->characters = characters;
    scene->joints = joints;
    scene->extra_faces = faces;
    for (uint32_t i = 0; i < face_count; i++) {
        FaceLayer *layer = &scene->extra_faces[i];
        if (layer->transform == NUCOREPC_NONE) {
            return NuCorePCFail(file->error, "face layer %u has no transform", i);
        }
        if (!NuAnimPCTransformRef(file, &scene->anim, layer->transform, NUANIMPC_FACE, "a face layer",
                                  &layer->track)) {
            return false;
        }
    }
    for (uint32_t i = 0; i < joint_count; i++) {
        JointRecord *j = &scene->joints[i];
        if (!NuAnimPCTransformRef(file, &scene->anim, j->transform, NUANIMPC_JOINT, "a joint", &j->track)) {
            return false;
        }
    }
    for (uint32_t i = 0; i < scene->character_count; i++) {
        CharacterRecord *c = &scene->characters[i];
        if (c->first_extra_face > face_count || c->extra_face_count > face_count - c->first_extra_face ||
            (c->extra_face_count && (c->face == NUCOREPC_NONE || c->extra_face_count == UINT32_MAX))) {
            return NuCorePCFail(file->error, "character %u: invalid face layer range", i);
        }
        if (c->first_joint > joint_count || c->joint_count > joint_count - c->first_joint) {
            return NuCorePCFail(file->error, "character %u: joints outside their table", i);
        }
        if (!NuAnimPCTransformRef(file, &scene->anim, c->body, NUANIMPC_CHARACTER, "a character body",
                                  &c->body_track) ||
            !NuAnimPCTransformRef(file, &scene->anim, c->face, NUANIMPC_FACE, "a character face", &c->face_track)) {
            return false;
        }
    }
    return load_palettes(file, scene);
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
    NuAnimPCAngleTable(scene->angle_table);
    if (character >= scene->character_count || !out) {
        return false;
    }
    const CharacterRecord *c = &scene->characters[character];
    const NUANIMPCTRANSFORM_s *body = c->body_track;
    *out = (NUGCUTPCCHARPOSE_s){
        .name = c->name, .matrix = c->matrix, .type = c->type, .joint_count = c->joint_count,
        .weight_count = c->face_track ? c->face_track->channel_count : 0,
        .face_layer_count = c->face_track ? 1 + c->extra_face_count : 0,
        .visible = NuAnimPCChannelValue(body, CHARACTER_VISIBLE, time, c->flags & 1) != 0,
        .animix = NuAnimPCChannelValue(body, CHARACTER_ANIMIX, time, c->animix),
        .blendframes = NuAnimPCChannelValue(body, CHARACTER_BLENDFRAMES, time, c->blendframes),
        .animrate = NuAnimPCChannelValue(body, CHARACTER_ANIMRATE, time, c->animrate),
    };
    if (body) {
        NuAnimPCTransformMatrix(body, time, &out->matrix);
    }
    return true;
}

bool NuGCutPCJointSample(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t joint, float time,
                         NUGCUTPCJOINTPOSE_s *out)
{
    NuAnimPCAngleTable(scene->angle_table);
    if (character >= scene->character_count || joint >= scene->characters[character].joint_count || !out) {
        return false;
    }
    const JointRecord *j = &scene->joints[scene->characters[character].first_joint + joint];
    *out = (NUGCUTPCJOINTPOSE_s){ .name = j->name, .animated = j->track != NULL };
    if (j->track) {
        out->flags = j->track->flags;
        NuAnimPCTransformMatrix(j->track, time, &out->local);
    }
    return true;
}

static const NUANIMPCTRANSFORM_s *face_track(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer)
{
    if (character >= scene->character_count) {
        return NULL;
    }
    const CharacterRecord *c = &scene->characters[character];
    if (!layer) {
        return c->face_track;
    }
    if (layer > c->extra_face_count) {
        return NULL;
    }
    return scene->extra_faces[c->first_extra_face + (layer - 1)].track;
}

uint32_t NuGCutPCFaceWeightCount(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer)
{
    const NUANIMPCTRANSFORM_s *face = face_track(scene, character, layer);
    return face ? face->channel_count : 0;
}

bool NuGCutPCFaceLayerWeight(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t layer, uint32_t weight,
                             float time, float *out)
{
    const NUANIMPCTRANSFORM_s *face = face_track(scene, character, layer);
    if (!out || !face || weight >= face->channel_count) {
        return false;
    }
    *out = NuAnimPCChannelValue(face, weight, time, 0);
    return true;
}

bool NuGCutPCFaceWeight(const NUGCUTPCSCENE_s *scene, uint32_t character, uint32_t weight, float time, float *out)
{
    return NuGCutPCFaceLayerWeight(scene, character, 0, weight, time, out);
}

/* The joint tracks of one character, by the model's joint index. */
typedef struct CharacterTracks {
    const JointRecord *joints;
    uint32_t count;
} CharacterTracks;

static const NUANIMPCTRANSFORM_s *character_track(const void *owner, uint32_t joint)
{
    const CharacterTracks *tracks = owner;
    return joint < tracks->count ? tracks->joints[joint].track : NULL;
}

static const PaletteSample *palette_sample(const CharacterRecord *character, float time)
{
    uint32_t first = 0, end = character->sample_count;
    while (first < end) {
        uint32_t mid = first + (end - first) / 2;
        const PaletteSample *sample = &character->samples[mid];
        if (time == sample->time) return sample;
        if (time > sample->time) first = mid + 1;
        else end = mid;
    }
    return NULL;
}

static uint64_t rig_byte(uint64_t hash, unsigned char byte)
{
    return (hash ^ byte) * UINT64_C(1099511628211);
}

static uint64_t rig_word(uint64_t hash, uint32_t word)
{
    for (unsigned i = 0; i < 32; i += 8) hash = rig_byte(hash, (unsigned char)(word >> i));
    return hash;
}

static uint64_t rig_floats(uint64_t hash, const float *values, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        uint32_t bits = 0;
        if (values[i] != 0) memcpy(&bits, &values[i], sizeof(bits));
        hash = rig_word(hash, bits);
    }
    return hash;
}

uint64_t NuGCutPCRigSignature(const NUGCUTPCBONE_s *bones, const char *const *names, uint32_t count)
{
    uint64_t hash = rig_word(UINT64_C(14695981039346656037), count);
    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *name = (const unsigned char *)(names[i] ? names[i] : "");
        do { hash = rig_byte(hash, *name); } while (*name++);
        hash = rig_word(hash, bones[i].parent);
        hash = rig_floats(hash, bones[i].bind_local.m, 16);
        for (unsigned row = 0; row < 3; row++)
            hash = rig_floats(hash, bones[i].orientation.m + 4 * row, 3);
        hash = rig_byte(hash, bones[i].has_pivot);
        if (bones[i].has_pivot) hash = rig_floats(hash, bones[i].pivot, 3);
    }
    return hash ? hash : 1;
}

bool NuGCutPCCharacterPalette(const NUGCUTPCSCENE_s *scene, uint32_t character, float time,
                              const NUGCUTPCBONE_s *bones, uint32_t count, uint64_t rig, NUGCUTPCMTX_s *palette,
                              float (*scale_scratch)[3])
{
    NuAnimPCAngleTable(scene->angle_table);
    if (character >= scene->character_count) {
        return false;
    }
    const CharacterRecord *c = &scene->characters[character];
    if (c->joint_count > count) {
        return false;
    }
    if (rig && count == c->joint_count && palette) {
        const PaletteSample *sample = palette_sample(c, time);
        if (sample && rig == ((uint64_t)sample->rig_hi << 32 | sample->rig_lo)) {
            memcpy(palette, scene->palette_matrices + sample->first_matrix, count * sizeof(*palette));
            return true;
        }
    }
    const CharacterTracks tracks = { &scene->joints[c->first_joint], c->joint_count };
    return NuAnimPCPosePalette(character_track, &tracks, time, bones, count, palette, scale_scratch);
}
