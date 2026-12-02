# CSP: cutscenes

A cutscene shot is **two files with the same name**:

- `NAME.CSP`: **what moves**. Binary, signature `CUTP`: cameras, scene
  objects, characters, locators, signals.
- `NAME.TXT`: **how the movie is put together**. Text: which scene and models
  to load, audio, rate, fades, lights, subtitles, events, what plays next.

Together they replace the PS2 `.cut` file and the tables and special cases the
original game keeps in code for each movie (`decomp/src/game/cut.c`: the
`csd_*` and `csc_*` tables, `SetCutMovieRate`, `SetCutSceneLights`,
`LoadCutMovie`, `StartCutMovie` and the end callbacks).

Design rules, on top of the ones in [README.md](README.md#design-rules):

- **No PS2 behaviour and no engine limit in the data.** What the old engine
  showed without writing it down (a state held before the first key, the value
  before a curve starts, the end of an animation) the converter writes as plain
  keys. A CSP reader has no rules of the old engine.
- **The `.cut` is only an import source.** A CSP made from a `.cut` is its
  curves, read with continuous angles; it does not imitate the old engine while
  the game runs. Comparing it with the `.cut` is a one-off check with a
  tolerance, not a bit-exact requirement.
- **The binary and the text cite each other only by name** (a character, a
  scene). The loader checks every name.

This page is the whole reference: the binary byte by byte, the text
vocabulary, how the game plays a shot, conversion from `.cut`, the tools and
what is still open. The container, schema, curves and transforms are the same
as ANP's and are also described in [README.md](README.md); they are repeated
here so that this page stands alone. The legacy `.cut` itself is described in
[../cut-format.md](../cut-format.md) (Italian).

## At a glance

| What | Where |
|---|---|
| Cameras, camera switches, lens (fov, near, far) | `CAMS` in the `.CSP` |
| Scene objects (rigids) moving and showing/hiding | `RIGS` |
| Characters: body, joints, face weights | `CHRS` |
| Locators: particle emitters, functions such as `FadeOut` | `LOCS` |
| Named values over time | `SIGS` |
| Rate, scene, cast, sounds, lights, clip planes, fades, subtitles, events, next shot | the `.TXT` |
| Which game movie starts from which shot | `LEVELS\B\MOVIES.TXT` |
| Geometry, skeletons, bind poses, materials | the scene (`.gsc`) and the models (`.ghg`) |

## The binary: `NAME.CSP`

### Conventions

- Little-endian. No pointers: only offsets from the start of the file or of a
  section, and indices into tables.
- `NONE = 0xFFFFFFFF`: a reference or a string that is not there.
- 32-bit IEEE floats. NaNs and infinities are kept bit for bit.
- **Time is in frames and starts at frame 1**, as in the `.cut` and in the
  `clock cut` of ATS. Keys may sit between whole frames.
- Angles in radians. A matrix (`mtx`) is 16 floats **in row order**, as
  `numtx_s`: rows 0-2 are the local axes in the world, row 3 is the position.
- **Everything is in the game's space.** A reader mirrors nothing (the `.cut`
  is mirrored on z: see [the mapping](#the-mapping)).

### The container

```text
header, 32 bytes
  0x00  4   signature   "CUTP"
  0x04  2   major       1
  0x06  2   minor       0 to 3 (see below)
  0x08  4   sections    rows in the section table
  0x0C  4   flags       0
  0x10  16  reserved    zeros

section table, right after the header: 24 bytes a section
  0x00  4   id          four ASCII characters
  0x04  4   version     of the section: 1
  0x08  8   offset      from the start of the file, a multiple of 16
  0x10  8   size        in bytes
```

| Minor | Meaning |
|---|---|
| 0 | CSP 1.0: one face layer per character |
| 1 | CSP 1.1: extra face layers (`face_layer`); the common case |
| 2 | as 1.1, possibly with exact-sample tables that readers ignore ([below](#removed-exact-samples-minor-2)) |
| 3 | CSP 1.3: vector curves (positions, scales, quaternion rotations) |

Rules for a reader:

- **Refuse** a file with a higher major than yours; **read** a higher minor.
- **Skip** sections you do not know. Do not depend on their order.
- `META`, `SCHM` and `STRS` are always there. Every other section is present
  only when it has something to say (no cameras: no `CAMS`).

### Raw and table sections

`SCHM`, `STRS` and `CUT1` are raw bytes. Every other section is a list of
**tables of records**:

```text
u32 table count
per table:  u32 record type (index into SCHM's list), u32 record count, the records
```

A record's size is the one `SCHM` gives for its type. Skip tables of a type you
do not know.

### `SCHM`: the schema

The file says which record types it was written with, and a reader binds
**fields by name**.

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

`count` is how many values the field holds (16 for a matrix). Binding:

- a field the reader knows and the file has, same type and count: read it at
  the file's offset;
- a field the reader knows and the file does not: its default (0, `NONE`, or
  the one named in the tables below);
- a field the file has and the reader does not: skipped;
- same name, different type or count: an error.

A writer places each field on a multiple of its own size and pads the record
to a multiple of 4. A reader does not assume that: it uses the offsets.

### `STRS`: strings

UTF-8 strings, each ending in a zero byte, one after another. A `str` field is
the offset of the first byte.

### Section order

The editor writes `META`, `SCHM`, `STRS`, `CURV`, `XFRM`, `CAMS`, `RIGS`,
`CHRS`, `LOCS`, `SIGS`, `TRGS`, `BNDS`, `CUT1`. A reader does not depend on
the order. Below, a `ref` names the table it points into.

### `META`: table `meta`, one record

| Field | Type | |
|---|---|---|
| `name` | `str` | the shot's name |
| `duration` | `f32` | the last frame |
| `units` | `f32` | metres per world unit; default 1 |

### `CURV`: curves

Every curve of the file, cited by index from the other sections. Two channels
with the same motion may share one curve.

Record `curve`:

| Field | Type | |
|---|---|---|
| `kind` | `u8` | 0 constant, 1 `step`, 2 `linear`, 3 `hermite`, 4 `bezier` |
| `constant` | `f32` | the value, for a constant |
| `first`, `count` | `u32` | its keys, in the key table of its kind |

Key records, all fields `f32`:

| Record | Fields |
|---|---|
| `key_step`, `key_linear` | `t`, `v` |
| `key_hermite` | `t`, `v`, `slope` |
| `key_bezier` | `t`, `v`, `in_dt`, `in_dv`, `out_dt`, `out_dv` |

A curve has keys of one kind only. Keys are in order of `t`, not decreasing:
two keys at the same `t` are a jump. The value at time `T`:

- **before the first key** it is the first key's value; **after the last**, the
  last key's (as in Maya and Blender);
- **step**: the value of the last key with `t <= T`;
- **linear**: straight between the two keys around `T`;
- **hermite**, between keys `k0` and `k1`, with `d = t1 - t0`,
  `u = (T - t0) / d`, `a = v0 - v1`, `b = slope0 * d`, `c = slope1 * d`:

  ```text
  value = ((u * (2a + b + c) - 3a - 2b - c) * u + b) * u + v0
  ```

  The cubic Hermite segment with tangents `slope * d`, the same formula as the
  game's `NuAnimCurve2CalcVal`. `slope` is in value per frame and is the same
  on both sides of a key;
- **bezier**, between `k0` and `k1`: the cubic Bézier with control points
  `(t0, v0)`, `(t0 + out_dt0, v0 + out_dv0)`, `(t1 + in_dt1, v1 + in_dv1)`,
  `(t1, v1)`. Find the parameter that gives time `T`, then evaluate the value,
  as Blender does for its F-curves. Handles are relative to their key. Solve
  the parameter in double precision (the reference reader bisects 30 times):
  single precision is not accurate enough on long handles.

#### Vector curves and quaternions (minor 3)

A position or a scale (three values) or a rotation as a quaternion (four
values, `x y z w`) can be one curve, keyed the way glTF keys it, so motion from
Blender, 3ds Max or Maya comes in key for key without going through angles. A
writer adds these tables only when it uses them.

Record `vector_curve`:

| Field | Type | |
|---|---|---|
| `kind` | `u8` | 0 constant, 1 `step`, 2 `linear`, 3 `cubic` |
| `size` | `u8` | 3, or 4 for a quaternion |
| `constant` | `f32 x4` | the value, for a constant; values past `size` are zero |
| `first`, `count` | `u32` | its keys, in the `key_vector` table |

Record `key_vector`: `t` (`f32`), then `v`, `in`, `out` (`f32 x4` each). `in`
and `out` matter only for `cubic`; zero otherwise.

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

A sampled quaternion is always normalized, constant and cubic included. A
reader refuses an unknown kind, a size other than 3 or 4, values that are not
finite, keys out of order and quaternions of length zero.

### `XFRM`: transforms

A transform is an ordered list of channels, each a curve.

Record `transform`:

| Field | Type | |
|---|---|---|
| `kind` | `u8` | 0 camera, 1 rigid, 2 character, 3 locator, 4 joint, 5 face |
| `flags` | `u8` | see below |
| `length` | `f32` | its last frame: after it, the transform stays there |
| `first`, `count` | `u32` | its channels, in the `channel` table |
| `translation`, `rotation`, `scale` | `ref` | (minor 3) vector curves that replace channels; `NONE` when absent |

Record `channel`: `curve` (`ref` into `CURV`). Channels come in this order, and
a transform may have fewer:

| Kind | Channels |
|---|---|
| camera, rigid, joint | `tx ty tz rx ry rz sx sy sz` |
| character | `tx ty tz rx ry rz visible animix blendframes animrate` |
| locator | `tx ty tz rx ry rz value visible` |
| face | one weight per blend shape of the layer, in order |

Missing translation and rotation channels are 0, missing scale channels 1.

A cited vector curve replaces its channels: `translation` (3 values) replaces
`tx ty tz` and, on a joint with a pivot, is the final position (the reader does
not add the pivot's move); `rotation` (a quaternion) replaces `rx ry rz` and
applies even without flag `0x01`; `scale` (3 values) replaces `sx sy sz` and
applies even without `0x08`. A face takes none of them; a character and a
locator take no `scale`. A file older than minor 3 has none of these fields:
the schema binds them as `NONE`.

Flags (the other bits are kept as the `.cut` had them):

| Bit | Meaning |
|---|---|
| `0x01` | rotates. Without it the rotation is the identity and `rx ry rz` are not read |
| `0x08` | scales. Without it `sx sy sz` are not read |
| `0x10` | joint: removes the scale inherited from the parent |
| `0x20` | joint: applies the model joint's orientation |
| `0x40` | joint, on a root: resets the inherited scale to 1 |
| `0x02` | a hint from exporters, "translation is keyed". Readers ignore it |

The matrix at time `T`:

1. rotation `R` from the `rotation` quaternion when there is one, otherwise
   from `rx ry rz` when `0x01` is set (`NuMtxSetRotateXYZ`), with
   `sx = sin rx`, `cx = cos rx` and so on:

   ```text
   R = | cy*cz              cy*sz              -sy   |
       | sx*sy*cz - cx*sz   sx*sy*sz + cx*cz   sx*cy |
       | cx*sy*cz + sx*sz   cx*sy*sz - sx*cz   cx*cy |
   ```

   From a quaternion `x y z w` (the same rows the angles of that rotation
   give):

   ```text
   R = | 1 - 2(y^2 + z^2)   2(xy + zw)         2(xz - yw)       |
       | 2(xy - zw)         1 - 2(x^2 + z^2)   2(yz + xw)       |
       | 2(xz + yw)         2(yz - xw)         1 - 2(x^2 + y^2) |
   ```

2. row *i* of `R` times the scale of its axis: from `scale` when cited,
   otherwise from `sx sy sz` when `0x08` is set;
3. row 3 is `translation` when cited, otherwise `tx ty tz`.

A joint with a quaternion blends with another by slerp (if the other has
angles, they are converted). Where the game wants angles (the offsets it adds
to joints), the quaternion becomes `ry = asin(-R02)`, `rx = atan2(R12, R22)`,
`rz = atan2(R01, R00)`.

Angles are plain floats, with no steps (the PS2 engine's 1/65536-of-a-turn
sine-table steps are not part of the format).

### `CAMS`: cameras

`camera_system`, one record:

| Field | Type | |
|---|---|---|
| `initial` | `i32` | default -1 |
| `switches` | `ref` curve | a step curve whose value is the **index** of the camera to show |

`camera`:

| Field | Type | |
|---|---|---|
| `id` | `u32` | the camera's number |
| `name` | `str` | |
| `flags` | `u8` | `0x1` animated; the other bits as in the `.cut` |
| `matrix` | `mtx` | the camera when it is not animated |
| `transform` | `ref` transform | `NONE` = still, at its matrix |
| `fov`, `near`, `far`, `focus` | `f32` | 0 = the game's value. `fov` is the vertical field of view in radians (the game uses 0.75); `near` and `far` are clip planes in scene units; `focus` is read and not used |

The camera shown at time `T` is the one the `switches` curve names; its matrix
is its transform's, or `matrix`.

### `RIGS`: scene objects

`rigid`:

| Field | Type | |
|---|---|---|
| `name` | `str` | the object of the scene, by name |
| `scene` | `str` | the name of a `scene` of the `.TXT`; `NONE` = the main one |
| `flags` | `u8` | `0x1` visible; the other bits as in the `.cut` |
| `matrix` | `mtx` | |
| `transform` | `ref` transform | |
| `visibility` | `ref` curve | a step curve: 0 hidden, 1 visible |

Matrix: without a transform, `matrix`. With one, the transform's matrix
**moved by the position of `matrix`** (row 3 added).

### `CHRS`: characters

`character`:

| Field | Type | |
|---|---|---|
| `name` | `str` | the name the `.TXT`'s `character` word gives a model to |
| `flags` | `u8` | `0x1` visible when there is no body animation; the other bits as in the `.cut` |
| `type`, `animix`, `blendframes` | `u8` | |
| `animrate` | `f32` | |
| `matrix` | `mtx` | |
| `body` | `ref` transform | kind character |
| `first_joint`, `joint_count` | `u32` | into the `joint` table |
| `face` | `ref` transform | kind face: the weights of the model's first shape layer (layer 0), present since 1.0 |
| `first_extra_face`, `extra_face_count` | `u32` | into the `face_layer` table (minor 1); both 0 when absent |

`joint`: `name` (`str`, optional), `transform` (`ref` transform, kind joint).
Joint *n* of the character is joint *n* of the model (by position, as in the
`.cut`; the name is there for tools that read the model's skeleton). Joints
are posed exactly as in an animation clip: see
[anp.md](anp.md#evaluating-a-clip).

`face_layer`: `transform` (`ref` transform, kind face). The first record of the
range is the model's shape layer 1, the next layer 2, and so on; the channels
are the weights of that layer's shapes. A non-empty range requires `face`
(layer 0).

Without `body`: matrix `matrix`, visible when `flags & 0x1`, and the record's
`animix`, `animrate`, `blendframes`. With `body`: the transform's matrix as it
is, and its `visible`, `animix`, `blendframes`, `animrate` channels where it
has them, the record's values otherwise.

### `LOCS`: locators

Animated points that carry an effect or call a function.

`locator_type`: `name` (`str`), `flags` (`u8`: `0x1` a particle effect by name,
`0x2` a function by name). The names found in the game's cutscenes are kept as
they are (`sparkle`, `FadeOut`, `PtlFrame:...`). The prefixes `ptl:`, `fn:`,
`sfx:`, `lookat:` and `vfx:` are reserved for future kinds; no reader gives
them a meaning.

`locator`:

| Field | Type | |
|---|---|---|
| `type` | `ref` locator_type | |
| `parent_kind` | `u8` | 0 none, 1 rigid, 2 character |
| `parent` | `ref` | the rigid or the character |
| `joint` | `ref` | the character's joint (an index of the model, which may be a joint the shot has no curves for); `NONE` = the character itself |
| `flags` | `u8` | `0x4` pivot, `0x8` visible, `0x10` one-shot effect |
| `direction` | `i32` | |
| `rate`, `param1`, `param2` | `f32` | |
| `matrix` | `mtx` | |
| `pivot` | `f32 x3` | |
| `transform` | `ref` transform | kind locator |

Matrix as for rigids; with a parent, in the parent's space (or the joint's).
The game wants the locators that share a parent at consecutive indices, as the
`.cut` had them.

### `SIGS`: signals

`signal`: `name` (`str`), `curve` (`ref`). Every frame the curve's value goes
into the port's signal registry under that name
([README.md](README.md#signals-and-events)). Only the main shot writes, before
events are checked; a shot played beside it does not. When the shot ends,
whatever value was underneath shows again.

Every CSP shot also has the signal `cut.NAME.frame` (`NAME`: the CSP's file
name, lower case): its current frame while it is the main shot, -1e9 (below
any frame) otherwise. The `.TXT`'s `event` words listen to it, and an ATS
script or a `.looks` file can read it like any other signal.

### `TRGS` and `BNDS`

- `trigger_system` (one record): `count` (`i32`). `trigger`: `ix` (`i32`),
  `name` (`str`), `enable` (`ref` to a step curve).
- `bounds` (one record): `min`, `max` (`f32 x3`).

Kept so that nothing of a `.cut` is lost. The game reads neither: the original
game creates every cutscene instance without a trigger list, so its triggers
are inert as well.

### `CUT1`: the way back

Only in files made from a `.cut`, and **the game does not read it**. UTF-8
JSON: the corrections that, applied to a `.cut` rebuilt from the CSP alone,
give back the original file byte for byte.

```json
{"cut": 1, "patch": [{"at": ["base"], "set": "0x10f90020"}, {"at": ["rigids", "rigids", 3, "pad"], "set": 7}]}
```

The editor's `to-cut` rebuilds the `.cut` and applies the entries in order.
Each one, at the path `at` in the dictionary the editor's `cut_tool.dump`
gives, sets a value (`set`), removes a key (`delete`), or in a list replaces
`n` items from index `i` with others (`"splice": [i, n, [items]]`). Only PS2
leftovers go there: exporter addresses, padding, the never-written `dtime` of
the last key, the key past the last, irregular `key_ixs`, the order of the name
table, the index of an empty locator run. A "clean" `.cut` needs none.

A tool that edits a CSP drops this section: after an edit it does not describe
anything.

### Removed: exact samples (minor 2)

Files of minor 2 may hold the tables `camera_sample` (in `CAMS`),
`rigid_sample` (in `RIGS`), and `palette_sample` with `palette_matrix` and a
skeleton signature (`rig_lo`, `rig_hi`) (in `CHRS`). They are not part of the
format: readers ignore them and play the curves, and no tool writes them.
`csp_tool.py fidelity --remove` (or «Togli campioni» in the editor) strips
them.

## Evaluating a shot

For a time `T` between 1 and `duration`:

1. Evaluate the camera switch curve to pick a camera; compute its matrix and
   lens.
2. For each rigid: matrix and visibility.
3. For each character: body matrix and state, then the joint palette against
   the model's skeleton, then the face weights of each layer.
4. For each locator: its matrix in its parent's space, its `value` and
   `visible` channels.
5. Write the signals and `cut.NAME.frame`; then events are checked.

Nothing is cumulative: any time can be evaluated on its own, which is what
makes scrubbing in an editor straightforward.

## The text: `NAME.TXT`

### Syntax

The shared text syntax ([README.md](README.md#text-files)): one entry per line,
the word followed by its values; `;` starts a comment; a value with spaces goes
in double quotes (a value cannot contain double quotes); a block opens with `{`
at the end of the line and closes with `}` on a line of its own. An unknown
word, a word given twice that cannot repeat, a missing value or one too many is
an error that names file, line and word.

**A word the file leaves out means "what the game does":** no `farclip`, the
game's far plane; no `ambient` and no `light`, the game's lights; no
`render_group`, the game's group. The exceptions are `fpsec` (30) and the words
without values (off).

The C reader is `src/port/nucorepc/txt.c` (lines and blocks) with the
vocabularies in `src/port/gcutpc/config.c` (the `.TXT`) and
`src/port/gcutpc/movies.c` (`MOVIES.TXT`); the Python one is the editor's
`csp_txt.py`. They have the same words in the same order and refuse the same
things; `config.c` is the exact list of words, value types and ranges.

A real one, the logos up to the title screen (`LEVELS\B\LOGOS\LOGOSR.TXT`,
comments removed and the `ats` list shortened):

```text
fpsec               30
resume_before_end   6
skip                on to 800 hint 4
fade_in             0.51
scene               main    levels\b\intro\spacer.gsc
play_beside         levels\b\intro2\stationt    looping
character           levels\b\logos\ttchar.ghg   ttchar
character           levels\b\logos\title.ghg    title
sfx                 172
holdaudio
ats                 ats\levels\pal\title.ats opening/logos.ats opening/vortex.ats
tex_anim            2 on
tex_anim            4 off
next_cut_scene      levels\b\logos\logos2r
on_end              title_menu
wide_lead           nitros  330 410 locators 2 3 4
widen               fadePlane*  1.1
root_scale          TTChar
```

And an original shot of the intro, written by `tools/cut_txt.py` from the
game's tables (`LEVELS\B\INTRO2\SURF.TXT`):

```text
scene           main    levels\b\intro\volcano.gsc
render_group    4
sfx             174     per_language
holdaudio
next_cut_scene  levels\b\intro2\sunny
on_end          next

;; ---- lights: SetCutSceneLights in game/cut.c (tools/cut_txt.py) ----
ambient         0.75 0.75 0.75
light           0 dir -0.5 1.0 -0.5 colour 1.25 1.0 0.65
light           1 dir -0.5 -1.0 -0.5 colour 0.5 0.5 0.8
light           2 dir 0.5 -1.0 0.5 colour 0.5 0.5 0.8
;; ---- end of lights ----
```

### The vocabulary

↻ marks the words that may repeat. The last column says how the game
**applies** the word: every word of the vocabulary does something in the game,
and a word that is not in it is refused as unknown.

| Word | Values | Meaning | In the game |
|---|---|---|---|
| `fpsec` | number | cutscene frames per second, whatever the game's rate; default 30 | applied to every shot with a TXT, by the game's own steps: 0.5 frames a tick × `fpsec`/30 × 1.2 at 50 Hz or × 1 at 60 Hz (30 frames a second either way; the endings' first shots have 24) |
| `looping` | | the shot starts again at its end | applied (the title; the last shot of a movie loaded from TXTs) |
| `resume_before_end` | seconds | coming back to the title with the logos already seen, the shot restarts this long before its end, without its sound and with the `music` of the shot after it | applied (opening titles) |
| `skip` | `on`\|`off` [`to` frame] [`hint` seconds] | whether a press skips; the frame it lands on (default the last); how long the hint shows | applied (opening titles) |
| `fade_in` | seconds | the movie's first shot comes in from black over that time, in place of `PlayCutMovie`'s own fade in (255 down 10 a tick at 50 Hz, 8 at 60: 0.51); a fade something else has set in the meantime is left alone | applied |
| `snap_out`, `wipe_out` | | how the shot ends: `wipe_out` fades out to black over its last 0.51 s (as `locatorfn_fadeout` does); `snap_out`, or neither, the cut as the game makes it | applied |
| `scene` ↻ | name path | a `.gsc` scene; the first is the main one | applied: the first scene only (one scene per shot) |
| `play_beside` ↻ | shot [`looping`] | a second cutscene played with this one, on its own clock | applied for the opening titles only (`STATIONT` beside `LOGOSR`/`LOGOS2R`) |
| `character` ↻ | path name | the `.ghg` model of the character of that name in the `.CSP` | applied: the movie's cast |
| `sfx` ↻ | id [`per_language`] | the shot's track, started with the shot; `per_language` adds the language (id + 4 × language) | applied; the game has one track a shot (the endings play the first; the remade opening refuses a shot with more than one) |
| `music` | id | music started with the shot | applied (opening titles) |
| `holdaudio` | | the shot waits for its track to start playing | applied, as the game does |
| `farclip`, `nearclip` | number | the shot's clip planes in place of the game's; a CSP camera that gives its own overrides them | applied to CSP shots |
| `settings` ↻ | block | what changes from its `frame` on (below) | applied to CSP shots |
| `ambient` | r g b | the ambient light | applied |
| `light` ↻ | index (0-2) [`dir` x y z] [`colour` r g b] | a directional light; `dir` is made unit length | applied |
| `ats` | files... | the ATS effects of the movie ([ats2.md](ats2.md)) | applied: the movie's first shot |
| `tex_anim` ↻ | bit `on`\|`off` | the legacy texture-animation signals (`texanimbits`: 2, 4); resuming with `resume_before_end`, each one the other way | applied (opening titles) |
| `render_group` | number | the debris (particle) group | applied |
| `subtitle` ↻ | block | a line on screen (below) | applied to CSP shots |
| `event` ↻ | name frame | an event in the signal registry: it happens when the shot, as the main one, reaches that frame | applied to CSP shots |
| `next_cut_scene` | shot | the shot after this one (a path without extension) | applied, with `on_end next` (and for the titles, `title_menu`) |
| `on_end` | `title_menu`\|`end_movie`\|`next` | at the end: the title menu opens (and the next shot starts); the movie ends; the next shot plays | applied |
| `wide_hold` ↻ | character from to frame | port's own, below | applied |
| `wide_lead` ↻ | object from at [`locators` n...] | port's own, below | applied |
| `storm` | `gather`\|`close` | port's own, below | applied |
| `silhouette` | | port's own, below | applied |
| `widen` ↻ | object factor | port's own, below | applied |
| `root_scale` ↻ | character | port's own, below | applied |

#### The `settings` block

From its `frame` on (the latest block the shot has reached wins, word by
word):

| Word | Values | In the game |
|---|---|---|
| `frame` | frame | a block without a frame never applies |
| `farclip`, `nearclip` | number | applied to CSP shots |

#### The lens of a shot

While a CSP shot is the main one, the game camera takes its lens; for each
value the first source that gives it wins:

| Value | 1. the CSP camera shown | 2. the shot's TXT | 3. otherwise |
|---|---|---|---|
| field of view | `fov`, vertical, radians | none | the game's (0.75) |
| near plane | `near` | the latest `settings` block reached that gives `nearclip`, else `nearclip` | the game's (0.15) |
| far plane | `far` | the latest `settings` block reached that gives `farclip`, else `farclip` | the game's |

The game's values come back at every camera update, at a shot change and when
the movie closes, so a shot without a lens, or played from a `.cut`, sees the
original ones. A camera switch inside the shot changes lens on the same frame.
A pair of planes with no room between them (under 0.01) is ignored.

#### The `subtitle` block

| Word | Values | |
|---|---|---|
| `text_id` | number | a `text` line of the language's subtitle file ([../sub-format.md](../sub-format.md)) |
| `text` | text | the line itself, in place of `text_id` |
| `start_time`, `end_time` | frames of the shot | no start: its first frame; no end: its last |
| `colour`, `speaker_colour` | `orange` `red` `gold` `blue` `green` | the game font's five colours |
| `align` | `centre` `top` `top_right` `right` `bottom_right` `bottom` `bottom_left` `left` `top_left` | |
| `pos` | x y | |
| `scale` | number | |

The port's subtitle code draws the line; a voice line that is playing has
precedence. Style words the block leaves out come from `subtitles/style.txt`
([../sub-format.md](../sub-format.md#change-how-subtitles-look)).

#### Events

`event NAME FRAME` declares an event on the shot's `cut.NAME.frame` signal,
with the same rule as ATS events: it happens the first time the frame reaches
its value, and carries the scene clock's time it happened at. An ATS track can
start from it.

| Case | What happens |
|---|---|
| pause | the frame stays; nothing new happens |
| skip or jump forward | every event whose frame was passed happens at the jump |
| loop | the event stays happened, with the time of the first time |
| shot change | the frame signal goes back to -1e9; events that happened stay so |
| new movie | all events are reset to not happened, as ATS events are |

#### The port's own words

The port's per-cutscene rules, written as data. They apply to CSP
and `.cut` shots alike: the port reads the TXT beside a `.cut` when it loads it
(`src/port/cutrules.c`). No cutscene is named in C.

| Word | Meaning | Used in |
|---|---|---|
| `wide_hold CHARACTER FROM TO FRAME` | in widescreen, between `FROM` and `TO` the character's root and visibility are those of `FRAME` (the pose stays the current one), so it neither vanishes nor appears where 4:3 left it out of the picture | `INCHAMBR.TXT` (Tiny, Dingodile) |
| `wide_lead OBJECT FROM AT [locators N...]` | in widescreen the object, parked outside 4:3 until `AT`, is already flying from `FROM`: along its path from `AT`, backwards at its speed over the 10 frames after; visible from `FROM`. The listed locators (its exhaust) go with it, and before `FROM` stay where it is. It comes in from past the edge at any width | `LOGOSR.TXT` (Oxide) |
| `storm gather\|close` | the storm over the volcano sky gathers (`SUNNY`) or closes in (`STORM`); the two curves are in `src/port/cloudscn.c` | `SUNNY.TXT`, `STORM.TXT` |
| `silhouette` | the heroes in the door shown as a picture until they come into sight (`src/port/silhouette.c`): the pose from the `.cut`'s animation or the CSP's palette, the faces from the CSP's weights | `CONTROL.TXT` |
| `widen OBJECT FACTOR` | the object (a name, or a prefix ending in `*`) widened with the picture: its axes times `FACTOR` × picture width / 640 | `LOGOSR.TXT`, `LOGOS1.TXT` (`widen fadePlane* 1.1`, the cards' fade planes) |
| `root_scale CHARACTER` | the character's animated root (which has no scale) keeps the scale of its file matrix | `LOGOSR.TXT` (`TTChar`, the TT block, 1.14) |

### `MOVIES.TXT`

`LEVELS\B\MOVIES.TXT` lists the game's movies by the number `game/cut.c` gives
them, and the first shot of each:

```text
movie   0   levels\b\logos\logosr       ;; the logos and the title
movie   1   levels\b\intro2\stationr    ;; the intro, from the station
movie   3   levels\b\outro\outrosml    ;; the ending
movie   4   levels\b\outro\outro       ;; the ending with every gem
```

| Word | Values | |
|---|---|---|
| `movie` ↻ | number shot | the first shot of the movie with that number (0 logos and title, 1 intro, 3 and 4 the endings); a number given twice is an error |

A movie is that shot and the chain of its `next_cut_scene`. A movie not listed,
or whose TXTs do not make a movie, plays from `game/cut.c`'s tables; each of
its shots is still played from a CSP when one sits beside its `.cut`.

## In the game

### One runtime for CUT and CSP

The game's own cutscene runtime (decomp `gamelib/gcutscn.c`, driven by
`game/cut.c`) plays both formats. It keeps the time, the order of work inside
a frame, the particles and the frame interpolation; only **where the numbers
come from** differs.

- A loaded CSP becomes a **descriptor**: a `NUGCUTSCENE_s` with names, counts,
  flags and locator bindings, and no animation. It is registered in
  `src/port/cutpc/cutpc.c` (header `cutpc.h`): one registry of loaded shots,
  each in a group that releases it (`title`, `intro`, `movie`). `cutpc` names
  no movie.
- The runtime's functions that compute numbers are wrapped through
  `port/units.toml` (no patches; the original becomes `...__retail`):
  `NuGCutRigidCalcMtx`, `NuGCutCharAnimProcess`, `instNuGCutCamSysUpdate`,
  `instNuGCutDebrisLocatorUpdate`, `locatorfn_fadeout`, `SetCutSceneLights`.
  For a CSP shot the numbers come from the reader `src/port/gcutpc`
  (`NuGCutPC...`, public header `nugcutpc.h`, pure C with no dependency on the
  game); for a `.cut` from the original function.
- The opening's rules by name (the film Earth, UNIVERSAL's ring, the station
  restarting from the title's pose, the logo hidden by the menu...) sit behind
  one link-time table, `nw_cutpc_rules` (declared in `cutpc.h`, defined in
  `src/port/opening/opening.c`): object, character and camera hooks called after
  the numbers are known.
- The whole TXT of a shot is kept per definition, CSP or `.cut`
  (`nw_cut_config`, `src/port/cutrules.c`). TXTs are read from the disc first,
  then from the built-in assets (`assets/levels/...`, served as
  `LEVELS/...`).

### Where a CSP is played

- **Beside any `.cut`.** When the game loads `NAME.CUT` and `NAME.CSP` sits
  beside it (`LEVELS\B\INTRO2\SURF.CSP` for `SURF.CUT`), the CSP is played in
  its place (`csp_beside` in `src/port/gcutscn.c`), its characters bound by name
  to the cast just loaded, with the TXT beside it if there is one. If it does
  not fit the cast (names, joint counts), the `.cut` plays and the log says so.
- **Not for the titles when the game's own title menu is on**
  (`nw_profile.title_menu`): that menu reads the logos' `.cut` animations.
- **A newer `.cut` wins.** If the `.cut` comes from a newer overlay than the
  `.csp` (a mod's cutscene, or the editor's "play from the game"), the `.cut`
  plays and the log says so (`nw_vfs_slot`, `src/vfs/vfs.h`). An overlay may
  add `NAME.CSP` and `NAME.TXT` beside a disc `NAME.CUT`; without that `.cut`
  they are refused (ctest `vfs`).

### Movies and shot sequencing

- `MOVIES.TXT` gives each movie's first shot; the movie is the chain of
  `next_cut_scene` (followed when `on_end` is `next`).
- **Movies 0 and 1** are the opening's (`src/port/opening`). The PC movie
  player in `src/port/gcutpc` (`movie.c` reads the chain of CSP + TXT, a chain
  that comes back on itself is refused; `player.c` advances it: clock, sounds,
  `holdaudio`, `looping`, `skip`, shots beside, subtitles, end) drives the
  titles and the intro; the opening's host code applies what it says to the
  game. The remade opening (presentation `enhanced`) starts only when movies 0
  and 1 open whole; otherwise the game's own opening plays.
- **Other listed movies** (3 and 4, the endings) are loaded from their TXTs by
  `src/port/cutpc/movies.c`: scenes, cast (from the first shot), sounds,
  render groups, ATS (first shot), `looping` on the last shot. A missing or
  broken TXT falls back to `game/cut.c`'s tables (logged).
- `tools/cut_txt.py` writes the original shots' TXTs (and their lights blocks)
  from `game/cut.c`'s tables; the part after `;; The port's own` is hand-written
  and kept. ctest `cut-txt-tables` checks that they still match.

### What a TXT changes while a shot plays

- **Rate**: `fpsec`, through the `SetCutMovieRate` wrapper
  (`src/gameplay/cut.c`, `nw_cutpc_shot_speed`).
- **Lights**: a TXT with `ambient` or `light` replaces `SetCutSceneLights` for
  that shot, set as the game sets its own; a light it leaves out is dark, an
  ambient it leaves out black. Without either word, the game's lights.
- **Fades**: `fade_in` on the movie's first shot, `wipe_out` at the end of a
  shot (`src/port/cutpc/cutpc.c`).
- **Lens, signals, subtitles, events**: for the main CSP shot
  ([the lens](#the-lens-of-a-shot), [`SIGS`](#sigs-signals),
  [subtitles](#the-subtitle-block), [events](#events)).
- **The port's own words**: for CSP and `.cut` shots alike
  ([above](#the-ports-own-words)).

### Rendering

A CSP provides only poses, cameras, object matrices and locators. Drawing is
the port's renderer, exactly as for a `.cut`: the legacy path by default, the
native PC lit path (`src/gfx/pclit`) when it is enabled.

### Engine limits that still apply

Because the game's runtime plays the CSP, its limits apply to the descriptor
even though the format has none: at most 32 characters, 255 locators, 127
cameras, 255 joints per character, rigid counts that fit 16 bits, 32 live
cutscene instances. A bigger CSP is refused when it is loaded (and the `.cut`,
if any, plays).

### Code map

| Path | What |
|---|---|
| `src/port/nucorepc/` | container, schema binding, the text reader |
| `src/port/nuanimpc/` | curves, transforms, poses (shared with ANP) |
| `src/port/gcutpc/` | the CSP reader (`scene.c`, `camera.c`, `rigid.c`, `character.c`, `locator.c`), the TXT and `MOVIES.TXT` vocabularies (`config.c`, `movies.c`), the PC movie player (`movie.c`, `player.c`, `nugcutpc_player.h`) |
| `src/port/cutpc/` | registry, descriptor, the wrapped runtime functions, lights, fades, lens, signals, subtitles, events (`cutpc.c`); movies loaded from TXTs (`movies.c`) |
| `src/port/cutrules.c` | the shot's TXT and the port's own rules, per definition |
| `src/port/gcutscn.c` | the `.cut` loader and `csp_beside` |
| `src/port/opening/` | the opening's direction and its rules table |
| `tests/c/test_gcutpc*.c` | what the reader, the TXT vocabulary and the player accept and refuse |

## Converting a `.cut`

### The legacy file

A `.cut` is a saved piece of the exporter's memory: every pointer is an
exporter address, and the header's `base` is the address of the first byte.

```text
NUGCUTSCENE_s    version = 1, base, duration (last frame), names
 +- cameras      matrix + id + animation node each; one curve of camera changes;
 |               remap_table[10]: camera id 0..9 -> camera
 +- rigids       scene objects by name: matrix, curves, visibility (a state curve)
 +- characters   models by name: body curves, joint curves, face weights,
 |               animix / blendframes / animrate over time
 +- locators     animated points (position, rotation, "value", "visible"),
 |               each of a named type: a particle effect or a game function
 +- bounds       a box (unused by the game's files)
 +- triggers     level triggers (unused by the game's files)
```

Its curves are `nuanimdata2`: Hermite, step, boolean and constant curves in
chunks with bit masks, the same family as the `.ani` files
([anp.md](anp.md#the-legacy-files)). The record layouts are in
`decomp/include/gamelib/gcutscn.h` and `decomp/include/nu3d/nuanim.h`; the
port's loader, `src/port/gcutscn.c`, reads them with bounds checks and is a
good model for a parser. The full analysis, in Italian, is
[../cut-format.md](../cut-format.md).

Its limits explain the new format: at most 10 camera ids, locators counted in
a byte, one scene per cutscene, a camera that is only a matrix, no events,
audio or subtitles, and characters tied by name to a table in code.

### The mapping

What the editor's `csp_cut.from_cut` does:

- **Mirror.** The game computes camera, rigid, character and locator matrices
  in the exporter's space and then mirrors them on z (it negates `_02`, `_12`,
  `_20`, `_21`, `_23`, `_32`). That equals negating the `tz`, `rx` and `ry`
  channels: they are written negated. The game does not mirror joints, and
  neither does a CSP.
- **Keys.** A Hermite key keeps its time (`t`), value (`v`) and slope. The mask
  frame and `dtime` are derived data and are dropped.
- **Locators.** The parent comes from the locator runs of the rigids and
  characters and becomes `parent_kind` and `parent`; the `0x1`/`0x2` flag bits
  that mark those runs in the `.cut` are not needed.
- **Share.** Equal curves and equal transforms are written once.
- **What the engine showed without writing it becomes keys.**
  - A state track (a rigid's visibility, the camera changes) whose first
    change comes after frame 1 gets a key at frame 1 with the initial state
    (the rigid's `0x1` flag, the camera system's `initial_camid`): the game
    holds that, not the first key's value.
  - A curve whose first key comes after frame 1 and is not 0 gets keys of
    value 0 at frame 1 and at the frame before that key: the game shows 0
    before the first key (on the disc: joints in their first frames, face
    weights).
  - The key past the end: when the last key's `dtime` is 1 over the time to
    the key written past the masks, the game heads for that key, so it becomes
    an ordinary key (real motion, e.g. STORM's camera 2 at the end of its
    animation). When `dtime` is garbage (about 3e-27) the game holds the last
    value, and that key stays only in `CUT1`.
- **The text.** What the game keeps in code for each movie (scene, models and
  the names they bind to, audio track, rate, lights, what follows) goes in the
  `.TXT` (`tools/cut_txt.py`, above).

### The end of animations: `end-as-shown`

From its last frame on, the old engine read an animation 0.01 frame before its
end. That is the one engine habit that changed a pose visibly, so a CSP made
from a `.cut` gets it as plain keys, in a second step after the lossless
conversion: `csp_tool.py end-as-shown file.csp` gives each Hermite curve still
moving at the end of its animation a key 0.01 frame before the end and a last
key held at that value. The format and the reader do not change. A CSP for the
game is made with `csp_tool.py from-cut` then `end-as-shown`.

## Tools

The editor, «Crash WoC Editor» (`C:/_Altro/GitHub/crashWoCEditor`, not in this
repository; Python standard library only, Italian interface), holds the
reference writer and evaluator: `csp_schema.py`, `csp_file.py`,
`csp_format.py` (the records, in one place), `csp_doc.py` (CSP and its JSON
twin), `csp_txt.py` (the text), `csp_cut.py` (`.cut` to CSP and back),
`csp_eval.py` (the reference evaluator), `csp_verify.py`.

`csp_tool.py`, the command line:

| Command | What |
|---|---|
| `dump file.csp [-o file.json]` | the CSP as its JSON twin |
| `pack file.json -o file.csp` | the JSON twin as a CSP |
| `from-cut file.cut -o file.csp` | a `.cut` as a CSP, nothing lost (with `CUT1`) |
| `to-cut file.csp -o file.cut` | back to the `.cut` it came from |
| `txt file.txt [--movies]` | a `.TXT` (or `MOVIES.TXT`) checked and written out in order |
| `check folder` | every `.cut` under the folder through a CSP and back, and the CSP evaluated against the `.cut` |
| `samples file.csp -o file.samples [--step 0.5]` | reference values for the C reader's test |
| `fidelity file.csp --remove [-o file.csp]` | an old CSP's exact samples taken out |
| `bezier file.csp [-o file.csp]` | its Hermite and linear curves as Bézier curves with the same motion, handles to move |
| `end-as-shown file.csp [-o file.csp]` | the end of each animation as the old engine showed it, as plain keys |
| `curves file.csp export.json [-o] [--name] [--kind camera\|rigid]` | curves exported from Blender (`blender_csp_curves.py`) put on a camera or an object |

In the editor window (`cut_tool_gui.py`), PC tab, page «Filmati .csp»:

- **«Editor curve…»**, the graphical curve editor (`csp_curve_editor.py`):
  keys and Bézier handles of cameras and objects, undo, save. Vector curves
  are shown, not edited.
- **«Maniglie Bézier»** and **«Curve da Blender…»**: the `bezier` and `curves`
  commands.
- **«Esporta glTF…» / «Importa glTF…»** (`csp_gltf.py`): cameras and objects
  to glTF 2.0 and back, for Blender, 3ds Max or Maya. Back in, a node's
  translation, rotation (a quaternion) and scale become vector curves key for
  key; visibility, camera switches and signals travel in glTF `extras`. A node
  under a moving or unevenly scaled parent is baked, a key every half frame.
  Characters' bones come through the glTF of the ANP tools, a key a frame,
  without handles. The Blender add-on is in the editor's `blender/` folder.
- **«Vedi in 3D»**: the 3D view opens a `.csp` and plays it as its curves
  make it, with the scene, models, lights and sounds of the `.cut` of the same
  name (or the scene its `.txt` names). Saved unchanged, the file comes back
  identical; after an edit it is written again as a CSP (signals and lens
  kept, `CUT1` and exact samples dropped). Bézier and linear curves are played
  but edited only in the curve editor, Blender or the JSON. "Play from the
  game" («Avvia dal gioco») works for `.cut` files only.
- **«Togli campioni»**: the `fidelity --remove` command.

`blender_csp_curves.py`, run inside Blender, exports an object's F-curves to
the editor in one of two modes, chosen per object:

| Mode | When | What reaches the CSP | Editable afterwards |
|---|---|---|---|
| handles kept | rotation mode XZY Euler, object moved by its own F-curves | Blender's keys and Bézier handles, changed to the game's axes channel by channel (location X Z Y; rotation -X -Z -Y; scale X Z Y; a camera a quarter turn more on `rx`) | yes: handles move in Blender or the JSON |
| baked | any other rotation mode, a parent, constraints, drivers, or `--bake` | a key every half frame (`--step`) from the matrix Blender shows | no: change it in Blender and export again |

Blender's frame 0 is the shot's frame 1 (`--first-frame` changes it);
`--axes game` exports without the axis change. A shear (a child turned under
an unevenly scaled parent) has no form in a cutscene and is refused. Both modes
match Blender within 1.6e-6 on the half frames the game plays.

The CSPs in use are made with `csp_tool.py from-cut` and `end-as-shown`. CSPs
made from disc files are game data and are not published; the TXTs are written
from the decomp's tables and live in the repository.

## Verification and accuracy

- **Lossless.** All 22 cuts (the 18 on the disc and the 4 made for the
  opening) go `.cut` to CSP to bytes to CSP to `.cut` and give back the same
  dictionary and the same bytes (`csp_tool.py check`); a CSP read and written
  again is byte-identical. The check also evaluates each CSP against its
  `.cut` (cameras and rigids at every half frame, within 1e-5).
- **C reader = Python reference.** `nuworld_test_gcutpc --samples` and
  `tests/csp_pose_samples.py` compare the C reader with `csp_eval.py` on every
  shot, within 7e-6. ctest `gcutpc`, `gcutpc-txt` and `gcutpc-player` cover
  what the reader, the TXT vocabulary and the player accept and refuse;
  `cut-txt-tables` checks the generated TXTs against `game/cut.c`'s tables;
  `vfs` checks the overlay rules.
- **Captures.** A/B captures are compared only on the same GPU and in the same
  run. A change that should not alter the picture must give byte-identical
  captures. CSP against `.cut` differs slightly by design (the old engine
  stepped angles): after `end-as-shown`, edges move by less than a pixel.

## Note: a cutscene runtime of the port's own, later

The CSP plays on the game's runtime ([above](#one-runtime-for-cut-and-csp)).
CSP does not depend on that runtime, so a runtime of the port's own can replace
it later without changing the format, the reader or the editor:

- **Already there:** the reader (`src/port/gcutpc`, pure C, knows nothing of
  the game) evaluates any shot at any time; the PC movie player (`movie.c`,
  `player.c`) already keeps the clock, the chain of shots, sounds, waits, skip,
  events, subtitles and shots played beside, for the titles and the intro; the
  TXT already carries what `game/cut.c` keeps (cast, scenes, sounds, lights,
  fades, rate, chain). The game's runtime is reached only through
  `src/port/cutpc` (registry and descriptor, wrapped functions, the rules
  table): a new runtime replaces that module.
- **To write:** drawing the camera, scene objects, characters (palettes, faces,
  silhouettes), locators and particles without `gamelib/gcutscn.c`'s instances
  (the natural place to plug in the native PC renderer); the game's update and
  draw order and the frame interpolation (patch `80-interp`), for
  byte-identical captures; the twenty or so places that read the game's cut
  instances (`titlemenu.c`, clouds, silhouettes, widescreen, ATS effects...);
  and, if level movies move too, their placement in the level, the game's own
  characters and start matrices.
- **Size and risk:** medium to large, roughly 1,000–1,500 lines (an estimate
  from reading the code). It can be done in steps with the current runtime
  still selectable, checked the same way (byte-identical captures, audio trace,
  tests).
- **What it brings:** the engine limits go (more characters and locators,
  several scenes a shot, no cap on live movies: the format has none), native
  PC drawing of cutscenes instead of the VU programs' reproduction, and less
  decomp code in play, a step toward dropping the CUT reader.
- **When:** worth it for new movies bigger than the originals, or once the
  native PC renderer draws characters; before that it changes nothing visible.

## Known limits and open points

- One scene per shot; the only second scene is the titles' `play_beside`.
- `TRGS`, `BNDS` and camera `focus` are stored and not used.
- No conversion at install yet, and no C writer of the container.
- No Bézier handles on bones from Blender: characters come through glTF, a key
  a frame. Bringing handles over would need mapping each Blender bone's space
  to the game joint's, which in general does not keep handles; not planned.
