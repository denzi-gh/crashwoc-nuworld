# GRT level vegetation specification

## Purpose and installation

GRT describes patches of repeated decorative vegetation on a level. Each patch references
a named model in the main level scene. The scene supplies geometry and materials, and
the terrain supplies ground height when requested.

Place the UTF-8 file beside the level's GRA in a NuWorld overlay, with the same base
name and the `.GRT` extension. For a level with no GRA, use the level scene's base name.
For example, the overlay key for Gold Rush is
`LEVELS/A/WESTERN/WESTERN.GRT`. The loader accepts an overlay companion with a
matching GRA or GSC in the disc. An unavailable or invalid GRT leaves the
retail GRA loader available. A valid file with no patches intentionally
removes the level's vegetation.

## Syntax

Save a UTF-8 text file without a byte-order mark. Write one directive per
line. A semicolon starts a comment outside a quoted value. Double quotes
keep a value containing whitespace together. Quoted values have no escape
syntax. Keywords are case-sensitive. Put the opening brace on the `patch`
line and the closing brace on its own line. Field order within a patch is
free. Duplicate directives, unknown keywords, unclosed blocks and extra
arguments are errors. Only the `patch` block may repeat. Lines can hold up
to 1,023 bytes and 32 tokens, including the directive name.

```text
grass 1
layout pc
patch {
    id "path-edge"
    model "flowers_02"
    centre 66.6 -7.15 25.8
    radius 2
    density 8
    seed 122
    scale 0.6 1.15
    yaw 0 360
    project 1
    wind 0.2
    height 1
    reactive 1
}
```

| Field | Meaning |
|---|---|
| `grass 1` | Required format version. |
| `layout pc` or `layout woc` | Selects PC scatter and wind, or WoC reproduction for converted files. Defaults to `pc`. |
| `id` | Required unique, case-sensitive patch identifier. Keep it stable when editing. |
| `model` | Required name of a special in the main scene. The PC layout resolves it case-insensitively and rejects ambiguous names. |
| `centre` | XYZ in game units. Defaults to the origin. |
| `radius` | Nonnegative radius in game units. Defaults to zero. |
| `count` | Nonnegative instance count. Specify either this or density. |
| `density` | PC instances per square game unit. The loader rounds down the product of disk area and density. |
| `seed` | Signed 32-bit seed for a deterministic patch-local random stream. Defaults to zero. |
| `scale` | Positive minimum and maximum uniform scale. Defaults to 1 and 1. |
| `yaw` | Minimum and maximum rotation in degrees. Defaults to 0 and 360. |
| `project` | Set to 1 to try a vertical terrain query from the sampled position. A missed query keeps the original Y coordinate. Defaults to 0. |
| `wind` | Nonnegative bend strength. Defaults to 0.2. |
| `height` | Nonnegative height used for the player's vertical interaction range. Defaults to 1. |
| `reactive` | Set to 1 for bending near the player or to 0 for wind alone. Defaults to 1. |

## Runtime semantics

The PC layout scatters instances uniformly by area over a disk in the XZ
plane. For each instance it consumes four values from the patch-local
random stream: polar angle, squared radial fraction, scale fraction and yaw
fraction. It multiplies the square root of the radial fraction by the
radius. For the other three values it interpolates over the specified
range. Use the same seed and parameters to reproduce a patch. Reordering
other patches leaves its generated positions intact. IDs are checked for
uniqueness and serve as authoring identifiers. The random stream uses the
`seed` field directly.

The reader stores positions, ranges and material-independent transforms in
single precision. Counts and seeds use signed 32-bit integers. The sum of
the instance counts must fit in a signed 32-bit integer, with practical
capacity set by memory and rendering cost. Zero counts are valid and create
no runtime group. Ground projection uses WoC terrain's vertical height
query. The PC wind runs on game ticks and can bend around the player.

## Converting retail GRA

Use the converter to preserve the positions, random sequence, animation and draw order
of importable retail levels. It reads GRA versions 1 to 3, writes the original single-precision
values with enough decimal digits for round-trip conversion, and emits `layout woc`.
This profile evaluates the retail placement and bend equations. Use the PC-only fields
with `layout pc`, which uses game time and independent RNG state for each patch.

The retail files store a little-endian 32-bit version and group count,
followed by records in source order. Each record starts with a 20-byte model
name, a signed 32-bit count, XYZ, radius and wind. The five numeric values
after the count are IEEE-754 binary32. Version 2 appends a 32-bit reactivity
flag. Version 3 appends binary32 height. The record sizes are 44, 48 and 52
bytes. Version 1 defaults to reactive and versions 1 and 2 default to
height 1. The converter emits a stable ID for each source record and keeps
the records in their original order.

```text
python tools/grass_convert.py build/release/user/disc build/release/grass-overlay
build/release/NuWorld.exe --overlay build/release/grass-overlay --level western
```

