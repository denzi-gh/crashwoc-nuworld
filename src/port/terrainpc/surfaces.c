/* assets/terrain/surfaces.txt (docs/ter-pc-spec.md, paragraph 6): the names of the game's surface and layer numbers,
   one per line, in the NuCorePC text syntax:

       surface ice 10
       layer   water 1

   A name or a number given twice is an error with the file and line, as is a number outside the game's tables. */
#include "port/nucorepc/nucorepc_txt.h"
#include "port/terrainpc/nuterrpc.h"

#include <math.h>

typedef struct Parser {
    NUTERRPCSURFACES_s *table;
    const NUTERRPCSURFACES_s *defaults;
    uint32_t properties[2];
} Parser;

static bool add_name(NUCOREPCTXT_s *txt, NUTERRPCNAME_s **items, uint32_t *count, int32_t max, const char *kind)
{
    const char *name;
    int32_t number;
    if (!NuCorePCTxtString(txt, &name) || !NuCorePCTxtInt(txt, &number)) {
        return false;
    }
    if (number < 0 || number > max) {
        return NuCorePCTxtFail(txt, "%s %d outside 0..%d", kind, number, max);
    }
    for (uint32_t k = 0; k < *count; k++) {
        if (strcmp((*items)[k].name, name) == 0 || (*items)[k].number == number) {
            return NuCorePCTxtFail(txt, "%s '%s' or number %d given twice", kind, name, number);
        }
    }
    NUTERRPCNAME_s *item = NuCorePCTxtPush(txt, (void **)items, count, sizeof(**items));
    if (!item) {
        return false;
    }
    item->name = name;
    item->number = number;
    return true;
}

static bool word_surface(NUCOREPCTXT_s *txt, void *target)
{
    Parser *parser = target;
    if (parser->properties[0]) {
        return NuCorePCTxtFail(txt, "declare surface names before surface properties");
    }
    NUTERRPCSURFACES_s *table = parser->table;
    return add_name(txt, &table->surfaces, &table->surface_count, NUTERRPC_SURFACE_MAX, "surface");
}

static bool word_layer(NUCOREPCTXT_s *txt, void *target)
{
    Parser *parser = target;
    if (parser->properties[1] || parser->table->query_present) {
        return NuCorePCTxtFail(txt, "declare layer names before properties and queries");
    }
    for (int bit = 0; bit < NUTERRPC_LAYER_BITS; bit++) {
        if (parser->table->layer_bits[bit].name) {
            return NuCorePCTxtFail(txt, "declare legacy layer names before layer bits");
        }
    }
    NUTERRPCSURFACES_s *table = parser->table;
    return add_name(txt, &table->layers, &table->layer_count, NUTERRPC_LAYER_MAX, "layer");
}

static int32_t number_of(const NUTERRPCNAME_s *items, uint32_t count, const char *name);

static bool read_flags(NUCOREPCTXT_s *txt, uint16_t *out)
{
    static const char *const names[] = {
        "kill", "bounce", "reflect", "legacy_08", "hang", "slide", "ignore_layer",
        "conveyor", "ice", "boost", "special_death", "ripple",
    };
    const char *value;
    if (!NuCorePCTxtString(txt, &value)) {
        return false;
    }
    *out = 0;
    if (!strcmp(value, "-")) {
        return true;
    }
    for (;;) {
        size_t length = strcspn(value, "+");
        unsigned bit = 0;
        while (bit < sizeof(names) / sizeof(*names) &&
               (strlen(names[bit]) != length || strncmp(names[bit], value, length))) {
            bit++;
        }
        if (bit == sizeof(names) / sizeof(*names) || (*out & (1u << bit))) {
            return NuCorePCTxtFail(txt, "unknown or repeated material flag near '%s'", value);
        }
        *out |= (uint16_t)(1u << bit);
        if (!value[length]) {
            return true;
        }
        value += length + 1;
    }
}

static bool small_int(NUCOREPCTXT_s *txt, int16_t *out, int low, int high)
{
    int32_t value;
    if (!NuCorePCTxtInt(txt, &value)) {
        return false;
    }
    if (value < low || value > high) {
        return NuCorePCTxtFail(txt, "material value %d outside %d..%d", value, low, high);
    }
    *out = (int16_t)value;
    return true;
}

