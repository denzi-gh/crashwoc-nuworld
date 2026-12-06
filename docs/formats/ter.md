# NAME_PC.TER: level collision

`NAME_PC.TER` is **the collision of one level**: the triangles characters,
crates and fruit stand on and bump into, what each of them is made of, the
platforms that move, and the walls. It replaces the game's `NAME.TER`, a PS2
memory image, and sits beside it on the disc (`LEVELS/A/JUNGLE_R/JUNGLE_PC.TER`
next to `JUNGLE.TER`).

This page is for two kinds of reader:

- people who write **tools** for it (an exporter, an editor, a converter);
- people who bring it into **an engine** and do not know how the game's
  collision works: the first part explains the model the format describes,
  the last parts how to load it so that the game plays exactly as before, and
  where the format goes next.

The port implementation is in `src/port/terrainpc/`. The standalone 1.1 authoring tool is
`tools/ter_extensions.py`. The current state is in [Status](#status).

## At a glance

- Signature `TERP`, version 1.1, little-endian, pointer-free, with a mandatory
  CRC32. Version 1.1 is the baseline for converted and authored levels and
  for future extensions.
- A container of its own, not the one of ANP/NXG CUT: collision is a family of
  its own, as it is in every engine of this lineage.
- **Shared vertices and indexed triangles**; a mesh is geometry, a piece is a
  mesh placed in the level with a matrix; several pieces may share a mesh.
- **Names, not numbers**: surfaces and layers are named in the file and
  mapped to the game's numbers by a text file (`surfaces.txt`); a platform
  names the scene *special* it follows.
- Two optional blocks keep **parity** with the original game for converted
  levels: the original normals (`NORM`) and the original grouping (`GRPS`).
  A file made in a 3D program does without them.
- The original 40 levels convert losslessly: the game, running its own code,
  reads exactly the same collision from `NAME_PC.TER` as from `NAME.TER`
  (all 40 levels, every record, wall, grid cell and platform).

What a `NAME_PC.TER` does **not** hold, and where it is:

| What | Where |
|---|---|
| Which game number a surface or layer name stands for | `assets/terrain/surfaces.txt` ([below](#surfacestxt)) |
| Surface friction, behaviour, sounds and contact debris | `assets/terrain/surfaces.txt` ([below](#surfacestxt)) |
| Spring settings of an individual moving platform | the game's platform controls |
| The matrix of a moving platform at run time | the scene's instance the platform follows |

## The collision model

You need this to understand the fields. It is the model of the game's terrain
code (`gamelib/terrain.c` in the decomp); the format describes it, with the
PS2's packing removed.

**Pieces.** A level is a list of pieces, in a fixed order. A *fixed* piece is
static geometry. A *platform* is geometry that follows an instance of the
level's scene (`.gsc`): every frame the game takes that instance's matrix, so
the platform moves, and turns too if its *rotates* flag is set. Its triangles
are in the instance's own space; the piece's matrix gives only its pivot.

**Records.** The game does not test single triangles: it tests *records*. A
record is either one triangle, or **two triangles sharing a side**, `a b c`
and `d c b`, with one surface for both. The file keeps triangles, and a flag
on the first of two says "these two are one record". The pairing changes
results only at the margins (the shared side is tested once), but a parity
loader must keep it.

**Groups.** A piece's records come in groups; each group has a box in X and Z.
The game skips a whole group when the box misses. The grouping decides which
records reach a query first, and at most 508 records fit in one query (a
limit of the old engine): to play identically, a loader keeps the original
grouping (`GRPS`). Without it, groups of 16.

**How a query works.** The game moves a sphere (Crash, a crate) along its
velocity for one step and asks the terrain where it hits first. For each record
near the swept box it tests the sphere against each triangle's plane (pushed
out by the radius along the normal), then whether the hit point is inside the
triangle (projected on the plane of the normal's largest axis), then the
triangle's edges as cylinders and its corners as spheres. The normal therefore
decides both the side a triangle is solid from and the push direction.
Shadows and "ground below" queries cast straight down the same way.

**Normals.** A triangle `(a, b, c)` has the normal `normalize((c − a) × (b − a))`.
A floor `(0,0,0) (1,0,0) (0,0,1)` faces +Y. The original files store their
normals; recomputed in single precision they match bit for bit only 43% of
the time, so converted files keep them (`NORM`). A triangle with no area has
`(0, 1, 0)`.

**Surfaces.** Every triangle has a surface: a number in the game's table
`TerSurface[16]` (friction and flags: kills, bounces, reflects, can be hung
from, slides) and in a few tests in the code (`surface_type == 10` is ice).
The file names it (`ground`, `ice`, `deadly`…); `surfaces.txt` maps names to
numbers.

**Layers.** A triangle may also be in a layer (`water`, `deep_snow`…). Normal
movement goes **through** layered triangles; queries made with a mask (the
game's "shadow" and "what is below me" with mask −1) see them. So water is a
surface you see and sink into, not a floor. Layer 0 is "none".

**Crush.** A platform triangle can be marked *crush*: a character caught
between it and something else is killed.

**Walls.** Besides triangles, a level has walls: **2D polylines in X and Z,
infinitely tall**. A character is kept on one side of them (which side is given
by the direction of the line: the normal of a stretch from `p` to `q` is
`(q.z − p.z, 0, p.x − q.x)`). They keep Crash on paths with no visible edge.

**Units and axes.** The game's units, with Y up and the original Z axis.

## The container

```text
header, 32 bytes
  0x00  4   signature    "TERP"
  0x04  2   major        1
  0x06  2   minor        1 for files written to this specification
  0x08  4   blocks       rows of the block table
  0x0C  4   flags        bit 0: mandatory CRC32, set to 1; others 0
  0x10  4   size         of the whole file, in bytes
  0x14  4   crc32        of bytes 0x20 to the end (zlib's CRC-32)
  0x18  8   reserved     zeros

block table, right after: 16 bytes a block
  0x00  4   id           four ASCII characters
  0x04  4   flags        bit 0: must be understood
  0x08  4   offset       from the start of the file, a multiple of 16
  0x0C  4   size         in bytes
```

A reader:

- refuses another signature, a major other than 1, any version below 1.1,
  a size that is not the file's, an
  unknown header flag, a missing or incorrect CRC, a block outside
  the file or overlapping another or the table, a block id given twice, a
  missing mandatory block;
- accepts later minor versions of major 1 if their mandatory blocks are
  understood and their records pass validation. An unknown block marked
  "must be understood" causes rejection and is named in the error;
- does not depend on the order of the blocks;
- names the file, the block and the offset in every error.

Why `TERP` cannot be mistaken for an old `.TER`: the old file has no signature,
its first four bytes are the table's position in 16-bit units. `TERP` read that
way is 2.7 GB; the largest original file is 2.3 MB.

**Table blocks.** Every block but `STRS` is a table:

```text
  0x00  4   rows
  0x04  4   size of a row, in bytes
  0x08  ... the rows
```

A reader reads the fields it knows from each row and skips the rest, so a
later version can make rows **longer** without breaking older readers. A row
shorter than the reader knows is an error.

## The blocks

| Id | Required | What |
|---|---|---|
| `STRS` | yes | strings: UTF-8, each closed by a 0, referenced by offset; offset 0 is "" |
| `VERT` | yes | vertices: `f32 x, y, z` (12 bytes) |
| `TRIS` | yes | triangles (10 bytes) |
| `MESH` | yes | meshes (24 bytes) |
| `PIEC` | yes | pieces (80 bytes) |
| `SURF` | yes | surface names: `u32 string` |
| `LAYR` | no | layer names: `u32 string` |
| `WALL`, `WPTS` | no | walls (12 bytes) and their points `f32 x, z` (8 bytes) |
| `NORM` | no | one normal per triangle, `f32 x, y, z` (parity) |
| `GRPS` | no | records per group, `u16` (parity) |
| `WHGT` | no | 1.1, a bottom and a top for each wall (8 bytes) |
| `SHAP` | no | 1.1, solid primitive shapes (88 bytes) |
| `EDGE` | no | 1.1, internal edge mask per triangle (1 byte) |
| `SKIN` | no | 1.1, up to four bone influences per vertex (32 bytes) |

`NONE = 0xFFFFFFFF` means "no string" or "no reference".

```text
TRIS  0x00 u16 a, b, c      vertex indices, from the mesh's first vertex
      0x06 u16 surface      row of SURF
      0x08 u8  layer        0 none, else row of LAYR + 1
      0x09 u8  flags        bit 0 crush; bit 1 "one record with the next triangle"

MESH  0x00 u32 name         string (may be empty)
      0x04 u32 first vertex, 0x08 u32 vertices
      0x0C u32 first triangle, 0x10 u32 triangles
      0x14 u32 first group  row of GRPS, NONE: groups of 16

PIEC  0x00 u32 name         string (may be empty)
      0x04 u16 kind         0 fixed, 1 platform, 2 skinned
      0x06 u16 flags        bit 0: a platform turns with its instance
      0x08 u32 mesh         row of MESH
      0x0C u32 special      platform special, skin rig binding, or NONE for a fixed piece
      0x10 f32 matrix[16]   rows 0-2 the axes, row 3 the position (a point times the matrix)

WALL  0x00 u32 name, 0x04 u32 first point (row of WPTS), 0x08 u32 points (at least 2)
```

Rules the reader checks:

- every index inside its table; a mesh has at most 65 536 vertices (16-bit
  indices; an exporter splits bigger ones, the level does not notice);
- a pair: when triangle `(a, b, c)` has bit 1, the next is `(d, c, b)` with the
  same surface, layer and flags and no bit 1 of its own, inside the same mesh;
- every vertex, triangle and group row belongs to exactly one mesh, every wall
  point to exactly one wall: nothing left over, nothing shared;
- a mesh's groups add up to its records exactly;
- surface and layer names unique and not empty;
- a platform names a special and its matrix is a translation only (its
  instance turns it); a fixed piece names none;
- `NORM` has exactly one normal per triangle.

The order of `PIEC` and `WALL` rows is the level's order and matters (see
[parity](#loading-it-into-the-games-terrain-road-a)).

## surfaces.txt

The game's surface and layer numbers have names in
`assets/terrain/surfaces.txt` (built into the game; a loose
`TERRAIN/SURFACES.TXT` in the data folder or an overlay can override it). The syntax is the
NuCorePC text syntax: a word and its values a line, `;` starts a comment.

```text
surface ground    0
surface ice       10
layer   none      0
layer   water     1
```

A name or a number given twice, a number outside the game's tables (16
surfaces, 11 legacy layers), an unknown word: an error with the file and line. A
`NAME_PC.TER` that uses a name the table does not have is refused by the game,
which then plays the `.TER`. Renaming a surface in the table makes the files
using the old name unreadable until they are converted again.

Each built-in name describes the original behaviour. The evidence column
shows how the game used that slot before the properties moved into text.

| Number | Surface | Evidence | | Number | Layer | Evidence |
|---|---|---|---|---|---|---|
| 0 | `ground` | most of every level | | 0 | `none` | |
| 1 | `slide` | friction 0.15, slide flag | | 1 | `water` | splashes, ripples, drowning |
| 2 | `snow` | snow puffs (`game_deb.c`) | | 2 | `layer2` | E3HUB only; not confirmed |
| 3 | `deadly` | kill flag | | 3 | `layer3` | VOLCANO only; not confirmed |
| 4 | `bounce` | bounce flag | | 4 | `deep_snow` | snow puffs at its own height |
| 5 | `mirror` | reflect flag | | 5–10 | `layer5`…`layer10` | the game takes no ground normal from them; not confirmed |
| 6 | `conveyor` | carries Crash along the slope | | | | |
| 7 | `deadly_special` | kills with a death of its own; not confirmed | | | | |
| 8 | `sand` | sand puffs | | | | |
| 9 | `hang` | hang flag | | | | |
| 10 | `ice` | the decomp's `onice`, vehicles at half speed | | | | |
| 11 | `boost` | vehicle boost | | | | |
| 12 | `slide_b` | same as `slide` | | | | |
| 13 | `slide_mirror` | slides and reflects | | | | |
| 14 | `mirror_b` | same as `mirror`, no level | | | | |
| 15 | `unused` | no behaviour, no level | | | | |

### Gameplay properties

NuWorld reads `;@` property lines at startup, including when a level uses the
disc's original collision. Legacy converters read the name declarations and
treat these lines as comments. Keep any name declarations before the
properties for the same kind. A properties-only overlay inherits the
built-in names. Declaring names for a kind replaces that kind's mapping.
Properties omitted from the overlay inherit the values for the same slot.
An invalid loose file is logged and the built-in table applies.

```text
;@ surface_props ground friction 0.4 flags slide+reflect step 141 142 dust 3 2 0.02 1 -1
;@ layer_props water flags ripple transition 71 71
```

| Property | Arguments |
|---|---|
| `friction` | One finite nonnegative number. Player movement uses surface friction. |
| `flags` | Replace the flag set with `+`-separated names, or use `-` to clear it. Surface flags include `kill`, `bounce`, `reflect`, `hang`, `slide`, `conveyor`, `ice`, `boost` and `special_death`. Layers use `ripple` and `ignore_layer`. `legacy_08` preserves the old table bit. |
| `step` | Left and right sound slots. `-1` mutes that step. A layer can use `-2` to take the sound from the ground surface. |
| `transition` | Enter and exit sound slots. These apply to hanging on a surface and to entering or leaving a layer. `-1` mutes the sound. |
| `bounce_sound` | The surface's bounce sound slot or `-1` to mute it. |
| `dust` | GameDeb slot (0–169 or `-1` to disable), tick interval (at least 1), vertical offset, moving-only (0 or 1), and an excluded level number or `-1`. |

Sound and effect slots still use the game's existing assets and availability
rules. The binary TER and the 16 surface and 11 legacy layer slots are shared with
older levels.

### Named layer bits and query masks

Declare up to 32 additional, independent layers with `;@ layer_bit`.
Each takes a name and a bit index from 0 to 31. An optional legacy layer
name supplies the new layer's existing gameplay properties. A layer
without a profile can be selected for collision and secondary shadow
queries, and is ignored for character layer effects such as wading.

```text
;@ layer_bit water_volume 0 water
;@ layer_bit target 31
;@ layer_query ray target
;@ layer_query handle target
;@ layer_query shadow water_volume water
```

`layer_query` takes a query name followed by one or more layer names, or
`all` or `none`. Repeat a query line to select more layers. Collision with
unlayered terrain is always available. List layer declarations before queries.
The query names are `movement` (character terrain sweeps), `ray` (default
rays and platform rays), `handle` (cached scan handles), `shadow` (default
shadow probes and the player probe), `camera` (camera ground probe), and
`vehicle` (vehicle probe with an explicit layer mask).

With no query entry each call keeps its default selection. Naming a legacy
layer selects its exact slot. Existing numeric query masks still use the
original overlapping slot tests. Code can pass `nw_terpc_layer_mask(name)`
to the masked ray or shadow APIs and combine masks with bitwise OR.

A TERP file uses the usual `LAYR` name references for new and legacy
layers. With [the authoring tool](../../tools/ter_extensions.py), use
`"triangle_layers": {"12": "target"}` to assign a layer to TRIS row 12
and its paired triangle, or set a `SHAP` entry's `layer` to a name.
The tool adds new name references and recomputes any existing `EDGE`
data affected by the new layer assignments.

## Loading it into the game's terrain (road A)

This is how NuWorld loads it today, and how any engine with this lineage's
terrain code (Nu2 `terrain.c`: `TerrainSituType`, `TerrainGroupType`, `tertype`,
`WallSplineType`) can play a level **exactly** as the original.

For each piece, in `PIEC` order, write into the level's memory what the old
loader made of the `.TER`:

```text
for each group of the piece's mesh (GRPS, or 16 records at a time):
  TerrainGroupType  start 0, count, bounds = (min minx, max maxx, min minz, max maxz) of its records
  count x tertype   one record:
     pnts[0..2] = a, b, c of the first triangle; pnts[3] = d of the second, or (0,0,0)
     box        = min and max of the points used (3 or 4), as minx maxx miny maxy minz maxz
     norm[0]    = NORM of the first triangle (or the rule); norm[1] = of the second, or (0, 65536, 0)
     info[0]    = the surface's number, info[1] = the layer's number (0 none)
     info[2]    = 0x80 when crush, else 0;  info[3] = 0
end of the piece's groups: a start of -1 (four bytes 0xFF)
```

then the piece's `TerrainSituType`: `type` = kind, `Location` = the matrix's
position, `flags` = the piece's flags, `model` = the stream above, `info` =
for a platform the **index of the scene instance** its special points to (look
the special up by name, case aside, as the game's `NuSpecialFind` does; zero
or two matches is an error), for a fixed piece 0, `id` = −1.

A fixed piece whose matrix turns or scales: move its points by the matrix,
work its normals out again by the rule, `Location` = 0 (the old structures know
only translated pieces).

Walls: for each `WALL` row, in order, a `WallSplineType` with `count` =
points − 1, `val` = 0, the points as `(x, 0, z)`, linked in front of the list
(so the list ends up in reverse order, as the old loader left it); then the
old loader's pass: every 16 points, if 16 more follow, the X and Z box of the
next 17 points in the `y` of the first four, else `2147483648.0` in the first
`y` (that stretch is scanned without a box).

From there the game's own `terraininit` builds the rest (radii, piece boxes,
the grid, the platforms' bindings) as it always did.

The limits of the old structures, which a road A loader must refuse rather than
cut (the format itself has none of them):

| Limit | Why |
|---|---|
| 2 048 pieces | `terr[0x800]` |
| 128 platforms | `platdata[128]`; the old code drops the rest silently |
| 32 767 records in a group | `TerrainGroupType.count` is an `s16` |
| 65 535 points in a wall | `WallSplineType.count` is a `u16` |
| the level's memory | check the bytes before writing: 20 a group, 100 a record, 4 a piece's end |

Three things of the old file are not carried, because the game never reads
them: `info[2]`'s low bits (an exporter's leftover), a piece's `id` (read only
by a collectable-terrain loader the game never calls), and the `y` of wall
points outside the boxes.

**Floating point.** Do the record arithmetic (normals, moved points) in double
with round-to-nearest and denormals kept, then round to float; compare floats
for minima and maxima by their IEEE order, not with the CPU's `<` if your game
thread flushes denormals to zero (the PS2 does, and so does NuWorld's game
thread: the canonical `CASTLE.TER` has a `-9e-40` in a group's box). Then the C
reader and the Python reference give the same bits.

**Proving parity.** NuWorld's test `ter-retail` (`tests/c/test_terunits.c`)
loads every level's scene, runs the game's `terraininit` once on `NAME.TER` and
once on `NAME_PC.TER`, and compares records, walls, grid, cells, lists and
platforms. It counts the `_PC.TER` files actually loaded, so a silent fall back
to the `.TER` does not pass. In the game, `NUWORLD_TERPC=check` loads both and
logs whether they agree; `on` plays the `_PC.TER`. Captures with `on` and `off`
are identical byte for byte; raising a level's floor by 0.5 in the `_PC.TER`
changes every captured frame (the negative control).

## Using it in an engine with another collision system

If your engine does not have the Nu2 terrain code, read the file as:

- a triangle soup per piece, placed by the piece's matrix (fixed) or by the
  bound instance's matrix every frame (platform);
- each triangle with a surface name and an optional layer name; map them to
  your materials and collision channels (a layer is a channel the default
  movement ignores);
- solid from the side its normal points to; take `NORM` when present;
- walls as vertical, infinitely tall planes along each stretch, solid from the
  side of their normal;
- pairs and groups only as hints: they matter for exact parity with the
  original's narrowphase, not for a collision system of your own.

What you lose that way is parity, not content: the original's feel comes from
its narrowphase (swept sphere against planes, edge cylinders and corner
spheres, the 508-record cap). Keep that code if the levels must play as they
did.

## Converting from the original .TER

- **Read the files the game reads.** On twenty levels NuWorld's file system
  does not serve the PAL 1.03 disc's `.TER` and `.GSC` as they are but in their
  later discs' form (`src/vfs/canon_table.inc`). Use the files served by the
  target revision as the conversion input. For example, the PAL 1.03 disc's
  `CASTLE.TER` has 346,144 bytes and the served file has 353,716 bytes.
- One mesh a piece; vertices equal to the bit are shared (−0 stays apart
  from +0); triangles in record order, `(p0 p1 p2)` and `(p3 p2 p1)` with the
  pair flag; `info[0] = 0xFF` (the old crush marker) becomes the surface in
  `info[1]`, layer 0 and the crush flag; `NORM` and `GRPS` from the file; a
  translation matrix for each piece; each platform's special found in the
  `.GSC` from the instance number; the walls' X and Z.
- Refused rather than guessed: a type 3 chunk, a rotation in the old table, a
  full wall stretch the file already marks boxless (none on the disc).

## Road B · broad phase

`NUWORLD_TERPC_BROADPHASE` selects the runtime search for both disc terrain
and `_PC.TER`. The collision entry points, narrow phase and file format are
shared by all three modes.

| Mode | Runtime behavior |
|---|---|
| `bvh` (default) | Index cells, world-space pieces, local-space record groups and wall spans. Each tree returns candidates in input order. Small record groups use a linear walk. The existing filters, layer masks and rotating-platform path still apply. Candidate lists, handles, transformed records and wall points grow when required. |
| `retail` | Walk the original candidate order and apply retail limits. |
| `check` | Compare the ordered results of each indexed box query with a linear walk of the same boxes, then use retail gathering and limits for gameplay. Reports comparisons, mismatches and retail drops per level. |

Shadows retain their XZ query, which can include surfaces above and below
the sample. Movement scans with a Y range can prune records in all three
dimensions. The trees are built on demand and their cache is reset when a
level loads. Box tests are inclusive in the tree. The retail tests still
decide which boundary contacts and layers reach the narrow phase.

`NUWORLD_TERPC_STATS=1` logs calls, total microseconds, peak output, lists
at or above the retail slot budget, calls that discarded a candidate, and the
number of rejected records and wall segments. Both records and piece headers
use list slots. Counts of rejects include repeated exclusions across queries.
This command replays the six affected levels with the recorded input and
the retail candidate limits.

```text
NUWORLD_TERPC_BROADPHASE=retail python tests/level_check.py <NuWorld.exe> <data root> castle castle_c cast_bug weather ballsof space_r --terrain-stats
```

The 1,500-vblank gameplay runs used the late revision and automatic input.
Retail `NewScan` discarded records in six of the 37 levels.

| Level | Calls with a rejection | Rejected records |
|---|---:|---:|
| CASTLE | 80 | 145,125 |
| CASTLE_C | 15 | 521 |
| CAST_BUG | 53 | 13,242 |
| WEATHER | 140 | 6,176 |
| BALLSOF | 1 | 233 |
| SPACE_R | 10 | 3,173 |

With the first BVH implementation, the largest `NewScan` result in CASTLE
went from 502 to 2,841 records. The same 37 replays recorded zero rejected
candidates, and retail and BVH produced identical PNGs for 30 sampled frames
each in JUNGLE and CASTLE.

The BVH retains retail cell order for ties. Tree traversal can skip cells
and pieces that do not overlap the query. A saved scan handle remains valid
until the next `NewScanInit`, even when additional full or subset handles
are created in the same interval.

The default settings also support authored `_PC.TER` files above 2,048
pieces or 128 platforms. The loader allocates
larger tables for the level and releases them with its heap. Piece IDs and
piece-list offsets are signed 16-bit. The runtime accepts up to 32,639 pieces
including platforms, with a separate reservation of 128 slots for temporary
pickups. The on-disk groups, wall point counts and scene instance IDs retain
their validated ranges.

The final BVH passed all 37 gameplay replays. Thirty PNGs from JUNGLE and
CASTLE matched across retail and BVH. A synthetic CASTLE overlay with 4,559
pieces and 187 platforms loaded and ran with zero rejected candidates in the
sample. The dense raycast test reaches the floor at candidate 700 in BVH
mode and exercises a saved handle after six later subset allocations.
Retail clips the same fixture at 508 records and misses the floor.

The opening fade now checks whether a duration was supplied before comparing
it with zero. The interpolation test and the floating-point-trap gameplay
sweep passed after initializing the pose used for render pairing.

On the eight-level follow-up, the six levels with earlier clipping plus
JUNGLE and HUB, the final BVH took 36.333 ms in `ScanTerrain*` and 23.141 ms
in `NewScan` combined across the replays. The retail totals were 33.274 ms
and 22.069 ms respectively. CASTLE's `NewScan` took 1.351 ms with BVH and
1.614 ms with retail. These are single runs with fresh caches.

### Initial BVH timing by level

Single-process runs alternated mode order between levels. The times in
milliseconds sum calls over 1,500 vblanks after the selected level starts.
ScanTerrain includes its handle and platform variants. NewScan is listed
separately. BVH timings include on-demand index builds. This replay
showed higher aggregate scan time with the BVH enabled.

| Level | ScanTerrain retail | ScanTerrain BVH | NewScan retail | NewScan BVH |
|---|---:|---:|---:|---:|
| COLD_A | 2.190 | 2.205 | 1.511 | 3.094 |
| VOLCANO | 5.400 | 6.620 | 6.610 | 8.491 |
| WATER | 2.442 | 2.844 | 3.169 | 4.593 |
| WEST_A | 1.724 | 2.016 | 0.059 | 0.393 |
| EARTH | 4.651 | 5.724 | 0.568 | 1.649 |
| AVALANCH | 3.141 | 3.936 | 5.207 | 7.768 |
| CORAL | 1.880 | 1.699 | 3.632 | 4.785 |
| SNOW | 3.966 | 5.970 | 6.733 | 12.389 |
| JUNGLE | 4.657 | 5.446 | 6.822 | 9.824 |
| SNOW_B | 2.944 | 4.309 | 0.469 | 2.426 |
| CASTLE | 7.452 | 8.044 | 1.549 | 5.060 |
| JUNGLE_A | 2.004 | 2.039 | 1.273 | 2.005 |
| GARDEN | 3.784 | 4.286 | 0.371 | 0.521 |
| FARM | 1.045 | 1.121 | 0.029 | 0.118 |
| TOONARMY | 3.509 | 4.009 | 4.096 | 4.617 |
| FIRE_R | 4.095 | 4.875 | 0.395 | 1.287 |
| CASTLE_A | 1.663 | 1.717 | 1.828 | 3.652 |
| CASTLE_C | 2.930 | 3.106 | 3.170 | 4.128 |
| FIRE_FLY | 3.649 | 3.657 | 0.023 | 0.087 |
| WESTERN | 5.272 | 5.743 | 1.382 | 2.597 |
| DROID | 1.580 | 1.782 | 0.562 | 0.815 |
| EARTH_B | 4.597 | 4.661 | 1.265 | 1.364 |
| FIRE_B | 2.447 | 3.038 | 0.409 | 0.405 |
| WATER_B | 1.205 | 1.460 | 1.785 | 2.706 |
| WEATH_B | 0.000 | 0.000 | 0.009 | 0.030 |
| SPACE_B | 1.451 | 2.008 | 0.230 | 0.380 |
| SPACE_A | 0.602 | 0.585 | 0.018 | 0.041 |
| CAST_BUG | 2.928 | 3.471 | 0.997 | 1.955 |
| WEST_B | 2.020 | 2.309 | 0.211 | 1.159 |
| COLD_B | 0.923 | 0.962 | 0.077 | 0.317 |
| WEATHER | 4.868 | 5.397 | 4.796 | 7.217 |
| BALLSOF | 2.640 | 2.759 | 1.601 | 2.182 |
| S_BALLS | 1.585 | 1.707 | 1.946 | 3.224 |
| SPACE_R | 2.953 | 3.292 | 1.114 | 2.263 |
| SEASHELL | 1.312 | 1.596 | 3.936 | 10.356 |
| AIRSHIP | 3.825 | 4.120 | 0.013 | 0.070 |
| HUB | 1.580 | 2.268 | 0.012 | 0.030 |
| Total | 104.914 | 120.781 | 67.877 | 113.998 |

## Road C: new features

TERP 1.1 defines the extension blocks used by authored levels. Blocks marked
"must be understood" require reader support even though authors can omit
them. Converted levels can use the basic mesh, platform and wall blocks
to preserve the original collision.

| Step | What | In the file | Must be understood |
|---|---|---|---|
| C1 | **Walls with a height**: a bottom and a top, so a wall can be jumped over or end | block `WHGT`: `f32 bottom, top` a wall (NaN: unbounded) | yes |
| C2 | **Primitive shapes**: spheres, boxes, capsules, cylinders, fixed or following a special; far cheaper than their triangles | block `SHAP`: kind, binding (fixed/special), matrix, sizes, surface, layer | yes |
| C3 | **No snagging on seams**: the edge test skips shared flat and concave sides | block `EDGE`: 3 bits per triangle, generated from the mesh | no (without it the game collides as today) |
| C4 | **Surfaces in text**: friction and behaviour (kills, bounces, reflects, hang, slide), sounds, dust, by name in `surfaces.txt`, replacing `TerSurface`/`TerLayer` in the code; their defaults are the old tables | text only | — |
| C5 | **Layers as real bits**: up to 32 named layers, masks chosen by name in the game's queries | text and game code | — |
| C6 | **Collision that follows a skinned mesh** (as the later engines' "terrain skin"): a piece bound to a model's bones, rebuilt every frame | block `SKIN`: bone and weight per vertex; piece kind 2 | yes |
| C7 | **Platforms cloned at run time** (a pool of moving pieces) | game code only | — |

### TERP 1.1 wall heights and shapes

Set the block flags to exactly 1 for each of `WHGT` and `SHAP`. Both
blocks are optional. The port's
`NUWORLD_TERPC=check` mode reports a difference for levels with finite
walls or shapes.

`WHGT` has one row per `WALL` row, in the same order. Each row has an
`f32 bottom` at offset 0 and an `f32 top` at offset 4 in world Y units.
Use NaN to leave either end open. Infinity and a finite bottom greater
than the top are errors. With both ends open, the wall uses the original
collision path. A finite wall is a one-sided span along each XZ segment.
The front normal in XZ is `(end.z - start.z, start.x - end.x)`.
The actor's radius counts at the ends and across the height limits, so
an actor clears the top only when its collider clears the span.

```text
SHAP  0x00 u16 kind        0 sphere, 1 box, 2 capsule, 3 cylinder
      0x02 u16 binding     0 fixed, 1 scene special
      0x04 u32 special     STRS offset for a scene special, else NONE
      0x08 u16 surface     row of SURF
      0x0A u8  layer       0 none, else row of LAYR + 1
      0x0B u8  reserved    zero
      0x0C f32 matrix[16]  same row order as PIEC
      0x4C f32 sizes[3]    positive dimensions, unused fields zero
```

Shapes are centered on their local origin. A sphere uses its radius.
A box uses its X, Y and Z half-extents. A capsule uses its radius and
half the distance between cap centers. A cylinder uses its radius and
half-height. Capsules and cylinders run along local Y. The matrix contains
a proper rotation and translation, with last column `(0, 0, 0, 1)`.
For a fixed shape the matrix is in world space. A bound shape's matrix is
local to the uniquely named special in the level's scene.

The port gives each shape one bounds record in the existing terrain scan.
Movement, raycasts and ground and roof queries use the primitive itself
when calculating contacts. Shapes use existing surface and layer numbers
and bound shapes share the platform motion path. The current situation
and platform capacities include shapes. The base meshes and walls retain
their order and collision behavior.

The command-line authoring tool takes a CRC-sealed TERP 1.1 file and writes
a separate TERP 1.1 file. Keep the base file and the JSON as the editable inputs.

```sh
python tools/ter_extensions.py base/LEVEL_PC.TER edits.json overlay/LEVEL_PC.TER
```

For a level with two walls, this sets a 0–2 span on the first wall, leaves
the second open, and adds a cylinder with surface row 0. Either JSON key
may be omitted. Add `"special": "lift"` for a transform relative to that
special. Use a 16-number `matrix` in place of `position` for rotation.

```json
{
  "wall_heights": [[0, 2], [null, null]],
  "shapes": [{"kind": "cylinder", "surface": 0, "position": [5, 1, 8], "size": [0.6, 1]}]
}
```

### TERP 1.1 internal mesh edges

`EDGE` has one row per `TRIS` row, in the same order. The first byte
contains bits 0, 1 and 2 for sides AB, BC and CA. A set bit suppresses
the swept sphere's edge contact for that side. The other five bits are
zero. Mark both sides of a shared edge. The directory flags for `EDGE`
are zero. A reader without edge-mask support can skip the block and use the
original edge tests.

The authoring tool matches exactly coincident endpoints within each mesh.
It marks flat and concave edges shared by two consistently wound faces
in the same collision layer with the same crush flag. Convex edges,
boundaries, nonmanifold edges, and edges adjoining degenerate triangles
retain their contacts. The runtime keeps a vertex contact when an active
edge in the record reaches that vertex. Triangle face contacts continue
to use the original code. Reflected or singular fixed-piece transforms
use the original edge path because they can change the fold.

Set `"smooth_seams": true` in the authoring JSON to generate `EDGE`, or
`false` to remove it. The tool accepts a 1.1 base, including one
with `WHGT` and `SHAP`. It regenerates the container CRC.

### TERP 1.1 skinned collision

A skinned piece uses kind 2, zero PIEC flags, and a rig name in
`PIEC.special`. Include a `SKIN` block marked must-understand.

```text
SKIN  0x00 u32 bone[4]     STRS offsets, NONE for unused influences
      0x10 f32 weight[4]   corresponding weights from 0 to 1
```

There is one row per `VERT` row. A skinned mesh vertex needs one to four
positive weights with a sum of one. Unused slots carry `NONE` and zero.
Vertices used exclusively by rigid pieces can use empty rows. Skinned
instances sharing a mesh share its weights.

| Rig binding | Bone names | Bind space |
|---|---|---|
| Name of a scene special | Unique GSC specials that supply the visual bone transforms | The piece matrix maps mesh vertices into the root special's bind space. Each bone uses the inverse of its original instance matrix and its current animated world matrix. |
| `npc:<slot>:<character ID>` with slot 1–8 | Joint names of the expected standard on-foot character model | The piece matrix maps mesh vertices into model bind space. The runtime applies the model's inverse bind matrices and evaluates the actor's current animation or blend. |

The terrain update blends the transformed vertex positions, rebuilds
normals and bounds, and refreshes the dynamic terrain cell and scan
caches before movement and raycasts. The character binding uses the
simulation pose without relying on drawing, and the owner is excluded
from its own movement sweeps. If the bound model or joint is unavailable,
the NPC piece is inactive. A missing scene rig or bone makes the file
unloadable.

The deformed mesh participates in regular terrain queries and uses its
original surface and layer. It uses the original edge path since a pose
can change a triangle fold. Moving-platform rider transport still uses
rigid platform pieces. Vehicle attachments and alternate character
render models use their existing collision paths.

In the authoring JSON, list one weight dictionary per mesh vertex, in
mesh-local vertex order. The following example describes a three-vertex
mesh using two scene specials.

```json
{
  "skins": [
    {"piece": 4, "rig": "bridge_root",
     "weights": [{"bridge_root": 1}, {"bridge_root": 0.5, "bridge_tip": 0.5}, {"bridge_tip": 1}]}
  ]
}
```

### C7. Runtime platform clones

The game can create collision instances of a scene platform through
`NewPlatInst(matrix, scene_instance)`. Bridges and moving objects created
at runtime use the same pool. Each clone shares its source's collision geometry,
surface and layer, and owns its previous transform, contact and spring state.
The caller supplies a fully initialized matrix that stays live until deletion.
Rotating clones use `PlatInstRotate` and take part in the regular platform
update.

`DeletePlatinst` detaches riders and recycles the clone's slot while preserving
the order and IDs of live platforms. Existing raycast handles skip retired
clones, even after slot reuse. Build a fresh handle to include newly spawned
platforms. The BVH mode grows the pool with the level's collision storage up to
the shared signed terrain-index limit. Retail and comparison modes keep their
fixed storage limits. C7 uses existing platform records in both TER and TERP.

## Errors you will meet

- `not a NAME_PC.TER (no TERP signature)`
- `TERP version 1.0 is obsolete; requires at least 1.1`
- `unsupported TERP version 2.0`
- `the header says N bytes, the file has M` (a truncated copy)
- `no CRC32: a NAME_PC.TER must carry one (write it again with the tools)`
- `CRC32 does not match: the file is damaged`
- `block XXXX must be understood and this reader does not know it`
- `mesh 'name': triangles 12 and 13 are not a pair`
- `mesh 'name': its groups hold 30 records, it has 31`
- `vertices 100..103 belong to no mesh`
- `piece 4 'lift': a platform's matrix is only its pivot`
- in the game's log: `terpc: … surface 'mud' is not in surfaces.txt; the disc's
  .ter applies`, `platform 3: the scene has no special 'lift' of its own`,
  `needs N bytes of superbuffer it does not have`

## Status

The final regression run after C7 was recorded on 2026-12-03.

| Part | State |
|---|---|
| Format 1.1 | Baseline for current files and future extensions |
| Road A in the game (`NUWORLD_TERPC=off\|on\|check`) | `ter-retail` matched all 40 levels and 2,755 pieces after `terraininit`, with both broad phases |
| `surfaces.txt` | Names and gameplay properties with built-in defaults |
| Road B (`NUWORLD_TERPC_BROADPHASE=retail\|bvh\|check`) | 37/37 replays passed in both `bvh` and `check` |
| Conversion at install time | not started: deferred, to be done with all PC formats |
| Road C | C1–C7 implemented. The C7 runtime fixture passed in fixed-capacity and BVH modes. |

Final verification:

- All 40 parity fixtures loaded as TERP 1.1 with their original collision
  payloads. A CASTLE overlay with a 1.0 header fell back to the disc terrain.
  An overlay written by the 1.1 authoring tool loaded successfully.
- Tests `terrainpc`, `terrain`, `terrain-bvh`, `terrain-retail`, `ter-retail`
  and `vfs` passed with floating-point traps enabled.
  The dense raycast fixture reaches the floor in `bvh` and is clipped at 508
  records in `retail`, as designed.
- The C7 fixture lands a character on a clone, moves it with the platform,
  removes the clone while carrying the character and reuses its slot. It
  confirms rider detachment, preserves the ID of a surviving clone, and
  verifies that saved and subset raycast handles skip the replacement while a
  fresh handle hits it. The pool held 4,100 simultaneous clones in BVH mode
  and refused an extra clone at the fixed retail limit.
- The 37 gameplay replays (1,500 vblanks, recorded input, floating-point
  traps on) passed in `check` and `bvh`. Check mode matched all 564,933
  ordered box queries. BVH mode dropped zero candidates across the replays.
- The final game build loaded the CASTLE overlay with two primitives and one
  skinned piece, captured frame 650 and exited successfully.
- Earlier captures with recorded input from frames 150 through 750 matched
  byte for byte in `retail` and `bvh` across JUNGLE, CASTLE and COLD_A
  (75 of 75 frames).

Against the plan written before road B:

- Done as planned: measurement first, a separate index (`src/port/terrainpc`,
  bridge `terrainpc_scan.c`) behind the game's own entry points, candidates in
  the old order, growing lists, the three modes, the file unchanged.
- Done differently: the gathering is changed in the decomp through two patch
  concerns (`99-terpc-bvh`, `99-terpc-capacity`) rather than replaced from
  the port; `check` proves the index against a linear walk of the same boxes,
  and the retail-versus-index difference is read from the stats
  (`NUWORLD_TERPC_STATS=1`).
- Not done, optional: a prebuilt index in the file (`BVHN`).
- Speed: the original-level measurements above show the cost of the BVH path.

The runtime defaults are `NUWORLD_TERPC=on` and
`NUWORLD_TERPC_BROADPHASE=bvh`. A missing or rejected `_PC.TER` falls back to
the disc's `.TER`. Re-export older mod terrain as TERP 1.1 before loading its
overlay. Set `NUWORLD_TERPC=off` to always load disc terrain, or
`NUWORLD_TERPC_BROADPHASE=retail` to use the original candidate limits.
The C loader requires a CRC32.
