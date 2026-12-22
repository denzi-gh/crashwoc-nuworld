#ifndef NUWORLD_MENUS_QUESTION_H
#define NUWORLD_MENUS_QUESTION_H

#include "menus/menu.h"

#define NW_QUESTIONS(X) \
    X(WARP_ROOM, NW_TEXT_GAME(warp_room), NW_WORD_LEAVE) \
    X(TITLE, NW_TEXT_GAME(quit), NW_WORD_UNSAVED) \
    X(DESKTOP, NW_TEXT_WORD(DESKTOP), NW_WORD_UNSAVED)

#define NW_ASK_NONE (-1)
#define NW_ASK_ID(id, ...) NW_ASK_##id,
typedef enum NwQuestion { NW_QUESTIONS(NW_ASK_ID) NW_ASK_COUNT } NwQuestion;
#undef NW_ASK_ID

#endif
