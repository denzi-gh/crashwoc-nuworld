#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "menulayout.h"
#include "menus/menu.h"
#include "menus/pause.h"
#include "menus/progress.h"
#include "menus/question.h"

#define UP 0x1000
#define RIGHT 0x2000
#define DOWN 0x4000
#define LEFT 0x8000
#define CROSS 0x40
#define TRIANGLE 0x10
#define SQUARE 0x80
#define CIRCLE 0x20
#define L1 0x4
#define R1 0x8
#define START 0x800

static int failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static float letters(const char *text, bool raw)
{
    float n = 0.0f;
    if (raw && (strcmp(text, "x") == 0 || strcmp(text, "t") == 0)) {
        return 2.0f;
    }
    while (*text) {
        Uint32 c = raw ? (unsigned char)*text++ : SDL_StepUTF8(&text, NULL);
        n += c == ':' || c == '.' ? 0.5f : 1.0f;
    }
    return n;
}

static float wider(const char *text, bool raw)
{
    return letters(text, raw) * 1.7f;
}

static NwProgress progress;
static NwGameWords words;
static NwPaint paint;

static NwMenuIn menu_in(void)
{
    const char **word = (const char **)&words;
    for (size_t i = 0; i < sizeof(words) / sizeof(*word); i++) {
        word[i] = "WWWWWWWW";
    }
    words.level = "PAS DE FUMEE SANS BANDICOOT";
    words.restart_trial = "REESSAYER CONTRE LA MONTRE";
    return (NwMenuIn){ .desktop = "WINDOWS", .version = "NUWORLD V10.10.10 TEST 1234567-DIRTY",
                       .width = 1280.0f, .progress = &progress, .game = &words,
                       .measure = letters };
}

static NwMenuOut tap(NwMenu *m, const NwMenuIn *in, uint16_t bits)
{
    NwMenuOut out, idle;
    nw_menu_step(m, in, bits, bits, &out);
    nw_menu_step(m, in, 0, 0, &idle);
    CHECK(idle.act == NW_ACT_NONE && idle.sound == NW_SOUND_NONE);
    return out;
}

static NwMenu open_menu(const NwMenuIn *in, int screen, int arg)
{
    NwMenu m;
    NwMenuOut out;
    nw_menu_open(&m, in, screen, arg);
    nw_menu_step(&m, in, 0, 0, &out);
    return m;
}

static const NwPaintItem *painted(const char *text)
{
    for (int i = 0; i < paint.n; i++) {
        if (paint.item[i].kind == NW_PAINT_TEXT && strcmp(paint.item[i].text, text) == 0) {
            return &paint.item[i];
        }
    }
    return NULL;
}

static bool bar_item(const NwPaintItem *i)
{
    return i->slot >> 24 == NW_SCREEN_SHARED && !layout_version(i);
}

static const char *chosen(const NwMenu *m, const NwMenuIn *in)
{
    static char text[sizeof(paint.item[0].text)];
    int n = 0;
    nw_menu_draw(m, in, &paint);
    for (int i = 0; i < paint.n; i++) {
        if (paint.item[i].tone == NW_TONE_SELECTED) {
            SDL_strlcpy(text, paint.item[i].text, sizeof(text));
            n++;
        }
    }
    CHECK(n == 1);
    return text;
}

static void keys(void)
{
    static const struct {
        uint16_t bit;
        uint32_t key;
        bool repeats;
    } all[] = {
        { UP, NW_KEY_UP, true },           { DOWN, NW_KEY_DOWN, true },        { LEFT, NW_KEY_LEFT, true },
        { RIGHT, NW_KEY_RIGHT, true },     { CROSS, NW_KEY_OK, false },        { TRIANGLE, NW_KEY_BACK, false },
        { START, NW_KEY_START, false },    { L1, NW_KEY_PREV, false },         { R1, NW_KEY_NEXT, false },
        { SQUARE, NW_KEY_EXTRA, false },   { CIRCLE, NW_KEY_OTHER, false },
    };
    for (size_t i = 0; i < SDL_arraysize(all); i++) {
        NwMenu m = { 0 };
        for (int t = 0; t < 60; t++) {
            uint32_t key = nw_menu_key(&m, all[i].bit, t ? 0 : all[i].bit);
            bool due = t == 0 || (all[i].repeats && t >= 22 && (t - 22) % 6 == 0);
            if (key != (due ? all[i].key : 0)) {
                fprintf(stderr, "key %04x in tick %d: %x\n", all[i].bit, t, (unsigned)key);
                failures++;
            }
        }
        CHECK(nw_menu_key(&m, 0, 0) == 0);
        CHECK(nw_menu_key(&m, all[i].bit, all[i].bit) == all[i].key);

        bool acts = all[i].bit == CROSS || all[i].bit == TRIANGLE || all[i].bit == START;
        m = (NwMenu){ .fresh = true };
        CHECK(nw_menu_key(&m, all[i].bit, all[i].bit) == (acts ? 0 : all[i].key));
        CHECK(nw_menu_key(&m, all[i].bit, all[i].bit) == all[i].key);

        m = (NwMenu){ .fresh = true };
        for (int t = 0; t < 60; t++) {
            CHECK(nw_menu_key(&m, all[i].bit, 0) == 0);
        }
        CHECK(nw_menu_key(&m, 0, 0) == 0);
        CHECK(nw_menu_key(&m, all[i].bit, all[i].bit) == all[i].key);
        for (int t = 1; t <= 22; t++) {
            CHECK(nw_menu_key(&m, all[i].bit, 0) == (t == 22 && all[i].repeats ? all[i].key : 0));
        }
    }
    NwMenu m = { 0 };
    CHECK(nw_menu_key(&m, UP | DOWN, UP | DOWN) == 0);
    CHECK(nw_menu_key(&m, LEFT | RIGHT, LEFT | RIGHT) == 0);
    CHECK(nw_menu_key(&m, 0, 0) == 0);
    CHECK(nw_menu_key(&m, UP | DOWN | LEFT, UP | DOWN | LEFT) == NW_KEY_LEFT);
    CHECK(nw_menu_key(&m, 0, 0) == 0);
    CHECK(nw_menu_key(&m, UP | LEFT, UP | LEFT) == NW_KEY_UP);
    CHECK(nw_menu_key(&m, 0, 0) == 0);
    CHECK(nw_menu_key(&m, DOWN, DOWN) == NW_KEY_DOWN);
    CHECK(nw_menu_key(&m, DOWN | RIGHT, RIGHT) == 0);
    CHECK(nw_menu_key(&m, RIGHT, 0) == 0);
    CHECK(nw_menu_key(&m, 0, 0) == 0);
    CHECK(nw_menu_key(&m, DOWN | CROSS, DOWN | CROSS) == NW_KEY_DOWN);
    for (int t = 1; t < 22; t++) {
        CHECK(nw_menu_key(&m, DOWN, 0) == 0);
    }
    CHECK(nw_menu_key(&m, DOWN | CROSS, CROSS) == NW_KEY_OK);
    CHECK(nw_menu_key(&m, CROSS | TRIANGLE, CROSS | TRIANGLE) == NW_KEY_OK);
}

