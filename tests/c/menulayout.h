#ifndef NUWORLD_TESTS_MENULAYOUT_H
#define NUWORLD_TESTS_MENULAYOUT_H

#include <stdio.h>

#include <SDL3/SDL.h>

#include "menus/menu.h"
#include "menus/paint.h"

static bool layout_crosses(const NwPaintItem *a, const NwPaintItem *b)
{
    const float e = 0.01f;
    return a->x + a->w > b->x + e && b->x + b->w > a->x + e && a->y + a->h > b->y + e && b->y + b->h > a->y + e;
}

static bool layout_inside(const NwPaintItem *a, const NwPaintItem *b)
{
    const float e = 0.01f;
    return a->x > b->x - e && a->y > b->y - e && a->x + a->w < b->x + b->w + e && a->y + a->h < b->y + b->h + e;
}

static bool layout_version(const NwPaintItem *i)
{
    return i->kind == NW_PAINT_TEXT && i->slot == NW_SLOT(NW_SCREEN_SHARED, NW_SHARED_VERSION, 0);
}

static int layout_wrong(const NwPaint *p, const char *what)
{
    int wrong = p->dropped;
    if (p->dropped) {
        fprintf(stderr, "%s: %d dropped\n", what, p->dropped);
    }
    for (int k = 0; k < p->n; k++) {
        const NwPaintItem *i = &p->item[k];
        bool behind = i->kind == NW_PAINT_RECT && (i->layer == NW_LAYER_BACK || i->w >= p->width);
        if (!behind && (i->x < p->left - 0.01f || i->x + i->w > p->right + 0.01f || i->y < 0.0f ||
                        i->y + i->h > NW_PAINT_HEIGHT)) {
            fprintf(stderr, "%s: slot %08x \"%s\" is outside: %.1f %.1f %.1f %.1f\n", what, (unsigned)i->slot, i->text,
                    i->x, i->y, i->w, i->h);
            wrong++;
        }
        if (i->kind == NW_PAINT_RECT && i->layer == NW_LAYER_PLATE && i->slot >> 24 != NW_SCREEN_SHARED &&
            i->y + i->h > 648.0f) {
            fprintf(stderr, "%s: slot %08x ends at %.1f\n", what, (unsigned)i->slot, i->y + i->h);
            wrong++;
        }
        for (int j = 0; j < p->n; j++) {
            const NwPaintItem *o = &p->item[j];
            if (o->kind != NW_PAINT_RECT || o->layer != NW_LAYER_ON || o->over != i->over) {
                continue;
            }
            bool own = i->kind == NW_PAINT_MODEL && o->slot == i->slot;
            if (i->kind != NW_PAINT_RECT && (own || layout_crosses(i, o)) && !layout_inside(i, o)) {
                fprintf(stderr, "%s: slot %08x \"%s\" leaves its socket\n", what, (unsigned)i->slot, i->text);
                wrong++;
            }
        }
        for (int j = 0; j < k; j++) {
            const NwPaintItem *o = &p->item[j];
            if (o->over && !i->over) {
                fprintf(stderr, "%s: slot %08x comes after what covers it\n", what, (unsigned)i->slot);
                wrong++;
            }
            if (o->kind == i->kind && o->slot == i->slot) {
                fprintf(stderr, "%s: slot %08x twice\n", what, (unsigned)i->slot);
                wrong++;
            }
            const NwPaintItem *version = layout_version(i) ? i : layout_version(o) ? o : NULL;
            const NwPaintItem *plate = version == i ? o : i;
            if (version && plate->kind == NW_PAINT_RECT && plate->layer != NW_LAYER_BACK && !plate->over &&
                layout_crosses(version, plate)) {
                fprintf(stderr, "%s: slot %08x touches the version line\n", what, (unsigned)plate->slot);
                wrong++;
            }
            if (i->kind != NW_PAINT_RECT && o->kind != NW_PAINT_RECT && i->over == o->over && layout_crosses(i, o)) {
                fprintf(stderr, "%s: slots %08x \"%s\" and %08x \"%s\" overlap\n", what, (unsigned)i->slot, i->text,
                        (unsigned)o->slot, o->text);
                wrong++;
            }
        }
        if (i->kind != NW_PAINT_TEXT) {
            continue;
        }
        bool small = i->size < 0.22f * 90.0f - 0.001f, tight = i->size < 0.22f * 90.0f + 0.001f && i->narrow < 0.721f;
        if (small || tight || !i->text[0] || SDL_strlen(i->text) + 1 >= sizeof(i->text)) {
            fprintf(stderr, "%s: \"%s\" does not fit: size %.2f, narrow %.2f\n", what, i->text, i->size, i->narrow);
            wrong++;
        }
    }
    return wrong;
}

#endif
