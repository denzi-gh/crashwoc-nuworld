#include <stdio.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "game/creature.h"
#include "game/game.h"
#include "game/gametypes.h"
#include "gameplay/gameplay.h"
#include "gameplay/menupaint.h"
#include "gameplay/menusave.h"
#include "gameplay/nativemenu.h"
#include "gfx/packet.h"
#include "gfx/rndr.h"
#include "menulayout.h"
#include "menus/menu.h"
#include "menus/progress.h"
#include "menus/question.h"
#include "nu3d/nucamera.h"
#include "nu3d/numtl.h"
#include "nu3d/nurndr.h"
#include "nu3d/nutex.h"
#include "nu3d/nuvport.h"
#include "numath/nutrig.h"
#include "nups2/ps2ctl.h"
#include "port/menu.h"
#include "port/rev.h"
#include "port/text3d.h"
#include "shim/shim.h"

extern struct game_s Game;
extern s32 LANGUAGEOPTION, TimeTrial, Level, Paused, fadeval, editor_active, ForceRestart;
extern s32 cutmovie, new_mode, new_level, stick_bits, stick_bits_db, pause_dir;
extern s32 GameMode, LivesLost, Bonus, Death, GemPath, qseed, sapphire_relics, gold_relics, platinum_relics;
extern int nw_hz, no_default_font, PS2_REZ_W, PS2_REZ_H, PS2_VCNTR_X, PS2_VCNTR_Y;
extern struct numtx_s numtx_identity;
extern struct numtl_s *pause_src_mtl;
extern struct cursor_s Cursor;
extern struct nupad_s *Pad[2];
extern struct ldata_s *LDATA, LData[44];
extern char *LevelName[44][6];
extern char *tRESUME[6], *tOPTIONS[6], *tWARPROOM[6], *tQUIT[6], *tRESTARTTRIAL[6], *tYES[6], *tNO[6];
extern char *tCRYSTALS[6], *tGEMS[6], *tRELICS[6];
void GetMenuInfo(struct cursor_s *cursor);
void ProcMenu(struct cursor_s *cursor, struct nupad_s *pad);
void NewMenu(struct cursor_s *cursor, s32 menu, s32 y, s32 level);
void DoInput(void);
void GameTiming(void);
void OpenGame(void);
void CalculateGamePercentage(struct game_s *game);
s32 HubFromLevel(s32 level);
s32 NuPs2ReadPad(struct nupad_s *pad);
int scePadPortOpen(int port, int slot, void *addr);
void NuRndrEndScene(void);
void NuCameraSet(struct nucamera_s *cam);
void InitPauseRender(void);
void HandlePauseRender(void);

static int failures;
#define CHECK(cond) \
    do { \
        if (!(cond)) { \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
            failures++; \
        } \
    } while (0)

static bool quit_event(void)
{
    /* Peep directly: no window or video event pump is needed. */
    SDL_Event event;
    return SDL_PeepEvents(&event, 1, SDL_GETEVENT, SDL_EVENT_QUIT, SDL_EVENT_QUIT) == 1;
}

static struct cursor_s open_menu(int menu)
{
    struct cursor_s cursor = { 0 };
    cursor.menu = menu;
    cursor.item_frame = 1;
    GetMenuInfo(&cursor);
    cursor.y = cursor.y_max;
    fadeval = editor_active = ForceRestart = stick_bits = stick_bits_db = 0;
    cutmovie = new_mode = new_level = -1;
    Paused = menu == 3 ? 25 : 0;
    Level = 1;
    Game.language = 3;
    SDL_FlushEvent(SDL_EVENT_QUIT);
    return cursor;
}

#define UP 0x1000
#define DOWN 0x4000
#define CROSS 0x40
#define TRIANGLE 0x10
#define SQUARE 0x80
#define CIRCLE 0x20
#define START 0x800
#define FULL (nw_hz == 60 ? 30 : 25)

static struct nupad_s game_pad;

static void tick(uint16_t buttons)
{
    nw_pad_set(&(NwPadInput){ .buttons = buttons, .lx = 128, .ly = 128, .rx = 128, .ry = 128 });
    DoInput();
    GameTiming();
    ProcMenu(&Cursor, Pad[0]);
}

static void tap(uint16_t buttons)
{
    tick(buttons);
    tick(0);
}