## Integrating in another NuWorld checkout

1. Add `src/port/grasspc.c` and `src/port/grasspc.h`. Build the source in
   `nuworld_game` through `cmake/decomp.cmake`. It uses the project's
   NuCorePC text reader, SDL allocation and math, the mounted-disc reader
   `nw_animpc_read`, and the game tick clock.
2. Register `port/patches/99-grasspc` in the patch series. If the checkout
   has different level-load code, preserve the integration points: register
   the main scene, load terrain, then try `nw_grass_load` before invoking
   the retail GRA loader. Keep both of WoC's calls that build clumps. The
   converted layout uses both to preserve the retail random sequence.
3. Use the patch's dynamic wind storage and its update/draw hooks. The
   scene resolver binds a model to a scene special, then uses that
   special's geometry. The terrain hook supplies height for projected
   patches. Reset the level-owned allocation when loading the next level.
4. Allow the GRT companion in `src/vfs/vfs.c`. Copy the Python converter if
   the checkout will import retail levels. Mount the output as an overlay,
   using the directory that directly contains `LEVELS` as its root.
5. To integrate GPU instancing as well, port the grass command flag in
   `src/gfx/packet.h`, the marked scene draw in `src/gfx/nurndr.c`, the
   OpenGL function binding in `src/gfx/gl.h`, the batching code in
   `src/gfx/backend.c`, and the shader variant in `src/gfx/vu.c`,
   `src/gfx/vu.h` and `assets/shaders/vu.vert.glsl`. Deploy the shader
   with the rebuilt executable.

## Renderer and verification

Set `NUWORLD_GRASSPC=off` when comparing a capture against the GRA loader in the same
build. Use the same revision, level, scripted input and capture frames in both runs.
For automated comparisons, pass the paired capture directories to
`tools/obj_av_compare.py`. Each directory needs a `png` subdirectory, the PCM capture
at `mix.pcm`, and the game's standard output saved as `output.log`.

The OpenGL 3.3 backend can combine consecutive PC-layout commands for the
same geometry, camera, lighting setup and material in batches of up to
24 instances. It supplies the existing per-instance matrices, local light
directions or billboard axes to a dedicated shader variant. Depth-sorted
draws also need identical triangle index order. For a rigid mesh with
multiple alpha-test passes, the backend groups instances only when their
projected bounds are disjoint. This preserves the per-pixel pass order.
Overlapping multi-pass instances, multi-pass billboards, effects and
render surfaces use their regular scene paths. Converted files use the
regular scene path as well. The batch size does not constrain the number
of instances in a file.

Set `NUWORLD_GRASS_INSTANCING=off` for an A/B capture of the regular PC
draw path, or `NUWORLD_GRASS_INSTANCING=trace` to log the number of batched
instances and GPU draws. Keep the environment, replay and capture settings
identical across both sides of the comparison. The normal renderer is an
appropriate baseline when implementing a backend for another graphics API.

For a material that uses two passes, include moving vegetation and
overlapping clumps in the test. The PC fixture used for NuWorld's
regression run contained 72 patches, 1,149 instances and a single patch of
300 instances. Compare the PNGs and PCM with instancing enabled and
disabled, and check the trace for actual batched draws. A pixel comparison
alone can also pass when every draw takes the fallback path.

On the Windows OpenGL regression run (PAL 1.03), the eight converted
levels matched the GRA reference in all 254 sampled frames and in the PCM
captures. The PC fixture matched in 15 sampled frames and in PCM with
instancing enabled and disabled. For the draws that were actually
batched, the trace counted 1,950 GPU draws in place of 3,974 individual
draws over 390 rendered frames. This is a draw-call count for those
instances, independent of the frame rate.

## Reimplementing PC placement

Interpret the signed seed as an unsigned 32-bit bit pattern. Each call
uses the following operations with unsigned wraparound:

```text
state = state + 0x9e3779b9
v = (state XOR (state >> 16)) * 0x85ebca6b
v = (v XOR (v >> 13)) * 0xc2b2ae35
u = ((v XOR (v >> 16)) >> 8) / 16777216
```

For four successive values `u0` through `u3`, compute
`a = 2*pi*u0` and `r = radius*sqrt(u1)`. The sample is
`(centre.x + cos(a)*r, centre.y, centre.z + sin(a)*r)`.
Interpolate the scale and yaw endpoints using `u2` and `u3`, then
convert yaw from degrees to radians. If projection succeeds, replace the
instance's Y coordinate with the terrain height. The renderer rotates and
scales the mesh about the sample before applying the wind deformation.

For NuWorld's exact placement and wind implementation, use
`src/port/grasspc.c`. For WoC compatibility, the integration also needs
the retail scatter and wind equations in the patched `edgra.c` and
`nuwind.c`. Use the legacy model lookup and preserve the group order and
both rebuilds when matching those files.
