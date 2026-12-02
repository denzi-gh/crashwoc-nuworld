# AMT level animation controls specification

`NAME.AMT` is the text form of the original WoC `NAME.ANM` format. It
describes what activates an existing scene animation, its attached
particles and sounds, and the bounce settings for a matching platform.
The animated target is a named scene instance, called a *special*. Its
motion curves live in the scene (GSC, or its PC form GSP). Use
[OBT/OBP](obj-spec.md) when an object needs an independently authored path
or binds to scene nodes and collision by name.

## 1. Create a file

Use the same level stem as the scene or retail ANM, for example
`LEVELS/A/DROID/DROID.AMT`. AMT is UTF-8 text with a top-level list of zero
or more `object` blocks and no version header. The
[NuCorePC text syntax](formats/README.md) uses one keyword and its
arguments per line. A semicolon starts a line comment outside a quoted
value. Use double quotes for values with spaces. Open a block with `{` on
the keyword line and close it with `}` on its own line. Field order is
flexible. Repeat only `object`, `particle` and `sound` blocks where allowed.
The current reader allows up to 1,023 bytes and 32 tokens on a line and
reports syntax errors with a filename and line number.

```text
object {
    name lift01
    trigger proximity_once
    distance 5
    particle {
        name smoke
        rate 2
        only_moving
        pos 0 1 0
    }
    sound {
        name clank
        at 12.5
    }
    bounce 1.5 0.25 0.125
}
```

## 2. Field reference

| Object field | Type and default | Meaning |
|---|---|---|
| `name` | Required string | The scene special's name. Use the same name as the matching GSC special. |
| `trigger` | Keyword, default `none` | Animation control mode. See the table below. |
| `switch` | Integer, default `-1` | Level switch number. Use `0–127` for an actual switch. |
| `distance` | Float, default 0 | Player proximity threshold in scene units. |
| `delay` | Float in seconds, default 0 | Time from an activation to playback. A positive value also applies to the automatic, switch and proximity playback triggers. Zero starts immediately. |
| `particle` | Repeatable block | A particle effect attached to the special. |
| `sound` | Repeatable block | A sound attached to the special. |
| `bounce` | Three floats, default `0 0 0` | Player gravity, tension and damping for the terrain platform associated with the instance, when present. |

### Triggers

The numeric values in this table are the ANM `switch_type` values used by
the importer and exporter.

| Value | AMT keyword | Current runtime behavior |
|---:|---|---|
| 0 | `none` | Leaves the playback state to the scene. |
| 1 | `switch` | Plays while the switch is set. |
| 2 | `switch_once` | Starts a non-repeating pass when the switch is set and the scene animation is idle. |
| 3 | `switch_loop` | Starts repeating playback when the switch is set. |
| 4 | `proximity` | Plays while the player is within `distance` of the special. |
| 5 | `proximity_once` | Starts a non-repeating pass when in range and idle. |
| 6 | `proximity_loop` | Starts repeating playback when in range. |
| 7 | `terrain` | Plays while the player is in contact with the associated terrain platform. Losing contact pauses playback and cancels any pending start. |
| 8 | `terrain_once` | A new contact starts one pass from frame 1. A queued start and the pass can finish after contact ends. |
| 9 | `terrain_loop` | Contact starts repeating playback from frame 1. Playback continues after contact ends. |
| 10 | `no_anim` | Sets the scene animation to frame 1 and stops playback. |
| 11 | `play` | Enables playback and leaves the scene's repeat setting in place. |
| 12 | `play_loop` | Enables repeating playback. |

Contact triggers resolve the terrain platform associated with the scene
special. A missing platform leaves the contact gate closed. Platform index
zero is a valid contact. The delay uses simulation time and starts on the
update that observes activation. A gated trigger cancels a pending delay if
its gate closes. `none` and `no_anim` do not schedule delayed starts.
Switch and proximity one-shots can start another pass if their condition
stays true when the animation becomes idle. A terrain one-shot requires
new contact. These controls apply to loaded AMT files.

### Particles

