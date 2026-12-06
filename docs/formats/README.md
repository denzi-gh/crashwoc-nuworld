# NuWorld PC formats: a guide for tool authors

NuWorld runs *Crash Bandicoot: The Wrath of Cortex* natively on PC. The game's
own data files were written for the PS2: memory images full of exporter
addresses, fixed table sizes, 32-frame blocks, angles rounded to fit lookup
tables. NuWorld is replacing them, one family at a time, with formats designed
for PC only.

This guide is for people who did not design those formats and want to build
something on them: an editor, an exporter for a 3D package, or a converter from
the game's original files.

| Format | Replaces | What it is | Guide |
|---|---|---|---|
| **GSP 1.0** (`.GSP`, signature `GSP0`) | `.GSC`, `.VIS` | scene geometry, materials, nodes, rigid animation, water, visibility and irradiance volumes | [Scene format and implementation guide](../gsp-spec.md) |
| **HGP 1.0** (`.HGP`, signature `HGP0`) | `.GHG` | a model with a skeleton: characters, vehicles, crates. **Specified; the editor converts and verifies all 238 models; the game reads it through a bridge (`NUWORLD_MODELPC`) and the PC model renderer draws its passes (glass and gems included) and casts its shadows; the opening's effect materials and animated textures are drawn from the parts too, by PC code of their own; the old meshes are still made for the game code that reads them** | [hgp.md](hgp.md) |
| **ANP** (`.ANP`, signature `ANIP`) | `.ANI`, `.BSA` | one animation clip of a model: joints, blend-shape weights, or both | [anp.md](anp.md) |
| character `.TXT` | tables compiled into the game | which clips a character has and how each is used | [anp.md](anp.md#the-character-txt) |
| `NAME.AMT` | `.ANM` | what triggers a level's animated objects, and their particles and sounds | [anp.md](anp.md#level-objects-nameamt) |
| **NXG CUT** (`_NXG.CUT`, signature `CUT2`) + `.TXT` | `.cut` and tables compiled into the game | a cutscene: what moves (binary) and how the movie is put together (text) | [cut-nxg.md](cut-nxg.md) |
| **ATS V2** (`.ats` starting with `ats 2`) | ATS V1 scripts | material effects: texture frames, UV motion, named values over time | [ats2.md](ats2.md) |
| `NAME_PC.LGT` (text, `lgt 1` or `lgt 2`) | `.LGT` | a level's lights for characters and objects | [lgt.md](lgt.md) |
| `NAME_PC.SKY` (text, `sky 1`) | sky/fog settings and depth-palette fog | gradient sky, the bound LGT sun, native fog and the bake's sky; fog on transparent draws still open | [sky.md](sky.md) |
| **`NAME_PC.TER`** (`TERP` 1.1) + `surfaces.txt` | `.TER` | a level's collision: triangles with named surfaces, moving platforms, walls | [ter.md](ter.md) |
| `NAME_PC.PTL` / `NAME_PC.CPT` (text, `PTL 22`) + `PTLNAMES_PC.TXT` | `.PTL`, `.CPT`, the game's table of effect names | a level's or a cutscene's particle effects | [ptl.md](ptl.md) |
| `NAME_PC.AI` (text, `ai 1` / `ai 2`) + `.AIB` libraries | `.AI`, the creature tables compiled into the game | a level's creatures: spawners, creature types, behaviour programs. **Design only, not implemented** | [ai.md](ai.md) |

Not a PC format: replacing a game character in its own legacy files (`.GHG`,
`.ANI`, `.BSA`, for builds without the PC formats) through a glTF, and the mod
folder that results, is in [ghg-characters.md](ghg-characters.md).

Read this page first: ANP and NXG CUT share one container, one curve model and one
text syntax, described here once. `NAME_PC.TER` has a container of its own
(collision is a family of its own, as it is in every engine of this lineage):
[ter.md](ter.md) stands alone.

**GSP also has its own container.** Its 64-byte header, block directory,
record layouts and scene rules are defined entirely in [gsp-spec.md](../gsp-spec.md).
Do not apply the shared ANP/NXG CUT container or schema layout below to a GSP.

The [native render-surface census and migration plan](../render-surfaces.md)
describes framebuffer copies, fog, haze, pause images and post-processing.
It distinguishes existing HDR/bloom/exposure code from the remaining surface work.

## Design rules

They explain most of the choices you will meet.

- **Nothing of the PS2 survives in a file.** No pointers, no fixed counts, no
  frame blocks, no angle steps, no mirrored axes. Where the old engine showed
  something it never wrote down (a value held before the first key, a state
  taken from a flag), the converter writes it as ordinary keys.
- **Binary for what moves, text for what you decide.** Curves are binary;
  anything a person tunes (which clip plays for which action, a subtitle, a
  fade, an event) is text beside it.
- **Fields are found by name.** A file carries its own schema. A reader that
  knows a newer field than the file gives it a default; a field the reader does
  not know is skipped. Adding a field never breaks old files or old readers.
- **Bind by name, fail loudly.** Clips bind to joints by name. An unknown word
  in a text file is an error with file and line, not something ignored.
- **The original keys are kept.** Conversion does not resample or quantise.

## Conventions

- Little-endian. 32-bit IEEE floats. Angles in radians.
- `NONE = 0xFFFFFFFF` means "no string" or "no reference".
- **Time is in frames and starts at frame 1.** Keys may sit between whole
  frames.
- A matrix is 16 floats in row order: rows 0-2 are the local axes, row 3 is the
  position (`m[12], m[13], m[14]`).
- Everything is in the game's space. A reader mirrors nothing.

## The container

ANP and NXG CUT are the same container with a different signature.

```text
header, 32 bytes
  0x00  4   signature   "ANIP" or "CUT2"
  0x04  2   major       1
  0x06  2   minor       ANP: 0, or 1 with vector curves.  NXG CUT: 0
  0x08  4   sections    rows in the section table
  0x0C  4   flags       0
  0x10  16  reserved    zeros

section table, right after: 24 bytes a section
  0x00  4   id          four ASCII characters
  0x04  4   version     of the section (1 today)
  0x08  8   offset      from the start of the file, a multiple of 16
  0x10  8   size        in bytes
```

Rules for a reader:

- **NXG CUT requires version 1.0.** ANP refuses a higher major and accepts a higher minor.
- **Skip** sections you do not know. Do not depend on their order.
- `META`, `SCHM` and `STRS` are always there. Every other section is present
  only when it has something to say.

### `STRS`: strings

UTF-8 strings, each ending in a zero byte, one after another. A string field
holds the offset of its first byte, or `NONE`.

### `SCHM`: the schema

The list of record types the file was written with.

```text
u32 record type count
per type:   name, u32 record size, u32 field count
per field:  name, u8 type, u8 zero, u16 count, u32 offset in the record
name:       u16 length, then that many UTF-8 bytes (no terminator)
```

| Code | Type | Bytes | |
|---|---|---|---|
| 1 | `u8` | 1 | |
| 2 | `u16` | 2 | |
| 3 | `u32` | 4 | |
| 4 | `i32` | 4 | |
| 5 | `f32` | 4 | |
| 6 | `str` | 4 | offset in `STRS`, or `NONE` |
| 7 | `ref` | 4 | index into another table, or `NONE` |

`count` is how many values the field holds (16 for a matrix).

How to bind, field by field:

- your reader knows the field and the file has it, same type and count: read
  it at the offset the file gives;
- your reader knows it and the file does not: use the default (0, `NONE`, or
  the one the format's guide names);
- the file has it and your reader does not: skip it;
- same name, different type or count: an error.

A writer places each field on a multiple of its own size and pads the record
to a multiple of 4. A reader must not assume that: it uses the offsets.

### Table sections

Every section other than `SCHM`, `STRS` and NXG CUT's `CUT1` is a list of tables:

```text
u32 table count
per table:  u32 record type (index into SCHM's list), u32 record count, the records
```

A record's size is the one `SCHM` gives for its type. Skip tables whose type
you do not know. A `ref` field is an index into the table of the type it points
at; which type that is, is part of each format's description.

### Reading a file, in order

1. Check the signature and the major version.
2. Read the section table.
3. Read `SCHM`, then bind the record types you know by name.
4. Read `STRS`.
5. Walk the other sections; in each, walk the tables and decode the records
   you bound.
6. Validate references (every `ref` inside its table, every key range inside
   its key table) before trusting them.

## Curves (`CURV`)

One section holds every curve of the file. Everything else points at curves by
index, and two channels with the same motion may share one curve.

Record `curve`:

| Field | Type | |
|---|---|---|
| `kind` | `u8` | 0 constant, 1 step, 2 linear, 3 hermite, 4 bezier |
| `constant` | `f32` | the value, for a constant |
| `first`, `count` | `u32` | its keys, in the key table of its kind |

Key records, all `f32`:

| Record | Fields |
|---|---|
| `key_step`, `key_linear` | `t`, `v` |
| `key_hermite` | `t`, `v`, `slope` |
| `key_bezier` | `t`, `v`, `in_dt`, `in_dv`, `out_dt`, `out_dv` |

A curve has keys of one kind only. Keys are in order of `t`, not decreasing:
two keys at the same `t` are a jump.

The value at time `T`:

- **before the first key** it is the first key's value, **after the last** the
  last key's, as in Maya and Blender;
- **step**: the value of the last key with `t <= T`;
- **linear**: straight between the two keys around `T`;
- **hermite**, between keys `k0` and `k1`, with `d = t1 - t0`,
  `u = (T - t0) / d`, `a = v0 - v1`, `b = slope0 * d`, `c = slope1 * d`:

  ```text
  value = ((u * (2a + b + c) - 3a - 2b - c) * u + b) * u + v0
  ```

  This is the cubic Hermite segment with tangents `slope * d`. `slope` is in
  value per frame and is the same on both sides of a key;
- **bezier**, between `k0` and `k1`: the cubic Bézier with control points
  `(t0, v0)`, `(t0 + out_dt0, v0 + out_dv0)`, `(t1 + in_dt1, v1 + in_dv1)`,
  `(t1, v1)`. Find the parameter that gives time `T` (the reference reader
  bisects 30 times, in double precision), then evaluate the value. Handles are
  relative to their key, like Blender's F-curves.

### Vector curves and quaternions (NXG CUT 1.0, ANP 1.1)

A position or a scale (three values) or a rotation as a quaternion (four
values, `x y z w`) can be one curve, keyed the way glTF keys it. This is what
Blender, 3ds Max and Maya export, so a rotation can come in key for key without
going through angles. A writer adds these tables only when it uses them; a
file without them is unchanged.

Record `vector_curve`:

| Field | Type | |
|---|---|---|
| `kind` | `u8` | 0 constant, 1 step, 2 linear, 3 cubic |
| `size` | `u8` | 3, or 4 for a quaternion |
| `constant` | `f32 x4` | the value, for a constant; values past `size` are zero |
| `first`, `count` | `u32` | its keys, in the `key_vector` table |

Record `key_vector`: `t` (`f32`), then `v`, `in` and `out` (`f32 x4` each).
`in` and `out` matter only for `cubic`; write zeros otherwise.

The value at time `T`:

- before the first key, the first key; after the last, the last;
- **step**: the last key with `t <= T`;
- **linear**: straight, value by value. For a quaternion it is **spherical**
  (slerp) the shorter way: if the dot product of the two keys is negative, use
  `-q1`; above 0.9995, blend straight and normalize;
- **cubic**: glTF's cubic spline, value by value, with `d = t1 - t0`,
  `u = (T - t0) / d` and tangents in value per frame:

  ```text
  value = (2u^3 - 3u^2 + 1) v0 + (u^3 - 2u^2 + u) d out0
        + (-2u^3 + 3u^2) v1 + (u^3 - u^2) d in1
  ```

A sampled quaternion is always normalized, constant and cubic included. glTF
stores cubic tangents per second; multiply by `1 / fps` to get value per
frame. Refuse an unknown kind, a size other than 3 or 4, values that are not
finite, keys out of order and quaternions of length zero.

## Transforms (`XFRM`)

A transform is an ordered list of channels, each a curve.

Record `transform`:

| Field | Type | |
|---|---|---|
| `kind` | `u8` | 0 camera, 1 rigid, 2 character, 3 locator, 4 joint, 5 face |
| `flags` | `u8` | see below |
| `length` | `f32` | its last frame: after it, the transform stays there |
| `first`, `count` | `u32` | its channels, in the `channel` table |
| `translation`, `rotation`, `scale` | `ref` | vector curves that replace channels; `NONE` when absent (ANP 1.1; included in NXG CUT 1.0) |

Record `channel`: `curve` (`ref` into `CURV`).

A cited vector curve replaces its channels: `translation` (3 values) replaces
`tx ty tz` and, on a joint with a pivot, is the final position (the pivot's
move is not added); `rotation` (a quaternion) replaces `rx ry rz` and applies even
without flag `0x01`; `scale` (3 values) replaces `sx sy sz` and applies even
without `0x08`. A face takes none of them; a character and a locator take no
`scale`. Older files do not have these fields; schema binding gives `NONE`.

| Kind | Channels, in this order |
|---|---|
| camera, rigid, joint | `tx ty tz rx ry rz sx sy sz` |
| character | `tx ty tz rx ry rz visible animix blendframes animrate` |
| locator | `tx ty tz rx ry rz value visible` |
| face | one weight per blend shape of the layer |

A transform may have fewer channels than its kind lists. Missing translation
and rotation channels are 0, missing scale channels are 1.

Flags:

| Bit | Meaning |
|---|---|
| `0x01` | rotates. Without it the rotation is the identity and `rx ry rz` are not read |
| `0x08` | scales. Without it `sx sy sz` are not read |
| `0x10` | joint: removes the scale inherited from the parent |
| `0x20` | joint: applies the model joint's orientation |
| `0x40` | joint, on a root: resets the inherited scale to 1 |
| `0x02` | a hint from exporters, "translation is keyed". Readers ignore it |

The matrix at time `T`:

1. rotation `R` from the `rotation` quaternion when there is one (below),
   otherwise from `rx ry rz` when `0x01` is set, with `sx = sin rx`,
   `cx = cos rx` and so on:

   ```text
   R = | cy*cz              cy*sz              -sy   |
       | sx*sy*cz - cx*sz   sx*sy*sz + cx*cz   sx*cy |
       | cx*sy*cz + sx*sz   cx*sy*sz - sx*cz   cx*cy |
   ```

   From a quaternion `x y z w` (the same rows the angles of that rotation give):

   ```text
   R = | 1 - 2(y^2 + z^2)   2(xy + zw)         2(xz - yw)       |
       | 2(xy - zw)         1 - 2(x^2 + z^2)   2(yz + xw)       |
       | 2(xz + yw)         2(yz - xw)         1 - 2(x^2 + y^2) |
   ```

2. row *i* of `R` times the scale of its axis: from `scale` when cited,
   otherwise from `sx sy sz` when `0x08` is set;
3. row 3 is `translation` when cited, otherwise `tx ty tz`.

Where angles are needed from a quaternion (the game adds its joint offsets as
angles), use `ry = asin(-R02)`, `rx = atan2(R12, R22)`, `rz = atan2(R01, R00)`.

Angles are plain floats. The PS2 engine truncated them to 1/65536 of a turn for
its sine tables; the new formats do not.

## Text files

NXG CUT's `.TXT`, the character `.TXT`, `NAME.AMT` and `NAME_PC.LGT` share one syntax:

```text
; a comment runs to the end of the line
word        value value        ; one entry per line: a word and its values
name        "two words"        ; double quotes keep spaces (no quotes inside a value)
block {                        ; a block opens with { at the end of the line
    word    value
}                              ; and closes with } on a line of its own
```

- Words are lower case. **An unknown word, a missing value or one too many is
  an error**, reported with file and line.
- A word the file leaves out means "the game's default". An editor should not
  write defaults it does not mean.
- Each format has a fixed vocabulary, listed in its guide.

ATS V2 is text too, with slightly different rules (rationals, ranges, no
quotes needed): see [ats2.md](ats2.md).

## Signals and events

One registry of named float values ties the formats together.

- An ATS `param` track writes `EFFECT.TRACK` every frame.
- An NXG CUT `signal` writes a curve's value under its name; every NXG CUT shot also
  writes `cut.NAME.frame`.
- An **event** is a signal that happens once: 0 until then. NXG CUT `.TXT` files,
  character `.TXT` files and ATS files can all declare events, and ATS tracks
  can start from one.
- Material recipes (`.looks` files, see [ats2.md](ats2.md#the-looks-file))
  read signals to drive shader fields.

So a cutscene can raise an event at a frame, an effect can start half a second
after it, and a material can glow with the effect's value, with no code
involved.

## Where the reference code is

The readers the game uses are small C libraries with no dependency on the
game. They are the authority when this guide and the code disagree.

| Path | What |
|---|---|
| `src/port/nucorepc/` | the container, the schema binding, the line-based text reader |
| `src/port/nuanimpc/` | curves, transforms, poses, ANP clips, binding to a model, the character `.TXT`, `NAME.AMT` |
| `src/port/gcutpc/` | the NXG CUT reader and its `.TXT` vocabulary |
| `src/port/nutexanm.c`, `src/script/curves.c` | the ATS V1/V2 reader and its curve sampling |
| `src/port/lightpc.c` | the `NAME_PC.LGT` reader |
| `tests/c/pcf_builder.h` | builds container files in memory: a compact example of a **writer** |
| `tests/c/test_nuanimpc*.c`, `test_gcutpc*.c`, `test_texanim.c` | what is accepted and what is refused, case by case |

The legacy structures are in the decompilation the port is built from:
`decomp/include/nu3d/nuanim.h` (animation data) and
`decomp/include/gamelib/gcutscn.h` (cutscenes).

## Notes for converter authors

A converter reads the game's files and writes the new ones. The per-format
guides give the mapping; these points apply to all of them.

- **Verify by evaluating, not by comparing bytes.** Sample the original with
  the game's rules and your output with the new rules, channel by channel, at
  every half frame. The reference conversion of all 728 `.ani`/`.bsa` files of
  the disc differs by at most 3.9e-7.
- **Write what the old engine implied.** Each guide lists the implicit
  behaviours (values before the first key, a key past the end, initial states).
  They become ordinary keys in the output.
- **Do not copy PS2 rounding.** The game sampled the last frame of an animation
  0.01 frame early and truncated angles; a new file holds the unrounded motion.
  When you compare against the running game, expect differences of one angle
  step (about 9.6e-5 rad) for that reason.
- **Read the disc through the game's eyes.** NuWorld supports four discs (PAL
  1.03 and 2.01, USA 1.00 and 1.01) and serves 73 files of the two older discs
  in their later form (`src/vfs/canon_table.inc`). A converter that reads the
  raw disc file can produce data that differs from what the game loads. One
  `.ANM` is affected (`TOONARMY.ANM`); no `.ani` or `.bsa` is.
- **Names come from the model.** The disc's animation files carry no joint
  names. Take them from the `.ghg` model the clip belongs to.
- **Keep times in the units the new format documents.** Blend times in
  character `.TXT` files are sixtieths of a second on every disc.

## Status

- **NXG CUT**: played by the game's own cutscene runtime wherever a `_NXG.CUT` sits
  beside a `.cut`, and for the movies `MOVIES.TXT` lists; every `.cut` converts
  without loss and evaluates the same within 1e-5 ([cut-nxg.md](cut-nxg.md#in-the-game)).
- **ANP** and the text files beside it: read by the game behind a switch
  (`NUWORLD_ANIMPC=on`); every animation of the disc converts.
- **ATS V2**: in use for the remade opening; V1 scripts keep working.

The formats are young. Fields will be added; the schema rules above are what
keeps your tool working when they are.
