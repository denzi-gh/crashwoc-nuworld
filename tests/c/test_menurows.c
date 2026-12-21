#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "frontend/settings.h"
#include "menus/registry.h"
#include "platform/paths.h"

static int failures;
static char root[1100];

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: CHECK(%s) failed; last error: %s\n", __FILE__, __LINE__, #cond, SDL_GetError()); \
            failures++; \
        } \
    } while (0)

#define CHECK_ROW(r, cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: %s, %s: CHECK(%s) failed\n", __FILE__, __LINE__, (r)->panel, (r)->name, #cond); \
            failures++; \
        } \
    } while (0)

static void start(NwMenuView *v, bool facts)
{
    static const char *const cards[] = { "Quite Fast Card With A Long Name", "Slow Card" };
    memset(v, 0, sizeof(*v));
    nw_settings_defaults(&v->s);
    if (!facts) {
        return;
    }
    v->f.resolutions = NW_MENU_SIZES;
    for (int i = 0; i < NW_MENU_SIZES; i++) {
        v->f.resolution[i] = (NwResolution){ 3840 - 40 * i, 2160 - 30 * i };
    }
    v->f.cards = (int)SDL_arraysize(cards);
    for (int i = 0; i < v->f.cards; i++) {
        SDL_strlcpy(v->f.card[i], cards[i], sizeof(v->f.card[i]));
    }
    v->f.can_pick_card = true;
}

static bool same(const void *a, const void *b)
{
    return memcmp(a, b, sizeof(NwSettings)) == 0;
}

static bool saved(size_t field)
{
#define UNSAVED(type, f, def) &&field != offsetof(NwSettings, f)
    return true NW_GAME_SWITCHES_UNSAVED(UNSAVED);
#undef UNSAVED
}

static void table(void)
{
    int count;
    const NwRow *rows = nw_rows(&count);
    NwMenuView v;
    start(&v, true);
    CHECK(count == NW_ROW_COUNT && !nw_row(-1) && !nw_row(count));
    for (int i = 0; i < count; i++) {
        const NwRow *r = &rows[i];
        CHECK(r->panel && r->panel[0] && r->name && r->name[0]);
        CHECK_ROW(r, r->id == i && nw_row(i) == r);
        CHECK_ROW(r, r->tab < NW_TAB_COUNT || r->tab == NW_TAB_NONE);
        CHECK_ROW(r, (r->kind == NW_KIND_SECTION) == (r->home == NW_HOME_NONE));
        CHECK_ROW(r, r->kind != NW_KIND_TOGGLE || (r->type == NW_TYPE_BOOL && nw_row_count(r, &v) == 2));
        CHECK_ROW(r, r->kind != NW_KIND_TOGGLE || !r->choice || r->choices == 2);
        CHECK_ROW(r, r->kind != NW_KIND_SLIDER || (r->type == NW_TYPE_INT && r->min < r->max && r->step > 0));
        CHECK_ROW(r, r->kind != NW_KIND_CHOICE || (nw_row_count(r, &v) >= 2 && nw_row_count(r, &v) <= NW_MENU_CHOICES));
        for (int j = 0; j < i; j++) {
            const NwRow *q = &rows[j];
            bool heads = r->kind == NW_KIND_SECTION, head = q->kind == NW_KIND_SECTION;
            CHECK_ROW(r, heads != head || strcmp(r->panel, q->panel) != 0 || strcmp(r->name, q->name) != 0);
            CHECK_ROW(r, heads || head || r->home != q->home || r->field != q->field);
        }
        if (r->kind == NW_KIND_SECTION) {
            int own = 0, shown[4] = { 0 };
            for (int j = i + 1; j < count && rows[j].kind != NW_KIND_SECTION; j++) {
                bool mine = strcmp(rows[j].panel, r->panel) == 0;
                own += mine;
                for (int k = 0; k < 4; k++) {
                    shown[k] += mine && nw_row_shown(&rows[j], k & 1, k & 2);
                }
            }
            CHECK_ROW(r, own > 0);
            for (int k = 0; k < 4; k++) {
                CHECK_ROW(r, nw_row_shown(r, k & 1, k & 2) == (shown[k] > 0));
            }
        }
    }
}

