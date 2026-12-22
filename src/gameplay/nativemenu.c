#include "gameplay/nativemenu.h"

#include <SDL3/SDL.h>

#include "nu_port.h"
#include "nu_types.h"
#include "game/creature.h"
#include "game/game.h"
#include "game/gametypes.h"
#include "gameplay/gameplay.h"
#include "gameplay/menupaint.h"
#include "gameplay/menusave.h"
#include "menus/menu.h"
#include "menus/progress.h"
#include "nups2/ps2ctl.h"
#include "port/autosave.h"
#include "port/menu.h"

/* Declared by no header. */
extern struct cursor_s Cursor;
extern struct game_s Game;
extern struct ldata_s *LDATA;
extern struct nupad_s *Pad[2];
extern char *LevelName[44][6];
extern char *tRESUME[6], *tOPTIONS[6], *tWARPROOM[6], *tQUIT[6], *tRESTARTTRIAL[6], *tYES[6], *tNO[6];
extern char *tCRYSTALS[6], *tGEMS[6], *tRELICS[6];
extern s32 Level, TimeTrial, GameMode, Paused, pause_dir, PLAYERCOUNT, LivesLost;
extern s32 new_mode, new_level, fadeval, editor_active, cutmovie, stick_bits, stick_bits_db, last_hub, boss_dead;
extern int cut_on;
extern u64 LBIT;
extern f32 tumble_time, tumble_duration;
void NewMenu(struct cursor_s *cursor, s32 menu, s32 y, s32 level);
void GameSfx(s32 sfx, struct nuvec_s *pos);
void PauseGame(void);
void ResetCheckpoint(s32 iRAIL, s32 iALONG, f32 fALONG, struct nuvec_s *pos);

#define NW_MENU_PAUSE 3
#define NW_MENU_OPTIONS 4
#define NW_LEVEL_HUB 0x25
#define NW_LEVEL_TITLE 0x23
#define NW_PAUSED NW_HZ(25, 30)
#define NW_PAD_PAGE 0xA0
#define NW_PAD_START 0x800
#define NW_PAD_DIRECTIONS 0xF000

static struct {
    bool on;
    NwMenu menu;
    int under;
    int language;
    uint32_t tick;
    uint16_t page;
    NwProgress progress;
    NwGameWords words;
} nw_native;

bool nw_native_on(void)
{
    if (!nw_menu_is_open(&nw_native.menu) && Paused <= 1 && pause_dir != 2) {
        nw_native.on = nw_profile.native_menus && (u32)Game.language < NW_WORD_LANGUAGES;
    }
    return nw_native.on;
}

static NwMenuIn nw_native_in(void)
{
    return (NwMenuIn){
        .language = nw_native.language,
        .in_hub = Level == NW_LEVEL_HUB,
        .time_trial = TimeTrial != 0,
        .desktop = nw_menu_desktop(),
        .version = nw_menu_version(),
        .tick = nw_native.tick,
        .width = nw_menupaint_width(),
        .progress = &nw_native.progress,
        .game = &nw_native.words,
        .measure = nw_menupaint_letters,
    };
}

static void nw_native_begin(struct cursor_s *cursor, int under, int screen, int arg)
{
    const int l = Game.language;
    nw_native.under = under;
    nw_native.language = l;
    nw_native.tick = 0;
    nw_native.page = 0;
    nw_native.words = (NwGameWords){
        .level = Level == NW_LEVEL_HUB ? tWARPROOM[l] : (u32)Level < SDL_arraysize(LevelName) ? LevelName[Level][l] : "",
        .resume = tRESUME[l],
        .options = tOPTIONS[l],
        .warp_room = tWARPROOM[l],
        .quit = tQUIT[l],
        .restart_trial = tRESTARTTRIAL[l],
        .yes = tYES[l],
        .no = tNO[l],
        .crystals = tCRYSTALS[l],
        .gems = tGEMS[l],
        .relics = tRELICS[l],
    };
    nw_menusave_progress(&nw_native.progress, Level);
    NwMenuIn in = nw_native_in();
    nw_menu_open(&nw_native.menu, &in, screen, arg);
    cursor->menu = NW_MENU_NATIVE;
}

void nw_native_take(struct cursor_s *cursor)
{
    if (cursor->menu == NW_MENU_PAUSE && nw_native_on()) {
        nw_native_begin(cursor, NW_MENU_PAUSE, NW_SCREEN_PAUSE, 0);
    }
}

static bool nw_native_may_pause(void)
{
    if (!(LDATA->flags & 1) || new_mode != -1 || new_level != -1 || fadeval != 0 || editor_active || GameMode == 1 ||
        cutmovie != -1 || Paused != 0) {
        return false;
    }
    if (PLAYERCOUNT != 0 &&
        (player->obj.finished != 0 || (Level == NW_LEVEL_HUB && tumble_time < tumble_duration && last_hub != -1))) {
        return false;
    }
    return !NW_REV(0, (LBIT & 0x3E00000) != 0 && boss_dead == 2);
}

