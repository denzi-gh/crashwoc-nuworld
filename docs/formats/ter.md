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

This page is the specification. It and the code say the same thing:
`crashWoCEditor/ter_format.py` and `ter_convert.py` (Python, the reference),
`src/port/terrainpc/` (C). Where the work stands is in [Status](#status).

## At a glance

- Signature `TERP`, version 1.0, little-endian, no pointers, a CRC32.
- A container of its own, not the one of ANP/CSP: collision is a family of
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
| Friction and behaviour of a surface, bounce of a platform | still in the game's code; text later ([road C](#road-c-new-features)) |
| The matrix of a moving platform at run time | the scene's instance the platform follows |
| Primitive shapes (spheres, boxes) | nothing yet: the old type 3 was never used by any level ([road C](#road-c-new-features)) |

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

**Units and axes.** The game's units, Y up. Nothing is mirrored in the file.
(The glTF the editor exports mirrors Z, to match the scenes' glTF; see
[Blender](#authoring-in-blender).)

## The container

```text
header, 32 bytes
  0x00  4   signature    "TERP"
  0x04  2   major        1
  0x06  2   minor        0
  0x08  4   blocks       rows of the block table
  0x0C  4   flags        bit 0: the file has a CRC; others 0
  0x10  4   size         of the whole file, in bytes
  0x14  4   crc32        of bytes 0x20 to the end (zlib's CRC-32) when flags bit 0, else 0
  0x18  8   reserved     zeros

block table, right after: 16 bytes a block
  0x00  4   id           four ASCII characters
  0x04  4   flags        bit 0: must be understood
  0x08  4   offset       from the start of the file, a multiple of 16
  0x0C  4   size         in bytes
```

A reader:

- refuses another signature, a higher major, a size that is not the file's, an
  unknown header flag, a wrong CRC (or a CRC without the flag), a block outside
  the file or overlapping another or the table, a block id given twice, a
  missing mandatory block;
- accepts a higher minor; skips a block it does not know **unless** that block
  is marked "must be understood" (then it refuses the file and names it);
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
      0x04 u16 kind         0 fixed, 1 platform
      0x06 u16 flags        bit 0: a platform turns with its instance
      0x08 u32 mesh         row of MESH
      0x0C u32 special      a platform: name of the .gsc special; a fixed piece: NONE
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
`TERRAIN/SURFACES.TXT` in the data folder replaces it). The syntax is the
NuCorePC text syntax: a word and its values a line, `;` starts a comment.

```text
surface ground    0
surface ice       10
layer   none      0
layer   water     1
```

A name or a number given twice, a number outside the game's tables (16
surfaces, 11 layers), an unknown word: an error with the file and line. A
`NAME_PC.TER` that uses a name the table does not have is refused by the game,
which then plays the `.TER`. Renaming a surface in the table makes the files
using the old name unreadable until they are converted again.

Each name comes from what the game's code does with the number: the flags of
`TerSurface` (0x01 kills, 0x02 bounces, 0x04 reflects, 0x10 can be hung from,
0x20 slides) and the tests on numbers in `creature.c`, `move.c`, `game_obj.c`,
`game_deb.c` and `jeep.c`. "Not confirmed" means the code shows no more than
the number.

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

## Loading it into the game's terrain (road A)

This is how NuWorld loads it today, and how any engine with this lineage's
terrain code (Nu2 `terrain.c`: `TerrainSituType`, `TerrainGroupType`, `tertype`,
`WallSplineType`) can play a level **exactly** as the original. The editor's
`ter_convert.game_view()` does the same in Python and is the reference.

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

```text
python ter_tool.py convert LEVELS/A/JUNGLE_R/JUNGLE.TER -o JUNGLE_PC.TER
python ter_tool.py verify  <the disc's LEVELS folder>       (40/40: the game reads the same)
python ter_tool.py dump    JUNGLE_PC.TER
```

(in `crashWoCEditor`, with its own Python: `python\python.exe`).

- **Read the files the game reads.** On twenty levels NuWorld's file system
  does not serve the PAL 1.03 disc's `.TER` and `.GSC` as they are but in their
  later discs' form (`src/vfs/canon_table.inc`). The editor's `disc_canon.py`
  does the same; a converter that reads the raw files converts a collision the
  game does not use (`CASTLE.TER`: 346 144 bytes on the disc, 353 716 read).
- One mesh a piece; vertices equal to the bit are shared (−0 stays apart
  from +0); triangles in record order, `(p0 p1 p2)` and `(p3 p2 p1)` with the
  pair flag; `info[0] = 0xFF` (the old crush marker) becomes the surface in
  `info[1]`, layer 0 and the crush flag; `NORM` and `GRPS` from the file; a
  translation matrix for each piece; each platform's special found in the
  `.GSC` from the instance number; the walls' X and Z.
- Refused rather than guessed: a type 3 chunk, a rotation in the old table, a
  full wall stretch the file already marks boxless (none on the disc).

## Authoring in Blender

`crashWoCEditor/ter_gltf.py` (and the editor's PC tab, page *Collisione
_PC.TER*) exports a `NAME_PC.TER` to glTF 2.0 and back:

- the glTF is in **the space of the editor's scene export** (Z mirrored,
  triangles turned the other way so they still face up): import the level's
  scene too and the collision lies on it;
- each piece is a node with its mesh (`piece_0012`, or the special's name
  for a platform); each surface a material named `surface [+ layer] [+ crush]`
  with the same in its extras (`extras.ter`); each wall a vertical ribbon
  (`wall_000`) from below the level to above it, its points also in the
  node's extras;
- back, with the original as base: a piece or wall the program gave back as it
  was stays **bit for bit** (triangles, pairs, `NORM`, `GRPS`); a changed piece
  takes the glTF's triangles, normals by the rule, groups of 16; new nodes are
  new fixed pieces; missing ones are dropped and listed. A piece moved by less
  than 1e-6 keeps its matrix (Blender writes 8.9e-16 as 0).

Tested with Blender 3.4: six levels through import and export untouched come
back byte-identical; an edited vertex and a moved wall come back as one changed
piece and one changed wall. The Italian how-to is
`crashWoCEditor/blender/LEGGIMI.md`.

## Road B · broad phase

`NUWORLD_TERPC_BROADPHASE` selects the runtime search for both disc terrain
and `_PC.TER`. The collision entry points, narrow phase and file format are
shared by all three modes.

| Mode | Runtime behavior |
|---|---|
| `retail` (default) | Walk the original candidate order and apply retail limits. |
| `bvh` | Index cells, world-space pieces, local-space record groups and wall spans. Each tree returns candidates in input order. Small record groups use a linear walk. The existing filters, layer masks and rotating-platform path still apply. Candidate lists, handles, transformed records and wall points grow when required. |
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
This command replays the six affected levels with the recorded input.

```text
python tests/level_check.py <NuWorld.exe> <data root> castle castle_c cast_bug weather ballsof space_r --terrain-stats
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

To load an authored `_PC.TER` above 2,048 pieces or 128 platforms, select
`NUWORLD_TERPC=on` and `NUWORLD_TERPC_BROADPHASE=bvh`. The loader allocates
larger tables for the level and releases them with its heap. Piece IDs and
piece-list offsets are signed 16-bit. The runtime accepts up to 32,639 pieces
including platforms, with a separate reservation of 128 slots for temporary
pickups. The on-disk groups, wall point counts and scene instance IDs retain
their validated ranges.

The final BVH passed all 37 gameplay replays. In check mode, 564,924 ordered
box queries matched their linear references. Thirty PNGs from JUNGLE and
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

Each feature is an optional block or a longer row with a minor version bump.
A feature that changes how the level plays when ignored is marked "must be
understood", so an older reader refuses the file instead of playing it wrong.
Converted levels keep the parity mode; the features are for new or edited
levels.

| Step | What | In the file | Must be understood |
|---|---|---|---|
| C1 | **Walls with a height**: a bottom and a top, so a wall can be jumped over or end | block `WHGT`: `f32 bottom, top` a wall (NaN: unbounded) | yes |
| C2 | **Primitive shapes**: spheres, boxes, capsules, cylinders, fixed or following a special; far cheaper than their triangles | block `SHAP`: kind, binding (fixed/special), matrix, sizes, surface, layer | yes |
| C3 | **No snagging on seams**: flags on each triangle side (shared and flat, convex, concave) so the edge test skips inner sides | block `EDGE`: 3 bits a triangle, worked out by the tools | no (without it the game collides as today) |
| C4 | **Surfaces in text**: friction and behaviour (kills, bounces, reflects, hang, slide), sounds, dust, by name in `surfaces.txt`, replacing `TerSurface`/`TerLayer` in the code; their defaults are the old tables | text only | — |
| C5 | **Layers as real bits**: up to 32 named layers, masks chosen by name in the game's queries | text and game code | — |
| C6 | **Collision that follows a skinned mesh** (as the later engines' "terrain skin"): a piece bound to a model's bones, rebuilt every frame | block `SKIN`: bone and weight per vertex; piece kind 2 | yes |
| C7 | **Platforms cloned at run time** (a pool of moving pieces) | game code only | — |

Each step follows the same path as road A: specification, editor (reader,
writer, glTF, view), port (reader, bridge, mode switch), tests (a positive and
a negative control), captures.

## Errors you will meet

- `not a NOME_PC.TER (no TERP signature)`, `version 2.0, this reader knows 1.x`
- `the header says N bytes, the file has M` (a truncated copy)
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

Checked on 2026-12-03 from a clean build of the working tree (nothing
committed for road B yet).

| Part | State |
|---|---|
| Format 1.0, converter, editor tools | done: `ter_tool.py verify` 40/40 levels read the same |
| Road A in the game (`NUWORLD_TERPC=off\|on\|check`) | done: `ter-retail` 40/40 levels and 2,755 pieces identical after `terraininit` |
| `surfaces.txt` names | done; one surface and eight layers "not confirmed" |
| Blender glTF and the editor's collision page | done: six levels byte-identical through Blender 3.4 |
| Road B (`NUWORLD_TERPC_BROADPHASE=retail\|bvh\|check`) | done, see below |
| Conversion at install time | not started: deferred, to be done with all PC formats |
| Road C | not started |

Road B, re-run for this check:

- Tests `terrainpc`, `terrain`, `terrain-bvh`, `terrain-retail`, `ter-retail`
  and `vfs` pass; `ter-retail` also passes with the broad phase set to `bvh`.
  The dense raycast fixture reaches the floor in `bvh` and is clipped at 508
  records in `retail`, as designed.
- The 37 gameplay replays (1,500 vblanks, recorded input, floating-point
  traps on) all pass in `check` and in `bvh`. `check`: 564,934 ordered box
  queries, 0 mismatches. Retail clipping: CASTLE 80 calls / 145,125 records,
  CASTLE_C 15 / 521, CAST_BUG 53 / 13,242, WEATHER 140 / 6,176, BALLSOF 1 /
  233, SPACE_R 10 / 3,173. `bvh`: 0 clipped calls, 0 rejected records or wall
  segments in all 37 levels.
- Captures with recorded input, `retail` against `bvh`, frames 150 to 750:
  JUNGLE, CASTLE and COLD_A, 75 of 75 byte-identical.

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
- Speed: the index is not faster on the original levels (it removes the
  clipping, it does not save time); `retail` stays the default broad phase.

Open decisions: whether the CRC is required in converted files; the defaults of
`NUWORLD_TERPC` (today `off`) and `NUWORLD_TERPC_BROADPHASE` (today `retail`).
