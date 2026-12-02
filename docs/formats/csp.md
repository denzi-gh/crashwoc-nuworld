# CSP: cutscenes

A cutscene is **two files with the same name**:

- `NAME.CSP`: **what moves**. Binary: cameras, scene objects, characters,
  locators, signals.
- `NAME.TXT`: **how the movie is put together**. Text: which scene and models
  to load, audio, fades, lights, subtitles, events, what plays next.

Together they replace the game's `.cut` file and the tables and special cases
that the original game keeps in code for each movie.

Read [README.md](README.md) first: the container, the schema, curves and
transforms are described there.

## The binary: `NAME.CSP`

Signature `CUTP`, major 1. Minor 0 and 1 are in use; minor 2 marks files that
carry the experimental sample tables described at the end; minor 3 marks files
with vector curves (positions, scales and quaternion rotations, see
[README.md](README.md#vector-curves-and-quaternions-csp-13-anp-11)). Cameras,
rigid objects, characters' joints and locators may all use them.

Sections, in writing order: `META`, `SCHM`, `STRS`, `CURV`, `XFRM`, `CAMS`,
`RIGS`, `CHRS`, `LOCS`, `SIGS`, `TRGS`, `BNDS`, `CUT1`. A part that is not
there (no cameras, no rigid objects) simply has no section.

Below, `mtx` is `f32 x16`, and a `ref` names the table it points into.

### `META`: table `meta`, one record

| Field | Type | |
|---|---|---|
| `name` | `str` | the movie's name |
| `duration` | `f32` | the last frame |
| `units` | `f32` | metres per world unit; default 1 |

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
| `flags` | `u8` | `0x1` animated |
| `matrix` | `mtx` | the camera when it is not animated |
| `transform` | `ref` transform | `NONE` = still, at its matrix |
| `fov`, `near`, `far`, `focus` | `f32` | 0 = the game's value. `fov` is the vertical field of view in radians (the game uses 0.75); `near` and `far` are clip planes in scene units |

The camera shown at time `T` is the one the `switches` curve names; its matrix
is its transform's, or `matrix`.

### `RIGS`: scene objects

`rigid`:

| Field | Type | |
|---|---|---|
| `name` | `str` | the object of the scene, by name |
| `scene` | `str` | the name of a `scene` of the `.TXT`; `NONE` = the main one |
| `flags` | `u8` | `0x1` visible |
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
| `flags` | `u8` | `0x1` visible when there is no body animation |
| `type`, `animix`, `blendframes` | `u8` | |
| `animrate` | `f32` | |
| `matrix` | `mtx` | |
| `body` | `ref` transform | kind character |
| `first_joint`, `joint_count` | `u32` | into the `joint` table |
| `face` | `ref` transform | kind face: the weights of the model's first shape layer |
| `first_extra_face`, `extra_face_count` | `u32` | into the `face_layer` table (minor 1); both 0 when absent |

`joint`: `name` (`str`, optional), `transform` (`ref` transform, kind joint).
Joint *n* of the character is joint *n* of the model. Joints are posed exactly
as in an animation clip: see [anp.md](anp.md#evaluating-a-clip).

`face_layer`: `transform` (`ref` transform, kind face). The first record of the
range is the model's shape layer 1, the next layer 2, and so on. A non-empty
range requires `face` (layer 0).

Without `body`: matrix `matrix`, visible when `flags & 0x1`, and the record's
`animix`, `animrate`, `blendframes`. With `body`: the transform's matrix as it
is, and its `visible`, `animix`, `blendframes`, `animrate` channels where it
has them, the record's values otherwise.

### `LOCS`: locators

Animated points that carry an effect or call a function.

`locator_type`: `name` (`str`), `flags` (`u8`: `0x1` a particle effect by name,
`0x2` a function by name). The names found in the game's cutscenes are kept as
they are (`sparkle`, `FadeOut`, `PtlFrame:...`). The prefixes `ptl:`, `fn:`,
`sfx:`, `lookat:` and `vfx:` are reserved for future kinds.

`locator`:

| Field | Type | |
|---|---|---|
| `type` | `ref` locator_type | |
| `parent_kind` | `u8` | 0 none, 1 rigid, 2 character |
| `parent` | `ref` | the rigid or the character |
| `joint` | `ref` | the character's joint; `NONE` = the character itself |
| `flags` | `u8` | `0x4` pivot, `0x8` visible, `0x10` one-shot effect |
| `direction` | `i32` | |
| `rate`, `param1`, `param2` | `f32` | |
| `matrix` | `mtx` | |
| `pivot` | `f32 x3` | |
| `transform` | `ref` transform | kind locator |

Matrix as for rigids; with a parent, in the parent's space (or the joint's).

### `SIGS`, `TRGS`, `BNDS`

- `signal`: `name` (`str`), `curve` (`ref`). Every frame the curve's value
  goes into the signal registry under that name
  ([README.md](README.md#signals-and-events)). Only the main shot writes; when
  the shot ends, whatever was underneath shows again.
- Every shot also writes `cut.NAME.frame` (`NAME` is the file name, lower
  case): its current frame while it is the main shot, a very large negative
  number otherwise. It is what the `.TXT`'s `event` words listen to.
- `trigger_system` (one record): `count` (`i32`). `trigger`: `ix` (`i32`),
  `name` (`str`), `enable` (`ref` to a step curve).
- `bounds` (one record): `min`, `max` (`f32 x3`).

### `CUT1`: the way back

Only in files made from a `.cut`, and **the game does not read it**. UTF-8
JSON: the list of corrections that, applied to a `.cut` rebuilt from the CSP,
give back the original file byte for byte. It holds only PS2 leftovers
(exporter addresses, padding, never-written fields). A tool that edits a CSP
should drop this section: after an edit it no longer describes anything.

## The text: `NAME.TXT`

Syntax: [README.md](README.md#text-files). A real one, the logos up to the
title screen:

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
ptl                 levels\b\intro\intror.ptl
ptl_merge           stuff\general.ptl
ats                 opening/logos.ats opening/vortex.ats
tex_anim            2 on
next_cut_scene      levels\b\logos\logos2r
on_end              title_menu
```

A word the file leaves out means "what the game does": no `farclip`, the
game's far plane; no `ambient` or `light`, the level's lights. The exceptions
are `fpsec` (30) and the words without values (off).

| Word | Values | |
|---|---|---|
| `fpsec` | number | cutscene frames per second, whatever the game's rate |
| `looping` | | starts again at the end |
| `resume_before_end` | seconds | coming back to the title, it restarts this long before the end |
| `skip` | `on`\|`off` [`to` frame] [`hint` seconds] | whether it can be skipped; where a skip lands; how long the hint shows |
| `fade_in` | seconds | fade from black at the start |
| `snap_out`, `wipe_out` | | how it ends |
| `scene` (repeats) | name path | a `.gsc` scene; the first is the main one |
| `play_beside` (repeats) | movie [`looping`] | a second cutscene played with this one |
| `character` (repeats) | path name | the `.ghg` model of the character of that name in the `.CSP` |
| `sfx` (repeats) | id [`frame` f] [`pos` x y z] [`per_language`] | a sound |
| `music` | id | |
| `holdaudio` | | the movie waits for the audio to start |
| `farclip`, `nearclip` | number | the shot's clip planes; a camera that gives its own overrides them |
| `top_backr` ... `bottom_backb` | 0-255 | the gradient background, six words |
| `settings` (repeats) | block | from its `frame` on: `farclip`, `nearclip`, `fognear`, `fogfar`, `fogr` `fogg` `fogb` `foga`, and the background words |
| `ambient` | r g b | |
| `light` (repeats) | index [`dir` x y z] [`colour` r g b] | |
| `super_widescreen` | | |
| `ptl` | path | the movie's particle effects |
| `ptl_merge` (repeats) | path | more effects, added |
| `ats` | files | the ATS effects of the movie ([ats2.md](ats2.md)) |
| `tex_anim` (repeats) | bit `on`\|`off` | the legacy texture-animation signals |
| `render_group` | number | the debris group |
| `subtitle` (repeats) | block | `text_id` (a line of the language's subtitle file) or `text`; `start_time`, `end_time` in frames; style: `colour`, `speaker_colour` (`orange` `red` `gold` `blue` `green`), `align`, `pos` x y, `scale` |
| `event` (repeats) | name frame | an event in the signal registry: it happens when the shot, as the main one, reaches that frame |
| `next_cut_scene` | movie | the cutscene after this one |
| `on_end` | `title_menu`\|`end_movie`\|`next` | what happens at the end |

`align` is one of `centre`, `top`, `top_right`, `right`, `bottom_right`,
`bottom`, `bottom_left`, `left`, `top_left`.

The vocabulary lives in `src/port/gcutpc/config.c`; that file is the exact
list of words, value types and ranges.

### `MOVIES.TXT`

`LEVELS\B\MOVIES.TXT` says which of the game's movies are played from CSP
files. A movie not listed is played from the disc's `.cut`, as before.

```text
movie   0   levels\b\logos\logosr       ; logos and title
movie   1   levels\b\intro2\stationr    ; the intro
```

`movie NUMBER FIRST_CUT`: the game's movie number (0 logos and title, 1 intro,
3 and 4 the endings) and its first cutscene. A movie is that cutscene and the
chain of its `next_cut_scene`.

## Evaluating a shot

For a time `T` between 1 and `duration`:

1. Evaluate the camera switch curve to pick a camera; compute its matrix and
   lens.
2. For each rigid: matrix and visibility.
3. For each character: body matrix and state, then the joint palette, then the
   face weights of each layer.
4. For each locator: its matrix in its parent's space, its `value` and
   `visible` channels.
5. Write the signals and `cut.NAME.frame`; then events are checked.

Nothing is cumulative: any time can be evaluated on its own, which is what
makes scrubbing in an editor straightforward.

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
port's own loader, `src/port/gcutscn.c`, reads them with bounds checks and is
a good model for a parser.

Its limits explain the new format: at most 10 camera ids, locators counted in
a byte, one scene per cutscene, a camera that is only a matrix, no events,
audio or subtitles, and characters tied by name to a table in code.

### The mapping

- **Mirror.** The game computes camera, rigid, character and locator matrices
  in the exporter's space and then mirrors them on z (it negates `_02`, `_12`,
  `_20`, `_21`, `_23`, `_32`). That equals negating the `tz`, `rx` and `ry`
  channels: write them negated. The game does not mirror joints, and neither
  does a CSP.
- **Keys.** A Hermite key keeps its time, value and slope. The mask frame and
  `dtime` are derived data and are dropped.
- **Locators.** The parent comes from the locator runs of the rigids and
  characters; it becomes `parent_kind` and `parent`.
- **Share.** Equal curves and equal transforms are written once.
- **What the engine showed without writing it becomes keys.**
  - A state track (a rigid's visibility, the camera changes) whose first
    change comes after frame 1 gets a key at frame 1 with the initial state
    (the rigid's `0x1` flag, the camera system's `initial_camid`): the game
    holds that, not the first key's value.
  - A curve whose first key comes after frame 1 and is not 0 gets keys of
    value 0 at frame 1 and at the frame before that key: the game shows 0
    before the first key. On the disc that is 28 curves.
  - The key past the end: when the last key's `dtime` is 1 over the time to
    the key written past the masks, the game heads for that key, so it becomes
    an ordinary key. When `dtime` is garbage (about 3e-27) the game holds the
    last value and that key is dropped.
- **The text.** What the game keeps in code for each movie (scene, models and
  the names they bind to, audio track, rate, lights, what follows) goes in the
  `.TXT`. It is in `decomp/src/game/cut.c`: the `csd_*` and `csc_*` tables,
  `SetCutMovieRate`, `SetCutSceneLights`.

### Checking a conversion

Evaluate cameras and rigids at every half frame from the `.cut` (with the
game's rules but without its rounding) and from the CSP: all 22 cutscenes of
the disc agree within 1e-5. With `CUT1`, `.cut` to CSP and back gives the same
bytes.

## Experimental: exact samples (minor 2)

Two optional tables let a file carry matrices measured from the original
engine for chosen frames, for shots where bit-exact parity matters.

- `camera_sample` in `CAMS`: `camera` (`u32`, index), `time` (`f32`), `matrix`
  (`mtx`), `blend_next` (`u8`). At exactly that time the reader uses the
  matrix; between samples it uses the normal transform, unless `blend_next` is
  1, in which case position and scale are interpolated linearly and
  orientation by slerp up to the next sample.
- `palette_sample` and `palette_matrix` in `CHRS`: a character's whole joint
  palette at a time, used only when the bound skeleton matches the signature
  stored with it (`rig_lo`, `rig_hi`).

These may change. A tool can ignore both tables and still show the right
motion; a tool that edits the tracks of a camera or character should delete
that object's samples.

## In the game

- The reader is `src/port/gcutpc/` (public header `nugcutpc.h`), separate from
  the legacy player.
- A CSP sits where its `.cut` was (`LEVELS\B\LOGOS\LOGOSR.CSP`, with
  `LOGOSR.TXT`), in the data folder or in a mod.
- At the time of writing the CSP movies are part of the remade opening and
  play when it is enabled.

## Known gaps

- `fade_time` of a subtitle is read and not applied.
- No exporter for a 3D package is published.
