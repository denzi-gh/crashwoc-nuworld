/* The PC scene's renderer copy, game thread (gfx/scenepc.h): made from the loaded scene when the level loads, its
   tables read by the game's recording (scenepc_rec.c); the render thread uploads it (scenepc.c). No GL here. */
#include "gfx/scenepc.h"
#include "gfx/scenepc_internal.h"

#include <string.h>

#include <SDL3/SDL.h>

#include "port/nucorepc/nucorepc.h"

/* --- Game thread: the renderer's copy -------------------------------------------------------------------------------- */

void nw_scenepc_free_staging(NwGpuScenePC *s)
{
    for (uint32_t f = 0; f < s->format_count; f++) {
        SDL_free(s->formats[f].stream[0]);
        SDL_free(s->formats[f].stream[1]);
        s->formats[f].stream[0] = s->formats[f].stream[1] = NULL;
    }
    SDL_free(s->indices);
    SDL_free(s->texels);
    SDL_free(s->sprite_vertices);
    s->indices = NULL;
    s->texels = NULL;
    s->sprite_vertices = NULL;
}

void nw_scenepc_free_host(NwGpuScenePC *s)
{
    nw_scenepc_free_staging(s);
    SDL_free(s->meshes);
    SDL_free(s->materials);
    SDL_free(s->textures);
    SDL_free(s->formats);
    SDL_free(s->objects);
    SDL_free(s->sets);
    for (uint32_t k = 0; k < s->sorted_count; k++) {
        SDL_free(s->sorted[k].indices);
        SDL_free(s->sorted[k].centres);
    }
    SDL_free(s->sorted);
    SDL_free(s->tids);
    SDL_free(s->probes);
    SDL_free(s);
}

static bool copy_tables(NwGpuScenePC *s, const NUGSCNPC_s *pc)
{
    s->linear_colour = pc->colour == NUGSCNPC_COLOUR_LINEAR;
    s->converted = pc->origin == NUGSCNPC_ORIGIN_CONVERTED;
    s->environment_texture = pc->has_environment ? pc->environment_texture : NUGSCNPC_NONE;
    s->environment_strength = pc->environment_strength;
    s->environment_yaw = pc->environment_yaw;
    s->probe_count = pc->probe_count;
    if (pc->probe_count) {
        s->probes = SDL_malloc((size_t)pc->probe_count*sizeof(*s->probes));
        if (!s->probes) return false;
        memcpy(s->probes,pc->probes,(size_t)pc->probe_count*sizeof(*s->probes));
        /* Names belong to the reader's arena; GPU draws need only numeric fields. */
        for (uint32_t i=0;i<pc->probe_count;i++) s->probes[i].name=NULL;
    }
    s->mesh_count = pc->mesh_count;
    s->material_count = pc->material_count;
    s->texture_count = pc->texture_count;
    s->format_count = pc->format_count;
    s->object_count = pc->object_count;
    s->set_count = pc->sprite_set_count;
    s->sets = SDL_calloc(pc->sprite_set_count + 1, sizeof(*s->sets));
    s->meshes = SDL_calloc(pc->mesh_count + 1, sizeof(*s->meshes));
    s->materials = SDL_calloc(pc->material_count + 1, sizeof(*s->materials));
    s->textures = SDL_calloc(pc->texture_count + 1, sizeof(*s->textures));
    s->formats = SDL_calloc(pc->format_count + 1, sizeof(*s->formats));
    s->objects = SDL_calloc(pc->object_count + 1, sizeof(*s->objects));
    if (!s->meshes || !s->materials || !s->textures || !s->formats || !s->objects || !s->sets) {
        return false;
    }
    for (uint32_t k = 0; k < pc->material_count; k++) {
        const NUGSCNPCMATERIAL_s *m = &pc->materials[k];
        s->materials[k] = (Material){ m->tex[NUGSCNPC_TEX_BASE], m->shading, m->filter, m->mip, m->lod,
                                      { m->wrap[0], m->wrap[1] }, m->lod_base, m->lod_scale, { 0.0f, 0.0f },
                                      { m->tex[NUGSCNPC_TEX_NORMAL], m->tex[NUGSCNPC_TEX_EMISSIVE],
                                        m->tex[NUGSCNPC_TEX_ORM] },
                                      { m->emissive[0], m->emissive[1], m->emissive[2] },
                                      false, 0, 0, NUGSCNPC_NONE, NUGSCNPC_NONE, { 0 } };
        s->materials[k].physical = m->physical;
        s->materials[k].roughness = m->roughness;
        s->materials[k].metallic = m->metallic;
        s->materials[k].flow_map = m->flow_map;
        s->materials[k].reflection_map = m->reflection_map;
        memcpy(s->materials[k].water, m->water, sizeof(m->water));
        for (int a = 0; a < 2; a++) {
            s->materials[k].flow[a] = m->uv_mode[a] == 2 ? m->uv_s[a] * 60.0f : 0.0f;
        }
    }
    for (uint32_t k = 0; k < pc->object_count; k++) {
        s->objects[k][0] = pc->objects[k].first_mesh;
        s->objects[k][1] = pc->objects[k].meshes;
        s->objects[k][2] = pc->objects[k].first_set;
        s->objects[k][3] = pc->objects[k].sets;
    }
    for (uint32_t f = 0; f < pc->format_count; f++) {
        const NUGSCNPCFORMAT_s *src = &pc->formats[f];
        Format *dst = &s->formats[f];
        dst->element_count = SDL_min(src->element_count, (uint32_t)NUGSCNPC_USES);
        memcpy(dst->elements, src->elements, dst->element_count * sizeof(*dst->elements));
        dst->stride[0] = src->stride[0];
        dst->stride[1] = src->stride[1];
    }
    return true;
}