bool nw_native_open(int screen, int arg)
{
    if (!nw_native_on() || Cursor.wait || Cursor.menu == NW_MENU_NATIVE) {
        return false;
    }
    int under = Cursor.menu;
    if (under == -1) {
        if (!nw_native_may_pause()) {
            return false;
        }
        PauseGame();
        under = NW_MENU_PAUSE;
    }
    nw_native_begin(&Cursor, under, screen, arg);
    return true;
}

static bool nw_native_ready(const struct cursor_s *cursor, const struct nupad_s *pad)
{
    if (cursor->wait || fadeval > 0 || editor_active || Paused - 1U < NW_PAUSED - 1U || !pad) {
        return false;
    }
    return cutmovie != -1 ? cut_on != 0 : new_mode == -1 && new_level == -1;
}

static void nw_native_act(struct cursor_s *cursor, NwMenuAct act)
{
    switch (act) {
    case NW_ACT_RESUME:
        if (nw_native.under == NW_MENU_PAUSE) {
            pause_dir = 2;
        } else {
            nw_menu_close(&nw_native.menu);
            cursor->menu = (signed char)nw_native.under;
            cursor->item_frame = 0;
        }
        break;
    case NW_ACT_OPTIONS:
        nw_menu_close(&nw_native.menu);
        cursor->menu = NW_MENU_PAUSE;
        NewMenu(cursor, NW_MENU_OPTIONS, -1, -1);
        break;
    case NW_ACT_WARP_ROOM:
        new_level = NW_LEVEL_HUB;
        break;
    case NW_ACT_TITLE:
        new_level = Level == NW_LEVEL_HUB ? NW_LEVEL_TITLE : NW_LEVEL_HUB;
        nw_autosave_checkpoint(false);
        break;
    case NW_ACT_DESKTOP:
        nw_menu_to_desktop();
        break;
    case NW_ACT_RESTART:
        new_mode = GameMode;
        ResetCheckpoint(-1, -1, 0.0f, NULL);
        LivesLost = 0;
        ResetBonus();
        ResetDeath();
        ResetGemPath();
        break;
    default:
        break;
    }
}

static uint16_t nw_native_bits(uint32_t pad, s32 stick)
{
    return (uint16_t)(pad & NW_PAD_DIRECTIONS ? pad : pad | (uint32_t)stick);
}

bool nw_native_proc(struct cursor_s *cursor, struct nupad_s *pad)
{
    static const s32 sfx[] = { [NW_SOUND_MOVE] = 0x18, [NW_SOUND_OK] = 0x36, [NW_SOUND_BACK] = 0x3C };
    uint16_t page = nw_native.page;
    nw_native.page = 0;
    if (cursor->menu != NW_MENU_NATIVE) {
        nw_menu_close(&nw_native.menu);
        nw_native_take(cursor);
        return cursor->menu == NW_MENU_NATIVE;
    }
    nw_native.tick++;
    if (!nw_native_ready(cursor, pad)) {
        return true;
    }
    uint16_t held = 0, pressed = 0;
    if (cursor->button_lock) {
        cursor->button_lock--;
    }
    if (!cursor->button_lock) {
        held = nw_native_bits(pad->paddata, stick_bits);
        pressed = nw_native_bits(pad->paddata_db, stick_bits_db) | page;
    }
    if (nw_native.under == NW_MENU_PAUSE) {
        pressed &= (uint16_t)~NW_PAD_START;
    }
    NwMenuIn in = nw_native_in();
    NwMenuOut out;
    nw_menu_step(&nw_native.menu, &in, held, pressed, &out);
    if (out.sound != NW_SOUND_NONE) {
        GameSfx(sfx[out.sound], NULL);
    }
    nw_native_act(cursor, out.act);
    return true;
}

void nw_native_draw(int paused)
{
    static NwPaint paint;
    const float full = NW_PAUSED, begin = full * (16.0f / 25.0f);
    float behind = nw_native.under == NW_MENU_PAUSE ? (float)paused / full : 1.0f;
    float front = nw_native.under == NW_MENU_PAUSE ? ((float)paused - begin) / (full - begin) : 1.0f;
    NwMenuIn in = nw_native_in();
    nw_menu_draw(&nw_native.menu, &in, &paint);
    nw_menupaint(&paint, nw_native.tick, behind, SDL_clamp(front, 0.0f, 1.0f));
}

void nw_native_input(void)
{
    if (Cursor.menu == NW_MENU_NATIVE && Pad[0]) {
        nw_native.page = (uint16_t)(Pad[0]->paddata_db & NW_PAD_PAGE);
        Pad[0]->paddata_db &= ~(u32)NW_PAD_PAGE;
    }
}
