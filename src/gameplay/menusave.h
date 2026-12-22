#ifndef NUWORLD_GAMEPLAY_MENUSAVE_H
#define NUWORLD_GAMEPLAY_MENUSAVE_H

#include "menus/progress.h"
#include "menus/registry.h"

void nw_menusave_progress(NwProgress *p, int level);
void nw_menusave_options(NwSaveOptions *o);
bool nw_menusave_set(int row, int value);

#endif
