#include "menus/options.h"

#include <SDL3/SDL.h>

#include "menus/rowtext.h"

#define NW_LIST_TOP 186.0f
#define NW_LIST_HIGH 430.0f
#define NW_LIST_ROW 46.0f
#define NW_LIST_SECTION 38.0f
#define NW_LIST_IN 56.0f
#define NW_LIST_MARK 6.0f
#define NW_LIST_MARK_ROOM 16.0f
#define NW_LIST_WUMPA 34.0f
#define NW_LIST_SIZE 28.0f
#define NW_LIST_ARROW 26.0f
#define NW_LIST_GAP 14.0f
#define NW_LIST_BLOCKS 10
#define NW_LIST_NUMBER "400%"
#define NW_TAB_GAPS 8.0f
#define NW_CARD_PAD 24.0f
#define NW_CARD_LINE 26.0f
#define NW_CARD_LINES 9
#define NW_CHIP_HIGH 32.0f
#define NW_CHIP_PAD 8.0f

enum {
    NW_O_OVER = 1,
    NW_O_TITLE,
    NW_O_PAUSED,
    NW_O_LEVEL,
    NW_O_SHOULDER,
    NW_O_TAB,
    NW_O_TAB_BAR,
    NW_O_LINE,
    NW_O_LABEL,
    NW_O_VALUE,
    NW_O_LESS,
    NW_O_MORE,
    NW_O_BLOCK,
    NW_O_WUMPA,
    NW_O_MARK,
    NW_O_CARD,
    NW_O_NAME,
    NW_O_HELP,
    NW_O_NOTE,
    NW_O_CHIP,
    NW_O_CHIP_TEXT,
};
#define NW_O(element, index) NW_SLOT(NW_SCREEN_OPTIONS, element, index)

typedef struct NwOptionsState {
    int tab, row, first;
    bool armed;
} NwOptionsState;

int nw_options_chosen(const NwMenu *m)
{
    return nw_menu_top(m) == NW_SCREEN_OPTIONS ? ((const NwOptionsState *)m->slot[m->depth - 1].state)->row
                                               : NW_OPTIONS_NONE;
}

static int nw_options_line(int tab, int line, int by)
{
    do {
        line += by;
    } while (line >= 0 && line < NW_ROW_COUNT && nw_row(line)->tab != tab);
    return line >= 0 && line < NW_ROW_COUNT ? line : NW_OPTIONS_NONE;
}

static int nw_options_row(int tab, int row, int by)
{
    do {
        row = (row + by + NW_ROW_COUNT) % NW_ROW_COUNT;
    } while (nw_row(row)->tab != tab || nw_row(row)->kind == NW_KIND_SECTION);
    return row;
}

static float nw_options_high(int tab, int from, int to)
{
    float high = 0.0f;
    for (int i = from; i <= to; i++) {
        high += nw_row(i)->tab != tab ? 0.0f : nw_row(i)->kind == NW_KIND_SECTION ? NW_LIST_SECTION : NW_LIST_ROW;
    }
    return high;
}

static void nw_options_scroll(NwOptionsState *s, int by)
{
    const int next = nw_options_row(s->tab, s->row, by);
    int from = by < 0 && next < s->row ? next : s->row, to = by > 0 && next > s->row ? next : s->row;
    const int above = nw_options_line(s->tab, from, -1);
    if (above != NW_OPTIONS_NONE && nw_row(above)->kind == NW_KIND_SECTION) {
        from = above;
    }
    s->first = SDL_min(s->first, from);
    while (nw_options_high(s->tab, s->first, to) > NW_LIST_HIGH) {
        s->first = nw_options_line(s->tab, s->first, 1);
    }
}

static void nw_options_tab(NwOptionsState *s, int tab)
{
    s->tab = tab;
    s->row = nw_options_row(tab, NW_ROW_COUNT - 1, 1);
    s->first = nw_options_line(tab, -1, 1);
}

static void nw_options_open(void *st, const NwMenuIn *in, int arg)
{
    (void)in;
    (void)arg;
    nw_options_tab(st, 0);
}

