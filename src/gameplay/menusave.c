#include "gameplay/menusave.h"

#include <SDL3/SDL.h>

#include "nu_types.h"
#include "game/gametypes.h"
#include "port/names.h"

/* Declared by no header. */
extern struct game_s Game;
extern struct ldata_s LData[44];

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
