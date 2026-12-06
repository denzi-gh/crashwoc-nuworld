/* A clip bound to a model (docs/anp-spec.md, paragraph 5): which track moves each joint of the model, which layer
   of the clip weighs each shape layer of the model. Worked out once; after that sampling is a table lookup. */
#include <stdlib.h>

#include "port/nuanimpc/nuanimpc.h"

struct NUANIMPCBIND_s {
    const NUANIMPCCLIP_s *clip;
    const NUANIMPCTRANSFORM_s **joint_tracks; /* by the model's joint, NULL: its bind pose */
    uint32_t joint_count;
    uint32_t *layer_of; /* by the model's layer: the clip's layer, NUCOREPC_NONE for none */
    uint32_t *layer_shapes;
    uint32_t layer_count;
};

/* The index of name among names, or count when it is not there. */
static uint32_t find_name(const char *const *names, uint32_t count, const char *name)
{
    for (uint32_t i = 0; i < count; i++) {
        if (names[i] && strcmp(names[i], name) == 0) {
            return i;
        }
    }
    return count;
}

/* Where a row of the clip goes in the model: by its name, or by its position when it has none. */
static bool model_index(const char *name, uint32_t position, const char *const *names, uint32_t count,
                        const char *what, NUCOREPCERROR_s *error, uint32_t *out)
{
    *out = name ? find_name(names, count, name) : position;
    if (*out < count) {
        return true;
    }
    if (name) {
        return NuCorePCFail(error, "the model has no %s named \"%s\"", what, name);
    }
    return NuCorePCFail(error, "%s %u: the model has only %u", what, position, count);
}

static bool bind_joints(NUANIMPCBIND_s *bind, const NUANIMPCMODEL_s *model, NUCOREPCERROR_s *error)
{
    for (uint32_t i = 0; i < NuAnimPCClipJointCount(bind->clip); i++) {
        uint32_t joint;
        if (!model_index(NuAnimPCClipJointName(bind->clip, i), i, model->joint_names, model->joint_count, "joint",
                         error, &joint)) {
            return false;
        }
        bind->joint_tracks[joint] = NuAnimPCClipJointTrack(bind->clip, i);
    }
    return true;
}

static bool bind_layers(NUANIMPCBIND_s *bind, const NUANIMPCMODEL_s *model, NUCOREPCERROR_s *error)
{
    for (uint32_t i = 0; i < model->layer_count; i++) {
        bind->layer_of[i] = NUCOREPC_NONE;
        bind->layer_shapes[i] = model->layer_shapes[i];
    }
    for (uint32_t i = 0; i < NuAnimPCClipLayerCount(bind->clip); i++) {
        uint32_t layer;
        if (!model_index(NuAnimPCClipLayerName(bind->clip, i), i, model->layer_names, model->layer_count,
                         "shape layer", error, &layer)) {
            return false;
        }
        uint32_t weights = NuAnimPCClipLayerWeightCount(bind->clip, i);
        if (weights > model->layer_shapes[layer]) {
            return NuCorePCFail(error, "shape layer %u: %u weights for the model's %u shapes", i, weights,
                                model->layer_shapes[layer]);
        }
        bind->layer_of[layer] = i;
    }
    return true;
}

NUANIMPCBIND_s *NuAnimPCBindCreate(const NUANIMPCCLIP_s *clip, const NUANIMPCMODEL_s *model, NUCOREPCERROR_s *error)
{
    NUCOREPCERROR_s ignored;
    error = error ? error : &ignored;
    error->text[0] = '\0';
    NUANIMPCBIND_s *bind = calloc(1, sizeof(*bind));
    if (bind) {
        bind->clip = clip;
        bind->joint_count = model->joint_count;
        bind->layer_count = model->layer_count;
        bind->joint_tracks = calloc(model->joint_count ? model->joint_count : 1, sizeof(*bind->joint_tracks));
        bind->layer_of = calloc(model->layer_count ? model->layer_count : 1, sizeof(*bind->layer_of));
        bind->layer_shapes = calloc(model->layer_count ? model->layer_count : 1, sizeof(*bind->layer_shapes));
    }
    if (!bind || !bind->joint_tracks || !bind->layer_of || !bind->layer_shapes) {
        NuAnimPCBindFree(bind);
        NuCorePCFail(error, "out of memory");
        return NULL;
    }
    if (!bind_joints(bind, model, error) || !bind_layers(bind, model, error)) {
        NuAnimPCBindFree(bind);
        return NULL;
    }
    return bind;
}

void NuAnimPCBindFree(NUANIMPCBIND_s *bind)
{
    if (bind) {
        free(bind->joint_tracks);
        free(bind->layer_of);
        free(bind->layer_shapes);
        free(bind);
    }
}

const NUANIMPCTRANSFORM_s *NuAnimPCBindTrack(const NUANIMPCBIND_s *bind, uint32_t joint)
{
    return joint < bind->joint_count ? bind->joint_tracks[joint] : NULL;
}

const NUANIMPCCLIP_s *NuAnimPCBindClip(const NUANIMPCBIND_s *bind)
{
    return bind->clip;
}

static const NUANIMPCTRANSFORM_s *bound_track(const void *owner, uint32_t joint)
{
    return NuAnimPCBindTrack(owner, joint);
}

bool NuAnimPCBindPalette(const NUANIMPCBIND_s *bind, float time, const NUANIMPCBONE_s *bones, uint32_t count,
                         NUANIMPCMTX_s *palette, float (*scale_scratch)[3])
{
    if (count != bind->joint_count) {
        return false;
    }
    return NuAnimPCPosePalette(bound_track, bind, NuAnimPCClipTime(bind->clip, time), bones, count, palette,
                               scale_scratch);
}

uint32_t NuAnimPCBindWeights(const NUANIMPCBIND_s *bind, uint32_t layer, float time, float *out, uint32_t capacity)
{
    if (layer >= bind->layer_count || !out) {
        return 0;
    }
    uint32_t count = bind->layer_shapes[layer] < capacity ? bind->layer_shapes[layer] : capacity;
    uint32_t source = bind->layer_of[layer];
    uint32_t moved = source == NUCOREPC_NONE ? 0 : NuAnimPCClipLayerWeightCount(bind->clip, source);
    for (uint32_t i = 0; i < count; i++) {
        out[i] = i < moved ? NuAnimPCClipLayerWeight(bind->clip, source, i, time) : 0;
    }
    return count;
}
