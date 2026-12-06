#include "nu_types.h"
#include "gamelib/gcutscn.h"
#include "game/cut.retail.h"
#include "gameplay/bosscut.h"
#include "gameplay/titlemenu.h"
#include "port/cutstart.h"
#include "port/level.h"
#include "port/opening.h"
#include "port/opening/logos.h"
#include "port/cutpc/cutpc.h"
#include "port/silhouette.h"

extern u16 new_lev_flags;
extern s32 cutmovie, GameMode;

void StartCutMovie(void)
{
    if (cutmovie == 0) {
        GameMode = 0;
    }
    bool menu = nw_title_menu_starting();
    nw_cutpc_movie_started();
    if (!nw_logos_start_movie()) {
        nw_cut_start_movie();
    }
    if (menu) {
        nw_title_menu_started();
    }
}

void GetSpaceCut(s32 last, s32 next)
{
    u16 flags = new_lev_flags;
    new_lev_flags |= nw_boss_cut_flags(last, next);
    if (!nw_cutscene_route(next)) {
        GetSpaceCut__retail(last, next);
    }
    new_lev_flags = flags;
}

void SetCutMovieRate(void)
{
    nw_opening_commit_intro();
    SetCutMovieRate__retail();
    extern struct NUGCUTSCENE_s *CutScene[];
    extern struct instNUGCUTSCENE_s *CutInst[];
    extern s32 cutworldix;
    if (cutworldix >= 0 && cutworldix < 32 && CutInst[cutworldix]) /* the shot's TXT's fpsec */
        CutInst[cutworldix]->speed = nw_cutpc_shot_speed(CutScene[cutworldix], CutInst[cutworldix]->speed);
    nw_intro_apply_rate();
    nw_title_menu_rate();
}

void AppCutSceneCharacterRender(struct instNUGCUTSCENE_s *icutscene, struct NUGCUTSCENE_s *cutscene,
                                struct instNUGCUTCHAR_s *icutchar, struct NUGCUTCHAR_s *cutchar, f32 current_frame)
{
    /* the silhouette first: its heroes are its own whether the shot is an NXG CUT's or a CUT's */
    if (!nw_silhouette_render(icutscene, cutscene, icutchar, cutchar, current_frame) &&
        !nw_cutpc_render(icutscene, cutchar, current_frame) &&
        !nw_title_menu_render(icutscene, cutscene, icutchar, cutchar, current_frame)) {
        AppCutSceneCharacterRender__retail(icutscene, cutscene, icutchar, cutchar, current_frame);
    }
}
