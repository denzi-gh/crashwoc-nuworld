#include "gameplay/menusave.h"

#include <SDL3/SDL.h>

#include "nu_types.h"
#include "game/gametypes.h"
#include "port/autosave.h"
#include "port/names.h"
#include "port/options.h"

/* Declared by no header. */
extern struct game_s Game;
extern struct ldata_s LData[44];
extern s32 LANGUAGEOPTION;
void NewLanguage(s32 lang);

#define NW_LEVEL_BOSS 2

void nw_menusave_progress(NwProgress *p, int level)
{
    const struct game_s *g = &Game;
    NwLevelFacts facts[SDL_arraysize(g->level)];
    uint32_t flags[SDL_arraysize(g->level)];
    for (size_t i = 0; i < SDL_arraysize(flags); i++) {
        facts[i] = (NwLevelFacts){ (int8_t)LData[i].hub, (LData[i].flags & NW_LEVEL_BOSS) != 0 };
        flags[i] = g->level[i].flags;
    }
    nw_progress_count(p, nw_grades, NW_GRADE_COUNT, facts, flags, (int)SDL_arraysize(flags), level);
    const char *name = nw_names_of(g);
    while (*name == ' ') {
        name++;
    }
    SDL_strlcpy(p->name, name, sizeof(p->name));
    for (size_t n = SDL_strlen(p->name); n > 0 && p->name[n - 1] == ' '; n--) {
        p->name[n - 1] = '\0';
    }
}

void nw_menusave_options(NwSaveOptions *o)
{
    *o = (NwSaveOptions){
        .music = nw_options_volume(true),
        .sfx = nw_options_volume(false),
        .language = Game.language,
        .surround = Game.surround != 0,
        .autosave = nw_autosave_enabled(),
        .can_language = LANGUAGEOPTION != 0,
        .can_autosave = nw_autosave_active(),
        .newer_autosave = nw_autosave_newer(),
    };
}

bool nw_menusave_set(int row, int value)
{
    switch (row) {
    case NW_ROW_MUSIC:
    case NW_ROW_SFX:
        nw_options_set_volume(row == NW_ROW_MUSIC, value);
        return true;
    case NW_ROW_SURROUND:
        Game.surround = value != 0;
        return true;
    case NW_ROW_LANGUAGE:
        NewLanguage(value);
        return true;
    case NW_ROW_AUTOSAVE:
        if (value != NW_AUTOSAVE_OVER_NEWER) {
            return nw_autosave_set(value == NW_AUTOSAVE_ON);
        }
        nw_autosave_accept_rollback(true);
        return true;
    default:
        return false;
    }
}
