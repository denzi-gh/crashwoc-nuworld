#include "menus/registry.h"

#include <SDL3/SDL.h>

static const NwChoice nw_row_offon[] = { { 0, "Off" }, { 1, "On" } };
static const NwChoice nw_row_looks[] = { { 0, "Retail" }, { 1, "Enhanced" } };
static const NwChoice nw_row_windows[] = { { NW_WINDOW_WINDOWED, "Windowed" },
                                           { NW_WINDOW_BORDERLESS, "Borderless" },
                                           { NW_WINDOW_FULLSCREEN, "Fullscreen" } };
static const NwChoice nw_row_resolutions[] = { { 0, "auto" } };
static const NwChoice nw_row_vsyncs[] = { { NW_VSYNC_OFF, "Off" },
                                          { NW_VSYNC_ON, "On" },
                                          { NW_VSYNC_ADAPTIVE, "Adaptive" } };
static const NwChoice nw_row_rates[] = { { 0, "Display refresh" }, { 60, "60" }, { 120, "120" }, { 240, "240" } };
static const NwChoice nw_row_aspects[] = { { 0, "auto" },
                                           { 4.0f / 3.0f, "4:3" },
                                           { 16.0f / 9.0f, "16:9" },
                                           { 16.0f / 10.0f, "16:10" },
                                           { 21.0f / 9.0f, "21:9" },
                                           { 32.0f / 9.0f, "32:9" } };
static const NwChoice nw_row_huds[] = { { 0, "at the edges" },
                                        { 16.0f / 9.0f, "inside 16:9" },
                                        { 4.0f / 3.0f, "inside 4:3" } };
static const NwChoice nw_row_cards[] = { { 0, "Auto" } };
static const NwChoice nw_row_scales[] = { { 0, "auto" }, { 1, "1x (PS2)" }, { 2, "2x" }, { 3, "3x" }, { 4, "4x" },
                                          { 5, "5x" },   { 6, "6x" },       { 7, "7x" }, { 8, "8x" } };
static const NwChoice nw_row_samples[] = { { 0, "Off" }, { 2, "2x" }, { 4, "4x" }, { 8, "8x" } };
static const NwChoice nw_row_filters[] = { { NW_FILTER_RETAIL, "Retail" },
                                           { NW_FILTER_NEAREST, "Nearest" },
                                           { NW_FILTER_BILINEAR, "Bilinear" } };
static const NwChoice nw_row_prompts[] = { { NW_PROMPTS_AUTO, "Auto" },
                                           { NW_PROMPTS_XBOX, "Xbox" },
                                           { NW_PROMPTS_PLAYSTATION, "PlayStation" },
                                           { NW_PROMPTS_NINTENDO, "Nintendo" },
                                           { NW_PROMPTS_DECK, "Steam Deck" },
                                           { NW_PROMPTS_KEYBOARD, "Keyboard" } };

_Static_assert(SDL_arraysize(nw_row_windows) == NW_WINDOW_MODES, "a name per window mode");
_Static_assert(SDL_arraysize(nw_row_vsyncs) == NW_VSYNC_MODES, "a name per vsync mode");
_Static_assert(SDL_arraysize(nw_row_scales) == NW_BACKEND_SCALE_MAX + 1, "a name per scale");
_Static_assert(SDL_arraysize(nw_row_filters) == NW_FILTERS, "a name per filter");
_Static_assert(SDL_arraysize(nw_row_prompts) == NW_PROMPT_STYLES, "a name per prompt style");

#define NW_ROW_IN_SETTINGS NwSettings
#define NW_ROW_IN_SAVE NwSaveOptions
#define NW_ROW_FIELD(in, f) \
    .field = offsetof(in, f), .size = sizeof(((in *)0)->f), \
    .type = _Generic(((in *)0)->f, \
        bool: NW_TYPE_BOOL, \
        int: NW_TYPE_INT, \
        unsigned: NW_TYPE_INT, \
        float: NW_TYPE_FLOAT, \
        char *: NW_TYPE_TEXT, \
        NwResolution: NW_TYPE_SIZE)
