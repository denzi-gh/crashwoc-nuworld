/* A bounding volume hierarchy of boxes (road B, docs/formats/ter.md): built once a level, asked many times a frame
   which boxes a query box touches. Top down, split at the median of the longest axis of the centres, a few boxes a
   leaf; queried with an explicit stack. The answer is the indices of overlapping boxes, in input order. */
#include <stdlib.h>

#include "port/terrainpc/nuterrpc.h"

#define LEAF_ITEMS 4
#define STACK_DEPTH 64

typedef struct Node {
    NUTERRPCBOX_s box;
    uint32_t first; /* a leaf: its first item in order[]; else its left child (the right one follows it) */
    uint32_t count; /* a leaf: its items; else 0 */
} Node;

struct NUTERRPCBVH_s {
    Node *nodes;
    struct Item *items; /* in leaf order */
    uint32_t item_count;
};

typedef struct Item {
    NUTERRPCBOX_s box;
    uint32_t index;
    float key;
} Item;

typedef struct Builder {
    Item *items;
    Node *nodes;
    uint32_t used;
} Builder;

static void box_union(NUTERRPCBOX_s *into, const NUTERRPCBOX_s *b)
{
    for (int k = 0; k < 3; k++) {
        into->min[k] = b->min[k] < into->min[k] ? b->min[k] : into->min[k];
        into->max[k] = b->max[k] > into->max[k] ? b->max[k] : into->max[k];
    }
}

static float centre(const NUTERRPCBOX_s *b, int axis)
{
    return b->min[axis] * 0.5f + b->max[axis] * 0.5f;
}

static int by_centre(const void *a, const void *b)
{
    const Item *x = a, *y = b;
    if (x->key != y->key) {
        return x->key < y->key ? -1 : 1;
    }
    return (x->index > y->index) - (x->index < y->index);
}

static int by_index(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

/* The node at index over order[first, first + count). */
static void build_node(Builder *b, uint32_t index, uint32_t first, uint32_t count)
{
    Node *node = &b->nodes[index];
    node->box = b->items[first].box;
    NUTERRPCBOX_s centres = { { centre(&node->box, 0), centre(&node->box, 1), centre(&node->box, 2) },
                              { centre(&node->box, 0), centre(&node->box, 1), centre(&node->box, 2) } };
    for (uint32_t k = 1; k < count; k++) {
        const NUTERRPCBOX_s *box = &b->items[first + k].box;
        box_union(&node->box, box);
        NUTERRPCBOX_s c = { { centre(box, 0), centre(box, 1), centre(box, 2) },
                            { centre(box, 0), centre(box, 1), centre(box, 2) } };
        box_union(&centres, &c);
    }
    if (count <= LEAF_ITEMS) {
        node->first = first;
        node->count = count;
        return;
    }
    int axis = 0;
    for (int k = 1; k < 3; k++) {
        if (centres.max[k] - centres.min[k] > centres.max[axis] - centres.min[axis]) {
            axis = k;
        }
    }
    for (uint32_t k = first; k < first + count; k++) {
        b->items[k].key = centre(&b->items[k].box, axis);
    }
    qsort(b->items + first, count, sizeof(*b->items), by_centre);
    uint32_t left = b->used;
    b->used += 2;
    node->first = left;
    node->count = 0;
    uint32_t half = count / 2;
    build_node(b, left, first, half);
    build_node(b, left + 1, first + half, count - half);
}

NUTERRPCBVH_s *NuTerrPCBvhBuild(const NUTERRPCBOX_s *boxes, uint32_t count)
{
    if (count > UINT32_MAX / 2 || (count && !boxes)) {
        return NULL;
    }
    NUTERRPCBVH_s *bvh = calloc(1, sizeof(*bvh));
    uint32_t max_nodes = count ? 2 * count : 1;
    if (bvh) {
        bvh->nodes = calloc(max_nodes, sizeof(*bvh->nodes));
        bvh->items = calloc(count ? count : 1, sizeof(*bvh->items));
    }
    if (!bvh || !bvh->nodes || !bvh->items) {
        NuTerrPCBvhFree(bvh);
        return NULL;
    }
    bvh->item_count = count;
    for (uint32_t k = 0; k < count; k++) {
        bvh->items[k] = (Item){ .box = boxes[k], .index = k };
    }
    if (count) {
        Builder b = { bvh->items, bvh->nodes, 1 };
        build_node(&b, 0, 0, count);
    }
    return bvh;
}

void NuTerrPCBvhFree(NUTERRPCBVH_s *bvh)
{
    if (bvh) {
        free(bvh->nodes);
        free(bvh->items);
        free(bvh);
    }
}

static bool touches(const NUTERRPCBOX_s *a, const NUTERRPCBOX_s *q)
{
    return a->min[0] <= q->max[0] && a->max[0] >= q->min[0] && a->min[1] <= q->max[1] && a->max[1] >= q->min[1] &&
           a->min[2] <= q->max[2] && a->max[2] >= q->min[2];
}

bool NuTerrPCBvhQuery(const NUTERRPCBVH_s *bvh, const NUTERRPCBOX_s *query, NUTERRPCHITS_s *hits)
{
    hits->count = 0;
    if (!bvh || !bvh->item_count) {
        return true;
    }
    uint32_t stack[STACK_DEPTH];
    int top = 0;
    stack[top++] = 0;
    while (top > 0) {
        const Node *node = &bvh->nodes[stack[--top]];
        if (!touches(&node->box, query)) {
            continue;
        }
        if (node->count) {
            if (hits->count + node->count > hits->capacity) {
                uint32_t capacity = hits->capacity ? hits->capacity * 2 : 64;
                while (capacity < hits->count + node->count) {
                    capacity = capacity > UINT32_MAX / 2 ? UINT32_MAX : capacity * 2;
                }
                uint32_t *grown = realloc(hits->items, capacity * sizeof(*grown));
                if (!grown) {
                    return false;
                }
                hits->items = grown;
                hits->capacity = capacity;
            }
            for (uint32_t k = 0; k < node->count; k++) {
                const Item *item = &bvh->items[node->first + k];
                if (touches(&item->box, query)) {
                    hits->items[hits->count++] = item->index;
                }
            }
            continue;
        }
        if (top + 2 > STACK_DEPTH) {
            return false; /* a tree deeper than 64 levels: 2^64 boxes, never */
        }
        stack[top++] = node->first + 1;
        stack[top++] = node->first;
    }
    if (hits->count > 1) {
        qsort(hits->items, hits->count, sizeof(*hits->items), by_index);
    }
    return true;
}

void NuTerrPCHitsFree(NUTERRPCHITS_s *hits)
{
    free(hits->items);
    hits->items = NULL;
    hits->count = hits->capacity = 0;
}