static void stack(void)
{
    NwMenuIn in = menu_in();
    NwMenu m, before;
    NwMenuOut out;

    nw_menu_open(&m, &in, NW_SCREEN_PAUSE, 0);
    nw_menu_step(&m, &in, CROSS, CROSS, &out);
    CHECK(out.act == NW_ACT_NONE && out.sound == NW_SOUND_NONE);
    nw_menu_step(&m, &in, CROSS, 0, &out);
    CHECK(out.act == NW_ACT_NONE);

    m = open_menu(&in, NW_SCREEN_PAUSE, 0);
    out = tap(&m, &in, TRIANGLE);
    CHECK(out.act == NW_ACT_RESUME && out.sound == NW_SOUND_BACK && nw_menu_is_open(&m));
    before = m;
    for (int i = 0; i < 16; i++) {
        nw_menu_step(&m, &in, (uint16_t)(1 << i), (uint16_t)(1 << i), &out);
        CHECK(out.act == NW_ACT_NONE && out.sound == NW_SOUND_NONE && !out.pop && out.push == NW_SCREEN_NONE);
    }
    CHECK(memcmp(&m, &before, sizeof(m)) == 0);
    nw_menu_close(&m);
    CHECK(!nw_menu_is_open(&m) && nw_menu_top(&m) == NW_SCREEN_NONE);
    nw_menu_step(&m, &in, CROSS, CROSS, &out);
    CHECK(out.act == NW_ACT_NONE && !nw_menu_is_open(&m));
    nw_menu_draw(&m, &in, &paint);
    CHECK(paint.n == 0);

    m = open_menu(&in, NW_SCREEN_PAUSE, 0);
    CHECK(tap(&m, &in, START).act == NW_ACT_RESUME);
    for (int screen = 0; screen < NW_SCREEN_COUNT; screen++) {
        m = open_menu(&in, screen, 0);
        CHECK(nw_menu_top(&m) == screen && tap(&m, &in, START).act == NW_ACT_RESUME);
        m = open_menu(&in, screen, 0);
        m.depth = 1;
        for (int i = 1; i < NW_MENU_DEPTH; i++) {
            m.slot[i] = m.slot[0];
            m.depth++;
        }
        out = tap(&m, &in, START);
        CHECK(out.act == NW_ACT_RESUME && out.sound == NW_SOUND_BACK && m.depth == NW_MENU_DEPTH);
    }

    m = open_menu(&in, NW_SCREEN_PAUSE, 0);
    tap(&m, &in, UP);
    for (int i = 1; i < NW_MENU_DEPTH; i++) {
        m.slot[m.depth++] = m.slot[0];
    }
    before = m;
    out = tap(&m, &in, CROSS);
    CHECK(out.sound == NW_SOUND_NONE && m.depth == NW_MENU_DEPTH);
    CHECK(memcmp(m.slot, before.slot, sizeof(m.slot)) == 0);

    memset(&m, 0xA5, sizeof(m));
    nw_menu_open(&m, &in, NW_SCREEN_QUESTION, NW_ASK_TITLE);
    before = m;
    memset(&m, 0, sizeof(m));
    nw_menu_open(&m, &in, NW_SCREEN_QUESTION, NW_ASK_TITLE);
    CHECK(memcmp(&m, &before, sizeof(m)) == 0);
}

typedef struct Place {
    const char *name;
    bool in_hub, time_trial;
    const char *desktop;
    int level;
    int rows;
} Place;