static void ticks(int n)
{
    while (n-- > 0) {
        tick(0);
    }
}

static void play(int level)
{
    static bool opened;
    if (!opened) {
        static u8 dma[0x140];
        opened = true;
        game_pad.actalign[1] = 1;
        CHECK(scePadPortOpen(0, 0, (void *)(((nuintptr)dma + 0x3F) & ~(nuintptr)0x3F)) == 1);
        CHECK(scePadPortOpen(1, 0, (void *)(((nuintptr)dma + 0x3F) & ~(nuintptr)0x3F)) == 1);
    }
    Pad[0] = &game_pad;
    game_pad.port = 0;
    memset(&Cursor, 0, sizeof(Cursor));
    Cursor.menu = Cursor.new_menu = -1;
    Level = level;
    LDATA = &LData[level];
    player = &Character[0];
    fadeval = editor_active = pause_dir = Paused = TimeTrial = GameMode = 0;
    cutmovie = new_mode = new_level = -1;
    Game.language = 0;
    nw_profile.native_menus = true;
    for (int i = 0; i < 40; i++) {
        NuPs2ReadPad(&game_pad);
    }
    ticks(2);
    SDL_FlushEvent(SDL_EVENT_QUIT);
    CHECK(Cursor.menu == -1 && Paused == 0 && game_pad.valid);
}

static void pause(void)
{
    tick(START);
    CHECK(Cursor.menu == NW_MENU_NATIVE && Paused == 1);
    ticks(FULL + 2);
    CHECK(Cursor.menu == NW_MENU_NATIVE && Paused == FULL && pause_dir == 0);
}

static void resumed(void)
{
    CHECK(pause_dir == 2);
    for (int i = 0; i < FULL - 1; i++) {
        CHECK(Cursor.menu == NW_MENU_NATIVE);
        tick(i & 1 ? CROSS : 0);
    }
    ticks(2);
    CHECK(Cursor.menu == -1 && Paused == 0 && pause_dir == 0 && new_level == -1 && new_mode == -1);
}

static void switched_off(void)
{
    play(14);
    nw_profile.native_menus = false;
    tick(START);
    CHECK(Cursor.menu == 3 && Paused == 1);
    nw_profile.native_menus = true;
    ticks(FULL + 2);
    CHECK(Cursor.menu == 3 && !nw_native_on() && !nw_native_open(NW_SCREEN_PAUSE, 0));
    tick(SQUARE);
    CHECK(game_pad.paddata_db == SQUARE);
    tick(START);
    ticks(FULL + 1);
    CHECK(Cursor.menu == -1);

    play(14);
    Game.language = 'c';
    tick(START);
    CHECK(Cursor.menu == 3 && !nw_native_on());
    Game.language = 0;
}

static void native_pause(void)
{
    play(14);
    Cursor.remember[NW_MENU_NATIVE].y = 77;
    s32 seed = qseed;
    tick(START);
    CHECK(Cursor.menu == NW_MENU_NATIVE && Paused == 1);
    for (int i = 0; i < FULL - 2; i++) {
        tick(i & 1 ? CROSS : DOWN);
    }
    CHECK(Cursor.menu == NW_MENU_NATIVE && Paused == FULL - 1 && pause_dir == 1);
    ticks(3);
    nw_profile.native_menus = false;
    Game.language = 2;
    ticks(3);
    CHECK(Cursor.menu == NW_MENU_NATIVE && nw_native_on());
    Game.language = 0;
    tick(CROSS);
    resumed();
    CHECK(!nw_native_on());
    nw_profile.native_menus = true;

    pause();
    tick(START);
    resumed();
    pause();
    tick(TRIANGLE);
    resumed();
    CHECK(qseed == seed);

    pause();
    tick(SQUARE | CIRCLE);
    CHECK(!(game_pad.paddata_db & (SQUARE | CIRCLE)) && Cursor.menu == NW_MENU_NATIVE);
    tap(DOWN);
    tick(CROSS);
    CHECK(Cursor.menu == 4 && Paused == FULL);
    ticks(3);
    tick(TRIANGLE);
    CHECK(Cursor.menu == NW_MENU_NATIVE);
    ticks(2);
    tick(CROSS);
    resumed();

    pause();
    tap(DOWN);
    tap(DOWN);
    tap(CROSS);
    CHECK(new_level == -1 && Cursor.menu == NW_MENU_NATIVE);
    tick(START);
    resumed();
    CHECK(Cursor.remember[NW_MENU_NATIVE].y == 77);
}

