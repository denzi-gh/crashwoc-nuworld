/* NAME.HGP read into a NUHGOBJPC_s (docs/formats/hgp.md, section 4), with every check the specification asks: the
   container, the tables, the references, the blobs, the vertex formats, the influences and the names. */
#include <math.h>
#include <stdlib.h>

#include "port/hgp/nuhgobjpc.h"

#define HEADER_SIZE 64u
#define BLOCK_ROW 32u
#define TABLE_HEAD 8u
#define ALIGN 16u
#define BLOB_ALIGN 64u
#define PIECE_ALIGN 4u
#define HAS_CRC 0x1u
#define MUST_UNDERSTAND 0x1u
#define NONE NUHGOBJPC_NONE

typedef enum BlockId {
    INFO, STRS, TEXR, MATL, PBRM, JNTS, LOCS, ROLE, LAYR, PART, VFMT, VELM, SHAP, SHPR, SHPD, PRXY, PRXM, PRXV,
    TXAN, TXAF, TEXD, VBUF, IBUF, ENVM, BLOCK_IDS
} BlockId;

/* The blocks of version 1.0: row size (0: not a table), whether a file must have them, whether they are blobs. */
static const struct {
    char id[5];
    uint32_t row;
    bool must, blob;
} known[BLOCK_IDS] = {
    [INFO] = { "INFO", 96, true, false },  [STRS] = { "STRS", 0, true, false },
    [TEXR] = { "TEXR", 32, true, false },  [MATL] = { "MATL", 128, true, false },
    [PBRM] = { "PBRM", 16, false, false }, [JNTS] = { "JNTS", 172, true, false },
    [LOCS] = { "LOCS", 56, false, false }, [ROLE] = { "ROLE", 12, false, false },
    [LAYR] = { "LAYR", 20, true, false },  [PART] = { "PART", 72, true, false },
    [VFMT] = { "VFMT", 16, true, false },  [VELM] = { "VELM", 8, true, false },
    [SHAP] = { "SHAP", 16, false, false }, [SHPR] = { "SHPR", 12, false, false },
    [SHPD] = { "SHPD", 28, false, false }, [PRXY] = { "PRXY", 64, false, false },
    [PRXM] = { "PRXM", 16, false, false }, [PRXV] = { "PRXV", 16, false, false },
    [TXAN] = { "TXAN", 20, false, false }, [TXAF] = { "TXAF", 4, false, false },
    [TEXD] = { "TEXD", 0, true, true },    [VBUF] = { "VBUF", 0, true, true },
    [IBUF] = { "IBUF", 0, true, true },    [ENVM] = { "ENVM", 16, false, false },
};
/* VFMT: a scene's row of 16 bytes means "no stream 2"; a model writes 20. */

static const BlockId groups[][3] = { { SHAP, SHPR, SHPD }, { PRXM, PRXV, BLOCK_IDS }, { TXAN, TXAF, BLOCK_IDS } };

/* VELM types: the bytes an element takes. */
static const uint8_t type_size[NUHGOBJPC_TYPES] = { 0, 8, 12, 16, 4, 8, 4, 8, 4, 4, 8, 8 };

/* VELM uses: the stream and the types each may have (a bit per type). */
#define T(x) (1u << (x))
static const struct {
    uint8_t stream;
    uint16_t types;
} uses[NUHGOBJPC_USES] = {
    [NUGSCNPC_USE_POSITION] = { 0, T(NUGSCNPC_F32X3) },
    [NUGSCNPC_USE_NORMAL] = { 1, T(NUGSCNPC_F32X3) | T(NUGSCNPC_SNORM16X2_OCT) },
    [NUGSCNPC_USE_TANGENT] = { 1, T(NUGSCNPC_F32X4) | T(NUGSCNPC_SNORM16X4) },
    [NUGSCNPC_USE_UV0] = { 1, T(NUGSCNPC_F32X2) | T(NUGSCNPC_F16X2) },
    [NUGSCNPC_USE_UV1] = { 1, T(NUGSCNPC_F32X2) | T(NUGSCNPC_F16X2) },
    [NUGSCNPC_USE_COLOUR] = { 1, T(NUGSCNPC_F16X4) | T(NUGSCNPC_UNORM8X4) },
    [NUGSCNPC_USE_WAVE] = { 0, 0 }, /* a scene's: not one a model has */
    [NUHGOBJPC_USE_JOINTS] = { 2, T(NUGSCNPC_U8X4) | T(NUHGOBJPC_U16X4) },
    [NUHGOBJPC_USE_WEIGHTS] = { 2, T(NUGSCNPC_F32X4) | T(NUGSCNPC_UNORM8X4) | T(NUHGOBJPC_UNORM16X4) },
    [NUHGOBJPC_USE_NORMAL_JOINT] = { 2, T(NUGSCNPC_U8X4) | T(NUHGOBJPC_U16X4) },
    [NUHGOBJPC_USE_JOINTS2] = { 2, T(NUGSCNPC_U8X4) | T(NUHGOBJPC_U16X4) },
    [NUHGOBJPC_USE_WEIGHTS2] = { 2, T(NUGSCNPC_F32X4) | T(NUGSCNPC_UNORM8X4) | T(NUHGOBJPC_UNORM16X4) },
};
#undef T

typedef struct Block {
    const uint8_t *data;
    uint64_t size;
    bool present;
} Block;

typedef struct Table {
    const uint8_t *rows;
    uint32_t count, row_size;
} Table;

/* A piece of a blob something refers to: no two may share bytes. */
typedef struct Piece {
    uint64_t from, to;
} Piece;

typedef struct Reader {
    const uint8_t *bytes; /* the copy in the model's arena */
    size_t size;
    const char *where;
    NUCOREPCERROR_s *error;
    int influences;
    Block blocks[BLOCK_IDS];
    Piece *pieces[BLOCK_IDS];
    uint32_t piece_count[BLOCK_IDS], piece_cap[BLOCK_IDS];
    NUHGOBJPC_s *model;
} Reader;

static bool fail(Reader *r, const char *what)
{
    return NuCorePCFail(r->error, "%s: %s", r->where, what);
}

bool NuHGobjPCIsFile(const void *bytes, size_t size)
{
    return size >= 4 && memcmp(bytes, "HGP0", 4) == 0;
}

