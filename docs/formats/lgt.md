# LGT: level lights

A level's `NAME.LGT` is a list of lights placed by hand. It does **not** light
the level: the level's light is baked into its vertex colours. The lights make
characters, vehicles and chasers match that baked scene. Each object takes, at
its centre, one ambient light, up to three directional or point lights and one
"shade" that darkens.

[NAME_PC.SKY](sky.md) covers the sky, atmosphere and animation of the bound
global sun: a profile can hold the level's global directional light at its
own angles, strength and tint without rewriting the lights. Scene irradiance,
lit materials and shadow casting/receiving are already connected through GSP;
they do not require a future scene-format integration step.

NuWorld's replacement is **`NAME_PC.LGT`**, a text file beside the disc's
`NAME.LGT`, for example `LEVELS/A/CASTLE_C/CASTLE_C_PC.LGT`. It goes in the
data folder or in an overlay, and an overlay may add it only where the disc has
`NAME.LGT`. When it is present and valid the game ignores the disc's `.LGT`.
When it is invalid the log says why, with file and line, and the game reads
the disc's `.LGT` instead. `NUWORLD_LIGHTPC=off` ignores the file.

There are two modes:

- **`retail`**: the lights reach the game's light table in file order and with
  the same values, so the game looks exactly as it did.
