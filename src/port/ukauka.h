/* Uka Uka. His models carry a halo behind the mask: a flat card under a red gradient, rigid on the mask's joint.
   As one of them loads, that piece is marked, and the renderer draws his aura round the mask in its place
   (gfx/ukaaura.h). The mark is on the piece's GPU record, which a disc model (.GHG) and a PC one (.HGP) both have:
   nothing else of the model, its file or its animation changes. */
#ifndef NUWORLD_PORT_UKAUKA_H
#define NUWORLD_PORT_UKAUKA_H

struct NUHGOBJ_s;

/* A model just read from `file` (any path, either slash, any case): if it is one of Uka Uka's, its halo is marked.
   Game thread, before the model is first drawn. */
void nw_ukauka_model(struct NUHGOBJ_s *hobj, const char *file);

#endif