const NUGSCNPCELEMENT_s *NuHGobjPCElement(const NUHGOBJPCFORMAT_s *format, uint8_t use)
{
    for (uint32_t k = 0; k < format->element_count; k++) {
        if (format->elements[k].use == use) {
            return &format->elements[k];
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
    if (r->size < HEADER_SIZE || !NuHGobjPCIsFile(p, r->size)) {
        return fail(r, "not an HGP (no HGP0 signature)");
    }
    uint16_t major = NuCorePCRead16(p + 4), minor = NuCorePCRead16(p + 6);
    uint32_t flags = NuCorePCRead32(p + 12), crc = NuCorePCRead32(p + 24);
    uint64_t size = NuCorePCRead64(p + 16);
    if (major != NUHGOBJPC_MAJOR || minor != NUHGOBJPC_MINOR) {
        return NuCorePCFail(r->error, "%s: version %u.%u, this reader supports %u.%u", r->where, major, minor,
                            NUHGOBJPC_MAJOR, NUHGOBJPC_MINOR);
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
    for (uint32_t k = 0x1C; k < HEADER_SIZE; k++) {
        if (p[k]) {
            return fail(r, "reserved header bytes are not zero");
        }
    }
    r->model->minor = minor;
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

static bool read_blocks(Reader *r, uint32_t count)
{
    uint64_t end = HEADER_SIZE + (uint64_t)BLOCK_ROW * count;
    if (end > r->size) {
        return fail(r, "block directory outside the file");
    }
    Piece *spans = malloc(((size_t)count + 1) * sizeof(*spans));
    if (!spans) {
        return fail(r, "out of memory");
    }
    spans[0] = (Piece){ 0, end };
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
        spans[k + 1] = (Piece){ off, off + size };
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
        /* VELM marked so: the model has eight influences per vertex */
        if ((flags & MUST_UNDERSTAND) && id == VELM && r->influences < 8) {
            ok = fail(r, "block VELM must be understood and this reader does not: the model has eight influences "
                         "per vertex");
            break;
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
    for (size_t g = 0; g < sizeof(groups) / sizeof(groups[0]) && ok; g++) {
        int have = 0, of = 0;
        for (int k = 0; k < 3; k++) {
            if (groups[g][k] != BLOCK_IDS) {
                of++;
                have += r->blocks[groups[g][k]].present;
            }
        }
        if (have && have != of) {
            ok = NuCorePCFail(r->error, "%s: block %s and the blocks of its group come together", r->where,
                              known[groups[g][0]].id);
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
    if (ref == NONE) {
        return true;
    }
    const Block *s = &r->blocks[STRS];
    if (ref >= s->size || !memchr(s->data + ref, 0, (size_t)(s->size - ref))) {
        return NuCorePCFail(r->error, "%s: %s %u: string 0x%x outside STRS", r->where, what, k, ref);
    }
    *out = (const char *)s->data + ref;
    return true;
}

/* A piece of a blob: in it, aligned to 4, and noted so that no two share bytes. */
static bool piece(Reader *r, BlockId blob, uint32_t at, uint64_t size, const char *what, uint32_t k,
                  const uint8_t **out)
{
    const Block *b = &r->blocks[blob];
    if (at % PIECE_ALIGN || at > b->size || size > b->size - at) {
        return NuCorePCFail(r->error, "%s: %s %u: %llu bytes at %u outside %s or not aligned to 4", r->where, what,
                            k, (unsigned long long)size, at, known[blob].id);
    }
    if (size) {
        if (r->piece_count[blob] == r->piece_cap[blob]) {
            uint32_t cap = r->piece_cap[blob] ? r->piece_cap[blob] * 2 : 256;
            Piece *grown = realloc(r->pieces[blob], cap * sizeof(*grown));
            if (!grown) {
                return fail(r, "out of memory");
            }
            r->pieces[blob] = grown;
            r->piece_cap[blob] = cap;
        }
        r->pieces[blob][r->piece_count[blob]++] = (Piece){ at, at + size };
    }
    *out = b->data + at;
    return true;
}

static int piece_order(const void *a, const void *b)
{
    const Piece *x = a, *y = b;
    return (x->from > y->from) - (x->from < y->from);
}

static bool check_pieces(Reader *r)
{
    for (int id = 0; id < BLOCK_IDS; id++) {
        Piece *p = r->pieces[id];
        uint32_t n = r->piece_count[id];
        if (n) {
            qsort(p, n, sizeof(*p), piece_order);
        }
        for (uint32_t k = 1; k < n; k++) {
            if (p[k].from < p[k - 1].to) {
                return NuCorePCFail(r->error, "%s: %s: two pieces share the bytes at %llu", r->where, known[id].id,
                                    (unsigned long long)p[k].from);
            }
        }
    }
    return true;
}

static bool ref(Reader *r, uint32_t value, uint32_t size, bool optional, const char *what, uint32_t k)
{
    if (value == NONE && optional) {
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
    return count ? NuCorePCArenaAlloc(r->model->arena, count, size) : NULL;
}

static bool out_of_memory(Reader *r, const void *p, size_t count)
{
    return count && !p ? fail(r, "out of memory") : true;
}

static bool floats(Reader *r, const uint8_t *p, float *out, int n, const char *what, uint32_t k)
{
    for (int i = 0; i < n; i++) {
        out[i] = NuCorePCReadF32(p + 4 * i);
        if (!isfinite(out[i])) {
            return NuCorePCFail(r->error, "%s: %s %u: a value that is not finite", r->where, what, k);
        }
    }
    return true;
}

/* Rows first..first+count of a table taken by their owners: no overlap, nothing left over. */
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
    if (n) {
        qsort(runs, n, sizeof(*runs), run_order);
    }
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
    NUHGOBJPC_s *m = r->model;
    memcpy(m->sha256, p + 8, 32);
    m->origin = p[40];
    m->colour = p[41];
    if (m->origin > 1 || m->colour > 1 || NuCorePCRead16(p + 42)) {
        return fail(r, "INFO: origin and colour are 0 or 1, the reserved bytes zero");
    }
    return text(r, NuCorePCRead32(p), "INFO", 0, &m->converter) &&
           text(r, NuCorePCRead32(p + 4), "INFO", 0, &m->source) &&
           text(r, NuCorePCRead32(p + 44), "INFO", 0, &m->name) && floats(r, p + 48, m->sphere, 2, "INFO", 0) &&
           floats(r, p + 56, m->box, 6, "INFO", 0) && floats(r, p + 80, m->cylinder, 3, "INFO", 0) &&
           floats(r, p + 92, &m->scale, 1, "INFO", 0);
}

static bool read_textures(Reader *r)
{
    Table t;
    if (!table(r, TEXR, &t)) {
        return false;
    }
    NUHGOBJPC_s *m = r->model;
    m->texture_count = t.count;
    m->textures = alloc(r, t.count, sizeof(*m->textures));
    if (!out_of_memory(r, m->textures, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUGSCNPCTEXTURE_s *x = &m->textures[k].t;
        x->width = NuCorePCRead32(p + 4);
        x->height = NuCorePCRead32(p + 8);
        x->format = p[12];
        x->levels = p[13];
        x->flags = p[14];
        x->alpha_scale = NuCorePCReadF32(p + 16);
        x->size = NuCorePCRead32(p + 24);
        m->textures[k].content_hash = NuCorePCRead32(p + 28);
        bool format_ok = x->format == NUGSCNPC_FMT_RGBA8 || x->format == NUGSCNPC_FMT_RGBA16F ||
                         x->format == NUGSCNPC_FMT_BC1 || x->format == NUGSCNPC_FMT_BC3 ||
                         x->format == NUGSCNPC_FMT_BC7;
        if (!text(r, NuCorePCRead32(p), "texture", k, &x->name) ||
            !piece(r, TEXD, NuCorePCRead32(p + 20), x->size, "texture", k, &x->data)) {
            return false;
        }
        if (!format_ok || !x->levels || !x->width || !x->height ||
            (x->flags & ~(NUGSCNPC_TEX_CUBE | NUGSCNPC_TEX_DATA)) || p[15] || !isfinite(x->alpha_scale)) {
            return NuCorePCFail(r->error, "%s: texture %u: format, levels, size or flags not known", r->where, k);
        }
        if (x->size != NuGScnPCTextureSize(x)) {
            return NuCorePCFail(r->error, "%s: texture %u: %u bytes, %u expected", r->where, k, x->size,
                                NuGScnPCTextureSize(x));
        }
    }
    return unique(r, m->textures, m->texture_count, sizeof(*m->textures), "texture");
}

static bool read_materials(Reader *r)
{
    Table t;
    if (!table(r, MATL, &t)) {
        return false;
    }
    NUHGOBJPC_s *s = r->model;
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
            const NUGSCNPCTEXTURE_s *x = m->tex[slot] != NONE ? &s->textures[m->tex[slot]].t : NULL;
            bool data = slot == NUGSCNPC_TEX_NORMAL || slot == NUGSCNPC_TEX_ORM;
            if (x && ((x->flags & NUGSCNPC_TEX_CUBE) ||
                      (slot != NUGSCNPC_TEX_BASE && !(x->flags & NUGSCNPC_TEX_DATA) != !data))) {
                static const char *const slots[] = { "base", "normal", "emissive", "ORM" };
                return NuCorePCFail(r->error, "%s: material %u: its %s texture must be a flat %s texture", r->where,
                                    k, slots[slot], data ? "data" : "colour");
            }
        }
        if (!floats(r, p + 0x14, m->diffuse, 4, "material", k) || !floats(r, p + 0x24, m->ambient, 3, "material", k) ||
            !floats(r, p + 0x30, m->emissive, 3, "material", k) || !floats(r, p + 0x44, &m->cutoff, 1, "material", k) ||
            !floats(r, p + 0x48, &m->lod_scale, 1, "material", k) ||
            !floats(r, p + 0x4C, &m->lod_base, 1, "material", k) || !floats(r, p + 0x58, m->uv_d, 2, "material", k) ||
            !floats(r, p + 0x60, m->uv_s, 2, "material", k) || !floats(r, p + 0x68, m->fx_params, 4, "material", k)) {
            return false;
        }
        m->physical = m->tex[NUGSCNPC_TEX_ORM] != NONE;
        m->roughness = 1.0f;
        m->metallic = m->physical ? 1.0f : 0.0f;
        m->flow_map = m->reflection_map = NONE;
        m->shading = p[0x3C];
        m->alpha = p[0x3D];
        m->test = p[0x3E];
        m->filter = p[0x3F];
        m->mip = p[0x40];
        m->lod = p[0x41];
        m->wrap[0] = p[0x42];
        m->wrap[1] = p[0x43];
        m->order = (int32_t)NuCorePCRead32(p + 0x50);
        m->uv_mode[0] = p[0x54];
        m->uv_mode[1] = p[0x55];
        m->game_fx = p[0x56];
        m->game_id = p[0x57];
        if (m->shading >= NUGSCNPC_SHADINGS || m->alpha >= NUGSCNPC_ALPHAS || m->test > NUGSCNPC_TEST_NEVER ||
            m->filter > 1 || m->mip > 1 || m->lod > 1 || m->wrap[0] > NUGSCNPC_WRAP_MIRROR ||
            m->wrap[1] > NUGSCNPC_WRAP_MIRROR || m->uv_mode[0] >= NUGSCNPC_UV_MODES ||
            m->uv_mode[1] >= NUGSCNPC_UV_MODES || NuCorePCRead64(p + 0x78)) {
            return NuCorePCFail(r->error, "%s: material %u: a value outside its list", r->where, k);
        }
    }
    if (!table(r, PBRM, &t)) {
        return false;
    }
    bool *seen = calloc((size_t)s->material_count + 1, 1);
    bool ok = seen ? true : fail(r, "out of memory");
    for (uint32_t k = 0; k < t.count && ok; k++) {
        const uint8_t *p = row_at(&t, k);
        uint32_t mat = NuCorePCRead32(p);
        float rough = NuCorePCReadF32(p + 4), metal = NuCorePCReadF32(p + 8);
        if (mat >= s->material_count || seen[mat] || NuCorePCRead32(p + 12) != 1 || !(rough >= 0 && rough <= 1) ||
            !(metal >= 0 && metal <= 1)) {
            ok = NuCorePCFail(r->error, "%s: PBRM row %u: material %u unknown or twice, flags, or factors outside "
                                        "0..1", r->where, k, mat);
            break;
        }
        seen[mat] = true;
        s->materials[mat].physical = true;
        s->materials[mat].roughness = rough;
        s->materials[mat].metallic = metal;
    }
    free(seen);
    if (!ok) {
        return false;
    }
    return unique(r, s->materials, s->material_count, sizeof(*s->materials), "material");
}

/* ENVM, as GSP's: one row, a linear DATA RGBA16F cubemap with a full chain of GGX-filtered levels, its strength
   and its turn about world Y. A cubemap is read in no other place of a model. */
static bool read_environment(Reader *r)
{
    Table t;
    if (!table(r, ENVM, &t)) {
        return false;
    }
    if (!t.count) {
        return true;
    }
    NUHGOBJPC_s *s = r->model;
    const uint8_t *p = row_at(&t, 0);
    uint32_t index = NuCorePCRead32(p);
    if (t.count != 1 || !ref(r, index, s->texture_count, false, "ENVM", 0)) {
        return t.count != 1 ? fail(r, "ENVM: exactly one row expected") : false;
    }
    const NUGSCNPCTEXTURE_s *tex = &s->textures[index].t;
    uint32_t levels = 1;
    for (uint32_t side = tex->width; side > 1; side >>= 1) {
        levels++;
    }
    if (tex->flags != (NUGSCNPC_TEX_CUBE | NUGSCNPC_TEX_DATA) || tex->format != NUGSCNPC_FMT_RGBA16F ||
        tex->width != tex->height || (tex->width & (tex->width - 1)) || tex->levels != levels) {
        return fail(r, "ENVM: a linear DATA RGBA16F cubemap with filtered roughness levels expected");
    }
    for (uint32_t i = 0; i < tex->size; i += 2) {
        float value = NuGScnPCHalf(NuCorePCRead16(tex->data + i));
        if (!isfinite(value) || ((i % 8) < 6 && value < 0)) {
            return fail(r, "ENVM: radiance that is not finite, or negative");
        }
    }
    s->environment_texture = index;
    s->environment_strength = NuCorePCReadF32(p + 4);
    s->environment_yaw = NuCorePCReadF32(p + 8);
    if (!isfinite(s->environment_strength) || s->environment_strength < 0 || !isfinite(s->environment_yaw) ||
        NuCorePCRead32(p + 12)) {
        return fail(r, "ENVM: strength, turn or reserved field");
    }
    s->has_environment = true;
    return true;
}

static bool read_skeleton(Reader *r)
{
    Table t;
    NUHGOBJPC_s *m = r->model;
    if (!table(r, JNTS, &t)) {
        return false;
    }
    if (t.count < 1 || t.count > NUHGOBJPC_MAX_JOINTS) {
        return NuCorePCFail(r->error, "%s: %u joints: 1 to %u", r->where, t.count, NUHGOBJPC_MAX_JOINTS);
    }
    m->joint_count = t.count;
    m->joints = alloc(r, t.count, sizeof(*m->joints));
    if (!out_of_memory(r, m->joints, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUHGOBJPCJOINT_s *j = &m->joints[k];
        j->parent = NuCorePCRead32(p + 4);
        j->flags = NuCorePCRead32(p + 8);
        if (!text(r, NuCorePCRead32(p), "joint", k, &j->name)) {
            return false;
        }
        if (j->parent != NONE && j->parent >= k) {
            return NuCorePCFail(r->error, "%s: joint %u: parent %u is not before it", r->where, k, j->parent);
        }
        if ((j->flags & ~(uint32_t)NUHGOBJPC_JOINT_FLAGS) || NuCorePCRead32(p + 0xA8)) {
            return NuCorePCFail(r->error, "%s: joint %u: flags 0x%x, or reserved bytes not zero", r->where, k, j->flags);
        }
        if (!floats(r, p + 0x0C, j->pivot, 3, "joint", k) || !floats(r, p + 0x18, j->orient, 12, "joint", k) ||
            !floats(r, p + 0x48, j->bind, 12, "joint", k) || !floats(r, p + 0x78, j->inverse_bind, 12, "joint", k)) {
            return false;
        }
    }
    if (!unique(r, m->joints, m->joint_count, sizeof(*m->joints), "joint") || !table(r, LOCS, &t)) {
        return false;
    }
    m->locator_count = t.count;
    m->locators = alloc(r, t.count, sizeof(*m->locators));
    if (!out_of_memory(r, m->locators, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUHGOBJPCLOCATOR_s *l = &m->locators[k];
        l->joint = NuCorePCRead32(p + 4);
        if (!text(r, NuCorePCRead32(p), "locator", k, &l->name) || !ref(r, l->joint, m->joint_count, true, "locator", k) ||
            !floats(r, p + 8, l->matrix, 12, "locator", k)) {
            return false;
        }
    }
    if (!unique(r, m->locators, m->locator_count, sizeof(*m->locators), "locator") || !table(r, ROLE, &t)) {
        return false;
    }
    m->role_count = t.count;
    m->roles = alloc(r, t.count, sizeof(*m->roles));
    if (!out_of_memory(r, m->roles, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUHGOBJPCROLE_s *o = &m->roles[k];
        o->kind = p[0];
        o->slot = NuCorePCRead32(p + 4);
        o->target = NuCorePCRead32(p + 8);
        if (o->kind > NUHGOBJPC_ROLE_LOCATOR || p[1] || p[2] || p[3]) {
            return NuCorePCFail(r->error, "%s: role %u: kind %u unknown, or reserved bytes not zero", r->where, k, o->kind);
        }
        if (!ref(r, o->target, o->kind == NUHGOBJPC_ROLE_JOINT ? m->joint_count : m->locator_count, true, "role", k)) {
            return false;
        }
        for (uint32_t i = 0; i < k; i++) {
            if (m->roles[i].kind == o->kind && m->roles[i].slot == o->slot) {
                return NuCorePCFail(r->error, "%s: role %u: slot %u twice", r->where, k, o->slot);
            }
        }
    }
    return true;
}

static bool check_format(Reader *r, uint32_t k, const NUHGOBJPCFORMAT_s *f)
{
    bool have[NUHGOBJPC_USES] = { false };
    bool in_stream[3] = { false, false, false };
    for (uint32_t i = 0; i < f->element_count; i++) {
        const NUGSCNPCELEMENT_s *e = &f->elements[i];
        if (e->use >= NUHGOBJPC_USES || !uses[e->use].types) {
            return NuCorePCFail(r->error, "%s: format %u: use %u is not one a model has", r->where, k, e->use);
        }
        if (have[e->use]) {
            return NuCorePCFail(r->error, "%s: format %u: a use twice", r->where, k);
        }
        have[e->use] = true;
        if (e->type >= NUHGOBJPC_TYPES || !(uses[e->use].types >> e->type & 1) || e->stream != uses[e->use].stream ||
            e->offset % 4) {
            return NuCorePCFail(r->error, "%s: format %u: element (use %u, type %u, stream %u, offset %u): wrong "
                                          "stream, type or alignment", r->where, k, e->use, e->type, e->stream, e->offset);
        }
        if (e->offset > f->stride[e->stream] || type_size[e->type] > f->stride[e->stream] - e->offset) {
            return NuCorePCFail(r->error, "%s: format %u: element %u past the vertex", r->where, k, e->use);
        }
        in_stream[e->stream] = true;
        for (uint32_t o = 0; o < i; o++) {
            const NUGSCNPCELEMENT_s *x = &f->elements[o];
            if (x->stream == e->stream && x->offset < e->offset + type_size[e->type] &&
                e->offset < x->offset + type_size[x->type]) {
                return NuCorePCFail(r->error, "%s: format %u: elements of stream %u overlap", r->where, k, e->stream);
            }
        }
    }
    const NUGSCNPCELEMENT_s *pos = NuHGobjPCElement(f, NUGSCNPC_USE_POSITION);
    if (f->stride[0] != 12 || !pos || pos->offset) {
        return NuCorePCFail(r->error, "%s: format %u: the position is f32x3 at the start of stream 0, of 12 bytes",
                            r->where, k);
    }
    for (int s = 1; s < 3; s++) {
        if ((f->stride[s] != 0) != in_stream[s]) {
            return NuCorePCFail(r->error, "%s: format %u: stream %d has a stride and no element, or elements and no "
                                          "stride", r->where, k, s);
        }
    }
    if (f->stride[2] && !(have[NUHGOBJPC_USE_JOINTS] && have[NUHGOBJPC_USE_WEIGHTS])) {
        return NuCorePCFail(r->error, "%s: format %u: stream 2 without joints and weights", r->where, k);
    }
    if (have[NUHGOBJPC_USE_JOINTS2] != have[NUHGOBJPC_USE_WEIGHTS2]) {
        return NuCorePCFail(r->error, "%s: format %u: joints 2 and weights 2 come together", r->where, k);
    }
    if (have[NUHGOBJPC_USE_JOINTS2]) {
        if (r->influences < 8) {
            return fail(r, "the model has eight influences per vertex; this reader takes four");
        }
        r->model->eight_influences = true;
    }
    return true;
}

static bool read_formats(Reader *r)
{
    Table formats, elements;
    if (!table(r, VFMT, &formats) || !table(r, VELM, &elements)) {
        return false;
    }
    NUHGOBJPC_s *m = r->model;
    m->format_count = formats.count;
    m->formats = alloc(r, formats.count, sizeof(*m->formats));
    m->elements = alloc(r, elements.count, sizeof(*m->elements));
    if (!out_of_memory(r, m->formats, formats.count) || !out_of_memory(r, m->elements, elements.count)) {
        return false;
    }
    for (uint32_t k = 0; k < elements.count; k++) {
        const uint8_t *p = row_at(&elements, k);
        m->elements[k] = (NUGSCNPCELEMENT_s){ p[0], p[1], p[2], NuCorePCRead32(p + 4) };
        if (p[3] || p[2] > 2) {
            return NuCorePCFail(r->error, "%s: element %u: stream %u, or a reserved byte not zero", r->where, k, p[2]);
        }
    }
    for (uint32_t k = 0; k < formats.count; k++) {
        const uint8_t *p = row_at(&formats, k);
        NUHGOBJPCFORMAT_s *f = &m->formats[k];
        uint32_t first = NuCorePCRead32(p);
        f->element_count = NuCorePCRead32(p + 4);
        f->stride[0] = NuCorePCRead32(p + 8);
        f->stride[1] = NuCorePCRead32(p + 12);
        f->stride[2] = formats.row_size >= 20 ? NuCorePCRead32(p + 16) : 0; /* a scene's row: no stream 2 */
        if (!run(r, first, f->element_count, elements.count, "format", k)) {
            return false;
        }
        f->elements = m->elements + first;
        if (!check_format(r, k, f)) {
            return false;
        }
    }
    return true;
}

static uint32_t index_at(const NUHGOBJPCPART_s *p, uint32_t k)
{
    return p->index_size == 2 ? NuCorePCRead16(p->index + 2 * (size_t)k) : NuCorePCRead32(p->index + 4 * (size_t)k);
}

static bool check_influences(Reader *r, uint32_t n, const NUHGOBJPCPART_s *p)
{
    const NUHGOBJPC_s *m = r->model;
    for (uint32_t v = 0; v < p->vertices; v++) {
        uint32_t joints[8];
        float weights[8];
        uint32_t count = NuHGobjPCInfluences(m, p, v, joints, weights);
        for (uint32_t i = 0; i < count; i++) {
            if (joints[i] >= m->joint_count || !isfinite(weights[i]) || weights[i] < 0 ||
                (weights[i] == 0 && joints[i])) {
                return NuCorePCFail(r->error, "%s: part %u vertex %u: joint %u with weight %g", r->where, n, v,
                                    joints[i], (double)weights[i]);
            }
        }
    }
    const NUHGOBJPCFORMAT_s *f = &m->formats[p->format];
    const NUGSCNPCELEMENT_s *e = NuHGobjPCElement(f, NUHGOBJPC_USE_NORMAL_JOINT);
    for (uint32_t v = 0; e && v < p->vertices; v++) {
        const uint8_t *q = p->stream[2] + (size_t)v * f->stride[2] + e->offset;
        bool wide = e->type == NUHGOBJPC_U16X4;
        uint32_t rest = wide ? NuCorePCRead16(q + 2) | NuCorePCRead16(q + 4) | NuCorePCRead16(q + 6) : q[1] | q[2] | q[3];
        if ((wide ? NuCorePCRead16(q) : q[0]) >= m->joint_count || rest) {
            return NuCorePCFail(r->error, "%s: part %u vertex %u: its normal joint", r->where, n, v);
        }
    }
    return true;
}

static bool read_parts(Reader *r)
{
    Table t;
    if (!table(r, PART, &t)) {
        return false;
    }
    NUHGOBJPC_s *m = r->model;
    m->part_count = t.count;
    m->parts = alloc(r, t.count, sizeof(*m->parts));
    if (!out_of_memory(r, m->parts, t.count)) {
        return false;
    }
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_at(&t, k);
        NUHGOBJPCPART_s *x = &m->parts[k];
        x->layer = NuCorePCRead32(p);
        x->material = NuCorePCRead32(p + 4);
        x->format = NuCorePCRead32(p + 8);
        x->vertices = NuCorePCRead32(p + 0x0C);
        x->indices = NuCorePCRead32(p + 0x10);
        x->joint = NuCorePCRead32(p + 0x24);
        x->index_size = p[0x28];
        x->flags = p[0x29];
        uint32_t at[3] = { NuCorePCRead32(p + 0x14), NuCorePCRead32(p + 0x18), NuCorePCRead32(p + 0x1C) };
        if (!ref(r, x->material, m->material_count, false, "part's material", k) ||
            !ref(r, x->format, m->format_count, false, "part's format", k) ||
            !ref(r, x->joint, m->joint_count, true, "part's joint", k) || !floats(r, p + 0x2C, x->box, 6, "part", k)) {
            return false;
        }
        if ((x->index_size != 2 && x->index_size != 4) || (x->flags & ~NUHGOBJPC_PART_FLAGS) || x->indices % 3 ||
            NuCorePCRead16(p + 0x2A) || NuCorePCRead32(p + 0x44)) {
            return NuCorePCFail(r->error, "%s: part %u: index size %u, flags 0x%x, %u indices (whole triangles), or "
                                          "reserved bytes not zero", r->where, k, x->index_size, x->flags, x->indices);
        }
        const NUHGOBJPCFORMAT_s *f = &m->formats[x->format];
        for (int s = 0; s < 3; s++) {
            if ((at[s] == NONE) != (f->stride[s] == 0)) {
                return NuCorePCFail(r->error, "%s: part %u: stream %d and its format disagree on whether it is there",
                                    r->where, k, s);
            }
            if (at[s] != NONE &&
                !piece(r, VBUF, at[s], (uint64_t)x->vertices * f->stride[s], "part's vertices", k, &x->stream[s])) {
                return false;
            }
        }
        if ((x->joint == NONE) != (x->stream[2] != NULL)) {
            return NuCorePCFail(r->error, "%s: part %u: a part is rigid on a joint or skinned, one of the two",
                                r->where, k);
        }
        if (!piece(r, IBUF, NuCorePCRead32(p + 0x20), (uint64_t)x->indices * x->index_size, "part's indices", k,
                   &x->index)) {
            return false;
        }
        for (uint32_t i = 0; i < x->indices; i++) {
            if (index_at(x, i) >= x->vertices) {
                return NuCorePCFail(r->error, "%s: part %u: an index past its %u vertices", r->where, k, x->vertices);
            }
        }
        for (uint32_t i = 0; i < x->vertices * 3; i++) {
            if (!isfinite(NuCorePCReadF32(x->stream[0] + 4 * (size_t)i))) {
                return NuCorePCFail(r->error, "%s: part %u: a position that is not finite", r->where, k);
            }
        }
        if (x->stream[2] && !check_influences(r, k, x)) {
            return false;
        }
    }
    return true;
}

static bool read_layers(Reader *r)
{
    Table layers, shapes, ranges, deltas;
    if (!table(r, LAYR, &layers) || !table(r, SHAP, &shapes) || !table(r, SHPR, &ranges) || !table(r, SHPD, &deltas)) {
        return false;
    }
    NUHGOBJPC_s *m = r->model;
    if (!layers.count) {
        return fail(r, "a model has at least one layer");
    }
    m->layer_count = layers.count;
    m->shape_count = shapes.count;
    m->delta_count = deltas.count;
    m->layers = alloc(r, layers.count, sizeof(*m->layers));
    m->shapes = alloc(r, shapes.count, sizeof(*m->shapes));
    m->ranges = alloc(r, ranges.count, sizeof(*m->ranges));
    m->deltas = alloc(r, deltas.count, sizeof(*m->deltas));
    size_t most = layers.count > shapes.count ? layers.count : shapes.count;
    most = most > ranges.count ? most : ranges.count;
    Run *runs = malloc((most + 1) * sizeof(*runs));
    bool *named = calloc((size_t)m->part_count + 1, 1); /* parts a SHPR row names */
    bool ok = runs && named && out_of_memory(r, m->layers, layers.count) && out_of_memory(r, m->shapes, shapes.count) &&
              out_of_memory(r, m->ranges, ranges.count) && out_of_memory(r, m->deltas, deltas.count);
    if (!runs || !named) {
        ok = fail(r, "out of memory");
    }
    for (uint32_t k = 0; k < deltas.count && ok; k++) {
        const uint8_t *p = row_at(&deltas, k);
        NUHGOBJPCDELTA_s *d = &m->deltas[k];
        d->vertex = NuCorePCRead32(p);
        ok = floats(r, p + 4, d->position, 3, "delta", k) && floats(r, p + 16, d->normal, 3, "delta", k);
        if (ok && !(d->position[0] || d->position[1] || d->position[2] || d->normal[0] || d->normal[1] || d->normal[2])) {
            ok = NuCorePCFail(r->error, "%s: delta %u: a delta of all zeros", r->where, k);
        }
    }
    for (uint32_t k = 0; k < ranges.count && ok; k++) {
        const uint8_t *p = row_at(&ranges, k);
        NUHGOBJPCRANGE_s *g = &m->ranges[k];
        uint32_t first = NuCorePCRead32(p + 4);
        g->part = NuCorePCRead32(p);
        g->delta_count = NuCorePCRead32(p + 8);
        ok = ref(r, g->part, m->part_count, false, "shape range", k) &&
             run(r, first, g->delta_count, deltas.count, "shape range", k);
        if (!ok) {
            break;
        }
        g->deltas = m->deltas + first;
        runs[k] = (Run){ first, g->delta_count };
        named[g->part] = true;
        const NUHGOBJPCPART_s *part = &m->parts[g->part];
        for (uint32_t i = 0; i < g->delta_count && ok; i++) {
            if (g->deltas[i].vertex >= part->vertices || (i && g->deltas[i].vertex <= g->deltas[i - 1].vertex)) {
                ok = NuCorePCFail(r->error, "%s: shape range %u: delta for vertex %u out of order or past the part",
                                  r->where, k, g->deltas[i].vertex);
            }
        }
    }
    ok = ok && cover(r, runs, ranges.count, deltas.count, "SHPD rows");
    for (uint32_t k = 0; k < shapes.count && ok; k++) {
        const uint8_t *p = row_at(&shapes, k);
        NUHGOBJPCSHAPE_s *s = &m->shapes[k];
        uint32_t first = NuCorePCRead32(p + 8);
        s->layer = NuCorePCRead32(p + 4);
        s->range_count = NuCorePCRead32(p + 12);
        ok = text(r, NuCorePCRead32(p), "shape", k, &s->name) && ref(r, s->layer, layers.count, false, "shape", k) &&
             run(r, first, s->range_count, ranges.count, "shape", k);
        if (!ok) {
            break;
        }
        if (!s->name || !s->name[0]) {
            ok = NuCorePCFail(r->error, "%s: shape %u has no name", r->where, k);
        }
        s->ranges = m->ranges + first;
        runs[k] = (Run){ first, s->range_count };
        for (uint32_t i = 0; i < s->range_count && ok; i++) {
            for (uint32_t o = 0; o < i && ok; o++) {
                if (s->ranges[o].part == s->ranges[i].part) {
                    ok = NuCorePCFail(r->error, "%s: shape %u names part %u twice", r->where, k, s->ranges[i].part);
                }
            }
        }
    }
    ok = ok && cover(r, runs, shapes.count, ranges.count, "SHPR rows");
    for (uint32_t k = 0; k < layers.count && ok; k++) {
        const uint8_t *p = row_at(&layers, k);
        NUHGOBJPCLAYER_s *l = &m->layers[k];
        l->first_part = NuCorePCRead32(p + 4);
        l->parts = NuCorePCRead32(p + 8);
        l->first_shape = NuCorePCRead32(p + 12);
        l->shapes = NuCorePCRead32(p + 16);
        ok = text(r, NuCorePCRead32(p), "layer", k, &l->name) && run(r, l->first_part, l->parts, m->part_count, "layer", k);
        if (ok && (l->first_shape == NONE) != (l->shapes == 0)) {
            ok = NuCorePCFail(r->error, "%s: layer %u: first shape and shape count disagree", r->where, k);
        }
        ok = ok && (!l->shapes || run(r, l->first_shape, l->shapes, shapes.count, "layer's shapes", k));
        for (uint32_t i = 0; ok && i < l->parts; i++) {
            if (m->parts[l->first_part + i].layer != k) {
                ok = NuCorePCFail(r->error, "%s: part %u: in layer %u's rows but says layer %u", r->where,
                                  l->first_part + i, k, m->parts[l->first_part + i].layer);
            }
        }
        for (uint32_t i = 0; ok && i < l->shapes; i++) {
            const NUHGOBJPCSHAPE_s *s = &m->shapes[l->first_shape + i];
            if (s->layer != k) {
                ok = NuCorePCFail(r->error, "%s: shape %u: in layer %u's rows but says layer %u", r->where,
                                  l->first_shape + i, k, s->layer);
            }
            for (uint32_t o = 0; ok && o < i; o++) {
                if (strcmp(m->shapes[l->first_shape + o].name, s->name) == 0) {
                    ok = NuCorePCFail(r->error, "%s: layer %u: shape %s twice", r->where, k, s->name);
                }
            }
            for (uint32_t g = 0; ok && g < s->range_count; g++) {
                if (s->ranges[g].part < l->first_part || s->ranges[g].part - l->first_part >= l->parts) {
                    ok = NuCorePCFail(r->error, "%s: shape %u: part %u is not of its layer", r->where,
                                      l->first_shape + i, s->ranges[g].part);
                }
            }
        }
        runs[k] = (Run){ l->first_part, l->parts };
    }
    ok = ok && cover(r, runs, layers.count, m->part_count, "PART rows");
    for (uint32_t k = 0; k < layers.count && ok; k++) {
        runs[k] = (Run){ m->layers[k].shapes ? m->layers[k].first_shape : 0, m->layers[k].shapes };
    }
    ok = ok && cover(r, runs, layers.count, shapes.count, "SHAP rows");
    for (uint32_t k = 0; k < m->part_count && ok; k++) {
        if (named[k] != ((m->parts[k].flags & NUHGOBJPC_PART_SHAPES) != 0) || (named[k] && !m->parts[k].stream[2])) {
            ok = NuCorePCFail(r->error, "%s: part %u: the 'has shapes' flag and the shapes disagree", r->where, k);
        }
    }
    free(runs);
    free(named);
    return ok && unique(r, m->layers, m->layer_count, sizeof(*m->layers), "layer");
}

static bool read_proxies(Reader *r)
{
    Table proxies, meshes, verts;
    if (!table(r, PRXY, &proxies) || !table(r, PRXM, &meshes) || !table(r, PRXV, &verts)) {
        return false;
    }
    NUHGOBJPC_s *m = r->model;
    m->proxy_count = proxies.count;
    m->proxies = alloc(r, proxies.count, sizeof(*m->proxies));
    m->proxy_vertices = alloc(r, verts.count, sizeof(*m->proxy_vertices));
    if (!out_of_memory(r, m->proxies, proxies.count) || !out_of_memory(r, m->proxy_vertices, verts.count)) {
        return false;
    }
    for (uint32_t k = 0; k < verts.count; k++) {
        const uint8_t *p = row_at(&verts, k);
        m->proxy_vertices[k].count = NuCorePCRead32(p + 12);
        if (!floats(r, p, m->proxy_vertices[k].v, 3, "proxy vertex", k)) {
            return false;
        }
    }
    Run *runs = malloc(((size_t)meshes.count * 2 + 1) * sizeof(*runs));
    bool *used = calloc((size_t)meshes.count + 1, 1);
    bool ok = runs && used ? true : fail(r, "out of memory");
    for (uint32_t k = 0; k < meshes.count && ok; k++) {
        const uint8_t *p = row_at(&meshes, k);
        runs[2 * k] = (Run){ NuCorePCRead32(p), NuCorePCRead32(p + 4) };
        runs[2 * k + 1] = (Run){ NuCorePCRead32(p + 8), NuCorePCRead32(p + 12) };
        ok = run(r, runs[2 * k].first, runs[2 * k].count, verts.count, "proxy mesh", k) &&
             run(r, runs[2 * k + 1].first, runs[2 * k + 1].count, verts.count, "proxy mesh", k);
    }
    uint32_t meshes_used = 0;
    for (uint32_t k = 0; k < proxies.count && ok; k++) {
        const uint8_t *p = row_at(&proxies, k);
        NUHGOBJPCPROXY_s *x = &m->proxies[k];
        x->kind = p[0];
        x->uses = p[1];
        x->flags = NuCorePCRead16(p + 2);
        x->joint = NuCorePCRead32(p + 4);
        uint32_t mesh = NuCorePCRead32(p + 0x38);
        ok = ref(r, x->joint, m->joint_count, false, "proxy", k) && floats(r, p + 0x08, x->centre, 3, "proxy", k) &&
             floats(r, p + 0x14, x->x, 3, "proxy", k) && floats(r, p + 0x20, x->y, 3, "proxy", k) &&
             floats(r, p + 0x2C, x->z, 3, "proxy", k);
        if (!ok) {
            break;
        }
        if (x->kind > NUHGOBJPC_MESH || (x->uses & ~7) || NuCorePCRead32(p + 0x3C) ||
            (x->flags & ~(x->kind == NUHGOBJPC_CYLINDER ? NUHGOBJPC_PROXY_ROUND_CAPS : 0))) {
            ok = NuCorePCFail(r->error, "%s: proxy %u: kind %u, uses 0x%x or flags 0x%x", r->where, k, x->kind, x->uses,
                              x->flags);
        } else if ((x->kind == NUHGOBJPC_MESH) != (mesh != NONE)) {
            ok = NuCorePCFail(r->error, "%s: proxy %u: a mesh for kind 3 and only for it", r->where, k);
        } else if (mesh != NONE) {
            if (mesh >= meshes.count || used[mesh]) {
                ok = NuCorePCFail(r->error, "%s: proxy %u: mesh %u outside PRXM or used twice", r->where, k, mesh);
                break;
            }
            used[mesh] = true;
            meshes_used++;
            const uint8_t *q = row_at(&meshes, mesh);
            x->vertices = m->proxy_vertices + NuCorePCRead32(q);
            x->vertex_count = NuCorePCRead32(q + 4);
            x->faces = m->proxy_vertices + NuCorePCRead32(q + 8);
            x->face_count = NuCorePCRead32(q + 12);
        }
    }
    if (ok && meshes_used != meshes.count) {
        ok = fail(r, "PRXM: a mesh no proxy uses");
    }
    ok = ok && cover(r, runs, meshes.count * 2, verts.count, "PRXV rows");
    free(runs);
    free(used);
    return ok;
}

static bool read_texanims(Reader *r)
{
    Table anims, frames;
    if (!table(r, TXAN, &anims) || !table(r, TXAF, &frames)) {
        return false;
    }
    NUHGOBJPC_s *m = r->model;
    m->texanim_count = anims.count;
    m->texanims = alloc(r, anims.count, sizeof(*m->texanims));
    m->frame_textures = alloc(r, frames.count, sizeof(*m->frame_textures));
    Run *runs = malloc(((size_t)anims.count + 1) * sizeof(*runs));
    bool ok = runs ? out_of_memory(r, m->texanims, anims.count) && out_of_memory(r, m->frame_textures, frames.count)
                   : fail(r, "out of memory");
    for (uint32_t k = 0; k < frames.count && ok; k++) {
        m->frame_textures[k] = NuCorePCRead32(row_at(&frames, k));
        ok = ref(r, m->frame_textures[k], m->texture_count, false, "texanim frame", k);
    }
    for (uint32_t k = 0; k < anims.count && ok; k++) {
        const uint8_t *p = row_at(&anims, k);
        NUHGOBJPCTEXANIM_s *a = &m->texanims[k];
        uint32_t first = NuCorePCRead32(p + 12);
        a->material = NuCorePCRead32(p + 8);
        a->frame_count = NuCorePCRead32(p + 16);
        ok = text(r, NuCorePCRead32(p), "texanim", k, &a->script) && text(r, NuCorePCRead32(p + 4), "texanim", k, &a->name) &&
             ref(r, a->material, m->material_count, false, "texanim", k) &&
             run(r, first, a->frame_count, frames.count, "texanim", k);
        a->frames = m->frame_textures + first;
        runs[k] = (Run){ first, a->frame_count };
    }
    ok = ok && cover(r, runs, anims.count, frames.count, "TXAF rows");
    free(runs);
    return ok;
}

NUHGOBJPC_s *NuHGobjPCLoad(const void *bytes, size_t size, const char *where, int influences, NUCOREPCERROR_s *error)
{
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    NUHGOBJPC_s *model = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(*model)) : NULL;
    uint8_t *copy = model && size ? NuCorePCArenaAlloc(arena, size, 1) : NULL;
    if (!copy) {
        NuCorePCFail(error, "%s: out of memory", where);
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    memcpy(copy, bytes, size);
    model->arena = arena;
    Reader r = { .bytes = copy, .size = size, .where = where, .error = error, .influences = influences, .model = model };
    uint32_t count = 0;
    bool ok = read_header(&r, &count) && read_blocks(&r, count) && read_info(&r) && read_textures(&r) &&
              read_materials(&r) && read_skeleton(&r) && read_formats(&r) && read_parts(&r) && read_layers(&r) &&
              read_proxies(&r) && read_texanims(&r) && read_environment(&r) && check_pieces(&r);
    for (int id = 0; id < BLOCK_IDS; id++) {
        free(r.pieces[id]);
    }
    if (!ok) {
        NuCorePCArenaDestroy(arena);
        return NULL;
    }
    return model;
}

void NuHGobjPCFree(NUHGOBJPC_s *model)
{
    if (model) {
        NuCorePCArenaDestroy(model->arena);
    }
}