static void native_actions(void)
{
    play(14);
    pause();
    tap(DOWN);
    tap(DOWN);
    tap(CROSS);
    tap(CROSS);
    CHECK(new_level == -1);
    tap(CROSS);
    tap(DOWN);
    tap(CROSS);
    CHECK(new_level == 0x25 && Cursor.menu == NW_MENU_NATIVE && Paused == FULL);
    new_level = 1;
    tap(CROSS);
    tap(DOWN);
    tap(CROSS);
    CHECK(new_level == 1 && Cursor.menu == NW_MENU_NATIVE);

    play(0x25);
    pause();
    tap(UP);
    tap(UP);
    tap(CROSS);
    tap(UP);
    tap(CROSS);
    CHECK(new_level == 0x23 && new_mode == -1);

    play(14);
    pause();
    if (nw_menu_desktop()) {
        tap(UP);
        tap(CROSS);
        CHECK(!quit_event());
        tap(DOWN);
        tap(CROSS);
        CHECK(quit_event() && !quit_event() && new_level == -1);
        tap(CROSS);
        CHECK(!quit_event());
    }

    play(14);
    TimeTrial = 1;
    LivesLost = 4;
    Bonus = 2;
    Death = 1;
    GemPath = 1;
    pause();
    tick(CROSS);
    CHECK(new_mode == GameMode && new_level == -1 && LivesLost == 0 && Bonus == 0 && Death == 0 && GemPath == 0);
    new_mode = -1;
    tap(CROSS);
    CHECK(new_mode == -1);
}

static void native_from_outside(void)
{
    play(14);
    s32 *const blocks[] = { &fadeval, &editor_active, &new_level, &new_mode, &cutmovie };
    for (size_t i = 0; i < SDL_arraysize(blocks); i++) {
        s32 was = *blocks[i];
        *blocks[i] = 1;
        CHECK(!nw_native_open(NW_SCREEN_PAUSE, 0) && Cursor.menu == -1 && pause_dir == 0);
        *blocks[i] = was;
    }
    Cursor.wait = 3;
    CHECK(!nw_native_open(NW_SCREEN_PAUSE, 0));
    Cursor.wait = 0;
    CHECK(nw_native_open(NW_SCREEN_QUESTION, NW_ASK_WARP_ROOM));
    CHECK(Cursor.menu == NW_MENU_NATIVE && pause_dir == 1 && !nw_native_open(NW_SCREEN_PAUSE, 0));
    ticks(FULL + 2);
    CHECK(Paused == FULL && Cursor.menu == NW_MENU_NATIVE);
    tick(TRIANGLE);
    resumed();

    play(0x23);
    NewMenu(&Cursor, 0, -1, -1);
    Cursor.y = 1;
    CHECK(nw_native_open(NW_SCREEN_PAUSE, 0) && Cursor.menu == NW_MENU_NATIVE && Paused == 0);
    ticks(3);
    tick(START);
    CHECK(Cursor.menu == 0 && Cursor.y == 1 && Paused == 0 && pause_dir == 0);
    tick(CROSS);
    CHECK(Cursor.menu == 0);
    ticks(3);
    CHECK(Cursor.menu == 0);
}

static void native_disturbed(void)
{
    play(14);
    pause();
    game_pad.port = 1;
    ticks(5);
    CHECK(!game_pad.valid);
    CHECK(Cursor.menu == NW_MENU_NATIVE && Paused == FULL);
    Pad[0] = NULL;
    ProcMenu(&Cursor, NULL);
    CHECK(Cursor.menu == NW_MENU_NATIVE);
    Pad[0] = &game_pad;
    game_pad.port = 0;
    ticks(20);
    tick(CROSS);
    resumed();

    game_pad.port = 1;
    ticks(3);
    CHECK(Cursor.menu == NW_MENU_NATIVE && Paused == 3);
    game_pad.port = 0;
    ticks(FULL + 20);
    tap(DOWN);
    Cursor.menu = 5;
    ProcMenu(&Cursor, NULL);
    CHECK(Cursor.menu == 5);
    Cursor.menu = 3;
    Cursor.y = 0;
    Cursor.item_frame = 1;
    game_pad.paddata_db = CROSS;
    ProcMenu(&Cursor, &game_pad);
    CHECK(Cursor.menu == NW_MENU_NATIVE && pause_dir == 0);
    ticks(2);
    tick(CROSS);
    resumed();

    pause();
    Cursor.button_lock = 5;
    tick(CROSS);
    CHECK(pause_dir == 0);
    ticks(5);
    tick(CROSS);
    resumed();
}

