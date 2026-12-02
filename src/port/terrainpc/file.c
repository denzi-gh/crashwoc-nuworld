/* NOME_PC.TER read into a NUTERRPC_s (docs/ter-pc-spec.md, paragraphs 3 and 4), with every check the specification
   asks: the container, the tables, the references, the pairs, the groups, nothing left over. The editor's
   ter_format.py does the same in Python. */
#include <stdlib.h>

#include "port/terrainpc/nuterrpc.h"

#define HEADER_SIZE 32u
#define BLOCK_ROW 16u
#define TABLE_HEAD 8u
#define ALIGN 16u
#define HAS_CRC 0x1u
#define MUST_UNDERSTAND 0x1u

/* The blocks of version 1.0, their row sizes and whether a file must have them. */
typedef enum BlockId { STRS, VERT, TRIS, MESH, PIEC, SURF, LAYR, WALL, WPTS, NORM, GRPS, BLOCK_IDS } BlockId;

static const struct {
    char id[5];
    uint32_t row;
    bool must;
} known[BLOCK_IDS] = {
    [STRS] = { "STRS", 0, true },  [VERT] = { "VERT", 12, true }, [TRIS] = { "TRIS", 10, true },
    [MESH] = { "MESH", 24, true }, [PIEC] = { "PIEC", 80, true }, [SURF] = { "SURF", 4, true },
    [LAYR] = { "LAYR", 4, false }, [WALL] = { "WALL", 12, false }, [WPTS] = { "WPTS", 8, false },
    [NORM] = { "NORM", 12, false }, [GRPS] = { "GRPS", 2, false },
};

typedef struct Block {
    const uint8_t *data;
    uint32_t size;
    bool present;
} Block;

/* A table block: its rows, each row_size bytes, of which the reader takes the first known[].row. */
typedef struct Table {
    const uint8_t *rows;
    uint32_t count, row_size;
} Table;

typedef struct Reader {
    const uint8_t *bytes;
    size_t size;
    const char *where;
    NUCOREPCERROR_s *error;
    Block blocks[BLOCK_IDS];
    NUTERRPC_s *terr;
} Reader;

static bool fail(Reader *r, const char *what)
{
    return NuCorePCFail(r->error, "%s: %s", r->where, what);
}

