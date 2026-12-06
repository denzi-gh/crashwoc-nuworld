/* The PC models' renderer, game thread (gfx/modelpc.h): the copy of a model's parts the render thread uploads. The
   vertex streams and the indices are the file's bytes as they are; only the shapes' deltas are laid out anew, each
   vertex's together in shape order, as the vertex shader adds them. */
#include "gfx/modelpc.h"
#include "gfx/modelpc_internal.h"

#include <SDL3/SDL.h>

typedef struct Staging {
    uint8_t *bytes;
    size_t size, cap;
    bool failed;
} Staging;

/* Where n bytes went in the staging (a multiple of 16); bytes NULL: zeroes. */
static size_t put(Staging *s, const void *bytes, size_t n)
{
    size_t at = (s->size + 15) & ~(size_t)15;
    if (at + n > s->cap) {
        size_t cap = SDL_max(s->cap * 2, at + n + 4096);
        uint8_t *grown = SDL_realloc(s->bytes, cap);
        if (!grown) {
            s->failed = true;
            return 0;
        }
        s->bytes = grown;
        s->cap = cap;
    }
    if (bytes) {
        SDL_memcpy(s->bytes + at, bytes, n);
    } else {
        SDL_memset(s->bytes + at, 0, n);
    }
    s->size = at + n;
    return at;
}

/* The deltas of part's vertices in its layer's shapes: a run per vertex, the rows of a run in shape order. */
static void shapes(const NUHGOBJPC_s *pc, uint32_t part, ModelPart *out, Staging *s)
{
    const NUHGOBJPCPART_s *p = &pc->parts[part];
    const NUHGOBJPCLAYER_s *layer = &pc->layers[p->layer];
    uint32_t total = 0;
    for (uint32_t k = 0; k < layer->shapes; k++) {
        const NUHGOBJPCSHAPE_s *shape = &pc->shapes[layer->first_shape + k];
        for (uint32_t r = 0; r < shape->range_count; r++) {
            total += shape->ranges[r].part == part ? shape->ranges[r].delta_count : 0;
        }
    }
    if (!total) {
        return;
    }
    size_t runs_at = put(s, NULL, (size_t)p->vertices * 2 * sizeof(uint32_t));
    size_t deltas_at = put(s, NULL, (size_t)total * 4 * sizeof(float));
    uint32_t *filled = SDL_calloc(p->vertices, sizeof(*filled));
    if (s->failed || !filled) {
        s->failed = true;
        SDL_free(filled);
        return;
    }
    uint32_t(*runs)[2] = (void *)(s->bytes + runs_at);
    float(*deltas)[4] = (void *)(s->bytes + deltas_at);
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t k = 0; k < layer->shapes; k++) {
            const NUHGOBJPCSHAPE_s *shape = &pc->shapes[layer->first_shape + k];
            for (uint32_t r = 0; r < shape->range_count; r++) {
                const NUHGOBJPCRANGE_s *range = &shape->ranges[r];
                for (uint32_t d = 0; range->part == part && d < range->delta_count; d++) {
                    uint32_t v = range->deltas[d].vertex;
                    if (!pass) {
                        runs[v][1]++;
                    } else {
                        float *row = deltas[runs[v][0] + filled[v]++];
                        SDL_memcpy(row, range->deltas[d].position, 3 * sizeof(float));
                        row[3] = (float)k;
                    }
                }
            }
        }
        for (uint32_t v = 0, at = 0; !pass && v < p->vertices; v++) {
            runs[v][0] = at;
            at += runs[v][1];
        }
    }
    SDL_free(filled);
    out->stream[MODELPC_STREAM_RUNS] = runs_at;
    out->delta = deltas_at;
    out->deltas = total;
}

NwGpuModelPC *nw_modelpc_create(const NUHGOBJPC_s *pc)
{
    NwGpuModelPC *model = SDL_calloc(1, sizeof(*model));
    Staging s = { 0 };
    if (model) {
        model->parts = SDL_calloc(pc->part_count ? pc->part_count : 1, sizeof(*model->parts));
    }
    if (!model || !model->parts) {
        SDL_free(model);
        return NULL;
    }
    model->part_count = pc->part_count;
    for (uint32_t k = 0; k < pc->part_count; k++) {
        const NUHGOBJPCPART_s *p = &pc->parts[k];
        const NUHGOBJPCFORMAT_s *f = &pc->formats[p->format];
        ModelPart *out = &model->parts[k];
        out->element_count = SDL_min(f->element_count, (uint32_t)SDL_arraysize(out->elements));
        SDL_memcpy(out->elements, f->elements, out->element_count * sizeof(out->elements[0]));
        out->vertices = p->vertices;
        out->indices = p->indices;
        out->index_size = p->index_size;
        out->skinned = p->joint == NUHGOBJPC_NONE;
        SDL_memcpy(out->box, p->box, sizeof(out->box));
        for (int i = 0; i < 3; i++) {
            out->stride[i] = p->stream[i] ? f->stride[i] : 0;
            if (out->stride[i]) {
                out->stream[i] = put(&s, p->stream[i], (size_t)p->vertices * f->stride[i]);
            }
        }
        out->index = put(&s, p->index, (size_t)p->indices * p->index_size);
        if (out->skinned && (p->flags & NUHGOBJPC_PART_SHAPES) && pc->layers[p->layer].first_shape != NUHGOBJPC_NONE) {
            shapes(pc, k, out, &s);
        }
    }
    if (pc->has_environment) {
        const NUGSCNPCTEXTURE_s *t = &pc->textures[pc->environment_texture].t;
        model->has_environment = true;
        model->environment_row = *t;
        model->environment_row.data = NULL;
        model->environment_at = put(&s, t->data, t->size);
        model->environment_strength = pc->environment_strength;
        model->environment_yaw = pc->environment_yaw;
    }
    if (s.failed) {
        SDL_free(s.bytes);
        SDL_free(model->parts);
        SDL_free(model);
        return NULL;
    }
    model->staging = s.bytes;
    model->source = pc;
    return model;
}

const NUHGOBJPC_s *nw_modelpc_source(const NwGpuModelPC *model)
{
    return model ? model->source : NULL;
}
