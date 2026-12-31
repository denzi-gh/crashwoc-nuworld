#include "gfx/pcprog.h"

#include <SDL3/SDL.h>

#include "gfx/gl.h"
#include "platform/log.h"

static char *pc_source(const char *name)
{
    const char *base = SDL_GetBasePath();
    char *path = NULL, *text = NULL;
    if (base && SDL_asprintf(&path, "%sshaders/%s", base, name) >= 0) {
        text = SDL_LoadFile(path, NULL);
    }
    if (!text) {
        nw_log_warn(NW_LOG_GFX, "pc shader %s: %s", path ? path : name, SDL_GetError());
    }
    SDL_free(path);
    return text;
}

/* The includes, named in one string apart by spaces, one after the other in a single text. */
static char *pc_includes(const char *names)
{
    char *all = SDL_strdup(""), *copy = SDL_strdup(names), *state = NULL;
    for (char *name = copy ? SDL_strtok_r(copy, " ", &state) : NULL; all && name;
         name = SDL_strtok_r(NULL, " ", &state)) {
        char *text = pc_source(name), *joined = NULL;
        if (!text || SDL_asprintf(&joined, "%s%s\n", all, text) < 0) {
            SDL_free(all);
            all = NULL;
        }
        SDL_free(text);
        if (all) {
            SDL_free(all);
            all = joined;
        }
    }
    SDL_free(copy);
    return all;
}

static GLuint pc_shader(GLenum type, const char *name, const char *include, bool skinned, bool colour)
{
    char *text = pc_source(name);
    char *extra = include ? pc_includes(include) : NULL;
    if (!text || (include && !extra)) {
        SDL_free(text);
        SDL_free(extra);
        return 0;
    }
    char head[64];
    SDL_snprintf(head, sizeof(head), "#version 330 core\n#define SKINNED %d\n", skinned);
    const GLchar *parts[] = {head, extra ? extra : "", text};
    GLuint s = glCreateShader(type);
    if (colour)
        nw_gl_colour_source(s, type, 3, parts, NULL);
    else
        glShaderSource(s, 3, parts, NULL);
    glCompileShader(s);
    SDL_free(text);
    SDL_free(extra);
    return s;
}

/* A program's build: started, then finished by whoever wants it (asking how it went waits for it). */
typedef struct Build {
    const char *vs, *gs, *fs, *include;
    bool skinned, colour;
    GLuint v, g, f, prog; /* prog 0: a source is missing, in the log */
} Build;

static Build started[16];
static int nstarted;

static void build_free(Build *b)
{
    glDeleteShader(b->v);
    glDeleteShader(b->g);
    glDeleteShader(b->f);
    b->v = b->g = b->f = 0;
}

static void build_start(Build *b)
{
    b->v = pc_shader(GL_VERTEX_SHADER, b->vs, NULL, b->skinned, b->colour);
    b->g = b->v && b->gs ? pc_shader(GL_GEOMETRY_SHADER, b->gs, NULL, b->skinned, b->colour) : 0;
    b->f = b->v && (b->g || !b->gs) ? pc_shader(GL_FRAGMENT_SHADER, b->fs, b->include, b->skinned, b->colour) : 0;
    if (!b->f) {
        build_free(b);
        return;
    }
    b->prog = glCreateProgram();
    glAttachShader(b->prog, b->v);
    if (b->g) {
        glAttachShader(b->prog, b->g);
    }
    glAttachShader(b->prog, b->f);
    glLinkProgram(b->prog);
}

static bool shader_built(GLuint s, const char *name)
{
    GLint ok = 1;
    if (s) {
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    }
    if (!ok) {
        char log[1024] = "";
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        nw_log_warn(NW_LOG_GFX, "pc shader %s: %s", name, log);
    }
    return ok != 0;
}

static unsigned int build_finish(Build *b)
{
    GLint ok = 0;
    if (!b->prog) {
        return 0;
    }
    glGetProgramiv(b->prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        if (shader_built(b->v, b->vs) && shader_built(b->g, b->gs) && shader_built(b->f, b->fs)) {
            char log[1024] = "";
            glGetProgramInfoLog(b->prog, sizeof(log), NULL, log);
            nw_log_warn(NW_LOG_GFX, "pc program %s + %s: %s", b->vs, b->fs, log);
        }
        nw_gl_colour_delete(b->prog);
        b->prog = 0;
    }
    build_free(b);
    return b->prog;
}

static bool same(const char *a, const char *b)
{
    return a == b || (a && b && SDL_strcmp(a, b) == 0);
}

static int find(const Build *b)
{
    for (int i = 0; i < nstarted; i++) {
        const Build *s = &started[i];
        if (same(s->vs, b->vs) && same(s->gs, b->gs) && same(s->fs, b->fs) && same(s->include, b->include) &&
            s->skinned == b->skinned && s->colour == b->colour) {
            return i;
        }
    }
    return -1;
}

static void start(Build b)
{
    if (nstarted < (int)SDL_arraysize(started) && find(&b) < 0) {
        build_start(&b);
        started[nstarted++] = b;
    }
}

static unsigned int program(const char *vs, const char *gs, const char *fs, const char *include, bool skinned,
                            bool colour)
{
    Build b = { .vs = vs, .gs = gs, .fs = fs, .include = include, .skinned = skinned, .colour = colour };
    int i = find(&b);
    if (i >= 0) {
        b = started[i];
        started[i] = started[--nstarted];
    } else {
        build_start(&b);
    }
    return build_finish(&b);
}

void nw_pc_program_start(const char *vs, const char *fs, const char *include, bool skinned)
{
    start((Build){ .vs = vs, .fs = fs, .include = include, .skinned = skinned, .colour = true });
}

void nw_pc_program_raw_start(const char *vs, const char *fs)
{
    start((Build){ .vs = vs, .fs = fs });
}

void nw_pc_program_shutdown(void)
{
    while (nstarted > 0) {
        Build *b = &started[--nstarted];
        nw_gl_colour_delete(b->prog);
        build_free(b);
    }
}

unsigned int nw_pc_program(const char *vs, const char *fs, const char *include, bool skinned)
{
    return program(vs, NULL, fs, include, skinned, true);
}
unsigned int nw_pc_program_raw(const char *vs, const char *fs) { return program(vs, NULL, fs, NULL, false, false); }
unsigned int nw_pc_program_layers(const char *vs, const char *gs, const char *fs)
{
    return program(vs, gs, fs, NULL, false, false);
}
