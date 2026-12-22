#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "frontend/menulink.h"
#include "frontend/video.h"
#include "menus/link.h"

#define TOGETHER 300000

static int failures;

#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static NwMenuFacts facts;
static NwWindowMode sizes_of;
static int sizes_read;

const NwMenuFacts *nw_video_facts(NwWindowMode mode, bool sizes)
{
    if (sizes) {
        sizes_of = mode;
        sizes_read++;
    }
    return &facts;
}

static int value_of(int row)
{
    NwMenuView v;
    memset(&v, 0, sizeof(v));
    nw_link_view(&v);
    return nw_row_get(nw_row(row), &v);
}

static void before_the_first(void)
{
    static const char zero[sizeof(NwMenuView)];
    NwMenuView v;
    NwLinkChange c;
    memset(&v, 0, sizeof(v));
    nw_link_view(&v);
    CHECK(memcmp(&v, zero, sizeof(v)) == 0 && !nw_link_take(&c) && !nw_link_open());
    CHECK(nw_link_ask(NW_ROW_MASTER, 40) && value_of(NW_ROW_MASTER) == 40);
    CHECK(nw_link_take(&c) && c.row == NW_ROW_MASTER && c.value == 40 && !nw_link_take(&c));
}

static void order(void)
{
    NwSettings s;
    NwLinkChange c;
    nw_settings_defaults(&s);
    nw_link_publish(&s, &facts);
    CHECK(value_of(NW_ROW_MASTER) == s.master_volume && value_of(NW_ROW_VOICE) == s.voice_volume);
    CHECK(nw_link_ask(NW_ROW_MASTER, 10) && nw_link_ask(NW_ROW_VOICE, 20) && nw_link_ask(NW_ROW_MASTER, 30));
    CHECK(value_of(NW_ROW_MASTER) == 30 && value_of(NW_ROW_VOICE) == 20);
    nw_link_publish(&s, &facts);
    CHECK(value_of(NW_ROW_MASTER) == 30 && value_of(NW_ROW_VOICE) == 20);
    CHECK(nw_link_take(&c) && c.row == NW_ROW_MASTER && c.value == 10);
    CHECK(nw_link_take(&c) && c.row == NW_ROW_VOICE && c.value == 20);
    s.voice_volume = 20;
    s.master_volume = 10;
    CHECK(value_of(NW_ROW_MASTER) == 30);
    nw_link_publish(&s, &facts);
    CHECK(value_of(NW_ROW_MASTER) == 30 && value_of(NW_ROW_VOICE) == 20);
    CHECK(nw_link_take(&c) && c.row == NW_ROW_MASTER && c.value == 30 && !nw_link_take(&c));
    s.master_volume = 30;
    nw_link_publish(&s, &facts);
    s.master_volume = 70;
    nw_link_publish(&s, &facts);
    CHECK(value_of(NW_ROW_MASTER) == 70);
}

static void full(void)
{
    NwSettings s;
    NwLinkChange c;
    nw_settings_defaults(&s);
    nw_link_publish(&s, &facts);
    for (int i = 0; i < NW_LINK_CHANGES; i++) {
        CHECK(nw_link_ask(NW_ROW_MASTER, i));
    }
    CHECK(!nw_link_ask(NW_ROW_MASTER, 99) && !nw_link_ask(NW_ROW_VOICE, 10));
    CHECK(value_of(NW_ROW_MASTER) == NW_LINK_CHANGES - 1 && value_of(NW_ROW_VOICE) == s.voice_volume);
    CHECK(nw_link_take(&c) && c.value == 0 && !nw_link_ask(NW_ROW_MASTER, 99));
    nw_link_publish(&s, &facts);
    CHECK(nw_link_ask(NW_ROW_MASTER, 99) && !nw_link_ask(NW_ROW_MASTER, 98));
    for (int i = 1; i <= NW_LINK_CHANGES; i++) {
        CHECK(nw_link_take(&c) && c.value == (i < NW_LINK_CHANGES ? i : 99));
    }
    CHECK(!nw_link_take(&c));
    nw_link_publish(&s, &facts);
}

