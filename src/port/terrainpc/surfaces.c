/* assets/terrain/surfaces.txt (docs/ter-pc-spec.md, paragraph 6): the names of the game's surface and layer numbers,
   one per line, in the NuCorePC text syntax:

       surface ice 10
       layer   water 1

   A name or a number given twice is an error with the file and line, as is a number outside the game's tables. */
#include "port/nucorepc/nucorepc_txt.h"
#include "port/terrainpc/nuterrpc.h"

typedef struct Lists {
    NUTERRPCSURFACES_s *table;
    uint32_t surface_capacity, layer_capacity;
} Lists;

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
    NUTERRPCSURFACES_s *table = target;
    return add_name(txt, &table->surfaces, &table->surface_count, NUTERRPC_SURFACE_MAX, "surface");
}

static bool word_layer(NUCOREPCTXT_s *txt, void *target)
{
    NUTERRPCSURFACES_s *table = target;
    return add_name(txt, &table->layers, &table->layer_count, NUTERRPC_LAYER_MAX, "layer");
}

static const NUCOREPCWORD_s words[] = {
    { "surface", word_surface, NULL, NULL, true },
    { "layer", word_layer, NULL, NULL, true },
};
static const NUCOREPCVOCABULARY_s vocabulary = { words, sizeof(words) / sizeof(*words) };

NUTERRPCSURFACES_s *NuTerrPCSurfacesLoad(const char *text, size_t size, const char *where, NUCOREPCERROR_s *error)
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
    NUCOREPCTXT_s txt = { .text = text, .size = size, .where = where, .arena = arena, .error = error };
    if (!NuCorePCTxtRead(&txt, &vocabulary, table)) {
        NuTerrPCSurfacesFree(table);
        return NULL;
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
    int32_t number = number_of(table->layers, table->layer_count, name);
    return number == 0 ? -1 : number;
}
