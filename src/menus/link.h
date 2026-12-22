#ifndef NUWORLD_MENUS_LINK_H
#define NUWORLD_MENUS_LINK_H

#include "menus/registry.h"

#define NW_LINK_CHANGES 32

typedef struct NwLinkChange {
    int row, value;
} NwLinkChange;

/* window thread */
bool nw_link_take(NwLinkChange *c);
void nw_link_publish(const NwSettings *s, const NwMenuFacts *f);
bool nw_link_open(void);

/* game thread */
void nw_link_view(NwMenuView *v);
bool nw_link_ask(int row, int value);
void nw_link_set_open(bool open);

#endif
