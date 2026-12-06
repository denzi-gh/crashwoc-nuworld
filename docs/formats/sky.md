# NAME_PC.SKY: sky and atmosphere

**Version 1 is implemented.** The game reads `NAME_PC.SKY`, draws its gradient
sky, sun disc and fog with native shaders, holds the level's LGT sun where the
profile says, and the irradiance baker accepts the same file. No profile ships
with the game: a level without a `NAME_PC.SKY` draws exactly what it drew
before, byte for byte. This document is the format's contract; what is done,
measured and still open is under [Status](#status).

`LEVELS/A/WESTERN/WESTERN_PC.SKY` describes the appearance of the sky and
atmosphere. [LGT](lgt.md) owns lights, shadow settings and exposure;
[GSP](../gsp-spec.md) owns scene geometry and baked irradiance. SKY owns neither
another scene container nor another light table. Its first sky model is
stylized: a gradient and a sun disc. Physical atmosphere, volumetric clouds,
dynamic irradiance baking and a new weather simulation are outside version 1.

## Existing behaviour to preserve

| Source | Current behaviour | Consequence for SKY |
|---|---|---|
| `decomp/include/game/gametypes.h`, `ldata_s`; `decomp/src/game/game.c`, `LData` | Per-level far clip, fog near/far, fog RGBA and haze RGBA | Import semantic values, not the table's memory layout |
| `decomp/src/game/main.c`, `NuLightFog` call | Fog is submitted each frame; level 2 also has a vehicle-dependent override | Capture the submitted values, not just the initial level table |
| `decomp/src/game/deb3.c`, `JonExtraDraw` | Gameplay changes fog colour/range/opacity and haze, including the final boss and explosions | Converted profiles must follow live game values |
| `src/gfx/nulight.c`, `NuLightFogDraw` | Depth CLUT, optional fog blur, screen haze and candle masks | Replace by native depth/fog and distortion passes; see [surfaces](../render-surfaces.md) |
| `src/port/cloudscn.c`, `nw_cloudscn_scene`, `nw_cloudscn_storm` | Named intro cloud cards, sunny/stormy domes and cutscene-driven storm progression | Keep this adapter until it has its own measured replacement |
| `src/gfx/cloudvol.c`, `nw_cloudvol_sky` | Procedural island sky and volumetric clouds, with parameters embedded in the code | Reusable technique, not an existing general SKY file reader |
| `src/port/opening/opening.c`; `assets/shaders/sky.frag.glsl` | The opening's separate clock, space sky and planet effects | A level profile must not overwrite opening state or its `sky.seconds` signal |
| `src/port/lightpc_eval.c`, `evaluate`, `world_lights`, `nw_lightpc_world` | LGT supplies the global sun independently to object lights, world lights and shadows | Resolve one effective sun before all three consumers |

The current sky mesh flag in GSP is useful semantic data. It is not a licence
to hide every distant object. Existing island cloud tags and the opening's
`NwSky` packet are specialized systems, not interchangeable with a level sky.

## File discovery and failure

- Form the name from the level stem used by `LoadLights`/`LevelFileName`, adding
  `_PC.SKY`. Use the VFS, including its case handling and overlay priority.
- A SKY profile may accompany a playable level even when the original disc has
  no `.SKY`: no such legacy file exists. Add a dedicated VFS overlay rule for
  this suffix under a known level stem; do not make arbitrary new file paths
  globally acceptable. Keep the existing LGT/GSP validation rules.
- No file, `NUWORLD_SKYPC=off`, an unsupported version or any invalid field:
  retain the existing sky, fog and haze together. Log invalid files with path,
  line and reason. Never apply half a profile or hide geometry before binding
  and validation have succeeded.
- `NUWORLD_SKYPC=on` tries the profile; it does not invent a procedural sky for
  every level. `[video] pc_sky` (debug menu, "Level sky") defaults to on for
  profiles that exist. The environment variable overrides that setting.
- The profile is read once the level's lights and scenes are loaded, at the
  level's first fog submission: the references it binds (the LGT sun, the PC
  scene) exist by then. The first frame a level draws may therefore still show
  the game's own fog.
- Parse into owned temporary storage, bind references, then publish an
  immutable profile. Level unload/reset releases it and clears its packet
  state. No stale sky, sun override or fog survives a level change.