typedef struct Taker {
    int last, taken, wrong;
    SDL_AtomicInt all;
} Taker;

static int SDLCALL take_all(void *user)
{
    Taker *t = user;
    NwSettings s;
    nw_settings_defaults(&s);
    for (bool more = true; more;) {
        NwLinkChange c;
        more = !SDL_GetAtomicInt(&t->all);
        while (nw_link_take(&c)) {
            t->wrong += c.row != NW_ROW_FRAME_RATE || c.value != (t->last + 1) % 4;
            t->last = c.value;
            t->taken++;
        }
        const NwMenuView v = { .s = s };
        nw_row_set(nw_row(NW_ROW_FRAME_RATE), &v, &s, SDL_max(t->last, 0));
        nw_link_publish(&s, &facts);
    }
    return 0;
}

static void two_threads(void)
{
    Taker t = { .last = -1 };
    int wrong = 0;
    SDL_Thread *thread = SDL_CreateThread(take_all, "taker", &t);
    CHECK(thread != NULL);
    for (int i = 0; thread && i < TOGETHER; i++) {
        while (!nw_link_ask(NW_ROW_FRAME_RATE, i % 4)) {
            SDL_CPUPauseInstruction();
        }
        wrong += value_of(NW_ROW_FRAME_RATE) != i % 4;
    }
    SDL_SetAtomicInt(&t.all, 1);
    SDL_WaitThread(thread, NULL);
    CHECK(t.taken == TOGETHER && t.wrong == 0 && wrong == 0);
}

static void set(NwSettings *s, int row, int value)
{
    NwMenuView v = { .s = *s, .f = facts };
    CHECK(nw_row_set(nw_row(row), &v, s, value));
}

static void frames(void)
{
    static NwSettings s;
    nw_settings_defaults(&s);
    set(&s, NW_ROW_WINDOW, NW_WINDOW_WINDOWED);
    sizes_read = 0;
    nw_menulink_start(&s, true);
    CHECK(sizes_read == 1 && sizes_of == NW_WINDOW_WINDOWED && value_of(NW_ROW_MASTER) == s.master_volume);
    nw_menulink_frame(1000);
    CHECK(sizes_read == 1);
    nw_link_set_open(true);
    CHECK(nw_link_ask(NW_ROW_MASTER, 30));
    nw_menulink_frame(1016);
    CHECK(s.master_volume == 30 && value_of(NW_ROW_MASTER) == 30 && sizes_read == 2);
    s.master_volume = 80;
    nw_menulink_frame(1032);
    CHECK(s.master_volume == 80 && value_of(NW_ROW_MASTER) == 80);
    nw_link_set_open(false);
    nw_menulink_frame(1048);
    CHECK(sizes_read == 3);

    NwMenuView v;
    nw_link_view(&v);
    CHECK(v.f.play && v.f.cards == facts.cards && v.f.resolutions == facts.resolutions);
    nw_menulink_start(&s, false);
    nw_link_view(&v);
    CHECK(!v.f.play);
}

