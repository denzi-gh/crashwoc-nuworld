/* NOME.GSP read into a NUGSCNPC_s (docs/gsp-spec.md, sections 3 and 4), with every check the specification asks:
   the container, the tables, the references, the blobs and the names. */
#include <math.h>
#include <stdlib.h>

#include "port/gsp/nugscnpc.h"

#define HEADER_SIZE 64u
#define BLOCK_ROW 32u
#define TABLE_HEAD 8u
#define ALIGN 16u
#define BLOB_ALIGN 64u
#define PIECE_ALIGN 4u
#define HAS_CRC 0x1u
#define MUST_UNDERSTAND 0x1u

typedef enum BlockId {
    INFO, STRS, TEXR, MATL, VFMT, VELM, MESH, SPRT, SPRD, OBJS, NODE, SPEC, SPLN, SPLP, ANIC, ANCH, ANKY, ANPL,
    TXAN, TXAF, VISB, VISP, VISN, VISA, IRRV, IRRP, IRRM, IRRR, PBRM, WATR, ENVM,
    ROOM, RMND, PORT, PRTV, PVSR, PVSI, PROB, TEXD, VBUF, IBUF, BLOCK_IDS
} BlockId;

/* The blocks of version 1.0: row size (0: not a table), whether a file must have them, whether they are blobs. */
static const struct {
    char id[5];
    uint32_t row;
    bool must, blob;
} known[BLOCK_IDS] = {
    [INFO] = { "INFO", 48, true, false },  [STRS] = { "STRS", 0, true, false },
    [TEXR] = { "TEXR", 32, true, false },  [MATL] = { "MATL", 128, true, false },
    [VFMT] = { "VFMT", 16, true, false },  [VELM] = { "VELM", 8, true, false },
    [MESH] = { "MESH", 64, true, false },  [SPRT] = { "SPRT", 16, false, false },
    [SPRD] = { "SPRD", 28, false, false }, [OBJS] = { "OBJS", 56, true, false },
    [NODE] = { "NODE", 72, true, false },  [SPEC] = { "SPEC", 12, false, false },
    [SPLN] = { "SPLN", 12, false, false }, [SPLP] = { "SPLP", 12, false, false },
    [ANIC] = { "ANIC", 16, false, false }, [ANCH] = { "ANCH", 20, false, false },
    [ANKY] = { "ANKY", 12, false, false }, [ANPL] = { "ANPL", 24, false, false },
    [TXAN] = { "TXAN", 20, false, false }, [TXAF] = { "TXAF", 4, false, false },
    [VISB] = { "VISB", 8, false, false },  [VISP] = { "VISP", 12, false, false },
    [VISN] = { "VISN", 8, false, false },  [VISA] = { "VISA", 16, false, false },
    [IRRV] = { "IRRV", 32, false, false }, [IRRP] = { "IRRP", 64, false, false },
    [IRRM] = { "IRRM", 64, false, false }, [IRRR] = { "IRRR", 64, false, false },
    [PBRM] = { "PBRM", 16, false, false }, [WATR] = { "WATR", 32, false, false },
    [ENVM] = { "ENVM", 16, false, false },
    [PROB] = { "PROB", 64, false, false },
    [ROOM] = { "ROOM", 32, false, false }, [RMND] = { "RMND", 4, false, false },
    [PORT] = { "PORT", 32, false, false }, [PRTV] = { "PRTV", 12, false, false },
    [PVSR] = { "PVSR", 8, false, false },  [PVSI] = { "PVSI", 4, false, false },
    [TEXD] = { "TEXD", 0, true, true },    [VBUF] = { "VBUF", 0, true, true },
    [IBUF] = { "IBUF", 0, true, true },
};

/* VELM types: the bytes an element takes. */
static const uint8_t type_size[] = { 0, 8, 12, 16, 4, 8, 4, 8, 4, 4 };
#define TYPE_COUNT ((uint8_t)(sizeof(type_size) / sizeof(type_size[0])))

typedef struct Block {
    const uint8_t *data;
    uint64_t size;
    bool present;
} Block;

typedef struct Table {
    const uint8_t *rows;
    uint32_t count, row_size;
} Table;

typedef struct Reader {
    const uint8_t *bytes; /* the copy in the scene's arena */
    size_t size;
    const char *where;
    NUCOREPCERROR_s *error;
    Block blocks[BLOCK_IDS];
    NUGSCNPC_s *scene;
} Reader;

static bool fail(Reader *r, const char *what)
{
    return NuCorePCFail(r->error, "%s: %s", r->where, what);
}

bool NuGScnPCIsFile(const void *bytes, size_t size)
{
    return size >= 4 && memcmp(bytes, "GSP0", 4) == 0;
}

float NuGScnPCHalf(uint16_t bits)
{
    uint32_t sign = (uint32_t)(bits >> 15) << 31, exponent = (bits >> 10) & 0x1F, mantissa = bits & 0x3FF;
    uint32_t out;
    if (exponent == 0x1F) {
        out = sign | 0x7F800000u | mantissa << 13;
    } else if (exponent) {
        out = sign | (exponent + 112) << 23 | mantissa << 13;
    } else if (mantissa) {
        exponent = 113;
        while (!(mantissa & 0x400)) {
            mantissa <<= 1;
            exponent--;
        }
        out = sign | exponent << 23 | (mantissa & 0x3FF) << 13;
    } else {
        out = sign;
    }
    float value;
    memcpy(&value, &out, sizeof(value));
    return value;
}

uint32_t NuGScnPCTextureSize(const NUGSCNPCTEXTURE_s *t)
{
    uint64_t total = 0, w = t->width, h = t->height;
    uint64_t faces = t->flags & NUGSCNPC_TEX_CUBE ? 6 : 1;
    for (uint32_t level = 0; level < t->levels; level++) {
        uint64_t size;
        if (t->format == NUGSCNPC_FMT_RGBA8) {
            size = w * h * 4;
        } else if (t->format == NUGSCNPC_FMT_RGBA16F) {
            size = w * h * 8;
        } else {
            size = ((w + 3) / 4) * ((h + 3) / 4) * (t->format == NUGSCNPC_FMT_BC1 ? 8 : 16);
        }
        total += size * faces;
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
    }
    return total > UINT32_MAX ? UINT32_MAX : (uint32_t)total;
}

const NUGSCNPCELEMENT_s *NuGScnPCElement(const NUGSCNPCFORMAT_s *format, uint8_t use)
{
    for (uint32_t i = 0; i < format->element_count; i++) {
        if (format->elements[i].use == use) {
            return &format->elements[i];
        }
    }
    return NULL;
}

/* --- The container ------------------------------------------------------------------------------------------------ */