/* Each sprite a quad of four corners, its two triangles' indices after the meshes'. */
static bool copy_sprites(NwGpuScenePC *s, const NUGSCNPC_s *pc, uint32_t at)
{
    s->sprite_vertex_count = pc->sprite_count * 4;
    s->sprite_vertices = SDL_malloc((size_t)s->sprite_vertex_count * sizeof(SpriteVertex) + 1);
    if (!s->sprite_vertices) {
        return false;
    }
    static const uint32_t quad[6] = { 0, 1, 2, 1, 3, 2 };
    for (uint32_t k = 0; k < pc->sprite_set_count; k++) {
        const NUGSCNPCSPRITESET_s *set = &pc->sprite_sets[k];
        s->sets[k] = (SpriteSet){ set->material, at, set->count * 6, set->mode };
        for (uint32_t i = 0; i < set->count; i++) {
            const NUGSCNPCSPRITE_s *sp = &pc->sprites[set->first + i];
            uint32_t v = (set->first + i) * 4;
            for (uint32_t c = 0; c < 4; c++) {
                SpriteVertex *out = &s->sprite_vertices[v + c];
                *out = (SpriteVertex){ { sp->pos[0], sp->pos[1], sp->pos[2] }, { (float)(c & 1), (float)(c >> 1) },
                                       { sp->size[0], sp->size[1] },
                                       { sp->colour[0], sp->colour[1], sp->colour[2], sp->colour[3] } };
            }
            for (uint32_t q = 0; q < 6; q++) {
                s->indices[at + q] = v + quad[q];
            }
            at += 6;
        }
    }
    return true;
}

/* A sorted mesh's triangles and their centres, from its positions (f32 x 3; a mesh of other positions draws as it is
   written). Its indices are already in s->indices, its vertices in the format's staging. */
static bool keep_sorted(NwGpuScenePC *s, Mesh *mesh, const Format *fmt)
{
    const NUGSCNPCELEMENT_s *pos = NULL;
    for (uint32_t e = 0; e < fmt->element_count; e++) {
        if (fmt->elements[e].use == NUGSCNPC_USE_POSITION && fmt->elements[e].type == NUGSCNPC_F32X3) {
            pos = &fmt->elements[e];
        }
    }
    uint32_t triangles = mesh->indices / 3;
    if (!pos || !triangles) {
        return true;
    }
    if (!(s->sorted_count & (s->sorted_count + 1))) {
        /* grows at 1, 3, 7, ... rows: the next power of two */
        Sorted *grown = SDL_realloc(s->sorted, ((size_t)s->sorted_count * 2 + 2) * sizeof(*grown));
        if (!grown) {
            return false;
        }
        s->sorted = grown;
    }
    Sorted *row = &s->sorted[s->sorted_count];
    *row = (Sorted){ SDL_malloc((size_t)mesh->indices * sizeof(uint32_t)),
                     SDL_malloc((size_t)triangles * sizeof(*row->centres)), triangles };
    if (!row->indices || !row->centres) {
        SDL_free(row->indices);
        SDL_free(row->centres);
        return false;
    }
    memcpy(row->indices, s->indices + mesh->first_index, (size_t)mesh->indices * sizeof(uint32_t));
    const uint8_t *stream = fmt->stream[pos->stream];
    uint32_t stride = fmt->stride[pos->stream];
    for (uint32_t t = 0; t < triangles; t++) {
        float sum[3] = { 0.0f, 0.0f, 0.0f };
        for (int k = 0; k < 3; k++) {
            float p[3];
            memcpy(p, stream + (size_t)row->indices[t * 3 + k] * stride + pos->offset, sizeof(p));
            for (int a = 0; a < 3; a++) {
                sum[a] += p[a];
            }
        }
        for (int a = 0; a < 3; a++) {
            row->centres[t][a] = sum[a] / 3.0f;
        }
    }
    mesh->sorted = (int32_t)s->sorted_count++;
    return true;
}

/* The vertices of each format one after the other, the indices made 32-bit and moved to them: one vertex array per
   format draws every mesh of it. */
