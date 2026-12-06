/* NuCorePC's line reader of the .TXT files that go with the binaries (docs/formats/cut-nxg.md, "The text"): a word and
   its values on each line, blocks between braces. A format gives its vocabulary; the reader does the rest. */
#ifndef NUCOREPC_TXT_H
#define NUCOREPC_TXT_H

#include "port/nucorepc/nucorepc.h"

/* A vocabulary is a table of words; each word has a small function that
   reads its values from the line into the target, and a block word opens the element its block's words fill. */
#define NUCOREPC_TXT_WORDS 32   /* words on one line */
#define NUCOREPC_TXT_LINE 1024  /* characters on one line */
#define NUCOREPC_TXT_VOCABULARY 64

typedef struct NUCOREPCTXT_s NUCOREPCTXT_s;
typedef struct NUCOREPCVOCABULARY_s NUCOREPCVOCABULARY_s;

typedef struct NUCOREPCWORD_s {
    const char *name;
    bool (*read)(NUCOREPCTXT_s *txt, void *target);   /* a word with values */
    void *(*open)(NUCOREPCTXT_s *txt, void *target);  /* a block word: the element its block fills */
    const NUCOREPCVOCABULARY_s *block;
    bool repeat;
} NUCOREPCWORD_s;

struct NUCOREPCVOCABULARY_s {
    const NUCOREPCWORD_s *words;
    size_t count;
};

struct NUCOREPCTXT_s {
    const char *text, *where;
    size_t size, pos;
    int line;
    char buffer[NUCOREPC_TXT_LINE];
    char *words[NUCOREPC_TXT_WORDS];
    int count, next; /* the line's words, and the next one a value is read from */
    uint32_t *capacity; /* of the list of the word being read (the vocabulary's words, by index) */
    NUCOREPCARENA_s *arena;
    NUCOREPCERROR_s *error;
};

bool NuCorePCTxtRead(NUCOREPCTXT_s *txt, const NUCOREPCVOCABULARY_s *vocabulary, void *target);
bool NuCorePCTxtFail(NUCOREPCTXT_s *txt, const char *format, ...);

/* The next value of the line; each fails with the line's number when there is none or it is not one. */
bool NuCorePCTxtFloat(NUCOREPCTXT_s *txt, float *out);
bool NuCorePCTxtDouble(NUCOREPCTXT_s *txt, double *out); /* for values a format scales before rounding to float */
bool NuCorePCTxtInt(NUCOREPCTXT_s *txt, int32_t *out);
bool NuCorePCTxtByte(NUCOREPCTXT_s *txt, int16_t *out); /* 0-255 */
bool NuCorePCTxtString(NUCOREPCTXT_s *txt, const char **out);
bool NuCorePCTxtChoice(NUCOREPCTXT_s *txt, const char *const *names, int count, int32_t *out);
bool NuCorePCTxtOption(NUCOREPCTXT_s *txt, const char *name); /* the next word is name: taken */
bool NuCorePCTxtMore(const NUCOREPCTXT_s *txt);               /* values left on the line */

/* A new zeroed element at the end of the list of the word being read. */
void *NuCorePCTxtPush(NUCOREPCTXT_s *txt, void **items, uint32_t *count, size_t size);
#define NUCOREPC_PUSH(txt, items, count) NuCorePCTxtPush((txt), (void **)&(items), &(count), sizeof(*(items)))

#endif /* NUCOREPC_TXT_H */