static void nw_options_set(NwOptionsState *s, NwMenuOut *out, int value)
{
    out->act = NW_ACT_SET;
    out->row = s->row;
    out->value = value;
    out->sound = NW_SOUND_MOVE;
}

static void nw_options_change(NwOptionsState *s, const NwMenuIn *in, uint32_t key, NwMenuOut *out)
{
    const NwRow *r = nw_row(s->row);
    if (!nw_row_open(r, in->view, in->counted) || (key == NW_KEY_OK && r->kind == NW_KIND_SLIDER)) {
        return;
    }
    const int now = nw_row_get(r, in->view);
    const int value = nw_row_step(r, in->view, key & NW_KEY_LEFT ? -1 : 1, (key & NW_KEY_AGAIN) != 0);
    if (r->id == NW_ROW_AUTOSAVE && value == NW_AUTOSAVE_ON && in->view->save.newer_autosave) {
        s->armed = value != now;
        out->sound = s->armed ? NW_SOUND_MOVE : NW_SOUND_NONE;
    } else if (value != now) {
        nw_options_set(s, out, value);
    }
}

static void nw_options_step(void *st, const NwMenuIn *in, uint32_t key, NwMenuOut *out)
{
    NwOptionsState *s = st;
    const uint32_t sides = NW_KEY_LEFT | NW_KEY_RIGHT;
    if (s->armed && key && !((key & sides) && (key & NW_KEY_AGAIN))) {
        s->armed = false;
        if (key == NW_KEY_OK) {
            nw_options_set(s, out, NW_AUTOSAVE_OVER_NEWER);
        }
        if (key & (sides | NW_KEY_OK)) {
            return;
        }
    }
    if (key & (NW_KEY_UP | NW_KEY_DOWN)) {
        const int by = key & NW_KEY_UP ? -1 : 1;
        s->row = nw_options_row(s->tab, s->row, by);
        nw_options_scroll(s, by);
        out->sound = NW_SOUND_MOVE;
    } else if (key & (NW_KEY_PREV | NW_KEY_NEXT)) {
        nw_options_tab(s, (s->tab + (key == NW_KEY_PREV ? NW_TAB_COUNT - 1 : 1)) % NW_TAB_COUNT);
        out->sound = NW_SOUND_MOVE;
    } else if (key & (sides | NW_KEY_OK)) {
        nw_options_change(s, in, key, out);
    } else if (key == NW_KEY_BACK) {
        out->pop = true;
        out->sound = NW_SOUND_BACK;
    }
}

static void nw_options_head(NwPaint *p, const NwMenuIn *in)
{
    const float left = p->left + p->margin, right = p->right - p->margin;
    const NwText title = NW_TEXT_GAME(options), level = NW_TEXT_GAME(level);
    const float wide = nw_menu_text(p, in, NW_O(NW_O_TITLE, 0), NW_TONE_TITLE, NW_ALIGN_LEFT, 52.0f, left, 52.0f,
                                    (right - left) * 0.45f, &title);
    const float room = right - left - wide - NW_CARD_PAD;
    const float name = nw_menu_text(p, in, NW_O(NW_O_LEVEL, 0), NW_TONE_LABEL, NW_ALIGN_RIGHT, 20.0f, right, 70.0f,
                                    room * 0.65f, &level);
    nw_paint_text(p, NW_O(NW_O_PAUSED, 0), NW_TONE_DIM, NW_ALIGN_RIGHT, 20.0f, right - name - 8.0f, 70.0f,
                  room - name - 8.0f, nw_word(NW_WORD_PAUSED_IN, in->language), false);
}