static const Place places[] = {
    { "level", false, false, "WINDOWS", 0, 4 },       { "boss", false, false, "MACOS", 21, 4 },
    { "bonus level", false, false, "LINUX", 27, 4 },  { "trial", false, true, "WINDOWS", 11, 5 },
    { "warp room", true, false, "WINDOWS", 37, 4 },   { "level, no desktop", false, false, NULL, 0, 3 },
    { "trial, no desktop", false, true, NULL, 0, 4 }, { "warp room, no desktop", true, false, NULL, 37, 3 },
};

static NwLevelFacts level_facts[44];

static void facts(void)
{
    static const signed char rooms[6][6] = {
        { 7, 13, 11, 17, 4, 21 }, { 8, 34, 12, 18, 2, 23 },  { 10, 14, 3, 0, 15, 22 },
        { 5, 20, 26, 6, 30, 24 }, { 1, 19, 16, 31, 33, 25 }, { 27, 28, 29, 32, 9, -1 },
    };
    for (int i = 0; i < 44; i++) {
        level_facts[i] = (NwLevelFacts){ -1, i >= 21 && i <= 25 };
    }
    for (int r = 0; r < 6; r++) {
        for (int k = 0; k < 6; k++) {
            if (rooms[r][k] >= 0) {
                level_facts[rooms[r][k]].room = (int8_t)r;
            }
        }
    }
}

static void save_of(bool all, const NwGradeInfo *grades, int ngrades, int level)
{
    uint32_t flags[44] = { 0 };
    for (int i = 0; all && i < 44; i++) {
        NwProgress g;
        nw_progress_count(&g, grades, ngrades, level_facts, flags, 44, i);
        flags[i] = level_facts[i].boss ? 0x800 : g.can.relic ? 0x10u | grades[ngrades - 1].flag : 0;
        flags[i] |= g.can.crystal ? 8 : 0;
        flags[i] |= g.can.gem != NW_LEVEL_GEM_NONE ? 0x20u << (g.can.gem - NW_LEVEL_GEM_CLEAR) : 0;
    }
    nw_progress_count(&progress, grades, ngrades, level_facts, flags, 44, level);
    SDL_strlcpy(progress.name, "MMMMMMMMMMMMMMM", sizeof(progress.name));
}

static void check_row(const NwMenuIn *in)
{
    const float x = paint.left + paint.margin;
    const NwPaintItem *row = NULL, *wumpa = NULL;
    int rows = 0, wumpas = 0;
    for (int i = 0; i < paint.n; i++) {
        const NwPaintItem *t = &paint.item[i];
        if (t->kind == NW_PAINT_MODEL && t->model == NW_MODEL_WUMPA) {
            wumpa = t;
            wumpas++;
        }
        if (t->kind != NW_PAINT_TEXT || t->x < x + 40.0f || t->x > x + 60.0f || bar_item(t)) {
            continue;
        }
        rows++;
        row = t->tone == NW_TONE_SELECTED ? t : row;
        for (int k = 0; k < paint.n; k++) {
            const NwPaintItem *o = &paint.item[k];
            CHECK(o->kind != NW_PAINT_RECT || o->layer == NW_LAYER_BACK || !layout_crosses(o, t));
        }
    }
    int count, shown = 0;
    const NwPauseRow *table = nw_pause_rows(&count);
    for (int i = 0; i < count; i++) {
        shown += nw_pause_shown(&table[i], in);
    }
    CHECK(rows == shown && wumpas == 1 && row && wumpa);
    if (row && wumpa) {
        CHECK(wumpa->x == x && wumpa->x + wumpa->w < row->x && !wumpa->dark);
        CHECK(SDL_fabsf(wumpa->y + wumpa->h * 0.5f - row->y - row->h * 0.5f) < 0.01f);
    }
}

