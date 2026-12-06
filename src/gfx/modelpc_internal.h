/* The PC model's renderer copy (gfx/modelpc.h), shared by its game-thread half (modelpc_host.c, in the game
   library) and its render-thread half (modelpc.c): the parts' formats, their staging bytes until uploaded, their GL
   objects' names after. */
#ifndef NW_GFX_MODELPC_INTERNAL_H
#define NW_GFX_MODELPC_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "gfx/modelpc.h"

/* A vertex's shape deltas: its run in the part's deltas (first, count), a stream the renderer makes. */
enum { MODELPC_STREAM_RUNS = 3, MODELPC_STREAMS };

typedef struct ModelPart {
    NUGSCNPCELEMENT_s elements[NUHGOBJPC_USES];
    uint32_t element_count, stride[3];
    uint32_t vertices, indices;
    uint32_t deltas; /* rows of four floats: the position's delta and its shape within the layer */
    uint8_t index_size;
    bool skinned;
    float box[6]; /* the file's: a skinned part's in the model's bind pose, a rigid one's in its joint's space */
    /* into the model's staging bytes until uploaded */
    size_t stream[MODELPC_STREAMS], index, delta;
    unsigned int vao, vbo[MODELPC_STREAMS], ibo, delta_buffer, delta_texture;
} ModelPart;

struct NwGpuModelPC {
    const NUHGOBJPC_s *source; /* game thread: the model it was made of, there as long as the game's object is */
    ModelPart *parts;
    uint32_t part_count;
    uint8_t *staging;
    bool uploaded;
    /* ENVM: the model's own environment cubemap, its texture's row (data into the staging until uploaded) */
    bool has_environment;
    NUGSCNPCTEXTURE_s environment_row;
    size_t environment_at;
    float environment_strength, environment_yaw;
    unsigned int environment; /* GL, once uploaded */
};

#endif
