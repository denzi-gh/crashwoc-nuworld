# Native render surfaces: state and measurements

What a frame is drawn into and read back from on the PC, and the screen
effects that need it: fog, the blur under it, heat and underwater haze, the
candles' haze, the glows in the scene's depth, shadows' masks, the pause
background and the frame copies that glass and water read. This document
replaces the earlier census and plan. It says what the code does today, what
was measured, and what was not.

The migration it describes had six steps (A to F). Their state:

| Step | Scope | State |
|---|---|---|
| A | Typed targets with one adapter for the old surface ids | Done |
| B | Scene copies, silhouettes, transition and post-effects on typed targets | Done |
| C | Pause background and radiance history as named targets | Done |
| D | Native fog: the game's own values or a level's [`NAME_PC.SKY`](formats/sky.md), fog-clear levels, glows, fog on blended draws | Done; the picture is not within the parity rule on every level (see [Measured](#measured)) |
| E | Native blur, global haze, candles' haze, the stencil shadows' mask | Done; candles and the stencil fallback were not reached in any capture |
| F | No GS address, depth palette or destination-read emulation on the PC path | Done for the path; the adapter and the game's original passes stay, as the reference |

Nothing here imitates the PS2's GS, VU or DMA. The game's original passes are
kept only as the picture the native ones are compared with.

## Switches

| Setting | Environment | Default | Meaning |
|---|---|---|---|
| `[video] pc_effects` | `NUWORLD_PCFX=0\|1` | true | The fog, blur, haze, candles and glows drawn by the PC's own passes. False: the game's original passes through the legacy surfaces, the reference |
| `[video] pc_fog_layers` | `NUWORLD_PCFOGLAYERS=0\|1` | true | With `pc_effects`: the fog goes under the scene's blended draws and each takes it by its own depth. False: one fog pass over everything, by the depth behind, in the game's order |
| `[video] fog`, `blur`, `haze` | | 40, false, false | As before: the fog's strength in percent, the blur and the haze on or off. They apply to both routes |

`NUWORLD_TARGET_STATS=1` logs, as the run ends, the copies, resolves and
bytes a frame, each target role's use, the screen effects' pass counts and
the legacy counters. `NUWORLD_TARGET_FAIL=<role>` refuses a role, to see what
its consumers do without it.

## Targets

`src/gfx/pctarget.c` owns every target a pass draws into or reads back. A
target is described by what it holds (extent, visible rectangle, format,
encoding, filter, depth, levels, lifetime) and named by its role; a consumer
keeps a handle of slot and generation, so a handle kept past its target's
release finds nothing. Multisampled draws are resolved only when the target
is read. Copies and resolves are counted.

| Role | Holds | Made by | Lifetime |
|---|---|---|---|
| `scene_colour` | The frame: RGBA8, or RGBA16F radiance with HDR; depth and stencil | `nw_be_surf_make` | Frame |
| `scene_copy` | The frame's colour as it stood when a pass asked: a texture cannot be drawn into and read at once | `nw_be_copy_colour`, `nw_be_fx_frame` | Frame; stale after the next draw into the frame |
| `scene_depth_copy` | The frame's depth likewise; one copy serves the effects that follow one another without a draw between | `nw_be_fx_depth` | Frame |
| `scene_view_copy`, `scene_view_depth_copy` | The view's colour and depth for a PC scene's water and glass | `src/gfx/scenepc.c` | Frame |
| `particle_depth_copy` | The view's depth for soft particles | `src/gfx/pcptl.c` | Frame |
| `scene_history` | The frame before, kept only for a packet that reads it (nothing in the game does today, so no frame pays its copy); radiance with HDR, taken before the tone pass and the HUD | `nw_be_history_keep` | Persistent |
| `pause_snapshot` | The frame as the game was paused, 256×256, display colours; taken once at the pause and sampled until play goes on | The game's pause texture, named in `nw_ps2tx_surf` | Persistent |
| `transition_snapshot` | The shown picture a level or camera crossfade starts from, display colours | `nw_xf_grab` | Persistent |
| `frame_grab` | The frame as the game itself draws it into a texture for a material to read: the glass characters' grab, a legacy scene's water grab | The game's two grab textures, named by their texture, not by where the GS would keep them | Persistent |
| `distortion_mask` | The candles' mask: their quads' alpha, under the scene's depth | `nw_be_fx_mask_open` | Frame |
| `shadow_mask` | Where the stencil volumes left the scene in shadow | The game's shadow surface, named in `nw_ps2tx_surf` | Persistent |
| `silhouette` | The control-cut heroes' silhouettes, 64 to 512 pixels | `nw_be_silhouettes` | Frame |
| `post_meter`, `post_exposure`, `post_bloom` | The bloom pyramid, luminance meter and exposure history | `src/gfx/postfx.c` | As before |
| `legacy_surface` | A surface the game's original screen effects work in, found by its GS address, which they alias | The adapter, only with `pc_effects` off | Persistent |

The adapter is `NwBeSurf` in `src/gfx/backend.c`: it turns the ids the
game's draw stream carries (back, front, a texture) into typed targets. With
`pc_effects` on, no id it sees is a GS address. A role that cannot be made
is logged once; a pass that needs it leaves itself out, and draws meant for a
target that could not be made are not drawn at all (they do not land in the
target bound before).

## A frame's order

1. Sky objects, then the depth is cleared: what stands before that clear is
   a backdrop.
2. The scene's draws in the game's material order: opaque materials first,
   then the blended ones.
3. With `pc_fog_layers`: **the fog**, where the blended materials begin
   (`NuMtlBuildRenderList` marks the place). Every later draw into the frame
   takes the fog by its own depth, up to the place of step 6.
4. Glass, then water. They read a copy of the frame; with the staged fog that
   copy has the fog on it, and they take it off again before using it (see
   [Fog on blended draws](#fog-on-blended-draws)).
5. The glows in the scene's depth.
6. The fog, when it is not staged; then the blur under it, the candles' haze,
   the global haze.
7. Shadows' composite. Clouds and debris, which the game never fogs.
8. With HDR: the radiance history, exposure, bloom and the one tone pass.
   Then the pause background, transitions, HUD, subtitles and fades, in
   display colours.

Steps 3 to 6 are recorded by the game thread as commands in the draw stream
(`NW_CMD_PCFOG`, `NW_CMD_PCBLUR`, `NW_CMD_PCHAZE`, `NW_CMD_PCCANDLES`,
`NW_CMD_PCSPOT`) with their values in the frame's own pixels and the view's
depths (`src/gfx/pcfx.h`, `src/gfx/pcsky.h`), so a pass has the same size on
the screen at any internal scale.

## The native passes

**Fog** (`src/gfx/pcsky.c`, `pcfog.frag.glsl`). The values the game submits
(`NuLightFog`: colour, opacity, near and far) or a level's SKY profile;
cosine by view depth or exponential by distance. A level that clears its fog
(`NuLightFogClear`, SEASHELL) has the two rules of that clear in the same
pass: the fog held at half or more from a quarter of the way through its
range, and cut where it would pass half up to three quarters. On an 8-bit
frame the game's own fog keeps what the game's blend does to its amount: it
is held in the game's steps and the fraction of what is laid is dropped; a
profile's own fog is continuous, as written. The formulas are in
[`formats/sky.md`](formats/sky.md#fog). No depth palette, and none of its
steps of depth.

**Blur under the fog** (`pcfx.frag.glsl`, pass 0). Each pixel drawn towards
the one two frame pixels to its right, by the fog's ramp times the fog's
alpha. One pass over a copy of the frame, where the game drew strips that
read their own output.

**Haze** (pass 1). The frame moved by a 24×32 field of displacements, drawn
as that grid, tinted, laid over itself by an opacity or by the fog's ramp
times it, beyond the depth the fog starts at. The field steps once a
simulation step and not while the game is paused.

**Candles' haze** (pass 2). The candles' quads draw their material's alpha
into `distortion_mask` under the scene's depth, so a candle behind a wall
masks nothing; the moved frame then shows through the mask, over the
rectangle the quads reach.

**Glows** (pass 3; fireflies, bugs, lit objects). A sphere of light the
scene's surfaces show where they stand inside it: three modes (tint, add,
and the dark of a cave with the light's reach left in it), an ellipse on the
screen, strongest a little before the sphere's middle, hidden by nearer
scene.

On an 8-bit frame the fog, the blur and the haze keep the habits of the
game's arithmetic, because the levels' look depends on them: a tint a shade
under one takes a whole level off every colour (the heat haze weighs that by
two), and an amount the fog gives is held in the game's steps (the curve in
128, the opacity in 64, their product in 128ths), so a fog of almost no
opacity lays and blurs nothing. With HDR the same passes work in linear
light without either.

### Fog on blended draws

The game lays its fog over the finished scene by the depth buffer. A
blended draw that does not write depth is fogged by whatever stands behind
it: a pane of glass near the camera, in front of a far wall, takes the far
wall's fog; a far particle in front of nothing takes none.

With `pc_fog_layers` the fog pass runs where the scene's blended draws
begin, and each draw after it fogs itself in its own fragment shader, by
its own depth, through the boundary every colour program shares
(`nw_fog_over` in `src/gfx/gl.c`). How a draw takes the fog depends on its
blend (`nw_mtl_fog_kind`):

| Blend | The draw's colour becomes |
|---|---|
| Opaque, or weighed against what is behind | Its colour mixed towards the fog's by the fog's amount |
| Added to what is behind | Less of it, by one less the amount |
| Taken from what is behind | Less of it likewise; on an 8-bit frame, each pass is then drawn once more with the fog alone and the larger kept, or a shadow that takes everything would take the fog under it too |
| Only weighs what is behind (a multiply) | The fog that weighing takes away, which the blend adds back |
| Reads the target itself | Unchanged |
| The PC's shadow receive | Its own: the multiply and the fog it takes, through two outputs |

Glass and water read a copy of the frame that already has the fog on it and
then take fog themselves. They undo the copy's fog at their own depth first
(`nw_fog_behind`), so what shows through them is fogged once.

What the staged fog does not cover: clouds and debris stay unfogged, as in
the game; a gem's held draws can come after the fog's place and take none;
the screen-space reflections of the enhanced water read the fogged copy as
it is.

## What still goes through the adapter

With `pc_effects` on, across the 39 capture sets below: 0 depth palettes, 0
destination reads, and no `legacy_surface` made.

- The frame, its history, the pause background, the two frame grabs and the
  shadow mask are still named by ids in the game's draw stream and resolved
  by the adapter. They are roles, not addresses.
- The glass characters' grab and a legacy scene's water grab are the game's
  own render-to-texture passes: a quad that draws the frame into a texture,
  and materials that read it. A converted (GSP) scene's water does not grab;
  it reads `scene_view_copy`.
- `NuRndrWater`, an underwater screen distortion the game can only reach for
  one frame at the start of a level whose camera begins below a height
  nothing ever sets (seen in JUNGLE), worked in a legacy surface. With
  `pc_effects` on it is left out. Seventy frames from JUNGLE's start are
  byte-identical with and without it.
- With `pc_effects` off everything is as it was: the legacy surfaces, their
  aliasing by address, depth palettes and destination reads. That route is
  byte-identical to the build before this work (see below).

## Level and gameplay coverage

`LData[44]` in `decomp/src/game/game.c` supplies initial values, not a
complete schedule:

| Initial condition | Level indices and scene stems |
|---|---|
| Active fog range (`far > near`) | 0 COLD_A, 1 VOLCANO, 2 WATER_R/WATER, 3 WEST_A, 4 EARTH_R/EARTH, 5 AVALANCH, 6 CORAL_C/CORAL, 7 SNOW_M/SNOW, 8 JUNGLE_R/JUNGLE, 9 SNOW_B, 10 CASTLE, 11 JUNGLE_A, 12 GARDEN, 13 FARM, 14 TSUNAMI/TOONARMY, 15 FIRE_R, 16 CASTLE_A, 17 CASTLE_C, 18 FIRE_FLY, 19 WESTERN, 21 EARTH_B, 22 FIRE_B, 23 WATER_B, 25 SPACE_B, 30 WEATH_R/WEATHER, 33 SPACE_R, 34 SEASHELL |
| Equal fog near/far, initially no range | 20 DROID, 24 WEATH_B, 26 SPACE_A, 27 CAST_BUG, 28 WEST_B, 29 COLD_B, 31 FIREBALL/BALLSOF, 32 S_BALLS, 35 TITLE, 36 AIRSHIP, 37 HUB, 38 CHAMBER, 39 INTRO1, 40 SPACE, 41 OUTRO1, 42 TEST, 43 DISCO |
| Initially nonzero global haze alpha | 1 VOLCANO (48), 2 WATER (200), 6 CORAL (102), 15 FIRE_R (186), 22 FIRE_B (150), 34 SEASHELL (200) |
| Candle search enabled by flags `0x10` | All entries except 40 SPACE and 43 DISCO; an eligible level need not contain an active candle |

Gameplay changes the fog and haze while playing (level 2's vehicle override,
WESTERN's and the underwater levels' colour animation, FIRE_R's range with
the vehicle, CASTLE's with the camera, SPACE_B's with its boss, explosions
in levels 8, 14 and 23). The native passes take the values the game submits
each frame, so these reach them as they reached the game's passes. They are
not each covered by a capture.

## Measured

All captures: 640×256 unless said, `fog=100` with blur and haze on (the
player's defaults, fog 40 with blur and haze off, hide most of this), one
build, one GPU (NVIDIA) per comparison, deterministic. The reference is the
build before this work, whose own pictures the `pc_effects` off route
reproduces.

### The reference route is unchanged

`NUWORLD_PCFX=0`, 27 capture sets (twelve levels with the game's lights,
four with PC lights and HDR, five converted scenes, six with enhanced
water), 270 frames: byte-identical to the build before the migration.

Captures of sets no screen effect runs in (HUB, the intro cutscene, the
opening) are byte-identical on the native route too.

### The native route against the reference

`NUWORLD_PCFOGLAYERS=0` (the fog in the game's order, the like-for-like
comparison) against the build before the work, by `tools/image_parity.py`:
a pixel may differ by 2/255; up to 6 brighter is the known deviation it
allows; the frame's border, where the game's haze strips do not reach, is
allowed; the eye rule is the largest deltaE2000 over 3×3 pixels; a channel's
mean may be off by -0.1 to +0.25. Per set, the worst frame of each column;
"pixels past 2" is the share over all the set's frames.

| Set | Frames outside the rule | Largest difference | Pixels past 2 no rule explains | Eye | Largest channel mean | Pixels past 2 |
|---|---|---|---|---|---|---|
| CASTLE, game's lights | 6 of 10 | 4 | 4 | 1.09 | +0.01 | 0.00% |
| CORAL, game's lights | 10 of 10 | 49 | 12 | 5.41 | +0.27 | 0.60% |
| FARM, game's lights | 5 of 10 | 45 | 30 | 2.81 | +0.33 | 0.21% |
| FIRE_R, game's lights | 10 of 10 | 40 | 267 | 7.55 | +0.77 | 5.20% |
| HUB, game's lights | 0 of 10 | identical | | | | |
| JUNGLE, game's lights | 10 of 10 | 16 | 43 | 2.27 | +0.79 | 3.73% |
| SEASHELL, game's lights | 10 of 10 | 89 | 272 | 18.73 | +0.89 | 11.47% |
| SNOW, game's lights | 10 of 10 | 4 | 124 | 1.32 | -0.01 | 0.08% |
| SPACE_B, game's lights | 1 of 10 | 4 | 3 | 1.01 | +0.50 | 0.00% |
| VOLCANO, game's lights | 10 of 10 | 18 | 35 | 2.21 | +0.17 | 0.32% |
| WATER, game's lights | 10 of 10 | 55 | 140 | 10.22 | +1.05 | 10.12% |
| WESTERN, game's lights | 10 of 10 | 6 | 10 | 1.27 | +0.43 | 0.01% |
| FARM, PC lights, HDR | 5 of 10 | 57 | 32 | 3.61 | +0.07 | 0.03% |
| VOLCANO, PC lights, HDR | 10 of 10 | 38 | 464 | 4.23 | +0.54 | 1.69% |
| WATER, PC lights, HDR | 10 of 10 | 138 | 4285 | 23.66 | +0.86 | 11.96% |
| WESTERN, PC lights, HDR | 10 of 10 | 11 | 39 | 3.06 | -0.11 | 0.47% |
| CASTLE, converted scene | 6 of 10 | 4 | 4 | 1.09 | +0.01 | 0.00% |
| CORAL, converted scene | 10 of 10 | 49 | 12 | 5.42 | +0.27 | 0.60% |
| FARM, converted scene | 5 of 10 | 45 | 30 | 2.81 | +0.33 | 0.21% |
| HUB, converted scene | 0 of 10 | identical | | | | |
| WATER, converted scene | 10 of 10 | 55 | 141 | 10.22 | +1.05 | 10.11% |
| WATER, converted scene, HDR | 10 of 10 | 138 | 4336 | 23.66 | +0.86 | 11.90% |
| CORAL, enhanced water | 10 of 10 | 49 | 12 | 5.42 | +0.27 | 0.60% |
| HUB, enhanced water | 0 of 10 | identical | | | | |
| SEASHELL, enhanced water | 10 of 10 | 89 | 269 | 18.73 | +0.89 | 11.46% |
| WATER, enhanced water | 10 of 10 | 55 | 141 | 10.22 | +1.05 | 10.11% |
| WATER, enhanced water, HDR | 10 of 10 | 138 | 4336 | 23.66 | +0.86 | 11.90% |
| VOLCANO, 16:9 | 10 of 10 | 24 | 571 | 5.49 | +0.18 | 0.46% |
| WESTERN, 16:9 | 10 of 10 | 24 | 108 | 6.84 | +0.44 | 0.17% |
| WESTERN, post-effects | 10 of 10 | 14 | 4 | 1.39 | -0.24 | 0.17% |
| VOLCANO, paused | 20 of 35 | 21 | 45 | 2.36 | +0.17 | 0.20% |
| WESTERN, paused | 20 of 35 | 6 | 9 | 1.28 | +0.43 | 0.00% |
| WESTERN, paused, HDR | 35 of 35 | 11 | 41 | 3.06 | -0.12 | 0.29% |
| WESTERN, paused, HDR and post-effects | 35 of 35 | 14 | 4 | 1.94 | -0.26 | 0.13% |
| intro | 0 of 40 | identical | | | | |
| opening | 0 of 25 | identical | | | | |

How to read it:

- No fogged level is inside the rule on every frame. Most frames fail on
  the mean alone or on a few tens of pixels; the levels with a haze fail on
  thousands.
- **The mean.** The native fog is a fraction of a level brighter. On an
  8-bit frame the game's own fog is held in the game's steps and drops the
  fraction of what it lays ([`formats/sky.md`](formats/sky.md#fog)); before
  that rule the same sets read: FIRE_R 20.5% of pixels past 2 (now 5.2%),
  WATER 17.9% (10.1%), SEASHELL 18.6% (11.5%), SNOW 1.15% (0.08%), VOLCANO
  a mean of +0.86 (+0.17). JUNGLE and WESTERN went the other way: JUNGLE
  1.97% of pixels past 2 and a mean of +0.48 before, 3.73% and +0.79 now;
  WESTERN +0.31 before, +0.43 now (its pixels past 2 fell from 0.05% to
  0.01%). What is left there is not explained by a measurement. The likely
  cause is the game's steps of depth, which this path does not reproduce:
  the game takes each step's fog at its far end, a little more fog far
  away, and both levels have a fog darker than their scene.
- **SPACE_B.** Nine frames of ten are byte-identical to the reference. The
  tenth is the boss's flash, a fog of the least opacity over the whole
  scene: 4/255 at most, ten pixels past 2 (three unexplained), eye 1.01,
  the blue channel's mean +0.50. The fog's colour has no blue there, so the
  fraction the game drops is rounded instead; red and green are within
  0.05. Before the fog's steps the same frame was a level to four brighter
  over most of the scene (1190 pixels past 2).
- **The haze** (WATER, SEASHELL, CORAL, FIRE_R, VOLCANO). The largest
  differences are at edges the haze moves: the game samples its moved frame
  on a coarse grid and the native pass at the frame's own resolution.
  SEASHELL's largest are the border strip the game leaves unmoved.
- **HDR.** The same passes in linear light; WATER differs most, on thin
  lines along silhouettes (4285 pixels, eye 23.66).
- **A SKY profile.** Three levels were also captured with a fog-only
  profile (`source game`, `affect_sky on`): their thirty frames are
  byte-identical to the same levels' without a profile, so the rows above
  stand for them. (The build before the work already drew a profile's fog
  with an earlier native pass, so it is no reference for those sets.)
- **Paused.** The four paused sets differ as their levels do unpaused, the
  frames after the pause included (VOLCANO 21 at most against 18, WESTERN
  the same); the haze's field stood still while paused on both routes.
- HUB, the intro cutscene and the opening, where no screen effect runs, are
  byte-identical.

### Fog under the blended draws

`NUWORLD_PCFOGLAYERS=1` (the default) against `0`, the same build: what
changes when each blended draw takes the fog by its own depth. This is the
intended difference, not a deviation: there is no reference for it.

| Set | Frames identical | Most pixels past 2 in a frame | Of them past 8 | Largest difference |
|---|---|---|---|---|
| CASTLE, game's lights | 0 of 10 | 38 | 19 | 28 |
| CORAL, game's lights | 0 of 10 | 1663 | 735 | 47 |
| FARM, game's lights | 5 of 10 | 331 | 94 | 25 |
| FIRE_R, game's lights | 0 of 10 | 774 | 428 | 98 |
| HUB, game's lights | 10 of 10 | 0 | 0 | 0 |
| JUNGLE, game's lights | 0 of 10 | 361 | 36 | 18 |
| SEASHELL, game's lights | 0 of 10 | 5149 | 8 | 29 |
| SNOW, game's lights | 0 of 10 | 35 | 22 | 29 |
| SPACE_B, game's lights | 9 of 10 | 0 | 0 | 0 |
| VOLCANO, game's lights | 0 of 10 | 3313 | 752 | 20 |
| WATER, game's lights | 0 of 10 | 5489 | 1215 | 52 |
| WESTERN, game's lights | 0 of 10 | 747 | 17 | 14 |
| FARM, PC lights, HDR | 5 of 10 | 313 | 117 | 33 |
| VOLCANO, PC lights, HDR | 0 of 10 | 3837 | 1171 | 28 |
| WATER, PC lights, HDR | 0 of 10 | 3132 | 490 | 44 |
| WESTERN, PC lights, HDR | 0 of 10 | 465 | 1 | 9 |
| CASTLE, converted scene | 0 of 10 | 38 | 19 | 28 |
| CORAL, converted scene | 0 of 10 | 1667 | 735 | 47 |
| FARM, converted scene | 5 of 10 | 333 | 94 | 25 |
| HUB, converted scene | 10 of 10 | 0 | 0 | 0 |
| WATER, converted scene | 0 of 10 | 5490 | 1212 | 52 |
| WATER, converted scene, HDR | 0 of 10 | 3121 | 494 | 44 |
| CORAL, enhanced water | 0 of 10 | 1667 | 735 | 47 |
| HUB, enhanced water | 10 of 10 | 0 | 0 | 0 |
| SEASHELL, enhanced water | 0 of 10 | 5135 | 8 | 29 |
| WATER, enhanced water | 0 of 10 | 5490 | 1212 | 52 |
| WATER, enhanced water, HDR | 0 of 10 | 3121 | 494 | 44 |
| VOLCANO, 16:9 | 0 of 10 | 4429 | 810 | 20 |
| WESTERN, 16:9 | 0 of 10 | 754 | 17 | 14 |
| JUNGLE, with a SKY profile | 0 of 10 | 361 | 36 | 18 |
| VOLCANO, with a SKY profile | 0 of 10 | 3313 | 752 | 20 |
| WESTERN, with a SKY profile | 0 of 10 | 747 | 17 | 14 |
| WESTERN, post-effects | 0 of 10 | 819 | 14 | 13 |
| VOLCANO, paused | 0 of 35 | 3310 | 720 | 19 |
| WESTERN, paused | 0 of 35 | 945 | 17 | 14 |
| WESTERN, paused, HDR | 0 of 35 | 480 | 0 | 8 |
| WESTERN, paused, HDR and post-effects | 0 of 35 | 908 | 17 | 13 |
| intro | 40 of 40 | 0 | 0 | 0 |
| opening | 25 of 25 | 0 | 0 | 0 |

The changed pixels are blended draws that stand in front of something far
(FIRE_R's rotor blades, 98 at most; smoke, water spray and glass elsewhere)
and now take their own, lesser fog, and far ones in front of nothing that
now take some. SPACE_B's frames are the same either way: nothing blended
stands in its fog. Sets without a fog are identical.

### Other sizes

Scale 2 with 4× MSAA (1280×512), ten frames each of three levels, the
native route in the game's order against the reference route of the same
build:

| Level | Largest difference | Pixels past 2 no rule explains | Eye | Pixels past 2 | Target memory, native / reference |
|---|---|---|---|---|---|
| WESTERN (fog, blur) | 7 | 72 of 655360 | 1.37 | 0.01% | 130.7 / 170.7 MiB |
| VOLCANO (fog, blur, haze) | 41 | 5317 | 6.93 | 1.66% | 130.7 / 170.7 MiB |
| WATER (fog, blur, haze, glows) | 255 | 58435 | 48.63 | 21.2% | 130.7 / 170.7 MiB |
| WATER, the haze off on both | 19 | 146 | 2.77 | 0.14% | |

WATER's difference is the haze. The game's haze reads its moved frame at
the GS's own grid, whatever the internal scale, and looks blocky at twice
the size; the native one reads the frame's own pixels. With the haze off on
both routes the same frames are within 19/255. The staged fog at this size
changes what it changes at the capture size (WESTERN 14 at most, VOLCANO
41, against the reference).

### Pause, refusals

- Pause: four sets (WESTERN with the game's lights, with HDR, with HDR and
  post-effects; VOLCANO with its haze), frames before, during and after a
  pause, in the table above. `pause_snapshot` is drawn into once and sampled
  every paused frame.
- `NUWORLD_TARGET_FAIL` on VOLCANO, one role at a time, each run ending
  normally with one logged error: without `scene_depth_copy` the fog, blur
  and haze leave themselves out; without `scene_copy` the blur and haze do;
  without `frame_grab` the lava, which reads the grab, is drawn without its
  refraction and the rest of the frame is exact.

### Copies and memory

A frame's copies of colour or depth, and the most target memory held, at the
capture size. Resolves are 0 without MSAA.

| Set | Reference route | Native, game's order | Native, fog staged |
|---|---|---|---|
| WESTERN (fog, blur) | 1.36 copies, 1392 KiB; 8.7 MiB | 0.68, 566 KiB; 6.7 MiB | 1.02, 914 KiB; 6.7 MiB |
| VOLCANO (fog, blur, haze) | 2.04, 2088 KiB; 10.7 MiB | 1.02, 783 KiB; 6.7 MiB | 1.36, 1131 KiB; 6.7 MiB |
| WATER (fog, blur, haze, glows) | 3.40, 3478 KiB; 10.7 MiB | 1.70, 838 KiB; 6.7 MiB | 2.04, 1186 KiB; 6.7 MiB |
| VOLCANO, HDR | 2.04, 3132 KiB; 16.3 MiB | 1.02, 1218 KiB; 10.3 MiB | 1.36, 1566 KiB; 10.3 MiB |
| WATER, HDR | 3.40, 5217 KiB; 16.3 MiB | 1.70, 1329 KiB; 10.3 MiB | 2.04, 1677 KiB; 10.3 MiB |
| HUB (no screen effect) | 1.76, 1805 KiB; 7.7 MiB | 1.76, 1805 KiB; 5.7 MiB | the same |

(Averages over a whole run, loading frames included, hence the fractions.)
The staged fog costs one more copy of the depth a frame: the fog reads it
where the blended draws begin, and the blur and haze read it again after
those draws.

### Time on the integrated GPU

Whole runs of 3000 frames with the capture's fixed step, window hidden, on
the integrated GPU (Intel), the three routes one after another, three times
over; seconds for the run, loading included. The first run of all (VOLCANO,
reference, 36.7 s) loaded the files cold and is left out.

| Level | Reference route | Native, game's order | Native, fog staged |
|---|---|---|---|
| VOLCANO (fog, blur, haze) | 19.1, 18.7 | 17.5, 17.3, 17.4 | 19.2, 19.0, 17.4 |
| WATER (fog, blur, haze, glows) | 17.1, 17.2, 16.4 | 15.8, 16.3, 15.3 | 16.6, 17.3, 16.6 |
| WESTERN (fog, blur) | 18.7, 18.3, 18.3 | 18.8, 17.8, 17.9 | 18.4, 17.8, 17.7 |

The native route in the game's order is faster than the reference on the
two levels with a haze (about 1.5 s of 18, 8%) and the same on WESTERN. The
staged fog gives part of that back (its extra copy of the depth and the fog
in every blended draw's shader): about the reference's time on VOLCANO, a
little under it on WATER. These are whole runs at the capture size; a
frame's cost at a player's resolution was not measured.

## Tests

| Test | Covers |
|---|---|
| `pctarget-gl` | Targets on a real GL context: new, refused, resized with and without the picture, the HDR format change, multisampled resolve, shared depth, copies with the scissor set, the tone pass's exchange, stale handles |
| `pcfx-gl` | Each screen pass against its formula: the blur by bands of depth and its overshoot, the haze's field, depth gate, border and fog weighting, the candles' mask and rectangle, the three glow modes at four depths and their front gate. The fog a draw takes in its fragment against the fullscreen pass, for a profile's cosine, cleared and exponential fog and the game's own, plain and cleared, on an 8-bit and a radiance target, for every blend kind; the subtracting draw with and without its second pass; glass's and water's undoing of the copy's fog; wrong-depth and wrong-colour controls |
| `pcsky-gl` | The fog and sky passes against the formulas; the game's own fog in radiance and, on an 8-bit target, against the game's blend to a level |
| `skypc` | The fog's formulas in plain C, the game's own in its steps among them |
| `settings` | The two settings, read, written and defaulted |

## Not verified, and known differences

- The native picture is not inside the parity rule on the fogged levels;
  the tables above say by how much and where. Whether the native route
  stays the default is a decision about those numbers. `pc_effects = false`
  gives the reference at any time.
- No capture reached an active candle or the stencil shadows' fallback
  (`shadow_mask` was never made in 39 sets). Both are covered by the GL
  test or by code that is the legacy's own draw, not by a picture of the
  game.
- The glows were captured in WATER and CORAL only (two a frame). The other
  callers (fireflies, bugs) were not reached.
- The game's live fog and haze changes are not each captured.
- The game's steps of depth are not reproduced (no depth palette): the
  fog's amount follows the game's arithmetic, the depth it is taken at is
  continuous. JUNGLE's and WESTERN's brighter mean is put down to this
  without a measurement that proves it.
- The fraction the game's fog blend drops is dropped exactly only on a GPU
  that blends an 8-bit target in floats (the NVIDIA one the captures ran
  on) and only in the channels the fog's colour has half a level in. On the
  integrated GPU, which blends such a target in bytes, the test asks a
  level's tolerance; no capture of the game was compared there.
- The legacy haze shows a strip a few pixels wide along the frame's border,
  where its strips do not reach; the native one has no such strip. This is
  most of SEASHELL's largest differences.
- With HDR the haze's overshoot at edges differs more than on an 8-bit
  frame (WATER), on thin lines along silhouettes.
- Captures run at 640×256 and, for three levels, at twice that with 4×
  MSAA. The cost at a player's own resolution is not measured.
- Nothing in the game reads `scene_history` today. The first frame that
  does finds none kept and takes the frame as shown, display colours with
  whatever was laid over it; its own radiance is kept from then on.