static void pause_rows(void)
{
    for (size_t k = 0; k < SDL_arraysize(places); k++) {
        const Place *at = &places[k];
        NwMenuIn in = menu_in();
        in.in_hub = at->in_hub;
        in.time_trial = at->time_trial;
        in.desktop = at->desktop;
        save_of(false, nw_grades, NW_GRADE_COUNT, at->level);

        int count, shown = 0, n = 0;
        const NwPauseRow *rows = nw_pause_rows(&count);
        NwMenuAct acts[16];
        int asks[16];
        for (int i = 0; i < count; i++) {
            if (nw_pause_shown(&rows[i], &in)) {
                CHECK(shown < 16);
                asks[shown] = rows[i].ask;
                acts[shown++] = rows[i].act;
            }
        }
        CHECK(shown == at->rows);
        CHECK(acts[0] == (at->time_trial ? NW_ACT_RESTART : NW_ACT_RESUME));
        CHECK(acts[shown - 1] == (at->desktop ? NW_ACT_DESKTOP : at->in_hub ? NW_ACT_TITLE : NW_ACT_WARP_ROOM));
        for (n = 0; n < shown; n++) {
            for (int way = 0; way < 2; way++) {
                NwMenu m = open_menu(&in, NW_SCREEN_PAUSE, 0);
                for (int i = 0; i < (way ? shown - n : n); i++) {
                    CHECK(tap(&m, &in, way ? UP : DOWN).sound == NW_SOUND_MOVE);
                }
                char row[72];
                SDL_strlcpy(row, chosen(&m, &in), sizeof(row));
                check_row(&in);
                NwMenuOut out = tap(&m, &in, CROSS);
                CHECK(out.sound == NW_SOUND_OK);
                if (asks[n] == NW_ASK_NONE) {
                    CHECK(out.act == acts[n] && nw_menu_top(&m) == NW_SCREEN_PAUSE);
                    CHECK(tap(&m, &in, CROSS).act == NW_ACT_NONE);
                    continue;
                }
                CHECK(out.act == NW_ACT_NONE && nw_menu_top(&m) == NW_SCREEN_QUESTION);
                NwMenu asked = m;

                out = tap(&m, &in, CROSS);
                CHECK(out.act == NW_ACT_NONE && nw_menu_top(&m) == NW_SCREEN_PAUSE);
                CHECK(strcmp(chosen(&m, &in), row) == 0);

                m = asked;
                tap(&m, &in, RIGHT);
                out = tap(&m, &in, TRIANGLE);
                CHECK(out.act == NW_ACT_NONE && out.sound == NW_SOUND_BACK && nw_menu_top(&m) == NW_SCREEN_PAUSE);

                static const uint16_t ways[] = { UP, DOWN, LEFT, RIGHT };
                for (size_t d = 0; d < SDL_arraysize(ways); d++) {
                    m = asked;
                    CHECK(tap(&m, &in, ways[d]).sound == NW_SOUND_MOVE);
                    NwMenu yes = m;
                    out = tap(&m, &in, CROSS);
                    CHECK(out.act == acts[n] && out.sound == NW_SOUND_OK && nw_menu_top(&m) == NW_SCREEN_QUESTION);
                    CHECK(tap(&m, &in, CROSS).act == NW_ACT_NONE);
                    tap(&yes, &in, ways[d]);
                    CHECK(tap(&yes, &in, CROSS).act == NW_ACT_NONE && nw_menu_top(&yes) == NW_SCREEN_PAUSE);
                }
            }
        }
        NwMenu m = open_menu(&in, NW_SCREEN_PAUSE, 0);
        tap(&m, &in, DOWN);
        CHECK(tap(&m, &in, TRIANGLE).act == NW_ACT_RESUME);
        nw_menu_open(&m, &in, NW_SCREEN_PAUSE, 0);
        NwMenu first = open_menu(&in, NW_SCREEN_PAUSE, 0);
        char row[72];
        SDL_strlcpy(row, chosen(&first, &in), sizeof(row));
        CHECK(strcmp(chosen(&m, &in), row) == 0);
    }
}

static void slots(void)
{
    NwMenuIn in = menu_in();
    save_of(false, nw_grades, NW_GRADE_COUNT, 0);
    words.resume = "RESUME";
    NwMenu m = open_menu(&in, NW_SCREEN_PAUSE, 0);
    nw_menu_draw(&m, &in, &paint);
    const NwPaintItem *item = painted("RESUME");
    CHECK(item != NULL);
    uint32_t slot = item ? item->slot : 0;
    float y = item ? item->y : 0.0f;
    in.time_trial = true;
    m = open_menu(&in, NW_SCREEN_PAUSE, 0);
    nw_menu_draw(&m, &in, &paint);
    item = painted("RESUME");
    CHECK(item && item->slot == slot && item->y > y && slot != 0);
}

static void check_words(const NwPaint *p, const char *what)
{
    for (int i = 0; i < p->n; i++) {
        const NwPaintItem *t = &p->item[i];
        if (t->kind != NW_PAINT_TEXT) {
            continue;
        }
        bool ask = t->slot >> 24 == NW_SCREEN_QUESTION;
        float n = letters(t->text, t->raw), most = bar_item(t) ? 14.0f : ask || layout_version(t) ? 44.0f : 30.0f;
        if (n > most || strstr(t->text, "(null)")) {
            fprintf(stderr, "%s: \"%s\" is %.1f letters of %.0f\n", what, t->text, n, most);
            failures++;
        }
    }
}

static void layout(void)
{
    static const float widths[] = { 960.0f, 1120.0f, 1152.0f, 1280.0f, 1680.0f, 2560.0f };
    static const NwGradeInfo four[] = { { 1, 3 }, { 2, 2 }, { 4, 1 }, { 0x1000, 1 } };
    int count;
    const NwPauseRow *table = nw_pause_rows(&count);
    NwPauseRow more[16];
    CHECK(count < 16);
    memcpy(more, table, (size_t)count * sizeof(*more));
    more[count] = (NwPauseRow){ NW_TEXT_GAME(resume), NW_PAUSE_ALWAYS, NW_ASK_NONE, NW_ACT_COUNT };
    int most = 0;
    for (int language = 0; language < NW_WORD_LANGUAGES; language++) {
        for (size_t w = 0; w < SDL_arraysize(widths); w++) {
            for (size_t k = 0; k < SDL_arraysize(places) * 4; k++) {
                const Place *at = &places[k / 4];
                bool all = k & 1, dev = k & 2;
                NwMenuIn in = menu_in();
                in.language = language;
                in.width = widths[w];
                in.in_hub = at->in_hub;
                in.time_trial = at->time_trial;
                in.desktop = at->desktop;
                save_of(all, dev ? four : nw_grades, dev ? 4 : NW_GRADE_COUNT, at->level);
                char what[128];
                SDL_snprintf(what, sizeof(what), "%s, language %d, width %.0f, %s, %d grades", at->name, language,
                             widths[w], all ? "all won" : "nothing won", progress.grades);
                NwMenu m = open_menu(&in, NW_SCREEN_PAUSE, 0);
                nw_menu_draw(&m, &in, &paint);
                failures += layout_wrong(&paint, what);
                check_words(&paint, what);
                char percent[16];
                SDL_snprintf(percent, sizeof(percent), "%d%%", progress.percent.won);
                const NwPaintItem *name = painted(progress.name), *number = painted(percent);
                CHECK(name && number && SDL_fabsf(name->y + name->h - number->y - number->h) < 0.01f);
                CHECK(!name || !number || name->x + name->w < number->x);
                most = SDL_max(most, paint.n);
                nw_paint_begin(&paint, in.width, in.measure);
                nw_pause_draw(more, count + 1, 1, &in, &paint);
                failures += layout_wrong(&paint, what);
                most = SDL_max(most, paint.n);
                for (int ask = 0; ask < NW_ASK_COUNT; ask++) {
                    m = open_menu(&in, NW_SCREEN_PAUSE, 0);
                    NwMenu q = open_menu(&in, NW_SCREEN_QUESTION, ask);
                    m.slot[m.depth++] = q.slot[0];
                    in.desktop = "WINDOWS";
                    nw_menu_draw(&m, &in, &paint);
                    in.desktop = at->desktop;
                    failures += layout_wrong(&paint, what);
                    check_words(&paint, what);
                }
            }
        }
    }
    printf("layout: at most %d items of %d\n", most, NW_PAINT_ITEMS);
}

