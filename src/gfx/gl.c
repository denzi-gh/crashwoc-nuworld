#include "gfx/gl.h"

#include <SDL3/SDL.h>

#include "platform/log.h"

#define NW_GL_DEFINE(ret, name, params) PFN_nw_##name nw_##name;
NW_GL_FUNCTIONS(NW_GL_DEFINE)
#undef NW_GL_DEFINE

#define NW_GL_COMPLETION_STATUS 0x91B1
static bool build_threads; /* the driver answers NW_GL_COMPLETION_STATUS */

/* All the threads the driver wants for building programs. */
static void build_threads_load(void)
{
    typedef void(NW_GLAPI * MaxThreads)(GLuint count);
    bool khr = SDL_GL_ExtensionSupported("GL_KHR_parallel_shader_compile");
    build_threads = khr || SDL_GL_ExtensionSupported("GL_ARB_parallel_shader_compile");
    MaxThreads most = build_threads ? (MaxThreads)SDL_GL_GetProcAddress(khr ? "glMaxShaderCompilerThreadsKHR"
                                                                            : "glMaxShaderCompilerThreadsARB")
                                    : NULL;
    if (most) {
        most(0xFFFFFFFFu);
    }
}

bool nw_gl_built(GLuint program)
{
    GLint done = 1;
    if (build_threads && program) {
        glGetProgramiv(program, NW_GL_COMPLETION_STATUS, &done);
    }
    return done != 0;
}