static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    uint32_t table[256];
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) {
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

static bool read_header(Reader *r, uint32_t *block_count)
{
    const uint8_t *p = r->bytes;
    if (r->size < HEADER_SIZE || !NuGScnPCIsFile(p, r->size)) {
        return fail(r, "not a GSP (no GSP0 signature)");
    }
    uint16_t major = NuCorePCRead16(p + 4), minor = NuCorePCRead16(p + 6);
    uint32_t flags = NuCorePCRead32(p + 12), crc = NuCorePCRead32(p + 24);
    uint64_t size = NuCorePCRead64(p + 16);
    if (major != NUGSCNPC_MAJOR || minor != NUGSCNPC_MINOR) {
        return NuCorePCFail(r->error, "%s: version %u.%u, this reader supports %u.%u", r->where, major, minor,
                            NUGSCNPC_MAJOR, NUGSCNPC_MINOR);
    }
    if (size != r->size) {
        return NuCorePCFail(r->error, "%s: the header says %llu bytes, the file has %zu", r->where,
                            (unsigned long long)size, r->size);
    }
    if (flags & ~HAS_CRC) {
        return NuCorePCFail(r->error, "%s: header flags 0x%x this reader does not know", r->where, flags);
    }
    if ((flags & HAS_CRC) && crc32_of(p + HEADER_SIZE, r->size - HEADER_SIZE) != crc) {
        return fail(r, "CRC32 does not match: the file is damaged");
    }
    if (!(flags & HAS_CRC) && crc) {
        return fail(r, "a CRC without the header flag that says there is one");
    }
    r->scene->minor = minor;
    *block_count = NuCorePCRead32(p + 8);
    return true;
}

static int block_index(const uint8_t *id)
{
    for (int i = 0; i < BLOCK_IDS; i++) {
        if (memcmp(id, known[i].id, 4) == 0) {
            return i;
        }
    }
    return -1;
}

typedef struct Span {
    uint64_t from, to;
} Span;

static bool read_blocks(Reader *r, uint32_t count)
{
    uint64_t end = HEADER_SIZE + (uint64_t)BLOCK_ROW * count;
    if (end > r->size) {
        return fail(r, "block directory outside the file");
    }
    Span *spans = malloc(((size_t)count + 1) * sizeof(*spans));
    if (!spans) {
        return fail(r, "out of memory");
    }
    spans[0] = (Span){ 0, end };
    bool ok = true;
    for (uint32_t k = 0; k < count && ok; k++) {
        const uint8_t *row = r->bytes + HEADER_SIZE + (size_t)BLOCK_ROW * k;
        uint16_t flags = NuCorePCRead16(row + 6);
        uint64_t off = NuCorePCRead64(row + 8), size = NuCorePCRead64(row + 16);
        int id = block_index(row);
        uint64_t align = id >= 0 && known[id].blob ? BLOB_ALIGN : ALIGN;
        if (off % align || off > r->size || size > r->size - off) {
            ok = NuCorePCFail(r->error, "%s: block %.4s at 0x%llx: outside the file or not aligned", r->where,
                              (const char *)row, (unsigned long long)off);
            break;
        }
        for (uint32_t s = 0; s <= k && size; s++) {
            if (off < spans[s].to && spans[s].from < off + size) {
                ok = NuCorePCFail(r->error, "%s: block %.4s at 0x%llx overlaps another", r->where,
                                  (const char *)row, (unsigned long long)off);
                break;
            }
        }
        spans[k + 1] = (Span){ off, off + size };
        if (!ok) {
            break;
        }
        if (id < 0) {
            if (flags & MUST_UNDERSTAND) {
                ok = NuCorePCFail(r->error, "%s: block %.4s must be understood and this reader does not know it",
                                  r->where, (const char *)row);
            }
            continue;
        }
        if (r->blocks[id].present) {
            ok = NuCorePCFail(r->error, "%s: block %s twice", r->where, known[id].id);
            break;
        }
        r->blocks[id] = (Block){ r->bytes + off, size, true };
    }
    free(spans);
    for (int i = 0; i < BLOCK_IDS && ok; i++) {
        if (known[i].must && !r->blocks[i].present) {
            ok = NuCorePCFail(r->error, "%s: block %s is missing", r->where, known[i].id);
        }
    }
    if (ok && (r->blocks[STRS].size == 0 || r->blocks[STRS].data[0] != 0)) {
        ok = fail(r, "STRS: must start with the empty string");
    }
    return ok;
}

static bool table(Reader *r, BlockId id, Table *out)
{
    *out = (Table){ NULL, 0, known[id].row };
    if (!r->blocks[id].present) {
        return true;
    }
    const Block *b = &r->blocks[id];
    if (b->size < TABLE_HEAD) {
        return NuCorePCFail(r->error, "%s: %s: no table head", r->where, known[id].id);
    }
    uint32_t count = NuCorePCRead32(b->data), row_size = NuCorePCRead32(b->data + 4);
    if (row_size < known[id].row) {
        return NuCorePCFail(r->error, "%s: %s: rows of %u bytes, at least %u expected", r->where, known[id].id,
                            row_size, known[id].row);
    }
    if ((uint64_t)count * row_size > b->size - TABLE_HEAD) {
        return NuCorePCFail(r->error, "%s: %s: %u rows do not fit", r->where, known[id].id, count);
    }
    *out = (Table){ b->data + TABLE_HEAD, count, row_size };
    return true;
}

static const uint8_t *row_at(const Table *t, uint32_t k)
{
    return t->rows + (size_t)k * t->row_size;
}

static bool text(Reader *r, uint32_t ref, const char *what, uint32_t k, const char **out)
{
    *out = NULL;
    if (ref == NUGSCNPC_NONE) {
        return true;
    }
    const Block *s = &r->blocks[STRS];
    if (ref >= s->size || !memchr(s->data + ref, 0, (size_t)(s->size - ref))) {
        return NuCorePCFail(r->error, "%s: %s %u: string 0x%x outside STRS", r->where, what, k, ref);
    }
    *out = (const char *)s->data + ref;
    return true;
}

/* A piece of a blob: in it, aligned to 4. */
static bool piece(Reader *r, BlockId blob, uint32_t at, uint64_t size, const char *what, uint32_t k,
                  const uint8_t **out)
{
    const Block *b = &r->blocks[blob];
    if (at % PIECE_ALIGN || at > b->size || size > b->size - at) {
        return NuCorePCFail(r->error, "%s: %s %u: %llu bytes at %u outside %s or not aligned to 4", r->where, what,
                            k, (unsigned long long)size, at, known[blob].id);
    }
    *out = b->data + at;
    return true;
}

static bool ref(Reader *r, uint32_t value, uint32_t size, bool optional, const char *what, uint32_t k)
{
    if (value == NUGSCNPC_NONE && optional) {
        return true;
    }
    if (value >= size) {
        return NuCorePCFail(r->error, "%s: %s %u: reference %u outside its table (%u rows)", r->where, what, k,
                            value, size);
    }
    return true;
}

static bool run(Reader *r, uint32_t first, uint32_t count, uint32_t size, const char *what, uint32_t k)
{
    if (first > size || count > size - first) {
        return NuCorePCFail(r->error, "%s: %s %u: rows %u..%u outside their table", r->where, what, k, first,
                            first + count - 1);
    }
    return true;
}

static void *alloc(Reader *r, size_t count, size_t size)
{
    return count ? NuCorePCArenaAlloc(r->scene->arena, count, size) : NULL;
}

static bool out_of_memory(Reader *r, const void *p, size_t count)
{
    return count && !p ? fail(r, "out of memory") : true;
}

/* --- The tables --------------------------------------------------------------------------------------------------- */

static bool read_info(Reader *r)
{
    Table t;
    if (!table(r, INFO, &t)) {
        return false;
    }
    if (t.count != 1) {
        return fail(r, "INFO: one row expected");
    }
    const uint8_t *p = t.rows;
    NUGSCNPC_s *s = r->scene;
    memcpy(s->sha256, p + 8, 32);
    s->origin = p[40];
    s->colour = p[41];
    return text(r, NuCorePCRead32(p), "INFO", 0, &s->converter) &&
           text(r, NuCorePCRead32(p + 4), "INFO", 0, &s->source);
}

static bool read_textures(Reader *r)
{
    Table t;
    if (!table(r, TEXR, &t)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->texture_count = t.count;
    s->textures = alloc(r, t.count, sizeof(*s->textures));
    if (!out_of_memory(r, s->textures, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCTEXTURE_s *x = &s->textures[k];
        x->width = NuCorePCRead32(p + 4);
        x->height = NuCorePCRead32(p + 8);
        x->format = p[12];
        x->levels = p[13];
        x->flags = p[14];
        x->alpha_scale = NuCorePCReadF32(p + 16);
        x->size = NuCorePCRead32(p + 24);
        bool format_ok = x->format == NUGSCNPC_FMT_RGBA8 || x->format == NUGSCNPC_FMT_RGBA16F ||
                         x->format == NUGSCNPC_FMT_BC1 || x->format == NUGSCNPC_FMT_BC3 ||
                         x->format == NUGSCNPC_FMT_BC7;
        if (!text(r, NuCorePCRead32(p), "texture", k, &x->name) ||
            !piece(r, TEXD, NuCorePCRead32(p + 20), x->size, "texture", k, &x->data)) {
            return false;
        }
        if (!format_ok || !x->levels || !x->width || !x->height || (x->flags & ~(NUGSCNPC_TEX_CUBE | NUGSCNPC_TEX_DATA))) {
            return NuCorePCFail(r->error, "%s: texture %u: format, levels, size or flags not known", r->where, k);
        }
        if (x->size != NuGScnPCTextureSize(x)) {
            return NuCorePCFail(r->error, "%s: texture %u: %u bytes, %u expected", r->where, k, x->size,
                                NuGScnPCTextureSize(x));
        }
    }
    return true;
}

static void floats(const uint8_t *p, float *out, int n)
{
    for (int i = 0; i < n; i++) {
        out[i] = NuCorePCReadF32(p + 4 * i);
    }
}

static bool read_materials(Reader *r)
{
    Table t;
    if (!table(r, MATL, &t)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->material_count = t.count;
    s->materials = alloc(r, t.count, sizeof(*s->materials));
    if (!out_of_memory(r, s->materials, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCMATERIAL_s *m = &s->materials[k];
        if (!text(r, NuCorePCRead32(p), "material", k, &m->name)) {
            return false;
        }
        for (int slot = 0; slot < NUGSCNPC_TEX_SLOTS; slot++) {
            m->tex[slot] = NuCorePCRead32(p + 4 + 4 * slot);
            if (!ref(r, m->tex[slot], s->texture_count, true, "material", k)) {
                return false;
            }
            /* a map is a flat texture: the normal and ORM maps data, the emissive a colour */
            const NUGSCNPCTEXTURE_s *x = m->tex[slot] != NUGSCNPC_NONE ? &s->textures[m->tex[slot]] : NULL;
            bool data = slot == NUGSCNPC_TEX_NORMAL || slot == NUGSCNPC_TEX_ORM;
            if (x && slot != NUGSCNPC_TEX_BASE &&
                ((x->flags & NUGSCNPC_TEX_CUBE) || !(x->flags & NUGSCNPC_TEX_DATA) != !data)) {
                static const char *const slots[] = { "base", "normal", "emissive", "ORM" };
                return NuCorePCFail(r->error, "%s: material %u: its %s texture must be a flat %s texture", r->where,
                                    k, slots[slot], data ? "data" : "colour");
            }
        }
        floats(p + 0x14, m->diffuse, 4);
        floats(p + 0x24, m->ambient, 3);
        floats(p + 0x30, m->emissive, 3);
        m->physical = m->tex[NUGSCNPC_TEX_ORM] != NUGSCNPC_NONE;
        m->roughness = 1.0f;
        m->metallic = m->physical ? 1.0f : 0.0f;
        m->flow_map = m->reflection_map = NUGSCNPC_NONE;
        m->water[0] = m->water[1] = 1.0f;
        m->water[2] = 0.65f;
        m->water[3] = 0.08f;
        m->shading = p[0x3C];
        m->alpha = p[0x3D];
        m->test = p[0x3E];
        m->filter = p[0x3F];
        m->mip = p[0x40];
        m->lod = p[0x41];
        m->wrap[0] = p[0x42];
        m->wrap[1] = p[0x43];
        m->cutoff = NuCorePCReadF32(p + 0x44);
        m->lod_scale = NuCorePCReadF32(p + 0x48);
        m->lod_base = NuCorePCReadF32(p + 0x4C);
        m->order = (int32_t)NuCorePCRead32(p + 0x50);
        m->uv_mode[0] = p[0x54];
        m->uv_mode[1] = p[0x55];
        m->game_fx = p[0x56];
        m->game_id = p[0x57];
        floats(p + 0x58, m->uv_d, 2);
        floats(p + 0x60, m->uv_s, 2);
        floats(p + 0x68, m->fx_params, 4);
        if (m->shading >= NUGSCNPC_SHADINGS || m->alpha >= NUGSCNPC_ALPHAS || m->test > NUGSCNPC_TEST_NEVER ||
            m->filter > 1 || m->mip > 1 || m->lod > 1 || m->wrap[0] > NUGSCNPC_WRAP_MIRROR ||
            m->wrap[1] > NUGSCNPC_WRAP_MIRROR || m->uv_mode[0] >= NUGSCNPC_UV_MODES ||
            m->uv_mode[1] >= NUGSCNPC_UV_MODES) {
            return NuCorePCFail(r->error, "%s: material %u: a value outside its list", r->where, k);
        }
    }
    return true;
}

static bool read_material_options(Reader *r)
{
    NUGSCNPC_s *s = r->scene;
    for (int kind = 0; kind < 2; kind++) {
        Table t;
        if (!table(r, kind ? WATR : PBRM, &t)) return false;
        bool *seen = alloc(r, s->material_count, sizeof(*seen));
        if (!out_of_memory(r, seen, s->material_count)) return false;
        for (uint32_t k = 0; k < t.count; k++) {
            const uint8_t *p = row_at(&t, k);
            uint32_t id = NuCorePCRead32(p);
            if (!ref(r, id, s->material_count, false, "material options", k)) return false;
            if (seen[id]) return fail(r, "material options: duplicate material");
            seen[id] = true;
            NUGSCNPCMATERIAL_s *m = &s->materials[id];
            if (!kind) {
                m->roughness = NuCorePCReadF32(p + 4);
                m->metallic = NuCorePCReadF32(p + 8);
                uint32_t flags = NuCorePCRead32(p + 12);
                if (flags != 1 || !isfinite(m->roughness) || m->roughness < 0 || m->roughness > 1 ||
                    !isfinite(m->metallic) || m->metallic < 0 || m->metallic > 1)
                    return fail(r, "PBRM: factors must be finite in 0..1, flags must be 1");
                m->physical = true;
            } else {
                m->flow_map = NuCorePCRead32(p + 4);
                m->reflection_map = NuCorePCRead32(p + 8);
                if (NuCorePCRead32(p + 12)) return fail(r, "WATR: unknown flags");
                floats(p + 16, m->water, 4);
                if (!ref(r, m->flow_map, s->texture_count, true, "WATR flow", k) ||
                    !ref(r, m->reflection_map, s->texture_count, true, "WATR cube", k)) return false;
                if (m->flow_map != NUGSCNPC_NONE &&
                    s->textures[m->flow_map].flags != NUGSCNPC_TEX_DATA)
                    return fail(r, "WATR: flow must be a flat data texture");
                if (m->reflection_map != NUGSCNPC_NONE) {
                    const NUGSCNPCTEXTURE_s *x = &s->textures[m->reflection_map];
                    if (x->flags != NUGSCNPC_TEX_CUBE || x->width != x->height)
                        return fail(r, "WATR: reflection must be a square colour cubemap");
                }
                for (int i = 0; i < 4; i++) if (!isfinite(m->water[i]) || m->water[i] < 0)
                    return fail(r, "WATR: parameters must be finite and non-negative");
                if (m->water[1] <= 0 || m->water[2] > 1 || m->water[3] > 1)
                    return fail(r, "WATR: tiling must be positive, reflection/roughness in 0..1");
            }
        }
    }
    return true;
}

static bool check_format(Reader *r, uint32_t k, const NUGSCNPCFORMAT_s *f)
{
    bool position = false;
    for (uint32_t i = 0; i < f->element_count; i++) {
        const NUGSCNPCELEMENT_s *e = &f->elements[i];
        for (uint32_t j = 0; j < i; j++) {
            if (f->elements[j].use == e->use) {
                return NuCorePCFail(r->error, "%s: format %u: a use twice", r->where, k);
            }
        }
        if (e->type == 0 || e->type >= TYPE_COUNT || e->stream > 1 || e->offset % 4 || e->use >= NUGSCNPC_USES) {
            return NuCorePCFail(r->error, "%s: format %u: element %u unknown or not aligned", r->where, k, i);
        }
        if (e->stream == 0 && e->use != NUGSCNPC_USE_POSITION) {
            return NuCorePCFail(r->error, "%s: format %u: stream 0 holds the position alone", r->where, k);
        }
        if ((uint64_t)e->offset + type_size[e->type] > f->stride[e->stream]) {
            return NuCorePCFail(r->error, "%s: format %u: element %u past the vertex", r->where, k, i);
        }
        position |= e->use == NUGSCNPC_USE_POSITION && e->type == NUGSCNPC_F32X3 && e->stream == 0;
    }
    return position ? true : NuCorePCFail(r->error, "%s: format %u: the position is f32x3 in stream 0", r->where, k);
}

static bool read_formats(Reader *r)
{
    Table tf, te;
    if (!table(r, VFMT, &tf) || !table(r, VELM, &te)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    NUGSCNPCELEMENT_s *elements = alloc(r, te.count, sizeof(*elements));
    s->format_count = tf.count;
    s->formats = alloc(r, tf.count, sizeof(*s->formats));
    if (!out_of_memory(r, elements, te.count) || !out_of_memory(r, s->formats, tf.count)) {
        return false;
    }
    for (uint32_t k = 0; k < te.count; k++) {
        const uint8_t *p = row_at(&te, k);
        elements[k] = (NUGSCNPCELEMENT_s){ p[0], p[1], p[2], NuCorePCRead32(p + 4) };
    }
    for (uint32_t k = 0; k < tf.count; k++) {
        const uint8_t *p = row_at(&tf, k);
        uint32_t first = NuCorePCRead32(p), count = NuCorePCRead32(p + 4);
        if (!run(r, first, count, te.count, "format", k)) {
            return false;
        }
        s->formats[k] = (NUGSCNPCFORMAT_s){ elements + first, count, { NuCorePCRead32(p + 8), NuCorePCRead32(p + 12) } };
        if (!check_format(r, k, &s->formats[k])) {
            return false;
        }
    }
    return true;
}

static uint32_t max_index(const NUGSCNPCMESH_s *m)
{
    uint32_t top = 0;
    const uint8_t *p = m->index_data;
    for (uint32_t i = 0; i < m->indices; i++) {
        uint32_t v = m->index_size == 2 ? NuCorePCRead16(p + 2 * i) : NuCorePCRead32(p + 4 * i);
        top = v > top ? v : top;
    }
    return top;
}

static bool read_meshes(Reader *r)
{
    Table t;
    if (!table(r, MESH, &t)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->mesh_count = t.count;
    s->meshes = alloc(r, t.count, sizeof(*s->meshes));
    if (!out_of_memory(r, s->meshes, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCMESH_s *m = &s->meshes[k];
        m->material = NuCorePCRead32(p);
        m->format = NuCorePCRead32(p + 4);
        m->vertices = NuCorePCRead32(p + 8);
        m->indices = NuCorePCRead32(p + 12);
        m->index_size = p[28];
        m->flags = p[29];
        floats(p + 32, m->box, 6);
        if (!ref(r, m->material, s->material_count, false, "mesh", k) ||
            !ref(r, m->format, s->format_count, false, "mesh", k)) {
            return false;
        }
        if ((m->index_size != 2 && m->index_size != 4) || m->indices % 3 ||
            (m->flags & ~(NUGSCNPC_MESH_SORTED | NUGSCNPC_MESH_COMPUTED_NORMALS | NUGSCNPC_MESH_NO_SHADOW |
                          NUGSCNPC_MESH_UV_ANIM))) {
            return NuCorePCFail(r->error, "%s: mesh %u: index size, whole triangles or flags", r->where, k);
        }
        const NUGSCNPCFORMAT_s *f = &s->formats[m->format];
        uint32_t at1 = NuCorePCRead32(p + 20);
        if ((at1 == NUGSCNPC_NONE) != (f->stride[1] == 0)) {
            return NuCorePCFail(r->error, "%s: mesh %u: stream 1 and its format disagree", r->where, k);
        }
        const uint8_t *idx;
        if (!piece(r, VBUF, NuCorePCRead32(p + 16), (uint64_t)m->vertices * f->stride[0], "mesh", k, &m->stream[0]) ||
            (at1 != NUGSCNPC_NONE &&
             !piece(r, VBUF, at1, (uint64_t)m->vertices * f->stride[1], "mesh", k, &m->stream[1])) ||
            !piece(r, IBUF, NuCorePCRead32(p + 24), (uint64_t)m->indices * m->index_size, "mesh", k, &idx)) {
            return false;
        }
        m->index_data = idx;
        if (m->indices && max_index(m) >= m->vertices) {
            return NuCorePCFail(r->error, "%s: mesh %u: an index past its vertices", r->where, k);
        }
    }
    return true;
}

static bool read_sprites(Reader *r)
{
    Table ts, td;
    if (!table(r, SPRT, &ts) || !table(r, SPRD, &td)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->sprite_set_count = ts.count;
    s->sprite_sets = alloc(r, ts.count, sizeof(*s->sprite_sets));
    s->sprite_count = td.count;
    s->sprites = alloc(r, td.count, sizeof(*s->sprites));
    if (!out_of_memory(r, s->sprite_sets, ts.count) || !out_of_memory(r, s->sprites, td.count)) {
        return false;
    }
    for (uint32_t k = 0; k < td.count; k++) {
        const uint8_t *p = row_at(&td, k);
        NUGSCNPCSPRITE_s *x = &s->sprites[k];
        floats(p, x->pos, 3);
        floats(p + 12, x->size, 2);
        for (int c = 0; c < 4; c++) {
            x->colour[c] = NuGScnPCHalf(NuCorePCRead16(p + 20 + 2 * c));
        }
    }
    for (uint32_t k = 0; k < ts.count; k++) {
        const uint8_t *p = row_at(&ts, k);
        NUGSCNPCSPRITESET_s *x = &s->sprite_sets[k];
        *x = (NUGSCNPCSPRITESET_s){ NuCorePCRead32(p), p[4], NuCorePCRead32(p + 8), NuCorePCRead32(p + 12) };
        if (!ref(r, x->material, s->material_count, false, "sprite set", k) ||
            !run(r, x->first, x->count, td.count, "sprite set", k)) {
            return false;
        }
        if (x->mode > NUGSCNPC_SPRITE_FACE_Y) {
            return NuCorePCFail(r->error, "%s: sprite set %u: mode %u", r->where, k, x->mode);
        }
    }
    return true;
}

static bool read_objects(Reader *r)
{
    Table t;
    if (!table(r, OBJS, &t)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->object_count = t.count;
    s->objects = alloc(r, t.count, sizeof(*s->objects));
    if (!out_of_memory(r, s->objects, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCOBJECT_s *o = &s->objects[k];
        o->first_mesh = NuCorePCRead32(p + 4);
        o->meshes = NuCorePCRead32(p + 8);
        o->first_set = NuCorePCRead32(p + 12);
        o->sets = NuCorePCRead32(p + 16);
        floats(p + 20, o->box, 6);
        floats(p + 44, o->centre, 3);
        if (!text(r, NuCorePCRead32(p), "object", k, &o->name) ||
            !run(r, o->first_mesh, o->meshes, s->mesh_count, "object", k) ||
            !run(r, o->first_set, o->sets, s->sprite_set_count, "object", k)) {
            return false;
        }
    }
    return true;
}

static bool read_nodes(Reader *r)
{
    Table t;
    if (!table(r, NODE, &t)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->node_count = t.count;
    s->nodes = alloc(r, t.count, sizeof(*s->nodes));
    if (!out_of_memory(r, s->nodes, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCNODE_s *n = &s->nodes[k];
        n->object = NuCorePCRead32(p + 4);
        n->parent = NuCorePCRead32(p + 8);
        floats(p + 12, n->matrix, 12);
        n->flags = NuCorePCRead32(p + 60);
        n->anim = NuCorePCRead32(p + 64);
        if (!text(r, NuCorePCRead32(p), "node", k, &n->name) ||
            !ref(r, n->object, s->object_count, true, "node", k) ||
            !ref(r, n->parent, t.count, true, "node", k)) {
            return false;
        }
        if (n->flags & ~(uint32_t)(NUGSCNPC_NODE_VISIBLE | NUGSCNPC_NODE_SKY | NUGSCNPC_NODE_NO_SHADOW)) {
            return NuCorePCFail(r->error, "%s: node %u: flags 0x%x", r->where, k, n->flags);
        }
    }
    return true;
}

static bool read_specials(Reader *r)
{
    Table t;
    if (!table(r, SPEC, &t)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->special_count = t.count;
    s->specials = alloc(r, t.count, sizeof(*s->specials));
    if (!out_of_memory(r, s->specials, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCSPECIAL_s *x = &s->specials[k];
        x->node = NuCorePCRead32(p + 4);
        x->flags = (int32_t)NuCorePCRead32(p + 8);
        if (!text(r, NuCorePCRead32(p), "special", k, &x->name) ||
            !ref(r, x->node, s->node_count, false, "special", k)) {
            return false;
        }
    }
    return true;
}

static bool read_splines(Reader *r)
{
    Table ts, tp;
    if (!table(r, SPLN, &ts) || !table(r, SPLP, &tp)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->spline_count = ts.count;
    s->splines = alloc(r, ts.count, sizeof(*s->splines));
    s->point_count = tp.count;
    s->points = alloc(r, tp.count, sizeof(*s->points));
    if (!out_of_memory(r, s->splines, ts.count) || !out_of_memory(r, s->points, tp.count)) {
        return false;
    }
    for (uint32_t k = 0; k < tp.count; k++) {
        floats(row_at(&tp, k), s->points[k], 3);
    }
    for (uint32_t k = 0; k < ts.count; k++) {
        const uint8_t *p = row_at(&ts, k);
        NUGSCNPCSPLINE_s *x = &s->splines[k];
        x->first = NuCorePCRead32(p + 4);
        x->count = NuCorePCRead32(p + 8);
        if (!text(r, NuCorePCRead32(p), "spline", k, &x->name) ||
            !run(r, x->first, x->count, tp.count, "spline", k)) {
            return false;
        }
    }
    return true;
}

/* A clip as a rigid NuAnimPC transform: nine curves, those the file leaves out 0 (1 for a scale). */
static bool read_clips(Reader *r)
{
    Table tc, th, tk;
    if (!table(r, ANIC, &tc) || !table(r, ANCH, &th) || !table(r, ANKY, &tk)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    NUANIMPCKEY_s *keys = alloc(r, tk.count, sizeof(*keys));
    s->clip_count = tc.count;
    s->clips = alloc(r, tc.count, sizeof(*s->clips));
    NUANIMPCCURVE_s *curves = alloc(r, (size_t)tc.count * 9, sizeof(*curves));
    const NUANIMPCCURVE_s **slots = alloc(r, (size_t)tc.count * 9, sizeof(*slots));
    if (!out_of_memory(r, keys, tk.count) || !out_of_memory(r, s->clips, tc.count) ||
        !out_of_memory(r, curves, (size_t)tc.count * 9) || !out_of_memory(r, slots, (size_t)tc.count * 9)) {
        return false;
    }
    for (uint32_t k = 0; k < tk.count; k++) {
        const uint8_t *p = row_at(&tk, k);
        keys[k] = (NUANIMPCKEY_s){ .t = NuCorePCReadF32(p), .v = NuCorePCReadF32(p + 4), .slope = NuCorePCReadF32(p + 8) };
    }
    for (uint32_t k = 0; k < tc.count; k++) {
        const uint8_t *p = row_at(&tc, k);
        NUGSCNPCCLIP_s *c = &s->clips[k];
        uint32_t first = NuCorePCRead32(p + 8), count = NuCorePCRead32(p + 12);
        c->length = NuCorePCReadF32(p + 4);
        if (!text(r, NuCorePCRead32(p), "clip", k, &c->name) || !run(r, first, count, th.count, "clip", k)) {
            return false;
        }
        NUANIMPCCURVE_s *mine = curves + (size_t)k * 9;
        for (int ch = 0; ch < 9; ch++) {
            mine[ch] = (NUANIMPCCURVE_s){ NUANIMPC_CONSTANT, ch >= NUANIMPC_SX ? 1.0f : 0.0f, NULL, 0 };
            slots[(size_t)k * 9 + ch] = &mine[ch];
        }
        bool seen[9] = { false };
        for (uint32_t i = 0; i < count; i++) {
            const uint8_t *h = row_at(&th, first + i);
            uint8_t target = h[0], kind = h[1];
            uint32_t kfirst = NuCorePCRead32(h + 8), kcount = NuCorePCRead32(h + 12);
            if (target >= 9 || seen[target] || kind > NUANIMPC_HERMITE ||
                (kind == NUANIMPC_CONSTANT) != (kcount == 0)) {
                return NuCorePCFail(r->error, "%s: clip %u: channel %u: target, kind or keys", r->where, k, i);
            }
            if (!run(r, kfirst, kcount, tk.count, "clip", k)) {
                return false;
            }
            for (uint32_t j = 1; j < kcount; j++) {
                if (keys[kfirst + j].t < keys[kfirst + j - 1].t) {
                    return NuCorePCFail(r->error, "%s: clip %u: keys out of order", r->where, k);
                }
            }
            seen[target] = true;
            mine[target] = (NUANIMPCCURVE_s){ (NuAnimPCCurveKind)kind, NuCorePCReadF32(h + 4),
                                              kcount ? keys + kfirst : NULL, kcount };
        }
        c->transform = (NUANIMPCTRANSFORM_s){ NUANIMPC_RIGID, NUANIMPC_ROTATES | NUANIMPC_SCALES, c->length,
                                              slots + (size_t)k * 9, 9, NULL, NULL, NULL };
    }
    return true;
}

static bool read_players(Reader *r)
{
    Table t;
    if (!table(r, ANPL, &t)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->player_count = t.count;
    s->players = alloc(r, t.count, sizeof(*s->players));
    if (!out_of_memory(r, s->players, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCPLAYER_s *x = &s->players[k];
        x->clip = NuCorePCRead32(p);
        x->speed = NuCorePCReadF32(p + 4);
        x->wait = NuCorePCReadF32(p + 8);
        x->pause = NuCorePCReadF32(p + 12);
        x->start = NuCorePCReadF32(p + 16);
        x->flags = NuCorePCRead32(p + 20);
        if (!ref(r, x->clip, s->clip_count, false, "player", k)) {
            return false;
        }
        if (x->flags & ~(uint32_t)NUGSCNPC_PLAYER_FLAGS) {
            return NuCorePCFail(r->error, "%s: player %u: flags 0x%x", r->where, k, x->flags);
        }
    }
    return true;
}

static bool read_texanims(Reader *r)
{
    Table ta, tf;
    if (!table(r, TXAN, &ta) || !table(r, TXAF, &tf)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->texanim_count = ta.count;
    s->texanims = alloc(r, ta.count, sizeof(*s->texanims));
    s->frame_texture_count = tf.count;
    s->frame_textures = alloc(r, tf.count, sizeof(*s->frame_textures));
    if (!out_of_memory(r, s->texanims, ta.count) || !out_of_memory(r, s->frame_textures, tf.count)) {
        return false;
    }
    for (uint32_t k = 0; k < tf.count; k++) {
        s->frame_textures[k] = NuCorePCRead32(row_at(&tf, k));
        if (!ref(r, s->frame_textures[k], s->texture_count, false, "texture frame", k)) {
            return false;
        }
    }
    for (uint32_t k = 0; k < ta.count; k++) {
        const uint8_t *p = row_at(&ta, k);
        NUGSCNPCTEXANIM_s *x = &s->texanims[k];
        x->material = NuCorePCRead32(p + 8);
        x->first = NuCorePCRead32(p + 12);
        x->frames = NuCorePCRead32(p + 16);
        if (!text(r, NuCorePCRead32(p), "texanim", k, &x->script) ||
            !text(r, NuCorePCRead32(p + 4), "texanim", k, &x->name) ||
            !ref(r, x->material, s->material_count, false, "texanim", k) ||
            !run(r, x->first, x->frames, tf.count, "texanim", k)) {
            return false;
        }
    }
    return true;
}

static bool read_vis(Reader *r)
{
    Table tb, tp, tn, ta;
    if (!table(r, VISB, &tb) || !table(r, VISP, &tp) || !table(r, VISN, &tn) || !table(r, VISA, &ta)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    s->has_vis = r->blocks[VISB].present || r->blocks[VISA].present;
    s->zone_count = tb.count;
    s->zones = alloc(r, tb.count, sizeof(*s->zones));
    s->zone_point_count = tp.count;
    s->zone_points = alloc(r, tp.count, sizeof(*s->zone_points));
    s->zone_node_count = tn.count;
    s->zone_nodes = alloc(r, tn.count, sizeof(*s->zone_nodes));
    s->assoc_count = ta.count;
    s->assocs = alloc(r, ta.count, sizeof(*s->assocs));
    if (!out_of_memory(r, s->zones, tb.count) || !out_of_memory(r, s->zone_points, tp.count) ||
        !out_of_memory(r, s->zone_nodes, tn.count) || !out_of_memory(r, s->assocs, ta.count)) {
        return false;
    }
    for (uint32_t k = 0; k < tp.count; k++) {
        floats(row_at(&tp, k), s->zone_points[k], 3);
    }
    for (uint32_t k = 0; k < tb.count; k++) {
        const uint8_t *p = row_at(&tb, k);
        s->zones[k] = (NUGSCNPCZONE_s){ NuCorePCRead32(p), NuCorePCRead32(p + 4), 0, 0 };
        if (!run(r, s->zones[k].first_point, s->zones[k].points, tp.count, "zone", k)) {
            return false;
        }
        if (s->zones[k].points < 3) {
            return NuCorePCFail(r->error, "%s: zone %u: a polygon needs 3 points", r->where, k);
        }
    }
    uint32_t prev_zone = 0, prev_node = 0;
    for (uint32_t k = 0; k < tn.count; k++) {
        const uint8_t *p = row_at(&tn, k);
        uint32_t zone = NuCorePCRead32(p), node = NuCorePCRead32(p + 4);
        if (!ref(r, zone, tb.count, false, "zone node", k) || !ref(r, node, s->node_count, false, "zone node", k)) {
            return false;
        }
        if (k && (zone < prev_zone || (zone == prev_zone && node <= prev_node))) {
            return NuCorePCFail(r->error, "%s: VISN: row %u out of order or twice", r->where, k);
        }
        if (s->nodes[node].object == NUGSCNPC_NONE) {
            return NuCorePCFail(r->error, "%s: zone %u: node %u has no object", r->where, zone, node);
        }
        if (!s->zones[zone].nodes) {
            s->zones[zone].first_node = k;
        }
        s->zones[zone].nodes++;
        s->zone_nodes[k] = node;
        prev_zone = zone;
        prev_node = node;
    }
    for (uint32_t k = 0; k < ta.count; k++) {
        const uint8_t *p = row_at(&ta, k);
        const char *name;
        NUGSCNPCASSOC_s *a = &s->assocs[k];
        if (!text(r, NuCorePCRead32(p), "association", k, &name)) {
            return false;
        }
        a->spline = name ? NuGScnPCSpline(s, name) : NUGSCNPC_NONE;
        a->zone = NuCorePCRead32(p + 4);
        a->start = NuCorePCRead32(p + 8);
        a->end = NuCorePCRead32(p + 12);
        if (a->spline == NUGSCNPC_NONE) {
            return NuCorePCFail(r->error, "%s: association %u: spline %s is not in the scene", r->where, k,
                                name ? name : "(none)");
        }
        if (!ref(r, a->zone, tb.count, false, "association", k) || a->start > a->end) {
            return NuCorePCFail(r->error, "%s: association %u: zone or points", r->where, k);
        }
    }
    return true;
}

/* The irradiance volume: both blocks or neither, one grid row, nx * ny * nz probes, finite values, w in 0..1. */
static bool read_volume(Reader *r)
{
    Table tv, tp;
    if (!table(r, IRRV, &tv) || !table(r, IRRP, &tp)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    if (r->blocks[IRRV].present != r->blocks[IRRP].present) {
        return fail(r, r->blocks[IRRV].present ? "IRRV without IRRP" : "IRRP without IRRV");
    }
    if (!r->blocks[IRRV].present) {
        return true;
    }
    if (tv.count != 1) {
        return NuCorePCFail(r->error, "%s: IRRV: one row expected, %u found", r->where, tv.count);
    }
    NUGSCNPCVOLUME_s *v = &s->volume;
    const uint8_t *p = row_at(&tv, 0);
    floats(p, v->origin, 3);
    floats(p + 12, &v->cell, 1);
    for (int a = 0; a < 3; a++) {
        v->n[a] = NuCorePCRead32(p + 16 + 4 * a);
    }
    v->flags = NuCorePCRead32(p + 28);
    if (!isfinite(v->origin[0]) || !isfinite(v->origin[1]) || !isfinite(v->origin[2])) {
        return NuCorePCFail(r->error, "%s: IRRV row 0: origin not finite", r->where);
    }
    if (!isfinite(v->cell) || !(v->cell > 0.0f)) {
        return NuCorePCFail(r->error, "%s: IRRV row 0: cell %g, a finite size above 0 expected", r->where,
                            (double)v->cell);
    }
    if (v->flags & ~NUGSCNPC_VOLUME_CONVERTED) {
        return NuCorePCFail(r->error, "%s: IRRV row 0: unknown flags 0x%x", r->where, v->flags);
    }
    uint64_t probes = 1;
    for (int a = 0; a < 3; a++) {
        if (!v->n[a]) {
            return NuCorePCFail(r->error, "%s: IRRV row 0: n%c is 0", r->where, "xyz"[a]);
        }
        probes *= v->n[a];
        if (probes > NUGSCNPC_VOLUME_MAX) {
            return NuCorePCFail(r->error, "%s: IRRV row 0: more than %u probes", r->where, NUGSCNPC_VOLUME_MAX);
        }
    }
    if (tp.count != probes) {
        return NuCorePCFail(r->error, "%s: IRRP: %u rows, %u x %u x %u = %u expected", r->where, tp.count, v->n[0],
                            v->n[1], v->n[2], (uint32_t)probes);
    }
    v->probes = alloc(r, tp.count, sizeof(*v->probes));
    if (!out_of_memory(r, v->probes, tp.count)) {
        return false;
    }
    static const char *const field[16] = { "a.r", "a.g", "a.b", "w", "bx.r", "bx.g", "bx.b", "bx.0",
                                           "by.r", "by.g", "by.b", "by.0", "bz.r", "bz.g", "bz.b", "bz.0" };
    for (uint32_t k = 0; k < tp.count; k++) {
        float *q = v->probes[k];
        floats(row_at(&tp, k), q, 16);
        for (int f = 0; f < 16; f++) {
            if (!isfinite(q[f])) {
                return NuCorePCFail(r->error, "%s: IRRP row %u: %s not finite", r->where, k, field[f]);
            }
        }
        if (q[3] < 0.0f || q[3] > 1.0f) {
            return NuCorePCFail(r->error, "%s: IRRP row %u: w %g outside 0..1", r->where, k, (double)q[3]);
        }
    }
    s->has_volume = true;
    return true;
}

/* The volume's responses to the sky: both blocks or neither, and only beside a volume; one moment, a row of
   responses a probe, finite values. */
static bool read_responses(Reader *r)
{
    Table tm, tr;
    if (!table(r, IRRM, &tm) || !table(r, IRRR, &tr)) {
        return false;
    }
    NUGSCNPC_s *s = r->scene;
    if (r->blocks[IRRM].present != r->blocks[IRRR].present) {
        return fail(r, r->blocks[IRRM].present ? "IRRM without IRRR" : "IRRR without IRRM");
    }
    if (!r->blocks[IRRM].present) {
        return true;
    }
    if (!s->has_volume) {
        return fail(r, "IRRM and IRRR without IRRV and IRRP: responses of no volume");
    }
    if (tm.count != 1) {
        return NuCorePCFail(r->error, "%s: IRRM: one row expected, %u found", r->where, tm.count);
    }
    NUGSCNPCVOLUME_s *v = &s->volume;
    uint32_t probes = v->n[0] * v->n[1] * v->n[2];
    if (tr.count != probes) {
        return NuCorePCFail(r->error, "%s: IRRR: %u rows, one a probe (%u) expected", r->where, tr.count, probes);
    }
    float m[16];
    floats(row_at(&tm, 0), m, 16);
    for (int f = 0; f < 16; f++) {
        if (!isfinite(m[f]) || (f < 13 && m[f] < 0.0f)) {
            return NuCorePCFail(r->error, "%s: IRRM row 0: value %d is %g, a finite number%s expected", r->where, f,
                                (double)m[f], f < 13 ? " from 0 up" : "");
        }
    }
    memcpy(v->moment, m, sizeof(v->moment));
    v->moment_power = m[12];
    memcpy(v->moment_sun, m + 13, sizeof(v->moment_sun));
    float (*rows)[16] = alloc(r, tr.count, sizeof(*rows));
    if (!out_of_memory(r, rows, tr.count)) {
        return false;
    }
    for (uint32_t k = 0; k < tr.count; k++) {
        floats(row_at(&tr, k), rows[k], 16);
        for (int f = 0; f < 16; f++) {
            if (!isfinite(rows[k][f])) {
                return NuCorePCFail(r->error, "%s: IRRR row %u: value %d not finite", r->where, k, f);
            }
        }
    }
    v->responses = rows;
    return true;
}

/* --- Whole-scene checks ------------------------------------------------------------------------------------------- */

/* Rows first..first+count of a table taken by its owners, in order: no overlap, nothing left over. */
typedef struct Run {
    uint32_t first, count;
} Run;

static int run_order(const void *a, const void *b)
{
    const Run *x = a, *y = b;
    return (x->first > y->first) - (x->first < y->first);
}

static bool cover(Reader *r, Run *runs, uint32_t n, uint32_t total, const char *what)
{
    qsort(runs, n, sizeof(*runs), run_order);
    uint32_t at = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (!runs[i].count) {
            continue;
        }
        if (runs[i].first != at) {
            return NuCorePCFail(r->error, "%s: %s %u..%u belong to nobody, or two owners share them", r->where, what,
                                at, runs[i].first - 1);
        }
        at = runs[i].first + runs[i].count;
    }
    return at == total ? true : NuCorePCFail(r->error, "%s: %s %u..%u belong to nobody", r->where, what, at, total - 1);
}

static bool check_cover(Reader *r)
{
    NUGSCNPC_s *s = r->scene;
    Run *runs = malloc(((size_t)s->object_count + 1) * sizeof(*runs));
    if (!runs) {
        return fail(r, "out of memory");
    }
    for (uint32_t k = 0; k < s->object_count; k++) {
        runs[k] = (Run){ s->objects[k].first_mesh, s->objects[k].meshes };
    }
    bool ok = cover(r, runs, s->object_count, s->mesh_count, "meshes");
    for (uint32_t k = 0; k < s->object_count && ok; k++) {
        runs[k] = (Run){ s->objects[k].first_set, s->objects[k].sets };
    }
    ok = ok && cover(r, runs, s->object_count, s->sprite_set_count, "sprite sets");
    free(runs);
    return ok;
}

static int name_order(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Every row named, no name twice. stride: the bytes from one row's name to the next's. */
static bool unique(Reader *r, const void *rows, uint32_t count, size_t stride, const char *what)
{
    if (!count) {
        return true;
    }
    const char **names = malloc(count * sizeof(*names));
    if (!names) {
        return fail(r, "out of memory");
    }
    bool ok = true;
    for (uint32_t k = 0; k < count && ok; k++) {
        names[k] = *(const char *const *)((const uint8_t *)rows + k * stride);
        if (!names[k] || !names[k][0]) {
            ok = NuCorePCFail(r->error, "%s: a %s has no name", r->where, what);
        }
    }
    if (ok) {
        qsort(names, count, sizeof(*names), name_order);
        for (uint32_t k = 1; k < count && ok; k++) {
            if (strcmp(names[k - 1], names[k]) == 0) {
                ok = NuCorePCFail(r->error, "%s: %s %s twice", r->where, what, names[k]);
            }
        }
    }
    free(names);
    return ok;
}

static bool check_nodes(Reader *r)
{
    NUGSCNPC_s *s = r->scene;
    bool *used = calloc(s->player_count + 1, sizeof(*used));
    if (!used) {
        return fail(r, "out of memory");
    }
    bool ok = true;
    for (uint32_t k = 0; k < s->node_count && ok; k++) {
        uint32_t anim = s->nodes[k].anim;
        if (anim == NUGSCNPC_NONE) {
            continue;
        }
        if (anim >= s->player_count || used[anim]) {
            ok = NuCorePCFail(r->error, "%s: node %u: player %u missing or already used by another node", r->where, k,
                              anim);
        } else {
            used[anim] = true;
        }
    }
    free(used);
    for (uint32_t k = 0; k < s->node_count && ok; k++) {
        uint32_t at = s->nodes[k].parent;
        for (uint32_t steps = 0; at != NUGSCNPC_NONE && ok; steps++) {
            if (steps >= s->node_count) {
                ok = NuCorePCFail(r->error, "%s: node %u: its parents make a loop", r->where, k);
            }
            at = s->nodes[at].parent;
        }
    }
    return ok;
}

static bool read_rooms(Reader *r)
{
    Table rooms, nodes, portals, points, pvs, indices;
    if (!table(r, ROOM, &rooms) || !table(r, RMND, &nodes) || !table(r, PORT, &portals) ||
        !table(r, PRTV, &points) || !table(r, PVSR, &pvs) || !table(r, PVSI, &indices)) return false;
    NUGSCNPC_s *s = r->scene;
    bool have = r->blocks[ROOM].present;
    if ((!have && (r->blocks[RMND].present || r->blocks[PORT].present || r->blocks[PRTV].present ||
                   r->blocks[PVSR].present || r->blocks[PVSI].present)) ||
        (have && !r->blocks[RMND].present) ||
        r->blocks[PORT].present != r->blocks[PRTV].present ||
        r->blocks[PVSR].present != r->blocks[PVSI].present)
        return fail(r, "ROOM: incomplete visibility block group");
    if (!have) return true;
    if (!rooms.count || rooms.count > NUGSCNPC_ROOMS_MAX || portals.count > NUGSCNPC_PORTALS_MAX ||
        (!r->blocks[PORT].present && !r->blocks[PVSR].present))
        return fail(r, "ROOM: invalid counts or no portal/PVS data");
    s->room_count = rooms.count; s->room_node_count = nodes.count;
    s->portal_count = portals.count; s->portal_point_count = points.count;
    s->pvs_room_count = indices.count;
    s->has_portals = r->blocks[PORT].present; s->has_pvs = r->blocks[PVSR].present;
    s->rooms = alloc(r, rooms.count, sizeof(*s->rooms));
    s->room_nodes = alloc(r, nodes.count, sizeof(*s->room_nodes));
    s->portals = alloc(r, portals.count, sizeof(*s->portals));
    s->portal_points = alloc(r, points.count, sizeof(*s->portal_points));
    s->pvs = alloc(r, pvs.count, sizeof(*s->pvs));
    s->pvs_rooms = alloc(r, indices.count, sizeof(*s->pvs_rooms));
    if (!out_of_memory(r,s->rooms,rooms.count) || !out_of_memory(r,s->room_nodes,nodes.count) ||
        !out_of_memory(r,s->portals,portals.count) || !out_of_memory(r,s->portal_points,points.count) ||
        !out_of_memory(r,s->pvs,pvs.count) || !out_of_memory(r,s->pvs_rooms,indices.count)) return false;
    for (uint32_t k = 0; k < nodes.count; k++) {
        s->room_nodes[k] = NuCorePCRead32(row_at(&nodes,k));
        if (!ref(r,s->room_nodes[k],s->node_count,false,"RMND node",k)) return false;
    }
    for (uint32_t k = 0; k < rooms.count; k++) {
        const uint8_t *p = row_at(&rooms,k);
        NUGSCNPCROOM_s *room = &s->rooms[k];
        floats(p,room->box,6);
        room->first_node = NuCorePCRead32(p+24); room->nodes = NuCorePCRead32(p+28);
        for (int j = 0; j < 3; j++)
            if (!isfinite(room->box[j]) || !isfinite(room->box[j+3]) || room->box[j] >= room->box[j+3])
                return fail(r,"ROOM: a finite nonempty AABB expected");
        if (!run(r,room->first_node,room->nodes,nodes.count,"ROOM nodes",k)) return false;
    }
    for (uint32_t k = 0; k < points.count; k++) {
        floats(row_at(&points,k),s->portal_points[k],3);
        for (int j = 0; j < 3; j++) if (!isfinite(s->portal_points[k][j])) return fail(r,"PRTV: nonfinite point");
    }
    for (uint32_t k = 0; k < portals.count; k++) {
        const uint8_t *p = row_at(&portals,k);
        NUGSCNPCPORTAL_s *portal = &s->portals[k];
        if (!text(r,NuCorePCRead32(p),"PORT",k,&portal->name)) return false;
        if (!portal->name || !portal->name[0]) return fail(r,"PORT: a portal name is required");
        portal->room[0] = NuCorePCRead32(p+4); portal->room[1] = NuCorePCRead32(p+8);
        portal->first_point = NuCorePCRead32(p+12); portal->points = NuCorePCRead32(p+16);
        portal->flags = NuCorePCRead32(p+20);
        if (!ref(r,portal->room[0],rooms.count,false,"PORT room",k) ||
            !ref(r,portal->room[1],rooms.count,false,"PORT room",k) ||
            !run(r,portal->first_point,portal->points,points.count,"PORT points",k)) return false;
        if (portal->room[0] == portal->room[1] || portal->points < 3 || portal->points > NUGSCNPC_PORTAL_POINTS_MAX ||
            portal->flags & ~NUGSCNPC_PORTAL_OPEN || NuCorePCRead32(p+24) || NuCorePCRead32(p+28))
            return fail(r,"PORT: invalid rooms, polygon, flags or reserved fields");
        const float (*v)[3] = (const float (*)[3])s->portal_points + portal->first_point;
        float a[3], b[3];
        for (int j = 0; j < 3; j++) { a[j]=v[1][j]-v[0][j]; b[j]=v[2][j]-v[0][j]; }
        float n[3] = { a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0] };
        float length = sqrtf(n[0]*n[0]+n[1]*n[1]+n[2]*n[2]);
        if (!(length > 1e-6f) || !isfinite(length)) return fail(r,"PORT: degenerate first triangle");
        for (int j = 0; j < 3; j++) portal->plane[j] = n[j]/length;
        portal->plane[3] = -(portal->plane[0]*v[0][0]+portal->plane[1]*v[0][1]+portal->plane[2]*v[0][2]);
        for (uint32_t i = 0; i < portal->points; i++) {
            float distance = portal->plane[3];
            for (int j = 0; j < 3; j++) distance += portal->plane[j]*v[i][j];
            if (fabsf(distance) > 0.001f) return fail(r,"PORT: polygon is not planar");
            for (int side = 0; side < 2; side++) {
                const float *box = s->rooms[portal->room[side]].box;
                for (int j = 0; j < 3; j++) if (v[i][j] < box[j]-0.001f || v[i][j] > box[j+3]+0.001f)
                    return fail(r,"PORT: polygon must lie in both room bounds");
            }
            const float *next = v[(i+1)%portal->points];
            float edge[3] = { next[0]-v[i][0],next[1]-v[i][1],next[2]-v[i][2] };
            if (edge[0]*edge[0]+edge[1]*edge[1]+edge[2]*edge[2] < 1e-12f) return fail(r,"PORT: duplicate vertices");
            for (uint32_t other = 0; other < portal->points; other++) {
                float d[3] = { v[other][0]-v[i][0],v[other][1]-v[i][1],v[other][2]-v[i][2] };
                float turn = (edge[1]*d[2]-edge[2]*d[1])*portal->plane[0] +
                             (edge[2]*d[0]-edge[0]*d[2])*portal->plane[1] +
                             (edge[0]*d[1]-edge[1]*d[0])*portal->plane[2];
                if (turn < -0.0001f) return fail(r,"PORT: polygon must be convex and consistently wound");
            }
        }
    }
    if (s->has_pvs && pvs.count != rooms.count) return fail(r,"PVSR: one row per room expected");
    for (uint32_t k = 0; k < indices.count; k++) {
        s->pvs_rooms[k] = NuCorePCRead32(row_at(&indices,k));
        if (!ref(r,s->pvs_rooms[k],rooms.count,false,"PVSI room",k)) return false;
    }
    for (uint32_t k = 0; k < pvs.count; k++) {
        const uint8_t *p = row_at(&pvs,k);
        NUGSCNPCPVS_s *v = &s->pvs[k];
        v->first = NuCorePCRead32(p); v->count = NuCorePCRead32(p+4);
        if (!run(r,v->first,v->count,indices.count,"PVSR list",k)) return false;
        bool self = false;
        for (uint32_t j = 0; j < v->count; j++) {
            uint32_t room = s->pvs_rooms[v->first+j];
            if (j && room <= s->pvs_rooms[v->first+j-1]) return fail(r,"PVSR: lists must be sorted and unique");
            self |= room == k;
        }
        if (!self) return fail(r,"PVSR: each room must include itself");
    }
    return true;
}

static bool environment_texture(Reader *r,uint32_t index,const char *label,uint32_t row)
{
    NUGSCNPC_s *s=r->scene;
    if (!ref(r,index,s->texture_count,false,label,row)) return false;
    const NUGSCNPCTEXTURE_s *tex=&s->textures[index];
    uint32_t levels=1;
    for (uint32_t side=tex->width;side>1;side>>=1) levels++;
    if (tex->flags!=(NUGSCNPC_TEX_CUBE|NUGSCNPC_TEX_DATA) || tex->format!=NUGSCNPC_FMT_RGBA16F ||
        tex->width!=tex->height || (tex->width & (tex->width-1)) || tex->levels!=levels)
        return NuCorePCFail(r->error,"%s: %s: a linear DATA RGBA16F cubemap with filtered roughness mip levels expected",r->where,label);
    for (uint32_t i=0;i<tex->size;i+=2) {
        float value=NuGScnPCHalf(NuCorePCRead16(tex->data+i));
        if (!isfinite(value) || ((i%8)<6 && value<0))
            return NuCorePCFail(r->error,"%s: %s: nonfinite or negative radiance",r->where,label);
    }
    return true;
}

static bool read_probes(Reader *r)
{
    Table t;
    if (!table(r,PROB,&t)) return false;
    if (t.count>NUGSCNPC_PROBES_MAX) return fail(r,"PROB: too many probes");
    NUGSCNPC_s *s=r->scene;
    s->probe_count=t.count; s->probes=alloc(r,t.count,sizeof(*s->probes));
    if (!out_of_memory(r,s->probes,t.count)) return false;
    for (uint32_t i=0;i<t.count;i++) {
        const uint8_t *p=row_at(&t,i);
        NUGSCNPCPROBE_s *q=&s->probes[i];
        if (!text(r,NuCorePCRead32(p),"PROB",i,&q->name)) return false;
        if (!q->name || !q->name[0]) return fail(r,"PROB: a probe name is required");
        q->texture=NuCorePCRead32(p+4);
        floats(p+8,q->position,3);q->strength=NuCorePCReadF32(p+20);
        floats(p+24,q->box,6);q->blend=NuCorePCReadF32(p+48);q->yaw=NuCorePCReadF32(p+52);
        q->priority=(int32_t)NuCorePCRead32(p+56);
        if (!isfinite(q->strength) || q->strength<0 || !isfinite(q->blend) || q->blend<0 ||
            !isfinite(q->yaw) || NuCorePCRead32(p+60)) return fail(r,"PROB: invalid parameters or reserved field");
        for (int j=0;j<3;j++)
            if (!isfinite(q->box[j]) || !isfinite(q->box[j+3]) || !isfinite(q->position[j]) ||
                !(q->box[j]<q->position[j] && q->position[j]<q->box[j+3]) ||
                !isfinite(q->box[j+3]-q->box[j]) || q->blend>(q->box[j+3]-q->box[j])*0.5f)
                return fail(r,"PROB: capture must lie inside finite bounds; blend must fit the box");
        if (!environment_texture(r,q->texture,"PROB",i)) return false;
    }
    return true;
}

static bool read_environment(Reader *r)
{
    Table t;
    if (!table(r, ENVM, &t)) return false;
    if (!r->blocks[ENVM].present) return true;
    if (t.count != 1) return fail(r, "ENVM: exactly one row expected");
    const uint8_t *p = row_at(&t, 0);
    NUGSCNPC_s *s = r->scene;
    s->environment_texture = NuCorePCRead32(p);
    s->environment_strength = NuCorePCReadF32(p + 4);
    s->environment_yaw = NuCorePCReadF32(p + 8);
    if (!environment_texture(r,s->environment_texture,"ENVM",0)) return false;
    if (!isfinite(s->environment_strength) || s->environment_strength < 0 ||
        !isfinite(s->environment_yaw) || NuCorePCRead32(p + 12))
        return fail(r, "ENVM: invalid strength, rotation or reserved field");
    s->has_environment = true;
    return true;
}

static bool read_all(Reader *r)
{
    NUGSCNPC_s *s = r->scene;
    return read_info(r) && read_textures(r) && read_materials(r) && read_material_options(r) && read_formats(r) && read_meshes(r) &&
           read_sprites(r) && read_objects(r) && read_nodes(r) && read_specials(r) && read_splines(r) &&
           read_clips(r) && read_players(r) && read_texanims(r) && read_vis(r) && read_volume(r) && read_responses(r) && read_environment(r) &&
           read_probes(r) && read_rooms(r) && check_cover(r) &&
           check_nodes(r) && unique(r, s->textures, s->texture_count, sizeof(*s->textures), "texture") &&
           unique(r, s->materials, s->material_count, sizeof(*s->materials), "material") &&
           unique(r, s->objects, s->object_count, sizeof(*s->objects), "object") &&
           unique(r, s->nodes, s->node_count, sizeof(*s->nodes), "node") &&
           unique(r, s->specials, s->special_count, sizeof(*s->specials), "special") &&
           unique(r, s->portals, s->portal_count, sizeof(*s->portals), "portal") &&
           unique(r, s->probes, s->probe_count, sizeof(*s->probes), "probe") &&
           unique(r, s->clips, s->clip_count, sizeof(*s->clips), "clip");
}

NUGSCNPC_s *NuGScnPCLoad(const void *bytes, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUGSCNPC_s *scene = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*scene)) : NULL;
    uint8_t *copy = scene && size ? NuCorePCArenaAlloc(arena, size, 1) : NULL;
    if (!copy) {
        NuCorePCFail(error, "%s: out of memory", where);
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    memcpy(copy, bytes, size);
    scene->arena = arena;
    Reader r = { .bytes = copy, .size = size, .where = where, .error = error, .scene = scene };
    uint32_t count = 0;
    if (!read_header(&r, &count) || !read_blocks(&r, count) || !read_all(&r)) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return scene;
}

void NuGScnPCFree(NUGSCNPC_s *scene)
{
    if (scene) {
        NuCorePCArenaDestroy(scene->arena);
    }
}