- **`pc`** (`lgt 2`, see [below](#version-2-mode-pc)): NuWorld lights
  characters and objects itself.

## Example

```text
lgt 1
mode retail

light {
    name "sun"
    type directional
    scope global
    dir 0 0.8 -0.6
    colour 1 0.9 0.8
    intensity 2
}
light {
    name "torch"
    type point
    pos -4 2.5 6.5
    radius 6
    colour 1 0.4 0.2
    intensity 2
}
light {
    name "cave"
    type shade
    pos 77 -15 -2
    radius 4
}
```

The syntax is the shared text syntax of the [README](README.md#text-files).
Numbers may use exponents (`1e-05`).

## Vocabulary

File level:

| Word | Values | |
|---|---|---|
| `lgt` | `1` | required, the version |
| `mode` | `retail` | optional, `retail` by default |
| `light` | block | repeats; **order matters** (see below) |

Inside `light`:

| Word | Values | Lights | |
|---|---|---|---|
| `name` | text | all, required | unique in the file, case-sensitive |
| `type` | `ambient`, `directional`, `point`, `shade` | all, required | |
| `scope` | `local`, `global` | optional, `local` | only `ambient` and `directional` can be global, at most one of each |
| `pos` | x y z, each within 1,000,000 of 0 | local lights, required | game units; a global light has none |
| `radius` | 0.001 to 1,000,000 | local lights, required | game units; a global light has none |
| `dir` | x y z | `directional`, required | where the light **comes from**: from the lit object towards the light; length 1 (±0.001), not normalised by the reader |
| `colour` | r g b in 0–1 | all but `shade`, required | |
| `intensity` | `1` or `2` | all but `shade`, optional, `1` | multiplies the colour |

A word that does not apply to a light, such as `dir` on a `point` or `pos` on a
global light, is an error.

The types:

- `ambient`: no direction. The global one is the level's base ambient; a local
  one replaces it near its position.
- `directional`: the global one is the level's sun; a local one is a **zone**
  where light comes from elsewhere.
- `point`: light coming from its position.
- `shade`: darkens ambient and directional light near its position.

## What `mode retail` does

Each block becomes one row of the game's `Lights[]`, in file order. The order
matters for three reasons:

- the game searches 16 lights a frame in turn;
- ties go to the earlier light;
- converted files keep the disc's order, so the result is identical.

Values:

- Colours become bytes: ×255, rounded.
- `intensity 2` and `intensity 1` become the game's brightness 6 (×2/255) and
  7 (×1/255).
- `global` lights get flag 4, local lights flag 5.

Retail's limits apply:

- at most 256 lights;
- intensity 1 or 2 only;
- colours from 0 to 1.

The game never reads a global light's position or radius, a shade's colour or
a point light's direction, which is why the file has none of them.

## The disc's `.LGT`

```text
header, 16 bytes, little-endian: i32 count, ambient, directional, point
count records:
  i32  type              0 ambient, 1 directional, 2 point, 3 shade
  f32  pos[3]
  f32  radius_pos[3]     radius control point: radius = |pos - radius_pos|
  f32  radius
  u8   r, g, b           the colour the game uses
  f32  colour[3]         authoring colour copy (unreliable for shades)
  f32  direction[3]      only for types 1 and 2
  i32  globalflag        4 global, 5 local
  i32  brightness        6 = ×2, 7 = ×1
```

Records are 59 or 71 bytes. The header counts are not used by the game, and
shades are not counted.

`tools/lgt_convert.py DISC OUT` converts every level's `.LGT`. It:

- keeps the record order;
- names each light `<type>_<index>`;
- writes numbers with 9 significant digits, which read back to the exact
  float;
- leaves out what the game does not read.

All 37 files of the PAL disc (931 lights) convert, and the game's lighting
results are bit-identical.

## Version 2: mode pc

`lgt 2` accepts everything of version 1, plus the words below.

When the game uses mode pc:

- a file with `mode pc` is always lit in mode pc;
- a `mode retail` file, or the disc's `.LGT` alone, is lit in mode pc only when
  the player sets `[video] pc_lights = true` (off by default);
- `NUWORLD_LIGHTPC=pc`, `retail` or `off` overrides the option.

The disc's `.LGT` is enough for mode pc: the game builds the same model in
memory.

New words:

| Word | Where | Values | |
|---|---|---|---|
| `mode` | file | `retail`, `pc` | |
| `level` | file, block, at most one | | mode pc's rules for the level |
| `falloff` | local light, not `directional` | `smooth` (default), `linear` | `(1 - (d/r)^2)^2` or retail's `1 - d/r` |
| `type spot` | `light`, mode pc only | | a point light in a cone |
| `aim` | `spot`, required | x y z, length 1 | where the cone points |
| `cone` | `spot`, required | inner outer, degrees | half angles: full up to inner, none from outer; 0 ≤ inner ≤ outer ≤ 80, outer above 0 |
| `shadow` | `spot`, `point`; mode pc only | `off` (default), `on` | the light casts shadows |
| `animate` | `light`, mode pc only | `steady` (default), `flicker`, `pulse`, `strobe`, `curve` | how the intensity moves |
| `speed` | `animate` not `steady` | above 0 and up to 1000, default 1 | cycles a second (`flicker`: the pace of its noise) |
| `amount` | `flicker`, `pulse`, `strobe` | 0–1, default 0.5 | how far the intensity goes down |
| `key` | `curve`, repeated | time value | seconds and intensity factor (0 or more); 2 or more, the first at time 0, times rising |
| `while` | `light`, mode pc only | signal name | the light is scaled by the signal, clamped to 0–1 |
| `unless` | `light`, mode pc only | signal name | scaled by 1 − the signal; at most one of `while` and `unless` |

Inside `level`:

| Word | Values | Default | |
|---|---|---|---|
| `sun_scale` | 0 or more | 1 in a `mode pc` file; otherwise retail's sum, 0.99 / 1.66 / 2.33 / 3 for 0 / 1 / 2 / 3+ local directional or point lights | multiplies the global directional light |
| `wrap` | 0–1 | 0.35 | light past the shadow line |
| `rim` | 0–2 | 0.25 | rim light, as a share of the ambient |
| `specular` | 0–1 | 0 | a light highlight from the sun and the points |
| `smoothing` | seconds, 0 or more | 0.15 | how long an object's chosen lights take to settle |
| `points` | 0–8 | not written | written: an object is lit everywhere by the lights chosen at its centre, with at most this many points, and never by the world's lights (below) |
| `shadows` | `on`, `off` | `on` when there is a sun | the sun's shadow maps |
| `shadow_dir` | x y z, length 1 | the sun's direction | towards the light that casts the shadows; writing it turns shadows on in a level without a sun |
| `shadow_colour` | r g b, 0–1 | 0.6 0.6 0.68 | what the level darkens to under a moving object's shadow |
| `shadow_size` | 1024, 2048, 4096 | 2048 | each shadow map's side in texels |
| `shadow_range` | above 0, game units | 30 | how far from the camera shadows reach |
| `hdr` | `on`, `off` | `on` in a `mode pc` file | linear light, exposure and a soft roll-off to white |
| `exposure` | −8 to 8, stops | 0 | multiplies the light by `2^exposure` before the roll-off |
| `bloom` | `on`, `off` | `off` | soft glow around bright scene radiance; requires HDR |
| `bloom_strength` | 0–1 | 0.08 | amount of bloom added before the display curve |
| `bloom_threshold` | 0.01–64 | 1 | brightness threshold in exposed linear light |
| `bloom_knee` | 0–1 | 0.5 | softness of the threshold, relative to `bloom_threshold` |
| `auto_exposure` | `on`, `off` | `off` | GPU exposure metering and gradual adaptation; requires HDR |
| `exposure_key` | 0.01–1 | 0.18 | target geometric-mean scene luminance, in linear light |
| `exposure_min` | −8 to 8, stops | −4 in `mode pc`, −1 otherwise | minimum automatic correction, before the `exposure` bias |
| `exposure_max` | −8 to 8, stops | 4 in `mode pc`, 1 otherwise | maximum automatic correction; must be at least `exposure_min` |
| `exposure_speed` | 0.01–20, inverse seconds | 1.5 | adaptation rate: about 95% of a change in 2 seconds at the default |
| `indirect` | `on`, `off` | `on` | the scene's irradiance volume takes the place of the global ambient |

In mode pc colours and intensities have no upper bound and a file has no
maximum number of lights.

Characters, vehicles, chasers, crates and lit objects are lit per pixel,
wrapped, in NuWorld's own render path (not the legacy VU programs). The light
comes by one of two routes, chosen for each pixel:

- **The level's lights in the world**, wherever the
  [world lights' grid](#world-lights-for-new-scenes) reaches. A pixel takes
  every light listed for its place, with the sums of the second route made
  at the pixel: no cap on the lights of one object, and zones, local
  ambients, shades and points weighed where the pixel is, so a large object
  is lit differently from end to end. Nothing is smoothed in time, because
  the light is already continuous in space.
- **The lights chosen at the object's centre**, described below: outside the
  grid, and everywhere in a level that writes `points`.

Where an object's chosen lights are all the lights that reach it, none of
them is a zone, a local ambient or a shade, and the smoothing has settled,
both routes give the same pixels, with `hdr` on or off. On both routes the
falloff of a zone or a local ambient, the darkest shade and the object's fade
multiply a light's colour as the file wrote it, before that colour goes to
linear light; a point's falloff and a spot's cone multiply it afterwards. A
`lit` scene weighs all of them in linear light instead, so with `hdr on` an
object under a shade or at a zone's edge is darker than the lit floor it
stands on. That difference is older than the first route and is left as it
was: which of the two is wanted on new levels is an open choice.

What the second route computes for each character, vehicle and chaser, at its
centre:

- **Ambient:** the global ambient, replaced in proportion by the strongest
  local ambient's falloff.
- **Sun and zones:** the sun is the global directional light × `sun_scale`. The
  two strongest local directional lights (zones), by falloff × luminance, add
  their own light × falloff; the strongest of them takes the sun's place in
  proportion to its falloff (the sun keeps `1 − falloff`). A zone that gives no
  light (black, switched off by its signal, or at the low point of its
  animation) takes nothing from the sun. Inside the world lights' grid every
  zone listed for the pixel's cell adds its light, and the sun's share is
  decided the same way, per pixel.
- **Points:** they add up. The `points` strongest by luminance × falloff, among
  those reaching within one unit of the centre.
- **All per pixel**, wrapped, in NuWorld's own render path (not the legacy VU programs).
- **Shades:** each multiplies everything by `1 - falloff`; the darkest wins.
- **Smoothing:** the result moves towards the new one with time constant
  `smoothing`, and points fade in and out. A jump of more than 5 units snaps.

Crates and lit objects take the same computation at their own position,
without smoothing. Geometry with baked vertex light never changes.

`NUWORLD_PCLIT=chosen` keeps every object on the second route, to compare the
two; `NUWORLD_PCLIT=parity` is the parity profile, which lights per vertex
with the game's own lights.

### Sun shadows

In mode pc with `shadows on`. The player picks `[video] pc_shadows`: `off`,
`low` (maps of 1024 at most) or `high` (default, the level's `shadow_size`);
`NUWORLD_PCSHADOW=off` overrides it.

- Two cascades around the camera, `shadow_range / 4` and `shadow_range`, each
  with two depth maps: moving objects only, and everything.
- Characters, vehicles, crates and lit objects read the "everything" map and
  darken only the sun's share.
- The level reads the moving-objects map and darkens its baked colour towards
  `shadow_colour`. The level never shadows itself; its baked light already has
  its shadows.
- Backdrops do not cast: a draw that contains the camera and is larger than
  `shadow_range`, such as a sky dome.
- With shadows on, retail's stencil shadow of the player steps aside. The disc
  under the feet stays.
- The game's painted shadows (the `.shd` files under the characters) follow
  `[video] shd_shadows`: `auto` (default) leaves them out where the sun's
  shadows reach (85% of `shadow_range`, where those start to fade), `on` keeps
  them everywhere as the game does, `off` never draws them.
  `NUWORLD_SHD=auto`, `on` or `off` overrides it.

### Spots, animated lights, signals

- A `spot` is chosen like a point light, weighed with its cone. Per pixel the
  light is multiplied by `c²(3 − 2c)`, with
  `c = clamp((cos(angle) − cos(outer)) / (cos(inner) − cos(outer)), 0, 1)`.
- With `shadow on`, at most 16 spots a level. Each frame the 4 nearest the
  camera (lit, within `shadow_range`) get a 1024 perspective depth map. They
  cast the level and moving objects; only NuWorld-lit objects receive.
- A `point` light with `shadow on` shades all around itself: at most 16 a
  level, and each frame the 2 nearest the camera (lit, within `shadow_range`;
  1 with `[video] pc_shadows = low`) get six depth maps of 512, one for each
  way along x, y and z. The casters and the receivers are the spots': the
  level and the moving objects cast, the objects NuWorld lights receive, by
  either of their two routes, and so does a scene's `lit` geometry. The level's
  baked geometry does not: its light is painted, with no lamp in it to take
  away. The other shadowed lights still light, without a shadow, and which
  lights have maps can change as the camera moves.
- A surface that faces away from a shadowed light gets none of it: the
  object's own front is in the way, so `wrap` no longer carries that light
  past the shadow line. A light placed inside a closed model is shut in by
  it, except what is nearer than the maps' near plane (`radius / 200`, at
  least 0.05): put the light outside the lamp's glass.
- The local lights' shadows need `[video] pc_shadows` not `off`, like the
  sun's, and are drawn whether the level's `shadows` word has the sun cast or
  not.
- Animation is a factor `f` on the intensity; `t` is game seconds × `speed`:
  - `flicker`: `1 − amount × noise`, where the noise is smooth, in 0–1,
    different for each light, and made of two layers, `0.65 × noise(4t) +
    0.35 × noise(11t)`: a slow sway and a quick shiver, so `speed` sets its
    pace and is not a count of cycles;
  - `pulse`: `1 − amount × (1 − cos 2πt) / 2`;
  - `strobe`: 1 for the first half of each cycle, `1 − amount` for the second;
  - `curve`: the keys, linear between them, looped from the last time.
- Game time is the vblank count, so a capture repeats the same lights. The
  count the animations read wraps every 2^20 vblanks (about 4.9 hours at
  60 Hz): an animated light jumps once there.
- In a mode pc file a light's `colour` values and its `intensity` go from 0
  up to 1,000,000.
- Signals are those of `port/signals.h`: `game.signal.0` … `game.signal.31`,
  ATS V2 tracks (`EFFECT.TRACK`) and engine values. A signal nobody has made
  yet is 0. A `shade` can be animated and signalled too.

### World lights for new scenes

Baked geometry never changes. For geometry lit per pixel as a whole (the new
`.GSP` scenes' `shading lit`) and for the objects above:

- Each frame up to 512 local lights, in file order, go to a buffer.
- A 64 × 64 grid of 4-unit cells around the camera, on x z, lists the lights
  that reach each cell: at most 31, the strongest at the cell's centre. A
  cell is a column through every height; the disc's levels put at most 25
  lights in one (the hub; no other level passes 11).
- Shaders include `"pcshadow.glsl pcvolume.glsl pctone.glsl pcworld.glsl"` and call
  `pc_world_light(p, n, v)`. The model is the objects' own: zones, local
  ambients, shades, spots and point lights with their shadows, the sun with
  its shadow.
- A scene's pixel outside the grid takes ambient and sun only; an object's
  takes the lights chosen at the object's centre.
- The objects' shader (`pclit.frag.glsl`) includes the same file for the
  lists (`pc_world_cell`) and makes its own sums over them.

Physical GSP materials can also use specular image-based lighting from the
scene's optional [ENVM block](../gsp-spec.md#envm-specular-image-based-lighting).
It binds a linear HDR cubemap with GGX-prefiltered roughness mip levels;
`tools/gsp_ibl.py` prepares these offline from an existing GSP cubemap.
ENVM intensity and rotation belong to the scene, rather than the LGT profile.
For interiors, the optional PROB table adds local box-projected cubemaps.
`tools/gsp_probes.py` prepares their roughness mips and binds capture positions,
world-space influence/projection boxes and edge fade distances. Up to two
local probes blend per physical mesh draw, with ENVM supplying the remainder.
These are authored static captures; the renderer does not capture cubemaps
automatically. See the [PROB layout and authoring example](../gsp-spec.md#prob-local-specular-probes-and-box-projection).
Diffuse irradiance volumes remain independent. Existing baked and classic
Lambert materials keep their current shading unless authored as physical materials.

### Linear light and tone (`hdr`, `exposure`)

With `hdr on`, the complete scene is composed in a linear RGBA16F framebuffer,
including world geometry, characters, effects, water and glass. Colour inputs
are decoded using gamma 2.2; intensity above 1 remains linear. Alpha and data
maps are unchanged. Materials return radiance without a local tone curve.
After scene composition, one display pass multiplies radiance by `2^exposure`,
rolls off towards white on its brightest channel from linear 0.6, and encodes
for the display. HUD, subtitles and fades compose afterwards. MSAA and screen
copies preserve floating-point radiance; screenshots contain the finished image.
`hdr off` retains the RGBA8 renderer and its existing colour arithmetic.
HDR changes the contrast of baked geometry too. It is optional for converted
levels, whose baked colours cannot recover clipped source light; new lit and
emissive content can supply values above 1. Exposure is fixed unless `auto_exposure`
is enabled. HDR monitor output is not implemented; the display image remains SDR.

`NUWORLD_PCHDR=on|off` overrides the level. A level converted from the disc
has the tone only when the player turns on `[video] pc_hdr`.

### Bloom and automatic exposure

Both effects default to off, so existing levels keep their current appearance.
The player's `[video] pc_bloom` and `pc_auto_exposure` toggles enable them when HDR
is active. An explicit `bloom` or `auto_exposure` word in the level block takes
precedence over that toggle. `NUWORLD_PCBLOOM=on|off` and
`NUWORLD_PCAUTOEXPOSURE=on|off` override the file and toggle, while HDR being off
always disables both effects. The numeric level parameters apply to every enable
path. No changes to GSP textures or to the GSP version are needed.

For example, new content can opt in explicitly:

```text
lgt 2
mode pc
level {
    hdr on
    bloom on
    bloom_strength 0.08
    bloom_threshold 1
    bloom_knee 0.5
    auto_exposure on
    exposure 0
    exposure_key 0.18
    exposure_min -2
    exposure_max 2
    exposure_speed 1.5
}
```

The example shows the header and level settings; retain or add the scene's
`light { ... }` blocks. Numeric effect controls require an LGT 2 level block.
A converted profile can keep `mode retail` with an `lgt 2` header; the effects
then apply when PC lighting and HDR are active.

Metering samples only the visible, resolved linear scene, before bloom, the display
curve and UI. A 128 × 128 stratified grid with four samples per cell measures
logarithmic luminance; mip reduction produces its geometric mean. The automatic
correction in stops is `clamp(log2(exposure_key) - mean(log2(luminance)),
exposure_min, exposure_max)`. Luminance has a floor of `1e-4` so a black image
remains finite. The effective exposure is `2^(exposure + adapted correction)`;
`exposure` therefore remains an artistic bias, rather than being canceled by the
meter. Converted lighting profiles have narrower default bounds to retain their
original contrast; authors can override either bound.

Two 1 × 1 GPU textures retain the adapted correction. It approaches the target
with `1 - exp(-exposure_speed × dt)`, using scene time, so redraw frequency does
not change adaptation and rendering the same instant again does not advance it.
A new level, camera cut, backward clock, discontinuity over one second or
re-enabling adaptation initializes from the new scene instead of retaining a
stale exposure. No CPU pixel readback is used.

Bloom extracts bright radiance using the current exposure and a soft threshold,
before downsampling, so small emitters contribute their light. A half-resolution
RGBA16F pyramid of at most six levels is downsampled and tent-upsampled. Each
upsample mixes equally with the finer level, keeping the result normalized.
`bloom_strength × bloom radiance` is added to the scene before exposure and the
single display curve. Exposure is metered before bloom, preventing feedback.
Neither effect modifies the linear frame history, alpha, depth or stencil.
HUD, menus, subtitles and fades are composed afterwards and do not enter metering
or bloom. Disabled effects issue no effect draw calls; their resources are made
only when needed.

### Indirect light (`indirect`)

A `.GSP` scene can carry an irradiance volume (its `IRRV` and `IRRP` blocks):
probes on a grid, each the light reaching a surface as a function of its
normal. Where the volume has data it replaces the level's global ambient, for
the scene and for objects; local ambients, shades and direct lights stay.

- A new scene's volume always lights, unless the level says `indirect off`.
- A converted scene's volume (`IRRV` flag bit 0) lights only with
  `[video] pc_indirect`.
- `NUWORLD_PCINDIRECT=on|off` overrides both.

The volume is baked, never written by hand:

```text
nuworld_irrv_bake <scene.GSP> -o <scene.irrv> --sky r g b [--cell c] [--rays n] [--max-probes n]
```

`--sky` is what a ray that hits nothing sees: the level's global ambient.
`--sky-file NAME_PC.SKY` gives the level's [sky profile](sky.md#irradiance-bake-integration)
instead: its gradient along each ray, and its sun when the profile asks. A
ray that hits sees the surface's vertex colour times its material's mean
texel. The `.irrv` file holds the two blocks, each with a 16-byte header (id,
version, flags, size) before its bytes; the scene tools embed them in the
`.GSP`. The same scene and options always give the same bytes.

#### Indirect light that follows the sky

A volume is the light of one moment, the sky its bake was given. When that
sky is a profile's gradient, the bake can also keep, for every probe, what
each of the sky's four colours gave it: the gradient's zenith, horizon and
ground, and the sun. These are the volume's **responses**, two more blocks
after the volume's own ([`IRRM` and `IRRR`](../gsp-spec.md#indirect-light-that-follows-the-sky-irrm-and-irrr)).
With them the game weighs the probes again for the colours the sky has now,
so the indirect light dims at dusk, reddens with the horizon and flashes
with a storm, with no other bake.

```text
nuworld_irrv_bake <scene.GSP> -o <scene.irrv> --sky-file NAME_PC.SKY [--responses | --no-responses]
```

- With neither switch the tool keeps the responses when the profile has a
  drive on one of the gradient's colours, or, with the sun in the bake, on
  the sun's strength, tint or elevation: a sky that never changes needs none.
- `--responses` keeps them anyway, `--no-responses` never. `--responses`
  needs `--sky-file`: a uniform `--sky` has no parts to follow.
- The volume's own two blocks are the same bytes with or without them.

In game nothing is to be set. A level whose scene carries responses and
whose sky profile applies has them used; `NUWORLD_SKYPC=off`, no profile, or
a scene without the blocks gives the volume of its one moment, as before.

- The sun's colour is the level's sun as it lights now (the light's own
  animation and the profile's strength and tint included), when the profile
  says `bake { sun on }`; 0 when the sun is out or under the horizon.
- With the sky as the bake had it, the baked volume is used as it is and
  nothing is drawn.
- Otherwise the probes are weighed on the GPU, the whole grid in one draw,
  only when a colour has moved by more than 1/256 of itself since the last
  time, and once more when the sky comes to rest: steps too small to see
  while it moves, the exact answer when it stops.

What it does not follow is in the limits below.

## Completion, limits and known issues

The supported LGT 1/2 contract and its core implementation are complete:
conversion and retail parity, native PC object lighting, scene lighting,
sun, spot and point-light shadows, animated/signalled lights, irradiance baking and runtime
volumes, full-scene floating-point HDR, bloom and automatic exposure. GSP
already supplies lit geometry, irradiance and shadow casting/receiving.
Those connections are implemented and are not an outstanding dependency.
This completion statement does not mean every planned extension exists or
that the implementation is free of defects.

### Features still outside the implementation

- Baked level geometry receives no shadow from a spot or a point light;
  objects and `lit` scene geometry do.
- Indirect light follows the **colours** of the [SKY](sky.md) gradient and
  of the sun at run time (the volume's responses, above). It does not follow
  what the responses hold fixed:
  - a sun that **moves across the sky**: the sun's part of the indirect
    light stays where the bake had the sun, scaled by the sun's colour now,
    and goes when the sun sets. A sun under the horizon at the bake leaves
    no part to scale;
  - a drive on the gradient's `power`: the sky drawn changes shape, the
    indirect light keeps the shape of the bake;
  - a uniform `--sky r g b` bake, and so the level's global ambient: these
    have no responses;
  - light bouncing off surfaces. A ray's hit shows the surface's own stored
    colour, whatever the sky; in a converted level that colour is the
    original baked light, which no sky changes.
- Automatic conversion during installation remains deferred.
- The lighting path is native in mode PC. Mode retail still uses the
  original path. Fog, blur, haze and glows have native passes of their own
  since the [surface migration](../render-surfaces.md) (`[video] pc_effects`,
  on by default); the game's original passes stay as the reference route.
  Completing LGT does not retire the original renderer throughout the game.

### Runtime and quality limits

| Area | Current limit / consequence |
|---|---|
| Object lighting | Inside the world lights' grid: every light listed for the pixel's cell, with the grid's own limits (next row but one). Outside it, or with `points` written: one global sun, two selected local directional zones and up to eight point/spot lights per object, selected around its centre. One sun a level either way |
| Smoothing | Only for the lights chosen at an object's centre: 1024 object-light states. From 768 in use, a new object first has the table give back the states of objects not lit for 120 frames; an object lit in every frame keeps its state and its smoothing. Only past 1024 objects lit in one same frame is one more lit without smoothing, and any further one drawn with the lights of the object drawn before it |
| World lights' grid (scenes and objects) | First 512 local lights in file order; 64×64 grid of four-unit cells around the camera (128 units each way on x and z, every height), strongest 31 lights per cell; outside that grid a scene takes only global ambient and sun |
| Sun shadows | Two camera cascades, finite range and 1024/2048/4096 maps; finite-resolution shadow artifacts remain possible |
| Spot shadows | At most 16 shadow-enabled spots in a level, four active 1024 maps selected near the camera; remaining spots still light without those shadow maps |
| Point light shadows | At most 16 shadow-enabled point lights in a level, two active near the camera (one on `low`), six 512 maps each, redrawn every frame; the rest light without shadows. A skinned character is drawn into all six maps of each light, since it carries no bounds to leave it out by; rigid draws go only where their bounds reach. Measured cost under *Verification* |
| Converted world | Baked vertex lighting remains baked. Dynamic object shadows can darken it; moving the sun cannot reconstruct or remove the original baked illumination/shadows |
| Irradiance | Static first-order SH, mean texture colour, initially visible opaque geometry; transparent/cutout blockers and moving doors/platforms are approximations, not a dynamic light solution |
| Irradiance responses | A volume with responses takes three times the GPU memory of one without (the baked probes, the responses, the probes as weighed: 96 bytes a probe in place of 32) and 64 more bytes a probe in the file. Weighing costs one draw over the grid when the sky's colours move (timings under *Verification*) |
| Irradiance density | The baker widens grid cells to meet its probe budget; larger levels lose spatial detail unless the budget increases |
| Baker texture support | BC7/cubemap texture means are not decoded by the baker; it reports the skipped meshes and uses mid-grey for those means |
| HDR | Linear RGBA16F scene HDR, bloom and automatic exposure exist; HDR10/scRGB monitor output does not. Converted textures/vertex colours cannot regain highlights already clipped in their source data |
| Visual defaults | Wrap/rim/specular, HDR, exposure and shadow colour still need artistic approval on the intended levels; passing a technical test does not establish that an enhanced look is desirable |

### Baker input validation

The small-budget hang is fixed in `NuIrrvBakeBegin`
(`src/port/irrvbake/bake.c`). The baker computes the scene's minimum grid
before widening its cells: two probes on a flat axis and at least three on
an axis with nonzero extent. A planar scene needs at least 18 probes; a
scene with extent on all three axes needs at least 27. A smaller nonzero
`--max-probes` budget is rejected with a diagnostic, rather than hanging or
growing the grid to infinity. Zero keeps the default budget of 262,144.

`--cell` must be finite and positive, or zero to select the default spacing
of 2. Negative, NaN and infinite spacing are rejected. Grid sizing checks
dimension conversions and products before they can overflow; subnormal
spacing cannot stall cell growth. Unrepresentable cell sizes, bounds or
probe coordinates produce an error instead of an invalid volume. Valid
normal input retains the existing grid growth and bake output.

Regression coverage includes budgets 1–17, the planar boundary 18, the
three-axis boundary 26/27, default/clamped budgets, invalid spacing,
subnormal spacing and overflowing probe coordinates. The CTest has a
15-second timeout so a future looping regression fails promptly. CLI checks
of the one-triangle fixture reject budgets 1, 7, 8 and 17 and successfully
bake at 18 and 64; the 64-budget output matches the previous bake byte for
byte. This correction does not change runtime lighting or the GSP format.

### Which extensions are worth doing?

The recommendations below are engineering choices for this engine and its
Intel/OpenGL 3.3 target, not measured performance claims for unimplemented code.

**Point-light shadows: done, as an optional, bounded feature** (the `shadow`
word on a `point` light, above). They share the spots' depth texture, as
tiles after the spots' layers, so no shader gained a sampler. What could
follow, in the order the measurements suggest: bounds for skinned draws, so a
character far from a lamp is not drawn into its maps (about four draws in ten
at the place measured); keeping a light's maps from one frame to the next
while nothing near it moves; a third or fourth light once those two are in.

**Indirect light: the sky's colours are followed; improve the offline bake next.**
The SKY gradient is connected (`--sky-file`) and its colours and the sun's
are followed at run time by the volume's responses. Expose density/invalid-probe diagnostics,
and add alpha-aware cutout occlusion or better probe visibility where captures
show leaks. Increase probe density where detail is actually lost. Sampling
texture detail or using higher-order harmonics should follow visible examples
that the present mean-colour/first-order model cannot represent. These changes
can improve authored lighting without a recurring ray-tracing cost each frame.

Fully dynamic GI is a separate renderer feature, not a small switch on this
baker. For example, NVIDIA's [DDGI algorithm](https://github.com/NVIDIAGameWorks/RTXGI-DDGI/blob/main/docs/Algorithms.md)
updates irradiance and distance information with GPU rays; that implementation
expects [a ray-tracing-capable API and acceleration structures](https://github.com/NVIDIAGameWorks/RTXGI-DDGI/blob/main/docs/Integration.md).
This is one possible technique, not a requirement for every dynamic GI method.
For NuWorld's current target, defer that work until a new level demonstrates
a need that the responses do not meet. A sun that crosses the sky is the
first such need: a handful of sun directions baked as further responses and
blended by the sun's angle would extend the present mechanism without rays
at run time. For a small number of door states, explicit baked scenarios and
blending may be a more suitable intermediate feature. None of these removes
light already baked into converted vertex colours.

### Review of 2026-12-06

Two independent read-throughs of the lights' and the sky's code (reader,
evaluation, both object routes, world grid, shadow maps, volume, baker),
each finding then checked against the code before anything was changed.

**Defects found and fixed**

| Defect | Effect before | Fix, and how it is covered |
|---|---|---|
| Lamps' shadows without sun shadows, as the first shadow frame of a run | The shadow pass had no framebuffer of its own yet, bound the window's and switched its colour output off: the window would show nothing from then on | The framebuffer is made before it is bound. Read in the code, not seen on screen: captures read an internal target and do not show it. A level made for it (six shadowed point lights, `shadows off`) captures the same with both builds |
| A shadowed spot of radius 0.05 or less | Near plane at or past the far plane: an infinite or inverted projection | The near plane stays inside the reach. By reading |
| World lights: a dark zone took the sun | A zone switched off by its signal, or black, still removed the sun inside the grid, and two overlapping zones shared the sun otherwise than for the chosen lights | Both shaders choose the zone by falloff × luminance, as the chosen route does. `pclit-gl` passes; captures unchanged |
| Reader: values whose products are not numbers | `speed 1e36` gave NaN after minutes; `colour` × `intensity` had no ceiling; a radius near 0 gave an infinite `1 / radius`; huge positions overflowed the grid's cell index | Refused at load: `speed` up to 1000, `radius` 0.001 to 1,000,000, `pos` within 1,000,000, `colour` and `intensity` up to 1,000,000 in mode pc. The 37 converted disc files are far inside (radius 0.72 to 65, positions under 277, no `speed`); the retail suite (`edlgt`) reads all 37 as before and refuses three fixtures made for the bounds |
| Volume weighed under a wireframe debug view | Only the triangle's outline was written: garbage indirect light until the sky next moved | The pass sets its own fill mode. `pcvolume-gl`, which fails without the fix |
| A scene's volume handed over again with its serial | The pass drew into the textures of before, the shaders read new, empty ones | The target is re-attached at every hand-over. `pcvolume-gl`, which fails without the fix |
| A frame drawn twice between two game steps counted as "the sky came to rest" | A sky driven at every step was weighed at every step, the throttle defeated (cost only) | A redraw of the same hand-over is told apart. `pcvolume-gl`, which fails without the fix |
| A volume the GL cannot draw into switched the feature off for the session | Later, valid volumes never followed the sky | The failure is the one volume's. By reading |
| Bake: a very small sun lost its light | The disc test used a cosine, which a float cannot tell from 1 for small angles: at `diameter` 0.53 one disc ray in 64 could count as outside, at 0.1 one in six, at 0.04 nearly all | The bake's rays measure the angle by the chord. All 64 inside from 20 down to 0.003 degrees, three sun directions; `skypc` covers 0.04 |
| Bake tool: a lights file whose sun's `colour` × `intensity` × `sun_scale` overflows | An infinite sun baked into every probe | Refused. Found by mutating texts (below); `skypc` |
| More than 128 lit objects | The table of per-object lights had 128 places, kept for the whole level and never given back: past them, all objects but one were drawn with another object's lights | 1024 places, and those of objects no longer lit are given back (limits table). The retail suite lights 600 objects in a frame and 900 others later, each with its own lights, and one object lit throughout keeps its smoothing; the test fails with 128 places and with 1024 places never given back. Eight scenarios pixel-identical before and after |
| A frame with a lit scene and no lit object | The lights' grid was laid around the world's origin and no shadow was cast: a `shading lit` scene lost its local lights past 128 units from the origin, and its shadows, whenever no lit object was in the frame | One rule for the grid and the shadows (`nw_pcworld_view`): the first lit draw's view as before; with none, the view most of the PC scene is drawn in. The retail suite covers the rule; four scenarios built with and without it are pixel-identical (all have a lit object in frame) |
| The clock read more than once in a game step | Animations and the sky's drives were keyed on the vblank count, which the clock's own thread advances while the game runs: in a step that straddled a vblank some objects were evaluated one vblank later than others, and the sun's shading, shadows and disc could be one step apart for a frame | The count is read once a step (`nw_game_step_edges`), until the game hands its frame over. By reading, and captures identical with and without it; a stepped clock (captures) never showed it, and the real-time case has no test |
| A sampler unit shared by two sampler types | The objects' shader had its layered texture and the volume's fourth texture on unit 10. OpenGL calls a draw with such a program an error; the two drivers used here drew it all the same | The layered texture moved to unit 19. `pclit-gl` and the captures as before |
| Bake tool: `--cell 0.5x`, `--rays abc`, `--sky nan 1 1` accepted | Silent defaults or NaN into the bake | Refused with a message; `--threads` added to the usage text |

The text readers were also run against mutated files under the address and
undefined-behaviour sanitizers: 400,000 texts through the sky profile's
reader and evaluation and through the tool's reader of a lights file's sun;
5,479 were taken as profiles, every evaluated state finite and inside its
ranges for fourteen kinds of signal value (absent, NaN, infinite, huge
included), no sanitizer report. The game's own lights reader was read, not
mutated: it links the game.

After the fixes: `gsp`, `gsp-maps-gl`, `postfx-gl`, `pcsky-gl`, `pcfx-gl`,
`pclit-gl`, `pcvolume-gl`, `skypc`, `irrvbake`, `settings` and the lights'
retail suite (`edlgt`: 37 files, 931 lights, 28,416 samples, none bad, 26
malformed fixtures refused) pass; eight scenarios (retail
mode, five levels in mode pc, HDR, a volume following a sky), ten frames
each, are pixel-identical before and after, on one GPU. That comparison
held through every fix but the last two; by then the PC models' work, going
on in the same tree, had changed pixels of its own, so for those two the
comparison is with the old models (`NUWORLD_MODELPC=off`: the tree before
all of these fixes and the tree after them are pixel-identical, retail mode
and mode pc) and, with the PC models, builds made back to back with and
without each fix (identical).

**Known and not fixed**

- **Which view the shadows and the grid follow** when an object is lit:
  the camera of the first draw that carries PC lights, as the level is drawn
  before what is laid over it. If a secondary view ever drew a lit object
  before the level's own, the level's view would have neither grid nor
  shadows that frame. Not seen in play; the draw order was not surveyed.
- **An object scaled to exactly nothing** gives the objects' shader a
  division by zero in its view vector (rim and specular); the C side guards
  the same case.
- **The grid's cell buffer** has 131,072 texels; OpenGL 3.3 promises 65,536
  and the limit is not asked. Every driver of the last decade has far more.
- **Values past what a half float holds** (65,504) in a scene's volume
  become infinite in the textures; the reader takes any finite value. The
  baker does not write such values.

### Verification and remaining uncertainty

- Current targeted tests pass: `gsp`, `gsp-maps-gl`, `irrvbake`, `postfx-gl`,
  `pclit-gl`, `pcvolume-gl`, `skypc` and `settings`. The baker regression tests now cover the small-budget and
  finite-grid boundaries above; `gsp` and `irrvbake` pass after the correction.
- The current `edlgt` run checks all 37 PAL files / 931 lights, 28,416 PC
  lighting samples and 296/296 smoothing convergence cases; zero bad samples,
  37/37 PC file conversions reproduced and 22 malformed fixtures rejected.
- A current WESTERN GSP/material fixture verifies indirect light in game:
  three clean captures at frame 200; enabling its volume changes 161,313
  pixels, while absent volume with the option enabled matches disabled
  indirect light exactly. This is one controlled scene, not all-level proof.
- Indirect light that follows the sky (2026-12-06). `irrvbake`: a volume
  baked under one sky and weighed to another equals a bake under that other
  sky within 2e-5 on every coefficient of every probe; the probes are the
  same bytes with and without responses, at 1, 5 and 16 threads. `pcvolume-gl`
  reads the weighed textures back from the GPU and compares each number with
  the formula (relative 1e-3), through a sky at the bake's moment, moving,
  at rest, absent, and through changes of volume; two deliberate faults in
  the shader (another response component, every slice into layer 0) fail it.
  `gsp` covers the two blocks' reading and their five refusals.
- The same in game, on one GPU: a farm scene of 185×7×195 probes baked at
  day and played under a dusk profile, against the same scene baked at dusk.
  Over ten frames at 640×256 the followed volume differs from the rebake on
  3,576 pixels, by 1/255 at most; the volume without responses differs on
  178,934 pixels, 176,536 of them by more than 2, up to 111. Under the bake's
  own sky, and with the sky profile off, a scene with responses and one
  without give the same pixels.
- Paths that have no responses are unchanged: six captures, in retail mode
  and in mode pc (with and without HDR, a volume with a sky profile, a water
  scene), are pixel-identical before and after the change, on one GPU.
- Cost. That bake takes 5.1 s without responses and 5.8–6.0 s with them (16
  threads); its file grows from 16.2 MB to 32.3 MB. One weighing on an Intel
  integrated GPU, timed in the test with a forced finish on a machine that
  was not idle: 1.1–1.5 ms for that grid, 0.6–1.0 ms for 64³, 0.4–0.6 ms for
  32×12×96. **Not measured**: the weighing inside a game frame, and a sky
  driven continuously in game (the captures hold one profile state a run).
- Objects in the world's lights (2026-12-05). `pclit-gl` draws the objects'
  real shader both ways on one quad: three points, a spot, the sun and the
  ambient with wrap, rim and specular differ by 6e-08 between the two routes;
  24 lamps give 24/8 of what eight give; a zone, a local ambient and a shade
  match the formula above at the pixel, in display space and in linear light;
  outside the grid the pixels are the chosen route's.
- The same in game, mode pc forced on twelve disc levels, one GPU, ten
  frames each (197–201 and 497–501), the world's lights against
  `NUWORLD_PCLIT=chosen`:

  | Level | Pixels that differ, ten frames together | Largest difference, of 255 | Past 2 |
  |---|---|---|---|
  | western, water | 0 | 0 | 0 |
  | volcano, coral, hub | 1–2 | 1 | 0 |
  | fire_r | 24 | 2 | 0 |
  | snow | 41 | 1 | 0 |
  | farm | 298 | 1 | 0 |
  | jungle | 3,804 | 3 | 1 |
  | seashell | 4,148 | 4 | 21 |
  | space_b | 8,696 | 21 | 4,275 |
  | castle | 43,110 | 18 | 10,673 |

  With `NUWORLD_PCHDR=on`: castle 40,045 pixels, largest 12, 8,848 past 2;
  hub and western 0. Castle (9 zones, 5 shades, 55 points) and space_b (one
  zone, 4 points) differ because zones, local ambients and shades are weighed
  at each pixel and no longer once at the object's centre: with `smoothing 0`
  the pixels are the same, so smoothing is not the cause. These levels are
  the disc's, converted in memory, and the captures do not single out an
  object with more than eight points on it: the removed cap itself is shown
  by `pclit-gl` only, not yet by a level made for it.
- What the change leaves alone, same GPU, byte for byte: the chosen route
  against the build before the change (castle with `hdr` off and on, hub); a
  `lit` GSP scene with `hdr on` (water); default settings (mode retail) on
  castle.
- Cost on the Intel GPU: whole 3,000-frame runs alone, mode pc, three rounds,
  seconds, world / chosen: castle 32.8 / 31.5, 32.3 / 33.4, 22.9 / 23.5; hub
  36.1 / 35.8, 33.9 / 35.7, and a third round disturbed by other work on the
  machine; western 35.1 / 33.5, 52.8 / 24.2 (an outlier), 27.2 / 24.2. Castle
  and hub show no cost above the noise. Western may be slightly slower and
  the runs do not settle it: the machine was shared, and a measurement on an
  idle machine is owed.
- Point lights' shadows (2026-12-05). `pclit-gl` draws an object and a
  small square in front of it into a light's six maps with the game's own
  depth shader, at the tiles `pcshadow_point.c` gives, then lights the object
  through the world's lists: every pixel behind the square is dark and every
  other pixel is as lit as without a shadow, for six lights that each see the
  object through another of the six views, on the first and the second
  light's tiles. A wrong view in the shader, or no depth bias, fails it.
  `edlgt` checks the word (accepted on a `point` in mode pc, refused on an
  ambient or a shade and in mode retail) and the renderer's list.
- The same in game, castle with a test lamp beside the first crate and
  `shadow on` on it and on the two candles: against the same file without
  shadows, the crate's far side and part of the player go dark, 2,475 pixels
  in frame 200, by both of the objects' routes (23,626 and 23,623 pixels over
  ten frames). Nothing else in the frame changes: the level there is baked.
  A `lit` scene takes the same lookup in its shader, and no capture here
  shows it: no scene at hand had `lit` geometry near a lamp.
- What point shadows leave alone, same GPU, byte for byte against the build
  before them: castle, hub and western in mode pc, castle in mode retail,
  the water scene with `hdr on`, the test lamp's file without `shadow`, and
  the shadowed file with `NUWORLD_PCSHADOW=off` against the plain one.
- Cost on the Intel GPU, the shadow pass alone, timed between two `glFinish`
  at that place in castle: 2.4 ms a frame for two lights, 840 draws, of which
  324 are the 27 skinned draws going into all twelve maps. One light alone
  was not timed. A level that writes no `shadow on` on a point light pays
  nothing.
- A defect found on the way and corrected: the shadowed spots were listed
  for the renderer only when the sun cast no shadows, so in a level with a
  sun a spot's `shadow on` did nothing. They are listed either way now, and
  `edlgt` checks a shadowed lamp beside a casting sun. No capture of a
  shadowed spot under a sun was made.
- The earlier lighting-only campaign reported 66/74 captures passing, with
  residual filtering/mean-rule/isolated-pixel differences. It predates the
  latest GSP/HDR changes and has not been rerun as an all-level campaign in
  this review. Do not present it as a current score or claim those remaining
  visual cases are closed without new captures.

No blocking LGT gameplay defect was observed in these checks. This is scoped
verification, not an exhaustive audit of every input, level, GPU or optional
effect; the missing extensions above remain, while the reproduced baker
small-budget defect is corrected.

## Reference code

| Path | What |
|---|---|
| `src/port/lightpc.c` | the reader, the checks, the fill of the retail table, the model from the disc |
| `src/port/lightpc_eval.c` | mode pc: evaluation, choice, smoothing, the lights of scene draws |
| `gfx/pclit.h`, `gfx/pclit_rec.c`, `gfx/pclit.c`, `assets/shaders/pclit.*.glsl` | mode pc's own render path |
| `src/port/lightpc_anim.c` | animation and signals: each light's live factor |
| `gfx/pcshadow.c`, `assets/shaders/pcshadow.glsl` | the sun's cascades, the spots' and the point lights' shadow maps |
| `gfx/pcshadow_point.c` | a point light's six views and their tiles in the spots' texture |
| `gfx/pcworld.c`, `gfx/pcworld_bin.c`, `assets/shaders/pcworld.glsl` | the world lights' buffer and grid |
| `gfx/gl.c`, `gfx/backend.c`, `assets/shaders/pctone.glsl`, `assets/shaders/present.frag.glsl` | material colour boundaries, linear scene composition and the final exposure/tone pass |
| `gfx/postfx.h`, `gfx/postfx.c`, `assets/shaders/post*.glsl` | GPU bloom, metering and temporal exposure adaptation |
| `tests/c/test_postfx_gl.c` | GPU regression tests for metering, adaptation, bloom and final composition |
| `gfx/pcvolume.h`, `gfx/pcvolume_rec.c`, `gfx/pcvolume.c`, `assets/shaders/pcvolume.glsl` | the irradiance volume: hand-off, upload, lookup |
| `gfx/pcvolume.c`, `assets/shaders/pcvolmix.*.glsl`, `nw_skypc_volume` in `src/port/skypc.c` | the volume weighed again for the sky's colours now |
| `tests/c/test_pcvolume_gl.c` | GPU test of the weighing against its formula |
| `src/port/irrvbake`, `tools/irrv_bake.c` | the irradiance bake |
| `port/patches/99-lightpc` | the bridge in `LoadLights` |
| `tools/lgt_convert.py` | the converter from the disc's `.LGT` |
| `tests/c/test_edunits.c`, mode `edlgt` | the parity check against the disc |
| `tests/c/test_pclit_gl.c` | GPU test of the objects' two routes: the world's lights against the chosen block; a point light's shadow through its six views |
