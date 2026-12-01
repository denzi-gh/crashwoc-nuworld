/* NuFParPC: the PC text parser. A line reader, a word tokenizer and a command table over one text file.
 * The record stays the legacy struct nufpar_s, because game code reads its fields; text longer than the
 * legacy arrays is reached through NuFParPCLine and NuFParPCWord. */
#ifndef NUWORLD_PORT_NUFPARPC_H
#define NUWORLD_PORT_NUFPARPC_H
#include "nucore/nufpar.h"

/* Lifetime. Create and Destroy own the file handle; Open and Close leave it to the caller. */
struct nufpar_s *NuFParPCCreate(const char *name);
struct nufpar_s *NuFParPCOpen(int handle);
struct nufpar_s *NuFParPCOpenSized(int handle, int size); /* Known-size streams. */
void NuFParPCClose(struct nufpar_s *parser);
void NuFParPCDestroy(struct nufpar_s *parser);

/* Reading. Lengths are returned; 0 is end of file, an empty rest of line, or an error. */
char NuFParPCGetChar(struct nufpar_s *parser);
int NuFParPCGetLine(struct nufpar_s *parser);
int NuFParPCGetWord(struct nufpar_s *parser);
void NuFParPCUnGetWord(struct nufpar_s *parser);
int NuFParPCGetInt(struct nufpar_s *parser);
float NuFParPCGetFloat(struct nufpar_s *parser);

/* Text of the current line and word at full length. Valid until the next read; copy to keep. */
const char *NuFParPCLine(const struct nufpar_s *parser);
const char *NuFParPCWord(const struct nufpar_s *parser);

/* Position. */
void NuFParPCGetPos(struct nufpar_s *parser, struct nufparpos_s *pos);
void NuFParPCSetPos(struct nufpar_s *parser, struct nufparpos_s *pos);

/* Command tables: the top table of the stack maps the current word to a handler. */
int NuFParPCPushCom(struct nufpar_s *parser, struct nufpcomjmp_s *commands);
void NuFParPCPopCom(struct nufpar_s *parser);
int NuFParPCInterpretWord(struct nufpar_s *parser);

/* Limits and errors. An error is persistent: every later read returns 0. */
int NuFParPCSetLimits(struct nufpar_s *parser, int line, int word);
const char *NuFParPCGetError(const struct nufpar_s *parser);

#endif