Use the [shared text syntax](README.md#text-files): one statement per line,
braces on block lines, quoted names and `;` comments. `sky 1` is required once;
keywords are case-sensitive. Unknown words, duplicate scalar words, duplicate
blocks, extra arguments, missing closing braces and non-finite numbers are
errors. No includes, expressions, executable scripts or binary companion.

## Example

```text
sky 1
background {
    model gradient
    zenith 0.12 0.32 0.70
    horizon 0.65 0.76 0.90
    ground 0.18 0.12 0.08
    power 0.6
}
sun {
    light "sun"
    azimuth 140
    elevation 35
    diameter 0.8
    glow 0.15
    strength 1
    tint 1 1 1
}
fog {
    source file
    model cosine
    near 3
    far 16
    colour 0.32 0.20 0
    opacity 0.5
}
bake {
    scale 1
    sun off
}
drive {
    target "sun.elevation"
    signal "weather.sun_height"
    interpolation smooth
    key 0 -8
    key 1 55
}
```

The example assumes an LGT global directional light named `sun` and an existing
producer of `weather.sun_height`. It does not create either. A converted level
that only replaces fog needs no background or sun block:

```text
sky 1
fog {
    source game
    affect_sky on
}
```

This is what `tools/sky_convert.py DISC OUT` writes beside every level's
lights. `affect_sky on` belongs in a converted profile: the game's own fog
covers the pixels nothing was drawn on, at the far plane's depth.

## Vocabulary and defaults

All blocks are optional. An absent component preserves its existing behaviour.
A block occurs at most once except `drive`, which repeats. Defaults below apply
inside a present block. All distances use game units, Y is up, time is in
simulation seconds, and all angles in this format are **degrees**, explicitly
matching LGT's cone vocabulary rather than binary animation angles.

RGB words are display-referred values in 0–1, decoded once with gamma 2.2 for
linear lighting. Scalars such as strength, density and alpha are never gamma
decoded. No GS colour doubling or alpha/128 rule is part of the SKY contract.

### `background`

| Word | Values / default | Meaning |
|---|---|---|
| `model` | `scene` (default), `gradient` | Keep scene skies, or replace explicitly sky-flagged GSP nodes |
| `zenith` | RGB, required for `gradient` | Upper sky |
| `horizon` | RGB, required for `gradient` | Sky at elevation zero |
| `ground` | RGB, required for `gradient` | Lower hemisphere, also available to the baker |
| `power` | >0 to 8, default 1 | Shape of both gradient halves |

Gradient words with `model scene` are errors. With normalized world ray `d`,
let `u = abs(d.y)^power`. The sky is `mix(horizon, zenith, u)` above the
horizon and `mix(horizon, ground, u)` below, in linear space. It ignores camera
translation. Draw at background depth without writing depth; respect the
current view, viewport and aspect ratio. It must appear in clear-depth gaps,
not over opaque foreground geometry.

`gradient` requires a GSP scene. The bridge records the GSP node's SKY semantic
on the draw; the renderer omits those nodes only after the profile is active.
Keep their game instances, animation and named references alive. Leave
non-sky mountains, clouds, cards and scenery alone; the author must identify
sky artwork to remove through its GSP node flags. A legacy GSC alone supports
fog-only profiles; reject a request to replace its background atomically.

### `sun`

| Word | Values / default | Meaning |
|---|---|---|
| `light` | required quoted name | Exact name of the LGT global directional light |
| `azimuth` | finite degrees, default from LGT | Rotation from +Z towards +X |
| `elevation` | −90 to 90, default from LGT | Angle above the horizon |
| `diameter` | >0 to 20, default 0.53 degrees | Full angular diameter of the visible disc |
| `glow` | 0–1, default 0 | Visual halo strength |
| `strength` | 0–64, default 1 | Multiplier of the bound light's live intensity |
| `tint` | RGB, default 1 1 1 | Linear-decoded multiplier of its colour |

The binding requires active PC lighting and a loaded PC LGT file with that
global light. A wrong name or wrong scope/type is a profile error. The visible
disc requires `background model gradient`; it is not also drawn over a painted
scene sun. A `sun` block without `gradient` is rejected in version 1.

An omitted angle derives from the authored LGT direction; the two angles can
be overridden independently. With radians `a`, `e` converted from degrees:

```text
direction_towards_sun = (cos(e) sin(a), sin(e), cos(e) cos(a))
```

Resolve the original LGT animation/signal factor, SKY strength/tint, and LGT
`sun_scale` exactly once. Do not rewrite the loaded LGT array. Supply the same
effective direction/colour to object evaluation, `NwPcWorld`, water glints,
the visual disc, and sun shadow maps. Explicit LGT `shadow_dir` remains an
author override; otherwise shadows follow the effective sun. Local lights
and zones do not change. At elevation ≤0 the disc, direct sun and its shadows
are disabled; above zero their authored strength applies. Dawn fading is an
explicit drive, not an undocumented second attenuation curve.

The disc is a uniform circular emitter with linear colour equal to the bound
sun's effective colour. Outside it, the halo is that colour multiplied by
`glow * (1 - smoothstep(radius, 4 * radius, angular_distance))`, where radius
is half the angular diameter. Use angular pixel derivatives to antialias the
disc edge. Its size, intensity and direction have one source of truth.

### `fog`

| Word | Values / default | Meaning |
|---|---|---|
| `source` | `game` (default), `file` | Current submitted gameplay fog, or authored values |
| `model` | `off`, `cosine` (default), `exponential` | Native fog equation |
| `near`, `far` | required for file/cosine; 0 < near < far | View-space depth range |
| `colour` | RGB, required for file fog except `off` | Fog colour |
| `opacity` | 0–1, default 1 | Maximum opacity |
| `density` | >0, required only for file/exponential | Extinction per game unit |
| `affect_sky` | `on`, `off` (default) | Fog clear-depth pixels using the current view's far clip |

`source game` permits only `model off|cosine`; range/colour/opacity/density
words are errors. The bridge publishes the actual `NuLightFog` arguments
before applying user options: colour channels /255, opacity clamped to 0–1
from the game alpha /128, and near/far in game units. This includes the
level-2 override and changes from `JonExtraDraw`. `far <= near` disables fog,
as the current renderer does. It is a valid runtime state, not a division by
zero. File values still have to pass the strict range check.

The published `game.fog.opacity` is that plain alpha /128. The opacity a
`source game` fog is *drawn* with is the one the game's own blend reaches,
which is a little lower: the game halves its alpha to seven bits and its ramp
tops at 255/256, so the drawn opacity is `floor(alpha / 2) * 255 / 16384`
(alpha 64 gives 0.498, not 0.5). Measured against the game's pass this is the
difference between a fog within ±2/255 everywhere and one visibly denser. A
`source file` fog draws exactly the opacity it writes.

A `source game` fog (and the game's own fog in a level without a profile)
also keeps, on an 8-bit frame, what the game's blend does to the amount: it
is held in the game's steps, and the fraction of what the blend lays is
dropped, as the game drops it. With the cosine `c = 0.5 * (1 - cos(pi * q))`
of the formula below:

```text
ramp  = floor(128 * c)                           0..128
byte  = floor(ramp * 510 / 256)                  0..255, 255 only from far on
steps = floor(floor(alpha / 2) * byte / 128)     in 128ths
pixel = C + floor((fog_colour - C) * steps / 128)
```

so a fog of the least opacity lays nothing before its curve's half and a
128th of the difference past it, with its fraction dropped, where a
continuous blend lays up to four levels. The steps are amounts, not depth
bytes: the depth stays continuous, and the game's own steps of depth are not
reproduced (they lay a little more fog far away; see the measurements in the
[surface document](../render-surfaces.md#measured)). With HDR the same fog is
the continuous cosine. `NuSkyPCGameFogAlpha` in `src/port/skypc/eval.c` is
this rule. The drop of the fraction is done by taking half a level off the
fog's colour before a rounding blend, which is exact on a GPU that blends in
floats, wherever the fog has half a level to give; a channel the fog's
colour has nothing in is rounded (a level above the game's at most, half a
level on average), and a GPU that blends an 8-bit target in bytes stands a
level off here and there.

For cosine fog at positive camera-space depth `z`:

```text
q = clamp((z - near) / (far - near), 0, 1)
A = opacity * 0.5 * (1 - cos(pi * q))
```

For exponential fog, use world distance `r` from the camera:
`A = opacity * (1 - exp(-density * r))`. User fog strength multiplies `A` by
`[video] fog / 100` once, after the profile. Follow the existing skyless-level
policy in `nw_settings_level_fog`; do not silently apply it to new levels.
Fog is `C * (1 - A) + fog_colour * A`, in the scene's linear colour space when
HDR is enabled, and in the current display space for the LDR parity profile.

This is continuous PC depth math. It does not encode depth bytes, shifts,
palettes or CLUT indices. The differences left against the game's own pass
are measured in the [surface document](../render-surfaces.md#measured).

Opaque scene fog uses resolved depth: one pass over the frame. Blended draws
take the same fog by their own depth, each in its own fragment, with the
pass placed where the scene's blended draws begin, so nothing is fogged
twice and nothing near the camera takes the fog of what is far behind it.
Glass and water, which read a copy of the frame that already has its fog,
take that fog off the copy at their own depth before they use it and are
then fogged once, whole. The rules by blend, the order of the frame and the
player's switch (`[video] pc_fog_layers`; off, one pass over everything in
the game's order, as the game does) are in the
[surface document](../render-surfaces.md#fog-on-blended-draws).

The same pass draws the game's own fog when a level has no profile, and the
two rules of a level that clears its fog (`NuLightFogClear`), under
`[video] pc_effects`.

## Signals and animation

A `drive` has exactly one `target`, one `signal`, optional `interpolation`
(`linear`, `smooth`, `step`; default linear) and at least two `key` lines.
Keys are `input value`, except RGB targets, whose keys are `input r g b`.
Inputs must be finite and strictly increasing. Hold endpoint values outside
the key range. Smooth uses `u*u*(3-2*u)` within each segment; step holds its
left key until the next input. Each target has at most one drive. Drives
replace a value for the frame, never accumulate onto the previous frame.
Decode RGB key values to linear space before interpolating, as with static
colours; do not decode the interpolated result again.

Targets are `background.zenith`, `.horizon`, `.ground`, `.power`;
`sun.azimuth`, `.elevation`, `.strength`, `.tint`; and file-fog `fog.near`,
`.far`, `.colour`, `.opacity`, `.density`. The component and relevant model
must be present. Both all keys and the evaluated result must meet that
field's constraints. If the driven `fog.near` and `fog.far` of a cosine fog cross, both take the
file's own values for that frame (the fog's driven colour and opacity still
apply) and one diagnostic is issued, rather than producing NaNs.
Angles interpolate numerically: use 350→370 to cross zero, not 350→10.

Resolve signals using `nw_signal_find`, never `nw_signal`. Missing/non-finite
signals retain the static value and warn once per binding; retry resolution
when a signal producer becomes available. SKY never invents weather/time
signals or writes to someone else's signal. Bind game-owned telemetry once:

| Proposed signal | Unit / source |
|---|---|
| `game.fog.near`, `game.fog.far` | actual submitted view-depth range |
| `game.fog.r`, `.g`, `.b`, `.opacity` | normalized submitted colour/opacity |
| `game.haze.r`, `.g`, `.b`, `.opacity` | normalized submitted haze parameters |

The bridge owns their storage and updates it at every gameplay fog
submission. A profile's drives are evaluated once per simulation step, before
that step's submission, so a drive that reads `game.fog.*` sees the previous
step's values. Existing ATS tracks can produce other inputs. A day cycle or a storm is an authored signal
sequence; version 1 has no implicit real-world clock, random lightning or
automatic rain/snow spawning. PTL owns precipitation effects and game logic
owns their signals.

Evaluate at simulation time, freeze with the paused simulation, and include
the resolved state in the immutable render packet. The renderer never reads
mutable game globals. Interpolated redraws can interpolate snapshots without
advancing simulation or changing shadow/sky directions independently. Clear
state at cuts and level changes; do not claim or reset opening `sky.seconds`.

## Irradiance bake integration

`nuworld_irrv_bake --sky-file NAME_PC.SKY` shares the pure C parser and
background evaluation of the runtime. `--sky r g b` remains for explicit
uniform light; using both is refused. No option retains the existing uniform
0.5 behaviour. The tool never searches beside a GSP for a profile: an
existing bake command keeps its output.

```text
nuworld_irrv_bake <scene.GSP> -o <scene.irrv> --sky-file NAME_PC.SKY
                  [--signal name value]... [--threads n] [--cell c] [--rays n] [--max-probes n]
```

The SKY `bake` block permits `scale` (0–64, default 1) and `sun on|off`
(default off). It requires a gradient background. A bake evaluates static
values; a profile with drives requires explicit `--signal name value` for
each referenced signal. No dependency on an interactive ATS player or the
current machine's wall clock. A drive whose signal is not given, and a
`--signal` no drive reads, are errors. With `sun on` the tool reads the
`NAME_PC.LGT` beside the profile (same stem) and takes its global directional
light, which must carry the name the profile's `sun` block gives; failure is
an error, never a silent grey sky. The sun's colour is the light's colour ×
intensity × the level's `sun_scale` × the profile's strength and tint, its
direction the light's unless the profile gives an angle, as in the game. A
sun at elevation ≤0 adds nothing.

A ray that misses samples the gradient in its world direction, in linear
space for authored scenes. Apply `bake.scale` once. The existing converted
light-unit convention remains a distinct parity path; conversion between
display/linear values must match `NuIrrvBakeBegin` and `pcvolume.glsl`, with
tests to catch a double decode. Adding a SKY file changes neither GSP 1.0's
IRRV/IRRP records nor its header version; a bake that keeps its responses to
the sky (below) adds two optional blocks after them, which a reader that does
not know them skips.

Direct sun already lights at runtime. The default bake excludes its disc
and halo, preventing unshadowed baked direct sun from leaking through walls
or doubling the live sun. `sun on` explicitly includes it in the static
environment and is appropriate only when the author accepts that energy
remaining baked. A small disc requires deterministic importance sampling of
its solid angle; do not rely on a handful of uniform rays finding it. The
bake gives the sun rays of its own, 128 per probe: half spread evenly over
the disc, half over the halo's ring out to four radii, each weighted by the
solid angle it stands for and each blocked by the scene's geometry. They are
the same for every probe, so the bytes do not depend on the thread count
(`--threads`).

### Indirect light that follows the profile

The gradient is a sum of three colours, each with a weight that depends only
on the ray's direction and on `power`; the sun's disc and halo are a fourth
colour with a weight of its own. A bake is therefore linear in those four
colours, and can keep what each gave every probe: the volume's **responses**
([`IRRM`/`IRRR`](../gsp-spec.md#indirect-light-that-follows-the-sky-irrm-and-irrr)).
In game the probes are weighed again for the colours the profile shows now,
so a drive on the gradient or on the sun's strength, tint or elevation moves
the indirect light with it.

```text
nuworld_irrv_bake <scene.GSP> -o <scene.irrv> --sky-file NAME_PC.SKY [--responses | --no-responses]
```

- The tool keeps the responses by itself when a drive of the profile targets
  `background.zenith`, `background.horizon` or `background.ground`, or, with
  `bake { sun on }` and the sun above the horizon at the bake's moment,
  `sun.strength`, `sun.tint` or `sun.elevation`.
  `--responses` keeps them for any profile, `--no-responses` for none.
- A sun under the horizon at the bake's moment has no part in the volume,
  with any switch: its response is zero, and a sunrise driven later does not
  reach the indirect light. Bake at a moment when the sun is up.
- The `--signal` values still choose the moment the volume itself is baked
  at: what the level shows when no profile applies, and the point the game
  counts the sky's changes from. Its bytes do not depend on the responses.
- The tool says what the responses will not follow. A drive that turns the
  sun (`sun.azimuth`, `sun.elevation`) leaves the sun's part of the indirect
  light where this bake has it: it is scaled by the sun's colour and goes
  when the sun sets, but does not move. A drive on `background.power` keeps
  the gradient's shape as baked. The sun's `diameter` and `glow` take no
  drive, so they are always the bake's.
- `bake.scale` is applied to the live colours as it was to the baked ones.
  The sun's live colour is the level's sun as it lights that frame; without
  `sun on` the sun has no part in the volume, baked or live.

A profile that is refused, switched off (`NUWORLD_SKYPC=off`) or without a
gradient gives the game no colours, and the volume stays its baked moment.
Higher SH order, alpha-cutout ray tests, adaptive probes and responses for
more than one sun direction are later improvements, to be driven by
demonstrated artifacts.

Transparent glass/water generally should not be opaque blockers; cutout
leaves/fences can require alpha-aware blocking. The current baker's blanket
opaque-only rule is an approximation, not a physical guarantee. Mean texture
colour and first-order SH deliberately trade detail for cost. `--max-probes`
already allows denser grids (about 32 bytes/probe on GPU and 64 bytes/probe
for the stored coefficients, before working memory).

## Implementation and acceptance

| Step | Work | Pass condition | State |
|---|---|---|---|
| 1 | `src/port/skypc/`: pure parser, profile, scalar/RGB drives and directional environment evaluation | Accepted/rejected syntax, finite/range rules, endpoint interpolation, missing signals, frozen time and repeatability tested without GL | Done (`skypc` test) |
| 2 | One game bridge, VFS suffix rule, lifetime and submitted fog telemetry | Unknown files keep the existing image byte-identical; malformed profiles fall back atomically; transitions release state | Done |
| 3 | One effective LGT sun resolver consumed by object/world/shadow/water code | Controlled angles agree across disc, shading and shadows; no local-light mutation or accumulation; explicit shadow direction honoured | Done |
| 4 | Native background packet/shader with explicit GSP SKY-node handling | No background over geometry, no doubled painted sun, correct wide/MSAA/interpolated/cut views and opening isolation | Done; MSAA, scaled, cut and opening views not captured |
| 5 | Native fog and transparency integration from the [surface document](../render-surfaces.md) | Fog on/off, live boss/vehicle/explosion changes, foreground transparent particles and clear-depth gaps verified | Done: the pass, fog on blended draws, the cleared fog. Measured there; live changes and particles in the foreground not each captured |
| 6 | Baker `--sky-file`, explicit signal snapshots and diagnostics | Same input gives identical bytes at any thread count; gradient orientation/colour-space tests; indirect + direct sun not counted twice | Done (`irrvbake` test) |
| 6b | Responses: the bake kept apart by colour, weighed again in game | A bake weighed to another sky equals a bake under it; the GPU pass equals the formula; no pass under the bake's own sky; scenes without responses pixel-identical | Done (`irrvbake`, `pcvolume-gl`, in-game captures; numbers in the [lights document](lgt.md#verification-and-remaining-uncertainty)). A continuously driven sky not captured in game |
| 7 | Export/conversion and performance coverage | Every level with active fog tested; deterministic captures on one GPU; Intel GPU timings before enabling any new default | Done; no new default enabled |

Compare converted content using `tools/image_parity.py`: native ±2/255,
the explicitly accepted brighter-only allowance up to 6 where applicable,
and the documented perceptual rule. Keep regressions against the same PC
build bit-identical when SKY is absent/off. Include positive controls that
demonstrate the capture would detect a wrong sun, fog colour, range or
missing sky. Enhanced looks are explicit options with separate references.

## Status

### What exists

| Part | Where |
|---|---|
| Reader, drives, formulas (pure C) | `src/port/skypc/file.c`, `eval.c`; the sun as a lights file gives it, for tools: `lgtsun.c` |
| Game bridge: file lookup, lifetime, signals, the sun's hold | `src/port/skypc.c` |
| The level's one sun | `nw_lightpc_sun`, `nw_lightpc_sun_hold` in `src/port/lightpc.c`; read by `lightpc_eval.c` for object lights, world lights (and through them water glints) and shadow maps |
| Sky and fog passes | `src/gfx/pcsky.c`, `assets/shaders/pcsky.vert.glsl`, `pcsky.frag.glsl`, `pcfog.frag.glsl` |
| Overlay admission | a `NAME_PC.SKY` beside a level's `NAME.LGT` or `NAME.GSC` (`src/vfs/vfs.c`) |
| Bake | `nuworld_irrv_bake --sky-file`, `--signal`, `--threads`, `--responses`/`--no-responses`; the weights of the four colours: `NuSkyPCBackgroundWeights`, `NuSkyPCSunWeights` in `eval.c` |
| Live colours for the volume | `nw_skypc_volume` in `src/port/skypc.c`; weighed in `src/gfx/pcvolume.c` |
| Conversion | `tools/sky_convert.py DISC OUT`: the fog-only profile for every level with lights |
| Tests | `skypc` (reader, formulas, the sun from a lights file), `pcsky-gl` (both passes against the formulas, on the GPU), `irrvbake` (directional sky, sampled sun, occlusion, responses), `pcvolume-gl` (the weighing on the GPU), and the lights' retail suite (`nuworld_test_edunits edlgt`: the one sun under a hold, the bridge's signals, fallbacks and level changes) |

### Behaviour worth knowing

- A profile is taken whole or not at all. A gradient background in a level
  without a PC scene, a sun whose name is not the level's global directional
  light, or a sun without a loaded `NAME_PC.LGT` refuse the whole file, its
  fog block included. A profile that holds the sun applies nothing while the
  player's lights are not the PC's.
- The gradient is drawn where the scene's first sky-flagged node would have
  been drawn, once per view, behind everything; the sky-flagged nodes'
  meshes are then not drawn. A scene with no sky-flagged node shows no
  gradient. The converted scenes flag none today, so a gradient needs a
  scene whose author marked its sky.
- With `[video] pc_effects` (the default) every level's fog is the native
  pass, with a profile or without: without one it draws the values the game
  submits. The blur under the fog, the haze and the glows are native passes
  too ([surface document](../render-surfaces.md)). With `pc_effects` off the
  game's own passes draw all of them, and a profile's fog block alone (not on
  a level that clears its fog) is
  drawn natively, as measured below.
- A level that clears its fog (`NuLightFogClear`; the game sets it on one,
  SEASHELL) has its clear in the native pass when the fog is the game's own
  cosine ramp. A profile that writes another curve for such a level draws
  that curve as written, without the clear.
- `[video] fog` scales the native fog's opacity as it scaled the game's.

### Measured

The figures of this section were taken with the game's own passes for
everything but the profile's fog (`pc_effects` off, the only route when they
were measured). The native route's own figures are in the
[surface document](../render-surfaces.md#measured).

Without a profile, and with `NUWORLD_SKYPC=off`, captures of the same build
are byte-identical to a build without the SKY code (four levels, with the
game's lights and with PC lights and HDR, 120 frames).

Converted fog (`tools/sky_convert.py`) against the game's own pass, the same
build and GPU, frames 200 and 500 of each of the 27 levels whose table has
active fog, `--brighter 6 --mean-brighter 1.0`. Captures are deterministic:
a repeated run is byte-identical.

| Level | Max difference /255 | Largest channel mean | Pixels past ±2 | Eye rule, max ΔE | Verdict |
|---|---|---|---|---|---|
| cold_a | 2 | +0.01 | 0.00% | 0.73 | within tolerance |
| volcano | 2 | +0.68 | 0.00% | 1.30 | within tolerance |
| water_r/water | 5 | +0.66 | 0.27% | 2.06 | depth bands |
| west_a | 5 | +0.09 | 0.12% | 2.57 | depth bands |
| earth_r/earth | 2 | +0.35 | 0.00% | 0.98 | within tolerance |
| avalanch | 4 | +0.09 | 0.07% | 1.02 | depth bands |
| coral_c/coral | 2 | +0.40 | 0.00% | 0.99 | within tolerance |
| snow_m/snow | 4 | +0.30 | 0.61% | 1.03 | within tolerance |
| jungle_r/jungle | 7 | +0.37 | 1.34% | 1.92 | depth bands |
| snow_b | 3 | +0.35 | 0.03% | 0.97 | within tolerance |
| castle | 2 | +0.02 | 0.00% | 0.92 | within tolerance |
| jungle_a | 4 | +0.08 | 0.03% | 1.19 | depth bands |
| garden | 2 | +0.20 | 0.00% | 1.06 | within tolerance |
| farm | 5 | +0.20 | 0.05% | 1.84 | depth bands |
| tsunami/toonarmy | 4 | +0.51 | 0.04% | 1.33 | depth bands |
| fire_r | 5 | +0.50 | 0.13% | 1.36 | depth bands |
| castle_a | 1 | +0.00 | 0.00% | 0.45 | within tolerance |
| castle_c | 2 | +0.35 | 0.00% | 0.92 | within tolerance |
| fire_fly | 3 | +0.19 | 0.05% | 1.65 | within tolerance |
| western | 2 | +0.28 | 0.00% | 1.18 | within tolerance |
| earth_b | 3 | +0.37 | 0.00% | 1.15 | depth bands |
| fire_b | 3 | +0.24 | 0.00% | 1.19 | depth bands |
| water_b | 4 | +0.58 | 0.00% | 1.18 | depth bands |
| space_b | 0 | 0 | 0 | 0 | identical |
| weath_r/weather | 2 | +0.63 | 0.00% | 1.24 | within tolerance |
| space_r | 1 | +0.26 | 0.00% | 1.34 | within tolerance |
| seashell | 0 | 0 | 0 | 0 | identical |

Sixteen levels are within ±2/255 everywhere or identical. The other eleven
differ past that only along the depth steps of the game's pass. The game
looks its fog up in a table of at most 256 steps that are even in the depth
buffer's own units, which are coarse in view depth towards the far end of
the fog; the native pass computes the same ramp continuously. Where a bright
surface meets a dark fog (or the reverse) at such a step, the two differ by
up to 7/255, on at most 1.3 % of a frame, and the difference shows as the
game's bands across the ground (JUNGLE). Levels marked identical draw no
fog natively in those frames: SEASHELL keeps the game's pass, and SPACE_B's
gameplay holds the fog's opacity at 0 outside one phase of its boss, which
those frames do not reach. The live changes gameplay makes to the fog
(bosses, the vehicle override, explosions) reach the native pass through
the same submitted values; they are covered by the bridge's unit test, not
by a capture of each. The mean is slightly
brighter throughout, as with the other native passes: the game's blend
truncates twice. On the integrated GPU the same comparison gives the same
figures (VOLCANO max 2, JUNGLE max 6).

With PC lights and HDR, where both passes blend in linear light, three
levels compared the same way differ by at most 5/255 on at most 0.25 % of a
frame.

Positive controls: a profile on FARM with a gradient and a sun at four
azimuths changes the objects' shading with the sun's direction and replaces
the painted sky only behind geometry, at 4:3 and at 16:9; the disc shows
where the sun is in view; a sun under the horizon lights nothing and casts
nothing (unit test). On VOLCANO a `source file` fog written with the game's
own numbers is byte-identical to `source game`; the same fog with a doubled
range differs on 40 % of the frame (max 34/255), `affect_sky off` on the
3.5 % that is sky, and a profile with a word its fog source forbids leaves
the image byte-identical to `NUWORLD_SKYPC=off`.

Cost on the integrated GPU (Intel), each pass drawn 200 times between two
waits for the GPU (`nuworld_test_pcsky_gl --bench`):

| Size | Sky with sun | Cosine fog | Exponential fog |
|---|---|---|---|
| 640×256 | 0.04 ms | 0.01–0.03 ms | 0.02–0.03 ms |
| 1280×512 | 0.12–0.13 ms | 0.05–0.09 ms | 0.06–0.09 ms |
| 3204×512 | 0.29–0.31 ms | 0.11–0.19 ms | 0.14–0.19 ms |
| 1920×1080 | 0.37–0.39 ms | 0.14–0.25 ms | 0.18–0.25 ms |

(The lower figure is an 8-bit target, the higher a floating-point one.)
Whole runs of 3000 frames on that GPU at the capture size, the game's fog
and the native one interleaved three times: VOLCANO 18.6 s against 18.6 s,
JUNGLE 22.7 s against 23.2 s, inside the 0.8 s spread between equal runs.
Captures have one size, so the whole-frame cost at the player's own
resolution is not measured.

### Review of 2026-12-06

The reader, the formulas, the game bridge, both passes and the volume's
weighing were read through independently and the reader was run against
400,000 mutated texts under sanitizers; the method, the defects fixed and
what stays open are in the [lights document](lgt.md#review-of-2026-12-06).
For the sky itself:

- The reader and the formulas came out clean: every malformed text was
  refused, and every profile taken gave finite values inside their ranges
  whatever its signals said.
- Fixed: the bake of a very small sun (the disc test by cosine), the
  volume's weighing under a wireframe view, after a volume's return and on
  redrawn frames, the bake tool's unchecked numbers.
- Corrected in this document, the code being right: a crossed fog range
  restores `near` and `far` only; a sun under the horizon at the bake has no
  response; what a level without a profile draws.
- Fixed as well: a profile's drives were keyed on the clock's vblank count,
  which can advance inside a game step, so the values held for the sun could
  be replaced between the objects' shading, the shadows and the disc of one
  frame. The count is now read once a step.

### Open

- Fog on blended draws by their own depth is implemented and on by default;
  what it leaves out (clouds, debris, a gem's held draws, the enhanced
  water's screen-space reflections) is listed in the surface document.
- Converted profiles are not installed. With `[video] pc_effects` on (the
  default) a level without one already has its fog drawn by the native pass,
  from the values the game submits; a `NAME_PC.SKY` is needed only to write
  another fog, a gradient or a sun. With `pc_effects` off the native fog
  needs the profile, and making that the default is a decision about the
  bands above.
- The fog pass was captured at twice the scale with 4× MSAA on three
  levels ([surface document](../render-surfaces.md#other-sizes)); the
  background pass was not, and neither was seen in a cutscene or the
  opening; the passes take the view's own matrices and a copy of the
  target's depth at its own size. Drives, the exponential model and a sun
  that moves while playing (its shadows' cost and stability) are covered by
  unit tests and one capture, not by play.
- An interpolated redraw between two simulation steps shows one step's sky
  and fog values, not a blend of the two.
- `[video] fog` below 100: on an 8-bit frame the game's own fog rounds its
  scaled seven-bit alpha down, as the game does; with HDR, and for a
  profile's own fog, the opacity scales continuously. Only 100 was compared
  in captures.
- An exponential or profile-written fog on a level that clears its fog is
  drawn without the clear.
