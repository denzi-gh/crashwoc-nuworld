#include "frontend/menulink.h"

#include <SDL3/SDL.h>

#include "frontend/video.h"
#include "menus/link.h"

#define NW_MENULINK_SETTLE_MS 500

static struct {
    NwSettings *settings, held;
    bool play, waits[NW_ROW_COUNT];
    uint64_t since[NW_ROW_COUNT];
    NwMenuView view;
} nw_menulink;

static void nw_menulink_copy(const NwRow *r, NwSettings *to, const NwSettings *from)
{
    SDL_memcpy((char *)to + r->field, (const char *)from + r->field, r->size);
}

static void nw_menulink_facts(bool sizes)
{
    NwMenuFacts *f = &nw_menulink.view.f;
    const NwMovement custom = f->custom;
    *f = *nw_video_facts(nw_menulink.view.s.window, sizes);
    f->play = nw_menulink.play;
    f->custom = custom;
}

static void nw_menulink_keep_custom(void)
{
    if (nw_movement_profile(&nw_menulink.settings->movement) == NW_MOVEMENT_PROFILE_CUSTOM) {
        nw_menulink.view.f.custom = nw_menulink.settings->movement;
    }
}

static void nw_menulink_take(uint64_t ms)
{
    NwMenuView *v = &nw_menulink.view;
    NwLinkChange c;
    while (nw_link_take(&c)) {
        const NwRow *r = nw_row(c.row);
        if (!nw_row_set(r, v, &v->s, c.value)) {
            continue;
        }
        if (r->when == NW_WHEN_SETTLED) {
            nw_menulink_copy(r, &nw_menulink.held, &v->s);
            nw_menulink.waits[r->id] = true;
            nw_menulink.since[r->id] = ms;
        } else {
            nw_menulink_copy(r, nw_menulink.settings, &v->s);
        }
    }
}

static void nw_menulink_settle(uint64_t ms, bool now)
{
    for (int i = 0; i < NW_ROW_COUNT; i++) {
        if (nw_menulink.waits[i] && (now || ms - nw_menulink.since[i] >= NW_MENULINK_SETTLE_MS)) {
            nw_menulink.waits[i] = false;
            nw_menulink_copy(nw_row(i), nw_menulink.settings, &nw_menulink.held);
        }
    }
}

static void nw_menulink_look(void)
{
    nw_menulink.view.s = *nw_menulink.settings;
    for (int i = 0; i < NW_ROW_COUNT; i++) {
        if (nw_menulink.waits[i]) {
            nw_menulink_copy(nw_row(i), &nw_menulink.view.s, &nw_menulink.held);
        }
    }
    nw_menulink_keep_custom();
}

void nw_menulink_start(NwSettings *s, bool play)
{
    SDL_zero(nw_menulink);
    nw_menulink.settings = s;
    nw_menulink.play = play;
    nw_menulink_look();
    nw_menulink_facts(true);
    nw_link_publish(&nw_menulink.view.s, &nw_menulink.view.f);
}

void nw_menulink_frame(uint64_t ms)
{
    nw_menulink_look();
    nw_menulink_take(ms);
    nw_menulink_settle(ms, false);
    nw_menulink_facts(nw_link_open());
    nw_link_publish(&nw_menulink.view.s, &nw_menulink.view.f);
}

void nw_menulink_finish(void)
{
    nw_menulink_look();
    nw_menulink_take(0);
    nw_menulink_settle(0, true);
}
