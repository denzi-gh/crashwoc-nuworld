/* What the port does with a cutscene beyond the PS2's, from the shot's TXT (docs/csp-spec.md, "the port's own"):
   the widescreen holds, the storm, the silhouette. Kept by the definition the game's cut instance runs, whether a
   CSP's (port/opening/logos.c) or a CUT's (port/gcutscn.c, the TXT beside it). No cutscene is named in C. */
#ifndef NW_CUTRULES_H
#define NW_CUTRULES_H

#include <stdbool.h>
#include <stdint.h>

#include "port/gcutpc/nugcutpc_config.h"

struct NUGCUTSCENE_s;

enum { NW_CUT_RULE_HOLDS = 8, NW_CUT_RULE_LEADS = 2, NW_CUT_RULE_LEAD_LOCATORS = 8 };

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
} NwCutRules;

/* def's rules from config (copied); NULL config: def has none. */
void nw_cut_rules_bind(const struct NUGCUTSCENE_s *def, const NUGCUTPCCONFIG_s *config);
/* A CUT's: the TXT beside cut_path ("levels\b\intro\inchambr.cut": inchambr.txt), none without one. */
void nw_cut_rules_read(const char *cut_path, const struct NUGCUTSCENE_s *def);
/* NULL: none. */
const NwCutRules *nw_cut_rules(const struct NUGCUTSCENE_s *def);

#endif /* NW_CUTRULES_H */
