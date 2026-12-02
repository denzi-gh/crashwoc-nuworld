# GSP: the PC scene format (`.GSP` 1.1, signature `GSP0`)

This is the complete reference for the PC scene format of crashwoc-nuworld. It
is written for someone who did not design the format: a modder writing a
scene, a programmer maintaining the loader or the renderer, or someone
bringing the format into another checkout or port of the game. It covers the
file layout byte by byte, the meaning of every field, how the game uses a
scene at run time, how the renderer draws it, how scenes are converted from
the disc, how they are verified, and which code to carry over.

It replaces the Italian specification and analysis (`docs/gsp-spec.md` before
December 2026 and `docs/gsc-format.md`). Where this document and the code
disagree, the code is wrong unless this document says otherwise.

Contents:

1. [What a GSP is](#1-what-a-gsp-is)
2. [Conventions](#2-conventions)
3. [The container](#3-the-container)
4. [The blocks](#4-the-blocks)
5. [How the game uses a GSP (the bridge)](#5-how-the-game-uses-a-gsp-the-bridge)
6. [How the renderer draws a GSP](#6-how-the-renderer-draws-a-gsp)
7. [Options and switches](#7-options-and-switches)
8. [Converting the disc's scenes](#8-converting-the-discs-scenes)
9. [Verification and measurements](#9-verification-and-measurements)
10. [Tools and commands](#10-tools-and-commands)
11. [The code, and bringing GSP to another checkout](#11-the-code-and-bringing-gsp-to-another-checkout)
12. [Status, future work and open decisions](#12-status-future-work-and-open-decisions)
13. [Appendix A: the disc's `.GSC` and `.VIS`](#appendix-a-the-discs-gsc-and-vis)
14. [Appendix B: why a new format, and the decisions behind it](#appendix-b-why-a-new-format-and-the-decisions-behind-it)

## 1. What a GSP is

A `.GSP` is a **scene**: the static world of a level (or of a group of shared
objects). It holds:

- geometry (indexed triangle meshes and camera-facing sprites), textures and
  materials;
- **nodes**: the placed instances of objects, with a 3 × 4 matrix and an
  optional parent;
- **specials** (named nodes the game code looks up), **splines** (camera
  rails and paths);
- **node animations** (clips and the players that run them) and **texture
  animations** (which material shows which frames; the program is an ATS
  script);
- **visibility**: the zones and camera-rail associations of the level's
  `.VIS`.

It replaces the PS2 `.GSC` and `.VIS` of a level. On an installed game it sits
beside them with the same stem (`LEVELS/A/CASTLE/CASTLE.GSP` next to
`CASTLE.GSC`) without removing them.

What it does **not** hold, and where that lives instead:

| What | Where |
|---|---|
| character and object lights | `NAME_PC.LGT` ([lgt-spec.md](lgt-spec.md)) |
| sky and fog | `NAME_PC.SKY` (not specified yet) |
| collision | `NAME_PC.TER` ([ter-pc-spec.md](ter-pc-spec.md)) |
| object behaviour (switches, contacts, sounds, authored paths) | OBT/OBP ([obj-spec.md](obj-spec.md)), AMT ([anm-spec.md](anm-spec.md)) |
| texture animation programs | ATS scripts ([formats/ats2.md](formats/ats2.md)); the GSP only names the script and the frames |
| the level's animated water surface | the game's water code (`nuwater`), which drives the GSP's water materials (section 6.5) |

Design rules the format follows:

- **Its own container**, signature `GSP0` (not the NuCorePC container of
  ANP/CSP/OBP): big binary blobs aligned for direct upload.
- **Data exact to the byte** against the disc for converted scenes: positions,
  UVs, colours, texels and triangle order come out identical (section 9).
- **Nothing of the PS2 in the file**: no VIF packets, DMA tags, GS registers,
  palettes, swizzling, pointers or superbuffer images.
- **What the game does with the data** (material state, draw order,
  animation, visibility) is written as named data, and the PC renderer does it
  with ordinary GPU means.
- **Times in game frames**, as ANP and CSP.
- Little-endian, no pointers, signature, version, size and CRC checked.

## 2. Conventions

- **Byte order**: little-endian. `f32` is an IEEE 754 single, `f16` an IEEE
  half. Integers are unsigned unless stated.
- **`NONE`** = `0xFFFFFFFF`: "no string", "no reference".
- **Space**: the game's world space, Y up. A reader mirrors nothing.
- **3 × 4 matrix**: 12 `f32`, four rows of three. Rows 0–2 are the local
  axes (the images of x, y, z), row 3 the position. It is the row-major 4 × 4
  matrix of the other PC formats without its fourth column, which is always
  `0, 0, 0, 1` (true of all 41,830 instances on the disc). A point `p` (a row
  vector) goes to the parent's space as `p × M`. Matrices need not be
  orthogonal: 432 disc instances have skewed axes, and the matrix carries them
  unchanged.
- **Times** are in **game frames**: one frame is one simulation step (the game
  calls its scene update with `dt = 1` per step), and the first frame is 1, as
  in ANP and CSP. Divide by the simulation rate of the revision being played
  to get seconds.
- **Winding**: the file's order. No disc material culls faces (`cull` is 0 in
  all 4,014), so for converted files the winding does not change the image.
  For new files the front face is counter-clockwise as seen from the camera,
  as in glTF.
- **Names** are UTF-8, case-sensitive, and unique within their table (two
  textures, materials, nodes… with the same name are an error). The
  converter gives stable names to what has none on the disc: `tex000`,
  `mtl000`, `obj0000`, `node0000` (a node per disc instance, numbered as the
  instance), `origin0000` (an empty parent added for an animated instance,
  numbered as its child), `clip000`. Specials and splines keep their disc
  names.

## 3. The container

```text
header, 64 bytes
  0x00  4   signature   "GSP0"
  0x04  2   major       1
  0x06  2   minor       1
  0x08  4   blocks      rows in the directory
  0x0C  4   flags       bit 0: a CRC is present; other bits 0
  0x10  8   size        of the whole file, in bytes
  0x18  4   crc32       of the bytes from 0x40 to the end when flag bit 0 is set; otherwise 0
  0x1C  36  reserved    zero

directory, right after the header: 32 bytes per block
  0x00  4   id          four ASCII characters
  0x04  2   version     of the block; 1 for every block of this specification
  0x06  2   flags       bit 0: must understand (a reader that does not know the block rejects the file)
  0x08  8   offset      from the start of the file: a multiple of 64 for VBUF, IBUF, TEXD; of 16 for the others
  0x10  8   size        in bytes
  0x18  8   reserved    zero
```

The CRC is the standard CRC-32 (zlib's `crc32`). Tools always write it;
readers check it when the flag is set and accept a file without it
(section 12). The disc's `.GSC` starts with
`RNC\x02` or `NU20`, so the signature alone tells the formats apart.

Minor versions:

- **1.0**: the first version.
- **1.1**: the vertex element `wave` (`VELM` use 6, type 9) and the material
  field `fx_params` (`MATL` rows grow from 104 to 128 bytes). A 1.0 reader
  rejects use 6, so converted scenes must be regenerated.

Rules for a reader (the same as for the PC `.TER`):

- **Reject** a different signature, a higher major, a size other than the
  file's, an unknown header flag, a wrong CRC when the flag says there is one,
  a non-zero CRC without the flag, a block outside the file or overlapping
  another, a misaligned offset, an id that appears twice, or a required block
  that is missing.
- **Accept** a higher minor. **Skip** an unknown block, unless it has the
  "must understand" flag; then reject the file and name the block. Every
  block of this version has the flag clear.
- **Accept** a higher block version if its rows are at least as long as the
  rows this reader knows.
- Do not depend on the order of the blocks.
- Every error names the file, the block, the row and the field.

### Table blocks

All blocks except `STRS`, `VBUF`, `IBUF` and `TEXD` are tables:

```text
  0x00  4   rows
  0x04  4   row size, in bytes
  0x08  ... the rows
```

A reader reads the fields it knows in each row and skips the rest. A new
version **extends** rows by adding fields at the end and raises the block
version; a field the file lacks takes the default this document gives it. A
row shorter than version 1's is an error. A change that cannot be made by
extending rows needs a new block or a new major.

### Blobs

`VBUF`, `IBUF` and `TEXD` are raw bytes without a header. Tables refer into
them with offsets **from the start of the blob** and sizes in bytes. Each
piece (a mesh's vertex stream, its indices, a texture) starts at a multiple
of 4 and belongs to exactly one reference: overlapping pieces are an error.
Bytes between pieces are alignment padding and are zero. Blob offsets are 32
bits in this version, so a blob holds up to 4 GB.

## 4. The blocks

| Id | Required | Contents |
|---|---|---|
| `INFO` | yes | where the scene comes from, and its mode |
| `STRS` | yes | strings |
| `TEXR`, `TEXD` | yes (0 rows / 0 bytes allowed) | textures |
| `MATL` | yes | materials |
| `VFMT`, `VELM` | yes | vertex formats |
| `VBUF`, `IBUF` | yes | vertex and index data |
| `MESH` | yes | meshes |
| `SPRT`, `SPRD` | no | sprite sets |
| `OBJS` | yes | objects |
| `NODE` | yes | nodes |
| `SPEC` | no | specials |
| `SPLN`, `SPLP` | no | splines |
| `ANIC`, `ANCH`, `ANKY`, `ANPL` | no | node animations |
| `TXAN`, `TXAF` | no | texture animations |
| `VISB`, `VISP`, `VISN`, `VISA` | no | visibility |
| `IRRV`, `IRRP` | no (both or neither) | irradiance volume: indirect light |

Tags reserved for later versions (new levels): `DEPS` (dependencies), `LODS`
(levels of detail), `ROOM` and `PORT` (rooms and portals), `PROB`
(environment probes), `SUBS` (sub-scenes).

### `INFO`: the scene

One row of 48 bytes:

```text
  0x00  4   converter   string: who wrote the file, and its version ("crashWoCEditor gsp_convert 1.1")
  0x04  4   source      string: the file it was made from ("LEVELS/A/CASTLE/CASTLE.GSC"), or NONE
  0x08  32  sha256      of the source as the game's file system serves it, or zeros
  0x28  1   origin      0 converted from the disc, 1 authored or exported
  0x29  1   colour      0 display-referred, 1 linear (new scenes)
  0x2A  2   reserved    zero
  0x2C  4   reserved    zero
```

No dates: converting the same disc twice gives **the same file, byte for
byte**. The game uses a converted GSP only if `sha256` matches the `.GSC` it
would otherwise load (section 5.1).

### `STRS`: strings

UTF-8 strings, each terminated by a zero byte, referred to by the offset of
their first byte within the block. Offset 0 is the empty string.

### `TEXR` and `TEXD`: textures

`TEXR` rows are 32 bytes, **in disc order** for converted files:

```text
  0x00  4   name          string
  0x04  4   width
  0x08  4   height
  0x0C  1   format        1 rgba8, 2 rgba16f, 10 bc1, 11 bc3, 12 bc7
  0x0D  1   levels        mip levels, at least 1
  0x0E  1   flags         bit 0 cubemap, bit 1 data (not colour: normal map, ORM)
  0x0F  1   reserved      0
  0x10  4   alpha scale   f32: alpha = byte × scale / 255; normally 1.0
  0x14  4   offset        into TEXD
  0x18  4   size          in bytes
  0x1C  4   reserved      0
```

`TEXD` holds the levels one after another, largest first; each level is the
width and height halved (at least 1), rows top to bottom, bytes `r g b a` for
`rgba8`, standard 4 × 4 blocks for BCn. A cubemap has 6 faces per level, in
the order `+X −X +Y −Y +Z −Z`. The size must match exactly.

**Converted textures** are `rgba8` holding the disc palette's bytes, **alpha
included as it is**: on the PS2 an alpha of 0x80 means 1, so the alpha scale is
`255 / 128`. No byte changes. No texel used on the disc exceeds 0x80, but the
format does not clamp: a byte above 0x80 is a value above 1. A texture whose
alpha the game ignores (TCC off) is written with alpha 0x80, i.e. 1, so the
pixel takes the vertex alpha as before. The levels are the disc's: 1 for
3,112 textures, 3 to 6 for the 19 that have mips. All 3,131 disc textures
have power-of-two sides, but the format does not require it. BCn formats are
for new content only.

### `MATL`: materials

Rows of 128 bytes (104 in 1.0), **in disc order** for converted files.

```text
  0x00  4   name          string
  0x04  4   tex base      row of TEXR, or NONE
  0x08  4   tex normal    row of TEXR, or NONE (new scenes)
  0x0C  4   tex emissive  row of TEXR, or NONE (new scenes)
  0x10  4   tex orm       row of TEXR, or NONE (new scenes)
  0x14  16  diffuse       f32 r, g, b, opacity
  0x24  12  ambient       f32 r, g, b
  0x30  12  emissive      f32 r, g, b
  0x3C  1   shading       see below
  0x3D  1   alpha         0 opaque, 1 blend, 2 add, 3 subtract
  0x3E  1   test          0 none, 1 depth cutoff, 2 mask
  0x3F  1   filter        0 nearest, 1 linear
  0x40  1   mip           0 none, 1 trilinear
  0x41  1   lod           0 chosen by the GPU, 1 by distance
  0x42  1   wrap u        0 repeat, 1 clamp, 2 mirror
  0x43  1   wrap v        as wrap u
  0x44  4   cutoff        f32: the alpha threshold of the test (a value, 1 = opaque; not a byte)
  0x48  4   lod scale     f32, for lod 1
  0x4C  4   lod base      f32, for lod 1
  0x50  4   order         i32: draw priority
  0x54  1   uv u          UV animation on u: 0 none, 1 fixed, 2 scroll, 3 sine, 4 cosine
  0x55  1   uv v          as uv u
  0x56  1   game fx       byte the game code reads (fxid)
  0x57  1   game id       byte the game code reads (special_id)
  0x58  8   uv d          f32 du, dv: fixed offset or amplitude
  0x60  8   uv s          f32 su, sv: speed or frequency
  0x68  16  fx_params     1.1: f32 × 4, the numbers of the effect "game fx" selects
  0x78  8   reserved      0
```

**`shading`**: where the vertex light comes from. The first five are the
modes of the disc's scenes, written as formulas; the last two are for new
scenes.

| Value | Name | Vertex colour | On the disc |
|---|---|---|---|
| 0 | `baked` | the vertex colour | 3,734 |
| 1 | `lambert` | `min((ambient + Σ lights) × colour, 255/128)` | 0 |
| 2 | `lambert_add` | `min(colour + diffuse × (ambient + Σ lights), 255/128)` | 280 |
| 3 | `lambert_alpha` | colour; alpha × `min(Σ lights, 1)` | 0 |
| 4 | `env` | `diffuse`; UV from the normal (a fake reflection) | 0 |
| 5 | `lit` | per-pixel lighting by the PC lights (new scenes; drawn as `lambert_add` until that path exists) | 0 |
| 6 | `unlit` | `diffuse` | 0 |

The pixel is then `tex base × vertex colour` (with the texture's alpha scale),
plus `emissive`. `Σ lights` sums `light colour × max(n · l, 0)` over the
lights the PC `.LGT` gives the scene's objects (today the three fixed lights
of the game's `SetLevelLights`). Values are in "1 = white"; 255/128 is the
disc's over-exposure ceiling. Vertex alpha passes through unchanged, except
in `lambert_alpha`.

**`test` and `cutoff`**: what alpha does to depth.

- `0`: no test.
- `1`, **depth cutoff**: the pixel always blends, but writes depth only where
  its alpha is ≥ `cutoff`. All 1,320 transparent disc materials use it (1,228
  blend, 86 add, 6 subtract; cutoff 126/128 in almost all, 5/128 to 255/128 in
  the rest). The renderer draws it in two passes: the pixels at or above the
  cutoff with depth writes, then the ones below without.
- `2`, **mask**: a pixel with alpha < `cutoff` is not drawn.

An opaque material ignores `test`.

**`lod` and mips.** With `lod 0` the GPU picks the level as usual. With `lod
1` the level is `lod base + lod scale × log2(w)`, where `w` is the distance
from the camera along the view: this is how the disc's 66 mipped textures
chose their level (the GS's `K = −90`, `L = 0`: base `−5.625`, scale `1`).
The renderer passes it to the sampler as an explicit level.

**UV animation**, with `t` the game's material time in frames (the counter
the game's `NuMtlAnimate` advances, shared by all materials):

| Mode | Offset on u (on v the same with dv, sv) |
|---|---|
| 0 | none |
| 1 | `du` |
| 2 | `frac(du + su × t)`: scrolls `su` per frame |
| 3 | `du × sin(2π × su × t)` |
| 4 | `du × cos(2π × su × t)` |

209 disc materials have one. The offset is added to the vertex UVs of the
meshes with flag bit 3 (`MESH`): in the game only the geometry written to
receive the offset and the geometry of lit materials scrolls. The game sums
the speed frame by frame and hands the offset to the GPU in steps of 1/4096;
the formula gives the same motion within 1/4096 of UV (an eighth of a texel on
a 512 texture). The PC renderer takes the offset the game computes each frame,
so it matches exactly.

**`order`** is the disc's draw priority (`sort_pri`, 0 to 257). Materials draw
by ascending `order`; on equal order, by the row of their `tex base` in `TEXR`
(untextured first), then by `MATL` row. This is the order the game gives a
scene's materials.

**`game fx` and `game id`** are read by the game code and passed through as
they are. `game id` is a material tag the game looks up (`font3d.c`, forced
material tables). `game fx` **turns on drawing effects**. When a scene loads,
the game's material handler gives the material to glass (bit 0x01), specular
(0x02), flickering palette (0x08) or environment map (0x10); and the water
code animates materials whose fx is 0x04, 0x84, 0x85 or 0x86. 107 disc
materials have one of the first four, 19 are water. Section 6.6 says how the
PC renderer draws each.

**`fx_params`** (1.1): four numbers whose meaning depends on the effect
`game fx` selects. On the disc only water uses them; the game animates them
like this (`nuwater.c`):

| Param | Water |
|---|---|
| 0 | wave speed (time × this) |
| 1 | refraction: how far the frame copy moves (÷ 48 ÷ param 3) |
| 2 | layer: how far the water texture moves (÷ param 3) |
| 3 | wave height |

The other disc effects have all four at zero. The PS2 material's `power` is
not in the GSP: the game copies it but never reads it. A new effect that uses
these numbers documents their meaning here.

### `VFMT` and `VELM`: vertex formats

`VFMT` rows are 16 bytes:

```text
  0x00  4   first element  row of VELM
  0x04  4   elements
  0x08  4   stride 0       bytes per vertex in stream 0
  0x0C  4   stride 1       bytes per vertex in stream 1 (0 when absent)
```

`VELM` rows are 8 bytes:

```text
  0x00  1   use       0 position, 1 normal, 2 tangent, 3 uv0, 4 uv1, 5 colour, 6 wave (1.1)
  0x01  1   type      1 f32×2, 2 f32×3, 3 f32×4, 4 f16×2, 5 f16×4,
                      6 snorm16×2 (octahedral normal), 7 snorm16×4, 8 unorm8×4,
                      9 u8×4 (1.1: integers, read as integers)
  0x02  1   stream    0 or 1
  0x03  1   reserved  0
  0x04  4   offset    within the vertex, a multiple of 4
```

The position is `f32×3`, alone in stream 0 (so depth-only passes read one
compact stream). A use appears at most once. A tangent is `f32×4` or
`snorm16×4`, with the bitangent's sign in `w`. An octahedral normal `(e.x,
e.y)` decodes as `n = (e.x, e.y, 1 − |e.x| − |e.y|)`; where `n.z < 0`, `n.xy =
(1 − |n.yx|) × sign(n.xy)`; then normalise.

**The converted scenes' format**, one for the whole disc:

| Stream | Use | Type | Value |
|---|---|---|---|
| 0 | position | `f32×3` | the number the game's VIF decoding gives (float, or int16 + the batch's offset) |
| 1 | normal | `f32×3` | lit materials: the disc's (`nx` from the position's float, `ny`, `nz` = `k / 4096`); `baked`: computed from the geometry (mesh flag bit 1), since drawing does not use it |
| 1 | uv0 | `f32×2` | `k / 4096`, exact |
| 1 | colour | `f16×4` | `k / 128`, exact (up to 255/128) |

Strides 12 and 28.

**The water format** (1.1), the second format of converted scenes: the same,
plus `wave` as `u8×4` at offset 28 of stream 1 (strides 12 and 32). The meshes
of the game's water materials use it (`game fx` 0x04, 0x84, 0x85, 0x86). `x`
is the wave the vertex takes from its material's table of 32 (the low 5 bits
of the disc's `ny` normal word, which the game reads instead of a normal); the
other bytes are 0. The game rebuilds the table every frame (the waves move the
texture and lift the vertex in `y`); the PC renderer uses it as it is.

### `VBUF` and `IBUF`: the data

`VBUF`: the meshes' vertices, stream by stream. `IBUF`: the indices, `u16` or
`u32` per mesh, relative to the mesh's first vertex.

### `MESH`: meshes

Rows of 64 bytes. A mesh is the part of an object drawn with one material.

```text
  0x00  4   material      row of MATL
  0x04  4   format        row of VFMT
  0x08  4   vertices
  0x0C  4   indices       a multiple of 3
  0x10  4   offset 0      in VBUF, stream 0
  0x14  4   offset 1      in VBUF, stream 1 (NONE if the format has no stream 1)
  0x18  4   index offset  in IBUF
  0x1C  1   index size    2 (u16) or 4 (u32)
  0x1D  1   flags         bit 0 sorted, bit 1 computed normals, bit 2 casts no shadow,
                          bit 3 follows its material's UV animation
  0x1E  2   reserved      0
  0x20  24  box           f32 min x, y, z, max x, y, z, in object space
  0x38  8   reserved      0
```

- Triangles are lists: `(i0, i1, i2)`, `(i3, i4, i5)`… **in the order of the
  disc's strips**, each with the winding its strip gave it. The strips'
  degenerate triangles are not written.
- Vertices equal in every field (bit for bit) within a mesh are written once:
  `CASTLE` goes from 289,755 to 184,088 vertices.
- **Sorted** (bit 0): the meshes of the disc's four "OT" materials (78
  geometry pieces, 68 of them in `COLD_A`, 8 in `VOLCANO`). Their triangles are
  drawn far to near, as the game sorted them.

### `SPRT` and `SPRD`: sprite sets

The disc's "face-on" geometry: 1,880 sets (1,678 in `JUNGLE`), 5,905 sprites.

`SPRT` rows are 16 bytes:

```text
  0x00  4   material    row of MATL
  0x04  1   mode        0 facing the camera, sizes in screen units as the game's
                        1 facing the camera turning about Y only, sizes in world units
  0x05  3   reserved    0
  0x08  4   first       row of SPRD
  0x0C  4   sprites
```

The radius the disc stores for each face-on set is not carried: the game reads
it and never uses it. A reader that wants culling computes it from the
sprites.

`SPRD` rows are 28 bytes: `f32 x, y, z` (the centre, object space), `f32 w,
h`, `f16×4` colour (`k / 128`, as vertex colours).

### `OBJS`: objects

Rows of 56 bytes.

```text
  0x00  4   name          string
  0x04  4   first mesh    row of MESH
  0x08  4   meshes
  0x0C  4   first set     row of SPRT
  0x10  4   sets
  0x14  24  box           f32 min x, y, z, max x, y, z
  0x2C  12  centre        f32 x, y, z: the box's centre, used by visibility
```

An object's meshes and sets are consecutive and in the disc's draw order. The
bounding sphere is not stored; it is computed from the box (the disc's radius
is always 0 because of a game bug, `gobj->r = sqrt(gobj->r)`, and is not
carried).

### `NODE`: nodes

Rows of 72 bytes, **in the order of the disc's instances** for converted
files.

```text
  0x00  4   name          string
  0x04  4   object        row of OBJS, or NONE (an empty node)
  0x08  4   parent        row of NODE, or NONE
  0x0C  48  matrix        3 × 4 (section 2), relative to the parent
  0x3C  4   flags         bit 0 visible at start, bit 1 sky, bit 2 casts no shadow
  0x40  4   animation     row of ANPL, or NONE
  0x44  4   reserved      0
```

- **The game sees one instance per node with an object**, in `NODE` order.
  Game code that counts instances by index (the `.TER` platforms, the
  visibility, the editor) finds the same numbers as with the `.GSC`. An empty
  node is not an instance; the converter puts the empty nodes at the end.
- A parent may come before or after its child in the table; a cycle is an
  error.
- 464 disc instances start hidden (bit 0 clear).
- Node names are what OBT `obj 2` binds to (section 5.6).

### `SPEC`: specials

Rows of 12 bytes: `name` (string, unique), `node` (row of NODE, which must
have an object), `i32 flags` (the disc's, which the game reads). A special's
matrix is its node's world matrix.

### `SPLN` and `SPLP`: splines

`SPLN` rows are 12 bytes: `name`, `first point` (row of SPLP), `points`.
`SPLP` rows are 12 bytes, `f32 x, y, z`, in world space. 659 splines and
32,461 points on the disc.

### Node animations: `ANIC`, `ANCH`, `ANKY`, `ANPL`

The disc's 805 animated instances. Four tables:

`ANIC`, clips: rows of 16 bytes.

```text
  0x00  4   name          string
  0x04  4   length        f32, in frames: the last frame
  0x08  4   first channel row of ANCH
  0x0C  4   channels
```

`ANCH`, channels: rows of 20 bytes.

```text
  0x00  1   target        0 tx, 1 ty, 2 tz, 3 rx, 4 ry, 5 rz, 6 sx, 7 sy, 8 sz
  0x01  1   kind          0 constant, 1 step, 2 linear, 3 hermite
  0x02  2   reserved      0
  0x04  4   constant      f32, for kind 0
  0x08  4   first key     row of ANKY
  0x0C  4   keys
  0x10  4   reserved      0
```

`ANKY`, keys: rows of 12 bytes, `f32 t, v, slope` (slope per frame).

Curves are evaluated as ANP and CSP evaluate them, with the same rules and the
same hermite formula ([formats/README.md](formats/README.md), "Curves"):
before the first key the first value, after the last key the last value;
between keys `k0`, `k1` with `d = t1 − t0`, `u = (t − t0) / d`, `a = v0 − v1`,
`b = s0 × d`, `c = s1 × d`:
`v = ((u × (2a + b + c) − 3a − 2b − c) × u + b) × u + v0`.

The node's matrix from a clip at frame `T` is the `rigid` transform of the
same document ("Transforms"):

1. rotation rows from `rx ry rz` (radians), with `sx = sin rx`, `cx = cos rx`
   and so on:

   ```text
   R = | cy*cz              cy*sz              -sy   |
       | sx*sy*cz - cx*sz   sx*sy*sz + cx*cz   sx*cy |
       | cx*sy*cz + sx*sz   cx*sy*sz - sx*cz   cx*cy |
   ```

2. row *i* of `R` times the scale of its axis (`sx sy sz`);
3. row 3 is `tx ty tz`.

A missing target is 0 (1 for scale). It is the same mathematics as ANP, not
the same container.

**The clip is in the scene's space.** The game applies a disc clip by
building this matrix and then flipping Z (`NuAnimCurveSetApplyToMatrix`
negates elements `_02 _12 _20 _21 _32`, i.e. `S × M × S` with `S = diag(1,
1, −1)`). A GSP clip already includes that flip: the converter writes `rx`,
`ry` and `tz` negated (values and slopes), which is exact in float. A reader
applies the matrix as it comes, with no flip. (Converter 1.0 missed this, so
scenes converted before converter 1.1 rotate their animated nodes the wrong
way; reconvert them.)

`ANPL`, players: rows of 24 bytes, one per animated node.

```text
  0x00  4   clip          row of ANIC
  0x04  4   speed         f32: clip frames per game frame
  0x08  4   wait          f32: frames before starting, when "waits"
  0x0C  4   pause         f32: frames held at the end before starting again
  0x10  4   start         f32: the frame it starts from
  0x14  4   flags         bit 0 plays, 1 backwards, 2 waits, 3 repeats, 4 oscillates
```

These are the initial state; the game changes them while it plays (AMT,
`edanim.c`). Each game step with `dt` (the game's `NuGScnUpdate` rules):

1. A node that does not play keeps its time and shows the clip there.
2. Otherwise `time += dt × speed`.
3. While it waits: once `time ≥ wait`, it stops waiting and `time −= wait −
   1` (frames count from 1 again). Until then it shows its first frame.
4. Once not waiting: when `time ≥ length + pause`, a repeating clip loops
   (`time += 1 − (length + pause)` until below, turning round each time when
   it oscillates); a non-repeating one stops at `time = length`. Otherwise
   the frame shown is `min(time, length)`.
5. Played backwards, the frame shown is `length + 1 − frame`.

**Three PS2 habits a GSP does not copy.** They change a pose a little, never
the time or the flags, and they are what section 9.2 must tell apart from a
real difference:

- *The frame of a waiting clip.* The game never sets the frame while a clip
  waits and reads it anyway (`NuGScnUpdate`, the variable `time`). On the PS2
  it is register `$f20`, which keeps the frame of the instance updated just
  before (the loop counts down), so a waiting clip shows another node's
  frame; the first one of a pass shows whatever the caller left there. The
  port's legacy path does the same. A GSP shows the clip's first frame (rule
  3), which is what the data say.
- *The end of a clip.* `NuAnimDataCalcTime` reads a clip at `length − 0.01`
  from its last frame on (unless its length is 1). A GSP reads it at `length`.
- *Angles.* The game truncates each angle to 1/65536 of a turn (about
  9.6e-5 rad) and takes sines from a table; a GSP uses the exact angle.

**A hidden node** (by its flag or by visibility) **does not advance**: it
resumes where it was when it becomes visible again, as in the game.

**The clip replaces the node's matrix**: a node with `animation` uses the
clip's matrix at the current frame, relative to its parent, instead of its
own.

**An animated disc instance.** In the game the clip gives the whole matrix,
and the instance's position is **added** to it. The converter writes this
with nodes: an empty node holding only the instance's position (at the end of
the table, named `originNNNN`) is the parent of the node with the object and
the clip. Adding a position through a translation-only parent is the same
float sum, so the result is the same number. The animated node's own position
is `−0, −0, −0`, so even when still the node sits bit for bit where the
instance sat (`−0 + t` is `t` for every float, zeros included).

### Texture animations: `TXAN` and `TXAF`

The disc's 45 texture animations (`TAS0`). `TXAN` rows are 20 bytes:

```text
  0x00  4   script        string: the ATS script's name
  0x04  4   name          string: the animation's name on the disc, or empty
  0x08  4   material      row of MATL
  0x0C  4   first frame   row of TXAF
  0x10  4   frames
```

`TXAF` rows are 4 bytes: a row of TEXR per frame. The ATS script chooses the
frame and drives its values; the GSP only says which material and which
textures. A script the game does not have leaves the animation on its first
frame, as the game does for a `.GSC` (the logos' `fade`).

### Visibility: `VISB`, `VISP`, `VISN`, `VISA`

The level's `.VIS`, with the same meaning, the splines by name and the zones
already resolved into nodes.

- `VISB`, zones: rows of 8 bytes, `first point` (row of VISP) and `points`.
- `VISP`, polygon points: rows of 12 bytes, `f32 x, y, z`, as in the `.VIS`
  (the test uses x and z).
- `VISN`, each zone's nodes: rows of 8 bytes, `zone` (row of VISB) and `node`
  (row of NODE, with an object), sorted by zone then node.
- `VISA`, associations: rows of 16 bytes.

```text
  0x00  4   spline        string: the camera spline's name (in SPLN)
  0x04  4   zone          row of VISB
  0x08  4   from          spline point, from 0
  0x0C  4   to            spline point, inclusive
```

**At run time** the game keeps, for every camera spline with associations, the
set of visible instances at each spline point, built exactly as the game's
`visiLoadData` builds it:

1. A zone's set is the instances of its nodes.
2. For each spline, the set at point `k` is the union of the zones of its
   associations with `from ≤ k ≤ to` (both cut at the spline's length).
3. A point stores its set only where the set differs from the point before
   (point 0: where it is not empty).

When the camera is at point `k` of spline `s` (the game calls
`visiSetSplineKnot`), the game walks back from `k` to the nearest point that
stores a set and makes exactly those instances visible (`visitest`), the
others hidden. If no point up to `k` stores a set, visibility does not
change. A scene without visibility blocks has no table; the game then uses its
fallback (it draws everything). This is what the game does with a `.VIS`,
without bitsets in the file and without the superbuffer.

**The converter**: a node is in a zone if the centre of its object, taken to
the world by the node's matrix, falls in the polygon, with the game's own test
(`PtInsideFBound`). A spline name the scene does not have becomes, as in the
game, spline 0 from point 0 to point 1, and the converter reports it. The
`.VIS` is the one the level actually loads (not the orphan
`WESTERN/WEATHER.VIS`).

### Indirect light: `IRRV` and `IRRP`

A grid of light probes over the scene: at any point, the light that reaches a
surface from every direction (bounced light and sky), as a function of the
surface's normal. It feeds the PC lighting (`LGT`, [lgt-spec.md](lgt-spec.md))
for meshes drawn with `shading` 5 (lit) and for objects and particles. It is
written by a bake (`nuworld_irrv_bake`, below), never by hand, and the GSP
converter does not make it: a converted scene has it only if it was baked
afterwards. The two blocks come together: a file with one and not the other
is an error. Both have version 1 and the "must understand" flag clear, so a
reader that does not know them skips them and the scene loads without
indirect light.

`IRRV`, the grid: exactly one row of 32 bytes.

```text
  0x00  12  origin        f32 x, y, z: the position of probe (0, 0, 0)
  0x0C  4   cell          f32: the distance between neighbouring probes (cubic cells)
  0x10  12  n             u32 nx, ny, nz: probes along x, y, z
  0x1C  4   flags         bit 0: baked from the converted scene's own baked colours; other bits 0
```

`IRRP`, the probes: `nx × ny × nz` rows of 64 bytes, x fastest, then y,
then z (probe `(i, j, k)` is row `i + nx × (j + ny × k)`). Each row is 16 f32:

```text
  0x00  16  a, w          a.r, a.g, a.b, w
  0x10  16  bx            bx.r, bx.g, bx.b, 0
  0x20  16  by            by.r, by.g, by.b, 0
  0x30  16  bz            bz.r, bz.g, bz.b, 0
```

The probe's irradiance for a unit normal `n` is
`E(n) = a + n.x × bx + n.y × by + n.z × bz`
(first-order spherical harmonics), per colour channel, in **linear** light
where 1 is a colour shown as it is (the scale of the vertex colours, `0x80`
= 1). `w` is the probe's validity, 0 to 1: 0 for a probe inside geometry,
whose light is meaningless. The four coefficients are stored **premultiplied
by `w`**. The fourth float of `bx`, `by`, `bz` is 0. A later version may
extend the rows (higher orders); a reader uses the fields it knows.

**Space.** Probe `(i, j, k)` sits at `origin + (i, j, k) × cell`: on the
corners of the cells, in the scene's world space, which is the game's space
(only clips carry the Z flip of the node animations; the volume does not).

**Lookup** at a world position `p` with normal `n`:

1. `g = (p − origin) / cell`, each component clamped to `0 … n − 1` of its
   axis; the 8 probes around `g` with their trilinear weights `t₁ … t₈`.
2. `E(n) = Σ tᵢ × Eᵢ(n) / Σ tᵢ × wᵢ`, where `Eᵢ` uses the stored
   (premultiplied) coefficients.
3. If `Σ tᵢ × wᵢ < 1e-4`, the volume gives nothing at `p`: the renderer uses
   the global ambient light there instead.

With one probe along an axis (`n = 1`), that axis has no interpolation.

**Errors** (the file is rejected, naming the block, the row and the field):
`IRRV` without `IRRP` or the reverse; `IRRV` with other than one row;
`IRRP` with other than `nx × ny × nz` rows; any `n` equal to 0; more than
2²⁴ probes in all (1 GiB); `cell` not finite or ≤ 0; an `origin` not finite;
`w` outside 0 … 1; a non-finite coefficient; non-zero bits in `flags` other
than bit 0.

**When it is used** is decided by the PC lighting, not by the file or the
bridge: always for new scenes; for a scene with `flags` bit 0 (a converted
scene) only with the option `[video] pc_indirect` (off by default), as the
lighting decides HDR.

**The bake** (the LGT side: the library `src/port/irrvbake/` and the command
`nuworld_irrv_bake <scene.GSP> -o <scene.irrv> [--sky r g b] [--cell c]
[--rays n] [--max-probes n]`) reads the GSP and casts the same rays from
every probe:

- Only the visible, opaque, non-sky nodes' meshes block rays.
- A hit sees the vertex colour (`k / 128`) × the material's alpha-weighted
  mean texel (untextured: 128/255), made linear with gamma 2.2 (the part of a
  colour above 1 is intensity and stays linear).
- A miss sees the sky (`--sky`, in the game's units; the LGT global ambient).
- A probe whose rays hit back faces is inside geometry: past 10 % of the rays
  its validity `w` falls, and at 35 % it is 0.
- The rays are projected on first-order spherical harmonics, cosine-convolved
  and divided by π, so a uniform sky of colour `c` gives `E(n) = c`: the
  volume can stand in for the global ambient.

**The `.irrv` file** the bake writes holds the two blocks one after the other,
each a 16-byte header (`id[4]`, `u16` version 1, `u16` flags 0, `u64` size)
followed by the block's bytes, table header included (rows, row size, rows).
`gsp_tool.py embed-irrv NAME.GSP NAME.irrv [-o OUT.GSP]` checks it with the
reader's rules and copies the blocks into the GSP as they are, replacing any
volume there; every other block is kept byte for byte, and the CRC is
rewritten when the file has one. `--remove` takes the volume out (giving back
the same bytes as before the embedding).

## 5. How the game uses a GSP (the bridge)

The game code was written for the PS2 scene structure `nugscn_s` and keeps
using it. One file, the **bridge** (`src/port/gscnpc_bridge.c`), makes that
structure from a GSP, so that the game finds the same instances, specials,
splines, animation state, materials and object bounds as with the `.GSC`.
Geometry and textures never pass through PS2 structures: the PC renderer draws
them (section 6).

### 5.1 Loading

It is on by default (`NUWORLD_SCENEPC`, section 7). In the game's `NuGScnLoad` /
`NuGScnLoadFix` (`src/port/nugscn.c`):

1. `nw_gsp_read(filename)` looks for `NAME.GSP` beside the `.GSC` the game
   asked for, in a level's folder or in `STUFF/` (the shared scenes: fonts,
   crates, fruit…) alike. It loads and checks the file (`src/port/gsp/file.c`) and refuses
   it, with a log line, if `INFO.sha256` is not the SHA-256 of the `.GSC` the
   file system serves for the current revision. A GSP converted from another
   revision never runs; the `.GSC` loads instead.
2. `nw_gsp_build` fills a `nugscn_s` (below).
3. The scene's textures get the game's texture numbers (`nw_texture_reserve`):
   slots without pixels, so that the game's material sort (`sort_pri`, then
   texture number) orders the materials as with the `.GSC`.
4. Texture animations are built into the game's list (`nw_gscn_texanims_pc`):
   for each `TXAN` row, the game's texture-animation record with the
   material, the frames' texture numbers and the ATS program found by name.
5. `nw_scenepc_create` copies the geometry, textures and materials for the
   renderer, which uploads them once on the render thread.
6. `nw_gsp_register` links the game's scene to the PC scene until the game
   frees it.

### 5.2 What the bridge gives the game

| The game uses | The bridge gives |
|---|---|
| `instances[]` | one `nuinstance_s` per node with an object, in `NODE` order: world matrix, flags, animation state |
| `specials[]`, `NuSpecialFind` | from `SPEC`, with name and instance |
| `splines[]`, `NuSplineFind` | from `SPLN`/`SPLP` |
| `nuinstanim_s` (AMT, `edanim.c`, OBT) | the `ANPL` state; the game changes it, the PC scene evaluates the clip |
| `instanimdata` (clip lengths the game reads) | from `ANIC` |
| `gobjs[]` | one per object, with its box and centre and no PS2 geometry |
| `mtls[]` | one `numtl_s` per `MATL` row: blend, test, filter, wrap, lighting mode, diffuse, ambient, sort order, UV animation, `fxid`, `special_id`, `fx1`–`fx4` from `fx_params` |
| `nametable` | the strings the game looks up |
| texture animations | the game's list, driven by the ATS scripts |
| the visibility table | from the `VIS*` blocks (5.4) |
| the irradiance volume (to the renderer) | from `IRRV`/`IRRP` (5.5) |

Because the game's materials exist, the game's material machinery runs
unchanged: draw streams per material, forced materials, multi-pass chains,
the material sort, and the effects that hook materials by `fxid`.

### 5.3 Updating

`NuGScnUpdate` (wrapped in `port/units.toml`) steps the players of a PC scene
by the rules of section 4, on the state the game may have changed, and writes
each animated instance's matrix from its clip and its parents. A `.GSC` scene
takes the game's own update.

### 5.4 Visibility

`visiLoadData` (wrapped) returns, for a PC scene, the game's visibility table
built from the scene's `VIS*` blocks by the steps of section 4, in host memory
owned by the bridge until the scene goes. `visiSetSplineKnot` and the rest of
the game's visibility code run unchanged on it. A `.GSC` scene takes the
game's own loader from the `.VIS`.

### 5.5 Drawing

The game draws scene objects in two ways: its instance loop, and directly
with `NuRndrGScnObj` and a matrix of its own (crates, fruit, vehicles,
specials). Both reach `nw_gsp_draw_object`, which records the object's meshes
for the PC renderer (section 6). Objects of a `.GSC` take the legacy path.

The bridge also hands the scene's irradiance volume (section 4) to the PC
lighting with `nw_rndr_pc_volume(const NwPcVolume *)` (`src/gfx/pcvolume.h`,
owned by the lighting): the `IRRV` row as it is, a pointer to the `IRRP` rows
and a serial that is new for each volume loaded. The volume belongs to the
frame being recorded: `nw_gsp_draw_object` passes it the first time a scene
with a volume draws in a frame, and a frame where no such scene draws has
none (the packet starts each frame without). The first scene drawn wins; a
frame normally draws one level scene. The bridge passes it whatever the
options: whether it is used is the lighting's decision. The rows stay valid
and unchanged while the scene lives (the render thread uploads them when the
serial changes).

### 5.6 Binding objects by name (OBT `obj 2`)

An authored OBT names what it moves ([obj-spec.md](obj-spec.md), section 3):
`instance` and `collision` resolve, in this order, to

1. **a node with exactly that name** (`nw_gsp_node_instance`): a GSP's `NODE`
   names; a `.GSC` has no names, but its instance N is node N of its
   conversion, so `node0012` resolves to instance 12 of a `.GSC` too and the
   same OBT works whether the level loads its GSP or its GSC. A node with that
   name but no object, or two such nodes, invalidate the load;
2. otherwise **a special with that name** (compared without case, as the game
   compares specials), unique and with an instance.

No other file is involved. (The early "GSP stub", a NuCorePC file with
signature `GSCP` and a `BIND` table that mapped OBT IDs to special names under
the same `.GSP` name, is gone; a reader that meets one reports "not a GSP0
file".)

### 5.7 Lifetime

The PC scene lives until the game frees its scene records; the bridge then
frees the PC scene, its visibility table and its registration, and the
renderer frees its GPU copy on its own thread. `NuGScnRemove` is skipped for
PC scenes (it would clear the game's material list for materials that were
never listed).

## 6. How the renderer draws a GSP

The renderer is native: OpenGL 3.3 core, ordinary vertex and index buffers,
RGBA textures with the hardware's filtering, blending and depth. It imitates
nothing of the PS2's GS, VU or VIF. It lives in `src/gfx/scenepc*.c` and
`assets/shaders/scenepc.{vert,frag}.glsl`.

### 6.1 Recording and drawing

- **Game thread** (`scenepc_rec.c`): for an object the game draws, after the
  camera clip test, one `NW_CMD_SCENEPC` command per mesh (then per sprite
  set) in the draw stream of the mesh's material, for each pass of the
  material chain, honouring the game's forced materials. The command carries
  the mesh, the object's matrix and, for a texture animation, which of the
  scene's textures the material shows now (`scenetex`). A forced material
  that is another material of the same scene (the 3D font: `font3d.c`
  colours its letters by putting the scene's material of that colour in
  place of the letter's own, by `game id`) is drawn as that PC material,
  with its texture; any other forced material is drawn as the game's.
- **Render thread** (`scenepc.c`): the game's packet is replayed in the
  game's order; each `NW_CMD_SCENEPC` binds the mesh's vertex array and the
  texture, sets the shader's mode from the material, and draws.

Positions and depth are in the same space as the legacy draws, so characters
and effects (still drawn by the legacy path) sort against the scene
correctly.

### 6.2 Shading modes ("kinds")

The shader's `u_kind`:

| Kind | Used for |
|---|---|
| 0 `baked` | `shading` 0, sprite sets |
| 1 `lambert` | `shading` 1 |
| 2 `lambert_add` | `shading` 2, and 5 in a frame without the PC world lights |
| 3 `lambert_alpha` | `shading` 3 |
| 4 `env` | `shading` 4, and the passes the game adds for specular (fx 0x02) and environment maps (fx 0x10) |
| 5 `unlit` | `shading` 6 |
| 6 `water`, 7 `water with its UVs` | the game's water passes (6.5) |
| 8 `glass` | the game's glass pass (6.6) |
| 9 `lit` | `shading` 5 in a frame with the PC world lights (below), and the objects the game lights with the PC lights of their own |

A pass the game adds with another material is drawn by the kind its program
implies. Colours are in the game's units: a texel at full under a vertex
colour of 0x80 is 1. An untextured draw shows the colour as written (0x80 is
mid grey).

**`lit`** lights each pixel with the level's PC lights in the world
(`assets/shaders/pcworld.glsl`, the LGT's world lights: ambient or the
scene's irradiance volume, the sun with its cascaded shadow, the local
lights of the pixel's grid cell with the spots' shadows, zones, local
ambients and shades), then the tone (`pctone.glsl`):
`colour = tone(albedo(vertex colour × diffuse) × albedo(texel) × light)`.
The normal and position go to the world through the draw's matrix; the
normal is turned toward the side the eye sees (two-sided materials). The
world lights exist only when the level's lighting runs in the PC profile
(`NUWORLD_LIGHTPC=pc` or the level's `.LGT` `mode pc`); otherwise `lit`
falls back to `lambert_add`, lit per vertex.

The objects the game draws itself from a PC scene (crates, fruit and the
other `STUFF/` and level objects it lights as objects) carry the PC lights of
the object in their command, as a legacy object does. In the PC profile they
are drawn `lit` too, with the albedo rule of the PC-light path for legacy
objects (`gfx/pclit.c`): a `TRIC` material (`lambert_add`) adds the vertex
colour to the light times the diffuse; a `TRICDV` material multiplies the
light by the vertex colour:
`colour = tone((light_in(emit) + albedo(lit) × light) × albedo(texel))`.

**Shadows** (the lighting's `gfx/pcshadow.c`, PC profile only). A PC scene
is the level to the shadows: every mesh of the scene's own first pass that is
opaque and writes depth (not water, glass, a sprite set or a mesh flagged
"no shadow") is drawn into the sun's "everything" cascades and the spots'
maps (`scenepcdepth.*.glsl`, cut-out materials keep their holes); an object
the game lights itself is a moving object and goes into the "moving objects"
layers too. Receiving: `lit` reads every layer; the other opaque, untested
meshes are darkened afterwards by the moving objects' layers, as the legacy
level's draws are (`nw_pcshadow_receive_scene`), since their own shadows are
baked in. The program's samplers sit on
fixed units: texture 11, frame copy depth 6, volume 7–10, sun shadow 12,
spot shadows 13, world lights 14, cells 15.

### 6.3 Textures, filtering, LOD and alpha

The material's filter, mip mode and wraps map to the sampler (`GL_LINEAR`,
`GL_LINEAR_MIPMAP_LINEAR`, `GL_CLAMP_TO_EDGE`, `GL_MIRRORED_REPEAT`…). With
`lod 1` the shader samples the level `base + scale × log2(w)` explicitly.
Alpha is the texel's alpha × the texture's alpha scale × the vertex alpha.
The alpha test is a `discard` with the game's comparison and reference; a
depth-cutoff material draws in two passes (6.4). Blending uses the game
material's equation and factors.

### 6.4 Order and passes

Draw order is the game's: materials by `order`, texture number, row; within a
material, the order objects were drawn. Depth-cutoff materials draw the
pixels at or above the cutoff with depth writes, then the pixels below without
(`nw_mtl_passes`). **Sorted meshes** (flag bit 0) are re-indexed for every
draw: their triangles are ordered far to near by the distance of their centre
along the view (a 64-bit key, `qsort`) into a scratch index buffer.

### 6.5 Water

The game's water materials (`fx` 0x04, 0x84–0x86) are drawn with the game's
passes: the game's water code (`nuwater.c`) still builds the per-frame wave
table and material constants; the PC renderer reads them.

- **Refraction pass**: a copy of the frame so far (one `glBlitFramebuffer` per
  run of water draws) mapped to the screen at the pixel's corner (as the
  game's mapping, which softens it by half a pixel), moved by the waves'
  offset × the material's scale.
- **Layer pass**: the scene's water texture, moved by the waves.
- **Vertices**: lifted in `y` by their wave (`VELM` use 6 selects the wave).

`initWater` (overridden in `src/gfx/nuwater.c`) finds water objects in PC
scenes too, and skips the game's own frame grab, which nothing reads.

**Enhanced water** (option, off by default; 7): the frame copy also takes the
depth buffer, read back as distance along the view.

- *Refraction*: no bending where the water thins out at a shore (`SHORE`), and
  none from what stands in front of the water (posts, Crash's legs), which
  retail bends in; the bottom darkens with depth (`DEEP`).
- *Layer*: thin over the shallows (the bottom shows), its own colour in the
  deep, stronger at grazing angles (Fresnel on the surface's true facing, at
  most ×1.6 because the disc's layer is a faint pattern), soft at the shores
  with foam along them (`FOAM`), sun glints from the draw's first light (or a
  high default sun) on the relief of its texture (`BUMP`), added only for
  blend-over materials.
- *Ripples*: procedural, no texture. Four octaves of gradient noise on the
  surface's own plane (level water or a waterfall alike), the longest
  `RIPPLE_SIZE` 1.6 units, each next one about half and turned, drifting with
  the material's texture scroll (UV animation mode 2, carried to the surface
  through the pixel's UV derivatives) or, on still water, a light wind
  (`WIND`). They tilt the surface for Fresnel and sun glints (`RIPPLE`) and
  bend the refraction (`REFRACT`, a part of the screen). Octaves smaller than
  about a pixel fade out instead of shimmering. They move with the frame's
  game time (the vblank count), so captures repeat.
- Tunables are constants in `scenepc.frag.glsl` (`SHORE 0.35`, `DEEP 3.0`,
  `FOAM 0.3`, `BUMP 2.5`, `RIPPLE 1.0`, `RIPPLE_SIZE 1.6`, `REFRACT 0.012`,
  `SKIN 0.15`, `RING 2.0`, in game units of about a metre).
- *Skins*: a layer laid on a bed at about its own height (`COLD_B`'s lake)
  is thin everywhere, so the depth rules alone would make all of it a shore:
  clear, unbent, foamy. A pixel looks at eight points on a ring of `RING`
  (2) units around it, the water's distance there carried along its plane;
  when nothing within the ring is deeper than `SKIN` (0.15 units), the
  water is a skin. A skin keeps the level's own surface and its bending all
  over, with the ripples and glints, and no foam. Land or a character in
  front of the plane counts as no depth; the sky or a gap far behind it is
  left out. The debug view shows a skin as half blue.
  `NUWORLD_WATER=debug` shows thickness (red), Fresnel (green) and foam (blue)
  instead of the layer.

### 6.6 The other game effects (`game fx`)

| fx | Game effect | PC renderer |
|---|---|---|
| 0x01 (and 0x03) | glass (`glass.c`, `GlassGivenMaterial`) | kind `glass`: the frame copy, moved by the normals as an environment map's UVs × the glass strength, under the material's colour |
| 0x02 | specular | the game adds an environment-map pass; drawn as kind `env` |
| 0x04, 0x84–0x86 | water | 6.5 |
| 0x08 | flickering palette | nothing to draw: empty in retail |
| 0x10 | environment map | drawn as kind `env` |

Glass is on the disc in `HUB`, `AVALANCH`, `CASTLE_C`, `COLD_A`, `COLD_B`,
`SNOW`, `FIRE_B`, `SPACE_B`.

### 6.7 Texture animations

The game's texture-animation code (driven by ATS) changes the game material's
texture number each frame. When recording, if that number is not the
material's own texture, the command carries the PC texture with that game
number (`nw_scenepc_texture_of`), and the renderer binds it.

## 7. Options and switches

| Switch | Values | Effect |
|---|---|---|
| `NUWORLD_SCENEPC` (environment) | `on` (default, also when unset), `off`, `check` | `on`: a scene loads its GSP when there is one made of its `.GSC` (the SHA-256 rule, 5.1); otherwise the `.GSC`, so a data folder without GSP files plays as before. `off`: the `.GSC` only. `check`: the game uses the `.GSC`, and the bridge builds the GSP's structures apart and compares them (section 9.2). The same rule as the other PC files (`NUWORLD_PTLPC`, `NUWORLD_GRASSPC`): used wherever they are there. |
| `[video] water` (settings), Video menu → Water | `false` (Retail, default), `true` (Enhanced) | enhanced water (6.5), PC scenes only |
| `NUWORLD_WATER` (environment) | `retail`, `enhanced`, `debug` | overrides `[video] water`; `debug` shows the enhanced water's terms |
| `NUWORLD_OBJPC` | `off` | disables OBT/OBP (not GSP-specific) |

Quality options on converted scenes are all **off by default**; each is turned
on by the player.

## 8. Converting the disc's scenes

The converter lives in the editor repository (`crashWoCEditor`, standard
library only): `gsp_format.py` (read/write with every check), `gsp_convert.py`
(from `.GSC` + `.VIS`), `gsp_tool.py` (command line). It builds on the
editor's PS2 decoders (`gsc_scene.py`, `gsc_tex.py`, `anp_ani.py`).

### 8.1 Which bytes

The converter reads the `.GSC` **as the game's file system serves it**, not
the raw disc file: the "late" revision the game usually plays changes 11
scenes of the PAL 1.03 disc (for example `CASTLE`'s cameras), adds one
(`FIREBALL/FIRE.GSC`) and changes 4 `.VIS`. Export the revision's files with
the port's tool, then convert and verify them:

```text
build/<dir>/nuworld_vfs_export.exe <data dir> <1.03 | late> <out> GSC VIS
python gsp_tool.py verify <out> --out <gsp folder>
```

`nuworld_vfs_export` (`tools/vfs_export.c`) applies the same SHA-256 checks as
the game. The resulting `.GSP` files go beside the `.GSC` files of the
installed data (or of an overlay, with the same key).

### 8.2 What it writes

- textures in disc order, `rgba8` with the palette's bytes and alpha scale
  `255/128`, with their levels;
- materials in disc order, with the fields of section 4;
- per disc geometry piece a mesh: the vertices decoded from the VIF
  (position, UV, colour, normal where present), the strips' triangles in
  order, equal vertices once; water meshes in the water format;
- objects; nodes in instance order (plus the animated instances' parents, at
  the end); specials; splines;
- clips from `ALIB` (node 0's curve set, the only one the game reads), in the
  scene's space (section 4: `rx`, `ry`, `tz` negated), and players from
  `IABL`;
- texture animations from `TAS0`;
- visibility from the `.VIS`.

A case the format cannot express is a **converter error**, never silent: a
material with values the disc does not use (`cull`, `zmode`, `fx` non-zero, a
transparent material whose test is not "≥ cutoff, failing pixels write colour
only"), a second sub-object, an unknown block. (The five opaque materials with
the test "never" do not count: on the PS2 the test only applies with blending
on.) `FINAL.GSC` (truncated after `TAS0`) and `TITLESPL.GSC` (empty) give
scenes without geometry and a note.

### 8.3 What is not carried, and why it does not matter

| Disc field | Why |
|---|---|
| the materials' GS registers (0x120 bytes), raw `K`/`L`, `power` | rebuilt from `MATL`; `power` is never read |
| `fill`, `date`, `datm`, `uvmode`, `shade` | the same in all 4,014 materials (0, 0, 0, 0, 1) |
| the sub-object and its origin | always one |
| objects' radius | always 0 (game bug) |
| instances' `room_group`, `special_flag` | always 0 |
| the `colourref` block | in no file |
| strips' degenerate triangles | never drawn |
| specials' matrices | the game rewrites them from the instance's |
| the sign of the zeros in the matrices' fourth column (−0 in many instances) | the 3 × 4 matrix has no such column; the game only reads it in sums and products where −0 and +0 give the same value |
| DMA bytes, palettes, swizzling | the PS2's machine format |

## 9. Verification and measurements

Three levels of verification, all repeatable.

### 9.1 The data, to the byte (`gsp_tool.py verify`)

On every scene of the served revision (67 in "late"): two conversions give the
same bytes; the file read back is the document written; every triangle, texel,
node (world matrix, bit for bit), special and spline is what the port decodes
from the disc; every clip channel sampled every half frame is within 1e-5 of
the game's value **in the game's space** (with the Z flip of section 4).

### 9.2 The game, in C (`NUWORLD_SCENEPC=check`)

The game loads the `.GSC`; the bridge reads the GSP, builds its structures
apart and compares, writing the differences to the log (`gsp check …`):

1. **records**: counts, every instance (matrix bit for bit, object,
   visibility, animation state and length), special, spline, object box and
   material;
2. **animation over time**: the game's own `NuGScnUpdate` on the `.GSC`'s
   instances and the bridge's update on the GSP's, side by side for 3,600
   steps of `dt = 1` and then 2,400 steps of `dt = 0.35` (the scene manager's
   fractional rates), every instance treated as on screen, each run from the
   scenes' initial state; time and flags must be equal bit for bit, matrices
   within 1e-3 (relative: `|a − b| / max(1, |a|)` per element). The check,
   and only the check, imitates the first two PS2 habits of section 4 on the
   GSP side (the waiting frame carried over from the instance before, the end
   read at `length − 0.01`), so what remains is angle truncation alone; a
   waiting clip first in its pass is not compared (the PS2's value there is
   unknowable) and is counted as "waiting poses unknown". The game's scene is
   restored afterwards;
3. **visibility**: the table the game builds from the `.VIS` against the one
   the bridge builds from the GSP, set by set.

The expected result per level is "the same", except materials with glass or
specular (`fxid` 1 and 3), which the game's effects change after loading.

### 9.3 The image (captures)

Captures of the same frame with `NUWORLD_SCENEPC=off` and `on`, compared with
`tools/image_parity.py` under the project's parity rules: ±2/255 per channel,
a near-zero mean error, no area of differing pixels, pixels past the limit
only on the edges of cutoff materials, positive controls, one GPU only (two
GPUs round differently). `--brighter 6` accepts the known, documented
deviation where the legacy path is up to 6/255 darker (the GS's truncation).

### 9.4 Results (December 2026)

- **Data** (9.1), converter 1.1, late revision: 67 of 67 scenes equal
  (levels and `STUFF/`). 230.6 MB of `.GSC` become 374.8 MB of GSP (no
  compression); 6,143,103 strip vertices become 4,359,736 indexed ones
  (−29%); 4,247,775 triangles. On the PAL 1.03 disc: texture bytes 47.5 MB →
  162.5 MB `rgba8` (3,131 textures, 2,154 distinct: a shared library by hash
  would save 28%); visibility in 13 scenes (193 zones, 192 associations). In
  memory, `CASTLE` takes about 8.7 MB of vertices and indices on the GPU
  (184,088 vertices of 40 bytes, 223,035 triangles) against 10.8 MB before,
  with no superbuffer and no copy of the DMA bytes.
- **Game, records** (9.2): every level loads; all scenes equal except the
  glass/specular materials noted above.
- **Game, animation over time** (9.2): 21 scenes with animated nodes (20
  levels and `LOGOS`, 798 animated instances): time and flags equal at every
  step; matrices within 3.0e-4 (`COLD_A`; every other scene within 2.0e-4,
  i.e. one to three angle steps). Waiting poses not compared: 1,528 steps in
  `SNOW_B`, 425 in `S_BALLS`, 112 in `WEATHER`. Without the imitation of the
  two habits, the largest differences were 0.13 (`CASTLE_A`, a waiting
  clip showing a neighbour's frame) and 1.1e-3 (`CASTLE`, a clip's end).
- **Game, visibility** (9.2): the 14 levels with a `.VIS` (`VOLCANO`,
  `WATER`, `EARTH`, `JUNGLE`, `CASTLE`, `GARDEN`, `TOONARMY`, `FIRE_R`,
  `CASTLE_C`, `WESTERN`, `DROID`, `CAST_BUG`, `BALLSOF`, `SNOW`): every
  spline, point and set the same.
- **Image** (9.3): at frames 150–200 on every level (0–38 and 43), no legacy
  pass left undrawn. Past the limit only: particles, random effects (sparks,
  the hub TV's static, which changes every frame in both paths), animated
  surfaces under water and `FIRE_FLY`'s sea light streaks (ΔE up to 14 on a
  dark sea, same look). `castle_c`, `western`, `snow`: no pixel past Δ2;
  `jungle`: groups of Δ1.0–3.8 on near ground (mip level: the hardware's
  trilinear against the GS's steps, which is not imitated). Glass brought
  `HUB` from 2,435 to 812 pixels past the limit (the rest is the TV's static).
  Levels 35 and 39–42, 44, 45 are not playable levels (warp room cycling, or
  not on the disc).
- **Image over time** (9.3): captures at frames 120, 300 and 600 of the
  levels with the most animated nodes (`volcano`, `avalanch`, `jungle`,
  `garden`, `toonarmy`, `castle_a`, `castle_c`, `s_balls`) give the same
  results at every frame as at 150–200: no difference grows as the clips
  play. `avalanch`, `toonarmy`, `castle_a`, `castle_c`, `s_balls`: no pixel
  past the limit (ΔE ≤ 1.74). `jungle`: the near-ground mip groups (ΔE ≤
  3.83, 5–6 pixels). `volcano`: 16–22 pixels (ΔE ≤ 2.65). `garden`: 165–255
  pixels, all on the fireflies (random) and on the dark water under the
  bridge, where the GSP is a few levels brighter (6,6,5 against 7,10,10); the
  bird beside it and the animated nodes look the same in both.
- **Performance**: GPU time of one whole frame's draw list at frame 300
  (the run repeated 3 times between two pixel reads; median of the last 6
  averages of 30), legacy path → GSP:

  | Level | NVIDIA RTX 5060 Laptop, scale 4 | Intel iGPU, scale 2 (three runs, off and on back to back) |
  |---|---|---|
  | `jungle` | 4.32 → 2.61 ms (−40%) | −27%, −32%, +6% |
  | `castle_c` | 2.81 → 2.04 ms (−27%) | −18%, −4%, +4% |
  | `western` | 3.67 → 2.15 ms (−41%) | −24%, −45%, −25% |
  | `snow` | 2.23 → 1.40 ms (−37%) | −16%, −17%, −25% |
  | `toonarmy` | 2.96 → 2.15 ms (−27%) | −33%, −1%, −20% |

  The Intel GPU changes its clock between runs (the third run is the
  fastest in both modes: `jungle` 12.3 → 13.1 ms there, against 18.4 →
  13.4 ms in the first), so only its sign over many runs is meaningful: the
  GSP is faster on every level but at its highest clock on `jungle` and
  `castle_c`, where the two are within 6%. The GSP path samples `rgba8`
  textures with the hardware filter, where the legacy path decodes palettes
  and emulates the GS's bilinear filter in the shader, and draws indexed
  meshes from buffers uploaded once; how much each part gives was not
  measured separately.

## 10. Tools and commands

**Editor** (`crashWoCEditor`, portable Python in `python/`):

```text
python gsp_tool.py dump NAME.GSP [--nodes]     # summary; --nodes lists nodes and specials by name (for OBT)
python gsp_tool.py convert NAME.GSC [-o NAME.GSP] [--vis NAME.VIS] [--no-crc]
python gsp_tool.py verify <folder | NAME.GSC ...> [--out <folder>]
python gsp_tool.py embed-irrv NAME.GSP NAME.irrv [-o OUT.GSP]   # or --remove: the irradiance volume (section 4)
python -m unittest tests.test_gsp
```

**Port** (built with the project's CMake; on Windows with clang64 on `PATH`):

```text
nuworld_vfs_export.exe <data dir> <1.03 | late> <out> GSC VIS      # the revision's scene files
nuworld_test_gsp.exe [folder]                                      # ctest "gsp": reader tests; with a folder, loads every .GSP
nuworld_irrv_bake.exe NAME.GSP -o NAME.irrv [--sky r g b]          # the irradiance volume's bake (LGT side)
NuWorld.exe --data-dir D --level N --capture F --capture-dir C     # a capture at frame F
NuWorld.exe --data-dir D --level N --dump F --dump-dir C --dump-no-heap   # headless: runs to frame F, no window
python tools/image_parity.py a.png b.png --brighter 6 --map map.png
```

Set `NUWORLD_SCENEPC=off|check` and `NUWORLD_WATER=…` in the environment for the
runs above. For headless test runs also set `SDL_AUDIODRIVER=dummy`.

## 11. The code, and bringing GSP to another checkout

### 11.1 Map of the code

| Piece | Files | Notes |
|---|---|---|
| reader and rules (pure C, no game headers) | `src/port/gsp/nugscnpc.h`, `file.c`, `scene.c` | library `nuworld_gsp`; uses `nuworld_nuanimpc` for curves and rigid transforms and NuCorePC for errors and the arena |
| the bridge (the only file that knows both sides) | `src/port/gscnpc_bridge.h`, `.c` | registry scene ↔ PC scene, `nugscn_s` building, update, visibility, node names, `check` |
| game hooks | `src/port/nugscn.c` | `NuGScnLoad`/`LoadFix`, `NuGScnUpdate` and `visiLoadData` wrappers, texture numbers, texture animations |
| unit treatment | `port/units.toml` | wraps `NuGScnUpdate` (`nu3d/nugscn`) and `visiLoadData` (`game/visidat`); `initWater` override (`nu3d/nuwater`) |
| renderer, game thread | `src/gfx/scenepc_host.c` (copy for the GPU), `scenepc_rec.c` (recording) | built into the game library |
| renderer, render thread | `src/gfx/scenepc.c`, `scenepc_internal.h`, `scenepc.h`, `scenepc_option.h` | |
| shaders | `assets/shaders/scenepc.vert.glsl`, `scenepc.frag.glsl` | `lit` includes the lighting's `pcshadow`, `pcvolume`, `pctone`, `pcworld` `.glsl` |
| irradiance volume | reader `src/port/gsp/file.c`; hand-off in the bridge; bake `src/port/irrvbake/`, `tools/irrv_bake.c`; runtime `src/gfx/pcvolume.c` | the bake and runtime are the lighting's (LGT) |
| shadows | `src/gfx/pcshadow.c` (the lighting's: PC scene commands cast and receive), `nw_scenepc_casts`, `nw_scenepc_bounds`, `nw_scenepc_cast` in `scenepc.c`, `assets/shaders/scenepcdepth.*.glsl` | |
| packet command | `src/gfx/packet.h` (`NW_CMD_SCENEPC`, `scenetex`), `src/gfx/backend.c` | |
| water | `src/gfx/nuwater.c` (`initWater`) | |
| texture numbers | `src/gfx/nutex.c` (`nw_texture_reserve`) | |
| settings | `src/frontend/settings.{h,c}` (`[video] water`), `src/frontend/video.c` | |
| OBT binding | `src/port/objpc_native.c` | section 5.6 |
| file system | `src/vfs/vfs.c` | an overlay may add `.GSP` beside an existing `.GSC` |
| repository guard | `tools/deny_gamedata.py` | `GSP0` files are game-derived: never committed |
| revision export | `tools/vfs_export.c` | |
| tests | `tests/c/test_gsp.c`; editor `tests/test_gsp.py` | |

The design keeps the new system apart from the legacy one: the GSP library
knows nothing of the game; the bridge is the only crossing; the game's code
is not edited (the decompilation is changed only through the port's patch
series and unit table).

### 11.2 Bringing it to another checkout

1. **The library**: copy `src/port/gsp/` with NuCorePC and NuAnimPC (or
   replace their few uses: error reporting, an arena allocator, hermite
   curves, the rigid transform). It builds as plain C with no other
   dependency. Run `nuworld_test_gsp` on a folder of converted scenes.
2. **The data**: convert the target revision's scenes with the editor
   (section 8) and verify them. Check `INFO.sha256` against the `.GSC` your
   loader serves; a different revision needs its own conversion.
3. **The bridge**: port `gscnpc_bridge.c` to your scene structure. Keep its
   rules: one instance per node with an object, in node order; animated
   instances through their parent; materials as the game's own records;
   texture numbers matching the game's sort.
4. **Hooks**: load (choose GSP or GSC by the SHA rule), update, visibility,
   object drawing, scene removal. Wrap; do not edit the game's code.
5. **The renderer**: any API with vertex/index buffers, RGBA textures,
   blending, depth, and a frame copy. Follow section 6: the kinds, the
   two-pass cutoff, the order, sorted meshes, water, glass.
6. **Verify** with section 9: records and animation over time and visibility
   in check mode, then captures on one GPU.

## 12. Status, future work and open decisions

Done (December 2026, not yet committed): the specification; the converter and
verifier; the C reader; the bridge with check mode (records, animation over
time, visibility); the native renderer (meshes, sprites, water, enhanced
water, glass, sorted meshes, texture animations); OBT name binding and the
removal of the `GSCP` stub; the checks of all levels and the benchmark.

Also done: the shared `STUFF/` scenes load as GSP too; indirect light end
to end (the reader's checks, the bridge's hand-off, `gsp_tool embed-irrv`,
the LGT bake and lighting; tried on `WESTERN`: 139 × 12 × 142 probes baked
in 2.4 s, 15 MB); `shading` 5 drawn per pixel (kind 9 `lit`); the PC
shadows cast and received by PC scenes, and the game's objects of a PC scene
lit per pixel as legacy objects are; `NUWORLD_SCENEPC` on by default; the
3D font's colours (forced materials of the same scene); procedural ripples
on the enhanced water.

Still to do:

- **Installation**: convert at install time, as ANP and CSP do (today the
  scenes are converted by hand with the editor).
- **Editor and Blender**: a glTF bridge for GSP, as for CSP/ANP.
- **New-level blocks** (reserved tags, section 4), normals and tangents from
  the user's optional Xbox ISO, normal maps and the other `MATL` maps in the
  `lit` shading (today the base texture only).
- **Water, later**: painted flow maps (today the flow is the material's
  scroll or the wind); reflections: screen space first, cubemaps as the
  fall-back (captured per level, or optional assets from the user's Xbox
  disc, never in the repository), planar only if those are not enough.
- **`COLD_B` water**: with `NUWORLD_SCENEPC` on, the refraction differs from
  the `.GSC` along the edges of what the water shows (bands of 1–2 pixels,
  about 3,500 pixels past the limit at frame 200); not yet explained.
- **Warp room (level 37)**: the TV static and the side columns differ
  between `NUWORLD_SCENEPC` off and on (about 750 pixels past the limit at
  frame 200); the rest of the room matches. Not yet explained.

Decisions closed in December 2026:

- **The CRC** is written by every tool that makes a GSP (the converter, the
  bake's embedding, the future installation) and checked by the reader when
  the header says it is present; a file without one is accepted, so a file
  edited by hand still loads. Cost measured: the reader loads 340 MB of GSP,
  CRC included, in 1.1 s; the largest level (`WESTERN`, 13.5 MB) spends about
  45 ms on it, once, at load. `gsp_tool convert --no-crc` is for tests only.
- **Texture and UV animations at 50 or 60 Hz**: nothing in the file depends
  on it. Times are in game frames, and the counter that drives them (ATS and
  `NuMtlAnimate`) is the game's own, so a GSP animates at whatever rate the
  revision plays, exactly as its `.GSC` does.

## Appendix A: the disc's `.GSC` and `.VIS`

For readers who need to know what the converter reads.

```text
RNC\x02  u32 BE unpacked size, u32 BE packed size, CRC            18 bytes (optional)
"NU20"   s32 size (negative = container), version 6, 0
blocks   {tag, s32 size including the header}, always in this order:
  NTBL   names (strings by offset; lower-cased on load)
  TST0   textures: native PS2 records aligned to 128 bytes
  MS00   materials: numtl_s of 0x1D0 bytes, used in place
  TAS0   texture animations (optional)
  OBJ0   geometry: DMA/VIF chains for the VU1
  INST   instances: nuinstance_s of 0x50 (matrix, object, flags, room_group)
  IABL   instance animations (optional)
  ALIB   animation curves: the only block with relative pointers
  SPEC   specials: nuspecial_s of 0x50 (matrix, instance, name)
  SST0   splines: {u16 points, name, vec3 points}
```

The game's loader unpacks the RNC **into the superbuffer** and uses the file in
place, writing pointers over indices.

**Geometry** (`OBJ0`): object → one sub-object → geometry pieces, each a
material and a DMA chain (mesh) or a face-on sprite set. Inside the chain is
the **VU1 program**: batches of at most 42 vertices, triangle strips restarted
by the ADC bit, a vertex in three quadwords. Positions are 4 floats (78% of
batches) or int16 + offset (22%), with the normal's `nx` and the ADC bit packed
into `w`; UVs are int16 × 4096 (with 4 components they also carry `ny`, `nz`);
colours are RGBA8 with **0x80 = 1.0** (pre-lit, up to ×2); no indices (1.45
vertices per triangle). "OT" pieces are CPU-sorted triangles (78 in all). No
skinning or blend shapes in scenes.

**Textures**: GS records, **already swizzled** for VRAM: 8- or 4-bit with a
palette (3,037 of 3,131), a few CT32/CT24. Largest side 512; 3,112 of 3,131
have no mips.

**Light**: 3,734 of 4,014 materials are pre-lit (vertex colour only); the
other 280 are Lambert with the three fixed lights of `SetLevelLights`. No
lightmaps.

**`.VIS`** is not a PVS nor portals: it is **visibility bound to the camera
rails**.

```text
s32 version (-1), s32 nbounds
nbounds × {s32 n, n × vec3}               polygons in the XZ plane
s32 nassoc × {visspline, bndspline, from, to}
u32 nnames + the camera splines' names (weecam_mid_00, ...)
```

The game tests every instance's centre against every polygon at load and
keeps a bitset of instances per rail stretch; every frame, from the rail and
point where the camera is, it writes `visitest` on all instances. 13 levels
use it, all in world A.

Disc totals (66 files): 118 MB packed / 230 MB unpacked; 3,131 textures,
4,014 materials; 36,378 objects, 63,465 geometry pieces; 6.13 M strip
vertices, 4.24 M triangles; 41,830 instances (805 animated); 1,722 specials;
659 splines. `FINAL.GSC` is truncated after `TAS0`; `TITLESPL.GSC` is empty;
levels 0x27/0x29 look for scenes the disc does not have.

## Appendix B: why a new format, and the decisions behind it

The `.GSC`'s limits on PC:

1. **The console's program is in the file**: geometry is a VU1 program,
   textures a GS VRAM image, materials carry 0x120 bytes of GS registers. A
   port must decode the VIF at every load and emulate the GS at every pixel
   (the emulated bilinear filter was about half the frame on an Intel GPU).
2. **No indices**: strips repeat vertices (`CASTLE` −36% with indices).
3. **PS2 precision**: UVs in 1/4096 between −8 and 8, int16 positions,
   8-bit colours with 0x80 = 1, normals in pieces.
4. **Textures without mips** and without real filtering.
5. **Fixed ceilings**: an 18 MiB superbuffer for the whole level, 1,024
   texture slots in the whole game, 256 animations per `ALIB`, 32 scenes in
   the world.
6. **Geometry twice in memory** (DMA bytes kept after conversion).
7. **A memory image**: pointers written in place, version guessed, no content
   signature.
8. **Poor naming**: instances and materials have no names; bindings by index.
9. **Visibility bound to the retail camera.**
10. **Inherited bugs** (objects' radius always 0).

Decisions taken (2 December 2026):

1. File `.GSP`, container `GSP0` (its own container, not NuCorePC: large
   aligned blobs, a CRC, extensible tables).
2. Textures inside each GSP as `rgba8`, **pixel-identical** to the PS2 texels;
   a shared library by hash later, sharing only identical bytes.
3. Sources: the PS2 files first and sufficient; the user's Xbox ISO optional
   (true normals and tangents where meshes match, high-resolution textures
   only as a quality option; Xbox geometry never replaces PS2 geometry).
4. Quality options on converted scenes all **off** by default.
5. Parity: data exact to the byte; image through the native pipeline within
   ±2/255 under the strict test.
6. Instances: the 3 × 4 matrix copied exactly; node animations in
   translation, rotation and scale.
7. Sky and fog in `NAME_PC.SKY` (the first procedural sky stylised).

No compression (the scenes load with a few copies and no decoding); the
`.VIS` folded in; indexed meshes; a declared vertex format with the position
in its own stream; vertex colour optional (converted scenes keep their baked
light, new scenes use the PC lights).
