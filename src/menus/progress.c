#include "menus/progress.h"

#include <SDL3/SDL.h>

#define NW_WON_CRYSTAL 0x0008u
#define NW_WON_CRATE_GEM 0x0010u
#define NW_WON_GEM 0x0020u /* then as in NwLevelGem */
#define NW_WON_BOSS 0x0800u
#define NW_BONUS_ROOM 5

#define NW_GRADE_INFO(id, ...) { __VA_ARGS__ },
const NwGradeInfo nw_grades[NW_GRADE_COUNT] = { NW_GRADES(NW_GRADE_INFO) };
#undef NW_GRADE_INFO

/* from OpenGame() */
static NwLevelGem nw_progress_gem(int level)
{
    switch (level) {
    case 4:
    case 5:
    case 9:
    case 12:
    case 14:
    case 20:
    case 27:
    case 28:
    case 29:
    case 32:
    case 33: return NW_LEVEL_GEM_CLEAR;
    case 1: return NW_LEVEL_GEM_RED;
    case 17: return NW_LEVEL_GEM_GREEN;
    case 7: return NW_LEVEL_GEM_BLUE;
    case 19: return NW_LEVEL_GEM_YELLOW;
    case 10: return NW_LEVEL_GEM_PURPLE;
    default: return NW_LEVEL_GEM_NONE;
    }
}

static NwLevelGem nw_progress_gem_won(uint32_t flags)
{
    for (int g = NW_LEVEL_GEM_CLEAR; g < NW_LEVEL_GEM_COUNT; g++) {
        if (flags & (NW_WON_GEM << (g - NW_LEVEL_GEM_CLEAR))) {
            return (NwLevelGem)g;
        }
    }
    return NW_LEVEL_GEM_NONE;
}

static int nw_progress_best(const NwGradeInfo *grades, int n, uint32_t flags)
{
    while (n > 0 && !(flags & grades[n - 1].flag)) {
        n--;
    }
    return n - 1;
}

static void nw_progress_add(NwCount *c, bool can, bool won)
{
    c->all += can;
    c->won += won;
}

void nw_progress_count(NwProgress *p, const NwGradeInfo *grades, int ngrades, const NwLevelFacts *levels,
                       const uint32_t *flags, int nlevels, int level)
{
    SDL_zerop(p);
    p->best = -1;
    p->grades = SDL_min(ngrades, NW_GRADES_MOST);
    for (int g = 0; g < p->grades; g++) {
        p->grade[g].object = grades[g].object;
    }
    for (int i = 0; i < nlevels; i++) {
        if (levels[i].room < 0) {
            continue;
        }
        if (levels[i].boss) {
            nw_progress_add(&p->percent, true, flags[i] & NW_WON_BOSS);
            continue;
        }
        int best = nw_progress_best(grades, p->grades, flags[i]);
        NwLevelItems can = { levels[i].room < NW_BONUS_ROOM, true, true, nw_progress_gem(i) };
        NwLevelItems won = { flags[i] & NW_WON_CRYSTAL, flags[i] & NW_WON_CRATE_GEM, best >= 0,
                             nw_progress_gem_won(flags[i]) };
        nw_progress_add(&p->crystals, can.crystal, won.crystal);
        nw_progress_add(&p->crate_gems, can.crate_gem, won.crate_gem);
        nw_progress_add(&p->clear_gems, can.gem == NW_LEVEL_GEM_CLEAR, won.gem == NW_LEVEL_GEM_CLEAR);
        nw_progress_add(&p->gems, can.crate_gem, won.crate_gem);
        nw_progress_add(&p->gems, can.gem != NW_LEVEL_GEM_NONE, won.gem != NW_LEVEL_GEM_NONE);
        nw_progress_add(&p->relics, can.relic, won.relic);
        p->gem[won.gem] = won.gem != NW_LEVEL_GEM_NONE;
        if (best >= 0) {
            p->grade[best].won++;
        }
        if (i == level) {
            p->can = can;
            p->won = won;
            p->best = best;
        }
    }
    p->percent.all += p->crystals.all + p->relics.all + p->gems.all;
    p->percent.won += p->crystals.won + p->relics.won + p->gems.won;
}
