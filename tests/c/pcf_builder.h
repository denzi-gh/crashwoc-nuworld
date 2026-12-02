/* Files of the PC container for tests (docs/formats/csp.md, "The container": CSP, ANP), written field by field by name with
   the spec's layout rules, so that a reader is checked against the spec rather than against another reader. A test
   may add record types, fields and sections of its own, as a newer writer would. */
#ifndef PCF_BUILDER_H
#define PCF_BUILDER_H

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PCF_U8 = 1, PCF_U16, PCF_U32, PCF_I32, PCF_F32, PCF_STR, PCF_REF };
#define PCF_NONE 0xFFFFFFFFu
#define PCF_MAX_FIELDS 24
#define PCF_MAX_TYPES 32
#define PCF_MAX_SECTIONS 16
#define PCF_MAX_TABLES 8

typedef struct PcfField {
    const char *name;
    int type;
    int count;
} PcfField;

typedef struct PcfType {
    const char *name;
    PcfField fields[PCF_MAX_FIELDS];
    uint32_t offsets[PCF_MAX_FIELDS];
    int nfields;
    uint32_t size;
} PcfType;

typedef struct PcfTable {
    int type;
    uint32_t count;
    uint8_t *records;
} PcfTable;

typedef struct PcfSection {
    char id[5];
    PcfTable tables[PCF_MAX_TABLES];
    int ntables;
    const uint8_t *raw; /* a raw section instead of tables */
    size_t raw_size;
} PcfSection;

typedef struct PcfBuilder {
    PcfType types[PCF_MAX_TYPES];
    int ntypes;
    PcfSection sections[PCF_MAX_SECTIONS];
    int nsections;
    char strings[8192];
    size_t strings_size;
    uint16_t major;
    const char *signature; /* NULL: a CSP's; another format of the same container gives its own (ANP: "ANIP") */
} PcfBuilder;

static int pcf_field_size(int type)
{
    return type == PCF_U8 ? 1 : type == PCF_U16 ? 2 : 4;
}

/* A record type, laid out as the spec says: each field on a multiple of its size, the record on a multiple of 4. */
static int pcf_type(PcfBuilder *b, const char *name, const PcfField *fields, int nfields)
{
    PcfType *t = &b->types[b->ntypes];
    t->name = name;
    t->nfields = nfields;
    uint32_t pos = 0;
    for (int i = 0; i < nfields; i++) {
        uint32_t align = (uint32_t)pcf_field_size(fields[i].type);
        pos += (align - pos % align) % align;
        t->fields[i] = fields[i];
        t->offsets[i] = pos;
        pos += align * (uint32_t)fields[i].count;
    }
    t->size = pos + (4 - pos % 4) % 4;
    return b->ntypes++;
}

#define PCF_TYPE(b, name, ...)                                                                                        \
    pcf_type(b, name, (const PcfField[]){ __VA_ARGS__ }, sizeof((const PcfField[]){ __VA_ARGS__ }) / sizeof(PcfField))

/* The record types of CSP 1.0 that phase 2 reads. */
static void pcf_spec_types(PcfBuilder *b)
{
    PCF_TYPE(b, "meta", { "name", PCF_STR, 1 }, { "duration", PCF_F32, 1 }, { "units", PCF_F32, 1 });
    PCF_TYPE(b, "curve", { "kind", PCF_U8, 1 }, { "constant", PCF_F32, 1 }, { "first", PCF_U32, 1 },
             { "count", PCF_U32, 1 });
    PCF_TYPE(b, "key_step", { "t", PCF_F32, 1 }, { "v", PCF_F32, 1 });
    PCF_TYPE(b, "key_linear", { "t", PCF_F32, 1 }, { "v", PCF_F32, 1 });
    PCF_TYPE(b, "key_hermite", { "t", PCF_F32, 1 }, { "v", PCF_F32, 1 }, { "slope", PCF_F32, 1 });
    PCF_TYPE(b, "key_bezier", { "t", PCF_F32, 1 }, { "v", PCF_F32, 1 }, { "in_dt", PCF_F32, 1 },
             { "in_dv", PCF_F32, 1 }, { "out_dt", PCF_F32, 1 }, { "out_dv", PCF_F32, 1 });
    PCF_TYPE(b, "transform", { "kind", PCF_U8, 1 }, { "flags", PCF_U8, 1 }, { "length", PCF_F32, 1 },
             { "first", PCF_U32, 1 }, { "count", PCF_U32, 1 });
    PCF_TYPE(b, "channel", { "curve", PCF_REF, 1 });
    PCF_TYPE(b, "camera_system", { "initial", PCF_I32, 1 }, { "switches", PCF_REF, 1 });
    PCF_TYPE(b, "camera", { "id", PCF_U32, 1 }, { "name", PCF_STR, 1 }, { "flags", PCF_U8, 1 },
             { "matrix", PCF_F32, 16 }, { "transform", PCF_REF, 1 }, { "fov", PCF_F32, 1 }, { "near", PCF_F32, 1 },
             { "far", PCF_F32, 1 }, { "focus", PCF_F32, 1 });
    PCF_TYPE(b, "rigid", { "name", PCF_STR, 1 }, { "scene", PCF_STR, 1 }, { "flags", PCF_U8, 1 },
             { "matrix", PCF_F32, 16 }, { "transform", PCF_REF, 1 }, { "visibility", PCF_REF, 1 });
}

