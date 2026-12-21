#ifndef NUWORLD_FRONTEND_ROWPANEL_H
#define NUWORLD_FRONTEND_ROWPANEL_H

#include "menus/registry.h"

typedef void (*NwRowNoteFn)(const NwRow *r, const NwMenuView *v);

void nw_rowpanel_start(NwSettings *s, bool play, bool nuworld);
void nw_rowpanel_menu(const char *menu);
void nw_rowpanel_draw(const char *panel, const NwMenuFacts *facts, NwRowNoteFn note);

#endif