bool NuTerrPCIsFile(const void *bytes, size_t size)
{
    return size >= 4 && memcmp(bytes, "TERP", 4) == 0;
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
    if (r->size < HEADER_SIZE || !NuTerrPCIsFile(p, r->size)) {
        return fail(r, "not a NOME_PC.TER (no TERP signature)");
    }
    uint16_t major = NuCorePCRead16(p + 4), minor = NuCorePCRead16(p + 6);
    uint32_t flags = NuCorePCRead32(p + 12), size = NuCorePCRead32(p + 16), crc = NuCorePCRead32(p + 20);
    if (major != NUTERRPC_MAJOR) {
        return NuCorePCFail(r->error, "%s: version %u.%u, this reader knows %u.x", r->where, major, minor,
                            NUTERRPC_MAJOR);
    }
    if (size != r->size) {
        return NuCorePCFail(r->error, "%s: the header says %u bytes, the file has %zu", r->where, size, r->size);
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
    r->terr->minor = minor;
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

/* Every block inside the file, aligned, apart from the others and from the header and its table. */
static bool read_blocks(Reader *r, uint32_t count)
{
    uint64_t table_end = HEADER_SIZE + (uint64_t)BLOCK_ROW * count;
    if (table_end > r->size) {
        return fail(r, "block table outside the file");
    }
    for (uint32_t k = 0; k < count; k++) {
        const uint8_t *row = r->bytes + HEADER_SIZE + BLOCK_ROW * k;
        uint32_t flags = NuCorePCRead32(row + 4), off = NuCorePCRead32(row + 8), size = NuCorePCRead32(row + 12);
        char id[5] = { (char)row[0], (char)row[1], (char)row[2], (char)row[3], 0 };
        if (off % ALIGN || off < table_end || (uint64_t)off + size > r->size) {
            return NuCorePCFail(r->error, "%s: block %s at 0x%x: outside the file or not aligned to 16", r->where,
                                id, off);
        }
        for (uint32_t j = 0; j < k; j++) {
            const uint8_t *other = r->bytes + HEADER_SIZE + BLOCK_ROW * j;
            uint32_t o_off = NuCorePCRead32(other + 8), o_size = NuCorePCRead32(other + 12);
            if (memcmp(other, row, 4) == 0) {
                return NuCorePCFail(r->error, "%s: block %s twice", r->where, id);
            }
            if (off < (uint64_t)o_off + o_size && o_off < (uint64_t)off + size) {
                return NuCorePCFail(r->error, "%s: block %s at 0x%x overlaps another", r->where, id, off);
            }
        }
        int index = block_index(row);
        if (index < 0) {
            if (flags & MUST_UNDERSTAND) {
                return NuCorePCFail(r->error, "%s: block %s must be understood and this reader does not know it",
                                    r->where, id);
            }
            continue;
        }
        r->blocks[index] = (Block){ r->bytes + off, size, true };
    }
    for (int i = 0; i < BLOCK_IDS; i++) {
        if (known[i].must && !r->blocks[i].present) {
            return NuCorePCFail(r->error, "%s: block %s is missing", r->where, known[i].id);
        }
    }
    return true;
}

static bool table_of(Reader *r, BlockId id, Table *t)
{
    *t = (Table){ NULL, 0, known[id].row };
    const Block *b = &r->blocks[id];
    if (!b->present) {
        return true;
    }
    if (b->size < TABLE_HEAD) {
        return NuCorePCFail(r->error, "%s: %s: no table head", r->where, known[id].id);
    }
    t->count = NuCorePCRead32(b->data);
    t->row_size = NuCorePCRead32(b->data + 4);
    t->rows = b->data + TABLE_HEAD;
    if (t->row_size < known[id].row) {
        return NuCorePCFail(r->error, "%s: %s: rows of %u bytes, at least %u expected", r->where, known[id].id,
                            t->row_size, known[id].row);
    }
    if ((uint64_t)t->count * t->row_size > b->size - TABLE_HEAD) {
        return NuCorePCFail(r->error, "%s: %s: %u rows do not fit", r->where, known[id].id, t->count);
    }
    return true;
}

static const uint8_t *row_of(const Table *t, uint32_t k)
{
    return t->rows + (size_t)t->row_size * k;
}

/* A string of STRS: NULL for NUTERRPC_NONE; false when it is outside the block or not closed. */
static bool string_at(Reader *r, uint32_t ref, const char **out, const char *what)
{
    *out = NULL;
    if (ref == NUTERRPC_NONE) {
        return true;
    }
    const Block *s = &r->blocks[STRS];
    const uint8_t *end = ref < s->size ? memchr(s->data + ref, 0, s->size - ref) : NULL;
    if (!end) {
        return NuCorePCFail(r->error, "%s: %s: string 0x%x outside STRS", r->where, what, ref);
    }
    *out = (const char *)s->data + ref;
    return true;
}

/* --- The tables --------------------------------------------------------------------------------------------------- */

static void *take(Reader *r, uint32_t count, size_t size)
{
    return NuCorePCArenaAlloc(r->terr->arena, count ? count : 1, size);
}

static bool read_vertices(Reader *r)
{
    Table t;
    NUTERRPC_s *terr = r->terr;
    if (!table_of(r, VERT, &t) || !(terr->vertices = take(r, t.count, sizeof(*terr->vertices)))) {
        return false;
    }
    terr->vertex_count = t.count;
    for (uint32_t k = 0; k < t.count; k++) {
        for (int c = 0; c < 3; c++) {
            terr->vertices[k][c] = NuCorePCReadF32(row_of(&t, k) + 4 * c);
        }
    }
    return true;
}

static bool read_triangles(Reader *r)
{
    Table t;
    NUTERRPC_s *terr = r->terr;
    if (!table_of(r, TRIS, &t) || !(terr->triangles = take(r, t.count, sizeof(*terr->triangles)))) {
        return false;
    }
    terr->triangle_count = t.count;
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_of(&t, k);
        NUTERRPCTRIANGLE_s *tri = &terr->triangles[k];
        for (int c = 0; c < 3; c++) {
            tri->v[c] = NuCorePCRead16(p + 2 * c);
        }
        tri->surface = NuCorePCRead16(p + 6);
        tri->layer = p[8];
        tri->flags = p[9];
    }
    return true;
}

static bool read_meshes(Reader *r)
{
    Table t;
    NUTERRPC_s *terr = r->terr;
    if (!table_of(r, MESH, &t) || !(terr->meshes = take(r, t.count, sizeof(*terr->meshes)))) {
        return false;
    }
    terr->mesh_count = t.count;
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_of(&t, k);
        NUTERRPCMESH_s *m = &terr->meshes[k];
        if (!string_at(r, NuCorePCRead32(p), &m->name, "MESH")) {
            return false;
        }
        m->first_vertex = NuCorePCRead32(p + 4);
        m->vertices = NuCorePCRead32(p + 8);
        m->first_triangle = NuCorePCRead32(p + 12);
        m->triangles = NuCorePCRead32(p + 16);
        m->first_group = NuCorePCRead32(p + 20);
    }
    return true;
}

