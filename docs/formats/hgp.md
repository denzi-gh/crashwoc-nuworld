# HGP 1.0: character and object models

`.HGP` (signature `HGP0`) is the PC model file of NuWorld. It replaces the
disc's `.GHG` for everything that has a skeleton: Crash and Coco, enemies,
bosses, vehicles, crates, cutscene actors, the title logo. One file holds one
model: its skeleton, its geometry, its materials and textures, and the
points and shapes the game's code asks for.

A level's static world is a scene ([GSP](../gsp-spec.md), replacing `.GSC`);
animation clips are [ANP](anp.md); lights are [LGT](lgt.md). HGP shares its
container and several blocks with GSP, byte for byte, because the engine has
always built a model as "a scene plus a skeleton" (section 3).

**Status (2026-12-06): complete for the game as it is, not committed yet.**
All 238 disc models convert and come back identical; the game reads `.HGP` in
place of `.GHG` (or without it) and draws it with its own renderer; glTF and
Blender edit it. Section 11 has the details, the limits and the known
problems.

## How to read this document

| If you want to… | Read |
|---|---|
| understand what a model file contains | section 1 |
| write or read `.HGP` files | sections 1 and 4 (4.16 is a complete Python writer) |
| know how a disc model maps onto the format | the **Converted files** notes in section 4, and section 2 |
| know why the format looks the way it does | sections 2, 3 and 10 |
| work on the game's loader or renderer | sections 5 to 7 |
| edit models in Blender or through glTF | section 8 |
| know what is done, what is not, and how it was checked | section 11 and appendix A |

## Contents