static bool copy_geometry(NwGpuScenePC *s, const NUGSCNPC_s *pc)
{
    for (uint32_t m = 0; m < pc->mesh_count; m++) {
        s->formats[pc->meshes[m].format].vertices += pc->meshes[m].vertices;
        s->index_count += pc->meshes[m].indices;
    }
    s->index_count += pc->sprite_count * 6;
    for (uint32_t f = 0; f < s->format_count; f++) {
        Format *fmt = &s->formats[f];
        for (int k = 0; k < 2; k++) {
            fmt->stream[k] = fmt->stride[k] ? SDL_malloc((size_t)fmt->vertices * fmt->stride[k] + 1) : NULL;
            if (fmt->stride[k] && !fmt->stream[k]) {
                return false;
            }
        }
        fmt->vertices = 0; /* counted again as the meshes go in */
    }
    s->indices = SDL_malloc((size_t)s->index_count * sizeof(uint32_t) + 4);
    if (!s->indices) {
        return false;
    }
    uint32_t at = 0;
    for (uint32_t m = 0; m < pc->mesh_count; m++) {
        const NUGSCNPCMESH_s *src = &pc->meshes[m];
        Format *fmt = &s->formats[src->format];
        uint32_t base = fmt->vertices;
        for (int k = 0; k < 2; k++) {
            if (fmt->stride[k] && src->stream[k]) {
                memcpy(fmt->stream[k] + (size_t)base * fmt->stride[k], src->stream[k],
                       (size_t)src->vertices * fmt->stride[k]);
            }
        }
        const uint8_t *idx = src->index_data;
        for (uint32_t i = 0; i < src->indices; i++) {
            uint32_t v = src->index_size == 2 ? NuCorePCRead16(idx + 2 * i) : NuCorePCRead32(idx + 4 * i);
            s->indices[at + i] = base + v;
        }
        s->meshes[m] = (Mesh){ src->format, src->material, at, src->indices, src->flags, -1, { 0 } };
        memcpy(s->meshes[m].box, src->box, sizeof(src->box));
        if ((src->flags & NUGSCNPC_MESH_SORTED) && !keep_sorted(s, &s->meshes[m], fmt)) {
            return false;
        }
        at += src->indices;
        fmt->vertices += src->vertices;
    }
    return copy_sprites(s, pc, at);
}

static bool copy_textures(NwGpuScenePC *s, const NUGSCNPC_s *pc)
{
    size_t total = 0;
    for (uint32_t k = 0; k < pc->texture_count; k++) {
        total += pc->textures[k].size;
    }
    s->texels = SDL_malloc(total + 1);
    if (!s->texels) {
        return false;
    }
    uint32_t at = 0;
    for (uint32_t k = 0; k < pc->texture_count; k++) {
        const NUGSCNPCTEXTURE_s *t = &pc->textures[k];
        memcpy(s->texels + at, t->data, t->size);
        s->textures[k] = (Texture){ t->width, t->height, t->levels, t->format, t->flags, t->alpha_scale, at, t->size, 0 };
        at += t->size;
    }
    return true;
}

NwGpuScenePC *nw_scenepc_create(const NUGSCNPC_s *pc, const int *tids)
{
    NwGpuScenePC *s = SDL_calloc(1, sizeof(*s));
    if (s && tids && pc->texture_count) {
        s->tids = SDL_malloc((size_t)pc->texture_count * sizeof(int));
        if (!s->tids) {
            nw_scenepc_free_host(s);
            return NULL;
        }
        memcpy(s->tids, tids, (size_t)pc->texture_count * sizeof(int));
    }
    if (s && copy_tables(s, pc) && copy_geometry(s, pc) && copy_textures(s, pc)) {
        return s;
    }
    if (s) {
        nw_scenepc_free_host(s);
    }
    return NULL;
}

bool nw_scenepc_object_parts(const NwGpuScenePC *s, uint32_t object, uint32_t parts[4])
{
    if (object >= s->object_count) {
        return false;
    }
    memcpy(parts, s->objects[object], sizeof(s->objects[object]));
    return true;
}

uint32_t nw_scenepc_mesh_count(const NwGpuScenePC *s)
{
    return s->mesh_count;
}

uint32_t nw_scenepc_material_count(const NwGpuScenePC *s)
{
    return s->material_count;
}

void nw_scenepc_part_info(const NwGpuScenePC *s, uint32_t part, uint32_t *material, uint32_t *triangles)
{
    if (part < s->mesh_count) {
        *material = s->meshes[part].material;
        *triangles = s->meshes[part].indices / 3;
    } else {
        *material = s->sets[part - s->mesh_count].material;
        *triangles = s->sets[part - s->mesh_count].indices / 3;
    }
}

uint32_t nw_scenepc_texture_of(const NwGpuScenePC *s, uint32_t material, int tid)
{
    if (!s->tids || material >= s->material_count) {
        return 0;
    }
    uint32_t own = s->materials[material].texture;
    if (own < s->texture_count && s->tids[own] == tid) {
        return 0;
    }
    for (uint32_t k = 0; k < s->texture_count; k++) {
        if (s->tids[k] == tid) {
            return k + 1;
        }
    }
    return 0;
}