static int rows_of(size_t field)
{
    int count, n = 0;
    const NwRow *r = nw_rows(&count);
    for (int i = 0; i < count; i++) {
        n += r[i].home == NW_HOME_SETTINGS && r[i].field == field;
    }
    return n;
}

static int wanted(const char *name)
{
    static const char *const hidden[] = { "hub_gem" };
    for (size_t i = 0; i < SDL_arraysize(hidden); i++) {
        if (strcmp(name, hidden[i]) == 0) {
            return 0;
        }
    }
    return 1;
}

static void switches(void)
{
#define LISTED(type, f, def) CHECK(rows_of(offsetof(NwSettings, f)) == wanted(#f));
    NW_GAME_SWITCHES(LISTED)
    NW_GAME_SWITCHES_UNSAVED(LISTED)
#undef LISTED
    CHECK(rows_of(offsetof(NwSettings, hardware_speed)) == 1);
    CHECK(rows_of(offsetof(NwSettings, discord)) == 1);
    CHECK(rows_of(offsetof(NwSettings, updates)) == 1);
}

static char *file_text(const NwSettings *s)
{
    char path[1200];
    SDL_snprintf(path, sizeof(path), "%s%s", root, NW_PATHS_SETTINGS);
    return nw_settings_save(s, root) ? SDL_LoadFile(path, NULL) : NULL;
}

static int changed_line(const NwSettings *was, const NwSettings *now, char *word, size_t size)
{
    char *a = file_text(was), *b = file_text(now);
    int lines = 0;
    word[0] = '\0';
    CHECK(a && b);
    for (const char *p = a, *q = b; p && q && *p && *q;) {
        size_t m = strcspn(p, "\n"), n = strcspn(q, "\n");
        if (m != n || memcmp(p, q, n) != 0) {
            const char *is = SDL_strnstr(q, " = ", n);
            lines++;
            if (is) {
                size_t len = n - (size_t)(is + 3 - q), quoted = is[3] == '"';
                SDL_strlcpy(word, is + 3 + quoted, SDL_min(size, len - 2 * quoted + 1));
            }
        }
        p += m + (p[m] != '\0');
        q += n + (q[n] != '\0');
    }
    SDL_free(a);
    SDL_free(b);
    return lines;
}

static void in_file(const NwRow *r, const NwMenuView *v, const NwSettings *was, int value)
{
    NwMenuView back = *v, def = *v;
    char word[NW_GPU_NAME], buf[32];
    bool kept = saved(r->field);
    CHECK_ROW(r, nw_settings_equal(was, &v->s) == !kept);
    CHECK_ROW(r, changed_line(was, &v->s, word, sizeof(word)) == kept);
    nw_settings_defaults(&back.s);
    nw_settings_defaults(&def.s);
    CHECK_ROW(r, nw_settings_load(&back.s, root));
    CHECK_ROW(r, nw_row_get(r, &back) == (kept ? value : nw_row_get(r, &def)));
    if (!kept || r->kind == NW_KIND_SLIDER) {
        return;
    }
    if (r->type == NW_TYPE_BOOL) {
        CHECK_ROW(r, strcmp(word, value ? "true" : "false") == 0);
    } else if (strcmp(word, "0") != 0) {
        CHECK_ROW(r, SDL_strcasestr(nw_row_name(r, v, value, buf, sizeof(buf)), word));
    }
}