static const NwPaintItem *under(const NwPaintItem *i)
{
    for (int k = 0; k < paint.n; k++) {
        const NwPaintItem *o = &paint.item[k];
        if (o->kind == NW_PAINT_RECT && o->layer == NW_LAYER_ON && o->h > 40.0f && layout_inside(i, o)) {
            return o;
        }
    }
    return NULL;
}

static void have(void)
{
    static const struct {
        const char *name;
        int level;
        uint32_t flags[2];
        const char *lit; /* labels and coloured gems, boxes, relics, this level */
    } saves[] = {
        { "nothing", 14, { 0, 0 }, "00 00000 00 0 000 0000" },
        { "one of each", 14, { 0x3A, 0x41 }, "11 10000 11 1 110 1111" },
        { "crystal", 14, { 0, 0x08 }, "10 00000 00 0 000 0000" },
        { "crate gem", 14, { 0, 0x10 }, "01 00000 10 0 000 0000" },
        { "clear gem", 14, { 0x20, 0 }, "01 00000 01 0 000 0010" },
        { "red", 14, { 0, 0x40 }, "01 10000 00 0 000 0000" },
        { "green", 14, { 0, 0x80 }, "01 01000 00 0 000 0000" },
        { "blue", 14, { 0, 0x100 }, "01 00100 00 0 000 0000" },
        { "yellow", 14, { 0, 0x200 }, "01 00010 00 0 000 0000" },
        { "purple", 14, { 0, 0x400 }, "01 00001 00 0 000 0000" },
        { "sapphire", 14, { 0, 0x01 }, "00 00000 00 1 100 0000" },
        { "gold", 14, { 0, 0x02 }, "00 00000 00 1 010 0000" },
        { "platinum", 14, { 0, 0x04 }, "00 00000 00 1 001 0000" },
        { "this crystal", 14, { 0x08, 0 }, "10 00000 00 0 000 1000" },
        { "this crate gem", 14, { 0x10, 0 }, "01 00000 10 0 000 0100" },
        { "this relic", 14, { 0x04, 0 }, "00 00000 00 1 001 0001" },
        { "no gem here", 0, { 0x10, 0 }, "01 00000 10 0 000 010" },
        { "bonus level", 27, { 0x20, 0 }, "01 00000 01 0 000 010" },
        { "boss", 21, { 0x800, 0 }, "00 00000 00 0 000" },
        { "warp room", 37, { 0, 0x08 }, "10 00000 00 0 000" },
    };
    static NwPaint two;
    nw_paint_begin(&two, 1280.0f, letters);
    nw_paint_socket(&two, NW_LAYER_ON, 0, 0.0f, 0.0f, 50.0f, 50.0f, false);
    nw_paint_socket(&two, NW_LAYER_ON, 1, 0.0f, 0.0f, 50.0f, 50.0f, true);
    CHECK(two.n == 10 && two.item[0].rgba[0] != two.item[5].rgba[0] && two.item[1].rgba[0] != two.item[6].rgba[0]);
    for (size_t s = 0; s < SDL_arraysize(saves); s++) {
        uint32_t flags[44] = { 0 };
        flags[saves[s].level] = saves[s].flags[0];
        flags[3] = saves[s].flags[1];
        nw_progress_count(&progress, nw_grades, NW_GRADE_COUNT, level_facts, flags, 44, saves[s].level);
        SDL_strlcpy(progress.name, "WWWWWWWW", sizeof(progress.name));
        NwMenuIn in = menu_in();
        NwMenu m = open_menu(&in, NW_SCREEN_PAUSE, 0);
        nw_menu_draw(&m, &in, &paint);
        char lit[64];
        int n = 0, sockets = 0, numbers = 0;
        for (int i = 0; i < paint.n; i++) {
            const NwPaintItem *o = &paint.item[i], *socket = o->kind == NW_PAINT_RECT ? NULL : under(o);
            if (o->kind == NW_PAINT_TEXT && socket && SDL_isdigit((unsigned char)o->text[0])) {
                numbers++;
                CHECK((o->tone == NW_TONE_DIM) == (SDL_atoi(o->text) == 0));
                CHECK((socket->rgba[0] == two.item[5].rgba[0]) == (SDL_atoi(o->text) != 0));
            }
            if (o->kind != NW_PAINT_MODEL || o->model == NW_MODEL_WUMPA) {
                CHECK(!o->dark);
                continue;
            }
            CHECK(o->size == o->w && o->size == o->h && o->size > 30.0f && n < 60);
            n += (n == 2 || n == 8 || n == 11 || n == 13 || n == 17) && (lit[n] = ' ');
            lit[n++] = o->dark ? '0' : '1';
            if (socket) {
                sockets++;
                CHECK(socket->rgba[0] == two.item[o->dark ? 0 : 5].rgba[0]);
                CHECK(socket[1].rgba[0] == two.item[o->dark ? 1 : 6].rgba[0]);
            }
        }
        lit[n] = 0;
        if (strcmp(lit, saves[s].lit) != 0) {
            fprintf(stderr, "%s: \"%s\", not \"%s\"\n", saves[s].name, lit, saves[s].lit);
            failures++;
        }
        CHECK(numbers == 5 && sockets == 10 + (n > 18 ? n - 18 : 0));
    }
}

