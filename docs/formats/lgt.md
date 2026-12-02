# LGT: level lights

A level's `NAME.LGT` is a list of lights placed by hand. It does **not** light
the level: the level's light is baked into its vertex colours. The lights make
characters, vehicles and chasers match that baked scene. Each object takes, at
its centre, one ambient light, up to three directional or point lights and one
"shade" that darkens. The analysis, in Italian, is in
[../lgt-format.md](../lgt-format.md), and the full specification in
[../lgt-spec.md](../lgt-spec.md).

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
| `pos` | x y z | local lights, required | game units; a global light has none |
| `radius` | r > 0 | local lights, required | game units; a global light has none |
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
  f32  radius_pos[3]     the editor's radius handle: radius = |pos - radius_pos|
  f32  radius
  u8   r, g, b           the colour the game uses
  f32  colour[3]         an editor-only copy (wrong for shades)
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
results are bit-identical: see [../lgt-spec.md](../lgt-spec.md), paragraph 6.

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
| `shadow` | `spot` | `off` (default), `on` | the spot casts shadows |
| `animate` | `light`, mode pc only | `steady` (default), `flicker`, `pulse`, `strobe`, `curve` | how the intensity moves |
| `speed` | `animate` not `steady` | above 0, default 1 | cycles a second |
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
| `smoothing` | seconds, 0 or more | 0.15 | how long an object's light takes to settle |
| `points` | 0–8 | 8 | point lights per object, lit per pixel |
| `shadows` | `on`, `off` | `on` when there is a sun | the sun's shadow maps |
| `shadow_dir` | x y z, length 1 | the sun's direction | towards the light that casts the shadows; writing it turns shadows on in a level without a sun |
| `shadow_colour` | r g b, 0–1 | 0.6 0.6 0.68 | what the level darkens to under a moving object's shadow |
| `shadow_size` | 1024, 2048, 4096 | 2048 | each shadow map's side in texels |
| `shadow_range` | above 0, game units | 30 | how far from the camera shadows reach |
| `hdr` | `on`, `off` | `on` in a `mode pc` file | linear light, exposure and a soft roll-off to white |
| `exposure` | −8 to 8, stops | 0 | multiplies the light by `2^exposure` before the roll-off |
| `indirect` | `on`, `off` | `on` | the scene's irradiance volume takes the place of the global ambient |

In mode pc colours and intensities have no upper bound and a file has no
maximum number of lights.

What mode pc computes for each character, vehicle and chaser, at its centre:

- **Ambient:** the global ambient, replaced in proportion by the strongest
  local ambient's falloff.
- **Sun and zones:** the sun is the global directional light × `sun_scale`. The
  two strongest local directional lights (zones) replace it in proportion to
  their falloff.
- **Points:** they add up. The `points` strongest by luminance × falloff, among
  those reaching within one unit of the centre.
- **All per pixel**, wrapped, in NuWorld's own render path (not the legacy VU programs).
- **Shades:** each multiplies everything by `1 - falloff`; the darkest wins.
- **Smoothing:** the result moves towards the new one with time constant
  `smoothing`, and points fade in and out. A jump of more than 5 units snaps.

Crates, objects and the scenes' lit materials take the same computation at
their own position, without smoothing. Geometry with baked vertex light never
changes.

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
- Animation is a factor `f` on the intensity; `t` is game seconds × `speed`:
  - `flicker`: `1 − amount × noise(t)`, smooth noise in 0–1, different for
    each light;
  - `pulse`: `1 − amount × (1 − cos 2πt) / 2`;
  - `strobe`: 1 for the first half of each cycle, `1 − amount` for the second;
  - `curve`: the keys, linear between them, looped from the last time.
- Game time is the vblank count, so a capture repeats the same lights.
- Signals are those of `port/signals.h`: `game.signal.0` … `game.signal.31`,
  ATS V2 tracks (`EFFECT.TRACK`) and engine values. A signal nobody has made
  yet is 0. A `shade` can be animated and signalled too.

### World lights for new scenes

Baked geometry never changes. For geometry lit per pixel as a whole (the new
`.GSP` scenes' `shading lit`):

- Each frame up to 128 local lights, in file order, go to a buffer.
- A 64 × 64 grid of 4-unit cells around the camera, on x z, lists the lights
  that reach each cell: at most 15, the strongest at the cell's centre.
- Shaders include `"pcshadow.glsl pcvolume.glsl pctone.glsl pcworld.glsl"` and call
  `pc_world_light(p, n, v)`. The model is the objects' own: zones, local
  ambients, shades, spots with shadows, the sun with its shadow.
- A pixel outside the grid takes ambient and sun only.

### Linear light and tone (`hdr`, `exposure`)

With `hdr on`, what is lit per pixel is lit in linear light: colours,
textures and vertex colours are decoded (gamma 2.2; the part of a colour above
1 is intensity and stays linear), the result is multiplied by
`2^exposure`, rolls off towards white on its brightest channel from 0.6
linear, and is encoded for the display. The frame stays 8-bit and the tone is
applied in each shader, so nothing else on screen changes. `hdr off` keeps
the game's units and clips at 1, as before.

`NUWORLD_PCHDR=on|off` overrides the level. A level converted from the disc
has the tone only when the player turns on `[video] pc_hdr`.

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

`--sky` is what a ray that hits nothing sees: the level's global ambient. A
ray that hits sees the surface's vertex colour times its material's mean
texel. The `.irrv` file holds the two blocks, each with a 16-byte header (id,
version, flags, size) before its bytes; the scene tools embed them in the
`.GSP`. The same scene and options always give the same bytes.

## Reference code

| Path | What |
|---|---|
| `src/port/lightpc.c` | the reader, the checks, the fill of the retail table, the model from the disc |
| `src/port/lightpc_eval.c` | mode pc: evaluation, choice, smoothing, the lights of scene draws |
| `gfx/pclit.h`, `gfx/pclit_rec.c`, `gfx/pclit.c`, `assets/shaders/pclit.*.glsl` | mode pc's own render path |
| `src/port/lightpc_anim.c` | animation and signals: each light's live factor |
| `gfx/pcshadow.c`, `assets/shaders/pcshadow.glsl` | the sun's cascades and the spots' shadow maps |
| `gfx/pcworld.c`, `gfx/pcworld_bin.c`, `assets/shaders/pcworld.glsl` | the world lights' buffer and grid |
| `gfx/pctone.c`, `assets/shaders/pctone.glsl` | linear light, exposure and the tone curve |
| `gfx/pcvolume.h`, `gfx/pcvolume_rec.c`, `gfx/pcvolume.c`, `assets/shaders/pcvolume.glsl` | the irradiance volume: hand-off, upload, lookup |
| `src/port/irrvbake`, `tools/irrv_bake.c` | the irradiance bake |
| `port/patches/99-lightpc` | the bridge in `LoadLights` |
| `tools/lgt_convert.py` | the converter from the disc's `.LGT` |
| `tests/c/test_edunits.c`, mode `edlgt` | the parity check against the disc |
