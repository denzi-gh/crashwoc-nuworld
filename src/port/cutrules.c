/* The port's own cutscene rules from the shots' TXTs (port/cutrules.h). */
#include "port/cutrules.h"

#include <SDL3/SDL.h>

#include "port/nutexanm.h"

extern const NwTexAnimIO nw_opening_io; /* port/opening/config.c: disc first, then the built-in assets */

enum { RULES = 32 }; /* game/cut.c's cut definitions at once, and the title's beside them */

static NwCutRules rules[RULES];

static NwCutRules *slot(const struct NUGCUTSCENE_s *def, bool make)
{
    NwCutRules *empty = NULL;
    for (int i = 0; i < RULES; i++) {
        if (rules[i].def == def) return &rules[i];
        if (!rules[i].def && !empty) empty = &rules[i];
    }
    return make ? empty : NULL;
}

void nw_cut_rules_bind(const struct NUGCUTSCENE_s *def, const NUGCUTPCCONFIG_s *config)
{
    if (!def) return;
    bool any = config && (config->wide_hold_count || config->wide_lead_count || config->storm != NUGCUTPC_STORM_NONE ||
                          config->silhouette);
    NwCutRules *r = slot(def, any);
    if (!r) {
        if (any) SDL_Log("cutscene rules: more than %d cutscenes with rules, these are left out", RULES);
        return;
    }
    SDL_zerop(r);
    if (!any) return;
    r->def = def;
    for (uint32_t i = 0; i < config->wide_hold_count && i < NW_CUT_RULE_HOLDS; i++) {
        const NUGCUTPCWIDEHOLD_s *h = &config->wide_holds[i];
        SDL_strlcpy(r->character[i], h->character, sizeof(r->character[i]));
        r->from[i] = h->from;
        r->to[i] = h->to;
        r->at[i] = h->at;
        r->hold_count++;
    }
    for (uint32_t i = 0; i < config->wide_lead_count && i < NW_CUT_RULE_LEADS; i++) {
        const NUGCUTPCWIDELEAD_s *l = &config->wide_leads[i];
        NwCutLead *to = &r->leads[r->lead_count++];
        SDL_strlcpy(to->rigid, l->rigid, sizeof(to->rigid));
        to->from = l->from;
        to->at = l->at;
        for (uint32_t k = 0; k < l->locator_count && k < NW_CUT_RULE_LEAD_LOCATORS; k++)
            if (l->locators[k] >= 0) to->locators[to->locator_count++] = (uint32_t)l->locators[k];
    }
    r->storm = config->storm;
    r->silhouette = config->silhouette;
}

void nw_cut_rules_read(const char *cut_path, const struct NUGCUTSCENE_s *def)
{
    const char *dot = cut_path ? SDL_strrchr(cut_path, '.') : NULL;
    char txt[256];
    NwTexAnimFile file;
    NUGCUTPCCONFIG_s *config = NULL;
    if (dot && SDL_snprintf(txt, sizeof(txt), "%.*s.txt", (int)(dot - cut_path), cut_path) < (int)sizeof(txt) &&
        nw_opening_io.read(nw_opening_io.context, txt, &file)) {
        NUGCUTPCERROR_s error = {0};
        config = NuGCutPCConfigure(file.bytes, file.size, txt, &error);
        nw_opening_io.release(nw_opening_io.context, &file);
        if (!config) SDL_Log("cutscene rules: %s", error.text);
    }
    nw_cut_rules_bind(def, config);
    NuGCutPCConfigFree(config);
}

const NwCutRules *nw_cut_rules(const struct NUGCUTSCENE_s *def)
{
    return def ? slot(def, false) : NULL;
}
