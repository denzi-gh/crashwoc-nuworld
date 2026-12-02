# OBT and OBP level object specification

OBT defines how an object in a NuWorld level moves, starts, stops and requests
effects. OBP stores the motion curves selected by OBT. Together they
replace the object-control role of the original WoC OBJ file, which is a game
format unrelated to Wavefront OBJ. A static object can use OBT alone.

The simulation owns the object's gameplay pose. Rendering, moving collision
and attached effects use that pose. Models, scene instances and the base pose
belong to the scene. The terrain system owns collision geometry, contact,
bounce and player transport. CSP can request an action through the game's
signals. Audio and particle playback remain services called by the controller.
See [AMT](anm-spec.md) for controls attached to existing scene animation.

## 1. Choose a loading mode

| Mode | Files | Binding and runtime |
|---|---|---|
| Authored content | `NAME.OBT` with `obj 2`, and `NAME.OBP` when a path is used | Names of the level scene's nodes and specials. The PC controller samples the paths and advances playback. |
| Imported retail content | `NAME.OBT` with `obj 1` and `NAME.OBP` when a path is used, alongside the source OBJ | One-based record numbers refer to the OBJ served by the selected VFS revision. The WoC controller is still responsible for timing, collision and effects. |

Use a common level stem, for example `LEVELS/A/MYLEVEL/MYLEVEL`. In a NuWorld
overlay, place the companion files under the matching game's `LEVELS/` path.
The overlay accepts OBT/OBP beside an existing GSC or OBJ. An authored OBT has priority when its files bind
successfully. `NUWORLD_OBJPC=off` disables the PC object paths.
`NUWORLD_OBJPC=on` also enables the imported retail bridge, which is opt-in.

The authored loader binds to the level's scene as the game loaded it: the PC
scene `NAME.GSP` ([GSP](gsp-spec.md)) when there is one, otherwise the disc's
GSC. Moving collision geometry comes from TER. An installation with only
static authored objects needs no OBP.

## 2. OBT text grammar

OBT uses the [NuCorePC text syntax](formats/README.md). Put one keyword and
its arguments on a line. Open a block with `{` and close it with `}` on its
own line. A semicolon starts a comment outside quoted strings. Use double
quotes for values with spaces. The reader rejects unknown keywords,
duplicate single-occurrence fields and invalid values. Syntax diagnostics
include the file and line. Record validation can identify the object number.

Start the file with `obj 1` or `obj 2`, then include zero or more `object`
blocks. The optional `source_hz` is 50 or 60 in authored mode, with a default
of 60. It sets the particle cadence. Imported mode requires `source_hz`
and uses it to convert between the revision's frames and seconds.

### Object fields

| Field | Argument and meaning |
|---|---|
| `scene` | Required scene ID. Imported files use `main`. |
| `instance` | Required for `obj 2`. The name of a node of the scene, or else of a special (paragraph 3). |
| `collision` | Optional `obj 2` name, as `instance`, of the node whose TER platform collides. Required for contact triggers. |
| `legacy_special`, `legacy_record` | Required for `obj 1`. The WoC special name and one-based record number in source order. |
| `origin` | Imported mode only. XYZ starting translation. Defaults to zero, and the converter writes the actual origin. Authored paths take their origin from OBP. An authored static object keeps its scene transform. |
| `motion` | Required. `static` or `path ID`. A path ID refers to the same-stem OBP. Direct GSP scene-curve selection is pending. |
| `trigger` | See the trigger table below. Defaults to `none`. |
| `switch` | Integer switch index, `0–127` in the current game. Omit it or use `-1` for no switch. |
| `distance` | Proximity threshold in scene units, default zero. The native controller measures the player's distance from the current instance translation. |
| `playback` | `once`, `loop`, `ping_pong once` or `ping_pong loop`. Default `once`. |
| `speed` | Positive finite multiplier, default 1. |
| `start_offset` | Starting time in path seconds, default zero. Negative offsets hold the start pose until path time reaches zero. |
| `delay`, `pause` | Nonnegative path seconds, default zero. Delay applies on activation. Pause holds the pose at the end of a leg. Path time advances at `speed` times simulation time. |
| `contact_hold`, `initial_contact_hold` | Nonnegative level seconds for the `terrain` gate, default zero. The initial value applies before the first contact. The regular value refreshes on contact. |
| `bounce` | Three floats in the order player gravity, tension, damping. Default `0 0 0`. Applies to a bound collision platform. |
| `particle`, `sound` | Repeatable blocks described below. |