static bool read_pieces(Reader *r)
{
    Table t;
    NUTERRPC_s *terr = r->terr;
    if (!table_of(r, PIEC, &t) || !(terr->pieces = take(r, t.count, sizeof(*terr->pieces)))) {
        return false;
    }
    terr->piece_count = t.count;
    for (uint32_t k = 0; k < t.count; k++) {
        const uint8_t *p = row_of(&t, k);
        NUTERRPCPIECE_s *piece = &terr->pieces[k];
        if (!string_at(r, NuCorePCRead32(p), &piece->name, "PIEC") ||
            !string_at(r, NuCorePCRead32(p + 12), &piece->special, "PIEC")) {
            return false;
        }
        piece->kind = NuCorePCRead16(p + 4);
        piece->flags = NuCorePCRead16(p + 6);
        piece->mesh = NuCorePCRead32(p + 8);
        for (int c = 0; c < 16; c++) {
            piece->matrix[c] = NuCorePCReadF32(p + 16 + 4 * c);
        }
    }
    return true;
}

static bool read_names(Reader *r, BlockId id, const char ***out, uint32_t *count)
{
    Table t;
    if (!table_of(r, id, &t) || !(*out = take(r, t.count, sizeof(**out)))) {
        return false;
    }
    *count = t.count;
    for (uint32_t k = 0; k < t.count; k++) {
        if (!string_at(r, NuCorePCRead32(row_of(&t, k)), &(*out)[k], known[id].id)) {
            return false;
        }
        if (!(*out)[k] || !(*out)[k][0]) {
            return NuCorePCFail(r->error, "%s: %s: row %u has no name", r->where, known[id].id, k);
        }
        for (uint32_t j = 0; j < k; j++) {
            if (strcmp((*out)[j], (*out)[k]) == 0) {
                return NuCorePCFail(r->error, "%s: %s: '%s' appears twice", r->where, known[id].id, (*out)[k]);
            }
        }
    }
    return true;
}

static bool read_walls(Reader *r)
{
    Table walls, points;
    NUTERRPC_s *terr = r->terr;
    if (!table_of(r, WALL, &walls) || !table_of(r, WPTS, &points) ||
        !(terr->walls = take(r, walls.count, sizeof(*terr->walls))) ||
        !(terr->wall_points = take(r, points.count, sizeof(*terr->wall_points)))) {
        return false;
    }
    terr->wall_count = walls.count;
    terr->wall_point_count = points.count;
    for (uint32_t k = 0; k < walls.count; k++) {
        const uint8_t *p = row_of(&walls, k);
        NUTERRPCWALL_s *w = &terr->walls[k];
        if (!string_at(r, NuCorePCRead32(p), &w->name, "WALL")) {
            return false;
        }
        w->first_point = NuCorePCRead32(p + 4);
        w->points = NuCorePCRead32(p + 8);
    }
    for (uint32_t k = 0; k < points.count; k++) {
        terr->wall_points[k][0] = NuCorePCReadF32(row_of(&points, k));
        terr->wall_points[k][1] = NuCorePCReadF32(row_of(&points, k) + 4);
    }
    return true;
}

