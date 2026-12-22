#ifndef NUWORLD_FRONTEND_MENULINK_H
#define NUWORLD_FRONTEND_MENULINK_H

#include <stdbool.h>
#include <stdint.h>

#include "frontend/settings.h"

void nw_menulink_start(NwSettings *s, bool play);
void nw_menulink_frame(uint64_t ms);
void nw_menulink_finish(void);

#endif