### Triggers and playback

| Gate | Authored behavior |
|---|---|
| `none`, `play`, `play_loop` | Starts automatically. |
| `switch` | Starts when the switch becomes active and advances while it is active. |
| `proximity` | Starts and advances while the player is within `distance`. |
| `terrain` | Starts and advances while contact or the hold window keeps the gate open. |
| `switch_once`, `switch_loop` | Starts on an active switch and continues after the gate closes. |
| `proximity_once`, `proximity_loop` | Starts on entering range and continues after leaving it. |
| `terrain_once`, `terrain_loop` | Starts on platform contact and continues after contact ends. |

The authored controller uses `playback` to determine looping. Write
`playback loop` explicitly when you want a looping path, including with a
trigger whose name ends in `_loop`. A completed one-shot can restart after
a new rising gate. A gated path holds its current pose while the gate is
closed. `no_anim` is an AMT keyword and is invalid in OBT. Imported mode
follows the WoC switch, proximity and contact transitions, including its
revision-specific timing and switch resets.

### Effect blocks

| Block | Field | Value |
|---|---|---|
| Both | `name` | Required resource name, resolved by the game's audio or particle system. |
| Both | `pos` | Local XYZ offset, default `0 0 0`. The controller transforms it with the current instance pose. |
| `particle` | `rate` | Integer, default zero. Positive means a shot of that size on an emission tick. Negative means one shot every that many ticks in absolute value. Zero disables emission. Authored mode rejects the minimum signed 32-bit value. |
| `particle` | `only_moving` | Flag. Emit only during motion. |
| `particle` | `rot_y`, `rot_z` | Orientation in degrees, default zero. |
| `sound` | `at` or `every` | Specify exactly one. `at` names a time in seconds. `every` gives a positive interval in seconds. |
| `sound` | `clock` | `path` by default or `level`. Level time advances independently of path playback. Give a static object a level-clock sound. |
| `sound` | `direction` | `forward` by default or `both` for a path cue on a ping-pong motion. |

The authored scheduler detects crossed cues rather than comparing sample times
for equality. An interior `at` cue with `direction both` fires on each leg.
Endpoints are counted once at a reversal. The current scheduler requests each
qualifying sound cue at most once per simulation update. Very short intervals
or very fast loops can cross several cue times in a single update. The retail
bridge supports its narrower combinations of clocks and directions. The
importer emits combinations that match the original records.

Example of a lift that runs once forward and then returns:

```text
obj 2
object {
    scene main
    instance lift.platform
    collision lift.surface
    motion path lift.travel
    trigger terrain_once
    delay 0.25
    playback ping_pong once
    sound {
        name lift_stop
        at 1.5
        direction forward
        pos 0 0 0
    }
}
```

## 3. Binary format and binding

OBP uses the little-endian [NuCorePC container and
curve schema](formats/README.md). Reuse its header, section directory, schema,
string offsets and typed tables. The offsets below describe the layouts written
by the current tools. Readers use field names from `SCHM`.