static bool read_parity(Reader *r)
{
    Table normals, groups;
    NUTERRPC_s *terr = r->terr;
    if (!table_of(r, NORM, &normals) || !table_of(r, GRPS, &groups)) {
        return false;
    }
    if (r->blocks[NORM].present) {
        if (normals.count != terr->triangle_count) {
            return NuCorePCFail(r->error, "%s: NORM has %u normals for %u triangles", r->where, normals.count,
                                terr->triangle_count);
        }
        if (!(terr->normals = take(r, normals.count, sizeof(*terr->normals)))) {
            return fail(r, "out of memory");
        }
        for (uint32_t k = 0; k < normals.count; k++) {
            for (int c = 0; c < 3; c++) {
                terr->normals[k][c] = NuCorePCReadF32(row_of(&normals, k) + 4 * c);
            }
        }
    }
    if (r->blocks[GRPS].present) {
        if (!(terr->groups = take(r, groups.count, sizeof(*terr->groups)))) {
            return fail(r, "out of memory");
        }
        terr->group_count = groups.count;
        for (uint32_t k = 0; k < groups.count; k++) {
            terr->groups[k] = NuCorePCRead16(row_of(&groups, k));
            if (!terr->groups[k]) {
                return fail(r, "GRPS: a group with no records");
            }
        }
    }
    return true;
}

/* --- What the tables must say -------------------------------------------------------------------------------------- */

static bool check_triangle(Reader *r, const NUTERRPCMESH_s *m, uint32_t k)
{
    const NUTERRPC_s *terr = r->terr;
    const NUTERRPCTRIANGLE_s *tri = &terr->triangles[k];
    if (tri->v[0] >= m->vertices || tri->v[1] >= m->vertices || tri->v[2] >= m->vertices) {
        return NuCorePCFail(r->error, "%s: mesh '%s': triangle %u uses a vertex outside the mesh", r->where,
                            m->name, k);
    }
    if (tri->surface >= terr->surface_count || tri->layer > terr->layer_count ||
        (tri->flags & ~(NUTERRPC_TRI_CRUSH | NUTERRPC_TRI_PAIR))) {
        return NuCorePCFail(r->error, "%s: mesh '%s': triangle %u has a surface, layer or flag that does not exist",
                            r->where, m->name, k);
    }
    return true;
}

/* The second of a pair is (d, c, b) when the first is (a, b, c), with the same surface, layer and flags. */
static bool check_pair(Reader *r, const NUTERRPCMESH_s *m, uint32_t first)
{
    const NUTERRPCTRIANGLE_s *a = &r->terr->triangles[first], *b = a + 1;
    if (first + 1 >= m->first_triangle + m->triangles) {
        return NuCorePCFail(r->error, "%s: mesh '%s': triangle %u pairs with a triangle outside the mesh", r->where,
                            m->name, first);
    }
    if (b->v[1] != a->v[2] || b->v[2] != a->v[1] || b->surface != a->surface || b->layer != a->layer ||
        b->flags != (a->flags & ~NUTERRPC_TRI_PAIR)) {
        return NuCorePCFail(r->error, "%s: mesh '%s': triangles %u and %u are not a pair", r->where, m->name, first,
                            first + 1);
    }
    return true;
}

static bool mesh_records(Reader *r, NUTERRPCMESH_s *m)
{
    if (!(m->records = take(r, m->triangles, sizeof(*m->records)))) {
        return fail(r, "out of memory");
    }
    for (uint32_t k = m->first_triangle; k < m->first_triangle + m->triangles; k++) {
        if (!check_triangle(r, m, k)) {
            return false;
        }
    }
    for (uint32_t k = 0; k < m->triangles;) {
        uint32_t first = m->first_triangle + k;
        m->records[m->record_count++] = k;
        if (r->terr->triangles[first].flags & NUTERRPC_TRI_PAIR) {
            if (!check_pair(r, m, first)) {
                return false;
            }
            k += 2;
        } else {
            k += 1;
        }
    }
    return true;
}

static bool mesh_groups(Reader *r, NUTERRPCMESH_s *m)
{
    const NUTERRPC_s *terr = r->terr;
    if (m->first_group == NUTERRPC_NONE) {
        m->group_count = (m->record_count + NUTERRPC_GROUP_DEFAULT - 1) / NUTERRPC_GROUP_DEFAULT;
        if (!(m->group_sizes = take(r, m->group_count, sizeof(*m->group_sizes)))) {
            return fail(r, "out of memory");
        }
        for (uint32_t g = 0, left = m->record_count; g < m->group_count; g++, left -= NUTERRPC_GROUP_DEFAULT) {
            m->group_sizes[g] = left < NUTERRPC_GROUP_DEFAULT ? left : NUTERRPC_GROUP_DEFAULT;
        }
        return true;
    }
    uint32_t total = 0, k = m->first_group;
    while (total < m->record_count && k < terr->group_count) {
        total += terr->groups[k++];
    }
    if (total != m->record_count) {
        return NuCorePCFail(r->error, "%s: mesh '%s': its groups hold %u records, it has %u", r->where, m->name, total,
                            m->record_count);
    }
    m->group_count = k - m->first_group;
    if (!(m->group_sizes = take(r, m->group_count, sizeof(*m->group_sizes)))) {
        return fail(r, "out of memory");
    }
    for (uint32_t g = 0; g < m->group_count; g++) {
        m->group_sizes[g] = terr->groups[m->first_group + g];
    }
    return true;
}