static void nw_options_tabs(NwPaint *p, const NwMenuIn *in, int tab)
{
    const float left = p->left + p->margin, right = p->right - p->margin, size = 24.0f, y = 126.0f;
    const float gap = nw_paint_between(p, 16.0f, 26.0f);
    float all = nw_paint_wide(p, size, "q", true) + nw_paint_wide(p, size, "r", true);
    for (int i = 0; i < NW_TAB_COUNT; i++) {
        all += nw_paint_wide(p, size, nw_tab_word(i, in->language), false);
    }
    const float narrow = SDL_min((right - left - gap * NW_TAB_GAPS) / all, 1.0f);
    float x = left;
    for (int i = -1; i <= NW_TAB_COUNT; i++) {
        const bool name = i >= 0 && i < NW_TAB_COUNT;
        const char *text = name ? nw_tab_word(i, in->language) : i < 0 ? "q" : "r";
        const float wide = nw_paint_wide(p, size, text, !name) * narrow;
        nw_paint_text(p, name ? NW_O(NW_O_TAB, i) : NW_O(NW_O_SHOULDER, i < 0),
                      !name ? NW_TONE_LABEL : i == tab ? NW_TONE_SELECTED : NW_TONE_DIM, NW_ALIGN_LEFT, size, x, y,
                      wide, text, !name);
        if (i == tab) {
            nw_paint_rect(p, NW_LAYER_ON, NW_O(NW_O_TAB_BAR, i), x, 154.0f, wide, 4.0f, 0x2F9DFFFFu);
        }
        x += wide + gap;
    }
    nw_paint_rect(p, NW_LAYER_ON, NW_O(NW_O_LINE, 0), left, 172.0f, right - left, 1.5f, NW_PLATE_FRAME);
}

typedef struct NwList {
    float x, right;
    float block, gap;
} NwList;

static float nw_options_blocks(const NwList *l)
{
    return (l->block + l->gap) * NW_LIST_BLOCKS - l->gap;
}

static void nw_options_slider(NwPaint *p, const NwRow *r, const NwList *l, int value, float x, float middle)
{
    const int on = ((value - r->min) * NW_LIST_BLOCKS + (r->max - r->min) / 2) / (r->max - r->min);
    for (int i = 0; i < NW_LIST_BLOCKS; i++, x += l->block + l->gap) {
        nw_paint_rect(p, NW_LAYER_ON, NW_O(NW_O_BLOCK, i), x, middle - 10.0f, l->block, 20.0f,
                      i < on ? 0x3AA6FFFFu : 0xFFFFFF29u);
    }
}

static void nw_options_cut(NwPaint *p, char *text, float room)
{
    for (size_t n = SDL_strlen(text); n && nw_paint_wide(p, NW_LIST_SIZE, text, false) > room; n--) {
        text[n - 1] = '\0';
    }
}

static void nw_options_item(NwPaint *p, const NwMenuIn *in, const NwRow *r, const NwList *l, float y, bool chosen)
{
    const float size = NW_LIST_SIZE, x = l->x + NW_LIST_IN, middle = y + NW_LIST_ROW * 0.5f;
    const float top = middle - nw_paint_cap(size) * 0.5f, edge = l->right - NW_LIST_ARROW;
    const bool open = nw_row_open(r, in->view, in->counted), lit = chosen && open, slider = r->kind == NW_KIND_SLIDER;
    char buf[sizeof(((NwPaintItem *)0)->text)];
    const NwRowText label = nw_row_label(r, in), value = nw_row_value(r, in, buf, sizeof(buf));
    float room = edge - x - NW_LIST_ARROW - NW_LIST_GAP;
    float name = nw_paint_wide(p, size, label.text, label.raw), wide = nw_paint_wide(p, size, value.text, value.raw);
    float less = edge;
    if (slider) {
        const float number = nw_paint_wide(p, size, NW_LIST_NUMBER, true) + NW_LIST_GAP;
        less -= number + nw_options_blocks(l);
        room -= number + nw_options_blocks(l);
        name = SDL_min(name, room);
    } else {
        if (r->type == NW_TYPE_TEXT && value.text == buf) {
            nw_options_cut(p, buf, (room - name * NW_PAINT_NARROW) / NW_PAINT_NARROW);
            wide = nw_paint_wide(p, size, buf, false);
        }
        const float narrow = SDL_min(room / (name + wide), 1.0f);
        name *= narrow;
        wide *= narrow;
        less -= wide;
    }
    nw_paint_text(p, NW_O(NW_O_LABEL, r->id), lit ? NW_TONE_SELECTED : open ? NW_TONE_LABEL : NW_TONE_DIM,
                  NW_ALIGN_LEFT, size, x, top, name, label.text, label.raw);
    if (value.text[0]) {
        nw_paint_text(p, NW_O(NW_O_VALUE, r->id), lit ? NW_TONE_SELECTED : open ? NW_TONE_WHITE : NW_TONE_DIM,
                      NW_ALIGN_RIGHT, size, edge, top, wide, value.text, value.raw);
    }
    if (chosen) {
        nw_paint_model(p, NW_O(NW_O_WUMPA, 0), NW_MODEL_WUMPA, l->x, middle - NW_LIST_WUMPA * 0.5f, NW_LIST_WUMPA,
                       true);
    }
    if (lit) {
        const float gap = NW_LIST_ARROW - nw_paint_wide(p, size, ">", true);
        nw_paint_text(p, NW_O(NW_O_LESS, r->id), NW_TONE_SELECTED, NW_ALIGN_RIGHT, size, less - gap, top,
                      NW_LIST_ARROW, "<", true);
        nw_paint_text(p, NW_O(NW_O_MORE, r->id), NW_TONE_SELECTED, NW_ALIGN_LEFT, size, edge + gap, top,
                      NW_LIST_ARROW, ">", true);
        if (slider) {
            nw_options_slider(p, r, l, nw_row_get(r, in->view), less, middle);
        }
    }
}