| File and signature | Section / record | Fields |
|---|---|---|
| OBP, `OBJP` 1.1 | `META` / `meta` (8 bytes, one record) | `sample_hz:f32` at 0, `source_sha256:str` at 4 |
| OBP, `OBJP` 1.1 | `PATH` / `path` (20 bytes) | `id:str` at 0, `transform:ref` at 4, `origin:f32[3]` at 8 |
| OBP, `OBJP` 1.1 | `XFRM` and `CURV` | Standard NuCorePC transforms and channels/curves. Use a rigid transform with unit scale. |

OBP carries `META`, `SCHM` and `STRS` too.

An `obj 2` object names what it moves; it never uses an array index, so a
re-exported scene keeps its objects. `scene` must be `main`, the level's
scene. `instance` and `collision` resolve in this order:

1. A node of the scene with exactly that name (case-sensitive). In a PC
   scene these are the GSP `NODE` names. A GSC has no names of its own, but
   the GSP converter names node N `node%04d` after GSC instance N, so
   `node0012` resolves to instance 12 of a GSC as well and the same OBT works
   whether the level loads its GSP or its GSC. A node with that name but no
   object, or two nodes with it, invalidate the load.
2. Otherwise a special with that name, compared case-insensitively as the
   game compares specials. It must be unique and have an instance.

The collision name resolves the TER platform of that instance. Object placement uses the same
coordinate space as its bound geometry. Resolve every referenced ID before
changing the scene. Missing and ambiguous references, duplicate controllers
on one instance or collision, and an existing scene animation competing with
an authored path invalidate the authored load.

OBP path IDs are unique within the file. The `transform` is a reference into
the transform table in `XFRM`. Specify a finite positive `sample_hz`.
Curve times are one-based frames, so `frame = 1 + seconds * sample_hz` and
the duration is `(transform.length - 1) / sample_hz`. Authored moving paths
require a positive duration and the relative-translation layout from minor
version 1. Add `origin` after sampling translation. The authored controller
evaluates a rigid pose in floating point. The format has no WoC 8-waypoint
or 32-frame-block restriction. Time precision depends on the stored float
and the selected sampling rate.

`source_sha256` is the hexadecimal hash of the source OBJ bytes as served by
the VFS for the chosen revision. It is required by the imported bridge for
OBP. For authored paths, write the NuCorePC null string reference
`0xFFFFFFFF`. Regenerate imported OBP files that predate the hash.
The retail converter preserves Hermite keys and tangents and converts rotation
into the PC scene basis. It adds a second key at the last frame to preserve
WoC's terminal pose, which is sampled 0.01 frame early. The selector keeps
the preceding interpolation and uses the held pose at the endpoint.

## 4. Author and install a level

1. Find the names of the nodes or specials to move: `gsp_tool.py dump` in
   the editor lists a GSP's nodes and specials; in an authored scene, name
   the nodes yourself.
2. Write `NAME.OBT` with `obj 2` and refer to those names. Put any path in
   a JSON document and compile it to OBP with the command below.
3. Put the files beside the matching level in your overlay. Load the level
   and check for `objpc: loaded … native objects and … paths`. This confirms
   that the authored loader was selected. Verify contact and effects in a
   scene where the platform is reached and visible.

```text
python tools/obj_native.py author.json LEVEL_PATH
```

`LEVEL_PATH` is the output path without an extension. The tool writes
`LEVEL_PATH.OBP`; it refuses a document without paths, since static objects
need only the OBT. `sample_hz` defaults to 60
for OBP. `scene` defaults to `main` in JSON. Points must start at zero seconds
and increase strictly at OBP precision. `position` is relative to `origin`.
Optional `rotation` is XYZ in radians. Optional `slope` contains six
derivatives per second in translation XYZ and rotation XYZ order. Omitted
slopes are zero.

```json
{
  "paths": [
    {
      "id": "lift.travel",
      "origin": [10, 2, 0],
      "points": [
        {"at": 0, "position": [0, 0, 0]},
        {"at": 2, "position": [0, 3, 0]}
      ]
    }
  ]
}
```

