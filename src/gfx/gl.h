#ifndef NUWORLD_GFX_GL_H
#define NUWORLD_GFX_GL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
#define NW_GLAPI __stdcall
#else
#define NW_GLAPI
#endif

typedef unsigned int GLenum;
typedef unsigned int GLbitfield;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef double GLdouble;
typedef unsigned char GLubyte;
typedef unsigned char GLboolean;
typedef char GLchar;
typedef short GLshort;
typedef unsigned short GLushort;
typedef ptrdiff_t GLsizeiptr;
typedef ptrdiff_t GLintptr;

#define GL_FALSE 0
#define GL_TRUE 1
#define GL_ZERO 0
#define GL_ONE 1
#define GL_NO_ERROR 0
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005
#define GL_NEVER 0x0200
#define GL_LESS 0x0201
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_DST_ALPHA 0x0304
#define GL_ONE_MINUS_DST_ALPHA 0x0305
#define GL_DST_COLOR 0x0306
#define GL_ONE_MINUS_DST_COLOR 0x0307
#define GL_LEQUAL 0x0203
#define GL_ALWAYS 0x0207
#define GL_FRONT_AND_BACK 0x0408
#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_STENCIL_BUFFER_BIT 0x00000400
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_DEPTH_TEST 0x0B71
#define GL_SCISSOR_TEST 0x0C11
#define GL_VIEWPORT 0x0BA2
#define GL_STENCIL_TEST 0x0B90
#define GL_KEEP 0x1E00
#define GL_INCR_WRAP 0x8507
#define GL_DECR_WRAP 0x8508
#define GL_BLEND 0x0BE2
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_TEXTURE_2D 0x0DE1
#define GL_UNSIGNED_BYTE 0x1401
#define GL_SHORT 0x1402
#define GL_UNSIGNED_SHORT 0x1403
#define GL_UNSIGNED_INT 0x1405
#define GL_RGBA 0x1908
#define GL_RGBA16F 0x881A
#define GL_DEPTH_WRITEMASK 0x0B72
#define GL_FLOAT 0x1406
#define GL_LINE 0x1B01
#define GL_FILL 0x1B02
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_DEBUG_OUTPUT 0x92E0
#define GL_DEBUG_OUTPUT_SYNCHRONOUS 0x8242
#define GL_DEBUG_TYPE_ERROR 0x824C
#define GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR 0x824E
#define GL_DEBUG_SEVERITY_HIGH 0x9146
#define GL_DEBUG_SEVERITY_MEDIUM 0x9147
#define GL_DEBUG_SEVERITY_NOTIFICATION 0x826B
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_NEAREST_MIPMAP_NEAREST 0x2700
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_TEXTURE_WRAP_R 0x8072
#define GL_TEXTURE_3D 0x806F
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#define GL_DEPTH_COMPONENT 0x1902
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_TEXTURE_COMPARE_MODE 0x884C
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#define GL_COMPARE_REF_TO_TEXTURE 0x884E
#define GL_POLYGON_OFFSET_FILL 0x8037
#define GL_NONE 0
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_ACTIVE_TEXTURE 0x84E0
#define GL_TEXTURE_BINDING_2D 0x8069
#define GL_MAX_ARRAY_TEXTURE_LAYERS 0x88FF
#define GL_REPEAT 0x2901
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_FUNC_ADD 0x8006
#define GL_FUNC_SUBTRACT 0x800A
#define GL_FUNC_REVERSE_SUBTRACT 0x800B
#define GL_SAMPLES 0x80A9
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_R8UI 0x8232
#define GL_TEXTURE0 0x84C0
#define GL_ARRAY_BUFFER 0x8892
#define GL_ARRAY_BUFFER_BINDING 0x8894
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_STREAM_DRAW 0x88E0
#define GL_STATIC_DRAW 0x88E4
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_GEOMETRY_SHADER 0x8DD9
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84
#define GL_RGBA8 0x8058
#define GL_DEPTH_STENCIL 0x84F9
#define GL_UNSIGNED_INT_24_8 0x84FA
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_FRAMEBUFFER 0x8D40
#define GL_RENDERBUFFER 0x8D41
#define GL_MAX_SAMPLES 0x8D57
#define GL_RGBA8UI 0x8D7C
#define GL_RED_INTEGER 0x8D94
#define GL_RGBA_INTEGER 0x8D99
#define GL_TEXTURE_BUFFER 0x8C2A
#define GL_TEXTURE_BINDING_BUFFER 0x8C2C
#define GL_RGBA32F 0x8814
#define GL_R32F 0x822E