static void values(void)
{
    int count;
    const NwRow *r = nw_rows(&count);
    for (int i = 0; i < count; i++, r++) {
        NwMenuView v, clean;
        NwSettings was;
        int list[NW_MENU_CHOICES], n = 0;
        start(&v, true);
        clean = v;
        if (r->home != NW_HOME_SETTINGS) {
            memcpy(&was, &v.s, sizeof(was));
            CHECK_ROW(r, !nw_row_set(r, &v, &v.s, 0) && !nw_row_set(r, &v, &v.s, 1) && same(&was, &v.s));
            continue;
        }
        if (r->kind == NW_KIND_SLIDER) {
            list[n++] = r->min;
            list[n++] = (r->min + r->max) / 2;
            list[n++] = r->max;
        }
        for (int k = 0; r->kind != NW_KIND_SLIDER && k < SDL_min(nw_row_count(r, &v), NW_MENU_CHOICES); k++) {
            list[n++] = k;
        }
        for (int k = 0; k < n; k++) {
            CHECK_ROW(r, nw_row_set(r, &v, &v.s, list[(k + 1) % n]));
            memcpy(&was, &v.s, sizeof(was));
            CHECK_ROW(r, nw_row_set(r, &v, &v.s, list[k]) && nw_row_get(r, &v) == list[k]);
            in_file(r, &v, &was, list[k]);
            memcpy((char *)&was + r->field, (char *)&v.s + r->field, r->size);
            CHECK_ROW(r, same(&was, &v.s));
            CHECK_ROW(r, nw_row_set(r, &clean, &clean.s, list[k]) && same(&clean.s, &v.s));
            start(&clean, true);
        }
        memcpy(&was, &v.s, sizeof(was));
        if (r->kind == NW_KIND_SLIDER) {
            CHECK_ROW(r, nw_row_set(r, &v, &v.s, r->min - 1) && nw_row_get(r, &v) == r->min);
            CHECK_ROW(r, nw_row_set(r, &v, &v.s, r->max + 1) && nw_row_get(r, &v) == r->max);
        } else {
            CHECK_ROW(r, !nw_row_set(r, &v, &v.s, -1) && !nw_row_set(r, &v, &v.s, n) && same(&was, &v.s));
        }
    }
}

static void own(const NwMenuView *v, int id, const char *name)
{
    const NwRow *r = nw_row(id);
    NwSettings s;
    char buf[32];
    memcpy(&s, &v->s, sizeof(s));
    CHECK_ROW(r, nw_row_get(r, v) == -1);
    CHECK_ROW(r, strcmp(nw_row_name(r, v, -1, buf, sizeof(buf)), name) == 0);
    CHECK_ROW(r, !nw_row_set(r, v, &s, -1) && !nw_row_set(r, v, &s, nw_row_count(r, v)) && same(&s, &v->s));
    CHECK_ROW(r, nw_row_set(r, v, &s, 0) && !same(&s, &v->s));
}

static void own_values(bool facts)
{
    NwMenuView v;
    start(&v, facts);
    v.s.fps = 75;
    v.s.msaa = 3;
    v.s.aspect = 2.39f;
    v.s.hud = 1.6f;
    v.s.resolution = (NwResolution){ 1234, 567 };
    SDL_strlcpy(v.s.gpu, "Old Card", sizeof(v.s.gpu));
    own(&v, NW_ROW_FRAME_RATE, "75");
    own(&v, NW_ROW_MSAA, "3");
    own(&v, NW_ROW_ASPECT, "2.39");
    own(&v, NW_ROW_HUD, "1.6");
    own(&v, NW_ROW_RESOLUTION, "1234x567");
    own(&v, NW_ROW_GRAPHICS_CARD, "Old Card");
}

static bool named(int id, int index, const char *name)
{
    NwMenuView v;
    char buf[32];
    start(&v, true);
    return strcmp(nw_row_name(nw_row(id), &v, index, buf, sizeof(buf)), name) == 0;
}

static void names(void)
{
    int count;
    const NwRow *r = nw_rows(&count);
    for (int i = 0; i < count; i++) {
        CHECK_ROW(r + i, r[i].kind != NW_KIND_TOGGLE || (named(i, 0, "Off") && named(i, 1, "On") && named(i, 2, "")));
    }
    CHECK(named(NW_ROW_GEMS, 0, "Retail") && named(NW_ROW_GEMS, 1, "Enhanced"));
    CHECK(named(NW_ROW_MSAA, 0, "Off"));
    CHECK(named(NW_ROW_RESOLUTION, 1, "3840x2160") && named(NW_ROW_GRAPHICS_CARD, 2, "Slow Card"));
}