1. [Overview](#1-overview)
2. [The disc's `.GHG` and what limits it](#2-the-discs-ghg-and-what-limits-it)
3. [What the later engines did](#3-what-the-later-engines-did)
4. [HGP 1.0 specification](#4-hgp-10-specification)
5. [Lighting](#5-lighting-keeping-the-look-then-improving-it)
6. [Shadows](#6-shadows)
7. [In the game](#7-in-the-game)
8. [Tools: glTF and Blender](#8-tools-gltf-and-blender)
9. [Phases](#9-phases)
10. [Decisions](#10-decisions)
11. [Status](#11-status-2026-12-06)
- [Appendix A: verification record](#appendix-a-verification-record)

## 1. Overview

### 1.1 The pieces of a model

A model is a **skeleton** of joints, with **geometry** hung on it, painted by
**materials**. Everything else in the file describes one of those three, or
names something the game's code needs to find.

| Concept | What it is | Block |
|---|---|---|
| joint | a bone: a name, a parent, a rest position. Parents come before children | `JNTS` |
| locator | a named point fixed to a joint: a hand, a foot, where an effect or a held object attaches | `LOCS` |
| role (slot) | a number the game's code asks for ("joint slot 3", "locator slot 0"), mapped to a joint or a locator | `ROLE` |
| layer | a named group of parts the game shows or hides together (Crash draws two, every other model one) | `LAYR` |
| part | one draw: triangles with one material, one vertex format and one binding (rigid or skinned) | `PART` |
| vertex format | which values each vertex holds (position, normal, UVs, colour, joints, weights) and where | `VFMT`, `VELM` |
| vertex and index data | the raw bytes of every part | `VBUF`, `IBUF` |
| material | how a part is shaded, blended, tested and textured | `MATL` (+ `PBRM`) |
| texture | an image, embedded in the file | `TEXR`, `TEXD` |
| texture animation | a material whose image changes over time, driven by an ATS script | `TXAN`, `TXAF` |
| blend shape | per-vertex offsets mixed in by weight (faces, squashes) | `SHAP`, `SHPR`, `SHPD` |
| proxy | a simple shape on a joint (ellipsoid, cylinder, sphere, mesh) for shadows or collision | `PRXY`, `PRXM`, `PRXV` |
| model sky | the model's own reflection cubemap, for physical materials | `ENVM` |
| file info | where the file came from, the model's bounds | `INFO` |
| strings | every name in the file | `STRS` |

How the blocks point at each other (an arrow is "holds a row number of"):

```text
LAYR ──► PART (a range)            PART ──► LAYR, MATL, VFMT
     └─► SHAP (a range)                 ├─► VBUF (up to 3 offsets), IBUF (1 offset)
                                        └─► JNTS (rigid parts only)
SHAP ──► SHPR (a range) ──► PART, SHPD (a range of vertex deltas)
VFMT ──► VELM (a range)            MATL ──► TEXR (base, normal, emissive, ORM)
JNTS ──► JNTS (parent)             TEXR ──► TEXD (offset and size)
LOCS ──► JNTS                      TXAN ──► MATL, TXAF (a range) ──► TEXR
ROLE ──► JNTS or LOCS              PRXY ──► JNTS, PRXM ──► PRXV
PBRM ──► MATL                      ENVM ──► TEXR (a cubemap)
every name ──► STRS
```

### 1.2 Rigid and skinned parts

Every part is bound one of two ways, and the binding decides how its vertices
move:

- A **rigid** part belongs to one joint. Its vertices are stored in that
  joint's space and move with it, like a helmet on a head. It has a joint
  number and no per-vertex joints.
- A **skinned** part belongs to the whole skeleton. Its vertices are stored in
  model space, in the bind pose, and each one carries up to four (or eight)
  `(joint, weight)` pairs saying how much each joint pulls it.

On the disc both kinds are common: 2,081 rigid and 2,914 skinned pieces.
Blend shapes apply to both, always before the joints move the vertex.

### 1.3 The file at a glance

```text
┌──────────────────────────────┐
│ header, 64 bytes             │  "HGP0", version 1.0, number of blocks, size, CRC
├──────────────────────────────┤
│ directory, 32 bytes a block  │  id, version, flags, offset, size
├──────────────────────────────┤
│ blocks, in any order         │  tables (rows of a fixed size) and blobs (raw bytes)
└──────────────────────────────┘
```

Almost every block is a **table**: a row count, a row size, then the rows. A
reference to something in another table is its **row number**, counting from
0; `NONE` (`0xFFFFFFFF`) means "nothing". Four blocks are not tables:
`STRS` (strings, referred to by byte offset) and the three **blobs** `VBUF`,
`IBUF` and `TEXD` (raw bytes, referred to by offset and size).

### 1.4 Reading a model, step by step

1. Check the header and the directory (4.1), then find each block by its id.
2. Read `STRS`: every name in other blocks is an offset into it.
3. Read `TEXR` and decode each texture from its range of `TEXD` (4.4).
4. Read `MATL` (and `PBRM` if present): each row says how to shade, blend and
   texture a part (4.5).
5. Read `JNTS`. Walking the rows in order gives every joint's world matrix
   from its parent's, since parents come first (4.7). `LOCS` and `ROLE` name
   points and slots on those joints (4.8).
6. Read `LAYR`, then `PART`: each layer owns a contiguous range of parts
   (4.9, 4.11).
7. For each part, read its vertex format from `VFMT` and `VELM`, then its
   vertex streams from `VBUF` and its indices from `IBUF` (4.10). The indices
   are triangle lists.
8. If `SHAP` is present, read the blend shapes of each layer (4.12).
9. To draw a frame: pose the skeleton (from an ANP clip, or the bind pose),
   compute each joint's skin matrix, add blend shapes to the vertices, then
   skin (skinned parts) or move by the joint (rigid parts), and draw each
   part with its material.

### 1.5 Words used in this document

| Word | Meaning |
|---|---|
| row | one record of a table block; "row of `JNTS`" is a joint number |
| `NONE` | `0xFFFFFFFF`: no string, no reference |
| bind pose | the pose in which the skin was modelled; a skinned part's vertices are stored in it |
| `bind` | a joint's matrix in its parent's space, in the bind pose (the disc's `T`) |
| `inverse bind` | from model space to a joint's space, in the bind pose (the disc's `INV_WT`) |
| `W[j]` | joint *j*'s world matrix in the current pose |
| `S[j]` | joint *j*'s skin matrix, `inverse bind[j] × W[j]`: moves a bind-pose vertex to where the joint now puts it |
| piece | the game's name for one drawable unit of a model; a converted part is exactly one disc piece |
| converted file | an `.HGP` made from a disc `.GHG`; the alternative is an authored file |
| the bridge | the code that turns an `.HGP` into the structure the game's code expects (section 7) |
| parity | the project's rule for "looks the same as the disc": data exact, image within ±2/255 plus an eye test |

## 2. The disc's `.GHG` and what limits it

### 2.1 What is on the disc

Census of every model the game can load (41 loose files in `LEVELS/` plus the
ones inside `CHARS.DAT`), decoded with the same rules as the port's loader.

| | Count |
|---|---|
| models | 238 (233 distinct files), 48.3 MB unpacked |
| joints | 4,672 in total, **64 at most** in one model |
| locators (points of interest) | 267 |
| layers | 244 (228 models have one, `defaultLayer`; Crash has two) |
| skinned pieces | 2,914: 243,038 vertices, 159,843 triangles |
| rigid pieces (one joint each) | 2,081: 109,951 triangles |
| weights per skinned vertex | 1: 180,392 · 2: 51,242 · 3: 11,404 · never more |
| blend shapes | 49 models have them, 21 shapes at most, 257,833 vertex deltas |
| materials | 4,498: 1,563 untextured; opaque 3,821, blended 606, additive 71; none culls, none changes depth mode; 12 scroll their UVs |
| textures | 3,122 (1,830 distinct images): 49.0 MiB as RGBA, 31.7 MiB distinct |
| texture sizes | 32×32: 1,486 · 64×64: 852 · 128×128: 277 · largest 256×256 (13) |
| texture encodings | 8-bit palette 2,817, 4-bit palette 136, direct colour 169 |
| texture animations | 428 |
| shadow proxies (ellipsoids, cylinders, meshes) | 4 models (Crash's three copies, Coco) |
| collision spheres | 0 models |
| largest model | the title logo, 7,845 triangles; largest character 3,494 |

Two facts shape the design:

- **The data is tiny.** All the characters of the game are 270,000 triangles
  and 32 MiB of distinct texels. Compactness buys nothing; exactness,
  clarity and room to grow are what matter.
- **The file allows more than the game uses.** The encoding allows 8 weights
  per vertex and 255 joints; the disc stops at 3 and 64.

### 2.2 The `.GHG` file

One memory image, version 0, with file offsets in place of pointers:

- a 0x90-byte header with counts and offsets, the bounds (sphere, box,
  cylinder) and a scale;
- **textures** as PS2 records: palette-indexed or direct, some swizzled,
  palette entries shuffled the way the GS wants them;
- **materials** as the PS2 engine's whole 0x1D0-byte structure: 36 words of
  GS register state, a render-stream block, attribute bits, colours, UV
  scroll, effect ids;
- **joints** (0x60 bytes: orientation, pivot, name, parent as a signed byte,
  flags), then the local bind matrices `T` and the inverse world bind
  matrices `INV_WT`;
- two byte tables that map the numbers the game's code uses ("joint slot 3",
  "locator 0") to joints and locators;
- **locators**: a matrix on a joint, with a name;
- **layers**: named sets of geometry. Each has rigid pieces per joint, one
  chain of skinned pieces, and a second copy of both for pieces with blend
  shapes;
- **geometry** as PS2 display lists. Rigid pieces are triangle strips of up to
  256 vertices, with 16-bit texture coordinates in units of 1/4096, the normal
  packed into spare words and a vertex colour. Skinned pieces are groups of at
  most 8 joint matrices, each drawing batches of at most 42 vertices; a weight
  is a float whose low three bits say which of the 8 matrices it belongs to;
  one joint alone turns each vertex's normal;
- **blend shapes** as blocks of `(dx, dy, dz, vertex)` scattered through those
  batches, at most 41 per block;
- optional shadow proxies, collision spheres and texture animation records.

### 2.3 How the port handled `.GHG` before HGP

The port already converts all of it once, when a model loads: display lists
become vertex and index buffers, textures become RGBA, and skinning runs in a
vertex shader (deltas, then up to 8 weights from a buffer of joint matrices).
Nothing of the PS2 is interpreted per frame. What remains:

- **Lighting**: the legacy path is three directional lights and an ambient
  term, per vertex. The PC path (`pclit`, [LGT](lgt.md) `mode pc`) lights
  skinned draws per pixel with the sun, two zones, ambient, wrap, rim and
  specular, and shadow maps; its point and spot lights are every light of the
  level's grid that reaches the pixel, or up to eight chosen at the object's
  centre outside the grid or when the level writes `points`
  ([lgt.md](lgt.md), "Version 2: mode pc"). Of an old mesh it has to refuse
  a draw whose material has an effect, a UV binding or an unusual blend,
  because it reads the material back from GS register state.
- **Shadows**: three systems side by side. Stencil volumes from the model's
  proxies, a painted `.shd` blob per character, and the PC sun shadow maps
  where every skinned draw casts.
- **Game code** reaches into the structures: joint names and parents, a
  layer's per-joint pieces, decoded skin vertices on the CPU (boss portraits,
  title scene), materials (gems, the opening's looks), locator slots 0 to 15.

### 2.4 Limits of `.GHG`

| Limit | Where it comes from |
|---|---|
| A model can only be authored by producing valid PS2 display lists: 42-vertex batches, 8 matrices per group, slot bits inside weight floats | VU1 memory and its skinning program |
| A skinned normal follows one joint only: creases at every bend | VU1 time budget |
| No tangents, no second UV set, no vertex colour on skinned pieces | VU1 vertex layout |
| Rigid and skinned pieces are two different encodings, each doubled for blend shapes | exporter history |
| Texture coordinates wrap at ±8 (16-bit, 1/4096) | VIF packing |
| Textures must be power-of-two, palette-indexed, swizzled; 256×256 is the practical ceiling | GS memory |
| A material is a GS register block: no slot for a normal map, roughness or emission | GS |
| Joints, locators, layers and their maps are bytes: 255; parent index is a signed byte | struct packing |
| The game sees 16 locators per model | fixed array in game code |
| Version must be exactly 0; no way to add a field | memory-image format |
| Loading goes through the 7 MB PS2 load buffer | PS2 memory map |
| Shadows have two unrelated authoring paths (proxies, painted `.shd`) | PS2 fill-rate budget |
| No level of detail, no per-piece bounds usable for culling | never needed at these sizes |

HGP removes each of these: it stores plain vertex and index buffers, normals
that may follow the weights, any vertex layout, 32-bit float UVs, embedded
textures of any size and several encodings, materials as named fields with
slots for normal, emissive and ORM maps, 32-bit row numbers everywhere, and
per-block versions.

## 3. What the later engines did

The same engine family, later, for comparison. Findings are from the
decompiled PC executable of *LEGO Star Wars: The Complete Saga* and from the
files of its Android release and of *LEGO DC Super-Villains* (2018).

| | The Complete Saga (2007–2015) | DC Super-Villains (2018) |
|---|---|---|
| File | GPU blob first (textures, vertex buffers, 16-bit index buffers, uploaded as read), then a memory image fixed up through a pointer table (`NU20`, chunks `NTBL MS00 DISP TST0 VBIB … PNTR`) | serialized sections with a version each (`MESH UMTL DISP HGOL META…`), no pointers, a dependency header in front |
| Vertices | one 32-bit descriptor per material expands to a declaration: position, normal, tangent, bitangent, two colours, up to four UV sets, weights and indices as bytes | a declaration per buffer (semantic, type, offset): half-float positions and UVs, packed normals and tangents, split streams (position alone for depth passes) |
| Indices | 16-bit triangle strips | 16-bit triangle lists |
| Skinning | vertex shader, **still 8 matrices per batch** | vertex shader |
| Blend shapes | on the CPU: copy the buffer, add position deltas, upload; up to 128 weights | not identified |
| Materials | fixed 0x2C4-byte structure: four diffuse layers, normal, specular, cube environment, shine and light maps; shaders generated as permutations (Lambert, Phong, anisotropic, Gooch, fresnel, rim, "LEGO") | fixed binary structure plus named presets in a text file (`Roughness`, `ShadingModel = GGX | Lambert | Emissive`, `BakedLighting`), per-model compiled shader blobs |
| Lighting | one ambient and three directional lights, as on the PS2, plus per-material shading models | spherical-harmonic ambient, environment probes, GGX, rim |
| Shadows | per-joint proxy shapes (ellipsoids, cylinders) kept, stencil volumes, optional render-target shadows | not examined |
| Textures | DDS, embedded on PC; on Android a shared library of files named by content hash | external per-model sets of DDS with a 16-byte hash and source path each, plus shared pages |
| Layers | named, used as detail levels and variants (`TT1_HighRes`, `TT3_LoRes`, `TT5_Hair`); the character's text file picks sets (`layers_high=0,2,5`) | named body parts and break-up meshes |
| Text beside the model | a `.txt` per character: layer sets, locator and joint roles by number, physics, animation table; `txt_file=` inherits from another | a `.TXT` per character with gameplay only (abilities, items), template inheritance; locators resolved by name |

### 3.1 Do models and scenes share their blocks?

In every generation, yes, and more with each one:

| Game | Model file against scene file |
|---|---|
| Wrath of Cortex, source form | the model reader (`ReadNuIFFHGobj`) calls the scene's own block readers for the name table, the texture set, the material set, each piece of geometry and the texture animations; only the skeleton, layer and collision blocks are its own |
| Wrath of Cortex, PS2 disc | different wrappers (`.GSC` is a list of `NU20` blocks, `.GHG` one memory image), **same records inside**: the PS2 texture record, the 0x1D0-byte material, the display lists of rigid geometry, the texture animation record |
| The Complete Saga | one loader for both (`NuGHGRead` only sets a flag and calls the scene loader); the model structure begins with the scene structure. On disc the same chunk list (`HEAD NTBL MS00 INID FDNS BNDS DISP TREF TST0 VBIB SALI DYNO GSNH PNTR`); a scene adds `SST0`, a model adds `CDAT` |
| DC Super-Villains | the same sections with the same versions in both (`INFO NTBL MESH UMTL LMDT CPUS DISP TANB ALA3 BSCB OCCB IVL5 META`); a model adds exactly one, `HGOL` (skeleton, locators, layers) |

A model in this engine family is a scene plus a skeleton. HGP follows that:
GSP's blocks for what the two have in common, its own for the rest.

### 3.2 What HGP takes and what it avoids

Worth taking: a self-describing vertex declaration, position in its own
stream, triangle lists, geometry kept apart from metadata, named layers and
locators, text for roles and presets, a provenance record, per-block versions.

Worth avoiding: pointer fix-up tables, opaque fixed-size material structures,
sections that cannot be skipped, per-platform copies of every file, compiled
shaders inside assets, and the 8-matrix batch limit that The Complete Saga
carried from the PS2 into its vertex shaders.

From Unreal Engine 5 the useful ideas are the ordinary ones of its skeletal
mesh pipeline, not Nanite or Lumen (pointless at 3,000 triangles per
character): a shading model chosen per material, sockets (our locators) and
physics bodies (our proxies) as named parts of the asset, morph targets as
sparse deltas blended on the GPU, a depth-only vertex stream, and **capsule
shadows**: soft shadows cast by a few capsules bound to bones. The disc
format's ellipsoid and cylinder proxies are exactly that asset, already
invented in 2001; section 6 gives them that second life.

## 4. HGP 1.0 specification

One file per model: `NAME.HGP`, beside `NAME.GHG` and preferred over it.

This section is complete on its own: a reader or writer can be built from it
without reading GSP. Where a block is shared with GSP, the layout is repeated
here, and any disagreement between the two documents on a shared row is a
defect in one of them, not a difference between the formats.

Paragraphs marked **Converted files** say how the disc's data fills a field.
They are facts about the converter, not rules of the format: an authored file
may use any value the rules allow.

### 4.1 Conventions and container

**Conventions** (the same as GSP's, [gsp-spec.md](../gsp-spec.md) section 2):

- **Byte order**: little-endian. `f32` is an IEEE 754 single, `f16` an IEEE
  half. Integers are unsigned unless stated.
- **`NONE`** = `0xFFFFFFFF`: "no string", "no reference".
- **Space**: the game's space, Y up. A reader mirrors nothing.
- **3 × 4 matrix**: 12 `f32`, four rows of three. Rows 0 to 2 are the local
  axes, row 3 the position. A point `p` is a row vector and goes to the
  parent's space as `p × M`. The missing fourth column is always
  `0, 0, 0, 1`.
- **Names** are UTF-8, case-sensitive, and unique within their table.
- **Reserved bytes** are zero.

**Header**, 64 bytes at the start of the file:

```text
  0x00  4   signature   "HGP0"
  0x04  2   major       1
  0x06  2   minor       0
  0x08  4   blocks      rows in the directory
  0x0C  4   flags       bit 0: a CRC is present; other bits 0
  0x10  8   size        of the whole file, in bytes
  0x18  4   crc32       of the bytes from 0x40 to the end when flag bit 0 is set; otherwise 0
  0x1C  36  reserved    zero
```

**Directory**, right after the header, 32 bytes per block:

```text
  0x00  4   id          four ASCII characters
  0x04  2   version     of the block; 1 for every block of this specification
  0x06  2   flags       bit 0: must understand (a reader that does not know the block rejects the file)
  0x08  8   offset      from the start of the file: a multiple of 64 for VBUF, IBUF, TEXD; of 16 for the others
  0x10  8   size        in bytes
  0x18  8   reserved    zero
```

The CRC is the standard CRC-32 (zlib's `crc32`). Tools always write it;
readers check it when the flag is set and accept a file without it. A disc
`.GHG` starts with its own size or with `RNC\x02`, never with `HGP0`, so the
signature alone tells the two apart.

**Table blocks.** Every block except `STRS`, `VBUF`, `IBUF` and `TEXD` is a
table:

```text
  0x00  4   rows
  0x04  4   row size, in bytes
  0x08  ... the rows
```

A row may be longer than this document says (a later version adding fields):
a reader skips the bytes it does not know, using the declared row size. A row
shorter than this document's size is invalid.

**Blobs.** `VBUF`, `IBUF` and `TEXD` are raw bytes without a header. Tables
refer into them by offset from the start of the blob and size in bytes. Each
piece (a part's vertex stream, its indices, a texture) starts at a multiple
of 4 and belongs to exactly one reference: overlapping pieces are an error.
Bytes between pieces are padding and are zero.

**Reader rules**:

- **Reject** a different signature, a version other than 1.0, a size other
  than the file's, an unknown header flag, a wrong CRC when the flag says
  there is one, a non-zero CRC without the flag, a block outside the file or
  overlapping another, a misaligned offset, an id that appears twice, or a
  required block that is missing.
- **Skip** an unknown block, unless it has the "must understand" flag; then
  reject the file and name the block.
- **Accept** a higher block version if its rows are at least as long as the
  rows this reader knows.
- Do not depend on the order of the blocks.
- Every error names the file, the block, the row and the field.

**Counts.** A model has at most 65,535 joints, and no other fixed count. The
game's own records take 255 (section 7): a file with more is valid, and this
game does not draw it.

### 4.2 Blocks

| Id | Required | Contents | Section |
|---|---|---|---|
| `INFO` | yes | origin of the file, bounds | 4.3 |
| `STRS` | yes | strings | 4.4 |
| `TEXR`, `TEXD` | yes (0 rows / 0 bytes allowed) | textures | 4.4 |
| `MATL` | yes | materials | 4.5 |
| `PBRM` | no | physical roughness and metallic factors | 4.5 |
| `ENVM` | no | the model's own specular environment (a filtered cubemap) | 4.5 |
| `TXAN`, `TXAF` | no (both or neither) | texture animations | 4.6 |
| `JNTS` | yes (at least 1 row) | skeleton | 4.7 |
| `LOCS` | no | locators | 4.8 |
| `ROLE` | no | numbered slots the game's code asks for | 4.8 |
| `LAYR` | yes (at least 1 row) | layers | 4.9 |
| `VFMT`, `VELM` | yes | vertex formats | 4.10 |
| `VBUF`, `IBUF` | yes | vertex and index data | 4.10 |
| `PART` | yes (0 rows allowed) | parts: what is drawn | 4.11 |
| `SHAP`, `SHPR`, `SHPD` | no (all three or none) | blend shapes | 4.12 |
| `PRXY` | no | proxies: shadow and collision shapes | 4.13 |
| `PRXM`, `PRXV` | no (both or neither) | proxy meshes | 4.13 |

`STRS`, `TEXR`, `TEXD`, `MATL`, `PBRM`, `VFMT`, `VELM`, `VBUF`, `IBUF`,
`TXAN`, `TXAF` and `ENVM` have **the layout of the GSP block of the same
name**, row for row. The other blocks are HGP's own.

Reserved for later versions: `LODS` (levels of detail), `DEPS` (dependencies).

### 4.3 `INFO`: the model

One row of 96 bytes:

```text
  0x00  4   converter      string: name and version of the tool that wrote the file
  0x04  4   source         string: the file it was made from ("CHARS/A/CRASH/CRASH.GHG"), or NONE
  0x08  32  sha256         of the source as the game's file system serves it (unpacked), or zeros
  0x28  1   origin         0 converted from the disc, 1 authored or exported
  0x29  1   colour         0 display-referred, 1 linear (new models)
  0x2A  2   reserved       zero
  0x2C  4   name           string: the model's name, or NONE
  0x30  4   sphere radius  f32
  0x34  4   sphere y       f32: height of the sphere's centre above the origin
  0x38  24  box            f32 min x, y, z, max x, y, z, in model space, bind pose
  0x50  4   cylinder y     f32: height of the cylinder's base
  0x54  4   cylinder height  f32
  0x58  4   cylinder radius  f32
  0x5C  4   scale          f32
```

The three bounds are the ones the game's collision queries use (sphere, box
and cylinder against a sphere or a line). There are no dates in the file:
converting the same disc twice gives the same bytes.

The `sha256` lets the game check that an `.HGP` lying beside a `.GHG` was made
from that very `.GHG` (game revisions differ).

**Converted files** copy the three bounds from the disc; `scale` is 1.0 in all
238 disc models. A new file's tool computes the bounds from the bind pose.

### 4.4 `STRS`, `TEXR`, `TEXD`: strings and textures

`STRS`: UTF-8 strings, each ending in a zero byte, referred to by the offset
of their first byte. Offset 0 is the empty string.

`TEXR` rows are 32 bytes:

```text
  0x00  4   name          string
  0x04  4   width
  0x08  4   height
  0x0C  1   format        1 rgba8, 2 rgba16f, 10 bc1, 11 bc3, 12 bc7
  0x0D  1   levels        mip levels, at least 1
  0x0E  1   flags         bit 0 cubemap, bit 1 data (not colour: normal map, ORM)
  0x0F  1   reserved      0
  0x10  4   alpha scale   f32: multiplier of the decoded alpha; normally 1.0
  0x14  4   offset        into TEXD
  0x18  4   size          in bytes
  0x1C  4   content hash  the first four bytes of the SHA-256 of this texture's
                          TEXD bytes, read as a little-endian u32; 0 = not given
```

`TEXD` holds the texture data. Every decoding rule (the order of mip levels
and cubemap faces, BCn block sizes, alpha) is GSP's
([gsp-spec.md](../gsp-spec.md), "`TEXR` and `TEXD`").

`content hash` is the one difference from GSP 1.0, where these four bytes are
reserved and zero (a GSP reader ignores them; a GSP writer may adopt the
field). It is a hint for sharing: when two loaded textures have the same
non-zero hash, width, height, format, levels, flags and size, the runtime
compares their bytes and, if equal, uploads one image for both. It never
shares on the hash alone.

A `TEXR` row with flag bit 0 (a cubemap) is read only through `ENVM` (4.5).

**Converted files.** Rows are in disc order, named `tex000`, `tex001`… All
are `rgba8` with one level, the disc palette's bytes, and alpha scale
`255 / 128`; a texture whose alpha the game ignores is written with alpha
0x80. Of the disc's 3,122 model textures, 1,830 are distinct.

### 4.5 `MATL` and `PBRM`: materials

`MATL` rows are 128 bytes:

```text
  0x00  4   name          string
  0x04  4   tex base      row of TEXR, or NONE
  0x08  4   tex normal    row of TEXR, or NONE
  0x0C  4   tex emissive  row of TEXR, or NONE
  0x10  4   tex orm       row of TEXR, or NONE
  0x14  16  diffuse       f32 r, g, b, opacity
  0x24  12  ambient       f32 r, g, b
  0x30  12  emissive      f32 r, g, b
  0x3C  1   shading       see below
  0x3D  1   alpha         0 opaque, 1 blend, 2 add, 3 subtract
  0x3E  1   test          0 none, 1 depth cutoff, 2 mask, 3 never
  0x3F  1   filter        0 nearest, 1 linear
  0x40  1   mip           0 none, 1 trilinear
  0x41  1   lod           0 chosen by the GPU, 1 by distance
  0x42  1   wrap u        0 repeat, 1 clamp, 2 mirror
  0x43  1   wrap v        as wrap u
  0x44  4   cutoff        f32: the alpha threshold of the test
  0x48  4   lod scale     f32, for lod 1
  0x4C  4   lod base      f32, for lod 1
  0x50  4   order         i32: draw priority
  0x54  1   uv u          UV animation on u: 0 none, 1 fixed, 2 scroll, 3 sine, 4 cosine
  0x55  1   uv v          as uv u
  0x56  1   game fx       byte the game code reads (fxid)
  0x57  1   game id       byte the game code reads (special_id)
  0x58  8   uv d          f32 du, dv
  0x60  8   uv s          f32 su, sv
  0x68  16  fx_params     f32 × 4, the numbers of the effect "game fx" selects
  0x78  8   reserved      0
```

Every field means what it means in GSP: `test` and `cutoff`, `lod`, the UV
animation formulas, `order`, the four texture maps. In short:

- `alpha` is how the part blends with what is behind it.
- `test` decides what happens to a pixel whose alpha is below `cutoff`:
  `depth cutoff` keeps its colour but writes no depth, `mask` drops it,
  `never` draws nothing at all (the material is invisible until the game
  changes it), `none` tests nothing.
- `order` sorts draws: ascending, then by `tex base` row (untextured first),
  then by `MATL` row.
- `game fx` and `game id` are bytes the game's code reads to pick special
  behaviour; the format gives them no meaning of its own.

What is specific to models follows.

#### `shading`: how a part is lit

The same seven values as GSP. `colour` below is the vertex colour of the
part, or `1, 1, 1, 1` when its format has none (every skinned part of the
disc):

| Value | Name | Lit colour |
|---|---|---|
| 0 | `baked` | `colour` |
| 1 | `lambert` | skinned part: `min(diffuse × (ambient + Σ lights), 255/128)`, alpha `opacity`; rigid part: GSP's `min((ambient + Σ lights) × colour, 255/128)` |
| 2 | `lambert_add` | `min(colour.rgb + diffuse × (ambient + Σ lights), 255/128)`, alpha `colour.a` |
| 3 | `lambert_alpha` | `colour`; alpha × `min(Σ lights, 1)` |
| 4 | `env` | `diffuse`; UV from the normal |
| 5 | `lit` | per pixel, by the PC lights (section 5); physical when a `PBRM` row exists |
| 6 | `unlit` | `diffuse × colour` |

`ambient` here is the level's ambient light and `Σ lights` the sum of
`light colour × max(n · l, 0)` over the three lights the game gives the model
for that frame; the row's own `ambient` field is the material's ambient
colour, kept for the game code. Values are in "1 = white".

**Converted files.** Every material is `lambert`: all 4,498 disc materials
have the same lighting and colour settings, and the two `lambert` formulas
are the ones the game's two model paths compute (the rigid one is the
scene's). A material used by both a skinned and a rigid part is written once.

#### `game fx` and `fx_params`

On models, `game fx` selects three effects, drawn natively (section 7):
`0x02` specular highlight pass, `0x10` environment map, `0x03` glass with
highlight. The gem look is not a material property on the disc: the game
applies it to named models, and the bridge keeps doing so.

`fx_params` are the four numbers of the effect `game fx` selects.

**Converted files.** 42 materials have `0x02`, 24 `0x10`, 16 `0x03`; 4,416
have none. `fx_params` are the disc material's four effect numbers, copied:
non-zero in 1,171 materials (`0.3, 0.3, 0.3, 0` in 1,170, `0.5…` in one),
all of them materials with no `game fx`, so no effect reads them.

#### Converted files: the other fields

All 4,498 disc materials: no culling, depth test and write, wrap `repeat` on
both axes, `lod 0` (one-level textures), `game id` 0. Rows are in disc order.

- `alpha`: 3,821 opaque, 606 blend, 71 add. `diffuse.a` is the disc's
  `alpha`.
- `test` and `cutoff`: a transparent disc material with the alpha test on has
  `cutoff = aref / 128` and becomes `test 1` when a failing pixel still
  writes its colour (651 materials), or `test 2` when a failing pixel is
  dropped (5, all additive). 21 transparent materials (in six models: the
  gunboat, its intro copy, the Neo icon and model, the dropship and the
  Scooba) have a test that never passes and keep nothing: they become
  `test 3`, drawn by no one, as on the PS2. An opaque material is `test 0`
  whatever the disc says (2,620 have the test on, to no effect).
- `order` is `sort_pri` (0 to 257).
- `filter` is 0 for disc filter 0 or 3, else 1.
- UV animation: 110 materials (scroll on u 51, on v 38, on both 9, sine on
  u 12).

#### `PBRM`: physical materials

`PBRM` rows are 16 bytes:

```text
  0x00  4   material      row of MATL
  0x04  4   roughness     f32
  0x08  4   metallic      f32
  0x0C  4   flags         must be 1
```

Rules as in GSP. A `PBRM` row is read only with shading `lit` (5): the
material is then shaded physically (GSP's GGX, with its normal, emissive and
ORM maps), and its specular comes from the level's environment or the
model's own (`ENVM`, below; section 7). With any other shading the row is
kept and not read. Converted files have no `PBRM`.

#### `ENVM`: the model's own sky

As GSP's: one row of 16 bytes.

```text
  0x00  4   texture       row of TEXR: the cubemap
  0x04  4   strength      f32, not negative
  0x08  4   yaw           f32, radians, about world Y
  0x0C  4   reserved      0
```

The texture is a linear `data` RGBA16F cubemap, square, a power of two, with
its full chain of levels, each GGX-filtered for a roughness of
`level / (levels − 1)`, every colour finite and not negative
(`tools/gsp_ibl.py` makes one). It is what a physical material reflects
where the level gives no sky of its own. A material slot or a texture
animation frame that names a cubemap is rejected. Converted files have no
`ENVM`.

### 4.6 `TXAN` and `TXAF`: texture animations

A texture animation swaps a material's image over time (blinking eyes, the
title's lightning). The model says which material and which images; an ATS
script (V1, or [V2](ats2.md)) says which frame shows when.

`TXAN` rows are 20 bytes:

```text
  0x00  4   script        string: the ATS script's name
  0x04  4   name          string: the animation's name on the disc, or empty
  0x08  4   material      row of MATL
  0x0C  4   first frame   row of TXAF
  0x10  4   frames
```

`TXAF` rows are 4 bytes: a row of `TEXR` per frame. A script the game does
not have leaves the animation on its first frame.

**Converted files.** 24 disc models have 428 animations between them. Frames
are rows of `TEXR` directly (the disc's frame numbers count from 0 too).

### 4.7 `JNTS`: the skeleton

Rows of 172 bytes, **parents before children**:

```text
  0x00  4   name          string, not NONE, unique
  0x04  4   parent        row of JNTS, lower than this row; NONE for a root
  0x08  4   flags         the disc's joint flags: bit 0, bit 3 (has a pivot); other bits 0
  0x0C  12  pivot         f32 x, y, z ("locator offset" of the disc)
  0x18  48  orient        3 × 4: the joint's orientation
  0x48  48  bind          3 × 4: the joint in its parent's space, in the bind pose (the disc's T)
  0x78  48  inverse bind  3 × 4: model space to the joint's space, in the bind pose (the disc's INV_WT)
  0xA8  4   reserved      0
```

- A model may have several roots.
- The pose of a joint with no clip is `bind`.
- The meaning of `orient`, `pivot` and the two flags when a clip is
  evaluated is defined by [ANP](anp.md#evaluating-a-clip), which reads them
  from the model.
- `bind` and `inverse bind` are both stored, not derived from each other. A
  tool that authors a model computes `inverse bind` as the inverse of the
  product of `bind` from the root, in double precision, rounded once.

**World and skin matrices.** For joint *j*, the world matrix `W[j]` is its
local matrix (its `bind`, or its animated matrix) times its parent's `W`,
with row vectors; a root's `W` is its local matrix. Since parents come
first, one pass over the rows in order computes every `W`. The matrix that
moves a bind-pose vertex is the skin matrix:

```text
S[j] = inverse bind[j] × W[j]
```

In the bind pose `S[j]` is the identity, to float precision (but see the
eight disc models below).

**Converted files.** Every disc model has exactly one root, row 0. `bind` and
`inverse bind` are the disc's numbers bit for bit. The product of the chain
of `bind` matrices times `inverse bind` is the identity only to float
precision, and in eight disc models not even that: their joints do not rest
where the skin was bound (a vertex of Aku Aku moves up to 0.42 units, of the
ninja 0.11, of the wizard 0.03, of the N. Tropy variants 0.008). Both
matrices are the disc's and the game always plays a clip on them; the
verifier reports the distance as a note. The fourth column of every disc
matrix is `0, 0, 0, 1` (the converter checks it and refuses a file where it
is not). `flags` are the disc's byte: 1 on 4,547 joints, 8 on 125. `pivot`
is non-zero on 13 joints. `orient` is not the identity on 3,638.

### 4.8 `LOCS` and `ROLE`: locators and numbered slots

A **locator** is a named point fixed to a joint: a hand, a foot, the muzzle
of a gun, where an effect or a held object attaches. `LOCS` rows are 56
bytes:

```text
  0x00  4   name          string, not NONE, unique
  0x04  4   joint         row of JNTS; NONE = model space
  0x08  48  matrix        3 × 4, in the joint's space
```

A locator's world matrix is `matrix × W[joint]`.

A **role** is how the game's code finds a joint or a locator: it asks for
"joint slot 3" or "locator slot 0" by number, and this table turns the number
into a row. `ROLE` rows are 12 bytes:

```text
  0x00  1   kind          0 joint, 1 locator
  0x01  3   reserved      0
  0x04  4   slot          the number the game's code asks for
  0x08  4   target        row of JNTS (kind 0) or LOCS (kind 1); NONE = this slot is empty
```

A `(kind, slot)` pair appears at most once. A slot with no row is empty, and
the game's query for it answers "not there", as it does today. A character
`.TXT` may override an entry by name:

```text
joint   3  "L_Hand"
locator 0  "gun_muzzle"
```

**Converted files.** 267 locators on the disc. The disc's joint 0xFF becomes
`NONE` (one locator). `ROLE` replaces the disc's two byte tables (17 models
have joint slots, up to 8; 68 have locator slots, up to 16), in which 0xFF,
or a number past the table, means empty.

### 4.9 `LAYR`: layers

A layer is a set of parts the game draws or hides together. Rows of 20 bytes:

```text
  0x00  4   name          string, not NONE, unique
  0x04  4   first part    row of PART
  0x08  4   parts
  0x0C  4   first shape   row of SHAP; NONE when the layer has no shapes
  0x10  4   shapes
```

Each `PART` row belongs to exactly one layer, and a layer's parts are
contiguous; the same holds for shapes. Layer order matters: the game selects
layers by number (Crash draws layers 0 and 1, everything else layer 0), and
ANP binds blend-shape weights to a layer by name or by position.

**Converted files.** Layers are in disc order. The disc's unnamed layers are
written as `layer0`, `layer1`…

### 4.10 `VFMT`, `VELM`, `VBUF`, `IBUF`: vertices and indices

A **vertex format** says what each vertex of a part holds and where. Its
values are split into up to three **streams**, each a separate array in
`VBUF`, so that a pass needing only positions (depth, shadows) reads only
positions:

| Stream | Holds | Present in |
|---|---|---|
| 0 | position, alone (`f32×3`, stride 12) | every format |
| 1 | normal, tangent, uv0, uv1, colour | every format that has any of them |
| 2 | joints, weights, normal joint, joints 2, weights 2 | skinned parts only |

`VFMT` rows are 20 bytes:

```text
  0x00  4   first element  row of VELM
  0x04  4   elements
  0x08  4   stride 0       bytes per vertex in stream 0: always 12
  0x0C  4   stride 1       bytes per vertex in stream 1 (0 when absent)
  0x10  4   stride 2       bytes per vertex in stream 2 (0 when absent)
```

GSP's row is the first 16 bytes; the table's declared row size tells a shared
reader which it has, and a 16-byte row means "no stream 2".

`VELM` rows are 8 bytes, one per value a vertex holds:

```text
  0x00  1   use       0 position, 1 normal, 2 tangent, 3 uv0, 4 uv1, 5 colour,
                      (6 is GSP's wave, not allowed in a model)
                      7 joints, 8 weights, 9 normal joint, 10 joints 2, 11 weights 2
  0x01  1   type      1 f32×2, 2 f32×3, 3 f32×4, 4 f16×2, 5 f16×4,
                      6 snorm16×2 (octahedral normal), 7 snorm16×4, 8 unorm8×4,
                      9 u8×4 (integers), 10 u16×4 (integers), 11 unorm16×4
  0x02  1   stream    0, 1 or 2
  0x03  1   reserved  0
  0x04  4   offset    within the vertex, a multiple of 4
```

Rules:

- A use appears at most once, in the stream the table above gives it. Depth
  and shadow passes read stream 0 of a rigid part, streams 0 and 2 of a
  skinned one.
- Types allowed per use: normal `f32×3` or `snorm16×2`; tangent `f32×4` or
  `snorm16×4` (bitangent sign in `w`); UVs `f32×2` or `f16×2`; colour
  `f16×4` or `unorm8×4`; joints `u8×4` or `u16×4`; weights `f32×4`,
  `unorm8×4` or `unorm16×4`; normal joint `u8×4` or `u16×4` (first component
  used, the others 0).
- **Influences.** `joints` and `weights` come together: four `(joint,
  weight)` pairs per vertex. A joint number is a row of `JNTS`. A pair with
  weight 0 has joint 0. The weights of a vertex sum to 1: to within 1e-6 for
  `f32×4` in new files, and as the disc gives them in converted files
  (below). `joints 2` and `weights 2` add four more pairs and need the pair
  `joints`/`weights` to be present; a file that uses them sets the **must
  understand** flag on its `VELM` directory row, so a reader limited to four
  refuses the file by name.

**Moving a vertex.**

- A **skinned** part (one with stream 2): `p' = Σ wᵢ × (p × S[jᵢ])`. The
  normal is turned by the upper 3 × 3 of the same blend and normalised,
  unless the format has `normal joint`: then it is turned by the upper 3 × 3
  of `S[normal joint]` alone and normalised. Tangents follow the normal's
  rule. Joint matrices with non-uniform scale are used as they are (no
  inverse transpose): the disc has none on skinned joints at bind, and a new
  model that needs it bakes it.
- A **rigid** part (no stream 2): its vertices are in its joint's space and
  are moved by `W[joint]`, not by `S`.

`VBUF` holds the parts' vertices, stream by stream; `IBUF` the indices, `u16`
or `u32` per part, relative to the part's first vertex.

**Converted files** use three formats for the whole disc:

| Format | Stream | Use | Type | Value |
|---|---|---|---|---|
| rigid | 0 | position | `f32×3` | as the game's decoding of the display list gives it |
| | 1 | normal | `f32×3` | x: the position's fourth word, whole, as a float; y, z: the third and fourth texture-coordinate words `/ 4096` |
| | 1 | uv0 | `f32×2` | `k / 4096`, exact |
| | 1 | colour | `f16×4` | `k / 128`, exact |
| skinned | 0 | position | `f32×3` | bind pose, model space |
| | 1 | normal | `f32×3` | bind pose |
| | 1 | uv0 | `f32×2` | the disc's floats as they are (the low three bits of each also carry the normal's matrix slot, as in the game) |
| | 2 | joints | `u8×4` | rows of `JNTS` (the batch's matrix slot resolved to its joint) |
| | 2 | weights | `f32×4` | `k / 32768` with `k` the disc's rounded integer: exact |
| | 2 | normal joint | `u8×4` | the one joint the disc turns this normal by |
| skinned with shapes | | | | the same as skinned |

Strides: rigid 12 and 28; skinned 12, 20 and 24. A disc vertex has 1, 2 or 3
influences (180,392 / 51,242 / 11,404); the fourth pair is always `0, 0`. The
disc lists up to six pairs for a vertex, some with weight 0: those move
nothing and are not written. The disc's weights of one vertex do not always
sum to exactly 32768; the converter writes them as they are and the renderer
does not renormalise, so the moved vertex is the game's.

### 4.11 `PART`: what is drawn

A part is a set of triangles with one material, one vertex format and one
binding. Rows of 72 bytes:

```text
  0x00  4   layer         row of LAYR
  0x04  4   material      row of MATL
  0x08  4   format        row of VFMT
  0x0C  4   vertices
  0x10  4   indices       a multiple of 3
  0x14  4   offset 0      in VBUF, stream 0
  0x18  4   offset 1      in VBUF, stream 1 (NONE if the format has no stream 1)
  0x1C  4   offset 2      in VBUF, stream 2 (NONE for a rigid part)
  0x20  4   index offset  in IBUF
  0x24  4   joint         row of JNTS for a rigid part; NONE for a skinned part
  0x28  1   index size    2 (u16) or 4 (u32)
  0x29  1   flags         bit 0 sorted, bit 2 casts no shadow,
                          bit 3 follows its material's UV animation, bit 4 has shapes
  0x2A  2   reserved      0
  0x2C  24  box           f32 min x, y, z, max x, y, z: of the vertices as stored
                          (bind pose for a skinned part, joint space for a rigid one)
  0x44  4   reserved      0
```

- **Binding.** `joint` and `offset 2` decide it: exactly one of them is
  `NONE`. A skinned part has `offset 2` and a format with stream 2; a rigid
  part has `joint` and a format without.
- **Triangles** are lists: every three indices make one triangle, in the
  file's winding.
- **Flags.** Bits 0, 2 and 3 are GSP's mesh flags with the same numbers (bit
  1, "computed normals", is not used by models and is 0). Bit 4 is set
  exactly when a `SHPR` row names the part.
- **Draw order** within a model: by layer as the game lists them; within a
  layer, parts in row order. The renderer then orders by material as it does
  for scenes (`order`, then `tex base` row, then `MATL` row), keeping row
  order within one material.

**Converted files.** Each of the disc's 2,081 rigid pieces and 2,914 skinned
pieces (420 with shapes) becomes one part, 4,995 in all: nothing is merged,
so a part and a disc piece can be compared one to one.

- Triangles are in the order of the disc's strips, each with the winding its
  strip gave it; degenerate strip triangles are not written.
- Within a part, vertices equal in every field, bit for bit, **and in their
  shape deltas**, are written once. This takes the disc's 572,083 strip
  vertices to 377,407, for 269,778 triangles.
- Bit 3 is set on the 2,072 of 2,081 rigid disc pieces whose texture
  coordinates were written to take the material's UV offset, and on every
  skinned part. A disc piece of the blend set whose deltas are all zero has no
  `SHPR` row and no bit 4.
- Each layer's parts are written in the order the game draws them: rigid
  pieces joint by joint, the rigid pieces of the blend set joint by joint,
  the skinned chain, the skinned chain of the blend set.
- The 238 converted files are 79.7 MB against 48.3 MB of unpacked `.GHG`:
  palette textures became `rgba8`.

### 4.12 `SHAP`, `SHPR`, `SHPD`: blend shapes

A blend shape moves some vertices of a layer by fixed offsets, scaled by a
weight that an animation sets each frame (a smile, a blink, a squash). Three
tables describe it: `SHAP` lists the shapes, `SHPR` says which parts each
shape touches, `SHPD` holds the offsets.

`SHAP` rows are 16 bytes, one per shape, grouped by layer in the order
`LAYR` gives:

```text
  0x00  4   name          string; unique within its layer
  0x04  4   layer         row of LAYR
  0x08  4   first range   row of SHPR
  0x0C  4   ranges
```

`SHPR` rows are 12 bytes: the deltas one shape has in one part.

```text
  0x00  4   part          row of PART, of the shape's layer, with flag bit 4
  0x04  4   first delta   row of SHPD
  0x08  4   deltas
```

`SHPD` rows are 28 bytes:

```text
  0x00  4   vertex        within the part, lower than its vertex count
  0x04  12  position      f32 dx, dy, dz
  0x10  12  normal        f32 dx, dy, dz; zero when the shape does not change the normal
```

- Shape *n* of a layer is the *n*-th `SHAP` row of that layer; ANP's face
  transform gives its weight as channel *n*, or by name once clips name
  shapes.
- With weights `w[s]`: `p = position + Σ w[s] × delta[s].position`, and the
  same for the normal (then normalised), **before skinning**. Weights are not
  clamped: the game plays values outside 0 to 1.
- A shape names a part at most once; within a range, vertices ascend and do
  not repeat. A delta of all zeros is not written.

**Converted files.** The disc names no shapes: they are written as
`shape00`, `shape01`… Deltas are the disc's `f32` values; normals are zero
(the game does not move them). 49 models have shapes, 21 at most in one
model, 257,833 deltas in all.

### 4.13 `PRXY`, `PRXM`, `PRXV`: proxies

Proxies are simple shapes bound to joints, standing in for the model where
its real triangles would be too costly: stencil shadow volumes, soft shadows,
collision. `PRXY` rows are 64 bytes:

```text
  0x00  1   kind          0 ellipsoid, 1 cylinder, 2 sphere, 3 mesh
  0x01  1   uses          bit 0 retail shadow volume, bit 1 soft shadow, bit 2 collision
  0x02  2   flags         bit 0: a cylinder with rounded ends; other bits 0, and 0 for other kinds
  0x04  4   joint         row of JNTS
  0x08  12  centre        f32 x, y, z, in the joint's space
  0x14  12  x axis        f32: half-axis vector (ellipsoid, cylinder); radius in x for a sphere, y and z zero
  0x20  12  y axis        f32: half-axis vector (ellipsoid); half-height vector along the axis (cylinder)
  0x2C  12  z axis        f32: half-axis vector (ellipsoid, cylinder)
  0x38  4   mesh          row of PRXM for kind 3, else NONE
  0x3C  4   reserved      0
```

A proxy mesh (kind 3) is a list of faces. `PRXM` rows are 16 bytes:
`u32 first vertex` (row of `PRXV`), `u32 vertices`, `u32 first face` (row of
`PRXV`), `u32 faces`. `PRXV` rows are 16 bytes: `f32 x, y, z` and
`u32 count`. A face row is the face's normal and its number of vertices; the
faces take their vertices from the vertex rows one after the other, in
order. A vertex row's `count` is 0.

The `uses` bits:

- **Bit 0**: the shape is extruded into a stencil shadow volume in retail
  mode.
- **Bit 1**: the shape casts an analytic soft shadow (section 6).
- **Bit 2**: the shape answers the game's "sphere against model" query.

**Converted files.** Four disc models have shadow-volume data (bit 0):
Crash's three copies (20 joints, 11 ellipsoids, 12 cylinders, 5 meshes) and
Coco (28 joints, 8 ellipsoids, 24 cylinders). Bit 1 is never set; a later
tool fits soft-shadow shapes. The disc writes only spheres for collision, and
no disc model has any. Proxies are written joint by joint, and for a joint:
its cylinders, its ellipsoids, its mesh (the first, when the disc chains
more). Flag bit 0 comes from the low bit of the first word of the disc
cylinder's centre, which the game reads as "rounded ends"; the centre keeps
its bits. The fourth number of a disc cylinder's two axes and its eight
spare bytes are not written: the game never reads them.

### 4.14 What a converted file does not carry

| Disc data | Why it is not in the HGP |
|---|---|
| GS register block and render-stream block of a material | PS2 state, rebuilt by the game from the fields `MATL` keeps |
| mip constants `K`, `L` | −90 and 0 in all 4,498 materials; textures have one level |
| `power` | the game copies it and never reads it |
| the per-piece record (bounds, type, flags) | type 0 and flags 1 everywhere; bounds recomputed per part |
| batches, matrix groups, strip restarts | drawing order is kept, the packaging is not |
| the split of pieces into "plain" and "blend" chains | flag bit 4 and row order say the same |
| `scale` other than in `INFO` | 1.0 everywhere |

### 4.15 Validation

A reader rejects a file, naming the block, the row and the field, when:

- the container rules of 4.1 fail, or a required block is missing, or only
  part of a group (`SHAP`/`SHPR`/`SHPD`, `PRXM`/`PRXV`, `TXAN`/`TXAF`) is
  present;
- a row is shorter than this document's size for its block;
- a reference (string, row, blob range) falls outside its target, or two blob
  pieces overlap;
- a `JNTS` parent is not `NONE` and not lower than its row; a name is `NONE`
  or repeated where uniqueness is required;
- a `PART` has both or neither of `joint` and `offset 2`, a format whose
  streams do not match its binding, an index past its vertex count, an index
  count not a multiple of 3, or an index size other than 2 or 4;
- a vertex names a joint past the `JNTS` rows, or a weight is negative or not
  finite;
- a `VFMT` has a position that is not `f32×3` alone in stream 0, a repeated
  use, an offset that is not a multiple of 4 or passes the stride, use 6, or
  a type not allowed for its use;
- the layers' part ranges, or shape ranges, overlap or leave a row out;
- an `SHPR` names a part of another layer or without flag bit 4, or a delta
  names a vertex past the part's count, or repeats or descends;
- a `ROLE` pair repeats, or a `PRXY` of kind 3 has no mesh;
- a material slot or texture animation frame names a cubemap, or `ENVM` has
  other than one row, a texture that is not as 4.5 says, a strength negative
  or not finite, or a reserved word not zero;
- a float that must be finite (matrices, bounds, positions, deltas) is not.

A tool also checks, and reports as warnings: weights of a vertex not summing
to 1 in an authored file; a part with no triangles; an unused material,
texture or joint; a joint beyond 255 influencing a part whose `joints` are
`u8×4`.

### 4.16 Writer example

The smallest valid model: one joint, one layer, one rigid triangle, one
untextured `unlit` material. Python, standard library only.

```python
import struct, zlib

def table(row_size, rows):
    return struct.pack("<II", len(rows), row_size) + b"".join(rows)

NONE = 0xFFFFFFFF
IDENT = struct.pack("<12f", 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0)

strs = bytearray(b"\0")
def s(text):
    at = len(strs); strs.extend(text.encode() + b"\0"); return at

info = struct.pack("<II32xBBHIff6f3ff", s("example 1.0"), NONE, 1, 0, 0, s("triangle"),
                   1.0, 0.0, 0, 0, 0, 1, 1, 0, 0.0, 1.0, 1.0, 1.0)
matl = struct.pack("<5I4f3f3f8Bfffi4B2f2f4f8x", s("mtl000"), NONE, NONE, NONE, NONE,
                   1, 1, 1, 1, 1, 1, 1, 0, 0, 0,
                   6, 0, 0, 1, 0, 0, 0, 0, 1.0, 0.0, 0.0, 0,
                   0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
jnts = struct.pack("<III3f", s("root"), NONE, 1, 0, 0, 0) + IDENT * 3 + bytes(4)
layr = struct.pack("<5I", s("defaultLayer"), 0, 1, NONE, 0)
vfmt = struct.pack("<5I", 0, 2, 12, 12, 0)
velm = [struct.pack("<BBBBI", 0, 2, 0, 0, 0),      # position f32x3, stream 0
        struct.pack("<BBBBI", 1, 2, 1, 0, 0)]      # normal f32x3, stream 1
vbuf = struct.pack("<9f", 0, 0, 0, 1, 0, 0, 0, 1, 0) + struct.pack("<9f", *[0, 0, 1] * 3)
ibuf = struct.pack("<3H", 0, 1, 2) + bytes(2)
part = struct.pack("<10IBBH6fI", 0, 0, 0, 3, 3, 0, 36, NONE, 0, 0, 2, 0, 0,
                   0, 0, 0, 1, 1, 0, 0)

blocks = [(b"INFO", table(96, [info])), (b"STRS", None), (b"TEXR", table(32, [])),
          (b"TEXD", b""), (b"MATL", table(128, [matl])), (b"JNTS", table(172, [jnts])),
          (b"LAYR", table(20, [layr])), (b"PART", table(72, [part])),
          (b"VFMT", table(20, [vfmt])), (b"VELM", table(8, velm)),
          (b"VBUF", vbuf), (b"IBUF", ibuf)]
blocks = [(i, bytes(strs) if d is None else d) for i, d in blocks]

body, rows, at = bytearray(), [], 64 + 32 * len(blocks)
for ident, data in blocks:
    a = 64 if ident in (b"VBUF", b"IBUF", b"TEXD") else 16
    pad = -at % a
    body += bytes(pad); at += pad
    rows.append(ident + struct.pack("<HHQQQ", 1, 0, at, len(data), 0))
    body += data; at += len(data)
tail = b"".join(rows) + bytes(body)
head = b"HGP0" + struct.pack("<HHIIQI36x", 1, 0, len(blocks), 1, 64 + len(tail), zlib.crc32(tail))
open("TRIANGLE.HGP", "wb").write(head + tail)
```

What the example shows:

- `STRS` is filled while the other rows are built, so it is packed last
  (`None` stands for it in the list).
- The material is `unlit` (shading 6) with a white diffuse, so the triangle
  shows white with no texture and no light.
- The part is rigid: `joint` 0, `offset 2` `NONE`. Its two streams sit one
  after the other in `VBUF`: positions at 0, normals at 36.
- `IBUF` holds 6 bytes of indices and 2 of zero padding.

The C reader's tests load this file; if they disagree with the script, the
script is what gets fixed here.

### 4.17 What stays outside the file

| File | Holds | Bound to the model by |
|---|---|---|
| [ANP](anp.md) clips | joint motion, blend-shape weights | joint name and layer name (or position, for the disc's shared clips); reads `JNTS` flags, pivot, orient, bind |
| character `.TXT` ([anp.md](anp.md#the-character-txt)) | which clip plays for which action; `joint`/`locator` slot overrides | file name |
| ATS scripts ([ats2.md](ats2.md)) | texture frames and UV motion over time | script name in `TXAN` |
| `NAME.SHD` | the painted under-foot shadow | file name; unchanged, dropped where PC sun shadows are on |
| NXG CUT | cutscenes | the cutscene names its models |
| [LGT](lgt.md) | lights | nothing: the renderer lights whatever is drawn |

## 5. Lighting: keeping the look, then improving it

Three stages, each selectable, the first being the default:

1. **Parity.** The disc's shading (`lambert`) and the three `game fx`
   effects, drawn natively. Same image as today within the project's rule
   (data exact, image ±2/255 plus the eye test). This is what a converted
   model does with no option set.
2. **Dynamic light on old models.** Shading `lit` (a run-time option that
   overrides `lambert`, or the value in the file) with the model's existing
   normals: this is `pclit`, fed by real material fields, for all materials
   instead of the subset it can decode from GS state. Real shadows, both
   cast and received, come with it. The old models were modelled for
   per-vertex light, so two cheap conversion options matter here: smooth
   normals (drop the `normal joint` element of 4.10 so normals follow the
   weights, optionally recomputing them from the bind pose) and recomputed
   tangents, which make rim and specular behave on low-polygon limbs. The
   stylised terms of LGT (wrap, rim) hide the faceting far better than
   physically based shading does; the default `lit` preset for converted
   characters should be the stylised one, with `PBRM` left absent.
3. **New or reworked models.** Normal maps, ORM maps, emission, eight
   influences, a second UV set, detail levels, physical materials (`lit`
   with `PBRM`). Nothing in the format distinguishes them from converted
   ones; they simply use more of it.

Ambient for `lit` comes from the level's irradiance volume (GSP `IRRV`)
sampled at the character, the equivalent of the spherical-harmonic ambient of
the 2018 engine: a character walking from sun into a cave darkens and takes
the cave's colour, which neither the PS2 game nor The Complete Saga did.

## 6. Shadows

| | Before HGP | With HGP |
|---|---|---|
| Sun shadow, cast | every skinned draw into `pcshadow` cascades | the same, from stream 0 alone; rigid parts included; a part can opt out (flag bit 2) |
| Sun shadow, received | `pclit` draws only | every `lit` material; the disc's shadings receive as scene meshes do |
| Under-foot shadow in retail mode | stencil volumes from proxies, or painted `.shd` | unchanged (`PRXY` use bit 0) |
| Soft contact shadow | none | **capsule shadows** from `PRXY` (use bit 1): a few ellipsoids per character darken the ground and nearby walls analytically, for grounding where the sun map is too coarse or in levels without a sun. The converter can fit them from the skin where a model has none |
| Self-shadowing | through the sun cascades | the same; cascade resolution near the player is an LGT setting |

Capsule shadows are optional and come last; they are listed because the asset
already exists and the block that carries it has to exist anyway.

## 7. In the game

The game's code was written for the `.GHG` structure (`NUHGOBJ_s`) and keeps
using it. HGP support therefore has three layers, following
[PC systems beside the legacy ones](../gsp-spec.md#5-scene-loading-and-game-bridge):
a reader that knows only the file, one bridge that makes the game's
structure from it, and a renderer that draws the file's parts directly.

```text
NAME.HGP ──► reader (src/port/hgp) ──► bridge (src/port/hgobjpc_bridge) ──► NUHGOBJ_s for the game's code
                                                   │
                                                   └──► parts and materials ──► renderer (src/gfx/modelpc*)
```

### 7.1 Where the code is

| Code | Role |
|---|---|
| `src/port/hgp/` (`nuhgobjpc.h`, `file.c`, `model.c`) | the reader: a small C library with no dependency on the game (like `src/port/gsp/`, whose texture and material types it uses). It makes every check of section 4 and gives a vertex's influences, a pose's matrices and the numbered slots |
| `src/port/hgobjpc_bridge.{h,c}` | the one bridge to the game's structures |
| `src/port/nuhgobj.c` | the override of `NuGHGRead` that finds the `.HGP` and calls the bridge; `nw_hgp_parse_alone` for a model with no `.GHG` |
| `src/gfx/modelpc.{h,c}`, `modelpc_host.c` | the renderer of PC models |
| `src/gfx/modelpcmtl` | turns a `MATL` row (or the game's state) into a ready-to-draw look |
| `src/gfx/modelpcfx.{h,c}` | the opening's effect materials, a renderer of their own |
| `assets/shaders/modelpc.vert.glsl`, `modelpcdepth.vert.glsl`, `modelpcgem.vert.glsl`, `modelpcflat.frag.glsl`, `modelpcfx.vert.glsl`, `modelpcfx.frag.glsl` | the renderer's shaders; lighting itself is `pclit.frag.glsl`, shared with scenes |

### 7.2 Loading: the bridge

The override of `NuGHGRead` still loads the `.GHG` image, which keeps its
place in the game's memory. It then looks for `NAME.HGP` as a loose file
beside the model's game path (`chars\a\crash\crash.hgp`), checks that its
`INFO` hash is that image's (revisions differ), and makes the `NUHGOBJ_s` the
game expects from the PC model alone: textures, materials, joints with names
and parents, `T`, `INV_WT`, slot tables from `ROLE`, locators, bounds,
layers, shadow shapes, texture animations.

- **Parts become pieces.** A part becomes one piece (geom) of a game object:
  the game draws the pieces of a joint, and of a skinned chain, as the geoms
  of one object, and no disc model chains a second object. Rigid parts hang
  under their joint, skinned parts go in the layer's chain, and skinned parts
  with shapes in the chain the game blends, each in row order. So the 26
  rigid disc pieces that sat in a layer's blend table are drawn with their
  joint's other pieces, not after every joint: the one order that is not the
  disc's.
- **Textures** take a slot of the game's table and stay on the host
  (`nw_texture_gs32`): none of the game's memory, where a bitmap texture
  would have been charged. BC1, BC3, BC7 and RGBA16F textures take a slot
  like RGBA8 ones (`nw_texture_pc`, `src/gfx/nutex.c`): the slot holds level
  0 as RGBA8 for the old path and for game code that reads texels, while the
  PC path uploads the file's own data and levels with the scenes' uploader
  (`nw_scenetexture_upload`), compressed on the GPU, decoded to RGBA8 only
  where the GPU lacks the format. The alpha keeps the file's meaning
  (`alpha_scale`). Logged once a format: `a PC model's texture of format N
  drawn as its file holds it`.
- **Joints.** A joint's parent is the game's byte read as unsigned (`0xFF`
  none), and the interpolator, the packet and the boss portraits read it so;
  the game's matrix arrays hold 256, so a model may have up to 255 joints.
  Joints no animation covers keep their rest pose (`animpc`, section 9 phase
  5, "New joints").
- **Shadow shapes.** A sphere used as a shadow volume is given to the game as
  an ellipsoid of three equal half-axes.
- **Not bridged.** A model the game's records cannot hold (more than 255
  joints, collision proxies) is left to its `.GHG`, with a line in the log.
  Without a `.GHG` such a model does not load.
- **Without a `.GHG`.** When the game asks for a model whose `.GHG` is not
  there, the `.HGP` beside its path is read alone and the object starts where
  the image would have (`nw_hgp_parse_alone`, logged as `read without a
  .GHG`); a converted file is then taken without its hash check.
- **Game code that walks vertices.** The boss portraits
  (`gameplay/bosspics.c`) and a scene's counts (`port/scene.c`) read a
  piece's vertices through the bridge (`nw_hgp_piece_mesh`,
  `nw_hgp_piece_skin`: the same vertices, made for the call and freed
  after). For a converted model they are the display list's numbers again.

### 7.3 Drawing: the renderer

The game still records a piece as a draw of its mesh; that mesh names the
model and the part, and the backend offers the draw to the renderer first.

- **Upload.** Each part is uploaded as the file holds it: the three vertex
  streams in the file's formats (attribute locations are the `VELM` uses),
  the 16 or 32-bit indices, and the shapes' position deltas as a float
  texture with a run per vertex. No VIF vertex, no fixed-point UVs or
  weights.
- **Lighting.** The renderer gives the part to the PC lighting (`pclit`),
  which lights, blends and tests it through the model's own vertex shader:
  one lighting code for scene meshes and model parts. It takes:
  - the lit programs (rigid with vertex colour, and skin): with the PC lights
    of the draw, or without any by the game's own three lights and ambient,
    per vertex, as the disc lit them;
  - the unlit program (the vertex colour alone) and the environment
    programs, rigid and skinned (the material's colour, the texture looked up
    where the normal points, through the game's UV matrix);
  - the silhouettes against the light (black where the part covers, a
    blended material as far as its texture's alpha goes);
  - a blend that writes its alpha for colour;
  - a texture that is a render target (read from the backend's copy of it,
    nearest or bilinear as the material says);
  - the glass programs, rigid and skinned: the environment's lookup scaled,
    then read where the pixel is on the screen, which with the frame's copy
    for texture is the scene behind the glass, bent by the normal.

  All through the one native fragment shader (`pclit.frag.glsl`): float
  colours, the hardware's filtering, GL blending, the alpha test as a
  discard. None of the GS's arithmetic, so a frame is no longer the same
  bytes as the legacy path's: it is held to the parity rule
  (`tools/image_parity.py`). Normals are not made unit after skinning in the
  per-vertex light, as in the old path: the per-pixel light makes them unit
  itself.
- **Shadows.** The sun's cascades and the spots' maps take a part's depth
  from the part itself (`modelpcdepth.vert.glsl`: positions, influences,
  shape deltas, UVs for a cut-out). A rigid part the game lit itself takes
  the moving objects' shadows afterwards as the level does
  (`nw_pcshadow_receive`). The heroes' silhouette mask takes its shapes from
  the parts (`nw_modelpc_silhouette`, `modelpcflat.frag.glsl`).
- **Gems** (the video option): a part whose material is a gem goes to the
  gem's own fragment shader (`gem.frag.glsl`) through `modelpcgem.vert.glsl`,
  which gives it the place and the normal in the world. If its program does
  not build, the old mesh draws the gem as before, where there is one.
- **The opening's effect materials** (`nw_rndr_mtl_fx`: the title logo's
  water, metal and paint) are a renderer of their own, `modelpcfx`: the
  part's vertices through `modelpcfx.vert.glsl` (the bob and the ring are
  made there) to `modelpcfx.frag.glsl`, which paints the effect
  in float colours. In a frame where a material shines, the parts are
  drawn once more, their light alone (`fx_light`), into a small picture that
  `gfx/postfx.c` blurs and adds over the frame (`nw_postfx_glow_end`); both paths
  share that picture. The legacy
  effects stay in `vu.vert.glsl` / `vu.frag.glsl` and `gfx/vu.c` for the
  `.GHG`'s old meshes: the two paths share no code and no shader, so a change
  to one look does not reach the other.
- **Animated textures** (ATS) go through the model's own lit shader: a
  binding's UV animation is two rows of an affine matrix applied in
  `modelpc.vert.glsl`; its addressing (repeat, clamp, mirror) and its use of
  the smaller levels are the sampler's; a texture of layers (a sequence's
  images) is an RGBA array texture and the layer shown a uniform. The fade
  by height (the `fade` shader of a `.looks` file) is an ordered-pattern
  discard in `pclit.frag.glsl`. Each of these says once in the log that it is
  drawn from its parts.
- **What is not drawn from the parts.** With old meshes made (`on`), these
  are drawn from the old mesh by the legacy path, each said once in the log
  (`modelpc: a part drawn from its old mesh (program): reason`): an effect
  material under an environment or glass program, a UV binding on glass or
  on a target, an effect on a blend that reads the frame, and the door
  silhouettes' cards. None of the 36 levels tried nor the opening logs one.
  Without old meshes (`parts`, the default) a draw the renderers do not take
  has nothing to fall back to and is not drawn; the log says so once
  (`modelpc: a part not drawn, it has no old mesh`). Scenes' meshes (the 3D
  font, the previews, the pads' pictures) are not models and are untouched.
- **Untested paths.** Octahedral normals, 16-bit joints, normalised weights,
  eight influences and a missing normal joint (the normal then follows the
  blend) are written in the shader, but no converted file has them.

### 7.4 Materials

A part's material is drawn from its `MATL` row, not from the game's render
state read back. The bridge hands the row's fields to the renderer beside the
game's material (`nw_rndr_mtl_pc`: alpha, alpha test, cutoff, filter, mip,
wrap), and `gfx/modelpcmtl` turns them into a look ready to draw: the blend
(opaque, blend, add, subtract), depth nearer-or-equal, a mask that leaves
nothing under the cutoff or a depth cutoff that leaves the colour there
without the depth, the sampler's filter, levels and addressing. The same
module makes the same look from the game's state (`nw_modelpcmtl_legacy`),
and the drawing code (`pclit`, `modelpcfx`) takes either without knowing
which.

The game's state is read instead of the row in these cases:

- the old models (`.GHG`) and every old mesh, always;
- a PC model's material the game has changed since it loaded (a fade that
  turns blending on, a change of colour mode): the fields are the material's
  only while the game's attribute words are the ones the bridge wrote. A
  change back makes them the material's again.

Each case says once in the log which way it draws (`modelpc: materials are
drawn by their files' fields`, `modelpc: a material is drawn by the game's
state`).

- **Shading.** The game's material stays `lambert` whatever the row says, so
  the game's programs are the ones its two model paths take (a skinned part
  has no other); the row's shading goes to the renderer beside the
  material's other fields (`NwPcMtl.shading`), and `pclit` picks the formula
  of 4.5 from it: `baked` the vertex colour, `lambert_add` colour plus lit
  diffuse, `lambert_alpha` the colour with the lights' alpha (the game's
  lights have none, so a failing alpha test is what draws it), `env` the
  material's colour with UVs from the normal (the matrix the game's env
  programs would have had, from the same lights), `unlit` diffuse times
  colour. `lambert` and `lit` keep the program's formula, which is per pixel
  wherever the level has PC lights (LGT) and per vertex elsewhere: the two
  draw the same today. A rigid part shaded otherwise than `lambert` takes the
  material's UV scroll as the `tricdv` program does. A material the game
  changes (a fade) goes back to the game's state, which draws it as
  `lambert`; the game-fx effects (`modelpcfx`) keep their own formulas.
- **Alpha test.** Each transparent row is given to the game as it says:
  `depth cutoff` and `mask` as the game's `GEQUAL` test (failing pixels kept
  without depth, or dropped), `never` as `NEVER`, keeping nothing, and `none`
  as `ALWAYS`. Scenes (`gscnpc_bridge.c`) map the four values the same way.
- **Wrap.** Mirror wrap is read by the part's sampler
  (`GL_MIRRORED_REPEAT`).
- **Physical `lit`.** A model's `ENVM` cube is uploaded with its textures
  (`nw_scenetexture_upload`). A `lit` material with a `PBRM` row is shaded
  per pixel by `pclit` with GSP's GGX (`pc_material_brdf`,
  `pc_environment_specular`): the level's lights, the ambient (or the
  irradiance volume) as diffuse, the normal, emissive and ORM maps, and as
  specular, in this order of preference: the scene's `PROB` probes around the
  model's box and the scene's `ENVM`; else the model's own `ENVM`; else the
  ambient light as a flat sky (a metal would otherwise be black). Inside a
  world cell of the scene's lighting the scene's own physical formula is
  used. `NUWORLD_IBL=off` drops the scene's cubes, as for scenes.

### 7.5 The switch: `NUWORLD_MODELPC`

Used only where an `.HGP` is present and its hash matches (except `alone`).

| Value | What the game does |
|---|---|
| `parts` (default) | draws from the parts, materials from `MATL`; makes no old meshes at all: a piece's mesh or skin is only the name of its part |
| `on` | `parts`, with the old meshes made as well (a part's vertices handed over as the mesh or skin the legacy path draws, `gfx/vif.h`), for what the renderers leave to the old path. An old mesh is uploaded at the first draw that needs it |
| `bridge` | `on` without the renderer (old meshes only), for comparing |
| `alone` | `parts`, and every model that has an `.HGP` is read without loading its `.GHG` |
| `check` | loads the `.GHG` as always and compares what the `.HGP` gives with it, logging each difference: joints and their three matrices, locators, slots, bounds, materials, every piece triangle by triangle (positions, normals, UVs, colours, weights, normal joints, shape deltas), shadow shapes, texture animations. A material with a `game fx` is compared by that byte alone: the game's read handler remakes it at load, for both sources alike |
| `off` | ignores `.HGP` files |

`off` and `check` never read an `.HGP` alone. Nothing installs the `.HGP`
files yet (phase 7): the game uses one only when it is there as a loose file.

## 8. Tools: glTF and Blender

The converter, the verifier and the glTF bridge are command-line Python
tools (`hgp_tool.py`, `hgp_gltf.py`); a Blender add-on uses the same code.
The add-on's guide, in Italian, is its `LEGGIMI.md`.

### 8.1 From the disc

`hgp_tool.py dump|convert|verify`: converts a `.GHG` into an `.HGP` and
verifies it against the disc. All 238 models convert with deterministic
bytes, every triangle, weight, delta, matrix and texel equal to the disc's as
the port decodes it. A converted file carries no physical values and no sky:
it is the disc's model.

### 8.2 Export to glTF

`hgp_gltf.py export NAME.HGP -o NAME.glb|.gltf`:

- the skeleton as nodes (bind pose as rest; the inverse bind matrices are the
  file's, so the eight disc models whose joints do not rest where their skin
  was bound still sit right);
- a layer's skinned parts as one skinned mesh with the file's joints and
  weights, not renormalised, and the normal joint as `_NORMAL_JOINT`;
- a layer's rigid parts as a mesh per joint under that joint, in its space as
  stored;
- a layer's shapes as morph targets on each of its meshes, by the file's
  names;
- locators as empties under their joint, slots in extras;
- every `MATL` row as a material in row order (texture, colour, blend or
  mask, sampler), the row itself in extras.

Z is mirrored as in the other bridges. The vertex colour is halved into
`COLOR_0` (the root's extras say `colour_scale` 2), and a material's diffuse
doubled into the base colour factor (the disc's 0.5, every converted
material, shows as white: lit by the game's lights it is the texture as it
is). Every node, mesh and material keeps the file's numbers in
`extras.crashwoc`. Beside the glTF, the export writes `NAME.source.hgp`, the
file it came from: the import builds on it.

Physical materials travel too: roughness, metallic, the normal, emissive and
ORM maps (glTF's `metallicRoughnessTexture` and `occlusionTexture`, one image
or two packed into one on the way back) and the emission. The shading travels
by name in the material's extras (`nuworld_ombreggiatura`: `baked`,
`lambert`, `lambert_add`, `lambert_alpha`, `env`, `lit`, `unlit`). `ENVM` has
no glTF word and stays the file's.

### 8.3 Import from glTF: editing a model

`hgp_gltf.py import NAME.glb [--base SOURCE.hgp] -o NAME.HGP`. The source is
the companion beside the glTF (`--base` when a 3D program saved it under
another name).

- Vertices are matched to the source's (position, UV, colour, weights, shape
  deltas, within a float's rounding); a source part whose triangles are all
  there is kept byte for byte, where it was; the triangles left become new
  parts, one per material, in the converter's vertex formats (matched
  vertices keep the source's bytes).
- New and changed materials, new textures (RGBA8), new joints, new, moved and
  removed locators, grown bounds. Bounds grow by each vertex, not by the
  corners of the box, so an edit inside a model keeps its collision.
- A new rigid part takes its material's colour into its vertex colours, since
  a rigid part is lit by those, not by the diffuse.
- A material of the source made physical with no shading named becomes
  `lit`; a new one stays `lambert` unless named.
- The import prints what changed, or "nothing changed, the same bytes".

Not read back: a joint's rest (kept from the source; a warning when the glTF
rests it more than 0.01 away), a joint removed (refused), normals of parts
that are kept, the source's proxies and texture animations (kept as they
are).

Blender's ways, handled: duplicate names get `.001` (stripped), bone names
are cut at 63 bytes (matched by prefix), bones are turned for display (a
quarter or half turn, undone for locators), faces on the same three vertices
are kept once (still the source's), locators come back in another order (the
source's order is kept), and bones rest without scale: Blender binds the skin
again at that rest and moves the vertices, so each joint's inverse bind is
compared with the file's and the vertices taken back. Under an unevenly
scaled joint (ninja, wizard) Blender's rest is a guess of its own: those
vertices are the source's within 0.01 (a warning says so).

### 8.4 A model from nothing

`hgp_gltf.py import NAME.glb --new [--like MODEL.HGP] -o NAME.HGP` reads the
skeleton, the meshes, locators and materials from the glTF alone, with no
source. Joints come in the glTF's node order, parents first; each joint's
rest is the glTF's. Layers come from mesh names (`model|layer|...`, as the
export writes them), or one layer.

`--like` names the model the new one takes the place of in the game:

- a joint with the same name, the same parent and the same rest (within
  1e-4) takes that model's flags, pivot and orientation, and its inverse bind
  where its whole chain matched, so the game's animations and code that know
  the joint see what they expect;
- roles (the game's named joints and locators) are matched by name, and a
  role with no match is a warning;
- the sphere and cylinder (a character's collision) are that model's, grown
  only where a vertex reaches past them.

Without `--like` the bounds are measured from the vertices and there are no
roles.

**Roles by hand.** A glTF node whose extras hold `nuworld_ruolo` (a joint's or
locator's name of the model it is like, several with commas) takes that one's
roles, whatever its own name, over the match by name; a joint takes joint
roles and an empty locator roles (crossed, a warning). It works in `--new`
and in an edit (the source is the model it is like there); a role already
where the property puts it changes nothing, so an unchanged model still comes
back byte for byte.

### 8.5 Blender add-on

The add-on opens and saves `.HGP` itself (*File › Import/Export › Modello
NuWorld (.HGP)*, and two buttons in its panel), running the converter inside
Blender's Python 3.10. The model goes into a collection of its own and only
that collection is saved: the startup cube, camera and light stay out. A save
starting from the file just saved changes nothing.

- *Salva come nuovo modello .HGP…*, with *Al posto di*, saves as `--new
  --like` does.
- The shading is a field of the material.
- `ENVM` is made from the scene's World (its equirectangular Environment
  Texture, mapped as Blender maps it, or its colour), filtered as
  `tools/gsp_ibl.py` filters (the same bytes for the same cube).
- Roles by hand (add-on 1.3): the property on bones and empties, a *Scegli
  ruolo…* search over the replaced model's roles, exported with extras.

The command line also sets physical values, maps and the sky on a file.

### 8.6 Clips on an `.HGP` skeleton

`anp_gltf.py` takes its skeleton from an `.HGP` as well as from a `.GHG`
(export and import), so a clip can move new joints and drive new shapes. A
clip exported against an `.HGP` carries the model's meshes (skinned and rigid
parts, materials, textures) with its shapes as morph targets and the clip's
weights on them, as a `.GHG` export does; the import reads the weights back.
The overlay folder accepts a character's `.ANP` and `.TXT` under `CHARS/`
beside the game's files (`src/vfs/vfs.c`).

## 9. Phases

1. This specification: **done**.
2. Converter and verifier (`hgp_format`, `hgp_convert`,
   `hgp_tool dump|convert|verify`, `tests/test_hgp.py`): **done**. 238 of 238
   models, deterministic bytes, every triangle, weight, delta, matrix and
   texel equal to the disc's as the port decodes it. The 269,778 triangles
   were also compared with the output of the game's own C decoder
   (`src/gfx/vif.c`), not only with the converter's: equal.
3. C reader and tests (`tests/c/test_hgp.c`, all 238 files): **done**. Bridge
   with `check` mode: **done**. Renderer `src/gfx/modelpc`, first stage (lit
   passes): **done**. Left: the cutscene and title models in `check`, and a
   frame with shapes through the renderer.
4. The renderer for every pass: **done**.
   - lit without PC lights, unlit, environment, silhouette and glass passes
     and target textures through the native shader; gems from the parts;
     shadow casting and receiving from the parts; old meshes uploaded only
     when a pass needs them; the opening's effect materials and their glows
     by a renderer of their own (`modelpcfx`); animated UVs, textures of
     layers, the fade by height and `trica` through the model's shader;
   - no old meshes by default (`parts`), frames equal to `on` byte for byte;
   - gems, the black heroes, the shadows' shapes and the portraits seen
     without old meshes;
   - a part's material drawn by its `MATL` row (2026-12-06);
   - textures that are not RGBA8 (BC1, BC3, BC7, RGBA16F), every shading and
     mirror wrap (2026-12-06).
   - Left for later, outside this phase: skeletons past 127 joints.
5. glTF and Blender bridge (section 8): **done** (2026-12-06): export,
   import, models from nothing, roles by hand, the Blender add-on, clips on an
   `.HGP` skeleton.
   - **New joints** (fixed 2026-12-06): the game reads a legacy animation one
     curve slot per joint of the model and never checks the animation's own
     count (`numnodes`), so a model with an added joint crashed in
     `NuHGobjEvalAnim__retail`. The port's wrapper (`src/port/animpc.c`) now
     holds the game's evaluation, plain and blended, to the joints every
     chunk covers and places the joints past them at rest under their
     parents, as the game places a joint with no curve. It logs once per
     model when it does (`its animation covers`). An added joint moves only
     with its parent until a clip names it (`.ANP` binds by name).
   - Limits: an action of a new skeleton with no `.ANP` of its own still
     plays the replaced model's legacy animation, joint by joint in order; a
     new character beside the old ones, rather than in place of one, needs
     the game's character tables (a patch), not done.
6. Conversion options for old models (smooth normals, tangents), capsule
   shadows, detail levels, text-file additions: not started.
7. Conversion at install time, with the other PC formats: not started.

## 10. Decisions

Taken on 2026-12-05:

1. **Name**: extension `.HGP`, signature `HGP0`.
2. **Container**: GSP's container, and its material, texture, vertex and
   texture-animation blocks reused byte for byte. Models and scenes share
   their blocks in every generation of the engine (section 3).
3. **Textures**: embedded, with a content hash for run-time sharing.
4. **Slot tables**: the `ROLE` block in the binary, with optional overrides
   by name in the character `.TXT`.
5. **Influences**: four in the base format, eight as a declared extension.
6. **Default look of converted characters**: the disc's shading; dynamic
   light is an option.
7. **Capsule shadows and `LODS`**: blocks reserved now, implemented last.

## 11. Status (2026-12-06)

Nothing of this is committed yet: the port's files and the tools' are
working copies.

### Complete

- **Format** (section 4) and every check of 4.15, in Python (tools) and C
  (game), saying the same thing.
- **Conversion of the disc**: 238 of 238 models, deterministic, equal to the
  disc as the port decodes it (`hgp_tool.py verify`).
- **The game** reads an `.HGP` beside the `.GHG` (hash checked) or alone
  (`NUWORLD_MODELPC=alone`, or no `.GHG`), and draws every pass from the
  parts with materials from `MATL` (`NUWORLD_MODELPC=parts`, the default; no
  old meshes): skin, rigid, shapes, shadows, gems, glass, the opening's
  effects, texture animations, boss portraits. Default frames equal the old
  path byte for byte, or within the accepted brighter deviation.
- **Past the disc**: BC1, BC3, BC7 and RGBA16F textures; the seven shadings
  and mirror wrap; the four alpha tests (`never` included); up to 255
  joints, joints no clip covers resting; a model's own sky (`ENVM`); `lit`
  with `PBRM` as a physical material (GGX, normal, emissive and ORM maps)
  lit by the level's lights and irradiance, reflecting the level's probes and
  sky, else its own, else the ambient light.
- **Tools**: glTF export and import with no loss (238 of 238 back byte for
  byte, directly and through Blender 3.4), edits (vertices, parts,
  materials, physical values and maps, shading by name, textures, locators,
  new joints and shapes), models from nothing, roles by hand, clips (`.ANP`)
  on an `.HGP` skeleton; the Blender add-on opens and saves `.HGP` and makes
  the model's sky from the World; the command line sets physical values,
  maps and the sky. 537 tool tests pass.

### Limits

- **Models left to the `.GHG`**: more than 255 joints (the game's records
  hold 256 matrices, a parent is a byte) and collision proxies (no disc
  model has them; not to be bridged unless a mod needs them). Without a
  `.GHG` such a model does not load (logged).
- **`lit` without `PBRM`** draws as `lambert`: per pixel where the level has
  PC lights (LGT), per vertex elsewhere. Forcing per-pixel light on levels
  without them is not done.
- **Physical materials** apply to parts with normals drawn by `pclit` (skin
  and lit rigid parts). Materials the game changes at run time (a fade) go
  back to the game's state and draw as `lambert`; the game-fx effects
  (specular pass, environment map, glass) keep their own formulas.
- **Scene probes and sky** reach a model only where the scene has them: no
  disc level does, so in the game today a physical model reflects its own
  `ENVM` or the ambient light. The scene path was checked with a hand-made
  hub scene (`ENVM`, and a `PROB` instead); inside a world-light cell the
  scene's own physical formula is used, not checked apart. Probes are not
  captured automatically.
- **Samplers**: `pclit`'s fragment program now reads about 17 textures, one
  past OpenGL 3.3's guaranteed 16. Current NVIDIA, AMD and Intel drivers give
  32. Tested on the NVIDIA laptop GPU only; the Intel iGPU used for profiling
  is not checked.
- **Extra joints (> 255)**: not done; a PC-only skeleton beside the game's
  would need the animation and skinning to read the `.HGP` directly.
- **Shadow volumes not seen**: removing all of Coco's shadow shapes in
  BANZAI BONSAI (level 12, where the game turns them on) changes no
  captured frame, so the sphere volumes are checked at load only.
- **New skeleton, old actions.** An action with no `.ANP` plays the
  replaced model's legacy animation by joint order; nothing lists the
  missing clips.
- **No extra character.** A character beside the game's, not in place of
  one, needs the game's character tables (a patch). Not done.
- **Roles by hand** are checked in the file, not yet seen in the game.
- **Blender:** a joint's rest is not read back for existing joints (a
  warning above 0.01), joints cannot be removed, vertices under unevenly
  scaled joints (ninja, wizard) come back within 0.01; shape-key models are
  edited through the Basis key. With an ORM map linked, the Principled
  node's roughness slider is not read (the node multiplying the map is).
  `ENVM` has no glTF word: it stays the file's unless the add-on sets it.
  3ds Max and Maya are untested.
- **Textures from the tools are RGBA8**: no tool writes BC yet; lossless
  options (exact palettes, BC7 under an error threshold, zlib) are planned
  for later.
- **Shapes:** the disc's face animations and the cutscenes drive shapes by
  number; new shapes belong after the existing ones.
- **Not started:** phase 6 (smooth normals and tangents for old models,
  capsule shadows, detail levels), phase 7 (conversion at install time),
  the converter option to recompute `bind` for the eight disc models whose
  bind and inverse bind disagree.

### Known problems

- **Files converted before 2026-12-06 of six models** (gbntro, gunboat,
  neo, neo_icon, dropship, scoobagr) say `test 0` where the converter now
  writes `test 3`: the bridge now draws a blended `test 0` material, so
  those 21 materials, invisible on the disc, would show. Reconvert them;
  converting at install (phase 7) makes this moot.
- **Capture stalls**: about one capture in 60, under six parallel runs,
  ended with exit 1 because the renderer did not draw a packet within 10 s
  (`STUCK:` in the log). The one log examined pointed at SDL's controller
  scan (appendix A.7), now off in capture mode; not seen again in 120 runs.
- **Image deviations** on FARM and AIRSHIP: the PC lighting's own
  rounding, the same with old meshes; within the accepted brighter rule.
- **Port tests**: 5 of 112 fail, none from this format. `nugscn`,
  `shadcom`, `font3d` and `rndr` (which also crashes) expect only draws in a
  packet that now ends with the fog command (`NW_CMD_PCFOG`, from the sky
  and surfaces work); `rndr`'s expectations were already stale; `texanim`
  fails as before (its file is being changed elsewhere).
- **Phase 3 leftovers**: the cutscene and title models (95) are not in the
  bridge's `check` mode.
- **Tools**: `anp_tool.py dump` does not show vector curves, so a clip
  imported without `--base` looks still there; its values are right.

No open bug is known in the format, the converter, the reader, the bridge,
the renderer or the glTF and Blender tools.

## Appendix A: verification record

How each part of the work was checked. Captures compare frames of the game
with `tools/image_parity.py` (data exact, image ±2/255 plus the eye rule;
`--brighter 6` accepts the known brighter deviation of the native shader),
always on one GPU and with one build for both sides.

### A.1 Bridge (2026-12-05)

The 238 converted models as loose files in a copy of the disc: `check` over
the 30 levels that `--level` starts loads 143 different models, every one
`equal`. With `off` and with `on`, the captures of jungle, western, disco,
space_b, castle and hub are the same bytes. The other 95 models (cutscenes,
title, credits) are read and verified by the tools but have not been loaded
by the game in `check` yet.

### A.2 Renderer, first stage (2026-12-05)

`off`, `bridge` and `on` give the same bytes on jungle with the PC lights
(`NUWORLD_LIGHTPC=pc`) and, under `NUWORLD_PCLIT=parity`, on jungle, western,
space_b, castle, hub, farm and airship; disco differs in one frame of two by
at most 1.1 deltaE on single pixels, inside the parity rule. A copy of the
shader that paints its output red changes about 2000 pixels of the jungle
frame, so the parts really are drawn by it. Without PC lights on a draw
nothing reaches the renderer: the frame is the bridge's. Shapes (faces) have
not been seen through it yet: no captured frame blends one.

### A.3 Renderer, second stage (2026-12-05)

`off` against `on`, ten frames a level: jungle, western, hub, castle, disco,
space_b, cold_a, volcano, avalanch, droid, seashell and garden pass every
rule, the largest difference 3 to 5 of 255 on scattered pixels, always the
model's own (the GS's truncations that the native shader does not repeat).
Two levels do not pass, both a glider that fills the picture:

- farm: five frames of ten have a mean up to +0.43 (green) where the rule
  allows +0.25, and groups of up to 14 pixels brighter by 3 or 4; no pixel
  past 4, the eye's rule holds.
- airship: one to five pixels a frame off by 3 or 4 that are not simply
  brighter, and in one frame four edge pixels off by up to 44 (a skinned
  edge that falls a pixel aside: the weights are floats now).

Neither comes from the parts: the legacy path against the PC lighting on the
old meshes (`NUWORLD_MODELPC=off`, `NUWORLD_PCLIT=parity`) shows the same
two, farm's mean +0.42 and the airship's pixel off by 44, in the same frames.

- The glider is brighter by 2 on most of its pixels (never past 4, 2 pixels
  of 10,600 darker): the game truncates the lit vertex colour to a whole
  number and a bright texel doubles what was cut, then truncates again; the
  native shader keeps the fractions. The known brighter deviation, here on a
  model that fills the picture, which is what takes the mean past +0.25.
- The airship's pixels that are not simply brighter are the glider's two
  wing lights, blended: the game truncates their alpha too, so they cover
  what is behind a little less (2 of 255, 3 on three pixels).
- The pixel off by 44 is one pixel at the wing's upper edge, in one frame of
  ten.

Nothing was changed for them: matching would mean repeating the GS's
truncations. With the PC lights (`NUWORLD_LIGHTPC=pc`) jungle and castle are
the same bytes `off` and `on`, shadows included; a copy of
`modelpcdepth.vert.glsl` that throws its vertices away changes 800 to 2100
pixels of them, so the shadows do come from the parts. Of these levels only
cold_a logs a part left to its old mesh (a glass program on a target
texture). One `on` run of castle ended with exit code 1 before its level
loaded and wrote no frame; three later runs of the same build and level were
clean. Not explained.

### A.4 Renderer, third stage: glass

cold_a (the only level of those tried with glass on a model) passes every
rule with the glass drawn from its part, largest difference 4 of 255; a copy
of the shader that paints glass red changes 1800 to 3900 pixels of its
frames, so the glass is drawn by it. Hub and jungle pass as before. On farm
at frame 600 two far, thin models (a flying pig, a tower) each have one pixel
that falls on the other side of an edge (off by up to 114); the frame fails
the eye's rule on those.

### A.5 Renderer, fourth stage: the opening and animated textures

The opening (`NUWORLD_OPENING`, a data folder with the `.HGP` models) passes
every rule at six moments from the logos to the title: largest difference 1
of 255 on the title logo, 3 before it. A copy of `modelpcfx.frag.glsl` that
paints red covers the whole logo and its glow (28,900 pixels), so they do
come from the parts. A sequence's layers and a UV animation (offset, scale, a
30 degree turn, mirror addressing) were tried on Crash's eyes with
`NUWORLD_ATSPC=on` in space_b, where his face shows: both pass, largest
difference 3, and the animation itself moves pixels by 57 of 255 on both
paths. The fade by height was tried by giving the logo's ring the `fade`
look: passes, largest difference 3. jungle, hub, cold_a and farm still pass.
`trica` cannot be seen on the disc (every converted material is `lambert`);
a file's `lambert_alpha` draws it since 2026-12-06.

### A.6 Without the old meshes

`parts` against `on`, same build. Every captured frame is the same bytes:
eleven levels (jungle, hub, cold_a, farm, castle, space_b, disco, airship,
western, volcano, seashell), the opening from the logos to the title, and the
NEW GAME intro from the masks to the warp room (525 frames in all). No log
names a part not drawn.

The passes no frame had shown, seen on 2026-12-06 in `off`, `on` and `parts`
(`on` and `parts` the same bytes each time):

- gems: the crystal of jungle and the blue gem of snow, Crash put beside them
  with `--poke`, `NUWORLD_CAPTURE_VIDEO=gems`. Drawn from their parts (the
  log says so); pass, largest difference 4.
- the heroes black in the door (control.cut, vblanks 19800 to 20100 of the
  NEW GAME intro, `NUWORLD_SILHOUETTES=1`, 1920 x 768). They are the models
  themselves under the lit shader's black, not a mask. Aku Aku's feathers
  failed: 750 to 950 pixels along their outline, up to 11 of 255 darker,
  because the old path's alpha comes in steps of 1/128 and the ramp that
  draws the outline shows them. The ramp now takes the alpha in the same
  steps: 65 to 93 single pixels left, one step apart, no cluster, the eye's
  rule passes. One frame (20097) has one pixel of a hard edge on the other
  side, as farm has.
- the shadows cut to their casters' shapes (the mask `nw_modelpc_silhouette`
  draws; it needs the game's bug fixes, which a capture turns on with
  `NUWORLD_CAPTURE_PROFILE=bug_fixes`): jungle and hub, drawn from the parts,
  pass, largest difference 3.
- the boss portraits (`NUWORLD_CAPTURE_PROFILE=boss_pics`): they are painted
  in memory from the model's vertices, so their sums are logged
  (`--log debug`) instead: the five pictures are the same bytes from the
  .GHG, from the .HGP's old meshes and from the .HGP's parts.

### A.7 Capture stalls

A capture ended with code 1 in 1 run of 60, twice, both on jungle's packet
1042 with six runs at once: the renderer did not draw a packet within 10 s
and the game went on without it. When it happens the log now has the reason,
the stack of the drawing thread (`STUCK:`) and any frame slower than 2 s with
where its time went. Found on 2026-12-06 from such a log: the drawing thread
was not drawing, it was inside the system's list of HID devices (SDL looking
for controllers, `HIDAPI_UpdateDeviceList`), which several captures at once
keep busy for seconds. A capture reads no controller, so it no longer looks
for them (`SDL_HINT_JOYSTICK_HIDAPI` off in capture mode only). Not seen
again in 120 runs.

### A.8 Materials by the file's fields (2026-12-06)

With one executable the frames are the same bytes with the fields and with
the game's state read back (farm, PC lights). `parts` against `on`: the same
bytes on 12 levels, the opening, the door scene of the intro, the animated
textures of space_b and hub. The old path against the default: 10 of 12
levels pass; farm and airship fail as in A.3 (not the parts); the door scene
keeps its 61 to 72 single pixels on the black heroes' edges, at most 10.

### A.9 Past the disc (2026-12-06)

- **Every shading and mirror wrap.** Crash (skinned) in hub and the glider
  (rigid) in airship with every material set to each shading: `lit` gives the
  same bytes as `lambert`, every other value changes only the model, as the
  formulas say; mirror changes only the soles, whose UVs leave 0 to 1.
  Default frames of hub, airship and castle are the same bytes as before.
- **Every alpha test.** Before, a blended row with no test became `NEVER`
  through the game's state and vanished. The six models of 4.5 rewritten
  with `test 3` give the same frames in FIRE_FLY, SEASHELL and SPACE_A, and
  `NUWORLD_MODELPC=check` finds them equal; an additive, unlit Crash with no
  test now loads from the `.HGP`.
- **255 joints.** Crash with 160 extra joints chained under a wrist (207 in
  all, the hand skinned to the last) draws the same bytes in HUB.
- **`ENVM` and physical `lit`.** In HUB, Crash in chrome and in plastic with
  a model `ENVM`, with none, with a scene `ENVM` and with a scene probe each
  show the sky they should; the default frames of HUB and AIRSHIP are the
  same bytes as before.
- **Compressed and half-float textures.** Crash with his 45 textures as 17
  BC1, 6 BC3, 4 BC7 and 18 RGBA16F (a test encoder, not a quality one) loads
  with no fallback, all four formats reach the GPU, and HUB differs from the
  normal run only on Crash (about 200 pixels, at most 30/255, the encoder's
  loss), with and without old meshes; the default run's frames are unchanged
  on HUB, CASTLE and SPACE_B.
- **Without a `.GHG`.** `alone` against the default, frames byte for byte
  equal on HUB, CASTLE, WESTERN, AIRSHIP, SPACE_B and VOLCANO (27 models read
  alone in HUB); a data copy whose `CHARS.DAT` no longer names `crash.ghg`
  loads Crash from his `.HGP` with frames equal to the normal run, and the
  same copy with `NUWORLD_MODELPC=off` (no Crash) differs.

### A.10 Tools

- **Export.** `hgp_gltf.py verify` reads all 238 converted models back from
  the glTF bit for bit (positions, UVs, colours, joints, weights, normal
  joints, triangles, shape deltas, joint and locator matrices, inverse
  binds). Blender 3.4 imports them headless: armature, skinned meshes, rigid
  meshes parented to their bones (world positions within 1e-6 of the game's
  bind pose), shape keys, locators as empties on bones, materials with their
  extras.
- **Import.** Unchanged, all 238 models come back byte for byte, directly
  (`hgp_gltf.py verify`) and through Blender 3.4 (import, export with default
  settings, import to `.HGP`). Edited in Blender (Crash: 209 vertices of the
  head moved, shape keys with them; a red box added on the `Face` bone with a
  new material): the file passes the checks and reads back, the game loads it
  from an `--overlay` folder with no error, and the capture shows the moved
  head and the red box.
- **Physical models.** 238 disc models still come back the same bytes
  through glTF, and through Blender 3.4 a physical Crash saved untouched does
  too; edits come back as made, and the maps and the World's sky show in
  HUB.
- **Blender add-on.** Tried headless: Crash, ninja, wizard and firemech
  opened and saved unchanged give the same bytes; an edit lists its changes.
  A new skinned piece and a new locator on an existing bone load in the game.
- **New joints.** Crash with 48 joints loads and plays in JUNGLE, with
  `NUWORLD_ANIMPC` off and on; on ten disc levels (JUNGLE, HUB, CASTLE,
  WESTERN, AIRSHIP, FARM, DISCO, SPACE_B, COLD_A, VOLCANO) the wrapper never
  applies, so disc models take the game's path unchanged.
- **Models from nothing.** Crash exported and imported with `--new --like
  CRASH.HGP` has the same joints, roles, sphere, cylinder and box as the
  disc's and looks the same in the game. A creature built in Blender from
  nothing (4 bones, 2 parts, a shape key, a locator) and saved in place of
  Crash loads in JUNGLE and plays its own clip (spine, tail, a squash shape);
  the warnings list Crash's roles it has no name for.
- **Roles by hand.** The Blender creature with its spine as Crash's `Back` and
  an empty as `poi_rightFoot` and `poi` gets those three roles; Crash,
  firemech, ninja and ninjaswd opened and saved in the add-on still give the
  same bytes.
- **Clips.** `walk.anp` gives the same bytes through Crash's `.HGP` skeleton
  as through his `.GHG`. A Crash with an added `Antenna` joint and a new
  shape plays a clip (`idleA.anp`, from an `--overlay` folder with
  `NUWORLD_ANIMPC=on`) that swings the antenna and drives the shape. Crash's
  meshes from his `.HGP` lie within 1e-4 of those from his `.GHG`; the new
  shape's weight of `idleA.anp` comes back within 1e-3 without `--base`,
  directly and through Blender 3.4.