static void nw_options_list(NwPaint *p, const NwMenuIn *in, const NwOptionsState *s)
{
    const float wide = nw_paint_between(p, 540.0f, 704.0f), end = NW_LIST_TOP + NW_LIST_HIGH;
    NwList l = { .x = p->left + p->margin, .block = nw_paint_between(p, 8.0f, 14.0f),
                 .gap = nw_paint_between(p, 3.0f, 4.0f) };
    l.right = l.x + wide - NW_LIST_MARK_ROOM;
    float y = NW_LIST_TOP;
    for (int i = s->first; i != NW_OPTIONS_NONE; i = nw_options_line(s->tab, i, 1)) {
        const NwRow *r = nw_row(i);
        const bool section = r->kind == NW_KIND_SECTION;
        const float high = section ? NW_LIST_SECTION : NW_LIST_ROW;
        if (y + high + (section ? NW_LIST_ROW : 0.0f) > end) {
            break;
        }
        if (section) {
            const NwRowText label = nw_row_label(r, in);
            nw_paint_text(p, NW_O(NW_O_LABEL, i), NW_TONE_DIM, NW_ALIGN_LEFT, 20.0f, l.x + NW_LIST_IN, y + 14.0f,
                          l.right - l.x - NW_LIST_IN, label.text, label.raw);
        } else {
            nw_options_item(p, in, r, &l, y, i == s->row);
        }
        y += high;
    }
    const int top = nw_options_line(s->tab, -1, 1);
    const float all = nw_options_high(s->tab, top, NW_ROW_COUNT - 1);
    if (all > NW_LIST_HIGH) {
        const float mark = NW_LIST_HIGH * NW_LIST_HIGH / all;
        const float at = SDL_min(nw_options_high(s->tab, top, s->first - 1) / (all - NW_LIST_HIGH), 1.0f);
        nw_paint_rect(p, NW_LAYER_ON, NW_O(NW_O_MARK, 0), l.x + wide - NW_LIST_MARK,
                      NW_LIST_TOP + (NW_LIST_HIGH - mark) * at, NW_LIST_MARK, mark, 0xFFFFFF47u);
    }
}