static bool kept(void)
{
    nw_packet_reset(nw_rndr_packet());
    HandlePauseRender();
    bool keep = nw_rndr_packet()->keep;
    NuRndrSwapStreamBuffers();
    return keep;
}

static void kept_frames(void)
{
    for (int native = 0; native < 2; native++) {
        play(14);
        nw_profile.native_menus = native;
        CHECK(!kept());
        tick(START);
        CHECK(kept());
        for (int i = 0; i < FULL + 2; i++) {
            tick(0);
            CHECK(!kept());
        }
        tick(START);
        for (int i = 0; i < FULL + 2; i++) {
            CHECK(!kept());
            tick(0);
        }
        CHECK(Paused == 0);
    }
    nw_profile.native_menus = true;
}

static bool snapshot(bool native, NwCmd *rect)
{
    play(14);
    nw_profile.native_menus = native;
    HandlePauseRender();
    tick(START);
    HandlePauseRender();
    NwPacket *p = nw_rndr_packet();
    bool drawn = false;
    for (uint32_t i = 0; i < p->ncmds; i++) {
        if (p->cmds[i].op == NW_CMD_RECT && p->cmds[i].material == pause_src_mtl) {
            *rect = p->cmds[i];
            drawn = true;
        }
    }
    NuRndrSwapStreamBuffers();
    return drawn;
}

static void whole_picture(void)
{
    PS2_REZ_W = 896;
    PS2_REZ_H = 512;
    PS2_VCNTR_X = PS2_VCNTR_Y = 0x800;
    no_default_font = 1;
    NuTexInit();
    NuMtlInit();
    NuTrigInit();
    NuRndrInitEx(0x10000);
    memset(&numtx_identity, 0, sizeof(numtx_identity));
    numtx_identity._00 = numtx_identity._11 = numtx_identity._22 = numtx_identity._33 = 1.0f;
    NuVpInit();
    struct nucamera_s *cam = NuCameraCreate();
    cam->mtx = numtx_identity;
    NuCameraSet(cam);
    InitPauseRender();
    NwCmd c;
    CHECK(snapshot(false, &c));
    CHECK(c.rect.st[0] == 128.0f / 1024.0f && c.rect.st[2] == 767.0f / 1024.0f && c.rect.st[3] == 511.0f / 512.0f);
    CHECK(c.rect.xy[2] - c.rect.xy[0] == 0xFF0 && c.rect.xy[3] - c.rect.xy[1] == 0xFF0);
    CHECK(snapshot(true, &c));
    CHECK(c.rect.st[0] == 0.0f && c.rect.st[2] == 895.0f / 1024.0f && c.rect.st[3] == 511.0f / 512.0f);
    CHECK(c.rect.xy[2] - c.rect.xy[0] == 0x1000 && c.rect.xy[3] - c.rect.xy[1] == 0x1000);
    kept_frames();
}

static uint32_t made_up(void)
{
    static uint32_t state = 1;
    state = state * 1664525u + 1013904223u;
    return state >> 8;
}