static void covering(void)
{
    static const float widths[] = { 960.0f, 1280.0f, 2560.0f };
    static NwPaint alone;
    for (int k = 0; k < (int)SDL_arraysize(widths) * NW_ASK_COUNT; k++) {
        NwMenuIn in = menu_in();
        in.width = widths[k / NW_ASK_COUNT];
        save_of(true, nw_grades, NW_GRADE_COUNT, 0);
        NwMenu m = open_menu(&in, NW_SCREEN_PAUSE, 0);
        nw_menu_draw(&m, &in, &alone);
        NwMenu q = open_menu(&in, NW_SCREEN_QUESTION, k % NW_ASK_COUNT);
        m.slot[m.depth++] = q.slot[0];
        nw_menu_draw(&m, &in, &paint);
        int n = 0, bars = 0, again = 0, chosen = 0;
        for (int i = 0; i < alone.n; i++) {
            NwPaintItem was = alone.item[i];
            CHECK(!was.over);
            if (bar_item(&was)) {
                bars++;
                continue;
            }
            chosen += was.tone == NW_TONE_SELECTED;
            was.tone = was.tone == NW_TONE_SELECTED ? NW_TONE_TITLE : was.tone;
            CHECK(n < paint.n && memcmp(&was, &paint.item[n], sizeof(was)) == 0);
            n++;
        }
        CHECK(chosen == 1 && bars == 5);
        const NwPaintItem *dim = &paint.item[n];
        CHECK(n < paint.n && dim->kind == NW_PAINT_RECT && dim->x == 0.0f && dim->y == 0.0f && dim->w == in.width &&
              dim->h == NW_PAINT_HEIGHT && dim->rgba[0] >> 8 != 0 && (dim->rgba[0] & 0xFF) > 0x40);
        for (int i = n; i < paint.n; i++) {
            CHECK(paint.item[i].over && paint.item[i].slot >> 24 != NW_SCREEN_PAUSE);
            again += bar_item(&paint.item[i]);
        }
        CHECK(again == bars);
    }
}

static void version_line(void)
{
    NwMenuIn in = menu_in();
    for (int k = 0; k < 4; k++) {
        in.version = k & 1 ? "NUWORLD V1" : NULL;
        NwMenu m = open_menu(&in, k & 2 ? NW_SCREEN_QUESTION : NW_SCREEN_PAUSE, k & 2 ? NW_ASK_TITLE : 0);
        nw_menu_draw(&m, &in, &paint);
        int lines = 0;
        for (int i = 0; i < paint.n; i++) {
            const NwPaintItem *t = &paint.item[i];
            if (layout_version(t)) {
                lines++;
                CHECK(t->tone == NW_TONE_DIM && t->size == 22.0f && t->x == 96.0f && t->y == 44.0f && t->raw);
                CHECK(strcmp(t->text, "NUWORLD V1") == 0 && !t->over);
            }
        }
        CHECK(lines == (k & 1));
    }
}

