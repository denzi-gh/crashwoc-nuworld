#include "menus/words.h"

#define NW_WORD_TEXTS(id, ...) { __VA_ARGS__ },
static const char *const nw_words[NW_WORD_COUNT][NW_WORD_LANGUAGES] = { NW_WORDS(NW_WORD_TEXTS) };
#undef NW_WORD_TEXTS

const char *nw_word(NwWord w, int language)
{
    return (unsigned)w < NW_WORD_COUNT && (unsigned)language < NW_WORD_LANGUAGES ? nw_words[w][language] : "";
}
