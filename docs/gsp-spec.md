# GSP 1.0 — Scene format and implementation guide

GSP is NuWorld's native scene format. This document defines its complete
initial release: container, binary records, transforms, materials, water,
visibility and runtime integration. It is intended for an independent
editor/exporter author or a maintainer integrating the implementation into
another branch. It starts with the binary contract and describes the
rendering and game integration separately.

The file signature is `GSP0`; the version is **major 1, minor 0**. Every
feature described here, including wave attributes, effect parameters,
PBRM, WATR, ENVM/PROB, rooms/portals/PVS and irradiance volumes, belongs to this single format definition.
The reference loader accepts exactly this header version.

## Reading this guide

- **Writing a new scene:** read sections 1–4, then the working example and
  interchange guidance in section 10.
- **Implementing a reader:** use the container rules and block layouts in
  sections 3–4, then the validation procedure in section 9.
- **Integrating the game/runtime:** read sections 5–7 and the dependency
  and integration checklist in section 11.
- **Converting original data:** also read section 8 and Appendix A.

## Contents

1. [Scope and related assets](#1-scope-and-related-assets)
2. [Conventions](#2-conventions)
3. [Container](#3-container)
4. [Binary blocks](#4-binary-blocks)
5. [Scene loading and game bridge](#5-scene-loading-and-game-bridge)
6. [Rendering contract](#6-rendering-contract)
7. [Runtime options](#7-runtime-options)
8. [Conversion from original scenes](#8-conversion-from-original-scenes)
9. [Validation](#9-validation)
10. [Writer example and editor interchange](#10-writer-example-and-editor-interchange)
11. [Reference code and integration checklist](#11-reference-code-and-integration-checklist)
12. [Supported features and implementation limits](#12-supported-features-and-implementation-limits)

Binary layout requirements are independent of the current graphics API.
Renderer behaviour and original-game compatibility are identified in their
own sections. Reserved tags do not imply implemented features.

## 1. Scope and related assets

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
| character and object lights | `NAME_PC.LGT` ([LGT specification](formats/lgt.md)) |
| sky and fog | the [NAME_PC.SKY profile](formats/sky.md); outside this format |
| collision | `NAME_PC.TER` ([TER specification](formats/ter.md)) |
| object behaviour (switches, contacts, sounds, authored paths) | OBT/OBP ([obj-spec.md](obj-spec.md)), AMT ([anm-spec.md](anm-spec.md)) |
| texture animation programs | ATS scripts ([formats/ats2.md](formats/ats2.md)); the GSP only names the script and the frames |
| the level's animated water surface | the game's water code (`nuwater`), which drives the GSP's water materials (section 6.5) |

Design rules the format follows:

- **Its own container**, signature `GSP0` (not the NuCorePC container of
  ANP/NXG CUT/OBP): big binary blobs aligned for direct upload.
- **Data exact to the byte** against the disc for converted scenes: positions,
  UVs, colours, texels and triangle order come out identical (section 9).
- **Nothing of the PS2 in the file**: no VIF packets, DMA tags, GS registers,
  palettes, swizzling, pointers or superbuffer images.
- **What the game does with the data** (material state, draw order,
  animation, visibility) is written as named data, and the PC renderer does it
  with ordinary GPU means.
- **Times in game frames**, as ANP and NXG CUT.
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
  in ANP and NXG CUT. Divide by the simulation rate of the revision being played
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

## 3. Container

```text
header, 64 bytes
  0x00  4   signature   "GSP0"
  0x04  2   major       1
  0x06  2   minor       0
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
(the writer example in section 10). The disc's `.GSC` starts with
`RNC\x02` or `NU20`, so the signature alone tells the formats apart.

Version fields are `u16 major = 1`, `u16 minor = 0`. Readers implementing
this release reject any other header version. Writers use block version 1
and zero all reserved bytes. An optional unknown block can be skipped when
its must-understand flag is clear; this does not relax header-version checks.

Rules for a reader:

- **Reject** a different signature, a version other than 1.0, a size other than the
  file's, an unknown header flag, a wrong CRC when the flag says there is one,
  a non-zero CRC without the flag, a block outside the file or overlapping
  another, a misaligned offset, an id that appears twice, or a required block
  that is missing.
- **Skip** an unknown block, unless it has the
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

A row may carry additional trailing fields, which a reader skips using its
declared row size. The fixed fields listed here must all be present; a row
shorter than its defined minimum is invalid. Optional behaviour uses the
explicit defaults of the relevant block, not shortened required records.

### Blobs

`VBUF`, `IBUF` and `TEXD` are raw bytes without a header. Tables refer into
them with offsets **from the start of the blob** and sizes in bytes. Each
piece (a mesh's vertex stream, its indices, a texture) starts at a multiple
of 4 and belongs to exactly one reference: overlapping pieces are an error.
Bytes between pieces are alignment padding and are zero. Blob offsets are 32
bits in this version, so a blob holds up to 4 GB.

## 4. Binary blocks

| Id | Required | Contents |
|---|---|---|
| `INFO` | yes | where the scene comes from, and its mode |
| `STRS` | yes | strings |
| `TEXR`, `TEXD` | yes (0 rows / 0 bytes allowed) | textures |
| `MATL` | yes | materials |
| `PBRM` | no | physical roughness/metallic factors |
| `WATR` | no | painted water flow and reflection cubemap |
| `ENVM` | no | GGX-prefiltered specular environment |
| `PROB` | no | named local specular probes with world-space box projection |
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
| `IRRM`, `IRRR` | no (both or neither, and only with `IRRV`/`IRRP`) | the volume's responses to the sky: indirect light that follows it |
| `ROOM`, `RMND` | no (both or neither) | world-space visibility cells and their node memberships |
| `PORT`, `PRTV` | no (both or neither) | named convex portals between cells |
| `PVSR`, `PVSI` | no (both or neither) | potentially visible cells per camera cell |

Tags reserved for later versions (new levels): `DEPS` (dependencies), `LODS`
(levels of detail), `SUBS` (sub-scenes).

### `INFO`: the scene

One row of 48 bytes:

```text
  0x00  4   converter   string reference: name and version of the tool that wrote the file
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
  0x10  4   alpha scale   f32: multiplier of the decoded alpha; normally 1.0
  0x14  4   offset        into TEXD
  0x18  4   size          in bytes
  0x1C  4   reserved      0
```

`TEXD` holds the levels one after another, largest first; each level is the
width and height halved (at least 1), rows top to bottom, bytes `r g b a` for
`rgba8`, standard 4 × 4 blocks for BCn. A cubemap has 6 faces per level, in
the order `+X −X +Y −Y +Z −Z`. The size must match exactly.

RGBA16F stores four IEEE half floats per pixel in R, G, B, A order, with no
row pitch or per-level padding. RGBA8 alpha is decoded as `byte / 255`;
RGBA16F alpha is the stored floating-point value. `alpha scale` multiplies
that decoded value in either case. The DATA flag describes the texture's
role; it does not change its byte layout.

At each mip, one face occupies `width × height × 4` bytes for RGBA8 or
`width × height × 8` for RGBA16F. For BC1 it occupies
`ceil(width/4) × ceil(height/4) × 8` bytes, and for BC3/BC7 the block size is
16 instead of 8. Sum all mips, multiplying each by six for a cube. Both
dimensions are halved with integer division and clamped to at least one
after each mip. Faces and mips are tightly concatenated within a texture.

The native uploader supports **BC1, BC3 and BC7**, including supplied mip
chains, non-power-of-two 2D textures and cubemaps. BC1 uses the RGBA/DXT1
variant, preserving its one-bit transparency; BC3 preserves interpolated
alpha; BC7 supports all eight modes. Decoded alpha uses the same
`alpha scale` as RGBA8. Colour and DATA textures both upload as UNORM:
the shader's existing colour boundary handles colour decoding, so the
uploader must not introduce automatic sRGB decoding.

Compressed GPU storage is used when S3TC/DXT1 or BPTC is supported. BC7
requires OpenGL 4.2 or the ARB/EXT BPTC extension; the renderer still works
on OpenGL 3.3 without it by decoding BC7 into RGBA8 at load time. BC1/BC3
use the same fallback when their extension is missing. A driver rejecting
a compressed layout retries the whole texture as RGBA8. The fallback
uses the vendored MIT-licensed bcdec decoder and preserves mip/face order.
`NUWORLD_BC=decode` forces this path for comparison. Decompression adds
loading work and uses uncompressed GPU storage; it is not done every frame.
The uploader does not recompress RGBA textures or generate missing mips.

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

Rows of 128 bytes, **in disc order** for converted files.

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
  0x3E  1   test          0 none, 1 depth cutoff, 2 mask, 3 never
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
  0x68  16  fx_params     f32 × 4, the numbers of the effect "game fx" selects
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
| 5 | `lit` | per-pixel lighting by the PC world lights; `lambert_add` when those lights are inactive | 0 |
| 6 | `unlit` | `diffuse` | 0 |

The base pixel combines `tex base` and vertex colour with the texture's
alpha scale. Emission is added in the `lit` path described in section 6.2. `Σ lights` sums `light colour × max(n · l, 0)` over the
lights the PC `.LGT` gives the scene's objects (today the three fixed lights
of the game's `SetLevelLights`). Values are in "1 = white"; 255/128 is the
disc's over-exposure ceiling. Vertex alpha passes through unchanged, except
in `lambert_alpha`. The per-pixel `lit` path and its emissive contribution
are described in section 6.2.

**Material maps in `lit`.** `tex normal` and `tex orm` must refer to flat
textures flagged as data; `tex emissive` must be a flat colour texture.
MATL slots are sampled as two-dimensional images; water reflection cubes
are bound through WATR. Colour texture encoding and the scene's vertex/
material colour convention are separate from storage precision: RGBA16F
does not itself select a colour transfer function. The current renderer's
PC colour handling is described in section 6 and the LGT specification.
A reader must reject the wrong flag or a cubemap in any map slot.
Unbound map slots use the defaults described below.
Normal maps use tangent-space RGB (`2 * texel - 1`, OpenGL/glTF +Y), with
the stored tangent and its handedness, or a frame derived from position and
UV derivatives if tangents are absent. Both paths use the same handedness.
Degenerate UVs retain the surface normal. ORM's red channel multiplies only
indirect light, including the irradiance volume, local ambient and ambient
rim. Green roughness and blue metallic are consumed by the physical BRDF
when ORM is bound or `PBRM` explicitly enables it. Without either, the
legacy PC lighting expression is retained.
Emissive is the material's emissive RGB multiplied by the emissive texture,
or the constant RGB alone when no emissive texture is bound. It is added
after lighting, before tone mapping, without changing opacity.

**`test` and `cutoff`**: what alpha does to depth.

- `0`: no test.
- `1`, **depth cutoff**: the pixel always blends, but writes depth only where
  its alpha is ≥ `cutoff`. All 1,320 transparent disc materials use it (1,228
  blend, 86 add, 6 subtract; cutoff 126/128 in almost all, 5/128 to 255/128 in
  the rest). The renderer draws it in two passes: the pixels at or above the
  cutoff with depth writes, then the ones below without.
- `2`, **mask**: a pixel with alpha < `cutoff` is not drawn.
- `3`, **never**: no pixel is drawn, whatever its alpha. The material stays
  for game code that names it or changes it at run time. It is what a
  transparent PS2 material whose alpha test can never pass (`NEVER`, keep
  nothing) shows: nothing.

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

**`fx_params`**: four numbers whose meaning depends on the effect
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

### `PBRM`: physical material factors

Optional rows of 16 bytes: `u32 material`, `f32 roughness`, `f32 metallic`,
`u32 flags` (must be 1, enabling the physical BRDF). Material rows must exist
and appear at most once. Both factors must be finite in [0,1].

When absent: roughness 1; metallic 1 if ORM is bound, otherwise 0. Physical
lighting is enabled by ORM or a PBRM row. Effective values are
`roughness * ORM.g` and `metallic * ORM.b` (missing ORM is white). Thus a
packed map can be used without scalar factors; an untextured metal uses
PBRM alone. Red AO remains independent of the two factors.

The `lit` path uses GGX distribution, Smith visibility and Schlick Fresnel,
with dielectric F0 0.04 mixed toward the base colour by metallic. Metallic
suppresses diffuse; roughness broadens highlights, with a small numerical
floor. The sun, local and spot lights and directional zone light use this
BRDF. Ambient/irradiance supplies diffuse light, scaled by (1-metallic).
An optional ENVM supplies specular IBL and reduces diffuse by the environment
Fresnel weight. The water cubemap belongs to water only.
This explicit material BRDF does not require the old profile's optional
Blinn specular strength. Normals use the inverse transpose of the object
matrix; mirrored transforms also reverse tangent handedness.

### `WATR`: high-quality water bindings

Optional rows of 32 bytes:

```text
0x00  u32  material           row of MATL, unique in this block
0x04  u32  flow               flat DATA TEXR, or NONE
0x08  u32  reflection         square colour CUBE TEXR, or NONE
0x0C  u32  flags              zero
0x10  f32  flow strength      finite >= 0 (default 1)
0x14  f32  flow tiling        finite > 0 (default 1)
0x18  f32  reflection strength finite [0,1] (default 0.65)
0x1C  f32  reflection roughness finite [0,1] (default 0.08)
```

Flow is `(RG * 2 - 1) * strength`, in surface units per second; paint neutral
as RG 0.5. Blue/alpha are unused. The lookup is in the water surface's local
planar coordinates times tiling, using the axes of section 6.5 (XZ for a
horizontal surface, XY for a waterfall). It does not use the mesh UV0.
A flow image must be painted/baked for that planar projection. Cubemap
faces and mip layout follow TEXR; the CLI builds the full mip chain.

These bindings are used only by `enhanced_high`. The 32-step screen-space
ray marcher tests crossings of the opaque depth copy and reads the matching
colour copy. Its origin must be visible in the depth copy, and the ray must
travel above the water plane: starting behind a nearby silhouette is not
an intersection. Back-facing ripple normals and reflected rays below the
surface contribute no reflected light. Roughness blurs hits and chooses
the cubemap mip. Hits fade
near the screen edge and at long distances into the supplied cubemap;
without one a sky-colour approximation is used. Fresnel controls mixing
with refraction. Off-screen or hidden geometry cannot appear in SSR; this
is not a planar reflection camera or temporal SSR. Flow and reflection use
texture units 1 and 2, depth 6; the complete shader stays within 16 units.

### `ENVM`: specular image-based lighting

Optional, exactly one 16-byte row:

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | TEXR row of the prefiltered environment cubemap |
| 4 | f32 | nonnegative intensity, 0 disables the contribution |
| 8 | f32 | rotation about world Y, radians |
| 12 | u32 | reserved, zero |

The texture is square, power-of-two, **RGBA16F**, with both CUBE and DATA
flags. It stores finite, nonnegative **linear radiance**, including values
above 1. Its complete mip chain ends at 1x1: mip 0 is sharp; mip L represents
perceptual roughness `L / (levels - 1)`. The mips must be convolved with GGX,
not generated by ordinary image downsampling. Alpha is unused and finite.
Intensity and rotation must be finite. There is no ENVM default image.

The PBR `lit` path samples this cube in the reflected view direction and
uses the analytic Karis/Lazarov split-sum environment BRDF approximation.
Metallic and roughness factors/maps apply; AO modulates the environment.
The existing ambient/IRRV remains the diffuse indirect term, with its
physical-material diffuse energy reduced by the environment reflection
weight. HDR radiance is preserved through the common scene pipeline.

A scene with ENVM or PROB supplies its own physical materials. The first drawn
scene with either also supplies the frame's default for physical GSP objects
whose scene has neither, such as shared objects. This reference is cleared
at the start of every frame. Classic baked/Lambert materials retain their
existing lighting. The environment and water cube share texture unit 2;
both are cube samplers and are rebound per draw. No extra texture unit,
runtime cubemap capture or per-frame filtering is required.

`tools/gsp_ibl.py` filters an existing RGBA8 colour cube or DATA RGBA16F
linear cube in a GSP, appends a named filtered texture and sets ENVM:

```text
python tools/gsp_ibl.py input.GSP --cube 4 --output lit.GSP --size 64 --samples 128 --strength 1 --yaw 0
```

`--cube` is the input TEXR index; `--yaw` takes degrees. RGBA8 colour input
is decoded with gamma 2.2 (DATA input is already linear). The source cube
and material/water bindings are retained. The tool preserves unrelated
blocks, extra record fields and the CRC. Use more samples/resolution offline
when the environment contains small bright sources. Sampling one global
environment has no finite projection distance. Use PROB for local box projection.

### `PROB`: local specular probes and box projection

Optional table, up to 64 rows of 64 bytes. All positions, bounds and blend
distances use world units; boxes are axis-aligned and static.

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | nonempty, unique probe name in STRS |
| 4 | u32 | TEXR row of a GGX-prefiltered cubemap, using the same texture requirements as ENVM |
| 8 | 3 x f32 | world-space capture position |
| 20 | f32 | nonnegative intensity; zero disables this probe |
| 24 | 3 x f32 | world-space box minimum |
| 36 | 3 x f32 | world-space box maximum |
| 48 | f32 | nonnegative inward blend distance |
| 52 | f32 | world-Y cube rotation, radians |
| 56 | i32 | selection priority, larger values first |
| 60 | u32 | reserved, zero |

The box serves as both influence and projection volume. Its finite capture
position must lie strictly inside the box. Extents must be finite and positive.
Blend distance cannot exceed half the smallest extent. All numeric parameters
must be finite. A zero blend distance gives a hard boundary; a positive distance
fades from zero at the boundary to full influence inside, using smoothstep.
The reader validates the cubemap's complete roughness mip chain and finite,
nonnegative linear radiance, as for ENVM. PROB does not require ENVM.

The renderer intersects each physical mesh draw's transformed world AABB
with the probe volumes. It selects at most two enabled probes, ordered by
priority, squared distance of capture from draw centre, then file order.
This selection is independent of camera position. Within that draw the
shader computes influence per pixel. If influence sums to less than one,
the remaining weight comes from ENVM; otherwise local weights normalize
to one. Without ENVM the remainder contributes no specular radiance. AO,
roughness and metallic still apply. The selected priority ranks probes;
it does not alter their per-pixel blend weights.

For each contributing local probe, the shader intersects the reflected view
ray with the box exit, subtracts the capture position, rotates into cube
space and samples the roughness mip. This corrects parallax against the
box walls, including rays parallel to an axis. A box approximates its room;
it does not represent detailed occluders, moving geometry or curved rooms.
More than two overlapping probes, or a mesh spanning several rooms, needs
appropriate mesh splitting/priority in the authoring tool. Rotated projection
boxes, automatic capture, probe updates and streaming are not implemented.

The scene's ENVM/PROB context overrides the frame fallback when it supplies
either block's data. Otherwise it inherits the first drawn scene's context.
`NUWORLD_IBL=off` disables both global and local contributions. Classic
baked/Lambert shading is unchanged. Local cube samplers use units 0 and 1;
the global/water cube uses 2. Flow and normal maps share the sampler on unit 3,
and water/global reflections share their cube sampler. The complete scene
shader stays within sixteen active fragment samplers on OpenGL 3.3.

Author the probes with `tools/gsp_probes.py`:

```json
{
  "probes": [
    {"name":"hall", "cube":4, "position":[0,2,0],
     "bounds":[-5,0,-5,5,4,5], "blend":1,
     "strength":1, "yaw":0, "priority":0}
  ]
}
```

```text
python tools/gsp_probes.py input.GSP probes.json --output lit.GSP --size 64 --samples 128
```

`cube` refers to an existing source cube; the tool GGX-filters it offline,
sharing a filtered result when several probes use the same source. Set
`"prefiltered":true` to reuse an already filtered ENVM-compatible texture.
JSON yaw takes degrees. The tool replaces PROB while preserving ENVM,
geometry, material bindings and unrelated blocks. It does not capture the
scene: provide a cubemap corresponding to the specified capture position.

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
  0x00  1   use       0 position, 1 normal, 2 tangent, 3 uv0, 4 uv1, 5 colour, 6 wave
  0x01  1   type      1 f32×2, 2 f32×3, 3 f32×4, 4 f16×2, 5 f16×4,
                      6 snorm16×2 (octahedral normal), 7 snorm16×4, 8 unorm8×4,
                      9 u8×4 (integers, read as integers)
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
| 1 | normal | `f32×3` | the original non-water normal, including on baked materials: later glass/specular/environment passes can use it; water uses computed geometric normals (mesh flag bit 1) |
| 1 | uv0 | `f32×2` | `k / 4096`, exact |
| 1 | colour | `f16×4` | `k / 128`, exact (up to 255/128) |

Strides 12 and 28.

**The water format**, the second format of converted scenes: the same,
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
  Game code that counts instances by index, such as terrain platforms and
  visibility, finds the same numbers as with the `.GSC`. An empty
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

Curves are evaluated as ANP and NXG CUT evaluate them, with the same rules and the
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
applies the matrix as it comes, with no additional coordinate flip.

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

### World-space visibility: `ROOM`, `RMND`, `PORT`, `PRTV`, `PVSR`, `PVSI`

These optional blocks complement the camera-rail VIS tables. Existing
scenes without them behave identically. ROOM requires RMND and at least
PORT/PRTV or PVSR/PVSI. Each pair is present together, even for zero rows.
Up to 4096 rooms and 16384 portals are supported.

**ROOM**, 32-byte rows: `f32 min[3], f32 max[3], u32 first_node, u32 nodes`.
Bounds are finite nonempty AABBs in world space. The final fields select
a run in **RMND**, whose 4-byte rows each contain a NODE index. A node may
belong to multiple rooms; visibility is their union. An unassigned node
always draws normally. Assign geometry conservatively to every room from
which it may be visible; large geometry spanning cells can remain unassigned.

**PORT**, 32-byte rows:

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | nonempty, unique portal name in STRS |
| 4 | u32 | first room |
| 8 | u32 | second, different room |
| 12 | u32 | first polygon point in PRTV |
| 16 | u32 | point count, 3 to 16 |
| 20 | u32 | flags: bit 0 initially open; all other bits zero |
| 24 | 2 x u32 | reserved, zero |

**PRTV** has 12-byte `f32 xyz` rows in world space. A portal is two-sided,
convex, planar and consistently wound. Its first three points must be
noncollinear; consecutive vertices must differ. All vertices must lie in
both cells' bounds, including their common boundary. The reader uses
0.001 world-unit tolerance for planarity/bounds and 0.0001 for convexity.
Cell bounds should include their doorway; separated boxes need an
intermediate doorway cell. A portal's plane is derived, not stored.

**PVSR**, 8-byte rows: `u32 first, u32 count`, exactly one row per ROOM.
Each selects a run of **PVSI** 4-byte room indices. Lists are sorted,
unique, in range, and include their own room. They must be conservative
supersets of potential visibility, including states where doors are open.
The loader checks structure, not whether an authored PVS is geometrically
conservative. An incorrectly authored list can hide geometry.

At runtime the eye selects every containing cell (union on boundaries).
PVS, when supplied, bounds the candidate set. Open portals are traversed
by clipping each doorway polygon against the preceding portal cones and
planes. This is position-dependent visibility in all directions; the
normal camera-frustum test still removes off-camera objects. PVS alone
also works without PORT/PRTV. With both, the results are intersected.

Outside all cells, on invalid camera positions, or without query storage,
the scene draws normally. Traversal has limits of 24 path rooms, 128 clip
planes, 64 clipped vertices and 2048 work items; reaching one draws the
PVS candidate superset instead of hiding uncertain geometry. Query results
are cached by eye position and invalidated by portal changes.

The game bridge applies this to recognized static scene instances.
Animated nodes, descendants of animated nodes, sky, externally moved
instances and objects drawn through an unrecognized transform stay
conservatively visible. This does not automatically partition/cull legacy
characters or gameplay entities. Hidden GSP geometry remains in the packet
for shadow casting; its main colour draw is skipped. Existing camera-rail
visibility remains a separate condition, so omit inappropriate rail VIS
data for authored free-camera levels.

Door gameplay can call `nw_gsp_portal_open(scene, name, open)`; the pure
scene API is `NuGScnPCPortalOpen`. Door/animation state is not inferred
automatically. `NUWORLD_ROOMVIS=off` disables cell culling for comparison;
`trace` logs its first colour rejection. Neither changes the original VIS.

Author the metadata with `tools/gsp_visibility.py`:

```json
{
  "rooms": [
    {"name":"hall", "bounds":[-5,0,-5,5,4,0], "nodes":["hall-wall"]},
    {"name":"room", "bounds":[-5,0,0,5,4,5], "nodes":["room-wall"]}
  ],
  "portals": [
    {"name":"door", "rooms":["hall","room"], "open":true,
     "points":[[-1,0,0],[1,0,0],[1,2,0],[-1,2,0]]}
  ]
}
```

```text
python tools/gsp_visibility.py input.GSP rooms.json --output cells.GSP
```

Nodes can be named or indexed. A room's optional `pvs` array names its
potentially visible rooms. Without an explicit list the tool emits the
whole connected component, treating closed doors as open. This is a safe
**connectivity bake**, not a geometric PVS/occlusion baker; runtime portal
cones provide the finer rejection. Omit `portals` for PVS-only content.
The tools never change geometry, collision or gameplay rules.

### Indirect light: `IRRV` and `IRRP`

A grid of light probes over the scene: at any point, the light that reaches a
surface from every direction (bounced light and sky), as a function of the
surface's normal. It feeds the PC lighting ([LGT specification](formats/lgt.md))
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

#### Indirect light that follows the sky: `IRRM` and `IRRR`

`IRRP` is the light of one moment: the sky the bake was given. A bake whose
sky is a [sky profile](formats/sky.md)'s gradient (and its sun) can also keep
what each colour of that sky gave every probe. With those, the game weighs
the probes again whenever the profile shows other colours, and the indirect
light follows the sky without another bake. Both blocks are optional, come
together, need `IRRV`/`IRRP`, have version 1 and the "must understand" flag
clear: a reader that does not know them skips them and has the volume of the
one moment, exactly as a file without them.

The sky is a sum of four colours, always in this order: the gradient's
**zenith**, **horizon** and **ground**, and the **sun**.

`IRRM`, the moment: exactly one row of 64 bytes, 16 f32.

```text
  0x00  12  zenith        f32 r, g, b: the colour the probes were baked with
  0x0C  12  horizon       f32 r, g, b
  0x18  12  ground        f32 r, g, b
  0x24  12  sun           f32 r, g, b; 0 0 0 when the bake had no sun
  0x30  4   power         f32: the gradient's power at the bake
  0x34  12  sun_dir       f32 x, y, z: towards the sun at the bake; 0 0 0 without one
```

The colours are **linear**, in the scale of the probes (the profile's
`bake.scale` already applied), and each is ≥ 0. `power` and `sun_dir` are
what the responses hold fixed: they say what the responses were made for and
take no part in the arithmetic.

`IRRR`, the responses: one row of 64 bytes for each probe, in `IRRP`'s
order. Each row is 16 f32, four for each colour of the sky:

```text
  0x00  16  zenith        a, bx, by, bz
  0x10  16  horizon       a, bx, by, bz
  0x20  16  ground        a, bx, by, bz
  0x30  16  sun           a, bx, by, bz
```

A colour's four floats are what a sky of that colour alone, at strength 1,
would have added to the probe's `a`, `bx`, `by` and `bz` in every channel.
They are premultiplied by the probe's `w`, as the probe is, and may be
negative (the sun's disc hides the sky behind it, which the gradient's
colours lose).

**Weighing.** For the sky's colours now, `c[t]` (linear, in the same scale as
the moment's `m[t]`), a probe's coefficient `j` (`a`, `bx`, `by`, `bz`) of
channel `k` is

```text
probe'[j][k] = probe[j][k] + Σt (c[t][k] − m[t][k]) × response[t][j]
```

and `w` stays the probe's. With `c = m` the probes are `IRRP`'s. Because the
bake is linear in those four colours, the result is the bake that another
sky's colours would have given, whatever they are. It is not the answer to
what the responses hold fixed: a gradient of another `power`, or a sun
elsewhere in the sky, needs another bake; the sun's part then stays where
the bake had it, scaled by the sun's colour, and goes when the sun does.
Surfaces answer as before: the colour a ray's hit shows does not change
with the sky (the bake carries no bounce of the sky's light).

**Errors**: `IRRM` without `IRRR` or the reverse; either without
`IRRV`/`IRRP`; `IRRM` with other than one row; `IRRR` with other than one row
a probe; a value not finite; a colour or the power below 0.

**The bake** (the LGT side: the library `src/port/irrvbake/` and the command
`nuworld_irrv_bake <scene.GSP> -o <scene.irrv> [--sky r g b] [--cell c]
[--rays n] [--max-probes n]`) reads the GSP and casts the same rays from
every probe:

- Only the visible, opaque, non-sky nodes' meshes block rays.
- A hit sees the vertex colour (`k / 128`) × the material's alpha-weighted
  mean texel (untextured: 128/255), made linear with gamma 2.2 (the part of a
  colour above 1 is intensity and stays linear).
- A miss sees the sky (`--sky`, in the game's units; the LGT global ambient;
  or `--sky-file`, the level's [sky profile](formats/sky.md) along the ray).
- With `--sky-file`, the responses (`IRRM`/`IRRR`) are kept when a drive of
  the profile moves one of the sky's colours, or with `--responses`; never
  with `--no-responses`. The volume's own bytes are the same either way.
- A probe whose rays hit back faces is inside geometry: past 10 % of the rays
  its validity `w` falls, and at 35 % it is 0.
- The rays are projected on first-order spherical harmonics, cosine-convolved
  and divided by π, so a uniform sky of colour `c` gives `E(n) = c`: the
  volume can stand in for the global ambient.

**The `.irrv` file** the bake writes holds the two blocks one after the other,
each a 16-byte header (`id[4]`, `u16` version 1, `u16` flags 0, `u64` size)
followed by the block's bytes, table header included (rows, row size, rows).
Validate the blocks with the reader's rules before copying them into the GSP.
Replace the existing volume blocks, preserve the other blocks byte for byte
and recalculate the CRC if present.

## 5. Scene loading and game bridge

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
   revision never runs; the `.GSC` loads instead. An explicitly authored
   GSP (`INFO.origin=1`) is accepted without the source hash check, so a
   new glTF scene can replace the requested scene key.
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
| the irradiance volume (to the renderer) | from `IRRV`/`IRRP`, with `IRRM`/`IRRR` when the file has them (5.5) |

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
and a serial that is new for each volume loaded; and, when the file has
them, the `IRRM` colours and a pointer to the `IRRR` rows. For such a volume
the bridge also gives the frame the sky's colours as the level's sky profile
shows them (`nw_skypc_volume`, then `nw_rndr_pc_volume_sky`); a frame without
them has the volume of its one moment. The volume belongs to the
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

No additional binding file is required for these scene names.

### 5.7 Lifetime

The PC scene lives until the game frees its scene records; the bridge then
frees the PC scene, its visibility table and its registration, and the
renderer frees its GPU copy on its own thread. `NuGScnRemove` is skipped for
PC scenes (it would clear the game's material list for materials that were
never listed).

## 6. Rendering contract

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
mid grey). With HDR enabled, this byte-to-display normalization precedes
the linear colour transfer; values above 128 in an untextured PS2 colour
are still display colours rather than excess HDR intensity.

**`lit`** lights each pixel with the level's PC lights in the world
(`assets/shaders/pcworld.glsl`, the LGT's world lights: ambient or the
scene's irradiance volume, the sun with its cascaded shadow, the local
lights of the pixel's grid cell with the spots' shadows, zones, local
ambients and shades). With HDR enabled, `pctone.glsl` returns linear radiance:
`radiance = albedo(vertex colour × diffuse) × albedo(texel) × light + light_in(emissive)`.
The scene-wide display pass applies exposure, tone mapping and display encoding once,
after world geometry, objects and effects have been composed.
The normal and position go to the world through the draw's matrix; the
normal is turned toward the side the eye sees (two-sided materials). The
world lights exist only when the level's lighting runs in the PC profile
(`NUWORLD_LIGHTPC=pc` or the level's `.LGT` `mode pc`); otherwise `lit`
falls back to `lambert_add`, lit per vertex.

The optional normal, emissive and ORM maps follow the material's animated
UVs and filtering. A normal map changes the lighting normal; ORM's red
channel changes the indirect light only. The texture's colour transfer is
not applied to normal/ORM data. Missing maps give the same result as before:
surface normal, no added emission (with emissive RGB zero), occlusion 1.
The maps belong to the scene material actually drawn; a forced material
from another scene or an added effect pass does not inherit them. Sprites,
water and glass retain their own paths. Material maps use texture units
3–5; the base texture remains on 11.

The objects the game draws itself from a PC scene (crates, fruit and the
other `STUFF/` and level objects it lights as objects) carry the PC lights of
the object in their command, as a legacy object does. In the PC profile they
are drawn `lit` too, with the albedo rule of the PC-light path for legacy
objects (`gfx/pclit.c`): a `TRIC` material (`lambert_add`) adds the vertex
colour to the light times the diffuse; a `TRICDV` material multiplies the
light by the vertex colour:
`radiance = (light_in(emit) + albedo(lit) × light) × albedo(texel)`.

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

**Full-scene HDR.** The PC lighting profile's `hdr`/`exposure` settings select
an RGBA16F scene framebuffer, including multisampled colour attachments and
screen copies. Baked world colours, per-pixel materials, characters, particles,
water and glass enter the same linear composition space. Ordinary colour
textures retain their existing formats; normal/ORM/flow data and alpha do not
receive a colour transfer. Storage precision does not select texture encoding.

The output boundary decodes legacy display-space shader results using gamma
2.2. Physical shaders return linear radiance directly. Legacy surface reads
identify whether their source contains linear radiance or display colours;
refraction and screen-space reflection retain floating-point values. The GS
blend equation uses linear RGB in HDR mode while preserving its alpha factors,
alpha/depth tests and draw order. HDR therefore changes blending and contrast;
it is an optional enhanced rendering path, not a byte-identical retail mode.

Before UI composition, optional GPU bloom and automatic exposure process the
resolved scene (`gfx/postfx.c`). `present.frag.glsl` adds bloom radiance, multiplies
the result by the fixed exposure bias and any adapted exposure correction,
applies the hue-preserving roll-off above linear 0.6, and encodes
for the display. The source and destination colour attachments exchange places
so this pass needs no full-frame colour copy. It preserves alpha and leaves
depth/stencil intact. HUD, menus, subtitles and fades compose afterwards in
display space; screenshots use that completed image. HDR frame history is kept
before exposure/tone mapping and before the interface, preventing repeated
exposure/curves when an effect reads the previous frame. With HDR
disabled, the renderer retains RGBA8 surfaces and the existing display-space
arithmetic. Converted and newly authored levels can both use this pipeline when
a PC lighting profile is active. New `lit`/emissive content can supply values above
1; existing baked colours cannot recover light that was clipped in their source.
Bloom and automatic exposure default to off. Enable them through the player's
`[video] pc_bloom` / `pc_auto_exposure` toggles or the LGT level block. Level
parameters control bloom strength, soft threshold, target luminance, EV bounds
and adaptation rate; see [the LGT specification](formats/lgt.md#bloom-and-automatic-exposure).
The meter excludes UI and allocation padding and runs before bloom, with GPU
history and no CPU pixel readback. The effects do not change alpha, depth or
linear frame history. Existing and newly authored levels can use them; new lit
and emissive content can make fuller use of their radiance range.
HDR10/scRGB monitor output remains unimplemented. No GSP version change is required.

### 6.3 Textures, filtering, LOD and alpha

The material's filter, mip mode and wraps map to the sampler (`GL_LINEAR`,
`GL_LINEAR_MIPMAP_LINEAR`, `GL_CLAMP_TO_EDGE`, `GL_MIRRORED_REPEAT`…). With
`lod 1` the shader samples the level `base + scale × log2(w)` explicitly.
Alpha is the texel's alpha × the texture's alpha scale × the vertex alpha.
The alpha test is a `discard` with the game's comparison and reference; a
depth-cutoff material draws in two passes (6.4). Blending uses the game
material's equation and factors.

With HDR disabled, converted retail draws also retain byte colour/alpha arithmetic. Within two
alpha bytes of a depth cutoff, a single-level texture's alpha uses exact
filter weights, while RGB keeps hardware filtering. This prevents a rounded
alpha from writing depth over the warp room's TV particles. Authored, `lit`
and enhanced-water draws retain their continuous arithmetic.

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
  retail bends in; the bottom darkens with depth (`DEEP`). Foreground rejection
  evaluates the water plane at each of the four texels used by the displaced
  bilinear colour lookup, using the screen-linear reciprocal depth. Comparing
  with the water depth at the original pixel would copy above-water silhouettes
  into a receding river. If any tap lies in front of the water, the lookup falls
  back to the original pixel; underwater detail remains refracted. This applies
  to both enhanced quality settings.
  The displacement also fades with depth at the sampled detail, not just at
  the destination pixel. A shoe just under the surface therefore cannot be
  displaced as far as the distant river bed behind it. A shortened lookup is
  checked again against foreground geometry. The thin-bed skin treatment below
  retains its displacement, including on COLD_B.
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
  The maximum depth only grows: once it reaches `SKIN`, sampling stops
  because the final skin weight is already zero. Screen derivatives are
  evaluated before any exit. This preserves the image while avoiding
  unnecessary depth reads. This is an exact early exit, not a quality
  setting that reduces the samples used by an undecided test.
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

Glass binds the actual surface prepared by the game's glass code, retaining
its capture timing, alpha and power-of-two padding. Replacing it with a new
viewport copy changed HUB's side columns. The retail water grab instead
retains the game's nearest rectangle ending one logical pixel short;
enhanced water uses the full colour/depth copy.

### 6.7 Texture animations

The game's texture-animation code (driven by ATS) changes the game material's
texture number each frame. When recording, if that number is not the
material's own texture, the command carries the PC texture with that game
number (`nw_scenepc_texture_of`), and the renderer binds it.

## 7. Runtime options

| Switch | Values | Effect |
|---|---|---|
| `NUWORLD_SCENEPC` (environment) | `on` (default, also when unset), `off`, `check` | `on`: a scene loads its GSP when there is one made of its `.GSC` (the SHA-256 rule, 5.1); otherwise the `.GSC`, so a data folder without GSP files plays as before. `off`: the `.GSC` only. `check`: the game uses the `.GSC`, and the bridge builds the GSP's structures apart and compares them (section 9.2). The same rule as the other PC files (`NUWORLD_PTLPC`, `NUWORLD_GRASSPC`): used wherever they are there. |
| `[video] water` (settings), Video menu → Water | `"retail"` (default), `"enhanced"`, `"enhanced_high"` | depth/shore/foam/ripples at enhanced; painted flow and SSR/cubemap at enhanced high, PC scenes only |
| `NUWORLD_WATER` (environment) | `retail`, `enhanced`, `enhanced_high`, `debug` | overrides `[video] water`; `debug` shows the enhanced water's terms |
| `NUWORLD_IBL` | `off` | disables ENVM and PROB specular IBL for comparison; otherwise authored bindings apply |
| `NUWORLD_BC` | `decode` | forces BC1/BC3/BC7 CPU decoding and RGBA8 upload for compatibility testing |
| `NUWORLD_ROOMVIS` | `off`, `trace` | disables optional room/portal/PVS culling, or logs its first rejection |
| `NUWORLD_LIGHTPC` | `pc` or `retail` | selects the PC world-light profile; see the [LGT specification](formats/lgt.md) |
| `NUWORLD_PCINDIRECT` | `on` or `off` | overrides irradiance-volume use; converted volumes also have the `pc_indirect` setting |
| `NUWORLD_PCHDR` | `on` or `off` | overrides full-scene floating-point HDR in the PC lighting profile |
| `NUWORLD_PCBLOOM` | `on` or `off` | overrides bloom when HDR is active |
| `NUWORLD_PCAUTOEXPOSURE` | `on` or `off` | overrides automatic exposure when HDR is active |
| `NUWORLD_OBJPC` | `off` | disables OBT/OBP (not GSP-specific) |

Quality options on converted scenes are all **off by default**; each is turned
on by the player.

Selecting enhanced water does not convert a level or install its GSP data.
The matching GSP files must be present in the data folder or mounted with
`--overlay`. An overlay may contain both `LEVELS/` scenes and shared `STUFF/`
scenes such as crates and fruit, provided each has a corresponding GSC in
the selected game revision. A scene added by the late revision also permits
its matching GSP. The runtime logs `gsp: ... from the PC scene` when that
path is active. Without matching GSP data, the original GSC renderer keeps
the original water behaviour, regardless of the enhanced water selection.

## 8. Conversion from original scenes

### 8.1 Which bytes

The converter reads the `.GSC` **as the game's file system serves it**, not
the raw disc file: the "late" revision the game usually plays changes 11
scenes of the PAL 1.03 disc (for example `CASTLE`'s cameras), adds one
(`FIREBALL/FIRE.GSC`) and changes 4 `.VIS`. Export the target revision's
files as conversion input:

```text
build/<dir>/nuworld_vfs_export.exe <data dir> <1.03 | late> <out> GSC VIS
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
  order, equal vertices once; water meshes in the water format. Original
  non-water normals are retained even on baked materials: the game can add
  glass, specular or environment passes to them. Water retains its wave
  indices and uses computed geometric normals;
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

## 9. Validation

Validate file structure before constructing game objects or uploading GPU
buffers. The reference loader is `NuGScnPCLoad` in `src/port/gsp/file.c`.
Call `NuGScnPCFree` for every successfully loaded scene. The loader owns a
copy of the bytes in an arena; its decoded tables do not point into the
caller's original buffer.

Reader checks include header/version/CRC, alignment and non-overlap,
required blocks, minimum record sizes, reference and span bounds, vertex
formats, indices, names, node cycles, animation channels, visibility and
volume dimensions. A writer must emit finite numeric values, valid enum
values and zero reserved fields. Optional map/water blocks have their own
texture-type and parameter validation.

Use the following three validation layers for a converter or integration.

### 9.1 Conversion parity

For every scene in the target revision, require deterministic output:
converting identical input twice gives identical bytes. Require that a file
read back represents exactly the document written; every triangle, texel,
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

### 9.4 Repeatable commands

Build the reference tests using the repository's configured build directory:

```sh
cmake --build build/release --target nuworld_test_gsp nuworld_test_gsp_visibility nuworld_test_gsp_maps_gl
ctest --test-dir build/release -R "^gsp" --output-on-failure
python -m unittest discover -s tests -p test_gsp_tools.py
```

`nuworld_test_gsp [folder]` additionally loads every GSP in a flat folder.
`gsp-maps-gl` exercises production normal-map frames, SSR hit/miss behaviour,
water refraction on inclined and flat planes (including bilinear silhouette
edges, shallow contacts and thin beds), specular IBL, local probe parallax,
edge/overlap blending and HDR composition. It compares native BC uploads
against forced CPU decoding for NPOT mip chains, cube faces and all BC7 modes.
SSR tests include
occluded origins, rays below the water plane and a continuous ray sweep over
a known depth surface. The marcher refines accepted crossings with four
bisections, avoiding coarse-step sample jumps without temporal history.
`gsp-visibility` checks portal cones, doors, PVS, camera boundaries, moving
nodes and conservative traversal limits. `tests/test_gsp_tools.py` tests the
offline tools without game data. GPU tests report a skip when no
usable GL context exists.

For runtime checks, use an isolated data directory and an overlay containing
the tested scene key. Capture the same frame and settings before comparing:

```text
NuWorld --data-dir DATA --overlay OVERLAY --level N --capture 200 --capture-dir CAPTURES
python tools/image_parity.py reference.png result.png --map difference.png
```

Use `.exe` on Windows. Set `NUWORLD_SCENEPC=check`, or compare `off`/`on`
for original-data parity. Material and quality comparisons require their
own controls: neutral normal/emission/AO, changed ORM channels and scalar
factors, indirect volume on/off, and each water quality. Repeat them on the
same GPU; cross-driver rounding is a separate comparison. Do not treat a
headless read test as proof that a material rendered correctly.


## 10. Writer example and editor interchange

### 10.1 Writer procedure

1. Build named textures, materials, vertex formats, meshes, objects and
   nodes in memory. Resolve every table reference before serialization.
2. Build STRS with the empty string at offset zero. Store string offsets,
   not pointers or table indices, in string fields.
3. Serialize every required table, including an eight-byte table header
   when it has zero rows. A texture-free scene still has TEXR and TEXD;
   geometry-free scenes still have their required mesh/format/blob blocks.
4. Append each texture/stream/index payload to its blob at a four-byte
   boundary. Store offsets relative to that blob, not the whole file.
5. Place table/STRS blocks on 16-byte boundaries and blob blocks on 64-byte
   boundaries after the file header and directory. Zero alignment padding.
6. Write directory entries, file size, version 1.0 and CRC32. CRC32 covers
   bytes from offset 64 to the end, including directory and padding. When
   CRC is disabled, clear its flag and write zero to its field.
7. Load the output with the reference reader before publishing it. Preserve
   unknown optional blocks and any extra record fields when editing a file;
   otherwise refuse the edit explicitly rather than silently dropping data.

### 10.2 A complete one-triangle file

This Python standard-library example writes an authored GSP with one unlit
triangle, no textures, one object and one visible node. It demonstrates
the actual binary contract; it is not tied to an editor. Save the code as
`write_triangle.py` and run it in a writable folder. `triangle.GSP` can then
be passed to `nuworld_test_gsp` in that folder.

```python
from pathlib import Path
import struct
import zlib

NONE = 0xFFFFFFFF
def pack(code, *values):
    return struct.pack("<" + code, *values)
def table(row_size, *rows):
    return pack("II", len(rows), row_size) + b"".join(rows)

strings = bytearray(b"\0")
def name(text):
    offset = len(strings)
    strings.extend(text.encode("utf-8") + b"\0")
    return offset

writer, material, obj, node = map(name, ("example-writer", "orange", "triangle", "root"))
mat = bytearray(128)
struct.pack_into("<5I", mat, 0, material, NONE, NONE, NONE, NONE)
struct.pack_into("<4f", mat, 0x14, 0.8, 0.4, 0.1, 1.0)
mat[0x3C] = 6  # unlit
mat[0x3F] = 1  # linear filter
struct.pack_into("<f", mat, 0x48, 1.0)  # LOD scale
identity = (1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0)
bounds = (0, 0, 0, 1, 1, 0)
blocks = {
    b"INFO": table(48, pack("II32sBBHI", writer, NONE, bytes(32), 1, 1, 0, 0)),
    b"STRS": bytes(strings),
    b"TEXR": table(32),
    b"TEXD": b"",
    b"MATL": table(128, bytes(mat)),
    b"VFMT": table(16, pack("4I", 0, 1, 12, 0)),
    b"VELM": table(8, pack("4BI", 0, 2, 0, 0, 0)),
    b"VBUF": pack("9f", 0, 0, 0, 1, 0, 0, 0, 1, 0),
    b"IBUF": pack("3H", 0, 1, 2),
    b"MESH": table(64, pack("7I2BH6f8x", 0, 0, 3, 3, 0, NONE, 0, 2, 0, 0, *bounds)),
    b"OBJS": table(56, pack("5I9f", obj, 0, 1, 0, 0, *bounds, 0.5, 0.5, 0)),
    b"NODE": table(72, pack("3I12f3I", node, 0, NONE, *identity, 1, NONE, 0)),
}
output = bytearray(64 + 32 * len(blocks))
for i, (tag, body) in enumerate(blocks.items()):
    alignment = 64 if tag in (b"TEXD", b"VBUF", b"IBUF") else 16
    output.extend(bytes(-len(output) % alignment))
    offset = len(output)
    output.extend(body)
    struct.pack_into("<4sHHQQ8x", output, 64 + 32 * i, tag, 1, 0, offset, len(body))
struct.pack_into("<4sHHIIQI36x", output, 0, b"GSP0", 1, 0, len(blocks), 1, len(output), 0)
struct.pack_into("<I", output, 24, zlib.crc32(output[64:]))
Path("triangle.GSP").write_bytes(output)
```

To use this as a level scene, retain the scene key and the specials,
splines and companion assets expected by that level's gameplay. A triangle
that passes the file reader is not a complete playable level.

### 10.3 Material authoring

Use `lit` for per-pixel materials and provide the level's PC lighting
profile. Bind tangent-space +Y normal images as DATA, emissive images as
colour and ORM as DATA (R occlusion, G roughness, B metallic). PBRM factors
also work without image maps. Do not multiply baked vertex lighting into
an authored albedo unintentionally; choose the colour/lighting convention
in sections 2 and 6 deliberately.

For an authored physical material, include PBRM even without maps: its
roughness and metallic factors select that BRDF explicitly. A neutral
dielectric can use metallic 0 and a chosen roughness. The other shading
modes retain the game's lighting conventions.

For high-quality water, write WATR and use the surface-planar flow
coordinates defined in section 4. A painted flow image is not sampled in
mesh UV0. Cube faces are +X, -X, +Y, -Y, +Z, -Z, mip by mip. Missing maps
use documented defaults; no art assets are manufactured by the format.

The irradiance baker is provided by this repository:

```text
nuworld_irrv_bake SCENE.GSP -o SCENE.irrv --cell 4 --rays 128
```

Its output contains IRRV/IRRP tables (and IRRM/IRRR after them, when the
bake kept the volume's responses to the sky) with a separate 16-byte wrapper
per block (`fourcc`, `u16 version`, `u16 flags`, `u64 size`). A scene takes a
bake whole: embedding one replaces all four blocks, so that no other bake's
responses stay behind. Embed the table
payloads as ordinary GSP blocks, update alignment/directory/CRC, then
validate the result. The baker is not a general scene serializer.

### 10.4 Recommended glTF/Blender interchange

An independent editor can exchange indexed primitives, shared materials,
node hierarchy, rigid TRS animation, UV0, normals/tangents and PBR textures
through glTF. Convert the coordinate system once: mirror Z, reverse triangle
winding and tangent handedness, and convert animation rotations consistently.
glTF animation time is seconds; GSP time is game frames starting at 1.

For a selected simulation rate `fps`, use `seconds = (frame - 1) / fps`.
Expand a GSP row-vector matrix to a 4×4 matrix `M`; the equivalent glTF
column-vector matrix is `S × transpose(M) × S`, where
`S = diag(1, 1, -1, 1)`. Convert positions/normals by negating Z and reverse
triangle winding. Do not apply a second mirror while loading the GSP.

A GSP Hermite key has one shared slope, whereas glTF cubic animation can
have distinct incoming/outgoing tangents. Convert or resample such tracks
deliberately and document the sampling rate. A slope per second becomes
a slope per frame after division by `fps`. Preserve unchanged source curves
and player timing when round-tripping game data.

Preserve game-only data in a source-scene companion or tool-specific extras:
specials, splines, VIS, texture-animation scripts, native billboards, water
wave indices, irradiance and player timing. Billboard preview meshes must
not replace native camera-facing records on import. Preserve stable table
identities/names so a mesh edit does not rebind gameplay references.

Interchange is a tooling convention, not a new binary block or a required
file beside every GSP. State unsupported glTF features explicitly. GSP is
a rigid scene format; skinned characters and morph animation belong to
their own asset formats. Collision, camera rails and gameplay behaviour
remain separate authoring tasks.


## 11. Reference code and integration checklist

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
| tests | `tests/c/test_gsp.c`, `tests/c/test_gsp_maps_gl.c` | file/scene rules and production shader checks |

The design keeps the new system apart from the legacy one: the GSP library
knows nothing of the game; the bridge is the only crossing; the game's code
is not edited (the decompilation is changed only through the port's patch
series and unit table).

### 11.2 Integrating into the main branch or another checkout

1. **The library**: copy `src/port/gsp/` with NuCorePC and NuAnimPC (or
   replace their few uses: error reporting, an arena allocator, hermite
   curves, the rigid transform). The file/scene library is plain C; the test executable also
   uses SDL for file discovery. Keep the loader independent of game structs.
   Run `nuworld_test_gsp` on a folder of converted scenes.
2. **The data**: convert the target revision's scenes (section 8) and verify
   them. Check `INFO.sha256` against the `.GSC` your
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

### 11.3 Integration acceptance checklist

- Add the `nuworld_gsp` library and required NuCorePC/NuAnimPC sources to the
  target branch's build. Integrate the game-thread scene copy and recording
  code separately from render-thread upload/drawing.
- Carry over the scene hooks, bridge registry/lifetime, shader assets,
  settings and texture-number reservation together. A reader alone does
  not replace scene update, effects, sorting or gameplay name lookup.
- Include IRRV/IRRP (with IRRM/IRRR) and shadow hand-off if the target exposes PC lighting;
  include PBRM/WATR and all declared vertex attributes in the first release.
- Carry ENVM/PROB selection, box projection and per-pixel blending together.
  Include native BC1/BC3/BC7 uploads and their RGBA8 fallback rather than
  accepting compressed texture records without a usable GPU texture.
- Check authored scene loading as well as source-hash validation for
  converted scenes. Keep the original `.GSC` fallback available when the
  selected revision has no valid matching GSP.
- Run reader/shader tests, original-data check mode, animation/visibility
  checks and controlled image captures before enabling the path by default.
- Keep converted game assets outside Git. Installation-time conversion is
  an integration task, not part of the binary reader.


## 12. Supported features and implementation limits

GSP 1.0 defines indexed meshes, declared vertex formats, textures/cubemaps,
materials and PBR factors, prefiltered specular environments, painted water bindings, native billboards,
hierarchical instances, specials, splines, rigid animation, texture
animation bindings, camera-rail and room/portal/PVS visibility and irradiance volumes.

The current native renderer implements those scene paths, per-pixel PC
lighting, material maps, shadow casting/receiving, retail water/glass and
the enhanced/high water options. These do not imply the following features:

| Area | Current boundary |
|---|---|
| HDR | optional linear RGBA16F scene composition, GPU bloom, bounded automatic exposure and one final display curve; HDR monitor output remains unimplemented |
| PBR ambient | diffuse irradiance, optional ENVM and up to 64 local box-projected PROB environments; up to two local probes per draw, no automatic capture or rotated projection boxes |
| Textures | RGBA8/RGBA16F and native BC1/BC3/BC7 upload; unsupported BC formats decode to RGBA8 at load time; compression is offline and may introduce artifacts |
| Reflections | high water uses screen-space hits and an optional supplied cube; no automatic probe capture, planar reflection camera or temporal SSR |
| Visibility | rail associations and optional authored AABB cells, convex portals and PVS; no automatic spatial partition or geometric occlusion/PVS baker, no streaming |
| Level authoring | GSP does not contain collision, character rigs, gameplay scripts or a level manifest; provide the companion assets listed in section 1 |
| Installation | conversion is performed by tooling; automatic scene conversion during installation is not implemented |
| Optional source assets | extracting extra normals/tangents from another platform is separate tooling, not a GSP reader requirement |

Reserved tags `DEPS`, `LODS` and `SUBS` have no record
definitions in this release. Do not emit them as recognized features.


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