#define NW_CHOICES(list) .choice = list, .choices = SDL_arraysize(list)
#define NW_ROW_SECTION(id_, tab_, panel_, name_, ...) \
    [NW_ROW_##id_] = { .id = NW_ROW_##id_, .tab = NW_TAB_##tab_, .panel = panel_, .name = name_, __VA_ARGS__ },
#define NW_ROW_SETTING(id_, tab_, kind_, home_, when_, run_, panel_, name_, field_, ...) \
    [NW_ROW_##id_] = { .id = NW_ROW_##id_, .tab = NW_TAB_##tab_, .kind = NW_KIND_##kind_, .home = NW_HOME_##home_, \
                       .when = NW_WHEN_##when_, .run = NW_RUN_##run_, .panel = panel_, .name = name_, \
                       NW_ROW_FIELD(NW_ROW_IN_##home_, field_), __VA_ARGS__ },

static const NwRow nw_row_table[NW_ROW_COUNT] = { NW_ROWS(NW_ROW_SECTION, NW_ROW_SETTING) };

const NwRow *nw_rows(int *count)
{
    *count = NW_ROW_COUNT;
    return nw_row_table;
}

const NwRow *nw_row(int id)
{
    return id >= 0 && id < NW_ROW_COUNT ? &nw_row_table[id] : NULL;
}

bool nw_row_shown(const NwRow *r, bool play, bool nuworld)
{
    return r->shown == NW_MENU_PLAY ? play : r->shown != NW_MENU_NUWORLD || nuworld;
}

bool nw_row_open(const NwRow *r, const NwMenuView *v)
{
    return r->id == NW_ROW_RESOLUTION      ? v->s.window != NW_WINDOW_BORDERLESS
           : r->id == NW_ROW_GRAPHICS_CARD ? v->f.can_pick_card
                                           : true;
}

int nw_row_count(const NwRow *r, const NwMenuView *v)
{
    int more = r->id == NW_ROW_RESOLUTION ? v->f.resolutions : r->id == NW_ROW_GRAPHICS_CARD ? v->f.cards : 0;
    return r->kind == NW_KIND_TOGGLE ? 2 : r->choices + more;
}

static const void *nw_row_field(const NwRow *r, const NwMenuView *v)
{
    return (r->home == NW_HOME_SAVE ? (const char *)&v->save : (const char *)&v->s) + r->field;
}

static NwResolution nw_row_resolution(const NwRow *r, const NwMenuView *v, int index)
{
    return index < r->choices ? (NwResolution){ 0, 0 } : v->f.resolution[index - r->choices];
}

static const char *nw_row_text(const NwRow *r, const NwMenuView *v, int index)
{
    return index < r->choices ? "auto" : v->f.card[index - r->choices];
}

static bool nw_row_is(const NwRow *r, const NwMenuView *v, const void *field, int index)
{
    if (r->type == NW_TYPE_SIZE) {
        NwResolution a = *(const NwResolution *)field, b = nw_row_resolution(r, v, index);
        return a.w == b.w && a.h == b.h;
    }
    if (r->type == NW_TYPE_TEXT) {
        return SDL_strcmp(field, nw_row_text(r, v, index)) == 0;
    }
    float value = r->type == NW_TYPE_BOOL    ? *(const bool *)field
                  : r->type == NW_TYPE_FLOAT ? *(const float *)field
                                             : (float)*(const int *)field;
    return SDL_fabsf(value - r->choice[index].value) < 0.001f;
}

int nw_row_get(const NwRow *r, const NwMenuView *v)
{
    const void *field = nw_row_field(r, v);
    if (r->kind == NW_KIND_TOGGLE) {
        return *(const bool *)field;
    }
    if (r->kind == NW_KIND_SLIDER) {
        return *(const int *)field;
    }
    for (int i = 0, n = nw_row_count(r, v); i < n; i++) {
        if (nw_row_is(r, v, field, i)) {
            return i;
        }
    }
    return -1;
}

bool nw_row_set(const NwRow *r, const NwMenuView *v, NwSettings *s, int value)
{
    void *field = (char *)s + r->field;
    if (r->home != NW_HOME_SETTINGS) {
        return false;
    }
    if (r->kind == NW_KIND_SLIDER) {
        *(int *)field = SDL_clamp(value, r->min, r->max);
        return true;
    }
    if (value < 0 || value >= nw_row_count(r, v)) {
        return false;
    }
    if (r->kind == NW_KIND_TOGGLE) {
        *(bool *)field = value != 0;
    } else if (r->type == NW_TYPE_SIZE) {
        *(NwResolution *)field = nw_row_resolution(r, v, value);
    } else if (r->type == NW_TYPE_TEXT) {
        SDL_memset(field, 0, r->size);
        SDL_strlcpy(field, nw_row_text(r, v, value), r->size);
    } else if (r->type == NW_TYPE_BOOL) {
        *(bool *)field = r->choice[value].value != 0.0f;
    } else if (r->type == NW_TYPE_FLOAT) {
        *(float *)field = r->choice[value].value;
    } else {
        *(int *)field = (int)r->choice[value].value;
    }
    return true;
}

const char *nw_row_name(const NwRow *r, const NwMenuView *v, int index, char *buf, size_t size)
{
    const void *field = nw_row_field(r, v);
    if (index >= nw_row_count(r, v)) {
        return "";
    }
    if (index >= 0 && r->kind == NW_KIND_TOGGLE) {
        return (r->choice ? r->choice : nw_row_offon)[index].name;
    }
    if (index >= 0 && index < r->choices) {
        return r->choice[index].name;
    }
    if (r->type == NW_TYPE_TEXT) {
        return index < 0 ? field : nw_row_text(r, v, index);
    }
    if (r->type == NW_TYPE_SIZE) {
        NwResolution res = index < 0 ? *(const NwResolution *)field : nw_row_resolution(r, v, index);
        SDL_snprintf(buf, size, "%dx%d", res.w, res.h);
        return buf;
    }
    if (r->type == NW_TYPE_FLOAT) {
        SDL_snprintf(buf, size, "%.4g", *(const float *)field);
        return buf;
    }
    if (r->type == NW_TYPE_INT) {
        SDL_snprintf(buf, size, "%d", *(const int *)field);
        return buf;
    }
    return "";
}
