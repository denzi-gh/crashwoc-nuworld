#ifndef NUWORLD_MENUS_PROGRESS_H
#define NUWORLD_MENUS_PROGRESS_H

#include <stdbool.h>
#include <stdint.h>

/* best last: flag in the save, ObjTab */
#define NW_GRADES(X) \
    X(SAPPHIRE, 0x0001, 3) \
    X(GOLD, 0x0002, 2) \
    X(PLATINUM, 0x0004, 1)

#define NW_GRADE_ID(id, ...) NW_GRADE_##id,
typedef enum NwGrade { NW_GRADES(NW_GRADE_ID) NW_GRADE_COUNT } NwGrade;
#undef NW_GRADE_ID

#define NW_GRADES_MOST 6

typedef struct NwGradeInfo {
    uint16_t flag;
    uint8_t object;
} NwGradeInfo;

extern const NwGradeInfo nw_grades[NW_GRADE_COUNT];

typedef enum NwLevelGem {
    NW_LEVEL_GEM_NONE,
    NW_LEVEL_GEM_CLEAR,
    NW_LEVEL_GEM_RED,
    NW_LEVEL_GEM_GREEN,
    NW_LEVEL_GEM_BLUE,
    NW_LEVEL_GEM_YELLOW,
    NW_LEVEL_GEM_PURPLE,
    NW_LEVEL_GEM_COUNT,
} NwLevelGem;

typedef struct NwLevelFacts {
    int8_t room; /* -1: not in the Warp Room */
    bool boss;
} NwLevelFacts;

typedef struct NwCount {
    int won, all;
} NwCount;

typedef struct NwLevelItems {
    bool crystal, crate_gem, relic;
    NwLevelGem gem;
} NwLevelItems;

typedef struct NwProgress {
    char name[16]; /* the game's encoding */
    NwCount percent, crystals, gems, crate_gems, clear_gems, relics;
    bool gem[NW_LEVEL_GEM_COUNT];
    int grades;
    struct {
        int won;
        uint8_t object;
    } grade[NW_GRADES_MOST];
    NwLevelItems can, won;
    int best;
} NwProgress;

void nw_progress_count(NwProgress *p, const NwGradeInfo *grades, int ngrades, const NwLevelFacts *levels,
                       const uint32_t *flags, int nlevels, int level);

#endif