| Field | Argument and default | Meaning |
|---|---|---|
| `name` | Required string | Particle effect resource name. |
| `rate` | Integer, default 0 | Positive gives the number emitted per simulation frame. Negative emits one every that many frames in absolute value. Zero disables emission. |
| `only_moving` | Flag | Emit during scene-animation playback. Omit to permit emission while stationary. |
| `pos` | Three floats, default `0 0 0` | XYZ attachment position in the reference scene. The runtime applies the transform from the reference special pose to its current pose. |
| `rot_y`, `rot_z` | Floats in degrees, default 0 | Particle orientation. The current renderer-facing emission code converts to game angle units. |

### Sounds

| Field | Argument and default | Meaning |
|---|---|---|
| `name` | Required string | Audio resource name. |
| `every` | At least 1 and below 2³¹ simulation frames | Repeat on the level's update clock, independently of the scene animation's frame. The reader rejects non-finite, sub-frame and out-of-range intervals. Use a whole number for identical timing in both AMT update paths. |
| `at` | Scene animation frame, which can be fractional | Request the cue when playback crosses that frame. Scene animation time starts at frame 1. |
| `pos` | Three floats, default `0 0 0` | XYZ in the reference scene, transformed with the special as for particles. |

A sound must specify exactly one of `every` and `at`. AMT sound times
are in frames. OBT sound times are in seconds and have explicit clock
and direction fields. An AMT reader should report missing names, duplicate
single fields, malformed vectors and an invalid choice of sound timing.

## 3. Import and export ANM

The editor script `crashWoCEditor/anm_txt.py` imports the ANM versions
accepted by the game through version 4. The
[editor AMT patch](../tools/editor-patches/amt-extension.patch) supplies
AMT filenames in the editor and CLI. With the patched editor:

```text
python anm_txt.py to-txt DROID.ANM -o DROID.AMT
python anm_txt.py to-anm DROID.AMT -o DROID.ANM
python anm_txt.py check path/to/retail/files
```

`to-txt` writes to standard output when `-o` is omitted. `to-anm` writes
version 4. Use the original retail names and keep the binary's capacities
when making a file for the original game. The exporter rejects records
which cannot be represented in that layout.

| Retail ANM field | AMT field |
|---|---|
| 20-byte object name field | `name` |
| `switch_type` | `trigger`, using the numeric mapping above |
| `switch_id`, `switch_var`, `switch_delay` | `switch`, `distance`, `delay`. A `switch_id` of `-1` means none. |
| Particle name, `rate`, moving flag and position | Particle `name`, `rate`, `only_moving` and `pos` |
| Particle orientation from version 3, in 65,536ths of a turn | `rot_y` and `rot_z` in degrees |
| Sound name, position, mode 1 and timing | `name`, `pos` and `every` |
| Sound name, position, mode 0 and timing | `name`, `pos` and `at` |
| Version 4 elasticity values | `bounce` in the same order |

For a faithful NuWorld import, read ANM from the VFS for the revision you
want to target. The port's [canonical replacement table](../src/vfs/canon_table.inc)
selects later bytes for 73 paths in the affected PAL 1.03 and USA 1.00
installations. One of these is `LEVELS/A/TSUNAMI/TOONARMY.ANM`. Converting
the raw older file gives a valid AMT for those bytes, with different
bounce values for one record.

## 4. Install or integrate

1. Build NuWorld with the [AMT loader](../src/port/animpc_objects.c),
   the [NuCorePC object reader](../src/port/nuanimpc/objects.c), and their
   NuCorePC, NuAnimPC and VFS dependencies. The build entries are in
   [CMakeLists.txt](../CMakeLists.txt) and [decomp.cmake](../cmake/decomp.cmake).
2. Apply the [level loader hook](../port/patches/99-amt/) and
   [dynamic update hook](../port/patches/99-amt-dynamic/). The
   [patch series](../port/patches/series.toml) and
   [unit replacements](../port/units.toml) identify the hook order and
   the wrapped retail `edanimFileLoad`. The loader must be called after
   the scene and terrain are ready. Reset AMT state at level reset.
