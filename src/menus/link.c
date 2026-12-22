#include "menus/link.h"

#include <SDL3/SDL.h>

static struct {
    SDL_SpinLock lock;
    bool open;
    uint64_t asked, taken, done;
    NwLinkChange change[NW_LINK_CHANGES];
    NwSettings s;
    NwMenuFacts f;
} nw_link;

bool nw_link_take(NwLinkChange *c)
{
    SDL_LockSpinlock(&nw_link.lock);
    const bool more = nw_link.taken < nw_link.asked;
    if (more) {
        *c = nw_link.change[nw_link.taken++ % NW_LINK_CHANGES];
    }
    SDL_UnlockSpinlock(&nw_link.lock);
    return more;
}

void nw_link_publish(const NwSettings *s, const NwMenuFacts *f)
{
    SDL_LockSpinlock(&nw_link.lock);
    nw_link.s = *s;
    nw_link.f = *f;
    nw_link.done = nw_link.taken;
    SDL_UnlockSpinlock(&nw_link.lock);
}

bool nw_link_open(void)
{
    SDL_LockSpinlock(&nw_link.lock);
    const bool open = nw_link.open;
    SDL_UnlockSpinlock(&nw_link.lock);
    return open;
}

void nw_link_view(NwMenuView *v)
{
    NwLinkChange own[NW_LINK_CHANGES];
    int n = 0;
    SDL_LockSpinlock(&nw_link.lock);
    v->s = nw_link.s;
    v->f = nw_link.f;
    for (uint64_t i = nw_link.done; i < nw_link.asked; i++) {
        own[n++] = nw_link.change[i % NW_LINK_CHANGES];
    }
    SDL_UnlockSpinlock(&nw_link.lock);
    for (int i = 0; i < n; i++) {
        nw_row_set(nw_row(own[i].row), v, &v->s, own[i].value);
    }
}

bool nw_link_ask(int row, int value)
{
    SDL_LockSpinlock(&nw_link.lock);
    const bool room = nw_link.asked - nw_link.done < NW_LINK_CHANGES;
    if (room) {
        nw_link.change[nw_link.asked++ % NW_LINK_CHANGES] = (NwLinkChange){ row, value };
    }
    SDL_UnlockSpinlock(&nw_link.lock);
    return room;
}

void nw_link_set_open(bool open)
{
    SDL_LockSpinlock(&nw_link.lock);
    nw_link.open = open;
    SDL_UnlockSpinlock(&nw_link.lock);
}