bool nw_gl_load(void)
{
    nw_gl_colour_reset();
    bool ok = true;
#define NW_GL_LOAD(ret, name, params)                                                                        \
    nw_##name = (PFN_nw_##name)SDL_GL_GetProcAddress(#name);                                                 \
    if (!nw_##name) {                                                                                        \
        nw_log_error(NW_LOG_GL, "GL function %s is missing", #name);                                         \
        ok = false;                                                                                          \
    }
    NW_GL_FUNCTIONS(NW_GL_LOAD)
#undef NW_GL_LOAD
    build_threads_load();
    return ok;
}

/* Every colour program's fragment shader has colour.glsl after its #version line: read once, from shaders/ beside the
   executable, at the first of them. NULL: not read. */
static char *colour_head;
static bool colour_linear;
static struct {
    GLuint program;
    GLint linear, texture, bound_linear, bound_texture;
    GLint fog, fog_ramp, fog_how, fog_inv, fog_view, fog_kind;
    uint32_t bound_fog; /* the fog's state it holds: 0 none */
    int bound_kind;
} colour_programs[1024];
static NwGlFog colour_fog;
static uint32_t colour_fog_state, colour_fog_states; /* 0: no fog; else which nw_gl_fog set it */
static size_t colour_current;
/* A draw that takes colour from what is behind: its blend's equation, and what nw_gl_fog_floor changed. */
static struct {
    bool wanted, on, lequal;
    GLenum op;
} colour_floor;

void nw_gl_colour_reset(void)
{
    SDL_memset(colour_programs, 0, sizeof(colour_programs));
    colour_linear = false;
    colour_fog_state = 0;
    colour_current = 0;
    SDL_memset(&colour_floor, 0, sizeof(colour_floor));
    SDL_free(colour_head);
    colour_head = NULL;
}

static bool colour_load(void)
{
    const char *base = colour_head ? NULL : SDL_GetBasePath();
    char *path = NULL;
    if (base && SDL_asprintf(&path, "%sshaders/colour.glsl", base) >= 0) {
        colour_head = SDL_LoadFile(path, NULL);
    }
    if (!colour_head) {
        nw_log_error(NW_LOG_GL, "%s: %s", path ? path : "colour.glsl", SDL_GetError());
    }
    SDL_free(path);
    return colour_head != NULL;
}

bool nw_gl_colour_is_linear(void) { return colour_linear; }
void nw_gl_colour_linear(bool linear) { colour_linear = linear; }

void nw_gl_colour_use(GLuint program)
{
    nw_gl_fog_floor(false);
    colour_floor.wanted = false;
    glUseProgram(program);
    if (!program)
        return;
    /* GL names are reused only after deletion. Locate when first encountered; -1 is valid for depth programs.
     */
    size_t i = program % SDL_arraysize(colour_programs);
    if (colour_programs[i].program != program) {
        colour_programs[i].program = program;
        colour_programs[i].linear = glGetUniformLocation(program, "nw_hdr");
        colour_programs[i].texture = glGetUniformLocation(program, "nw_hdr_texture");
        colour_programs[i].bound_linear = colour_programs[i].bound_texture = -1;
        colour_programs[i].fog = glGetUniformLocation(program, "nw_fog");
        colour_programs[i].fog_ramp = glGetUniformLocation(program, "nw_fog_ramp");
        colour_programs[i].fog_how = glGetUniformLocation(program, "nw_fog_how");
        colour_programs[i].fog_inv = glGetUniformLocation(program, "nw_fog_inv");
        colour_programs[i].fog_view = glGetUniformLocation(program, "nw_fog_view");
        colour_programs[i].fog_kind = glGetUniformLocation(program, "nw_fog_kind");
        colour_programs[i].bound_fog = 0;
        colour_programs[i].bound_kind = 0;
    }
    if (colour_programs[i].bound_linear != (int)colour_linear) {
        glUniform1i(colour_programs[i].linear, colour_linear);
        colour_programs[i].bound_linear = colour_linear;
    }
    colour_current = i;
    /* A program takes the fog only where its draw says how it blends (nw_gl_fog_kind): bound, it has none. */
    if (colour_programs[i].bound_kind != 0) {
        glUniform1i(colour_programs[i].fog_kind, 0);
        colour_programs[i].bound_kind = 0;
    }
}

void nw_gl_fog(const NwGlFog *fog)
{
    if (!fog || !(fog->opacity > 0.0f)) {
        colour_fog_state = 0;
        return;
    }
    colour_fog = *fog;
    colour_fog_state = ++colour_fog_states ? colour_fog_states : ++colour_fog_states;
}

bool nw_gl_fog_on(void) { return colour_fog_state != 0; }

void nw_gl_fog_kind(NwGlFogKind kind)
{
    const size_t i = colour_current;
    if (colour_programs[i].fog_kind < 0) {
        return;
    }
    if (!colour_fog_state) {
        kind = NW_GL_FOG_NONE;
    }
    if (kind != NW_GL_FOG_NONE && colour_programs[i].bound_fog != colour_fog_state) {
        const NwGlFog *f = &colour_fog;
        glUniform4f(colour_programs[i].fog, f->colour[0], f->colour[1], f->colour[2], f->opacity);
        glUniform4f(colour_programs[i].fog_ramp, f->near, f->far, f->zscale, f->zoffset);
        glUniform4f(colour_programs[i].fog_how, (float)f->model, f->density, f->clear ? f->floor_from : 0.0f,
                    f->clear ? f->cut_to : 0.0f);
        glUniformMatrix4fv(colour_programs[i].fog_inv, 1, GL_FALSE, f->inv);
        glUniform4fv(colour_programs[i].fog_view, 1, f->view);
        colour_programs[i].bound_fog = colour_fog_state;
    }
    if (colour_programs[i].bound_kind != (int)kind) {
        glUniform1i(colour_programs[i].fog_kind, (int)kind);
        colour_programs[i].bound_kind = (int)kind;
    }
}

void nw_gl_colour_source(GLuint shader, GLenum type, GLsizei count, const GLchar *const *parts,
                         const GLint *lengths)
{
    if (type != GL_FRAGMENT_SHADER) {
        glShaderSource(shader, count, parts, lengths);
        return;
    }
    size_t size = 0;
    for (int i = 0; i < count; i++)
        size += lengths && lengths[i] >= 0 ? (size_t)lengths[i] : SDL_strlen(parts[i]);
    char *text = SDL_malloc(size + 1), *at = text;
    if (!text)
        return;
    for (int i = 0; i < count; i++) {
        size_t n = lengths && lengths[i] >= 0 ? (size_t)lengths[i] : SDL_strlen(parts[i]);
        SDL_memcpy(at, parts[i], n);
        at += n;
    }
    *at = 0;
    const char *output = SDL_strstr(text, "out vec4 o_col")    ? "o_col"
                         : SDL_strstr(text, "out vec4 colour") ? "colour"
                                                               : NULL;
    char *line = SDL_strchr(text, '\n');
    if (!output || !line) {
        glShaderSource(shader, 1, (const GLchar *const *)&text, NULL);
    } else if (!colour_load()) {
        static const GLchar *const missing = "#version 330 core\n#error shaders/colour.glsl is missing\n";
        glShaderSource(shader, 1, &missing, NULL); /* the caller finds why in the compiler's log */
    } else {
        char tail[256];
        SDL_snprintf(tail, sizeof(tail),
                     "\n#undef main\nvoid main() { nw_colour_material(); if(nw_hdr && !nw_hdr_written) "
                     "%s.rgb=nw_hdr_decode(%s.rgb); if(nw_fog_kind != 0) %s=nw_fog_over(%s); }\n",
                     output, output, output, output);
        const GLchar *all[] = {text, colour_head, line + 1, tail};
        GLint sizes[] = {(GLint)(line + 1 - text), -1, -1, -1};
        glShaderSource(shader, 4, all, sizes);
    }
    SDL_free(text);
}

void nw_gl_colour_delete(GLuint program)
{
    size_t i = program % SDL_arraysize(colour_programs);
    if (colour_programs[i].program == program)
        colour_programs[i].program = 0;
    glDeleteProgram(program);
}
void nw_gl_colour_texture(GLuint program, bool linear)
{
    size_t i = program % SDL_arraysize(colour_programs);
    if (colour_programs[i].bound_texture != (int)linear) {
        glUniform1i(colour_programs[i].texture, linear);
        colour_programs[i].bound_texture = linear;
    }
}

void nw_gl_fog_draw(NwGlFogKind kind, GLenum op, GLenum dst)
{
    nw_gl_fog_floor(false);
    nw_gl_fog_kind(kind);
    if ((kind == NW_GL_FOG_ALPHA || kind == NW_GL_FOG_WEIGHT) && colour_fog_state) {
        glBlendFuncSeparate(GL_ONE, dst, GL_ONE, GL_ZERO);
    }
    /* A target of radiance keeps what a subtraction takes past nothing, with the fog or without: no floor there. */
    colour_floor.wanted = kind == NW_GL_FOG_ADDED && op == GL_FUNC_REVERSE_SUBTRACT && colour_fog_state &&
                          !colour_linear && colour_programs[colour_current].fog_kind >= 0;
    colour_floor.op = op;
}

bool nw_gl_fog_floor_wanted(void) { return colour_floor.wanted; }

void nw_gl_fog_floor(bool on)
{
    if (on == colour_floor.on || (on && !colour_floor.wanted)) {
        return;
    }
    colour_floor.on = on;
    if (on) {
        /* The pass before wrote its depth: under a test that wants nearer, the same pixels now stand equal. */
        GLint func = 0, mask = 0;
        glGetIntegerv(GL_DEPTH_FUNC, &func);
        glGetIntegerv(GL_DEPTH_WRITEMASK, &mask);
        colour_floor.lequal = func == GL_LESS && mask;
        if (colour_floor.lequal) {
            glDepthFunc(GL_LEQUAL);
        }
        glBlendEquationSeparate(GL_MAX, GL_FUNC_ADD);
        nw_gl_fog_kind(NW_GL_FOG_FLOOR);
    } else {
        if (colour_floor.lequal) {
            glDepthFunc(GL_LESS);
        }
        glBlendEquationSeparate(colour_floor.op, GL_FUNC_ADD);
        nw_gl_fog_kind(NW_GL_FOG_ADDED);
    }
}