static void no_facts(void)
{
    static const int ids[] = { NW_ROW_RESOLUTION, NW_ROW_GRAPHICS_CARD };
    NwMenuView v;
    char buf[32];
    start(&v, false);
    for (size_t i = 0; i < SDL_arraysize(ids); i++) {
        const NwRow *r = nw_row(ids[i]);
        CHECK_ROW(r, nw_row_count(r, &v) == 1 && nw_row_get(r, &v) == 0);
        CHECK_ROW(r, SDL_strcasecmp(nw_row_name(r, &v, 0, buf, sizeof(buf)), "auto") == 0);
        CHECK_ROW(r, nw_row_set(r, &v, &v.s, 0) && !nw_row_set(r, &v, &v.s, 1) && nw_row_get(r, &v) == 0);
    }
    own_values(false);
}

static void save_rows(void)
{
    NwMenuView v;
    start(&v, true);
    v.save = (NwSaveOptions){ .music = 35, .sfx = 60 };
    CHECK(nw_row_get(nw_row(NW_ROW_MUSIC), &v) == 35 && nw_row_get(nw_row(NW_ROW_SFX), &v) == 60);
}

static void open_rows(void)
{
    int count;
    const NwRow *r = nw_rows(&count);
    NwMenuView v;
    start(&v, true);
    for (int k = 0; k < 2 * NW_WINDOW_MODES; k++) {
        v.s.window = (NwWindowMode)(k / 2);
        v.f.can_pick_card = k % 2;
        for (int i = 0; i < count; i++) {
            bool open = i == NW_ROW_RESOLUTION      ? v.s.window != NW_WINDOW_BORDERLESS
                        : i == NW_ROW_GRAPHICS_CARD ? v.f.can_pick_card
                                                    : true;
            CHECK_ROW(&r[i], nw_row_open(&r[i], &v) == open);
        }
    }
}

static void shown_rows(void)
{
    static const int play[] = { NW_ROW_DISCORD, NW_ROW_UPDATES };
    static const int nuworld[] = { NW_ROW_WARP_ROOM, NW_ROW_BOSS_PICS, NW_ROW_LEVEL_PREVIEWS, NW_ROW_HITBOXES };
    static const int always[] = { NW_ROW_WINDOW, NW_ROW_MUSIC, NW_ROW_AIR_INDICATOR, NW_ROW_HARDWARE_SPEED };
    for (int k = 0; k < 4; k++) {
        bool p = k & 1, n = k & 2;
        for (size_t i = 0; i < SDL_arraysize(play); i++) {
            CHECK_ROW(nw_row(play[i]), nw_row_shown(nw_row(play[i]), p, n) == p);
        }
        for (size_t i = 0; i < SDL_arraysize(nuworld); i++) {
            CHECK_ROW(nw_row(nuworld[i]), nw_row_shown(nw_row(nuworld[i]), p, n) == n);
        }
        for (size_t i = 0; i < SDL_arraysize(always); i++) {
            CHECK_ROW(nw_row(always[i]), nw_row_shown(nw_row(always[i]), p, n));
        }
    }
}

int main(int argc, char *argv[])
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_menurows <scratch dir>\n");
        return 2;
    }
    if (!nw_paths_remove_tree(argv[1]) || !SDL_CreateDirectory(argv[1])) {
        fprintf(stderr, "%s: %s\n", argv[1], SDL_GetError());
        return 1;
    }
    SDL_snprintf(root, sizeof(root), "%s/", argv[1]);
    table();
    switches();
    values();
    own_values(true);
    names();
    no_facts();
    save_rows();
    open_rows();
    shown_rows();
    if (failures) {
        fprintf(stderr, "menurows: %d checks failed\n", failures);
        return 1;
    }
    printf("menurows: all checks passed\n");
    return 0;
}