static void check_progress(void)
{
    struct game_s was = Game;
    NwProgress p;
    nw_menusave_progress(&p, 14);
    CHECK(memcmp(&was, &Game, sizeof(Game)) == 0);
    CalculateGamePercentage(&Game);
    int crystals = 0;
    for (int i = 0; i < 6; i++) {
        crystals += Game.hub[i].crystals;
    }
    CHECK(p.percent.won == Game.percent && p.crystals.won == crystals && p.crystals.won == Game.crystals);
    CHECK(p.gems.won == Game.gems && p.crate_gems.won == Game.crate_gems && p.clear_gems.won == Game.bonus_gems);
    CHECK(p.relics.won == Game.relics && p.grades == 3);
    CHECK(p.grade[0].won == sapphire_relics && p.grade[1].won == gold_relics && p.grade[2].won == platinum_relics);
    for (int g = NW_LEVEL_GEM_RED; g < NW_LEVEL_GEM_COUNT; g++) {
        CHECK(p.gem[g] == ((Game.gembits >> (g - NW_LEVEL_GEM_RED) & 1) != 0));
    }
    CHECK(p.percent.all == 106 && p.crystals.all == 25 && p.gems.all == 46 && p.crate_gems.all == 30);
    CHECK(p.clear_gems.all == 11 && p.relics.all == 30);
}

static void progress(void)
{
    struct game_s was = Game;
    for (int save = 0; save < 4000; save++) {
        uint32_t most = save % 3 == 0 ? 0xFFFF : save % 3 == 1 ? made_up() : made_up() & made_up();
        for (size_t i = 0; i < SDL_arraysize(Game.level); i++) {
            Game.level[i].flags = (u16)(made_up() & most);
        }
        check_progress();
    }
    OpenGame();
    check_progress();
    NwProgress p;
    nw_menusave_progress(&p, 14);
    CHECK(p.percent.won == 106 && p.gems.won == 46 && p.crystals.won == 25 && p.relics.won == 30);
    memcpy(Game.name, "  AB    ", sizeof(Game.name));
    nw_menusave_progress(&p, 14);
    CHECK(strcmp(p.name, "AB") == 0);
    Game = was;
}

static void layout(void)
{
    static const float widths[] = { 960.0f, 1152.0f, 1280.0f, 1680.0f, 2560.0f };
    static char wide[] = "WWWWWWWW";
    static NwPaint paint;
    struct game_s was = Game;
    for (int won = 0; won < 2; won++) {
        for (int language = 0; language < NW_WORD_LANGUAGES; language++) {
            for (int level = 0; level < (int)SDL_arraysize(LevelName); level++) {
                if (level != 0x25 && (level > 34 || LData[level].hub < 0)) {
                    continue;
                }
                memset(Game.level, 0, sizeof(Game.level));
                if (won) {
                    OpenGame();
                }
                NwProgress p;
                nw_menusave_progress(&p, level);
                SDL_strlcpy(p.name, wide, sizeof(p.name));
                const int l = language;
                NwGameWords words = { LevelName[level][l], tRESUME[l], tOPTIONS[l], tWARPROOM[l], tQUIT[l],
                                      tRESTARTTRIAL[l], tYES[l], tNO[l], tCRYSTALS[l], tGEMS[l], tRELICS[l] };
                for (int k = 0; k < (int)SDL_arraysize(widths) * 2; k++) {
                    NwMenuIn in = { .language = l, .in_hub = level == 0x25, .time_trial = k & 1, .desktop = "WINDOWS",
                                    .version = "NUWORLD V10.10.10 TEST 1234567-DIRTY",
                                    .width = widths[k / 2], .progress = &p, .game = &words,
                                    .measure = nw_menupaint_letters };
                    char what[64];
                    SDL_snprintf(what, sizeof(what), "level %d, language %d, width %.0f", level, l, in.width);
                    NwMenu menu;
                    nw_menu_open(&menu, &in, NW_SCREEN_PAUSE, 0);
                    nw_menu_draw(&menu, &in, &paint);
                    failures += layout_wrong(&paint, what) != 0;
                    for (int ask = NW_ASK_NONE + 1; ask < NW_ASK_COUNT; ask++) {
                        nw_menu_open(&menu, &in, NW_SCREEN_QUESTION, ask);
                        nw_menu_draw(&menu, &in, &paint);
                        failures += layout_wrong(&paint, what) != 0;
                    }
                }
            }
            for (int w = 0; w < NW_WORD_COUNT; w++) {
                char out[128];
                CHECK(nw_text3d_encode(nw_word((NwWord)w, language), out, sizeof(out)) && out[0]);
            }
        }
    }
    Game = was;
}