static int pcf_type_named(const PcfBuilder *b, const char *name)
{
    for (int i = 0; i < b->ntypes; i++) {
        if (strcmp(b->types[i].name, name) == 0) {
            return i;
        }
    }
    fprintf(stderr, "pcf_builder: no record type %s\n", name);
    exit(2);
}

static PcfSection *pcf_section(PcfBuilder *b, const char *id)
{
    for (int i = 0; i < b->nsections; i++) {
        if (strcmp(b->sections[i].id, id) == 0) {
            return &b->sections[i];
        }
    }
    PcfSection *s = &b->sections[b->nsections++];
    memcpy(s->id, id, 4);
    return s;
}

/* A table of count zeroed records of a type, in a section. */
static PcfTable *pcf_table(PcfBuilder *b, const char *section, const char *type, uint32_t count)
{
    PcfSection *s = pcf_section(b, section);
    PcfTable *t = &s->tables[s->ntables++];
    t->type = pcf_type_named(b, type);
    t->count = count;
    t->records = calloc(count ? count : 1, b->types[t->type].size);
    return t;
}

static void pcf_raw(PcfBuilder *b, const char *id, const void *data, size_t size)
{
    PcfSection *s = pcf_section(b, id);
    s->raw = data;
    s->raw_size = size;
}

static uint8_t *pcf_field_at(PcfBuilder *b, PcfTable *t, uint32_t record, const char *field, int index, int *type)
{
    const PcfType *rt = &b->types[t->type];
    for (int i = 0; i < rt->nfields; i++) {
        if (strcmp(rt->fields[i].name, field) == 0) {
            *type = rt->fields[i].type;
            return t->records + (size_t)record * rt->size + rt->offsets[i] + (size_t)index * pcf_field_size(*type);
        }
    }
    fprintf(stderr, "pcf_builder: %s has no field %s\n", rt->name, field);
    exit(2);
}

static void pcf_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t pcf_string(PcfBuilder *b, const char *text)
{
    uint32_t offset = (uint32_t)b->strings_size;
    size_t n = strlen(text) + 1;
    memcpy(b->strings + b->strings_size, text, n);
    b->strings_size += n;
    return offset;
}

/* A field (or one value of an array field) of a record: numbers, references (PCF_NONE for none) and strings. */
static void pcf_set(PcfBuilder *b, PcfTable *t, uint32_t record, const char *field, int index, double value)
{
    int type;
    uint8_t *p = pcf_field_at(b, t, record, field, index, &type);
    if (type == PCF_U8) {
        p[0] = (uint8_t)value;
    } else if (type == PCF_U16) {
        p[0] = (uint8_t)(int)value;
        p[1] = (uint8_t)((int)value >> 8);
    } else if (type == PCF_F32) {
        float f = (float)value;
        uint32_t bits;
        memcpy(&bits, &f, 4);
        pcf_put_u32(p, bits);
    } else {
        pcf_put_u32(p, value < 0 ? (uint32_t)(int32_t)value : (uint32_t)value);
    }
}

static void pcf_set_str(PcfBuilder *b, PcfTable *t, uint32_t record, const char *field, const char *text)
{
    int type;
    uint8_t *p = pcf_field_at(b, t, record, field, 0, &type);
    pcf_put_u32(p, text ? pcf_string(b, text) : PCF_NONE);
}

static void pcf_set_matrix(PcfBuilder *b, PcfTable *t, uint32_t record, const float m[16])
{
    for (int i = 0; i < 16; i++) {
        pcf_set(b, t, record, "matrix", i, m[i]);
    }
}

