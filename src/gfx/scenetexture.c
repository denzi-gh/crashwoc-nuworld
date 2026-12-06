#include "gfx/scenetexture.h"
#include <limits.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "platform/log.h"
#define BCDECDEF static inline
#define BCDEC_IMPLEMENTATION
#include "thirdparty/bcdec.h"

#define CUBE 0x8513
#define CUBE_FACE 0x8515

static bool native_bc(uint32_t format)
{
    if (format==NUGSCNPC_FMT_BC7) {
        GLint major=0,minor=0;
        glGetIntegerv(0x821B,&major);glGetIntegerv(0x821C,&minor);
        return major>4 || (major==4 && minor>=2) || SDL_GL_ExtensionSupported("GL_ARB_texture_compression_bptc") ||
               SDL_GL_ExtensionSupported("GL_EXT_texture_compression_bptc");
    }
    return SDL_GL_ExtensionSupported("GL_EXT_texture_compression_s3tc") ||
           (format==NUGSCNPC_FMT_BC1 && SDL_GL_ExtensionSupported("GL_EXT_texture_compression_dxt1"));
}

static void decode(uint32_t format,const uint8_t *source,uint8_t *pixels,uint32_t w,uint32_t h)
{
    const uint32_t bytes=format==NUGSCNPC_FMT_BC1 ? 8:16;
    for (uint32_t y=0;y<h;y+=4) for (uint32_t x=0;x<w;x+=4) {
        uint64_t block[2]={0}; uint32_t tile[16];
        memcpy(block,source,bytes);source+=bytes;
        if (format==NUGSCNPC_FMT_BC1) bcdec_bc1(block,tile,16);
        else if (format==NUGSCNPC_FMT_BC3) bcdec_bc3(block,tile,16);
        else bcdec_bc7(block,tile,16);
        for (uint32_t row=0;row<4 && y+row<h;row++)
            memcpy(pixels+((size_t)(y+row)*w+x)*4,tile+row*4,(size_t)SDL_min(4u,w-x)*4);
    }
}

GLuint nw_scenetexture_upload(const NUGSCNPCTEXTURE_s *t,bool force_decode)
{
    if (!t || !t->data || !t->width || !t->height || !t->levels) return 0;
    bool half=t->format==NUGSCNPC_FMT_RGBA16F;
    bool bc=t->format==NUGSCNPC_FMT_BC1 || t->format==NUGSCNPC_FMT_BC3 || t->format==NUGSCNPC_FMT_BC7;
    if (!bc && !half && t->format!=NUGSCNPC_FMT_RGBA8) return 0;
    bool cube=(t->flags & NUGSCNPC_TEX_CUBE)!=0;
    GLint limit=0;glGetIntegerv(cube ? 0x851C:GL_MAX_TEXTURE_SIZE,&limit);
    if (t->width>(uint32_t)limit || t->height>(uint32_t)limit || (cube && t->width!=t->height)) return 0;
    uint64_t expected=0;
    for (uint32_t l=0,w=t->width,h=t->height;l<t->levels;l++,w=SDL_max(1u,w/2),h=SDL_max(1u,h/2))
        expected+=(cube ? 6u:1u)*(bc ? (uint64_t)((w+3)/4)*((h+3)/4)*(t->format==NUGSCNPC_FMT_BC1 ? 8u:16u) :
                                 (uint64_t)w*h*(half ? 8u:4u));
    if (expected!=t->size || expected>INT_MAX) return 0;
    bool compressed=bc && !force_decode && native_bc(t->format);
    GLenum target=cube ? CUBE:GL_TEXTURE_2D;
    GLuint texture=0;
    /* A rejected compressed format/layout retries the complete texture, never a mixture of mip formats. */
    for (int attempt=0;attempt<2;attempt++) {
        glGenTextures(1,&texture);glBindTexture(target,texture);
        glPixelStorei(GL_UNPACK_ALIGNMENT,1);
        glTexParameteri(target,GL_TEXTURE_MAX_LEVEL,(GLint)t->levels-1);
        glTexParameteri(target,GL_TEXTURE_MIN_FILTER,t->levels>1 ? GL_LINEAR_MIPMAP_LINEAR:GL_LINEAR);
        glTexParameteri(target,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        if (cube) {
            glTexParameteri(target,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
            glTexParameteri(target,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
            glTexParameteri(target,GL_TEXTURE_WRAP_R,GL_CLAMP_TO_EDGE);
        }
        uint8_t *pixels=NULL;
        if (bc && !compressed) {
            if ((uint64_t)t->width*t->height>SIZE_MAX/4) { glDeleteTextures(1,&texture);return 0; }
            pixels=SDL_malloc((size_t)t->width*t->height*4);
            if (!pixels) { glDeleteTextures(1,&texture);return 0; }
        }
        const uint8_t *source=t->data;bool ok=true;
        for (uint32_t l=0,w=t->width,h=t->height;l<t->levels && ok;l++,w=SDL_max(1u,w/2),h=SDL_max(1u,h/2)) {
            size_t bytes=bc ? (size_t)((w+3)/4)*((h+3)/4)*(t->format==NUGSCNPC_FMT_BC1 ? 8u:16u) : (size_t)w*h*(half ? 8u:4u);
            for (int f=0;f<(cube ? 6:1);f++) {
                GLenum face=cube ? CUBE_FACE+f:GL_TEXTURE_2D;
                if (compressed) {
                    GLenum fmt=t->format==NUGSCNPC_FMT_BC1 ? 0x83F1:t->format==NUGSCNPC_FMT_BC3 ? 0x83F3:0x8E8C;
                    glCompressedTexImage2D(face,(GLint)l,fmt,(GLsizei)w,(GLsizei)h,0,(GLsizei)bytes,source);
                } else {
                    if (bc) decode(t->format,source,pixels,w,h);
                    glTexImage2D(face,(GLint)l,half ? GL_RGBA16F:GL_RGBA8,(GLsizei)w,(GLsizei)h,0,GL_RGBA,
                                 half ? 0x140B:GL_UNSIGNED_BYTE,bc ? pixels:source);
                }
                source+=bytes;
                if (glGetError()!=GL_NO_ERROR) { ok=false;break; }
            }
        }
        SDL_free(pixels);
        if (ok) return texture;
        glDeleteTextures(1,&texture);texture=0;
        if (!compressed) break;
        compressed=false;
    }
    nw_log_warn(NW_LOG_GFX,"scenepc: texture upload failed (%ux%u, format %u)",t->width,t->height,t->format);
    return 0;
}