int main(void)
{
    nw_rev = 0;
    CHECK(SDL_Init(SDL_INIT_EVENTS));
    struct nupad_s pad = { 0 };
    pad.paddata_db = 0x40; /* confirm */

    for (int language = 0; language <= 1; language++) {
        LANGUAGEOPTION = language;
        for (int trial = 0; trial <= 1; trial++) {
            TimeTrial = trial;
            for (int menu = 0; menu <= 3; menu += 3) {
                struct cursor_s cursor = open_menu(menu);
                CHECK(cursor.y_max == (menu == 0 ? 2 + language : 3 + trial));
                /* Recomputing bounds must not append the row twice. */
                GetMenuInfo(&cursor);
                CHECK(cursor.y_max == (menu == 0 ? 2 + language : 3 + trial));
                ProcMenu(&cursor, &pad);
                CHECK(!quit_event());
                CHECK(cursor.menu == (menu == 0 ? 34 : 35) && cursor.y == 1);
                CHECK(new_level == -1 && new_mode == -1);
                cursor.item_frame = 1;
                ProcMenu(&cursor, &pad);
                CHECK(cursor.menu == menu && cursor.y == cursor.y_max && !quit_event());
                cursor.item_frame = 1;
                ProcMenu(&cursor, &pad);
                cursor.item_frame = 1;
                cursor.y = 0;
                ProcMenu(&cursor, &pad);
                CHECK(quit_event() && !quit_event());
            }
        }
    }

    LANGUAGEOPTION = 0;
    TimeTrial = 0;
    struct cursor_s cursor = open_menu(0);
    /* The former language row is now exit: left/right must not change the language. */
    pad.paddata_db = 0x2000;
    ProcMenu(&cursor, &pad);
    CHECK(Game.language == 3 && !quit_event());

    cursor = open_menu(0);
    cursor.y = 0;
    pad.paddata_db = 0x1040;
    ProcMenu(&cursor, &pad);
    CHECK(cursor.menu == 34 && cursor.y == 1 && !quit_event());

    cursor = open_menu(3);
    pause_dir = 0;
    pad.paddata_db = 0x4040;
    ProcMenu(&cursor, &pad);
    CHECK(cursor.y == 0 && pause_dir == 2 && !quit_event());

    pad.paddata_db = 0x40;
    cursor = open_menu(0);
    cursor.item_frame = 0;
    ProcMenu(&cursor, &pad);
    CHECK(!quit_event());
    cursor = open_menu(0);
    cursor.button_lock = 2;
    ProcMenu(&cursor, &pad);
    CHECK(!quit_event());
    cursor = open_menu(0);
    cursor.wait = 2;
    ProcMenu(&cursor, &pad);
    CHECK(!quit_event());
    cursor = open_menu(0);
    fadeval = 1;
    ProcMenu(&cursor, &pad);
    CHECK(!quit_event());
    cursor = open_menu(3);
    Paused = 24;
    ProcMenu(&cursor, &pad);
    CHECK(!quit_event());
    cursor = open_menu(0);
    ProcMenu(&cursor, NULL);
    CHECK(!quit_event());

    for (int language = 0; language < 6; language++) {
        for (int menu = 0; menu <= 3; menu += 3) {
            cursor = open_menu(menu);
            Game.language = language;
            pad.paddata_db = 0x40;
            ProcMenu(&cursor, &pad);
            CHECK(cursor.menu == (menu == 0 ? 34 : 35) && !quit_event());
            cursor.item_frame = 1;
            pad.paddata_db = 0x10;
            ProcMenu(&cursor, &pad);
            CHECK(cursor.menu == menu && cursor.y == cursor.y_max && !quit_event());
        }
    }

    nw_rev = 1;
    cursor = open_menu(0);
    cursor.y = 0;
    pad.paddata_db = 0x1040;
    ProcMenu(&cursor, &pad);
    CHECK(cursor.menu == 0 && cursor.y == cursor.y_max && !quit_event());
    nw_rev = 0;

    cursor = open_menu(4);
    CHECK(cursor.y_max == 4); /* autosave before DONE */
    cursor = open_menu(8);
    CHECK(cursor.y_max == 1);

    for (size_t i = 0; i < SDL_arraysize(Game.level); i++) {
        LData[i].hub = HubFromLevel((s32)i);
    }
    switched_off();
    native_pause();
    native_actions();
    native_from_outside();
    native_disturbed();
    progress();
    layout();
    whole_picture();
    SDL_Quit();
    return failures ? 1 : 0;
}