static void painting(void)
{
    nw_paint_begin(&paint, 1280.0f, letters);
    CHECK(paint.left == 0.0f && paint.right == 1280.0f && paint.margin == 96.0f);
    float w = nw_paint_text(&paint, 1, NW_TONE_WHITE, NW_ALIGN_LEFT, 90.0f, 10.0f, 20.0f, 1000.0f, "ABCD", true);
    CHECK(SDL_fabsf(w - 205.5f) < 0.01f && paint.item[0].x == 10.0f && paint.item[0].y == 20.0f);
    CHECK(SDL_fabsf(paint.item[0].h - 65.0f) < 0.01f && paint.item[0].narrow == 1.0f);
    nw_paint_text(&paint, 2, NW_TONE_WHITE, NW_ALIGN_RIGHT, 90.0f, 500.0f, 20.0f, 150.0f, "ABCD", true);
    CHECK(SDL_fabsf(paint.item[1].x - 350.0f) < 0.01f && paint.item[1].size == 90.0f && paint.item[1].narrow > 0.72f);
    nw_paint_text(&paint, 3, NW_TONE_WHITE, NW_ALIGN_CENTRE, 90.0f, 500.0f, 20.0f, 96.0f, "ABCD", true);
    CHECK(SDL_fabsf(paint.item[2].x - 452.0f) < 0.01f && paint.item[2].size < 90.0f);
    CHECK(SDL_fabsf(paint.item[2].narrow - 0.72f) < 0.001f);
    CHECK(SDL_fabsf(paint.item[2].y + paint.item[2].h * 0.5f - 52.5f) < 0.01f);
    w = nw_paint_text(&paint, 4, NW_TONE_WHITE, NW_ALIGN_LEFT, 90.0f, 0.0f, 0.0f, 5.0f, "ABCD", true);
    CHECK(w > 5.0f && SDL_fabsf(paint.item[3].size - 19.8f) < 0.001f);
    nw_paint_text(&paint, 5, NW_TONE_WHITE, NW_ALIGN_LEFT, 10.0f, 0.0f, 0.0f, 500.0f, "ABCD", true);
    CHECK(SDL_fabsf(paint.item[4].size - 19.8f) < 0.001f);

    paint.n = 0;
    CHECK(nw_paint_lines(&paint, 6, NW_TONE_WHITE, NW_ALIGN_LEFT, 20.0f, 0.0f, 0.0f, 120.0f, 22.0f, 2,
                         "ONE TWO THREE") == 2);
    CHECK(strcmp(paint.item[0].text, "ONE TWO") == 0 && strcmp(paint.item[1].text, "THREE") == 0);
    CHECK(paint.item[1].y == 22.0f && paint.item[0].slot != paint.item[1].slot);
    paint.n = 0;
    CHECK(nw_paint_lines(&paint, 6, NW_TONE_WHITE, NW_ALIGN_LEFT, 20.0f, 0.0f, 0.0f, 500.0f, 22.0f, 2,
                         "ONE TWO THREE") == 1);
    CHECK(nw_paint_lines(&paint, 6, NW_TONE_WHITE, NW_ALIGN_LEFT, 20.0f, 0.0f, 0.0f, 20.0f, 22.0f, 3, "ONE TWO") == 2);

    nw_paint_begin(&paint, 2560.0f, letters);
    CHECK(paint.left == 640.0f && paint.right == 1920.0f);
    for (int i = 0; i < NW_PAINT_ITEMS + 3; i++) {
        nw_paint_rect(&paint, NW_LAYER_PLATE, (uint32_t)i, 0.0f, 0.0f, 1.0f, 1.0f, 0);
    }
    CHECK(paint.n == NW_PAINT_ITEMS && paint.dropped == 3);
    nw_paint_begin(&paint, 960.0f, letters);
    CHECK(paint.left == 0.0f && paint.margin == 48.0f && paint.n == 0 && paint.dropped == 0);
}

static void words_table(void)
{
    for (int w = 0; w < NW_WORD_COUNT; w++) {
        for (int language = 0; language < NW_WORD_LANGUAGES; language++) {
            const char *s = nw_word((NwWord)w, language), *c = s;
            CHECK(s[0] && !strchr(s, '#'));
            while (*c) {
                if (*c == '%') {
                    c += 2;
                    continue;
                }
                Uint32 u = SDL_StepUTF8(&c, NULL);
                if ((u >= 'a' && u <= 'z') || (u >= 0xDF && u <= 0xFF) || u == SDL_INVALID_UNICODE_CODEPOINT) {
                    fprintf(stderr, "word %d, language %d: \"%s\"\n", w, language, s);
                    failures++;
                }
            }
        }
        CHECK(!nw_word((NwWord)w, NW_WORD_LANGUAGES)[0] && !nw_word((NwWord)w, -1)[0]);
    }
    CHECK(!nw_word(NW_WORD_COUNT, 0)[0]);
}

static void counting(void)
{
    static const NwGradeInfo four[] = { { 1, 3 }, { 2, 2 }, { 4, 1 }, { 0x1000, 9 } };
    NwProgress *g = &progress;
    save_of(true, nw_grades, NW_GRADE_COUNT, 0);
    CHECK(g->crystals.all == 25 && g->gems.all == 46 && g->crate_gems.all == 30 && g->clear_gems.all == 11);
    CHECK(g->relics.all == 30 && g->percent.all == 106 && g->percent.won == 106);
    int gems[NW_LEVEL_GEM_COUNT] = { 0 };
    for (int i = 0; i < 44; i++) {
        save_of(false, nw_grades, NW_GRADE_COUNT, i);
        CHECK(g->percent.won == 0 && g->best == -1 && !g->won.relic && !g->won.crystal);
        CHECK(g->won.gem == NW_LEVEL_GEM_NONE);
        bool level = level_facts[i].room >= 0 && !level_facts[i].boss;
        CHECK(g->can.relic == level && g->can.crate_gem == level);
        CHECK(g->can.crystal == (level && level_facts[i].room < 5));
        gems[g->can.gem]++;
    }
    CHECK(gems[NW_LEVEL_GEM_CLEAR] == 11);
    for (int i = NW_LEVEL_GEM_RED; i < NW_LEVEL_GEM_COUNT; i++) {
        CHECK(gems[i] == 1);
    }
    for (int n = 0; n < 2; n++) {
        const NwGradeInfo *grades = n ? four : nw_grades;
        int count = n ? 4 : NW_GRADE_COUNT;
        uint32_t flags[44] = { 0 };
        int want[NW_GRADES_MOST] = { 0 };
        for (int i = 0, k = 0; i < 44; i++) {
            if (level_facts[i].room >= 0 && !level_facts[i].boss) {
                int best = k++ % (count + 1) - 1;
                for (int j = 0; j <= best; j++) {
                    flags[i] |= grades[j].flag;
                }
                if (best >= 0) {
                    want[best]++;
                }
            } else {
                flags[i] = 7;
            }
        }
        int sum = 0;
        for (int i = 0; i < 44; i++) {
            nw_progress_count(g, grades, count, level_facts, flags, 44, i);
            if (g->can.relic) {
                CHECK(g->best == (flags[i] ? SDL_MostSignificantBitIndex32(flags[i] & 0x1000 ? 8 : flags[i]) : -1));
            }
        }
        CHECK(g->grades == count);
        for (int j = 0; j < count; j++) {
            CHECK(g->grade[j].won == want[j] && g->grade[j].object == grades[j].object);
            sum += want[j];
        }
        CHECK(g->relics.won == sum);
    }
}

