/* STUFF\PTLNAMES_PC.TXT (the names table): which effect each of the game's own places that start a particle effect
   by name starts, and in which levels. The game keeps these 170 places in a table compiled into its code (GDeb): a
   name and a mask of levels each. This file changes what a mod asks for and leaves the rest as the game has it.

       ptlnames 1
       slot DUST DUST_SOFT              ; the place named DUST starts DUST_SOFT, in the levels it always had
       slot 23 BIG_BOOM levels all      ; the place at index 23 starts BIG_BOOM in every level
       slot SNOW SNOW levels COLD_A ICE ; only in these levels (their file names)
       slot CRASH_BREATH off            ; never

   A name stands for every place of that name (the game has three names twice, with different levels). */
#include "port/ptlpc/ptlpc.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "port/nucorepc/nucorepc_txt.h"

static bool names_version(NUCOREPCTXT_s *txt, void *target)
{
    return NuCorePCTxtInt(txt, &((NwPtlPCNames *)target)->version);
}

static bool all_digits(const char *s)
{
    if (!*s) {
        return false;
    }
    for (; *s; s++) {
        if (!isdigit((unsigned char)*s)) {
            return false;
        }
    }
    return true;
}

/* slot PLACE EFFECT|off [levels all|LEVEL...] */
static bool names_slot(NUCOREPCTXT_s *txt, void *target)
{
    NwPtlPCNames *n = target;
    NwPtlPCName *s = NUCOREPC_PUSH(txt, n->names, n->count);
    const char *place;
    if (!s || !NuCorePCTxtString(txt, &place) || !NuCorePCTxtString(txt, &s->effect)) {
        return false;
    }
    s->line = txt->line;
    s->index = -1;
    if (all_digits(place)) {
        long index = strtol(place, NULL, 10);
        if (index >= NW_PTLPC_GAME_NAMES) {
            return NuCorePCTxtFail(txt, "slot: the game's places go from 0 to %d", NW_PTLPC_GAME_NAMES - 1);
        }
        s->index = (int32_t)index;
    } else {
        s->slot = place;
    }
    if (!strcmp(s->effect, "off")) {
        s->effect = NULL;
    } else if (strlen(s->effect) > 16) {
        return NuCorePCTxtFail(txt, "slot: the game finds an effect by 16 bytes of its name at most");
    }
    if (!NuCorePCTxtMore(txt)) {
        return true;
    }
    if (!NuCorePCTxtOption(txt, "levels")) {
        return NuCorePCTxtFail(txt, "slot: a place, an effect or off, then levels and the levels it is in");
    }
    s->levels_given = true;
    if (NuCorePCTxtOption(txt, "all")) {
        s->all = true;
        return !NuCorePCTxtMore(txt) || NuCorePCTxtFail(txt, "slot: levels all takes no level after it");
    }
    if (!NuCorePCTxtMore(txt)) {
        return NuCorePCTxtFail(txt, "slot: levels needs all or one level at least");
    }
    /* the line's levels, then one list of them (the reader's lists grow one a word: slot's is the names) */
    const char *levels[NUCOREPC_TXT_WORDS];
    uint32_t count = 0;
    while (NuCorePCTxtMore(txt) && count < NUCOREPC_TXT_WORDS) {
        if (!NuCorePCTxtString(txt, &levels[count++])) {
            return false;
        }
    }
    s->levels = NuCorePCArenaAlloc(txt->arena, count, sizeof(*s->levels));
    if (!s->levels) {
        return NuCorePCTxtFail(txt, "out of memory");
    }
    memcpy(s->levels, levels, count * sizeof(*levels));
    s->level_count = count;
    return true;
}

static const NUCOREPCWORD_s names_words[] = {
    { .name = "ptlnames", .read = names_version },
    { .name = "slot", .read = names_slot, .repeat = true },
};
static const NUCOREPCVOCABULARY_s names_vocabulary = { names_words, sizeof(names_words) / sizeof(names_words[0]) };

bool NwPtlPCNamesRead(NwPtlPCNames *out, const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    memset(out, 0, sizeof(*out));
    if (size >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) {
        text += 3; /* a UTF-8 mark, as some editors save one */
        size -= 3;
    }
    out->version = -1;
    out->arena = NuCorePCArenaCreate();
    if (!out->arena) {
        return NuCorePCFail(error, "%s: out of memory", where);
    }
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where, .arena = out->arena, .error = error };
    if (!NuCorePCTxtRead(&txt, &names_vocabulary, out)) {
        return false;
    }
    if (out->version != 1) {
        return NuCorePCFail(error, "%s: expected ptlnames 1 on the first line", where);
    }
    for (uint32_t i = 0; i < out->count; i++) {
        const NwPtlPCName *a = &out->names[i];
        for (uint32_t j = 0; j < i; j++) {
            const NwPtlPCName *b = &out->names[j];
            if (a->slot ? b->slot && !strcmp(a->slot, b->slot) : a->index == b->index) {
                return NuCorePCFail(error, "%s:%d: slot %s is given at line %d already", where, a->line,
                                    a->slot ? a->slot : "(index)", b->line);
            }
        }
    }
    return true;
}

void NwPtlPCNamesFree(NwPtlPCNames *n)
{
    if (n) {
        NuCorePCArenaDestroy(n->arena);
        memset(n, 0, sizeof(*n));
    }
}