static bool properties(NUCOREPCTXT_s *txt, Parser *p, bool layer)
{
    const char *name;
    if (!NuCorePCTxtString(txt, &name)) {
        return false;
    }
    const NUTERRPCSURFACES_s *t = p->table;
    if (p->defaults && !(layer ? t->layer_count : t->surface_count)) {
        t = p->defaults;
    }
    int number = layer ? number_of(t->layers, t->layer_count, name) : NuTerrPCSurfaceNumber(t, name);
    if (number < 0 || (p->properties[layer] & (1u << number))) {
        return NuCorePCTxtFail(txt, "unknown or repeated material '%s'", name);
    }
    p->properties[layer] |= 1u << number;
    NUTERRPCMATERIAL_s *m = &p->table->material[layer][number];
    static const char *const fields[] = { "friction", "flags", "step", "transition", "bounce_sound", "dust" };
    unsigned seen = 0;
    while (NuCorePCTxtMore(txt)) {
        int32_t field;
        if (!NuCorePCTxtChoice(txt, fields, sizeof(fields) / sizeof(*fields), &field)) {
            return false;
        }
        if (seen & (1u << field)) {
            return NuCorePCTxtFail(txt, "repeated material property '%s'", fields[field]);
        }
        seen |= 1u << field;
        switch (field) {
        case 0:
            if (!NuCorePCTxtFloat(txt, &m->friction) || !isfinite(m->friction) || m->friction < 0) {
                return NuCorePCTxtFail(txt, "friction must be finite and nonnegative");
            }
            break;
        case 1:
            if (!read_flags(txt, &m->flags)) return false;
            break;
        case 2:
            if (!small_int(txt, &m->step[0], layer ? -2 : -1, 32767) ||
                !small_int(txt, &m->step[1], layer ? -2 : -1, 32767)) return false;
            break;
        case 3:
            if (!small_int(txt, &m->enter, -1, 32767) || !small_int(txt, &m->exit, -1, 32767)) return false;
            break;
        case 4:
            if (!small_int(txt, &m->bounce, -1, 32767)) return false;
            break;
        case 5:
            if (!small_int(txt, &m->dust, -1, 169) || !small_int(txt, &m->period, 1, 32767) ||
                !NuCorePCTxtFloat(txt, &m->dust_height) || !small_int(txt, &m->moving, 0, 1) ||
                !small_int(txt, &m->excluded_level, -1, 63)) return false;
            if (!isfinite(m->dust_height)) {
                return NuCorePCTxtFail(txt, "dust height must be finite");
            }
            break;
        }
    }
    return seen != 0 || NuCorePCTxtFail(txt, "material '%s' has no properties", name);
}

static bool word_surface_properties(NUCOREPCTXT_s *txt, void *target)
{
    return properties(txt, target, false);
}

static bool word_layer_properties(NUCOREPCTXT_s *txt, void *target)
{
    return properties(txt, target, true);
}

static const NUTERRPCSURFACES_s *legacy_layers(const Parser *p)
{
    return p->table->layer_count || !p->defaults ? p->table : p->defaults;
}

static bool word_layer_bit(NUCOREPCTXT_s *txt, void *target)
{
    Parser *p = target;
    const char *name;
    int32_t bit;
    if (!NuCorePCTxtString(txt, &name) || !NuCorePCTxtInt(txt, &bit)) {
        return false;
    }
    if (bit < 0 || bit >= NUTERRPC_LAYER_BITS) {
        return NuCorePCTxtFail(txt, "layer bit %d outside 0..31", bit);
    }
    const NUTERRPCSURFACES_s *legacy = legacy_layers(p);
    if (p->table->query_present || p->table->layer_bits[bit].name ||
        NuTerrPCLayerNumber(p->table, name) >= 0 ||
        number_of(legacy->layers, legacy->layer_count, name) >= 0 ||
        !strcmp(name, "all") || !strcmp(name, "none")) {
        return NuCorePCTxtFail(txt, "duplicate, reserved, or late named layer '%s' (bit %d)", name, bit);
    }
    int profile = -1;
    if (NuCorePCTxtMore(txt)) {
        const char *inherited;
        if (!NuCorePCTxtString(txt, &inherited)) {
            return false;
        }
        profile = number_of(legacy->layers, legacy->layer_count, inherited);
        if (profile <= 0) {
            return NuCorePCTxtFail(txt, "unknown legacy layer profile '%s'", inherited);
        }
    }
    p->table->layer_bits[bit] = (NUTERRPCLAYERBIT_s){ name, (int16_t)profile };
    return true;
}

static bool word_layer_query(NUCOREPCTXT_s *txt, void *target)
{
    static const char *const queries[] = { "movement", "ray", "handle", "shadow", "camera", "vehicle" };
    Parser *p = target;
    int32_t query;
    const char *name;
    if (!NuCorePCTxtChoice(txt, queries, NUTERRPC_QUERY_COUNT, &query) || !NuCorePCTxtString(txt, &name)) {
        return false;
    }
    uint64_t mask = 0;
    if (!strcmp(name, "all")) {
        mask = UINT64_MAX;
    } else if (strcmp(name, "none")) {
        for (;;) {
            uint64_t bit = NuTerrPCLayerMask(p->table, name);
            if (!bit) {
                bit = NuTerrPCLayerMask(legacy_layers(p), name);
            }
            if (!bit) {
                return NuCorePCTxtFail(txt, "unknown query layer '%s'", name);
            }
            mask |= bit;
            if (!NuCorePCTxtMore(txt)) {
                break;
            }
            if (!NuCorePCTxtString(txt, &name)) {
                return false;
            }
        }
    }
    p->table->queries[query] |= mask;
    p->table->query_present |= 1u << query;
    return true;
}

