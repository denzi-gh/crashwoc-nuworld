/* NuCorePC: what every PC file format of the port shares (NXG CUT cutscenes, ANP animations, and the ones to come).

   The container (docs/formats/cut-nxg.md, "The container"): a header with the format's signature, a table of sections, the
   schema that binds a record's fields by name, the strings. The arena a loaded file lives in, and the reason a file
   could not be read. The line reader of the .TXT files that go with the binaries is in nucorepc_txt.h.

   Pure C: no files, no SDL, no game state, nothing of the decomp or of the PS2. */
#ifndef NUCOREPC_H
#define NUCOREPC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define NUCOREPC_ERROR_SIZE 256
#define NUCOREPC_NONE 0xFFFFFFFFu /* a reference or string that points nowhere */

/* Little-endian reads; the bounds are the caller's to check. */
static inline uint16_t NuCorePCRead16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}

static inline uint32_t NuCorePCRead32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint64_t NuCorePCRead64(const uint8_t *p)
{
    return (uint64_t)NuCorePCRead32(p) | (uint64_t)NuCorePCRead32(p + 4) << 32;
}

static inline float NuCorePCReadF32(const uint8_t *p)
{
    uint32_t bits = NuCorePCRead32(p);
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

/* error.c: writes the reason and returns false, so that a check reads "return NuCorePCFail(...)". */
typedef struct NUCOREPCERROR_s {
    char text[NUCOREPC_ERROR_SIZE];
} NUCOREPCERROR_s;

bool NuCorePCFail(NUCOREPCERROR_s *error, const char *format, ...);

/* arena.c: the memory of one definition, given back all at once. */
typedef struct NUCOREPCARENA_s NUCOREPCARENA_s;
NUCOREPCARENA_s *NuCorePCArenaCreate(void);
void NuCorePCArenaDestroy(NUCOREPCARENA_s *arena);
void *NuCorePCArenaAlloc(NUCOREPCARENA_s *arena, size_t count, size_t size); /* zeroed; NULL when out of memory */

/* schema.c: record types. A reader describes the C structure it fills; the file describes what it wrote. */
typedef enum NuCorePCFieldType {
    NUCOREPC_U8 = 1,
    NUCOREPC_U16,
    NUCOREPC_U32,
    NUCOREPC_I32,
    NUCOREPC_F32,
    NUCOREPC_STR, /* filled as a const char *, NULL for none */
    NUCOREPC_REF, /* filled as a uint32_t, NUCOREPC_NONE for none */
} NuCorePCFieldType;

typedef struct NUCOREPCFIELD_s {
    const char *name;
    NuCorePCFieldType type;
    uint16_t count;
    size_t offset;  /* in the C structure */
    float fallback; /* the value when the file does not have the field (strings: NULL, references: none) */
} NUCOREPCFIELD_s;

typedef struct NUCOREPCRECORD_s {
    const char *name;
    size_t size; /* of the C structure */
    const NUCOREPCFIELD_s *fields;
    size_t field_count;
} NUCOREPCRECORD_s;

#define NUCOREPC_FIELD(type, member, kind, n, value) { #member, kind, n, offsetof(type, member), value }
#define NUCOREPC_RECORD(name, type, fields) { name, sizeof(type), fields, sizeof(fields) / sizeof(*(fields)) }

typedef struct NUCOREPCWRITTENFIELD_s {
    const char *name;
    NuCorePCFieldType type;
    uint16_t count;
    uint32_t offset;
} NUCOREPCWRITTENFIELD_s;

typedef struct NUCOREPCWRITTENTYPE_s {
    const char *name;
    uint32_t size;
    const NUCOREPCWRITTENFIELD_s *fields;
    uint32_t field_count;
} NUCOREPCWRITTENTYPE_s;

/* file.c: an opened file. */
typedef struct NUCOREPCFORMAT_s {
    const char *signature; /* the file's first four bytes: "CUT2", "ANIP" */
    const char *name;      /* for the reasons: "NXG CUT", "ANP" */
    uint16_t major;        /* the highest major version this reader knows */
} NUCOREPCFORMAT_s;

typedef struct NUCOREPCSECTION_s {
    char id[5];
    uint32_t version;
    const uint8_t *data;
    size_t size;
} NUCOREPCSECTION_s;

typedef struct NUCOREPCFILE_s {
    const uint8_t *data;
    size_t size;
    const NUCOREPCSECTION_s *sections;
    uint32_t section_count;
    const NUCOREPCWRITTENTYPE_s *types; /* SCHM */
    uint32_t type_count;
    const char *strings;                /* STRS, copied into the arena and closed by a 0 */
    size_t strings_size;
    NUCOREPCARENA_s *arena;
    NUCOREPCERROR_s *error;
} NUCOREPCFILE_s;

bool NuCorePCFileOpen(NUCOREPCFILE_s *file, const NUCOREPCFORMAT_s *format, const void *data, size_t size,
                      NUCOREPCARENA_s *arena, NUCOREPCERROR_s *error);
const NUCOREPCSECTION_s *NuCorePCFileSection(const NUCOREPCFILE_s *file, const char *id);

bool NuCorePCSchemaRead(NUCOREPCFILE_s *file, const NUCOREPCSECTION_s *schm);
/* The records of the reader's type in a section, in the arena with their fields bound by name: *records NULL and
   *count 0 when the file has no such table (or no such section). */
bool NuCorePCTableRead(NUCOREPCFILE_s *file, const char *section, const NUCOREPCRECORD_s *record, void **records,
                       uint32_t *count);

#endif /* NUCOREPC_H */
