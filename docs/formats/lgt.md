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

Inside `level`:

| Word | Values | Default | |
|---|---|---|---|
| `sun_scale` | 0 or more | 1 in a `mode pc` file; otherwise retail's sum, 0.99 / 1.66 / 2.33 / 3 for 0 / 1 / 2 / 3+ local directional or point lights | multiplies the global directional light |
| `wrap` | 0–1 | 0.35 | light past the shadow line |
| `rim` | 0–2 | 0.25 | rim light, as a share of the ambient |
| `specular` | 0–1 | 0 | a light highlight from the sun and the points |
| `smoothing` | seconds, 0 or more | 0.15 | how long an object's light takes to settle |
| `points` | 0–8 | 8 | point lights per object, lit per pixel |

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

## Reference code

| Path | What |
|---|---|
| `src/port/lightpc.c` | the reader, the checks, the fill of the retail table, the model from the disc |
| `src/port/lightpc_eval.c` | mode pc: evaluation, choice, smoothing, the lights of scene draws |
| `gfx/pclit.h`, `gfx/pclit_rec.c`, `gfx/pclit.c`, `assets/shaders/pclit.*.glsl` | mode pc's own render path |
| `port/patches/99-lightpc` | the bridge in `LoadLights` |
| `tools/lgt_convert.py` | the converter from the disc's `.LGT` |
| `tests/c/test_edunits.c`, mode `edlgt` | the parity check against the disc |
