/* The container of the PC formats (docs/formats/cut-nxg.md, "The container"): the header with the format's signature, the table
   of sections, and the two sections every file has besides META: SCHM, the record types it was written with, and
   STRS, its strings. Every size and offset is
   checked against the file before it is used. */
#include "port/nucorepc/nucorepc.h"

#define SIGNATURE_SIZE 4
#define HEADER_SIZE 32
#define SECTION_ENTRY 24

static bool open_header(NUCOREPCFILE_s *file, const NUCOREPCFORMAT_s *format, uint32_t *section_count)
{
    if (file->size < HEADER_SIZE) {
        return NuCorePCFail(file->error, "shorter than the %s header (%zu bytes)", format->name, file->size);
    }
    if (memcmp(file->data, format->signature, SIGNATURE_SIZE) != 0) {
        return NuCorePCFail(file->error, "not a %s file: no \"%s\" signature", format->name, format->signature);
    }
    uint16_t major = NuCorePCRead16(file->data + 4);
    if (major > format->major) {
        return NuCorePCFail(file->error, "%s version %u: this reader knows up to %u", format->name, major,
                            format->major);
    }
    *section_count = NuCorePCRead32(file->data + 8);
    if (*section_count > (file->size - HEADER_SIZE) / SECTION_ENTRY) {
        return NuCorePCFail(file->error, "the table of %u sections runs past the end of the file", *section_count);
    }
    return true;
}

static bool open_sections(NUCOREPCFILE_s *file, uint32_t count)
{
    NUCOREPCSECTION_s *sections = NuCorePCArenaAlloc(file->arena, count, sizeof(*sections));
    if (!sections && count) {
        return NuCorePCFail(file->error, "out of memory");
    }
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *entry = file->data + HEADER_SIZE + (size_t)i * SECTION_ENTRY;
        NUCOREPCSECTION_s *s = &sections[i];
        memcpy(s->id, entry, 4);
        s->version = NuCorePCRead32(entry + 4);
        uint64_t offset = NuCorePCRead64(entry + 8), size = NuCorePCRead64(entry + 16);
        if (offset > file->size || size > file->size - offset) {
            return NuCorePCFail(file->error, "section %s runs past the end of the file", s->id);
        }
        s->data = file->data + offset;
        s->size = (size_t)size;
    }
    file->sections = sections;
    file->section_count = count;
    return true;
}

static bool open_strings(NUCOREPCFILE_s *file, const NUCOREPCSECTION_s *strs)
{
    /* One byte more than the section, always 0: a string read from it ends inside the copy. */
    char *copy = NuCorePCArenaAlloc(file->arena, strs->size + 1, 1);
    if (!copy) {
        return NuCorePCFail(file->error, "out of memory");
    }
    memcpy(copy, strs->data, strs->size);
    file->strings = copy;
    file->strings_size = strs->size;
    return true;
}

bool NuCorePCFileOpen(NUCOREPCFILE_s *file, const NUCOREPCFORMAT_s *format, const void *data, size_t size,
                      NUCOREPCARENA_s *arena, NUCOREPCERROR_s *error)
{
    *file = (NUCOREPCFILE_s){ .data = data, .size = size, .arena = arena, .error = error };
    uint32_t count;
    if (!open_header(file, format, &count) || !open_sections(file, count)) {
        return false;
    }
    static const char *const required[] = { "META", "SCHM", "STRS" };
    for (size_t i = 0; i < sizeof(required) / sizeof(*required); i++) {
        if (!NuCorePCFileSection(file, required[i])) {
            return NuCorePCFail(error, "no %s section", required[i]);
        }
    }
    return NuCorePCSchemaRead(file, NuCorePCFileSection(file, "SCHM")) &&
           open_strings(file, NuCorePCFileSection(file, "STRS"));
}

const NUCOREPCSECTION_s *NuCorePCFileSection(const NUCOREPCFILE_s *file, const char *id)
{
    for (uint32_t i = 0; i < file->section_count; i++) {
        if (memcmp(file->sections[i].id, id, 4) == 0) {
            return &file->sections[i];
        }
    }
    return NULL;
}