static void nw_options_chips(NwPaint *p, const NwRow *r, float x, float y, float room)
{
    char text[2][24];
    float wide[2], all = 0.0f;
    SDL_snprintf(text[0], sizeof(text[0]), "PS2 %d%%", r->ps2);
    SDL_snprintf(text[1], sizeof(text[1]), "NUWORLD %d%%", r->nuworld);
    for (int i = 0; i < 2; i++) {
        wide[i] = nw_paint_wide(p, 20.0f, text[i], false);
        all += wide[i];
    }
    const float narrow = SDL_min((room - NW_CHIP_PAD * 5.0f) / all, 1.0f);
    for (int i = 0; i < 2; i++) {
        const float w = wide[i] * narrow;
        nw_paint_plate(p, NW_LAYER_ON, NW_O(NW_O_CHIP, i), x, y, w + NW_CHIP_PAD * 2.0f, NW_CHIP_HIGH, NW_PLATE_FILL,
                       NW_PLATE_FRAME);
        nw_paint_text(p, NW_O(NW_O_CHIP_TEXT, i), NW_TONE_WHITE, NW_ALIGN_LEFT, 20.0f, x + NW_CHIP_PAD,
                      y + (NW_CHIP_HIGH - nw_paint_cap(20.0f)) * 0.5f, w, text[i], false);
        x += w + NW_CHIP_PAD * 3.0f;
    }
}

static void nw_options_card(NwPaint *p, const NwMenuIn *in, const NwOptionsState *s)
{
    const NwRow *r = nw_row(s->row);
    const NwRowText label = nw_row_label(r, in);
    const float wide = nw_paint_between(p, 300.0f, 330.0f), x = p->right - p->margin - wide, left = x + NW_CARD_PAD;
    const float room = wide - NW_CARD_PAD * 2.0f, top = NW_LIST_TOP;
    const char *help = s->armed ? nw_word(NW_WORD_NEWER_AUTOSAVE, in->language) : nw_row_help(r, in->language);
    float y = top + NW_CARD_PAD;
    nw_paint_text(p, NW_O(NW_O_NAME, r->id), NW_TONE_LABEL, NW_ALIGN_LEFT, 24.0f, left, y, room, label.text,
                  label.raw);
    y += nw_paint_cap(24.0f) + 16.0f;
    const int lines = nw_paint_lines(p, NW_O(NW_O_HELP, r->id), NW_TONE_WHITE, NW_ALIGN_LEFT, 20.0f, left, y, room,
                                     NW_CARD_LINE, NW_CARD_LINES, help);
    y += NW_CARD_LINE * (float)(lines - 1) + nw_paint_cap(20.0f);
    if (r->nuworld) {
        y += 18.0f;
        nw_options_chips(p, r, left, y, room);
        y += NW_CHIP_HIGH;
    }
    const NwWord note = nw_row_waits(r, in->view) ? NW_WORD_NEXT_START
                        : nw_row_open(r, in->view, in->counted) || r->id == NW_ROW_RESOLUTION ? NW_WORD_COUNT
                                                                                              : NW_WORD_NOT_HERE;
    if (note != NW_WORD_COUNT) {
        y += 18.0f;
        const int more = nw_paint_lines(p, NW_O(NW_O_NOTE, note), NW_TONE_LABEL, NW_ALIGN_LEFT, 20.0f, left, y, room,
                                        NW_CARD_LINE, NW_CARD_LINES, nw_word(note, in->language));
        y += NW_CARD_LINE * (float)(more - 1) + nw_paint_cap(20.0f);
    }
    nw_paint_plate(p, NW_LAYER_PLATE, NW_O(NW_O_CARD, 0), x, top, wide, y + NW_CARD_PAD - top, NW_PLATE_FILL,
                   NW_PLATE_FRAME);
}

static void nw_options_draw(const void *st, const NwMenuIn *in, NwPaint *p)
{
    const NwOptionsState *s = st;
    nw_paint_rect(p, NW_LAYER_BACK, NW_O(NW_O_OVER, 0), 0.0f, 0.0f, p->width, NW_PAINT_HEIGHT, 0x04060EB8u);
    nw_options_head(p, in);
    nw_options_tabs(p, in, s->tab);
    nw_options_list(p, in, s);
    nw_options_card(p, in, s);
    const NwBarItem bar[] = { { "<>", nw_word(NW_WORD_CHANGE, in->language) },
                              { "t", nw_word(NW_WORD_BACK, in->language) } };
    nw_paint_bar(p, bar, 2);
}

const NwScreen nw_screen_options = {
    sizeof(NwOptionsState), nw_options_open, NULL, nw_options_step, nw_options_draw, false,
};