static void held(void)
{
    static NwSettings s;
    int applied = 0;
    nw_settings_defaults(&s);
    set(&s, NW_ROW_WINDOW, NW_WINDOW_WINDOWED);
    set(&s, NW_ROW_RESOLUTION, 0);
    nw_menulink_start(&s, true);
    nw_link_set_open(true);
    NwSettings was = s;
    for (int i = 0; i < 90; i++) {
        const uint64_t ms = 5000 + (uint64_t)i * 16;
        if (i < 20) {
            CHECK(nw_link_ask(NW_ROW_RESOLUTION, 1 + i % facts.resolutions));
        }
        if (i == 25) {
            CHECK(nw_link_ask(NW_ROW_MASTER, 20));
        }
        nw_menulink_frame(ms);
        CHECK(value_of(NW_ROW_RESOLUTION) == 1 + SDL_min(i, 19) % facts.resolutions);
        CHECK(i != 25 || (s.master_volume == 20 && s.resolution.w == was.resolution.w));
        CHECK((s.resolution.w != was.resolution.w) == (i == 19 + 32));
        applied += s.resolution.w != was.resolution.w;
        was = s;
    }
    CHECK(applied == 1 && s.resolution.w == facts.resolution[19 % facts.resolutions].w);

    CHECK(nw_link_ask(NW_ROW_WINDOW, NW_WINDOW_BORDERLESS));
    nw_menulink_frame(9000);
    CHECK(s.window == NW_WINDOW_WINDOWED && value_of(NW_ROW_WINDOW) == NW_WINDOW_BORDERLESS);
    CHECK(sizes_of == NW_WINDOW_BORDERLESS);
    nw_menulink_frame(9499);
    CHECK(s.window == NW_WINDOW_WINDOWED);
    nw_menulink_frame(9500);
    CHECK(s.window == NW_WINDOW_BORDERLESS && value_of(NW_ROW_WINDOW) == NW_WINDOW_BORDERLESS);

    CHECK(nw_link_ask(NW_ROW_WINDOW, NW_WINDOW_WINDOWED));
    nw_menulink_frame(9600);
    CHECK(nw_link_ask(NW_ROW_RESOLUTION, 2) && nw_link_ask(NW_ROW_VOICE, 40));
    nw_menulink_finish();
    CHECK(s.window == NW_WINDOW_WINDOWED && s.resolution.w == facts.resolution[1].w && s.voice_volume == 40);
    nw_link_set_open(false);
}

static bool moves(const NwSettings *s, const NwMovement *m)
{
    return memcmp(&s->movement, m, sizeof(*m)) == 0;
}

static void custom(void)
{
    static NwSettings s;
    NwMenuView v;
    nw_settings_defaults(&s);
    set(&s, NW_ROW_PROFILE, NW_MOVEMENT_PROFILE_NHANCED);
    nw_menulink_start(&s, true);
    CHECK(nw_link_ask(NW_ROW_PROFILE, NW_MOVEMENT_PROFILE_CUSTOM) && value_of(NW_ROW_PROFILE) == 1);
    nw_menulink_frame(100);
    CHECK(value_of(NW_ROW_PROFILE) == NW_MOVEMENT_PROFILE_NHANCED);

    s.movement.monkey_bar_speed += 1;
    NwMovement mine = s.movement;
    nw_menulink_frame(116);
    nw_link_view(&v);
    CHECK(value_of(NW_ROW_PROFILE) == NW_MOVEMENT_PROFILE_CUSTOM && memcmp(&v.f.custom, &mine, sizeof(mine)) == 0);
    CHECK(nw_link_ask(NW_ROW_PROFILE, NW_MOVEMENT_PROFILE_RETAIL));
    nw_menulink_frame(132);
    CHECK(value_of(NW_ROW_PROFILE) == NW_MOVEMENT_PROFILE_RETAIL && !moves(&s, &mine));
    CHECK(nw_link_ask(NW_ROW_PROFILE, NW_MOVEMENT_PROFILE_NHANCED));
    nw_menulink_frame(148);
    CHECK(nw_link_ask(NW_ROW_PROFILE, NW_MOVEMENT_PROFILE_CUSTOM));
    nw_menulink_frame(164);
    CHECK(moves(&s, &mine) && value_of(NW_ROW_PROFILE) == NW_MOVEMENT_PROFILE_CUSTOM);

    s.movement.monkey_bar_speed += 1;
    mine = s.movement;
    CHECK(nw_link_ask(NW_ROW_PROFILE, NW_MOVEMENT_PROFILE_RETAIL));
    nw_menulink_frame(180);
    CHECK(!moves(&s, &mine) && nw_link_ask(NW_ROW_PROFILE, NW_MOVEMENT_PROFILE_CUSTOM));
    nw_menulink_frame(196);
    CHECK(moves(&s, &mine));
}

int main(void)
{
    facts.resolutions = 12;
    for (int i = 0; i < facts.resolutions; i++) {
        facts.resolution[i] = (NwResolution){ 2560 - 80 * i, 1440 - 40 * i };
    }
    before_the_first();
    order();
    full();
    two_threads();
    frames();
    held();
    custom();
    if (failures) {
        fprintf(stderr, "menulink: %d checks failed\n", failures);
        return 1;
    }
    printf("menulink: all checks passed\n");
    return 0;
}