static const NUCOREPCWORD_s words[] = {
    { "surface", word_surface, NULL, NULL, true },
    { "layer", word_layer, NULL, NULL, true },
    { "surface_props", word_surface_properties, NULL, NULL, true },
    { "layer_props", word_layer_properties, NULL, NULL, true },
    { "layer_bit", word_layer_bit, NULL, NULL, true },
    { "layer_query", word_layer_query, NULL, NULL, true },
};
static const NUCOREPCVOCABULARY_s vocabulary = { words, sizeof(words) / sizeof(*words) };

NUTERRPCSURFACES_s *NuTerrPCSurfacesLoad(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    return NuTerrPCSurfacesOverlay(text, size, where, NULL, error);
}

NUTERRPCSURFACES_s *NuTerrPCSurfacesOverlay(const char *text, size_t size, const char *where,
                                          const NUTERRPCSURFACES_s *defaults, NUCOREPCERROR_s *error)
{
    error->text[0] = '\0';
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUTERRPCSURFACES_s *table = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*table)) : NULL;
    if (!table) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "%s: out of memory", where);
        return NULL;
    }
    table->arena = arena;
    if (defaults) {
        memcpy(table->material, defaults->material, sizeof(table->material));
    } else {
        for (int layer = 0; layer < 2; layer++) {
            for (int number = 0; number <= NUTERRPC_SURFACE_MAX; number++) {
                int step = layer ? -2 : -1;
                table->material[layer][number] = (NUTERRPCMATERIAL_s){
                    .friction = 1, .step = { step, step }, .enter = -1, .exit = -1,
                    .bounce = -1, .dust = -1, .period = 1, .excluded_level = -1,
                };
            }
        }
    }
    char *source = NuCorePCArenaAlloc(arena, size ? size : 1, 1);
    if (!source) {
        NuTerrPCSurfacesFree(table);
        NuCorePCFail(error, "%s: out of memory", where);
        return NULL;
    }
    memcpy(source, text, size);
    /* Existing editors treat ;@ directives as comments. Keep their line numbers for diagnostics. */
    for (size_t i = 0; i < size;) {
        while (i < size && (source[i] == ' ' || source[i] == '\t')) i++;
        if (size - i >= 2 && source[i] == ';' && source[i + 1] == '@') {
            source[i] = source[i + 1] = ' ';
        }
        while (i < size && source[i++] != '\n') {}
    }
    Parser parser = { .table = table, .defaults = defaults };
    NUCOREPCTXT_s txt = { .text = source, .size = size, .where = where, .arena = arena, .error = error };
    if (!NuCorePCTxtRead(&txt, &vocabulary, &parser)) {
        NuTerrPCSurfacesFree(table);
        return NULL;
    }
    if (defaults && !table->surface_count) {
        table->surfaces = defaults->surfaces;
        table->surface_count = defaults->surface_count;
    }
    if (defaults && !table->layer_count) {
        table->layers = defaults->layers;
        table->layer_count = defaults->layer_count;
    }
    return table;
}

void NuTerrPCSurfacesFree(NUTERRPCSURFACES_s *table)
{
    if (table) {
        NuCorePCArenaDestroy(table->arena);
    }
}

static int32_t number_of(const NUTERRPCNAME_s *items, uint32_t count, const char *name)
{
    for (uint32_t k = 0; k < count; k++) {
        if (strcmp(items[k].name, name) == 0) {
            return items[k].number;
        }
    }
    return -1;
}

int32_t NuTerrPCSurfaceNumber(const NUTERRPCSURFACES_s *table, const char *name)
{
    return number_of(table->surfaces, table->surface_count, name);
}

int32_t NuTerrPCLayerNumber(const NUTERRPCSURFACES_s *table, const char *name)
{
    for (int bit = 0; bit < NUTERRPC_LAYER_BITS; bit++) {
        if (table->layer_bits[bit].name && strcmp(table->layer_bits[bit].name, name) == 0) {
            return NUTERRPC_LAYER_BIT_BASE + bit;
        }
    }
    int32_t number = number_of(table->layers, table->layer_count, name);
    return number == 0 ? -1 : number;
}

uint64_t NuTerrPCLayerMask(const NUTERRPCSURFACES_s *table, const char *name)
{
    int number = NuTerrPCLayerNumber(table, name);
    if (number >= NUTERRPC_LAYER_BIT_BASE) {
        return UINT64_C(1) << (32 + number - NUTERRPC_LAYER_BIT_BASE);
    }
    return number > 0 ? UINT64_C(1) << (16 + number) : 0;
}
