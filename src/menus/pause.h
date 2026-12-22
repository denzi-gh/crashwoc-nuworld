#ifndef NUWORLD_MENUS_PAUSE_H
#define NUWORLD_MENUS_PAUSE_H

#include "menus/menu.h"

typedef enum NwPauseWhen {
    NW_PAUSE_ALWAYS,
    NW_PAUSE_IN_TRIAL,
    NW_PAUSE_IN_LEVEL,
    NW_PAUSE_IN_HUB,
    NW_PAUSE_TO_DESKTOP,
} NwPauseWhen;

typedef struct NwPauseRow {
    NwText text;
    NwPauseWhen when;
    int push, arg;
    NwMenuAct act;
} NwPauseRow;

const NwPauseRow *nw_pause_rows(int *count);
bool nw_pause_shown(const NwPauseRow *row, const NwMenuIn *in);
void nw_pause_draw(const NwPauseRow *rows, int count, int row, const NwMenuIn *in, NwPaint *p);

#endif