static uint32_t random_state = 1;

static uint32_t random_bits(void)
{
    random_state ^= random_state << 13;
    random_state ^= random_state >> 17;
    random_state ^= random_state << 5;
    return random_state;
}

static void two_machines(void)
{
    NwMenuIn a = menu_in(), b = menu_in();
    NwGameWords other = words;
    other.level = "X";
    save_of(false, nw_grades, NW_GRADE_COUNT, 0);
    b.game = &other;
    b.language = 2;
    b.width = 2560.0f;
    b.measure = wider;
    b.desktop = "LINUX";
    b.tick = 977;
    NwMenu ma, mb;
    int acts[NW_ACT_COUNT] = { 0 }, screens[NW_SCREEN_COUNT] = { 0 }, bad = 0;
    uint16_t held = 0;
    nw_menu_open(&ma, &a, NW_SCREEN_PAUSE, 0);
    nw_menu_open(&mb, &b, NW_SCREEN_PAUSE, 0);
    for (int i = 0; i < 20000 && !bad; i++) {
        uint16_t was = held;
        uint32_t r = random_bits();
        if (r % 3 == 0) {
            held ^= (uint16_t)(1u << (r >> 8 & 15));
        } else if (r % 7 == 0) {
            held = 0;
        }
        NwMenuOut oa, ob;
        nw_menu_step(&ma, &a, held, held & (uint16_t)~was, &oa);
        nw_menu_step(&mb, &b, held, held & (uint16_t)~was, &ob);
        a.tick++;
        b.tick++;
        nw_menu_draw(&mb, &b, &paint);
        bad += oa.act != ob.act || oa.sound != ob.sound || ma.depth != mb.depth || ma.done != mb.done;
        for (int d = 0; d < ma.depth; d++) {
            bad += ma.slot[d].screen != mb.slot[d].screen;
        }
        screens[nw_menu_top(&ma)]++;
        acts[oa.act]++;
        if (ma.done || i % 997 == 0) {
            static const bool hubs[] = { false, true, false };
            a.in_hub = b.in_hub = hubs[i % 3];
            a.time_trial = b.time_trial = i % 3 == 2;
            nw_menu_open(&ma, &a, NW_SCREEN_PAUSE, 0);
            nw_menu_open(&mb, &b, NW_SCREEN_PAUSE, 0);
        }
    }
    CHECK(bad == 0);
    for (int i = 0; i < NW_ACT_COUNT; i++) {
        CHECK(acts[i] > 0);
    }
    for (int i = 0; i < NW_SCREEN_COUNT; i++) {
        CHECK(screens[i] > 0);
    }
}

static void border(const char *dir)
{
    int count = 0, lines = 0;
    char **files = SDL_GlobDirectory(dir, "*", 0, &count);
    CHECK(files && count > 10);
    for (int i = 0; files && i < count; i++) {
        char path[1024];
        SDL_snprintf(path, sizeof(path), "%s/%s", dir, files[i]);
        char *text = SDL_LoadFile(path, NULL), *save = NULL;
        CHECK(text != NULL);
        for (char *l = text ? SDL_strtok_r(text, "\r\n", &save) : NULL; l; l = SDL_strtok_r(NULL, "\r\n", &save)) {
            char name[256];
            if (sscanf(l, " # include \"%255[^\"]", name) != 1 && sscanf(l, " # include <%255[^>]", name) != 1) {
                continue;
            }
            lines++;
            bool registry = SDL_strncmp(files[i], "registry.", 9) == 0;
            bool ours = SDL_strncmp(name, "menus/", 6) == 0, sdl = SDL_strcmp(name, "SDL3/SDL.h") == 0;
            bool plain = !SDL_strchr(name, '/') && !SDL_strstr(name, "gl") && !SDL_strstr(name, "GL");
            if (!ours && !sdl && !plain && !(registry && SDL_strcmp(name, "frontend/settings.h") == 0)) {
                fprintf(stderr, "%s includes %s\n", files[i], name);
                failures++;
            }
        }
        SDL_free(text);
    }
    CHECK(lines > count);
    SDL_free(files);
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    facts();
    keys();
    stack();
    pause_rows();
    slots();
    painting();
    layout();
    have();
    covering();
    version_line();
    words_table();
    counting();
    two_machines();
    if (argc == 2) {
        border(argv[1]);
    }
    if (failures) {
        fprintf(stderr, "menus: %d failures\n", failures);
        return 1;
    }
    puts("menus: ok");
    return 0;
}
