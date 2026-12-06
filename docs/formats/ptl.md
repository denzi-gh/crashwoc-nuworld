# NAME_PC.PTL / NAME_PC.CPT: particle effects

`NAME_PC.PTL` holds **the particle effects of one level**: what each effect looks
like and how it moves (`effect` blocks), and where the level places them
(`emitter` blocks). `GENERAL_PC.PTL` holds the effects every level shares, and
`NAME_PC.CPT` the effects of a level's cutscenes. Each one is plain text and
sits beside the disc's binary file, which it replaces:

| PC file | Replaces |
|---|---|
| `LEVELS/A/FIRE_R/FIRE_R_PC.PTL` | `FIRE_R.PTL` |
| `STUFF/GENERAL_PC.PTL` | `GENERAL.PTL` |
| `LEVELS/A/AVALANCH/AVALANCH_PC.CPT` | `AVALANCH.CPT` |

When a PC file is there the game reads it. When it is not, the game reads the
binary file as it always did. `STUFF/PTLNAMES_PC.TXT` ([below](#stuffptlnames_pctxt))
changes which effects the game's own code starts.

This page is for people who write these files by hand or with a tool, and for
people who bring them into another engine. It has three parts:

- the syntax and every word;
- how the game runs the two modes;
- the format's status, limits and known problems.

The code is the reference:

- `src/port/ptlpc/` is the pure C library:
  - `read.c` is the reader and its checks;
  - `retail.c` builds the game's tables;
  - `look.c` bakes the look;
  - `sim.c` is the mode pc runtime;
  - `names.c` reads the names table.
- `src/port/ptlpcbridge.c` connects the library to the game.
- `src/gfx/pcptl.c` and `assets/shaders/pcptl.*.glsl` draw the particles.
- `tools/ptl_convert.py DISC OUT [--check]` converts the disc's files.

## At a glance

- Text in the NuCorePC syntax: one word and its values a line, `{ }` blocks,
  `;` comments, names in double quotes. A UTF-8 byte order mark is accepted.
- The first line is the version, always `PTL 22`. The second is the mode, set
  for the whole file:
  - **`mode retail`** is the disc's data, as the converter writes it. It runs
    on the game's own particle code and reproduces its particle tables.
    See [Verification](#verification) for the renderer comparisons.
  - **`mode pc`** is for new effects. It runs on NuWorld's own runtime: time
    in seconds, births at their exact time, motion in closed form. It has words
    of its own ([below](#mode-pc-words)).
- **There is one version.** Versions 16 to 21 were steps of the format's
  development, never distributed; the reader takes only `PTL 22`. A later
  version will add words, off by default, so that a `PTL 22` file keeps its
  look.
- All 48 disc files convert losslessly: the converter's `--check` reads each
  one back to the same bytes, and the `edptl` test passes on 39/39 levels.

## A first file

A level file that adds one effect of its own and places it twice:

```
PTL 22
mode pc

effect {
    name "EMBERS"
    life 1.5                  ; seconds
    rate 20                   ; particles a second
    shape box
    start -0.5 0 -0.5  0.5 0.2 0.5    ; where they start: min xyz, max xyz
    velocity -0.2 1 -0.2  0.2 2 0.2   ; their speed: min xyz, max xyz
    gravity -0.5
    rect 0 0 63 63            ; the cell of the particle page
    blend add
    depth_write off
    colour {
        key 0  1.9 1.2 0.4
        key 1  0.8 0.1 0
    }
    alpha {
        key 0  0
        key 0.1  1
        key 1  0
    }
    width {
        key 0  0.15
        key 1  0.05
    }
    height {
        key 0  0.15
        key 1  0.05
    }
    size_var 0.7 1.3
    trail 3 0.03
}

emitter {
    name torch_left
    effect "EMBERS"
    pos -66.6 1.1 -99.0
}

emitter {
    name torch_right
    effect "EMBERS"
    pos -60.2 1.1 -99.0
    delay 0.4
}
```

## Syntax

- A line holds one word and its values, separated by spaces. `;` starts a
  comment that runs to the end of the line.
- A block opens with its word and `{` on the same line and closes with `}` on
  a line of its own.
- Names are in double quotes, or bare words when they have no spaces.
- Numbers are decimal. Angles are in **radians**, times in **seconds**,
  distances in **game units**.
- A word given twice in one block is an error, except `sound` and the `key`
  lines of a curve.
- The order of the words in a block does not matter.
- Unknown words are errors, and so are words of mode pc in a mode retail
  file.

File level:

| Word | Values | |
|---|---|---|
| `PTL` | `22` | the first line, written `PTL 22`, uppercase |
| `mode` | `retail` \| `pc` | |
| `effect { }` | | one effect, any number |
| `emitter { }` | | one placed emitter, any number |

## Effects

An effect needs `name`, `life`, `rate`, `shape`, `rect`, `blend` and the
`colour`, `alpha`, `width` and `height` curves. Names are unique within a file.
The game's code finds an effect by the first 16 bytes of its name, so a mode
retail name is 16 bytes at most. A mode pc effect may have a longer name, which
only other effects of the files can use (with `on_death`).

### Birth

| Word | Values | Default | Meaning |
|---|---|---|---|
| `name` | `"NAME"` | (needed) | the effect's name |
| `life` | seconds > 0 | (needed) | how long each particle lives |
| `rate` | ≥ 0 a second | (needed) | births a second while the emitter is on; `0` an effect for its sounds only. Mode pc: 100 000 at most |
| `cycle` | `on off [on_random off_random]` | `0.0166667 0` | on for `on` seconds, then off for `off`, over and over; the random parts add from 0 to that many seconds to each phase. Mode pc: `on` is 0.001 at least |
| `max` | ≥ 1 | none | the most particles alive at once; when full, a birth takes the oldest one's place. Mode retail: optional, the game counts it again at load. Mode pc: without it the pool grows as needed |
| `emit_range` | `near far` | `0 25` | the emitter emits only while the camera is between `near` and `far` units from it |
| `draw_range` | units ≥ 0 | `0` | not drawn beyond this distance from the camera; `0` always drawn |

### Shape

`shape` is how a particle starts and moves: `box`, `radial`, `rotor`,
`ellipsoid`, or (mode retail only) `bounce_floor` and `bounce_wall`. Each shape
takes its own words; a word of another shape is an error.

| Shape | Words | A particle starts |
|---|---|---|
| `box` (and the bounce shapes) | `start`, `velocity` | at a random point of the `start` box, with a random velocity from the `velocity` box |
| `radial` | `radius`, `tilt`, `turn`, `tilt_spread`, `turn_spread`, `speed` | on a sphere of `radius`, in a direction `tilt` (about Z) and `turn` (about Y) plus a random spread, moving outwards at `push` + `speed` |
| `rotor` | `radius`, `tilt`, `turn`, `tilt_step`, `turn_step`, `speed` | as radial, but the direction turns by the steps at each birth: spirals and fans |
| `ellipsoid` | `axes`, `velocity` | at a random point of an ellipsoid of half-axes `axes`, with a random velocity |

| Word | Values | Default |
|---|---|---|
| `start` | `x0 y0 z0  x1 y1 z1` | all 0 |
| `velocity` | `x0 y0 z0  x1 y1 z1` (units a second) | all 0 |
| `radius` | units | 0 |
| `tilt`, `turn` | radians | 0 |
| `tilt_spread`, `turn_spread` | `min max` radians | 0 0 |
| `tilt_step`, `turn_step` | radians a birth | 0 |
| `speed` | `min max` units a second | 0 0 |
| `axes` | `x y z` | 1 1 1 |

Two words apply to every shape:

| Word | Values | Default | Meaning |
|---|---|---|---|
| `push` | units a second | 0 | added speed: up for box and ellipsoid, outwards for radial and rotor |
| `gravity` | units a second² | 0 | along Y; positive rises (bubbles), negative falls |

A particle's place at age `t` seconds is `start + velocity·t + gravity·t²/2`,
in the emitter's frame (`aim` and `orient`) and then the world.

### Look

| Word | Values | Default | Meaning |
|---|---|---|---|
| `texture` | `particle` \| `"file.png"` | `particle` | the game's particle page, or (mode pc) an image of the effect's own |
| `rect` | `u0 v0 u1 v1` | (needed) | the sprite's rectangle: texels of the particle page, or pixels of the own image (0 to 4096) |
| `blend` | `add` \| `alpha` \| `subtract` \| `opaque` | (needed) | how the sprite mixes with what is behind it |
| `depth_test` | `on` \| `off` | `on` | hidden by geometry in front |
| `depth_write` | `off` \| `on` \| `cutout` | `off` | writes depth: always, or only where the sprite is not transparent |
| `filter` | `linear` \| `nearest` | `linear` | texture filtering; an own image is always linear |
| `wobble_x`, `wobble_y` | `frequency amplitude` | none | the sprite sways sideways or up and down, in cycles a second and units |

`blend`, `depth_test`, `depth_write` and `filter` together must be one of the
game's materials:

| `blend` | `depth_test` | `depth_write` | `filter` |
|---|---|---|---|
| `add` | `on` | `cutout` | `linear` |
| `add` | `on` | `off` | `linear` |
| `alpha` | `on` | `off` | `linear` |
| `subtract` | `on` | `off` | `linear` |
| `opaque` | `off` | `off` | `nearest` |
| `opaque` | `on` | `cutout` | `linear` |

### Curves

A curve is a block of `key` lines: an age, from 0 (birth) to 1 (death), then the
value at that age.

```
alpha {
    key 0  0
    key 0.1  1
    key 1  0
}
```

| Curve | Values a key | Meaning |
|---|---|---|
| `colour` | `r g b` | the sprite's colour; 1 is the texture's own colour, up to 2 brighter |
| `alpha` | `a` | opacity, 1 the texture's own |
| `width`, `height` | units | the sprite's size |
| `angle` | radians | the sprite's turn on screen (default 0 all life) |
| `sphere_radius` | units | the radius of the collision spheres (with `spheres`) |
| `colour_var` | `r g b` | mode pc: a second colour; each particle sits at its own point between `colour` and this |

Rules:

- Keys go forward in time. Two keys may share an age: the value **jumps**
  there, and the first of them is the value at that exact age. The converted
  files use this to keep the game's own samples.
- Before the first key and after the last, the curve holds.
- Between keys the value is a straight line. With `smooth` (mode pc)
  it is a monotone cubic (pchip), which never overshoots the keys:

  ```
  width {
      smooth
      key 0  0.1
      key 0.3  0.4
      key 1  0.2
  }
  ```

- The game uses 64 samples for its visual curves. Mode pc uses the same
  resolution by default and can select 128 with `curve_samples`.
  The draw cutoff remains at 62.9/64 of the particle's life.

### Sounds and spheres

| Word | Values | Meaning |
|---|---|---|
| `sound` | `ID start\|stop\|particle\|repeat [interval]` | plays the game's sound `ID` when the emitter turns on, turns off, at each birth, or over and over while on; `interval` (seconds) only for `particle` and `repeat`. Any number in mode retail, 4 at most in mode pc |
| `spheres` | 1 to 8 | collision spheres the game tests characters against (a flame that hurts); they follow the effect's motion and need the `sphere_radius` curve |

### Mode pc words

These words need `mode pc`. In mode pc, colour is also blended between the 64
ages instead of stepped. Each particle's own values (`size_var`,
`rotation_start`, `spin`, `colour_var`, a random flipbook start) depend on its
birth, place and velocity, so the particles of one burst differ from each
other too.

| Word | Values | Default | Meaning |
|---|---|---|---|
| `space` | `world` \| `local` | `world` | `local`: the particles follow their emitter when it moves and turns |
| `texture` | `"file.png"` | | an own PNG image, its path from the PTL file's folder |
| `flipbook` | `cols rows [frames]` | | the `rect` is a grid of cells (1 to 64 a side), shown in reading order; `frames` from 1 to cols×rows |
| `flipbook_rate` | frames a second ≥ 0 | 0 | 0: the frames once over the particle's life; above 0: looping at that rate |
| `flipbook_start` | `first` \| `random` | `first` | each particle starts at the first frame or at its own |
| `smooth` | | | in a curve block: a smooth curve |
| `life_var` | `min max` | | each particle's life is `life` × a factor from min (> 0) to max |
| `size_var` | `min max` | | each particle's width and height × a factor |
| `rotation_start` | `min max` radians | 0 0 | each particle's first angle, added to the `angle` curve |
| `spin` | `min max [both]` radians a second | 0 0 | each particle turns at its own speed; `both`: half of them the other way |
| `colour_var` | curve | | see [Curves](#curves) |
| `curve_samples` | `64` or `128` | `64` | visual curve samples over the particle's life. Use `curve_samples 128` for effects that need finer changes in size, rotation, colour or opacity |
| `order` | -1000 to 1000 | 0 | drawing order: below 0 before the game's own particles, from 0 after; lower first; the same order far before near |
| `soft` | units > 0 | | the sprite fades out over this depth where it meets geometry; not with `blend opaque` |
| `lit` | 0 to 1 | 0 | how much the level's lights light the particles |
| `trail` | `copies seconds` | | 1 to 16 copies follow each particle, each `seconds` later and fainter |
| `repeat` | `x y z` units | | the particles repeat in a box of this size round the camera (rain, snow, dust); no `emit_range` or `draw_range` with it |
| `on_death` | `"NAME" [count]` | count 1 | each particle that ends starts `count` (1 to 64) particles of the mode pc effect `NAME`, where it ended |

## Emitters

An emitter places an effect in the level. It needs `effect` and `pos`. Emitters
start when the level starts. They belong in a level's file or a cutscene's:
`GENERAL_PC.PTL` holds effects only, and an emitter there is an error. The game's code also starts effects by name
without emitters (explosions, dust, splashes): see
[PTLNAMES_PC.TXT](#stuffptlnames_pctxt).

| Word | Values | Default | Meaning |
|---|---|---|---|
| `name` | a name | none | unique within the file when given |
| `effect` | `"NAME"` | (needed) | an effect of this file, the CPT or the general file |
| `pos` | `x y z` | (needed) | world position |
| `aim` | `tilt turn` radians | 0 0 | turns the effect's motion: about Z, then about Y |
| `orient` | `tilt turn` radians | 0 0 | turns the emitter's whole frame (with `space local`, the particles too) |
| `delay` | seconds | 0 | shifts the emitter's cycle, so emitters of one effect do not pulse together |
| `switch` | 0 to 127 | none | emits only while the game's object switch is on (a lever, a door) |
| `group` | number | 0 | emits only while the game's current particle group is this one; 0 always |
| `bounce` | `height factor tilt turn` | `0 0.9 0 0` | the floor and the bounce of the bounce shapes (mode retail) |

## How the game runs them

**Mode retail.** The bridge fills the game's particle tables from the text, and
the game runs them exactly as it runs the disc's:

- 60 Hz frames;
- pools of 32;
- one key per effect type;
- the game's random numbers.

The PC renderer draws them with the game's rules: colour and alpha rounded
after the texel product, in 1/128 steps. See [Verification](#verification)
for measured pixel differences against the legacy renderer.

**Mode pc.** NuWorld's runtime (`sim.c`) runs the effect:

- **Time.** Seconds at a fixed step of 1/60 s. Each birth happens at its exact
  time within the step, from where the emitter was at that time.
- **Random numbers.** Each emitter has its own stream, independent of the
  game's, so gameplay is not affected.
- **Pools.** They grow as needed, unless `max` is given.
- **Motion.** The closed form above, so a particle is only its birth and needs
  no step of its own.
- **Drawing.** The particles are drawn at full precision.

The game's code starts, stops, moves and bursts mode pc effects through the
same calls as retail ones. A file of either mode can be mixed with the other:
a mode pc level file works with the mode retail general file.

**Images.** An own PNG is decoded once, kept for the process's life, and
mipmapped. Sprite corners are exact (no 1/16 texel bias).

**Lit.** These are the lights the level's characters use: ambient, sun,
two zones, and 8 point or spot lights.

- They are chosen once per emitter per frame, at the centre of its live
  particles.
- Each particle is lit at its own place. Its normal faces the camera, and its
  diffuse light is wrapped (`0.5 + 0.5 n·l`).
- With the PC lights' HDR on, the light is tone-mapped like the scene.

**Soft.** The scene's depth is copied once per emitter that needs it.
The sprite's alpha fades by the linear distance to that depth.

**Trail.** Each particle is drawn `copies + 1` times. Copy `c` is the
particle `c × seconds` earlier, with alpha `1 − c / (copies + 1)`. A particle
stays alive until its last copy has ended.

**Repeat.** In the vertex shader, each particle takes the copy of its
place that is nearest the camera, in a box of the given size centred on the
camera. The emitter emits whatever the distance.

**on_death.** After each step the runtime lists the particles that
ended and where. The bridge bursts the named effect there, unaimed. A chain
`A → B → A` is refused:

- by the reader, within one file;
- by the bridge, across files, with a line in the log.

## STUFF/PTLNAMES_PC.TXT

The game's code starts 170 effects by name, from a table compiled into it
(`GDeb`: a name and a mask of levels each). This file changes what those
places start and leaves the rest as the game has it.

```
ptlnames 1
slot DUST DUST_SOFT              ; the places named DUST start DUST_SOFT, in their own levels
slot 23 BIG_BOOM levels all      ; the place at index 23 (0 to 169), in every level
slot SNOW SNOW levels COLD_A ICE ; only in these levels (their file names)
slot CRASH_BREATH off            ; never
```

- `slot` takes a place, then an effect name or `off`, then optionally `levels`
  followed by `all` or one or more level names.
- A place is the game's name for it, or its index. A name stands for every
  place of that name: the game has three names twice, with different levels.
- An effect name is 16 bytes at most, because the game compares 16 bytes.
- A place given twice is an error. A place given once by its name and once by
  its index takes the later line.
- The file is read once, when the game starts. A bad line leaves the whole
  table as the game has it, and a warning in the log says why.
- Place the file under `disc/STUFF` in the game's data directory. The
  `--overlay` allowlist currently accepts level PTL/CPT sidecars and rejects
  a standalone `PTLNAMES_PC.TXT`.

## Converting the disc's files

```
python tools/ptl_convert.py DISC OUT --check
```

This writes `NAME_PC.PTL` and `NAME_PC.CPT` under `OUT`, mirroring the disc,
and reads each file back against the disc: every field the game reads and the
64 samples of every curve.

- It starts from the canonical USA/NTSC 1.01 bytes that the default 60 Hz
  revision reads.
- With `--revision 1.03` (PAL 50 Hz) the PC files are ignored.
- A converted file is `PTL 22` / `mode retail`.
- To add mode pc effects, write a level or cutscene file in `mode pc`. When
  adapting converted effects, review the mode-specific fields, especially
  bounce shapes and timing. Mode pc uses exact birth times within each step
  and its own random streams.

## Errors you will meet

The reader stops at the first problem and names the file, the line and the
effect:

| Message | Cause |
|---|---|
| `the first line must be PTL 22` | the version line is missing, lowercase or another version |
| `needs name, life, rate, shape, rect, blend and the colour, alpha, width and height curves` | a required word is missing |
| `shape box has no word radius` | a word of another shape |
| `... are words of mode pc` (and the like) | a word of mode pc in a mode retail file |
| `blend, depth_test, depth_write and filter are not one of the game's 7 materials` | a combination outside [the table](#look) |
| `colour: keys go back in time at key 3` | keys out of order |
| `on_death: a chain of effects that comes back to this one` | a loop of `on_death` in the file |
| `the name is taken by the effect at line N` | two effects with one name |
| `in mode pc the cycle is on for 0.001 s at least` | an on phase too short |

In the game, a file that fails is ignored (the binary file plays instead) and
the log says why: `ptlpc: <file>:<line>: ...; the disc's file applies`. The
game also refuses a file whose effects, added to those already loaded, would
pass the 127 a level holds.

## Status

**Finished, for the plan as decided.** Each road is done:

- **Road A:** the text format and the converter. Captures were 410/410
  byte-identical against the binary files.
- **Road B:** the mode pc runtime and the PC renderer. The native renderer
  closely matches the legacy renderer on the tested converted effects,
  with sparse colour differences documented below.
- **Road C:** own images and flipbooks, smooth curves and variation, order and
  soft, lit, trail, repeat, on_death and the names table.
- **One version.** The development versions 16 to 21 are gone; every file is
  `PTL 22`.

Outside the current format scope:

- **Mode pc has no bounce shapes**, so there is no `on_bounce`. Only two disc
  effects use one: `Copy44`, in CASTLE and CAST_BUG. They keep working in mode
  retail. The bounce shapes model a plane, such as a floor or wall. Collision
  with the level's geometry would require separate support.

## Limits

These are things the format cannot express, or expresses only approximately.

**Look and sampling**
- Visual curves, including smooth ones, are baked to 64 samples by default.
  Mode pc can opt in to 128 per effect. Mode retail uses 64. The option
  affects visual sampling and leaves particle lifetime and flipbook timing
  on their existing clock.
- `colour_var` varies RGB only.
- Flipbooks are at most 64×64 cells, and own images at most 4096 pixels a
  side.
- Blending is limited to the six materials of the table above.

**Order**
- Particles of one emitter are not sorted: the oldest is drawn first.
- With `order`, emitters are sorted by the distance of the emitter. A burst
  emitter's place is the place of its last burst.

**Soft**
- The scene's depth is copied once per emitter. Geometry drawn after that copy
  does not soften it.

**Lit**
- The lights are chosen at one point per emitter. Two bursts of the same
  effect far apart share the lights of their midpoint.
- At most 8 point lights.
- No shadows, no specular, and no tone shoulder.
- Lit only brightens, because the sum of the level's lights is above 1.

**Trail**
- At most 16 copies, with a linear fade.
- The copies are the particle's own path. With a local emitter they move
  rigidly with it.
- The copies count towards `max`.

**Repeat**
- The box is axis-aligned and repeats by translation only.
- Only the shader wraps the particles. The lit centre, the places of
  `on_death` and the order distance use the unwrapped positions.
- Each trail copy wraps on its own, so a trail jumps across the box's faces.

**on_death**
- A death starts at most 64 particles, unaimed. They inherit neither velocity
  nor colour.
- The new burst is born at the step's time: up to 1/60 s early.
- No death is reported for a particle that:
  - is pushed out by `max`;
  - is freed instantly with its emitter;
  - is born and ends within one step.

**Capacity**
- At most 127 effects per level, shared with the retail ones.
- At most 4 sounds and 8 spheres per mode pc effect.

**Physics**
- Mode pc particles follow their ballistic paths through level geometry.
  Depth testing can hide them behind a surface, and `soft` can fade them at
  the intersection. Neither changes their movement. The collision spheres
  test characters against effects and do not bounce particles off scenery.
- In space `local`, gravity runs along the emitter's own Y axis, while the
  collision spheres fall along the world's Y.

### Optional geometry collision for mode pc

Add this when a new effect needs sparks, fragments or drops to respond to
the shape of the level. The existing converted bounce effects already have
their plane response through mode retail.

1. Make collision opt-in per effect. Start with static terrain, point
   particles and one impact per particle. Keep the existing closed-form
   motion for other effects.
2. On the game thread, sweep the segment from the previous position to the
   new position for each eligible particle during its actual time alive in
   the step. Work in world coordinates and start with world-space emitters.
   Reuse the terrain BVH for candidates if its queries fit this use, then
   find the earliest intersection and its surface normal. Check explicitly
   for quick particles crossing thin surfaces between ticks.
3. Store the hit time, position and outgoing velocity from restitution or
   a stop rule. Evaluate motion in two segments and preserve the original
   birth time for visual curves and flipbooks. Sample the appropriate
   segment for each trail copy.
4. Cap collision queries and measure CPU cost in particle-heavy scenes.
   Verify collision-disabled captures, fast crossings and a trail through
   the hit. Moving platforms, local emitters, finite particle radii and
   repeated bounces can follow if effects require them.

### Time and cost

- Time is a float. After many hours in one level, births, flipbooks and trails
  would begin to step; the clock restarts with each level.
- A mode pc effect without `max` grows its pool without bound. A full pool with
  `max` moves the whole pool at each birth.

**Renderer**
- The particle renderer stores each effect's samples for sprite corners and
  colours in a cache of 128 resident tables in one RGBA32F buffer texture.
  Matching curves reuse a table across draws even when effects alternate.
  Draws select the table by texel offset and sample count. A cache miss
  uploads one table and replaces the oldest entry when the cache is full.
  Lights use a separate buffer texture.

## Problems found and fixed in the final review

An independent read of the whole format found these problems, and all were
fixed:

| Problem | Effect before | Fix |
|---|---|---|
| A `cycle` with a tiny on phase | the game thread hung | an on phase of 0.001 s at least, in the reader and in the runtime |
| `on_death` loops through two files | particles regenerated forever and grew without bound | the bridge follows each chain and refuses one that goes round |
| The log's warning for a missing target remembered one effect only | two bad effects flooded the log | the last 8 are remembered |
| Burst particles from one point | `size_var`, `rotation_start`, `spin`, `colour_var` and a random flipbook start were the same for all of them | each particle's number includes its velocity |
| A burst emitter's place was never set | order and lit measured bursts from the world's origin | the place of its last burst |
| `repeat` with `emit_range` / `draw_range` | rain stopped 25 units from the emitter | repeat effects are not ranged |
| `switch` above 127 | read past the game's 128 switches | 0 to 127, checked twice |
| No top to `rate` | a typo could ask for millions of births per step | 100 000 a second at most |
| Names table: an effect name over 16 bytes | the remap never resolved | rejected |
| Names table: a place given by name and by index | the first copy leaked | freed |
| A UTF-8 byte order mark | rejected | skipped |
| The `soft` depth copy | a scissor could cut it | the scissor is off for the copy |
| Tidying the game's effect slots | the bridge could keep using the old slot | move the bridge data and live emitter tags with each effect |
| Soft and lit particle rendering | the depth and light texture bindings could remain set after the draw | restore both bindings and preserve the separate read and draw framebuffers during the depth copy |

## Verification

The captures below used a single NVIDIA RTX 5060 Laptop GPU.

**Regressions.**

- The converted `PTL 22` file in `mode retail` matches all 15 frames of the
  previous converted `PTL 16` baseline. The 410-frame comparison against the
  original disc files belongs to Road A and used the legacy renderer.
- The mode pc test files of `lit`, `trail`, `on_death` and `repeat` are
  identical to their captures before the move to one version (10 frames
  each). The variation test also matches its existing `PTL 22` reference
  in all 10 frames.
- A development `PTL 17` test file moved to `PTL 22` changes in all 10 frames.
  Mode pc now always blends colour between sampled ages, uses velocity for
  per-particle variation, and orders emitters at equal priority by distance.
- The final 64-sample regression at FIRE_R matched the previous output byte
  for byte in all 25 captures, 15 in mode retail and 10 in mode pc.
- A mixed-resolution file at FIRE_R ran one effect at 128 and another at 64.
  A short opacity pulse placed between two 64-sample points appeared in
  2 of 10 captures with the higher resolution.
- Mode pc loaded and ran test emitters in CAST_BUG (Knight Time) and CASTLE
  (The Gauntlet), with 15 captures in each level.
- In CAST_BUG, `slot 156 NamesProbe levels CAST_BUG` in
  `PTLNAMES_PC.TXT` replaced the effect requested by the game's bug light.
  All 15 frames changed when the remap was enabled. The replacement effect
  had no placed emitter of its own. In CASTLE, outside the level mask,
  all 15 frames matched the control without the names file.

### Converted assets against the disc

The current converter passed all 48 PTL/CPT round trips. The engine
integration test matched the original effect and emitter tables in 39 of
39 levels. The table below compares the native PC renderer on converted
assets with the legacy renderer on the original assets on the same GPU.
AVALANCH loaded its converted PTL and CPT.

| Level | Byte-identical frames | Largest RGB channel difference | Most changed pixels in one frame |
|---|---:|---:|---:|
| FIRE_R | 0/15 | 4/255 | 57 |
| CASTLE | 0/15 | 2/255 | 26 |
| AVALANCH | 10/15 | 2/255 | 8 |

With `NUWORLD_PCPTL=off`, the converted files still load and use the legacy
particle renderer. All 45 frames across these three levels matched the
original files byte for byte with that setting.

### Curve sampling benchmark

FIRE_R ran eight mode pc effects with 256 sprites per measured draw. One
fixture changed the curve table between draws. The other reused matching
curves across effects.
The CPU column measures submission time within the particle renderer. The GPU
column uses elapsed-time queries around the same pass. These are medians of
three 24-draw batch means after 16 warm-up draws.

| Curve storage | Samples | Changing tables, CPU / GPU (µs per draw) | Shared table, CPU / GPU (µs per draw) |
|---|---:|---:|---:|
| Uniform arrays | 64 | 4.529 / 0.925 | 4.796 / 1.301 |
| Buffer texture | 64 | 8.958 / 13.756 | 3.071 / 0.927 |
| Buffer texture | 128 | 8.838 / 13.704 | 3.163 / 0.943 |

All 15 captures per fixture matched between storage methods at 64 samples.
The buffer path was more expensive when draws changed tables and cheaper
in the shared-table fixture. The 64- and 128-sample buffer timings were
similar in both fixtures, and the higher sampling rate changed all 15
frames of each. The timings cover particle draws on this GPU.

### Resident curve cache benchmark

The same GPU compared streaming the last table against keeping 128 tables
resident. The timed region covers each particle draw and its table binding
or upload. Each number is the median of three 24-draw batch means. The
stress fixture alternates eight tables with 256 sprites per draw. The
retail fixtures use the levels' converted files and the native renderer.

| Workload | Streaming CPU / GPU (µs per draw) | Resident CPU / GPU (µs per draw) |
|---|---:|---:|
| FIRE_R stress, 64 samples | 27.04 / 26.84 | 3.67 / 0.94 |
| FIRE_R stress, 128 samples | 9.00 / 14.02 | 5.56 / 0.96 |
| FIRE_R converted retail | 4.78 / 12.15 | 2.98 / 1.01 |
| CASTLE converted retail | 6.30 / 14.64 | 4.44 / 0.91 |

All 60 captures matched byte for byte. The draw timings isolate the cache
benefit and vary with the table sequence and driver state.

The full scene render was also timed over the same 30 frames per run in
streaming, resident, resident, streaming order. These ranges span the two
run medians for each configuration. They exclude simulation, presentation
and screenshot encoding.

| Level | Streaming CPU / GPU (ms per frame) | Resident CPU / GPU (ms per frame) |
|---|---:|---:|
| FIRE_R | 0.909–0.954 / 0.491–0.904 | 0.875–0.876 / 0.640–0.812 |
| CASTLE | 1.518–1.565 / 1.581–1.608 | 1.513–1.535 / 1.527–1.563 |

All 34 saved frames per level matched across the four runs. CASTLE showed a
small reduction in GPU scene time. FIRE_R's GPU timings overlapped. These
results support keeping the cache for particle draws and show why the draw
speedup alone cannot predict a gain in overall frame rate.

**Each feature of trail, on_death and repeat against the same file without it:**

| Feature | Result |
|---|---|
| `trail 4 0.04` | about 8 000 pixels lighter, never darker |
| `on_death "Sparky" 2` | about 60 000 pixels lighter |
| `repeat 6 4 6` | the particles wrap round the camera |

**Unit and level tests:**

- `nuworld_test_ptlpc_sim` covers the reader, births, spaces,
  finite runs and bursts, spheres, switches and groups, trail, deaths, loops,
  the names table and the review's fixes.
- `nuworld_test_edunits edptl` passes on 39/39 levels.