For another checkout or port, bring over the [object text reader](../src/port/nuanimpc/objects.c),
[OBP reader](../src/port/nuanimpc/paths.c), NuCorePC and NuAnimPC libraries,
[native controller](../src/port/objpc_native.c),
[host integration patches](../port/patches/99-objpc-native/) and the overlay
registration in [VFS](../src/vfs/vfs.c). Include the
[compatibility bridge](../src/port/objpc.c) and its [hooks](../port/patches/99-objpc/)
if the checkout also needs `obj 1`. Hook level load after the scene and terrain
exist. Reset controller state on level reset. Deliver terrain contact to the
simulation update and let it publish one transform to rendering and physics.
Keep capture and rendering separate from controller advancement. Use the
build registration in [decomp.cmake](../cmake/decomp.cmake) and the project
[patch series](../port/patches/series.toml) to find the required units and
patch order.

The authored runtime allocates object and effect lists according to input.
The current terrain engine still has 128 platform slots, and the switch
registry has 128 entries. The imported bridge retains the WoC limits of
64 objects, eight sounds and eight particle entries per object, and the
retail resource-name fields. It binds by original ordinal and accepts a
moving record only with a compatible duration. It samples angles with
`NuMtxSetRotateXYZ` for retail parity, at 65,536 steps per turn. These are
runtime compatibility limits. OBP stores its curves as floats.

## 5. Convert retail data

```text
cmake --build build/release --target nuworld_obj_io
python tools/obj_convert.py --helper build/release/nuworld_obj_io.exe --data-dir build/release/user --revision late --out build/obj-late
```

Use a new output directory. `1.03` selects original PAL at 50 Hz and `late`
selects the port's 60 Hz revision. Use the [canonical VFS inputs](../src/vfs/canon_table.inc)
for the selected profile. The late profile changes eight OBJ source paths on
the PAL installation. The converter reads the selected bytes, writes the
same-stem companions and checks OBP matrices before publishing the output.
Add `--retail-check build/release/nuworld_test_edunits.exe` to compare
against WoC's actual sampler at half-frame intervals and around the end of a
path. The helper's `probe` command follows the retail sample schedule and
rejects transforms longer than 32 frames. The authored loader supports
longer paths, as exercised by the native fixture below. In the bridge, an
incompatible record falls back to retail behavior.

The [legacy reader](../tools/obj_legacy.py) decodes OBJ versions 11–13. The
original PAL 1.03 census covers 18 files, 373 records, 1,020 waypoints,
80 particle definitions and 76 sound definitions. The scene resolves 367
records. The remaining six records in `SNOW.OBJ` are retained in converted
text and left inactive. Several records may refer to a single WoC special.
Preserve separate records, timing and collision clones during import. Review
such records before naming them in authored content.

| Retail trigger values | Interpretation |
|---|---|
| 0 | Automatic playback, with stop and rearming determined by playback state and repetition. |
| 1–3 | Switch gate, one start, or continuous playback. Preserve applicable switch reset behavior. |
| 4–6 | Player proximity gate, one start, or continuous playback. Preserve the retail reference point. |
| 7–9 | Terrain contact with hold, one start with optional delay, or continuous playback. The retail source uses `PlatImpactInfo`. |

## 6. Verification and known limits

| Profile from the PAL installation | OBT files | Paths | Poses compared directly |
|---|---:|---:|---:|
| `1.03` | 18 | 305 | 3,233 |
| `late` | 18 | 301 | 3,199 |

The conversion comparison measured a maximum position error of about
`1.62e-5` game units and a maximum rotation matrix element error of about
`1.01e-4` against quantized retail angles. In five gameplay levels per
profile, compatibility sampling made the sampled rotation matrices match
and reduced the reported position discrepancy to at most `7.63e-6` units.
Across the full offline corpus, relative translation yielded 2,599 exact
position samples in PAL 1.03 and 2,564 in late. The maximum remaining float
difference in that comparison was about `1.53e-5` units. Full bit equality at
every sampled time would also require the original interpolation arithmetic.

