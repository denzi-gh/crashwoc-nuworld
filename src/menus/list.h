#ifndef NUWORLD_MENUS_LIST_H
#define NUWORLD_MENUS_LIST_H

#include "menus/rowtext.h"

#define NW_LIST_NONE (-1)
#define NW_LIST_TEXT 160
#define NW_CARD_GAP 18.0f

enum {
    NW_L_OVER = 1,
    NW_L_TITLE,
    NW_L_PAUSED,
    NW_L_LEVEL,
    NW_L_SHOULDER,
    NW_L_TAB,
    NW_L_TAB_BAR,
    NW_L_LINE,
    NW_L_LABEL,
    NW_L_VALUE,
    NW_L_LESS,
    NW_L_MORE,
    NW_L_BLOCK,
    NW_L_WUMPA,
    NW_L_MARK,
    NW_L_CARD,
    NW_L_NAME,
    NW_L_HELP,
    NW_L_NOTE,
    NW_L_CHIP,
    NW_L_CHIP_TEXT,
};

typedef enum NwLineKind { NW_LINE_NONE, NW_LINE_SECTION, NW_LINE_ROW } NwLineKind;

typedef struct NwListState {
    int tab, row, first;
} NwListState;

typedef struct NwListItem {
    uint32_t id;
    NwRowText label, value;
    NwTone value_tone;
    bool closed, arrows, cut;
    const NwRow *slider;
    int at;
    char text[NW_LIST_TEXT];
} NwListItem;

typedef struct NwList {
    int screen, tabs, lines;
    NwLineKind (*kind)(int tab, int line);
    const char *(*tab)(int tab, int language);
    void (*item)(const NwMenuIn *in, int tab, int line, NwListItem *item);
} NwList;

typedef struct NwListCard {
    NwPaint *p;
    int screen;
    float x, wide, left, room, y;
} NwListCard;

void nw_list_tab(const NwList *l, NwListState *s, int tab);
bool nw_list_key(const NwList *l, NwListState *s, uint32_t key);
void nw_list_draw(const NwList *l, const NwListState *s, const NwMenuIn *in, NwRowText title, NwPaint *p);

NwListCard nw_list_card(const NwList *l, NwPaint *p);
void nw_list_card_name(NwListCard *c, uint32_t id, NwRowText name);
void nw_list_card_text(NwListCard *c, uint32_t element, uint32_t id, NwTone tone, const char *text);
void nw_list_card_end(NwListCard *c);

#endif
