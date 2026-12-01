/* NuFParPC: the PC text parser. See nufparpc.h; the legacy names live in nufpar.c. */
#include "port/nufparpc.h"
#include "nu_libc.h"
#include <limits.h>
#include <stddef.h>

#ifndef NW_FPAR_TEXT_BUDGET
#define NW_FPAR_TEXT_BUDGET (16u << 20)
#endif

#define FILE_CHUNK ((int)sizeof(((struct nufpar_s *)0)->fbuff))
#define LEGACY_LINE_LIMIT 256
#define LEGACY_WORD_LIMIT 255
#define COMMAND_STACK_TOP 7

extern int NuFileOpen(char *name, int mode);
extern int NuFileRead(int handle, void *data, int size);
extern int NuFileOpenSize(int handle);
extern void NuFileClose(int handle);
extern void *NuMemAllocFn(int size, char *file, int line);
extern void NuMemFreeFn(void *ptr, char *file, int line);

/* Lives right after the record, in the same allocation, followed by the two text buffers. */
typedef struct NuFParPCState {
    char *line, *word;
    const char *error;
    int line_limit, word_limit, old_line_pos;
} NuFParPCState;

static NuFParPCState *state(const struct nufpar_s *parser)
{
    return (NuFParPCState *)(parser + 1);
}

static int fail(struct nufpar_s *parser, const char *error)
{
    NuFParPCState *s = state(parser);
    s->error = error;
    s->line[0] = s->word[0] = 0;
    parser->lbuff[0] = parser->wbuff[0] = 0;
    return 0;
}

/* Long text is available through the accessors, never silently truncated into the legacy view. */
static int finish(char *text, char *legacy, size_t capacity, int length)
{
    text[length] = 0;
    if ((size_t)length < capacity) {
        memcpy(legacy, text, (size_t)length + 1);
    } else {
        legacy[0] = 0;
    }
    return length;
}

/* ---- Lifetime ---- */

struct nufpar_s *NuFParPCOpenSized(int handle, int size)
{
    size_t capacity = size >= 0 ? (size_t)size + 1 : 0;
    size_t header = sizeof(struct nufpar_s) + sizeof(NuFParPCState);
    if (!capacity || (size_t)size > NW_FPAR_TEXT_BUDGET || capacity > ((size_t)INT_MAX - header) / 2) {
        return NULL;
    }
    struct nufpar_s *parser = NuMemAllocFn((int)(header + 2 * capacity), __FILE__, __LINE__);
    if (!parser) {
        return NULL;
    }
    memset(parser, 0, sizeof(*parser));
    NuFParPCState *s = state(parser);
    *s = (NuFParPCState){.line_limit = LEGACY_LINE_LIMIT, .word_limit = LEGACY_WORD_LIMIT};
    s->line = (char *)(s + 1);
    s->word = s->line + capacity;
    s->line[0] = s->word[0] = 0;
    parser->fh = handle;
    parser->buffend = parser->line_num = parser->compos = -1;
    parser->size = size;
    return parser;
}

struct nufpar_s *NuFParPCOpen(int handle)
{
    return NuFParPCOpenSized(handle, NuFileOpenSize(handle));
}

struct nufpar_s *NuFParPCCreate(const char *name)
{
    int handle = NuFileOpen((char *)name, 0);
    if (!handle) {
        return NULL;
    }
    struct nufpar_s *parser = NuFParPCOpen(handle);
    if (!parser) {
        NuFileClose(handle);
    }
    return parser;
}

void NuFParPCClose(struct nufpar_s *parser)
{
    NuMemFreeFn(parser, __FILE__, __LINE__);
}

void NuFParPCDestroy(struct nufpar_s *parser)
{
    int handle = parser->fh;
    NuFParPCClose(parser);
    NuFileClose(handle);
}

/* ---- Reading ---- */

/* Refills fbuff with the next chunk of the file. False at end of file. */
static int refill(struct nufpar_s *parser)
{
    if (parser->buffend + 1 >= parser->size) {
        return 0;
    }
    int start = parser->buffend < 0 ? 0 : parser->buffend;
    int count = parser->size - start;
    if (count > FILE_CHUNK) {
        count = FILE_CHUNK;
    }
    int read = NuFileRead(parser->fh, parser->fbuff, count);
    parser->buffstart = parser->buffend + 1;
    parser->buffend += read;
    return read != 0;
}

char NuFParPCGetChar(struct nufpar_s *parser)
{
    if (parser->cpos > parser->buffend && !refill(parser)) {
        return 0;
    }
    return parser->fbuff[parser->cpos++ - parser->buffstart];
}

/* Consumes one line ending whose first character is c. A CR takes the character after it. */
static int ends_line(struct nufpar_s *parser, char c)
{
    if (c == '\r') {
        NuFParPCGetChar(parser);
    }
    return c == '\r' || c == '\n' || c == 0;
}

static void skip_comment(struct nufpar_s *parser)
{
    while (!ends_line(parser, NuFParPCGetChar(parser))) {
    }
}