static bool check_meshes(Reader *r)
{
    const NUTERRPC_s *terr = r->terr;
    for (uint32_t k = 0; k < terr->mesh_count; k++) {
        NUTERRPCMESH_s *m = &terr->meshes[k];
        if ((uint64_t)m->first_vertex + m->vertices > terr->vertex_count ||
            (uint64_t)m->first_triangle + m->triangles > terr->triangle_count) {
            return NuCorePCFail(r->error, "%s: mesh '%s': vertices or triangles outside VERT/TRIS", r->where,
                                m->name);
        }
        if (m->vertices > NUTERRPC_MESH_VERTICES) {
            return NuCorePCFail(r->error, "%s: mesh '%s': %u vertices, a mesh has at most %u", r->where, m->name,
                                m->vertices, NUTERRPC_MESH_VERTICES);
        }
        if (m->first_group != NUTERRPC_NONE && m->first_group >= terr->group_count && m->triangles) {
            return NuCorePCFail(r->error, "%s: mesh '%s': its first group is outside GRPS", r->where, m->name);
        }
        if (!mesh_records(r, m) || !mesh_groups(r, m)) {
            return false;
        }
    }
    return true;
}

/* One kind of row (vertices, triangles, groups, wall points): the owners' runs, sorted, must tile [0, size). */
typedef struct Run {
    uint32_t first, count;
} Run;

static int run_order(const void *a, const void *b)
{
    const Run *x = a, *y = b;
    return x->first < y->first ? -1 : x->first > y->first;
}

static bool check_tiling(Reader *r, Run *runs, uint32_t n, uint32_t size, const char *what, const char *owner)
{
    qsort(runs, n, sizeof(*runs), run_order);
    uint64_t at = 0;
    for (uint32_t k = 0; k < n; k++) {
        if (!runs[k].count) {
            continue;
        }
        if (runs[k].first < at) {
            return NuCorePCFail(r->error, "%s: two %ss share %s from %u", r->where, owner, what, runs[k].first);
        }
        if (runs[k].first > at) {
            return NuCorePCFail(r->error, "%s: %s %u..%u belong to no %s", r->where, what, (uint32_t)at,
                                runs[k].first - 1, owner);
        }
        at = (uint64_t)runs[k].first + runs[k].count;
    }
    if (at != size) {
        return NuCorePCFail(r->error, "%s: %s %u..%u belong to no %s", r->where, what, (uint32_t)at, size - 1, owner);
    }
    return true;
}

static bool check_cover(Reader *r)
{
    const NUTERRPC_s *terr = r->terr;
    uint32_t n = terr->mesh_count > terr->wall_count ? terr->mesh_count : terr->wall_count;
    Run *runs = malloc((n ? n : 1) * sizeof(*runs));
    if (!runs) {
        return fail(r, "out of memory");
    }
    bool ok = true;
    for (int kind = 0; ok && kind < 3; kind++) {
        uint32_t used = 0;
        for (uint32_t k = 0; k < terr->mesh_count; k++) {
            const NUTERRPCMESH_s *m = &terr->meshes[k];
            if (kind == 0) {
                runs[used++] = (Run){ m->first_vertex, m->vertices };
            } else if (kind == 1) {
                runs[used++] = (Run){ m->first_triangle, m->triangles };
            } else if (m->first_group != NUTERRPC_NONE) {
                runs[used++] = (Run){ m->first_group, m->group_count };
            }
        }
        static const char *const what[] = { "vertices", "triangles", "groups" };
        uint32_t size = kind == 0 ? terr->vertex_count : kind == 1 ? terr->triangle_count : terr->group_count;
        ok = check_tiling(r, runs, used, size, what[kind], "mesh");
    }
    for (uint32_t k = 0; ok && k < terr->wall_count; k++) {
        runs[k] = (Run){ terr->walls[k].first_point, terr->walls[k].points };
    }
    ok = ok && check_tiling(r, runs, terr->wall_count, terr->wall_point_count, "wall points", "wall");
    free(runs);
    return ok;
}