The bridge applied all scene-resolved records in the two runs, 367 in PAL
1.03 and 361 in late. The terrain test checks that drawing and collision
share a matrix and that the moving platform carries a test body. Set
`NUWORLD_OBJPC_TEST_OVERLAY` and `NUWORLD_TEST_DATA` to run
`nuworld_test_edunits edobj`. For late, set `NUWORLD_OBJ_REFERENCE=late`
and use the matching overlay. For refresh testing, repeat with
`NUWORLD_OBJPC_TEST_REFRESH=60` and `144`. Simulation and effect traces were
identical across refresh rates for 120 ticks in 15 levels per profile,
including 600 particle and 450 sound requests in each test run.

The authored fixture tests 65 objects, reordered scene indices, terrain
contact on platform index zero, a shared terrain matrix, and a 12-key
path spanning 110 sample ticks at 50 Hz:

```powershell
python tests/obj_native_fixture.py build/obj-native-test
$env:NUWORLD_TEST_DATA = (Resolve-Path build/release/user/disc).Path
$env:NUWORLD_OBJPC_TEST_OVERLAY = (Resolve-Path build/obj-native-test).Path
$env:NUWORLD_OBJPC_TEST_NATIVE = '1'
build/release/nuworld_test_edunits.exe edobj
```

A separate run in Wizards and Lizards used an empty OBJ and exercised a new
2.2-second path with nine sound cues. Making that path move changed 25 of
60 captured frames compared with the same path held still.

### GPU and mixer comparison

Capture the same replay twice with the same overlay, revision, inputs and
resolution. Use `NUWORLD_OBJPC=off` and `on` respectively for imported
content. Each run directory should contain `png/`, `mix.pcm` and
`output.log`. Run with `--capture`, `--capture-dir` and `--capture-audio`.
The latter writes signed 16-bit little-endian stereo PCM at 48 kHz at the
mixer, before SDL output. The log records the OBJ sound resource, tick,
mixer sample position and active-controller flag.

The tested capture used `--hardware-speed off --aspect 4:3` and ticks
`30,60,90,120,180,240,300,360,420,480,540,600`. Use neutral input for
`--level castle` and `--pad-script auto` for `--level castle_c`.
The comparator measures decoded pixels and PCM with no alignment shift:

```text
python tools/obj_av_compare.py build/capture-retail build/capture-obp
```

| Level and profile | Different RGB pixels in 60 frames | Different audio samples | Matching OBJ sound requests |
|---|---:|---:|---:|
| The Gauntlet, PAL 1.03 | 0 | 0 across 838,953 stereo frames | 14 |
| The Gauntlet, late | 0 | 0 across 713,513 stereo frames | 13 |
| Wizards and Lizards, PAL 1.03 | 0 | 0 across 838,953 stereo frames | 70 |
| Wizards and Lizards, late | 0 | 0 across 713,513 stereo frames | 60 |

The measurements use OpenGL on an NVIDIA GeForce RTX 5060 Laptop GPU at
640 × 256. Earlier Wizards and Lizards captures varied on the first scanline
even in retail repeats, because the framebuffer retained state and the
capture only synchronized packets it saved. The capture now draws every
packet in order. The table includes the entire frame. For sound cues at
a retail reversal, the bridge now preserves the exact original float when
its exported text value is unchanged. The earlier round-trip error caused
two groups of five duplicate requests.

Positive controls changed 317,151 pixels when objects were displaced in The
Gauntlet and 26,646 channel samples when OBJ sounds were muted in Wizards
and Lizards. These results establish parity for the sampled replays. Before
activating authored mode across retail levels, test new imports and unresolved
records, timed cues in both directions, contact and transport, pause and
bounce, loop and one-shot rearming, and GPU/audio parity for additional
scenes and revisions.
