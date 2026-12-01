/* LOCS can attach to the scene, a rigid, a character or one of its model joints. */
#include "port/gcutpc/internal.h"

enum { LOCATOR_VALUE = 6, LOCATOR_VISIBLE_CHANNEL };
enum { LOCATOR_PIVOT = 4, LOCATOR_VISIBLE = 8 };

typedef struct LocatorTypeRecord {
    const char *name;
    uint8_t flags;
} LocatorTypeRecord;

typedef struct LocatorRecord {
    uint32_t type, parent, joint, transform;
    uint8_t parent_kind, flags;
    int32_t direction;
    float rate, param1, param2, pivot[3];
    NUGCUTPCMTX_s matrix;
    const NUANIMPCTRANSFORM_s *track;
} LocatorRecord;

static const NUCOREPCFIELD_s locator_type_fields[] = {
    NUCOREPC_FIELD(LocatorTypeRecord, name, NUCOREPC_STR, 1, 0),
    NUCOREPC_FIELD(LocatorTypeRecord, flags, NUCOREPC_U8, 1, 0),
};
static const NUCOREPCRECORD_s locator_type_record =
    NUCOREPC_RECORD("locator_type", LocatorTypeRecord, locator_type_fields);

static const NUCOREPCFIELD_s locator_fields[] = {
    NUCOREPC_FIELD(LocatorRecord, type, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, parent_kind, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, parent, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, joint, NUCOREPC_REF, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, flags, NUCOREPC_U8, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, direction, NUCOREPC_I32, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, rate, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, param1, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, param2, NUCOREPC_F32, 1, 0),
    NUCOREPC_FIELD(LocatorRecord, matrix, NUCOREPC_F32, 16, 0),
    NUCOREPC_FIELD(LocatorRecord, pivot, NUCOREPC_F32, 3, 0),
    NUCOREPC_FIELD(LocatorRecord, transform, NUCOREPC_REF, 1, 0),
};
static const NUCOREPCRECORD_s locator_record = NUCOREPC_RECORD("locator", LocatorRecord, locator_fields);

static bool valid_parent(const LocatorRecord *l, const NUGCUTPCSCENE_s *scene)
{
    switch (l->parent_kind) {
    case NUGCUTPC_PARENT_NONE:      return l->parent == NUCOREPC_NONE;
    case NUGCUTPC_PARENT_RIGID:     return l->parent < scene->rigids.count;
    case NUGCUTPC_PARENT_CHARACTER: return l->parent < scene->character_count;
    default:                       return false;
    }
}

bool NuGCutPCLocatorSysLoad(NUCOREPCFILE_s *file, NUGCUTPCSCENE_s *scene)
{
    uint32_t type_count;
    void *types, *locators;
    if (!NuCorePCTableRead(file, "LOCS", &locator_type_record, &types, &type_count) ||
        !NuCorePCTableRead(file, "LOCS", &locator_record, &locators, &scene->locator_count)) {
        return false;
    }
    scene->locator_types = types;
    scene->locators = locators;
    for (uint32_t i = 0; i < scene->locator_count; i++) {
        LocatorRecord *l = &scene->locators[i];
        if (l->type != NUCOREPC_NONE && l->type >= type_count) {
            return NuCorePCFail(file->error, "locator %u: type outside its table", i);
        }
        if (!valid_parent(l, scene)) {
            return NuCorePCFail(file->error, "locator %u: invalid parent", i);
        }
        if (!NuAnimPCTransformRef(file, &scene->anim, l->transform, NUANIMPC_LOCATOR, "a locator", &l->track)) {
            return false;
        }
    }
    return true;
}

uint32_t NuGCutPCLocatorCount(const NUGCUTPCSCENE_s *scene)
{
    return scene->locator_count;
}

bool NuGCutPCLocatorSample(const NUGCUTPCSCENE_s *scene, uint32_t locator, float time, NUGCUTPCLOCATORPOSE_s *out)
{
    NuAnimPCAngleTable(scene->angle_table);
    if (locator >= scene->locator_count || !out) {
        return false;
    }
    const LocatorRecord *l = &scene->locators[locator];
    const LocatorTypeRecord *type = l->type != NUCOREPC_NONE ? &scene->locator_types[l->type] : NULL;
    *out = (NUGCUTPCLOCATORPOSE_s){
        .local = l->matrix, .flags = l->flags, .direction = l->direction, .param1 = l->param1, .param2 = l->param2,
        .parent_kind = l->parent_kind, .parent = l->parent, .joint = l->joint,
        .type_name = type ? type->name : NULL, .type_flags = type ? type->flags : 0,
        .value = NuAnimPCChannelValue(l->track, LOCATOR_VALUE, time, l->rate),
        .visible = NuAnimPCChannelValue(l->track, LOCATOR_VISIBLE_CHANNEL, time,
                                        (l->flags & LOCATOR_VISIBLE) != 0) != 0,
    };
    memcpy(out->pivot, l->pivot, sizeof(out->pivot));
    if (l->track) {
        NuAnimPCTransformMatrix(l->track, time, &out->local);
        for (int i = 12; i < 15; i++) {
            out->local.m[i] += l->matrix.m[i];
        }
    }
    return true;
}

bool NuGCutPCLocatorMatrix(const NUGCUTPCSCENE_s *scene, uint32_t locator, float time, const NUGCUTPCMTX_s *joints,
                           uint32_t joint_count, bool apply_pivot, NUGCUTPCMTX_s *out)
{
    NuAnimPCAngleTable(scene->angle_table);
    NUGCUTPCLOCATORPOSE_s l;
    if (!out || !NuGCutPCLocatorSample(scene, locator, time, &l)) {
        return false;
    }
    NUGCUTPCMTX_s m = l.local;
    if (apply_pivot && (l.flags & LOCATOR_PIVOT)) {
        for (int col = 0; col < 3; col++) {
            m.m[12 + col] += l.pivot[0] * m.m[col] + l.pivot[1] * m.m[4 + col] + l.pivot[2] * m.m[8 + col];
        }
    }
    if (l.parent_kind == NUGCUTPC_PARENT_RIGID) {
        NUGCUTPCMTX_s rigid;
        NuGCutPCRigidMatrix(scene, l.parent, time, &rigid);
        m = NuAnimPCCompose(&m, &rigid);
    } else if (l.parent_kind == NUGCUTPC_PARENT_CHARACTER) {
        NUGCUTPCCHARPOSE_s character;
        if (l.joint != NUGCUTPC_NO_JOINT) {
            if (!joints || l.joint >= joint_count) {
                return false;
            }
            m = NuAnimPCCompose(&m, &joints[l.joint]);
        }
        NuGCutPCCharacterSample(scene, l.parent, time, &character);
        m = NuAnimPCCompose(&m, &character.matrix);
    }
    *out = m;
    return true;
}
