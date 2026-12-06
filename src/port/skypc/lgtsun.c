/* NuSkyPC (nuskypc.h): the sun a profile names, as the level's NAME_PC.LGT text gives it (docs/formats/lgt.md).

   The game reads and checks that file whole (port/lightpc.c); a tool that bakes a sky has no game around it, and
   needs four of its words only. This reads those and no more: the first light of type directional and scope global
   (the level's sun), its dir, colour and intensity, and the level's sun_scale with the default the game gives it. It
   is not a second judge of the file: a file the game refuses is not made good by being read here. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "port/skypc/nuskypc.h"

enum { LINE = 512 };

/* The next word of a line, quotes taken off; NULL at its end or at a comment. */
static char *word(char **at)
{
    char *p = *at;
    while (*p == ' ' || *p == '\t') {
        p++;
    }
    if (!*p || *p == ';') {
        return NULL;
    }
    char *start = p;
    if (*p == '"') {
        start = ++p;
        while (*p && *p != '"') {
            p++;
        }
    } else {
        while (*p && *p != ' ' && *p != '\t' && *p != ';') {
            p++;
        }
    }
    if (*p == ';') {
        *p = '\0'; /* a comment right after the word: the line ends here */
        *at = p;
        return start;
    }
    if (*p) {
        *p++ = '\0';
    }
    *at = p;
    return start;
}

static bool floats(char **at, float *out, int count)
{
    for (int k = 0; k < count; k++) {
        char *w = word(at), *end;
        if (!w) {
            return false;
        }
        out[k] = strtof(w, &end);
        if (end == w || *end || !isfinite(out[k])) {
            return false;
        }
    }
    return true;
}

bool NuSkyPCLgtSun(const char *text, size_t size, const char *where, const char *name, NUSKYPCLGTSUN_s *out,
                   NUCOREPCERROR_s *error)
{
    enum { TOP, LIGHT, LEVEL } in = TOP;
    struct {
        char name[128];
        bool directional, point, global, has_dir;
        float dir[3], colour[3], intensity;
    } l = { 0 }, sun = { 0 };
    bool found = false, mode_pc = false, scaled = false;
    float scale = 1.0f;
    int local = 0, number = 0;
    for (size_t at = 0; at < size;) {
        char line[LINE];
        size_t n = 0;
        while (at < size && text[at] != '\n') {
            if (n + 1 < sizeof(line) && text[at] != '\r') {
                line[n++] = text[at];
            }
            at++;
        }
        at++;
        number++;
        line[n] = '\0';
        char *p = line, *w = word(&p);
        if (!w) {
            continue;
        }
        bool bad = false;
        if (!strcmp(w, "}")) {
            if (in == LIGHT) {
                local += !l.global && (l.directional || l.point);
                if (!found && l.global && l.directional) {
                    found = true; /* the first one is the level's sun, as the game takes it */
                    sun = l;
                }
            }
            in = TOP;
        } else if (in == TOP) {
            char *next = word(&p);
            if (!strcmp(w, "light") && next && !strcmp(next, "{")) {
                in = LIGHT;
                memset(&l, 0, sizeof(l));
                l.intensity = 1.0f;
                l.colour[0] = l.colour[1] = l.colour[2] = 1.0f;
            } else if (!strcmp(w, "level") && next && !strcmp(next, "{")) {
                in = LEVEL;
            } else if (!strcmp(w, "mode") && next) {
                mode_pc = !strcmp(next, "pc");
            }
        } else if (in == LEVEL) {
            if (!strcmp(w, "sun_scale")) {
                bad = !floats(&p, &scale, 1) || scale < 0.0f;
                scaled = true;
            }
        } else if (!strcmp(w, "name")) {
            char *v = word(&p);
            snprintf(l.name, sizeof(l.name), "%s", v ? v : "");
        } else if (!strcmp(w, "type")) {
            char *v = word(&p);
            l.directional = v && !strcmp(v, "directional");
            l.point = v && !strcmp(v, "point");
        } else if (!strcmp(w, "scope")) {
            char *v = word(&p);
            l.global = v && !strcmp(v, "global");
        } else if (!strcmp(w, "dir")) {
            bad = !floats(&p, l.dir, 3);
            l.has_dir = !bad;
        } else if (!strcmp(w, "colour")) {
            bad = !floats(&p, l.colour, 3);
        } else if (!strcmp(w, "intensity")) {
            bad = !floats(&p, &l.intensity, 1);
        }
        if (bad) {
            return NuCorePCFail(error, "%s:%d: %s: not the numbers it takes", where, number, w);
        }
    }
    if (!found) {
        return NuCorePCFail(error, "%s: no global directional light: the profile's sun \"%s\" has nothing to bind to",
                            where, name);
    }
    if (strcmp(sun.name, name)) {
        return NuCorePCFail(error, "%s: the level's global directional light is \"%s\", not the profile's sun \"%s\"",
                            where, sun.name, name);
    }
    float length = sqrtf(sun.dir[0] * sun.dir[0] + sun.dir[1] * sun.dir[1] + sun.dir[2] * sun.dir[2]);
    if (!sun.has_dir || !(fabsf(length - 1.0f) <= 1e-3f)) {
        return NuCorePCFail(error, "%s: light %s: dir must have length 1", where, sun.name);
    }
    if (!scaled) {
        /* As the game: 1 in a mode pc file; elsewhere retail's sum of the global light over its three slots. */
        int held = local < 3 ? local : 3;
        scale = mode_pc ? 1.0f : (float)held + 0.33f * (float)(3 - held);
    }
    for (int k = 0; k < 3; k++) {
        out->dir[k] = sun.dir[k];
        out->colour[k] = sun.colour[k] * sun.intensity * scale;
        /* Each word is finite; their product may not be, and a bake of it would be no light at all. */
        if (!isfinite(out->colour[k])) {
            return NuCorePCFail(error, "%s: light %s: colour x intensity x sun_scale is past what a number holds",
                                where, sun.name);
        }
    }
    return true;
}
