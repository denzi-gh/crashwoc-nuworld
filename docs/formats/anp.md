# ANP: animation clips

An `.ANP` file is **one animation clip of one model**. It replaces the game's
`.ANI` (joint curves), `.BSA` (blend-shape weights), or the pair of them.

Read [README.md](README.md) first: the container, the schema, the curves and
the transforms are described there and are identical to NXG CUT's. This page adds
what is specific to clips, the text files that go with them, and how to convert
the game's own animations.

## At a glance

- One file, one clip. Joint curves, shape weights, or both.
- On top of the shared sections it adds two small tables: joints (`JNTS`) and
  shape layers (`SHPS`).
- No limit on joints, layers, shapes or keys.

What an ANP does **not** hold, and where it is:

| What | Where |
|---|---|
| Which game action the clip animates, its speed, looping, blends, the levels it loads in | the character `.TXT` ([below](#the-character-txt)) |
| Events at a frame (footsteps, sounds) | the same `.TXT` |
| Blending between two clips | the game does it, sampling two ANPs |
| Skeleton, bind pose, joint orientation and pivot, shape deltas | the model (`.ghg`, or its `.HGP`) |

## Sections

Signature `ANIP`, version 1.0. Writing order: `META`, `SCHM`, `STRS`, `CURV`,
`XFRM`, `JNTS`, `SHPS`. `CURV` and `XFRM` are present when the clip has at
least one curve; `JNTS` is absent from a shapes-only clip and `SHPS` from a
joints-only one.

There are ten record types in all: `anim`, `curve`, `key_step`, `key_linear`,
`key_hermite`, `key_bezier`, `transform`, `channel`, `joint`, `shape_layer`.

### `META`: table `anim`, one record

| Field | Type | |
|---|---|---|
| `name` | `str` | the clip's name, for messages and tools |
| `duration` | `f32` | the last frame; at least 1 |
| `fps` | `f32` | frames per second at speed 1; default 30 |

### `CURV` and `XFRM`

As in [README.md](README.md#curves-curv). A clip uses two transform kinds:

| `kind` | Channels | |
|---|---|---|
| 4, joint | `tx ty tz rx ry rz sx sy sz` | may have fewer: the missing ones are at rest |
| 5, face | one weight per shape of the layer, in order | |

A reader refuses a clip with any other transform kind.

A joint may cite vector curves (`translation`, `rotation` as a quaternion,
`scale`) instead of channels, as described in
[README.md](README.md#vector-curves-and-quaternions-nxg-cut-10-anp-11). A clip that
uses them is minor 1. Bones exported from a 3D package keep their quaternions
this way. A face transform takes no vector curves.

Each transform has its own `length`. A clip made from an `.ani` and a `.bsa`
of different lengths keeps both, and `duration` is the longer.

### `JNTS`: table `joint`

| Field | Type | |
|---|---|---|
| `name` | `str` | the joint's name in the model; `NONE` = bound by position |
| `transform` | `ref` | into `XFRM`, a joint transform; `NONE` = the joint stays at its bind pose |

### `SHPS`: table `shape_layer`

| Field | Type | |
|---|---|---|
| `name` | `str` | the layer's name in the model; `NONE` = bound by position |
| `transform` | `ref` | into `XFRM`, a face transform |

Channel *n* of the transform is the weight of shape *n* of that layer. Crash's
models do not name individual shapes, so shapes go by position.

## Binding a clip to a model

Done once, when the clip is loaded for a model; the result is a table of
indices.

- A row **with a name** binds to the model's joint (or layer) of that name. A
  name the model does not have is an error naming the file and the joint.
- A row **without a name** binds to the joint (or layer) at the same position
  in the table. In one table either every row has a name or none has.
- A model joint the clip does not mention stays at its bind pose. A shape the
  clip does not mention has weight 0.
- A layer with more weights than the model has shapes is an error.

Unnamed clips exist for a reason: the game shares some animation files between
models whose joints are named differently but ordered the same. Of the 480
clips converted from the disc, 109 are written without names for that reason.
A clip you author for one model should carry names.

## Evaluating a clip

Clamp the time to `1 .. duration`. For a transform, clamp again to its
`length`.

**Joints.** For each joint in the model's order (parents come before their
children), with `J` the joint's nine channel values:

1. Local matrix from `J`, as in [README.md](README.md#transforms-xfrm):
   rotation if `0x01` (or from the `rotation` quaternion), each row scaled if
   `0x08` (or by `scale`), position in row 3 (or `translation`).
2. If `0x20`: multiply the three axis rows by the model joint's orientation
   matrix (`axis' = axis * orientation`, 3x3).
3. Scale handed down the hierarchy. Start from the scale inherited from the
   parent (1 for a root). If `0x08`, multiply it by `sx sy sz`. If `0x10`,
   divide the local matrix's columns by the inherited scale and divide the
   handed-down scale by it too. If `0x40` on a root, the handed-down scale
   becomes 1.
4. If the model joint has a pivot `p`: add `p * M3 - p` to the position, with
   `M3` the local 3x3 (the joint turns about its pivot). A position from a
   `translation` vector curve is already the final one, pivot included: do not
   add it. When a joint of each kind is blended, add the correction in
   proportion (blend weight `w` towards the vector one: `(1 - w)` of it).
5. Final matrix = local x final matrix of the parent.

A joint with no track takes the model's bind-pose local matrix at step 1 and
skips 2-4.

The reference is `NuAnimPCPoseJoints` in `src/port/nuanimpc/pose.c`, about 100
lines. Cutscene characters use the same function.

**Blending two clips** (the game does this during transitions): sample each
joint's nine values from both clips, then interpolate value by value. For
angles, first bring the two within half a turn of each other by subtracting a
full turn from the larger. Flags are the union of both. When either joint has
a quaternion, blend the rotations by slerp instead (convert the other joint's
angles to a quaternion first).

**Shapes.** The weight of each shape is the value of its channel at the time.

**Instances.** A loaded clip never changes. Each character playing it keeps
only its own time.

## A clip as text

A convenient dump format for tools (not read by the game):

```text
ANIP 1.0   name "idle"   duration 40   fps 30

joint "root"    flags rot
  tx  constant 0
  ty  hermite  3 keys   (1, 0.52, 0)  (20, 0.55, 0)  (40, 0.52, 0)
  tz  constant 0
  rx  constant 0
  ry  hermite  2 keys   (1, 0, 0.01)  (40, 0.4, 0.01)
  rz  constant 0
joint "head"    flags rot orient
  ...

shape_layer "face"
  0   constant 0
  1   hermite  4 keys   (1, 0, 0)  (10, 1, 0)  (14, 1, 0)  (22, 0, 0)
  2   constant 0
```

A real file, Crash's `walk` (47 joints, 2 shape layers), is 20,012 bytes
against 21,468 for `walk.ani` plus `walk.bsa`:

| Section | Bytes | |
|---|---|---|
| `META` | 24 | one record |
| `SCHM` | 612 | the ten record types, the same in every ANP |
| `STRS` | 556 | names |
| `CURV` | 15,596 | curves and keys |
| `XFRM` | 2,552 | 49 transforms and their channels |
| `JNTS` | 388 | 47 rows |
| `SHPS` | 28 | 2 rows |

## The character `.TXT`

A text file beside the model says which clips a character has. It replaces the
animation tables compiled into the game. Syntax:
[README.md](README.md#text-files).

`CHARS\A\CRASH\CRASH.TXT`, beside `CRASH.GHG`:

```text
anim {
    file        a\walk
    action      116
    speed       1.2
    blend_in    5
    blend_out   5
    cycle
    event       step_left   6
    event       step_right  22
}
anim {
    file        c\glide
    action      30
    levels      weathr_a weathr_b
}
```

The file is a list of `anim` blocks, one per clip.

| Word | Values | |
|---|---|---|
| `file` | path | the clip, from the character's folder, no extension: `a\walk` is `A\WALK.ANP`. Starting with `\` it is taken from `CHARS`: `\a\crash\a\walk` borrows another character's clip. Required |
| `action` | number | the game action the clip animates. Required |
| `speed` | number | multiplies the clip's speed; default 1 |
| `blend_in` | sixtieths of a second | how long the blend into this action lasts (12 = 0.2 s); default 0 |
| `blend_out` | sixtieths of a second | how long the blend out of it lasts; default 0 |
| `cycle` | | loops; without it the clip holds its last frame |
| `idle` | | one of the waiting poses the game picks from at random |
| `speed_by_distance` | | the clip advances with the distance the character covers (running, karts) |
| `joints_only` | | only the clip's joints are used, even if it has shapes |
| `levels` | names | loaded only in these levels |
| `except_levels` | names | loaded in every level but these |
| `event` (repeats) | name frame | an event at that frame: each time the clip passes it, the signal of that name counts one more |

Rules:

- Without `levels` or `except_levels` the clip loads in every level. Giving
  both is an error.
- A level is named like its folder (`cold_a`, `volcano`), in any case.
- **Several clips for one action**: in a level, the first one in the file that
  loads there wins. A level-specific variant goes first.
- A clip that does not exist is an error.
- Blend times are sixtieths of a second on every disc. At 50 Hz the game
  rounds them to whole ticks (6, 12, 20, 30, 60 become 5, 10, 16, 25, 50).
- **Revisions.** When the game plays a disc revision other than its default it
  reads `NAME.<revision>.TXT` first (`AKUAKU.1.03.TXT`), then `NAME.TXT`.
- Actions are numbers because the game does not name them. A clip can only be
  given to an action the game's code asks for: the file format has no limit,
  the game still has its own (118 actions).

The project ships these files for every character in `assets/chars/`. They are
built into the executable; a loose file in the data folder or in a mod wins.

## Level objects: `NAME.AMT`

A level's `.ANM` holds no curves: for each animated object of the scene it says
what starts the animation and what goes with it. As text, beside the `.ANM`
(`LEVELS\A\DROID\DROID.AMT`):

```text
object {
    name        lift01
    trigger     proximity_once
    distance    5
    particle {
        name    smoke
        rate    2
        only_moving
        pos     0 1 0
    }
    sound {
        name    clank
        at      12.5
    }
    bounce      1.5 0.25 0.125
}
```

| Word | Values | |
|---|---|---|
| `name` | name | the scene object. Required |
| `trigger` | word | what starts it: `none` (default), `no_anim`, `play`, `play_loop`, and `switch`, `proximity`, `terrain`, each also as `_once` and `_loop` |
| `switch` | number | the level switch that drives it |
| `distance` | number | the player's distance, for `proximity` triggers |
| `delay` | seconds | the switch's delay |
| `particle` (repeats) | block | `name` (required), `rate` (above 0: per frame; below 0: one every that many frames), `only_moving`, `pos x y z`, `rot_y`, `rot_z` in degrees |
| `sound` (repeats) | block | `name` (required), `pos x y z`, and exactly one of `every` frames (repeats) or `at` frame (once) |
| `bounce` | gravity tension damping | how a platform springs under the player |

From the binary `.ANM` (versions 1 to 4): object name 20 bytes; `switch_type`
0-12 is, in order, `none`, `switch`, `switch_once`, `switch_loop`, `proximity`,
`proximity_once`, `proximity_loop`, `terrain`, `terrain_once`, `terrain_loop`,
`no_anim`, `play`, `play_loop`; particle and sound names 16 bytes, particle angles in 65536ths of a turn (version 3 on), the three bounce
floats (version 4 on). The game's table still holds at most 64 objects with 8
particles and 8 sounds each; a text beyond that is refused with the reason.

## Converting `.ani` and `.bsa`

### The legacy files

Both extensions hold the same structure: a node per joint (`.ani`, always 9
channels) or per shape layer (`.bsa`, 1 to 19 weights). Time is cut into
**chunks of 32 frames**. In each chunk a node has a *curve set*: flags, one
constant per channel, and for the channels that move a curve of keys.

There are two layouts on the disc.

**Image layout** (711 of 728 files). A saved piece of the exporter's memory:
every pointer is an exporter address, and `offset = pointer - base`.

```text
header        i32 version (1), u32 base, i32 -> anim data
anim data     f32 time (last frame), i32 -> node names (unused on the disc),
              i32 chunk count, i32 -> array of chunk pointers
chunk         i32 node count, i32, i32 -> array of curve set pointers (0 = none), i32, i32
curve set     i32 flags, i32 -> constants (f32 a channel),
              i32 -> array of curve pointers (0 = the constant), i8 channel count
curve         u32 mask, i32 -> keys, u32 key count, u32 flags (1 = step)
key           f32 time, f32 1/dt, f32 slope, f32 value
```

**Sequential layout** (17 files). No pointers:

```text
i32 size of the node names, the names; f32 time; i32 chunk count
per chunk:   i32 node count
             i32 key count, the keys (as above)
             i32 curve count, the curves (mask, a pointer slot, key count, flags)
             per node: i8 channel count, and if not 0: i32 flags, f32 constant a channel
```

A channel whose constant is `FLT_MAX` moves: it takes the chunk's next curve,
and that curve takes the next keys. A file is in the image layout when its
first `i32` is 1 and the anim data pointer, less `base`, lands inside the file;
otherwise it is sequential.

**How the game evaluates a channel** at frame `t`:

1. `t` is clamped to 1 and, at or past the end, becomes `time - 0.01`.
2. Chunk `c = (int(t) - 1) >> 5`, at most the last chunk.
3. No curve for the channel in that chunk: the value is the constant.
4. Otherwise bit `floor(t - 32c) - 1` of the mask marks the current frame; the
   number of set bits up to and including it is `n`. The current key is
   `keys[n - 1]`, the next is `keys[n]`. A curve holds one key more than its
   mask has bits: the key the last segment runs to.
5. Step curve: the current key's value. Otherwise the Hermite segment between
   the two keys, the same formula as the new format's.

Curve set flags are the transform flags of the new format (`0x01` rotates,
`0x08` scales, `0x10`, `0x20`).

### The mapping

- **Both layouts** become the same ANP. A `.ani` and a `.bsa` of the same name
  become one ANP; a `.bsa` alone, an ANP with only `SHPS`.
- **Merge the chunks.** Over the whole clip a channel is a row of pieces, each
  either constant or one cubic (between two frames where the key changes).
- **Each piece becomes two Hermite keys at its ends.** A cubic over a span is
  exactly the Hermite segment between two keys carrying its value and slope at
  the ends, so nothing is approximated.
- **Keep the file's keys** where they sit at the ends of a piece (`t`, `v`,
  `slope`, bit for bit). Derive a key from the cubic where they do not: a key
  marked one frame after its time, the key past the end of the clip, the edge
  of a constant chunk. Of the disc's keys, 463,404 are kept and 13,731 derived.
- **A chunk without the rotation or scale bit** leaves that part at rest
  there: write `rx ry rz` as 0 and `sx sy sz` as 1 over that span. The ANP's
  flags are the union of the chunks' flags.
- **A layer without weights** in a chunk has weight 0 there.
- **Names** come from the model (`.ghg`): the files have none. When several
  models with different joint names share the clip, leave the table unnamed.
  When the `.ani` has more nodes than the model has joints, drop the extra
  ones.
- **New joints and shapes** (2026-12-06): a clip binds by joint name, so it
  can move joints the disc's models do not have and drive shapes past their
  count; the editor's glTF bridge takes the skeleton from an `.HGP` as well
  as a `.ghg`. A joint of the model the clip does not name stays at rest.
  For testing, an `--overlay` folder accepts a character's `.ANP` and
  `.TXT` under `CHARS/` beside the game's files. Details and measurements
  in `hgp.md`, phase 5.
- **Flag `0x10` changing between chunks** (20 files): in 18 the model's
  hierarchy shows the inherited scale is 1 wherever the bit is missing, so
  setting it for the whole clip changes nothing. Two files (`snwblast\fill`,
  `snwblast\shoot`) could not be checked: their model is not in `CHARS.DAT`.

### Character tables to `.TXT`

The game's executable holds, per character, a list of entries: file, action,
speed, blend-in and blend-out ticks, flags, and a bit mask of levels.

| In the game | In the `.TXT` |
|---|---|
| file, action, speed | the words of the same name |
| blend ticks (50 Hz ticks in a PAL executable) | `blend_in`, `blend_out` in sixtieths of a second |
| flag `0x01` | `cycle` |
| flags `0x02` (load the `.ani`) and `0x04` (load the `.bsa`) | nothing: the ANP holds what was loaded. `joints_only` where an entry uses only the `.ani` of a file that also has a `.bsa` |
| flag `0x08` | `idle` |
| flag `0x10` | `speed_by_distance` |
| the level mask, and tables the game swaps in for some levels | `levels` or `except_levels`, whichever is shorter |
| an entry whose file does not exist | not written |

### Checking a conversion

Evaluate the original with the game's rules above, but without the PS2's two
rounding habits (the 0.01 back-off at the end, angle truncation), and the ANP
with the new rules; compare every channel at every half frame. The reference
conversion: 531 actions (728 files), 2,320,920 samples, worst difference
3.9e-7. On disc the set shrinks from 13.1 MB to 8.4 MB.

Against the running game, poses match to about 1e-4 once the comparison
imitates those two habits. What remains is single angles landing on the
neighbouring 1/65536-turn step.

## In the game

- Clips are looked for as loose files beside the originals
  (`CHARS\A\CRASH\A\WALK.ANP`), in the data folder or in a mod.
- `NUWORLD_ANIMPC=on` makes the game play them and take the actions from the
  character `.TXT` files. `NUWORLD_ANIMPC=compare` plays the original files
  and reports how far each clip's pose is from the game's. Unset, the game
  uses the originals.
- A character `.TXT` alone is enough for the original animations: a clip
  without an `.ANP` is read from the game's `.ani`/`.bsa`.

## Known gaps

- No exporter for Blender, 3ds Max or Maya is published.
- Actions have no names yet.
- The other three discs have not been run with the clips.
