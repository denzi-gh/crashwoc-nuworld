/* What the port does with a cutscene beyond the PS2's, from the shot's TXT (docs/formats/cut-nxg.md, "the port's own"):
   the widescreen holds, the storm, the silhouette. Kept by the definition the game's cut instance runs, whether a
   NXG CUT's (port/opening/logos.c) or a CUT's (port/gcutscn.c, the TXT beside it). No cutscene is named in C. */
#ifndef NW_CUTRULES_H
#define NW_CUTRULES_H

#include <stdbool.h>
#include <stdint.h>

#include "port/gcutpc/nugcutpc_config.h"

struct NUGCUTSCENE_s;

enum { NW_CUT_RULE_HOLDS = 8, NW_CUT_RULE_LEADS = 2, NW_CUT_RULE_LEAD_LOCATORS = 8, NW_CUT_RULE_WIDENS = 4,
       NW_CUT_RULE_ROOT_SCALES = 4 };

typedef struct NwCutWiden {
    char rigid[32];
    bool prefix; /* the TXT's name ended in '*' */
    float factor;
} NwCutWiden;

typedef struct NwCutLead {
    char rigid[32];
    float from, at;
    uint32_t locators[NW_CUT_RULE_LEAD_LOCATORS];
    uint32_t locator_count;
} NwCutLead;

typedef struct NwCutRules {
    const struct NUGCUTSCENE_s *def;
    char character[NW_CUT_RULE_HOLDS][32];
    float from[NW_CUT_RULE_HOLDS], to[NW_CUT_RULE_HOLDS], at[NW_CUT_RULE_HOLDS];
    uint32_t hold_count;
    NwCutLead leads[NW_CUT_RULE_LEADS];
    uint32_t lead_count;
    NuGCutPCStorm storm;
    bool silhouette;
    NwCutWiden widens[NW_CUT_RULE_WIDENS];
    uint32_t widen_count;
    char root_scale[NW_CUT_RULE_ROOT_SCALES][32];
    uint32_t root_scale_count;
    const NUGCUTPCCONFIG_s *config; /* the shot's whole TXT */
    NUGCUTPCCONFIG_s *owned;        /* config, when it was read here (a CUT's) */
} NwCutRules;

/* def's rules from config (copied), and config itself (borrowed: it lives as long as def); NULL: def has none. */
void nw_cut_rules_bind(const struct NUGCUTSCENE_s *def, const NUGCUTPCCONFIG_s *config);
/* A CUT's: the TXT beside cut_path ("levels\b\intro\inchambr.cut": inchambr.txt), none without one. */
void nw_cut_rules_read(const char *cut_path, const struct NUGCUTSCENE_s *def);
/* NULL: none. */
const NwCutRules *nw_cut_rules(const struct NUGCUTSCENE_s *def);
/* The whole TXT of a shot, NXG CUT's or CUT's; NULL without one. */
const NUGCUTPCCONFIG_s *nw_cut_config(const struct NUGCUTSCENE_s *def);
/* The rules of the definition whose object or character table holds desc, NXG CUT's or CUT's; NULL: none. */
struct NUGCUTRIGID_s;
struct NUGCUTCHAR_s;
const NwCutRules *nw_cut_rules_of_rigid(const struct NUGCUTRIGID_s *rigid);
const NwCutRules *nw_cut_rules_of_character(const struct NUGCUTCHAR_s *character);
/* The factor a widen rule gives the object named name (0: none). */
float nw_cut_rules_widen(const NwCutRules *rules, const char *name);
bool nw_cut_rules_root_scale(const NwCutRules *rules, const char *name);

#endif /* NW_CUTRULES_H */