/* Blank lines and lines starting with ';' are skipped; a ';' later in a line is text. */
int NuFParPCGetLine(struct nufpar_s *parser)
{
    NuFParPCState *s = state(parser);
    if (s->error) {
        return 0;
    }
    int length = 0;
    parser->line_pos = 0;
    parser->line_num++;
    for (;;) {
        char c = NuFParPCGetChar(parser);
        if (c == ';' && length == 0) {
            skip_comment(parser);
            parser->line_num++;
        } else if (ends_line(parser, c)) {
            if (c == 0 || length != 0) {
                return finish(s->line, parser->lbuff, sizeof(parser->lbuff), length);
            }
            parser->line_num++;
        } else {
            if (length >= s->line_limit || length >= parser->size) {
                return fail(parser, "line limit exceeded");
            }
            s->line[length++] = c;
        }
    }
}

static int separates_words(char c)
{
    return c == ' ' || c == '\t' || c == ',';
}

/* Words end at spaces, tabs and commas. Quotes hold separators inside a word and are dropped. */
int NuFParPCGetWord(struct nufpar_s *parser)
{
    NuFParPCState *s = state(parser);
    if (s->error) {
        return 0;
    }
    if (parser->line_pos < 0 || parser->line_pos > parser->size) {
        return fail(parser, "invalid parser position");
    }
    int length = 0;
    int quoted = 0;
    s->old_line_pos = parser->line_pos;
    for (char c; (c = s->line[parser->line_pos]) != 0; parser->line_pos++) {
        if (c == '"') {
            quoted = !quoted;
        } else if (quoted || !separates_words(c)) {
            if (length >= s->word_limit || length >= parser->size) {
                return fail(parser, "word limit exceeded");
            }
            s->word[length++] = c;
        } else if (length != 0) {
            break;
        }
    }
    return finish(s->word, parser->wbuff, sizeof(parser->wbuff), length);
}

void NuFParPCUnGetWord(struct nufpar_s *parser)
{
    parser->line_pos = state(parser)->old_line_pos;
}

int NuFParPCGetInt(struct nufpar_s *parser)
{
    NuFParPCGetWord(parser);
    return parser->wbuff[0] ? atoi(parser->wbuff) : 0;
}

float NuFParPCGetFloat(struct nufpar_s *parser)
{
    NuFParPCGetWord(parser);
    return parser->wbuff[0] ? (float)atof(parser->wbuff) : 0.0f;
}

const char *NuFParPCLine(const struct nufpar_s *parser)
{
    return state(parser)->line;
}

const char *NuFParPCWord(const struct nufpar_s *parser)
{
    return state(parser)->word;
}

/* ---- Position ---- */

void NuFParPCGetPos(struct nufpar_s *parser, struct nufparpos_s *pos)
{
    pos->line_num = parser->line_num;
    pos->line_pos = parser->line_pos;
    pos->cpos = parser->cpos;
    pos->buffstart = parser->buffstart;
    pos->buffend = parser->buffend;
}

/* As in retail the line number is not restored. A position outside fbuff forces a refill. */
void NuFParPCSetPos(struct nufpar_s *parser, struct nufparpos_s *pos)
{
    parser->cpos = pos->cpos;
    parser->line_pos = pos->line_pos;
    if (parser->cpos < parser->buffstart || parser->cpos > parser->buffend) {
        parser->buffend = parser->cpos - 1;
    }
}

/* ---- Command tables ---- */

/* The new stack depth, or -1 when the stack is full. */
int NuFParPCPushCom(struct nufpar_s *parser, struct nufpcomjmp_s *commands)
{
    if (parser->compos >= COMMAND_STACK_TOP) {
        return -1;
    }
    parser->comstack[++parser->compos] = commands;
    return parser->compos;
}

void NuFParPCPopCom(struct nufpar_s *parser)
{
    if (parser->compos >= 0) {
        parser->compos--;
    }
}

/* Runs the handler the top table gives the current word. False when no table or no entry matches. */
int NuFParPCInterpretWord(struct nufpar_s *parser)
{
    if (parser->compos < 0) {
        return 0;
    }
    for (struct nufpcomjmp_s *command = parser->comstack[parser->compos]; command->fname; command++) {
        if (strcasecmp(command->fname, parser->wbuff) == 0) {
            command->func(parser);
            return 1;
        }
    }
    return 0;
}

/* ---- Limits and errors ---- */

int NuFParPCSetLimits(struct nufpar_s *parser, int line, int word)
{
    NuFParPCState *s = state(parser);
    if (s->error) {
        return 0;
    }
    if (line < 1 || word < 1) {
        return fail(parser, "invalid parser limits");
    }
    s->line_limit = line < parser->size ? line : parser->size;
    s->word_limit = word < parser->size ? word : parser->size;
    return 1;
}

const char *NuFParPCGetError(const struct nufpar_s *parser)
{
    return state(parser)->error;
}
