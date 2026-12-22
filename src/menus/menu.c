#include "menus/menu.h"

#include <SDL3/SDL.h>

#define NW_REPEAT_FIRST 22
#define NW_REPEAT_NEXT 6

#define NW_BIT_L1 0x0004u
#define NW_BIT_R1 0x0008u
#define NW_BIT_TRIANGLE 0x0010u
#define NW_BIT_CIRCLE 0x0020u
#define NW_BIT_CROSS 0x0040u
#define NW_BIT_SQUARE 0x0080u
#define NW_BIT_START 0x0800u
#define NW_BIT_UP 0x1000u
#define NW_BIT_RIGHT 0x2000u
#define NW_BIT_DOWN 0x4000u
#define NW_BIT_LEFT 0x8000u

#define NW_SCREEN_POINTER(id, name) &nw_screen_##name,
static const NwScreen *const nw_screens[NW_SCREEN_COUNT] = { NW_SCREENS(NW_SCREEN_POINTER) };
#undef NW_SCREEN_POINTER

static uint8_t nw_menu_directions(uint16_t bits)
{
    uint32_t d = (bits & NW_BIT_UP ? NW_KEY_UP : 0) | (bits & NW_BIT_DOWN ? NW_KEY_DOWN : 0) |
                 (bits & NW_BIT_LEFT ? NW_KEY_LEFT : 0) | (bits & NW_BIT_RIGHT ? NW_KEY_RIGHT : 0);
    return (uint8_t)d;
}

static uint8_t nw_menu_one_direction(uint8_t d)
{
    uint32_t y = d & (NW_KEY_UP | NW_KEY_DOWN), x = d & (NW_KEY_LEFT | NW_KEY_RIGHT);
    y = y == (NW_KEY_UP | NW_KEY_DOWN) ? 0 : y;
    x = x == (NW_KEY_LEFT | NW_KEY_RIGHT) ? 0 : x;
    return (uint8_t)(y ? y : x);
}

static uint32_t nw_menu_button(uint16_t pressed, bool fresh)
{
    static const struct {
        uint16_t bit;
        uint16_t key;
        bool acts;
    } buttons[] = {
        { NW_BIT_START, NW_KEY_START, true },   { NW_BIT_CROSS, NW_KEY_OK, true },
        { NW_BIT_TRIANGLE, NW_KEY_BACK, true }, { NW_BIT_L1, NW_KEY_PREV, false },
        { NW_BIT_R1, NW_KEY_NEXT, false },      { NW_BIT_SQUARE, NW_KEY_EXTRA, false },
        { NW_BIT_CIRCLE, NW_KEY_OTHER, false },
    };
    for (size_t i = 0; i < SDL_arraysize(buttons); i++) {
        if ((pressed & buttons[i].bit) && !(fresh && buttons[i].acts)) {
            return buttons[i].key;
        }
    }
    return 0;
}

uint32_t nw_menu_key(NwMenu *m, uint16_t held, uint16_t pressed)
{
    bool fresh = m->fresh;
    m->fresh = false;
    uint8_t down = nw_menu_directions(held | pressed), new = nw_menu_directions(pressed);
    if (fresh) {
        m->stale = down & (uint8_t)~new;
        m->held = 0;
    }
    m->stale &= down;
    uint8_t one = nw_menu_one_direction(down);
    bool repeat = false;
    if (one != m->held || (one & new)) {
        m->held = one;
        m->wait = NW_REPEAT_FIRST;
    } else if (one && --m->wait == 0) {
        m->wait = NW_REPEAT_NEXT;
        repeat = !(one & m->stale);
    }
    if (one & new) {
        return one;
    }
    uint32_t button = nw_menu_button(pressed, fresh);
    return button ? button : repeat ? one : 0;
}