/* X(return type, name, parameter list) */
#define NW_GL_FUNCTIONS(X) \
    X(void, glClear, (GLbitfield mask)) \
    X(void, glClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a)) \
    X(void, glViewport, (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void, glScissor, (GLint x, GLint y, GLsizei w, GLsizei h)) \
    X(void, glClearDepth, (GLdouble depth)) \
    X(const GLubyte *, glGetString, (GLenum name)) \
    X(GLenum, glGetError, (void)) \
    X(void, glGetIntegerv, (GLenum pname, GLint *data)) \
    X(void, glEnable, (GLenum cap)) \
    X(void, glDisable, (GLenum cap)) \
    X(void, glDepthFunc, (GLenum func)) \
    X(void, glDepthMask, (GLboolean flag)) \
    X(void, glColorMask, (GLboolean r, GLboolean g, GLboolean b, GLboolean a)) \
    X(void, glStencilFunc, (GLenum func, GLint ref, GLuint mask)) \
    X(void, glStencilOp, (GLenum sfail, GLenum dpfail, GLenum dppass)) \
    X(void, glStencilMask, (GLuint mask)) \
    X(void, glClearStencil, (GLint s)) \
    X(void, glBlendFuncSeparate, (GLenum srgb, GLenum drgb, GLenum salpha, GLenum dalpha)) \
    X(void, glBlendEquationSeparate, (GLenum rgb, GLenum alpha)) \
    X(void, glPolygonMode, (GLenum face, GLenum mode)) \
    X(void, glPixelStorei, (GLenum pname, GLint param)) \
    X(void, glReadPixels, (GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void *data)) \
    X(void, glGenTextures, (GLsizei n, GLuint *textures)) \
    X(void, glDeleteTextures, (GLsizei n, const GLuint *textures)) \
    X(void, glBindTexture, (GLenum target, GLuint texture)) \
    X(void, glActiveTexture, (GLenum texture)) \
    X(void, glTexParameteri, (GLenum target, GLenum pname, GLint param)) \
    X(void, glGenerateMipmap, (GLenum target)) \
    X(void, glGetTexImage, (GLenum target, GLint level, GLenum format, GLenum type, void *pixels)) \
    X(void, glGetTexLevelParameteriv, (GLenum target, GLint level, GLenum pname, GLint *value)) \
    X(void, glCompressedTexImage2D, (GLenum target, GLint level, GLenum format, GLsizei width, GLsizei height, \
        GLint border, GLsizei size, const void *data)) \
    X(void, glTexImage2D, (GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, \
        GLint border, GLenum format, GLenum type, const void *pixels)) \
    X(void, glTexSubImage2D, (GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, \
        GLenum format, GLenum type, const void *pixels)) \
    X(void, glGenBuffers, (GLsizei n, GLuint *buffers)) \
    X(void, glDeleteBuffers, (GLsizei n, const GLuint *buffers)) \
    X(void, glBindBuffer, (GLenum target, GLuint buffer)) \
    X(void, glBufferData, (GLenum target, GLsizeiptr size, const void *data, GLenum usage)) \
    X(void, glBufferSubData, (GLenum target, GLintptr offset, GLsizeiptr size, const void *data)) \
    X(void, glTexBuffer, (GLenum target, GLenum internalformat, GLuint buffer)) \
    X(void, glGenVertexArrays, (GLsizei n, GLuint *arrays)) \
    X(void, glDeleteVertexArrays, (GLsizei n, const GLuint *arrays)) \
    X(void, glBindVertexArray, (GLuint array)) \
    X(void, glEnableVertexAttribArray, (GLuint index)) \
    X(void, glVertexAttribPointer, \
        (GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer)) \
    X(void, glVertexAttribIPointer, (GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer)) \
    X(GLuint, glCreateShader, (GLenum type)) \
    X(void, glShaderSource, (GLuint shader, GLsizei count, const GLchar *const *string, const GLint *length)) \
    X(void, glCompileShader, (GLuint shader)) \
    X(void, glGetShaderiv, (GLuint shader, GLenum pname, GLint *params)) \
    X(void, glGetShaderInfoLog, (GLuint shader, GLsizei size, GLsizei *length, GLchar *log)) \
    X(void, glDeleteShader, (GLuint shader)) \
    X(GLuint, glCreateProgram, (void)) \
    X(void, glAttachShader, (GLuint program, GLuint shader)) \
    X(void, glLinkProgram, (GLuint program)) \
    X(void, glGetProgramiv, (GLuint program, GLenum pname, GLint *params)) \
    X(void, glGetProgramInfoLog, (GLuint program, GLsizei size, GLsizei *length, GLchar *log)) \
    X(void, glUseProgram, (GLuint program)) \
    X(void, glDeleteProgram, (GLuint program)) \
    X(GLint, glGetUniformLocation, (GLuint program, const GLchar *name)) \
    X(void, glUniformMatrix4fv, (GLint location, GLsizei count, GLboolean transpose, const GLfloat *value)) \
    X(void, glUniform1i, (GLint location, GLint v0)) \
    X(void, glUniform1iv, (GLint location, GLsizei count, const GLint *value)) \
    X(void, glUniform1f, (GLint location, GLfloat v0)) \
    X(void, glUniform1fv, (GLint location, GLsizei count, const GLfloat *value)) \
    X(void, glUniform2fv, (GLint location, GLsizei count, const GLfloat *value)) \
    X(void, glUniform4i, (GLint location, GLint v0, GLint v1, GLint v2, GLint v3)) \
    X(void, glUniform2i, (GLint location, GLint v0, GLint v1)) \
    X(void, glUniform4fv, (GLint location, GLsizei count, const GLfloat *value)) \
    X(void, glUniform4uiv, (GLint location, GLsizei count, const GLuint *value)) \
    X(void, glGenSamplers, (GLsizei n, GLuint *samplers)) \
    X(void, glDeleteSamplers, (GLsizei n, const GLuint *samplers)) \
    X(void, glBindSampler, (GLuint unit, GLuint sampler)) \
    X(void, glSamplerParameteri, (GLuint sampler, GLenum pname, GLint param)) \
    X(void, glUniform4ui, (GLint location, GLuint v0, GLuint v1, GLuint v2, GLuint v3)) \
    X(void, glUniform3ui, (GLint location, GLuint v0, GLuint v1, GLuint v2)) \
    X(void, glUniform3fv, (GLint location, GLsizei count, const GLfloat *value)) \
    X(void, glUniformMatrix3fv, (GLint location, GLsizei count, GLboolean transpose, const GLfloat *value)) \
    X(void, glUniform3i, (GLint location, GLint v0, GLint v1, GLint v2)) \
    X(void, glUniform4f, (GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3)) \
    X(void, glDrawElements, (GLenum mode, GLsizei count, GLenum type, const void *indices)) \
    X(void, glDrawElementsInstanced, (GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei instances)) \
    X(void, glDrawArrays, (GLenum mode, GLint first, GLsizei count)) \
    X(void, glDrawArraysInstanced, (GLenum mode, GLint first, GLsizei count, GLsizei instances)) \
    X(void, glVertexAttribDivisor, (GLuint index, GLuint divisor)) \
    X(void, glGenFramebuffers, (GLsizei n, GLuint *framebuffers)) \
    X(void, glDeleteFramebuffers, (GLsizei n, const GLuint *framebuffers)) \
    X(void, glBindFramebuffer, (GLenum target, GLuint framebuffer)) \
    X(GLenum, glCheckFramebufferStatus, (GLenum target)) \
    X(void, glFramebufferTexture2D, \
        (GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level)) \
    X(void, glGenRenderbuffers, (GLsizei n, GLuint *renderbuffers)) \
    X(void, glDeleteRenderbuffers, (GLsizei n, const GLuint *renderbuffers)) \
    X(void, glBindRenderbuffer, (GLenum target, GLuint renderbuffer)) \
    X(void, glRenderbufferStorageMultisample, \
        (GLenum target, GLsizei samples, GLenum internalformat, GLsizei width, GLsizei height)) \
    X(void, glFramebufferRenderbuffer, \
        (GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer)) \
    X(void, glBlitFramebuffer, (GLint srcX0, GLint srcY0, GLint srcX1, GLint srcY1, GLint dstX0, GLint dstY0, \
        GLint dstX1, GLint dstY1, GLbitfield mask, GLenum filter)) \
    X(void, glTexImage3D, (GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, \
        GLsizei depth, GLint border, GLenum format, GLenum type, const void *data)) \
    X(void, glFramebufferTextureLayer, (GLenum target, GLenum attachment, GLuint texture, GLint level, GLint layer)) \
    X(void, glPolygonOffset, (GLfloat factor, GLfloat units)) \
    X(void, glDrawBuffer, (GLenum buf)) \
    X(void, glReadBuffer, (GLenum src)) \
    X(void, glDrawBuffers, (GLsizei n, const GLenum *bufs)) \
    X(void, glFramebufferTexture, (GLenum target, GLenum attachment, GLuint texture, GLint level))

#define NW_GL_DECLARE(ret, name, params) \
    typedef ret (NW_GLAPI *PFN_nw_##name) params; \
    extern PFN_nw_##name nw_##name;
NW_GL_FUNCTIONS(NW_GL_DECLARE)
#undef NW_GL_DECLARE

#define glClear nw_glClear
#define glClearColor nw_glClearColor
#define glViewport nw_glViewport
#define glScissor nw_glScissor
#define glClearDepth nw_glClearDepth
#define glGetString nw_glGetString
#define glGetError nw_glGetError
#define glGetIntegerv nw_glGetIntegerv
#define glGetTexImage nw_glGetTexImage
#define glGetTexLevelParameteriv nw_glGetTexLevelParameteriv
#define glCompressedTexImage2D nw_glCompressedTexImage2D
#define glEnable nw_glEnable
#define glDisable nw_glDisable
#define glDepthFunc nw_glDepthFunc
#define glDepthMask nw_glDepthMask
#define glColorMask nw_glColorMask
#define glStencilFunc nw_glStencilFunc
#define glStencilOp nw_glStencilOp
#define glStencilMask nw_glStencilMask
#define glClearStencil nw_glClearStencil
#define glBlendFuncSeparate nw_glBlendFuncSeparate
#define glBlendEquationSeparate nw_glBlendEquationSeparate
#define glPolygonMode nw_glPolygonMode
#define glPixelStorei nw_glPixelStorei
#define glReadPixels nw_glReadPixels
#define glGenTextures nw_glGenTextures
#define glDeleteTextures nw_glDeleteTextures
#define glBindTexture nw_glBindTexture
#define glActiveTexture nw_glActiveTexture
#define glTexParameteri nw_glTexParameteri
#define glGenerateMipmap nw_glGenerateMipmap
#define glTexImage2D nw_glTexImage2D
#define glTexSubImage2D nw_glTexSubImage2D
#define glGenBuffers nw_glGenBuffers
#define glDeleteBuffers nw_glDeleteBuffers
#define glBindBuffer nw_glBindBuffer
#define glBufferData nw_glBufferData
#define glBufferSubData nw_glBufferSubData
#define glTexBuffer nw_glTexBuffer
#define glGenVertexArrays nw_glGenVertexArrays
#define glDeleteVertexArrays nw_glDeleteVertexArrays
#define glBindVertexArray nw_glBindVertexArray
#define glEnableVertexAttribArray nw_glEnableVertexAttribArray
#define glVertexAttribPointer nw_glVertexAttribPointer
#define glVertexAttribIPointer nw_glVertexAttribIPointer
#define glCreateShader nw_glCreateShader
#define glShaderSource nw_glShaderSource
#define glCompileShader nw_glCompileShader
#define glGetShaderiv nw_glGetShaderiv
#define glGetShaderInfoLog nw_glGetShaderInfoLog
#define glDeleteShader nw_glDeleteShader
#define glCreateProgram nw_glCreateProgram
#define glAttachShader nw_glAttachShader
#define glLinkProgram nw_glLinkProgram
#define glGetProgramiv nw_glGetProgramiv
#define glGetProgramInfoLog nw_glGetProgramInfoLog
#define glUseProgram nw_glUseProgram
#define glDeleteProgram nw_glDeleteProgram
#define glGetUniformLocation nw_glGetUniformLocation
#define glUniformMatrix4fv nw_glUniformMatrix4fv
#define glUniform1i nw_glUniform1i
#define glUniform1iv nw_glUniform1iv
#define glUniform1f nw_glUniform1f
#define glUniform1fv nw_glUniform1fv
#define glUniform2fv nw_glUniform2fv
#define glUniform4i nw_glUniform4i
#define glUniform2i nw_glUniform2i
#define glUniform4fv nw_glUniform4fv
#define glUniform4uiv nw_glUniform4uiv
#define glGenSamplers nw_glGenSamplers
#define glDeleteSamplers nw_glDeleteSamplers
#define glBindSampler nw_glBindSampler
#define glSamplerParameteri nw_glSamplerParameteri
#define glUniform4ui nw_glUniform4ui
#define glUniform3ui nw_glUniform3ui
#define glUniform3fv nw_glUniform3fv
#define glUniformMatrix3fv nw_glUniformMatrix3fv
#define glUniform3i nw_glUniform3i
#define glUniform4f nw_glUniform4f
#define glDrawElements nw_glDrawElements
#define glDrawArrays nw_glDrawArrays
#define glDrawArraysInstanced nw_glDrawArraysInstanced
#define glDrawElementsInstanced nw_glDrawElementsInstanced
#define glVertexAttribDivisor nw_glVertexAttribDivisor
#define glGenFramebuffers nw_glGenFramebuffers
#define glDeleteFramebuffers nw_glDeleteFramebuffers
#define glBindFramebuffer nw_glBindFramebuffer
#define glCheckFramebufferStatus nw_glCheckFramebufferStatus
#define glFramebufferTexture2D nw_glFramebufferTexture2D
#define glGenRenderbuffers nw_glGenRenderbuffers
#define glDeleteRenderbuffers nw_glDeleteRenderbuffers
#define glBindRenderbuffer nw_glBindRenderbuffer
#define glRenderbufferStorageMultisample nw_glRenderbufferStorageMultisample
#define glFramebufferRenderbuffer nw_glFramebufferRenderbuffer
#define glBlitFramebuffer nw_glBlitFramebuffer
#define glTexImage3D nw_glTexImage3D
#define glFramebufferTextureLayer nw_glFramebufferTextureLayer
#define glPolygonOffset nw_glPolygonOffset
#define glDrawBuffer nw_glDrawBuffer
#define glReadBuffer nw_glReadBuffer
#define glDrawBuffers nw_glDrawBuffers
#define glFramebufferTexture nw_glFramebufferTexture

/* Needs a current GL context. */
bool nw_gl_load(void);

/* Scene colour boundary. Shader source wrappers preserve the ordinary shaders when linear is false.
   Depth-only shaders are passed through; colours and alpha keep separate transfer rules. */
void nw_gl_colour_source(GLuint shader, GLenum type, GLsizei count, const GLchar *const *parts, const GLint *lengths);
void nw_gl_colour_use(GLuint program);
void nw_gl_colour_delete(GLuint program);
void nw_gl_colour_texture(GLuint program, bool linear);
void nw_gl_colour_linear(bool linear);
bool nw_gl_colour_is_linear(void);
void nw_gl_colour_reset(void);

/* The fog the draws that follow take by their own depth, each fragment's: the scene behind them has its fog already
   (docs/formats/sky.md). Every colour program holds it; a draw takes it only when it says how it blends, after its
   program is bound (nw_gl_colour_use leaves it with none). NULL: no fog from here on. */
/* Whether a program linked has finished building: its driver may build on threads of its own (KHR_parallel_shader_compile)
   for as long as nothing asks how it went, which waits. True too where the driver cannot say. */
bool nw_gl_built(GLuint program);

typedef struct NwGlFog {
    int model;             /* 1 cosine by view depth, 2 exponential by distance */
    float colour[3];       /* linear */
    float opacity;
    float near, far;
    float density;
    float zscale, zoffset; /* the frame's depth: a view depth z is stored as zscale / z + zoffset of 2^23 - 1 steps */
    bool clear;
    float floor_from, cut_to;
    float inv[16];         /* clip space to the world, column-major */
    float view[4];         /* the view in the target: x, y, width, height */
} NwGlFog;
typedef enum NwGlFogKind {
    NW_GL_FOG_NONE,
    NW_GL_FOG_OVER,  /* the colour lies over what is behind (opaque, or weighed against it): drawn towards the fog's */
    NW_GL_FOG_ADDED, /* the colour is added to or taken from what is behind: less of it */
    NW_GL_FOG_ALPHA, /* only its alpha weighs what is behind, kept by one less the alpha (the blend takes no colour
                        of it): its colour becomes the fog that weighing takes, and nw_gl_fog_draw has the blend
                        add it */
    NW_GL_FOG_OWN,   /* the program works the fog in itself (nw_fog_amount, nw_fog_colour) */
    NW_GL_FOG_WEIGHT, /* as NW_GL_FOG_ALPHA, what is behind kept by the alpha itself (a shadow's multiply) */
    NW_GL_FOG_FLOOR,  /* the fog alone: nw_gl_fog_floor's pass */
} NwGlFogKind;
void nw_gl_fog(const NwGlFog *fog);
bool nw_gl_fog_on(void);
void nw_gl_fog_kind(NwGlFogKind kind);
/* The same for a draw whose blend is set (glBlendEquationSeparate and glBlendFuncSeparate done; its colour's
   equation op and destination factor dst): a draw of NW_GL_FOG_ALPHA or NW_GL_FOG_WEIGHT has its colour added whole
   while the fog is on. */
void nw_gl_fog_draw(NwGlFogKind kind, GLenum op, GLenum dst);
/* A draw that takes its colour from what is behind (NW_GL_FOG_ADDED under GL_FUNC_REVERSE_SUBTRACT) takes the fog
   with it where it takes everything: nothing is left, where the fog over the darkened scene would still show. Such
   a draw wants each of its passes that writes colour drawn once more with the fog alone, the larger of the two
   kept: nw_gl_fog_floor(true) sets that after the pass, nw_gl_fog_floor(false) gives the draw its own blend back
   (as binding a program and nw_gl_fog_draw do). The caller masks the depth and the alpha off for it. A target of
   radiance is not clamped and wants none. */
bool nw_gl_fog_floor_wanted(void);
void nw_gl_fog_floor(bool on);

#ifndef GL_MAX
#define GL_MAX 0x8008
#endif
#ifndef GL_DEPTH_FUNC
#define GL_DEPTH_FUNC 0x0B74
#endif
#ifndef GL_SRC1_COLOR
#define GL_SRC1_COLOR 0x88F9
#endif

#endif