static bool check_pieces(Reader *r)
{
    const NUTERRPC_s *terr = r->terr;
    for (uint32_t k = 0; k < terr->piece_count; k++) {
        const NUTERRPCPIECE_s *p = &terr->pieces[k];
        const char *name = p->name ? p->name : "";
        if ((p->kind != NUTERRPC_STATIC && p->kind != NUTERRPC_PLATFORM) || (p->flags & ~NUTERRPC_PIECE_ROTATES)) {
            return NuCorePCFail(r->error, "%s: piece %u '%s': unknown kind or flags", r->where, k, name);
        }
        if (p->mesh >= terr->mesh_count) {
            return NuCorePCFail(r->error, "%s: piece %u '%s': mesh %u does not exist", r->where, k, name, p->mesh);
        }
        if (p->kind == NUTERRPC_PLATFORM && (!p->special || !p->special[0])) {
            return NuCorePCFail(r->error, "%s: piece %u '%s': a platform names the special it follows", r->where, k,
                                name);
        }
        if (p->kind == NUTERRPC_PLATFORM && !NuTerrPCTranslationOnly(p->matrix)) {
            return NuCorePCFail(r->error, "%s: piece %u '%s': a platform's matrix is only its pivot", r->where, k,
                                name);
        }
        if (p->kind == NUTERRPC_STATIC && p->special) {
            return NuCorePCFail(r->error, "%s: piece %u '%s': a fixed piece follows no special", r->where, k, name);
        }
    }
    for (uint32_t k = 0; k < terr->wall_count; k++) {
        const NUTERRPCWALL_s *w = &terr->walls[k];
        if (w->points < 2 || (uint64_t)w->first_point + w->points > terr->wall_point_count) {
            return NuCorePCFail(r->error, "%s: wall %u: needs at least 2 points inside WPTS", r->where, k);
        }
    }
    return true;
}

/* --- Load --------------------------------------------------------------------------------------------------------- */

NUTERRPC_s *NuTerrPCLoad(const void *bytes, size_t size, const char *where, NUCOREPCERROR_s *error)
{
    Reader r = { .bytes = bytes, .size = size, .where = where ? where : "_PC.TER", .error = error };
    error->text[0] = '\0';
    NUCOREPCARENA_s *arena = NuCorePCArenaCreate();
    r.terr = arena ? NuCorePCArenaAlloc(arena, 1, sizeof(NUTERRPC_s)) : NULL;
    if (!r.terr) {
        NuCorePCArenaDestroy(arena);
        NuCorePCFail(error, "%s: out of memory", r.where);
        return NULL;
    }
    r.terr->arena = arena;
    uint32_t blocks = 0;
    bool ok = read_header(&r, &blocks) && read_blocks(&r, blocks) && r.blocks[STRS].size &&
              r.blocks[STRS].data[0] == 0;
    if (!ok && !error->text[0]) {
        fail(&r, "STRS must start with the empty string");
    }
    /* The names live as long as the NUTERRPC_s, not as the bytes it was read from. */
    uint8_t *strings = ok ? take(&r, r.blocks[STRS].size, 1) : NULL;
    if (strings) {
        memcpy(strings, r.blocks[STRS].data, r.blocks[STRS].size);
        r.blocks[STRS].data = strings;
    }
    ok = ok && strings;
    NUTERRPC_s *terr = r.terr;
    ok = ok && read_vertices(&r) && read_triangles(&r) && read_meshes(&r) && read_pieces(&r) &&
         read_names(&r, SURF, &terr->surfaces, &terr->surface_count) &&
         read_names(&r, LAYR, &terr->layers, &terr->layer_count) && read_walls(&r) && read_parity(&r) &&
         check_meshes(&r) && check_cover(&r) && check_pieces(&r);
    if (!ok) {
        if (!error->text[0]) {
            fail(&r, "out of memory");
        }
        NuTerrPCFree(terr);
        return NULL;
    }
    return terr;
}

void NuTerrPCFree(NUTERRPC_s *terr)
{
    if (terr) {
        NuCorePCArenaDestroy(terr->arena);
    }
}
