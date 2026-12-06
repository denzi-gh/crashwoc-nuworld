#ifndef NW_GFX_SCENETEXTURE_H
#define NW_GFX_SCENETEXTURE_H
#include "gfx/gl.h"
#include "port/gsp/nugscnpc.h"
/* Render thread, current active texture unit. Returns zero on failure.
   Compressed uploads fall back to RGBA8 when unsupported; force_decode exercises that path. */
GLuint nw_scenetexture_upload(const NUGSCNPCTEXTURE_s *texture, bool force_decode);
#endif