static void nw_menu_push(NwMenu *m, const NwMenuIn *in, int screen, int arg)
{
    NwMenuSlot *slot = &m->slot[m->depth++];
    SDL_zerop(slot);
    slot->screen = screen;
    nw_screens[screen]->open(slot->state, in, arg);
    m->fresh = true;
}

static void nw_menu_pop(NwMenu *m, const NwMenuIn *in, NwMenuOut *out)
{
    if (m->depth == 1) {
        out->act = NW_ACT_RESUME;
        return;
    }
    NwMenuSlot *top = &m->slot[m->depth - 1], *below = top - 1;
    if (nw_screens[below->screen]->back) {
        nw_screens[below->screen]->back(below->state, in, top->screen, out->result, out);
    }
    if (out->act == NW_ACT_NONE) {
        m->depth--;
        m->fresh = true;
    }
}

void nw_menu_open(NwMenu *m, const NwMenuIn *in, int screen, int arg)
{
    nw_menu_close(m);
    nw_menu_push(m, in, screen, arg);
}

void nw_menu_close(NwMenu *m)
{
    SDL_zerop(m);
}

bool nw_menu_is_open(const NwMenu *m)
{
    return m->depth > 0;
}

int nw_menu_top(const NwMenu *m)
{
    return m->depth ? m->slot[m->depth - 1].screen : NW_SCREEN_NONE;
}

void nw_menu_step(NwMenu *m, const NwMenuIn *in, uint16_t held, uint16_t pressed, NwMenuOut *out)
{
    *out = (NwMenuOut){ .push = NW_SCREEN_NONE };
    if (!m->depth || m->done) {
        return;
    }
    uint32_t key = nw_menu_key(m, held, pressed);
    if (key == NW_KEY_START && m->depth > 1) {
        out->act = NW_ACT_RESUME;
        out->sound = NW_SOUND_BACK;
    } else {
        NwMenuSlot *top = &m->slot[m->depth - 1];
        nw_screens[top->screen]->step(top->state, in, key == NW_KEY_START ? NW_KEY_BACK : key, out);
        if (out->push != NW_SCREEN_NONE && m->depth < NW_MENU_DEPTH) {
            nw_menu_push(m, in, out->push, out->push_arg);
        } else if (out->push != NW_SCREEN_NONE) {
            out->sound = NW_SOUND_NONE;
        } else if (out->pop) {
            nw_menu_pop(m, in, out);
        }
    }
    m->done = out->act != NW_ACT_NONE;
}

void nw_menu_draw(const NwMenu *m, const NwMenuIn *in, NwPaint *p)
{
    nw_paint_begin(p, in->width, in->measure);
    int first = SDL_max(m->depth - 1, 0);
    while (first > 0 && nw_screens[m->slot[first].screen]->over) {
        first--;
    }
    for (int i = first; i < m->depth; i++) {
        p->over = i > first;
        p->covered = i < m->depth - 1;
        nw_screens[m->slot[i].screen]->draw(m->slot[i].state, in, p);
        if (!p->over && in->version) {
            nw_paint_text(p, NW_SLOT(NW_SCREEN_SHARED, NW_SHARED_VERSION, 0), NW_TONE_DIM, NW_ALIGN_LEFT, 22.0f,
                          p->left + p->margin, 44.0f, p->right - p->left - p->margin * 2.0f, in->version, true);
        }
    }
}

float nw_menu_text(NwPaint *p, const NwMenuIn *in, uint32_t slot, NwTone tone, NwPaintAlign align, float size,
                   float x, float y, float room, const NwText *text)
{
    if (text->word == NW_WORD_COUNT) {
        const char *s = *(const char *const *)((const char *)in->game + text->game);
        return nw_paint_text(p, slot, tone, align, size, x, y, room, s, true);
    }
    char s[sizeof(((NwPaintItem *)0)->text)];
    SDL_snprintf(s, sizeof(s), nw_word(text->word, in->language), in->desktop);
    return nw_paint_text(p, slot, tone, align, size, x, y, room, s, false);
}