3. Put the file at the matching level path and set `NUWORLD_ANIMPC=on`
   before launching. The game recognizes AMT even when the matching
   ANM is absent. An overlay can add AMT under `LEVELS/` when GSC or ANM
   exists at the matching stem on the mounted disc.
4. Verify the loader's animation-object count and test the actual triggers
   and effects. If the file is absent, invalid or fails dynamic setup, the
   current loader tries the retail ANM. An empty, valid AMT intentionally
   supplies zero records when enabled.

| Setting | Runtime behavior |
|---|---|
| `NUWORLD_ANIMPC=on` | Loads AMT. A file in the retail size range uses the compatibility updater. Larger lists use the dynamic update path. |
| `NUWORLD_ANIMPC=compare` | Loads retail ANM for play and compares AMT records that fit the retail table. This mode requires the retail file for a useful comparison. It does not exercise the dynamic path. |
| Unset or `off` | Uses the retail ANM path. |

A port with its own scene loader can call `NuAnimPCObjectsRead` with the
UTF-8 bytes, their length and a diagnostic filename, then release the returned
collection with `NuAnimPCObjectsFree`. The returned arena owns its objects,
nested lists and strings. Resolve special names and effect names against
the loaded scene and resource registries. The controller applies animation
controls, while the scene animator advances and samples the curve pose.
Run the effects in the simulation update, using the scene pose and the right
clock for each cue. AMT and OBT share some parser vocabulary. Keep their
time units and playback rules distinct.

## 5. Capacity and limitations

- The text reader does not impose the ANM record counts. More than 64
  objects or more than eight effects of either type on one object selects
  dynamic storage in the current host runtime. That path requires a resolved
  special and a valid switch index for each record.
- A file that fits those counts still uses the retail-compatible table.
  That table copies resource names into 16-byte fields, so use at most
  15 bytes for sound and particle names on this path. The dynamic path
  uses the authored resource names, which must still resolve in the game.
- AMT the text format can carry records that exceed what the binary writer
  or retail editor can represent. Retail ANM name fields allow up to 19
  bytes for the object name and 15 for effects, excluding the terminator.
  The original runtime capacities remain relevant to ANM export.
- Both AMT update paths use the position of the sound record being emitted.
  The compact AMT path explicitly selects the sound index. The original
  ANM playback path retains its retail behavior.

## 6. Verification

The PAL 1.03 census covers ten ANM files, eight at version 3 and two at
version 4, with 35 objects. The editor round-trip preserved their data.
The C and Python readers agreed on the tested input and eight rejection
cases. In the runtime comparison, fields matched across the ten files
when AMT was generated from the same revision bytes that the game loaded.

The earlier `TOONARMY` comparison matched 19 of 20 objects. The three
bounce values for `bigdogs1` were `-0.0097 0.0811 0.1200` in the older
raw file and `-0.000388 0 0` in the later file chosen by the port. The
12 changed bytes start at offset 948. Substituting those bytes produced
the SHA-256 from the PAL 2.01 manifest, and using the selected revision
gave 20 matches. The level scene does not resolve that special.

A DROID test with only AMT loaded two records with the option enabled.
The dynamic path loaded 65 records in a Wizards and Lizards test.
In DROID and TOONARMY, the first 900 frames matched even with an empty
AMT because the tested objects did not appear during that interval.
Verify activation, emitted effect requests, audio positioning and platform
bounce when the objects are in range. Identical images outside that range
do not establish effect parity.

The AMT integration fixture exercises contact with platform zero, cancellation
of a gated delay, one-shot and looping contacts, a delayed switch, and two
independently transformed sound positions in both table sizes. Run it on a
local PAL installation:

```powershell
python tests/amt_controls_fixture.py build/amt-controls-test
$env:NUWORLD_TEST_DATA = (Resolve-Path build/release/user/disc).Path
$env:NUWORLD_AMT_TEST_OVERLAY = (Resolve-Path build/amt-controls-test).Path
$env:NUWORLD_ANIMPC = 'on'
build/release/nuworld_test_edunits.exe edanim
```
