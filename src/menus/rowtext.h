#ifndef NUWORLD_MENUS_ROWTEXT_H
#define NUWORLD_MENUS_ROWTEXT_H

#include "menus/menu.h"
#include "menus/registry.h"

typedef struct NwRowText {
    const char *text;
    bool raw;
} NwRowText;

const char *nw_tab_word(int tab, int language);
NwRowText nw_row_label(const NwRow *r, const NwMenuIn *in);
const char *nw_row_help(const NwRow *r, int language);
NwRowText nw_row_value(const NwRow *r, const NwMenuIn *in, char *buf, size_t size);

#endif