/* The file: header, section table, the sections (SCHM and STRS from what was built), each on 16 bytes. */
typedef struct PcfBytes {
    uint8_t *data;
    size_t size, cap;
} PcfBytes;

static void pcf_append(PcfBytes *out, const void *data, size_t size)
{
    if (out->size + size > out->cap) {
        out->cap = (out->size + size) * 2 + 256;
        out->data = realloc(out->data, out->cap);
    }
    memcpy(out->data + out->size, data, size);
    out->size += size;
}

static void pcf_append_u32(PcfBytes *out, uint32_t v)
{
    uint8_t p[4];
    pcf_put_u32(p, v);
    pcf_append(out, p, 4);
}

static void pcf_append_name(PcfBytes *out, const char *name)
{
    uint16_t n = (uint16_t)strlen(name);
    uint8_t len[2] = { (uint8_t)n, (uint8_t)(n >> 8) };
    pcf_append(out, len, 2);
    pcf_append(out, name, n);
}

static PcfBytes pcf_schema_bytes(const PcfBuilder *b)
{
    PcfBytes out = { 0 };
    pcf_append_u32(&out, (uint32_t)b->ntypes);
    for (int i = 0; i < b->ntypes; i++) {
        const PcfType *t = &b->types[i];
        pcf_append_name(&out, t->name);
        pcf_append_u32(&out, t->size);
        pcf_append_u32(&out, (uint32_t)t->nfields);
        for (int f = 0; f < t->nfields; f++) {
            pcf_append_name(&out, t->fields[f].name);
            uint8_t code[4] = { (uint8_t)t->fields[f].type, 0, (uint8_t)t->fields[f].count,
                                (uint8_t)(t->fields[f].count >> 8) };
            pcf_append(&out, code, 4);
            pcf_append_u32(&out, t->offsets[f]);
        }
    }
    return out;
}

static PcfBytes pcf_tables_bytes(const PcfBuilder *b, const PcfSection *s)
{
    PcfBytes out = { 0 };
    pcf_append_u32(&out, (uint32_t)s->ntables);
    for (int i = 0; i < s->ntables; i++) {
        const PcfTable *t = &s->tables[i];
        pcf_append_u32(&out, (uint32_t)t->type);
        pcf_append_u32(&out, t->count);
        pcf_append(&out, t->records, (size_t)t->count * b->types[t->type].size);
    }
    return out;
}

static uint8_t *pcf_finish(PcfBuilder *b, size_t *size)
{
    PcfBytes schema = pcf_schema_bytes(b);
    pcf_raw(b, "SCHM", schema.data, schema.size);
    pcf_raw(b, "STRS", b->strings, b->strings_size);
    PcfBytes out = { 0 };
    uint8_t header[32] = { 'C', 'U', 'T', 'P', (uint8_t)(b->major ? b->major : 1), 0, 0, 0 };
    if (b->signature) {
        memcpy(header, b->signature, 4);
    }
    pcf_put_u32(header + 8, (uint32_t)b->nsections);
    pcf_append(&out, header, sizeof(header));
    size_t table_at = out.size;
    uint8_t blank[24] = { 0 };
    for (int i = 0; i < b->nsections; i++) {
        pcf_append(&out, blank, sizeof(blank));
    }
    for (int i = 0; i < b->nsections; i++) {
        const PcfSection *s = &b->sections[i];
        while (out.size % 16) {
            pcf_append(&out, "", 1);
        }
        PcfBytes tables = { 0 };
        if (!s->raw) {
            tables = pcf_tables_bytes(b, s);
        }
        size_t offset = out.size, length = s->raw ? s->raw_size : tables.size;
        pcf_append(&out, s->raw ? s->raw : tables.data, length);
        free(tables.data);
        uint8_t *entry = out.data + table_at + 24 * (size_t)i;
        memcpy(entry, s->id, 4);
        pcf_put_u32(entry + 4, 1);
        pcf_put_u32(entry + 8, (uint32_t)offset);
        pcf_put_u32(entry + 16, (uint32_t)length);
    }
    free(schema.data);
    *size = out.size;
    return out.data;
}

static void pcf_free(PcfBuilder *b)
{
    for (int i = 0; i < b->nsections; i++) {
        for (int t = 0; t < b->sections[i].ntables; t++) {
            free(b->sections[i].tables[t].records);
        }
    }
}

#endif /* PCF_BUILDER_H */
