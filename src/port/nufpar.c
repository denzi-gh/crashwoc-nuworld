/* The legacy NuFPar names the game code calls, each forwarded to NuFParPC. Nothing else lives here. */
#include "port/nufparpc.h"

char NuGetChar(struct nufpar_s *parser) { return NuFParPCGetChar(parser); }
int NuFParGetLine(struct nufpar_s *parser) { return NuFParPCGetLine(parser); }
int NuFParGetWord(struct nufpar_s *parser) { return NuFParPCGetWord(parser); }
int NuFParGetInt(struct nufpar_s *parser) { return NuFParPCGetInt(parser); }
float NuFParGetFloat(struct nufpar_s *parser) { return NuFParPCGetFloat(parser); }
void NuFParGetPos(struct nufpar_s *parser, struct nufparpos_s *pos) { NuFParPCGetPos(parser, pos); }
void NuFParSetPos(struct nufpar_s *parser, struct nufparpos_s *pos) { NuFParPCSetPos(parser, pos); }
int NuFParPushCom(struct nufpar_s *parser, struct nufpcomjmp_s *command) { return NuFParPCPushCom(parser, command); }
void NuFParPopCom(struct nufpar_s *parser) { NuFParPCPopCom(parser); }
int NuFParInterpretWord(struct nufpar_s *parser) { return NuFParPCInterpretWord(parser); }
void NuFParUnGetWord(struct nufpar_s *parser) { NuFParPCUnGetWord(parser); }
void NuFParClose(struct nufpar_s *parser) { NuFParPCClose(parser); }
struct nufpar_s *NuFParOpen(int handle) { return NuFParPCOpen(handle); }
void NuFParDestroy(struct nufpar_s *parser) { NuFParPCDestroy(parser); }
struct nufpar_s *NuFParCreate(char *name) { return NuFParPCCreate(name); }
