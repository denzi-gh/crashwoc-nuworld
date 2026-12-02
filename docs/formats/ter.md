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

The specification, in Italian, is
[docs/ter-pc-spec.md](../ter-pc-spec.md); the analysis of the old format and of
what later engines of the same lineage did is
[docs/ter-format.md](../ter-format.md). This page and the code say the same
thing: `crashWoCEditor/ter_format.py` and `ter_convert.py` (Python, the
reference), `src/port/terrainpc/` (C).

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

The names and where each comes from (the game's code) are in the
[specification](../ter-pc-spec.md), paragraph 6. One surface and eight layers
are marked "not confirmed": the code shows no more than their number.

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

## Road B: a new broad phase

Road A keeps the old engine's structures, so it keeps their limits: 2 048
pieces, 128 platforms, 508 records a query (the rest are ignored: the cause of
falls through the floor in dense places), a 5 × 5 grid of piece centres, boxes
in X and Z only (a multi-storey level scans every storey), 128 wall points a
query. Road B removes them **without changing the narrowphase**, so the game
still plays as before wherever the old limits did not bite.

1. **Measure first.** Count, in captures of every level, the queries that hit
   the 508 cap and the time spent in `ScanTerrain*` (bench and teleport
   method). This says where B changes behaviour and by how much it helps.
2. **A separate system** beside road A (`NuTerrPC…` in `src/port/terrainpc`,
   one bridge): at load, a bounding volume hierarchy of the level's records in
   world space with 3D boxes; one small hierarchy per platform in its own
   space (a query is moved into it by the inverse of the instance's matrix, as
   the game already does).
3. **The same entry points.** `NewScan…`, `NewRayCast…`, `NewShadow…`,
   `NewTerrain…` keep their signatures; only the gathering of candidates
   (`ScanTerrain`, `ScanTerrainHandel`, `ScanTerrainPlatform`, the wall scan)
   is replaced. Candidates are handed to the unchanged narrowphase **in the
   old order** (piece, group, record), so that equal-time hits resolve as
   before.
4. **No silent caps.** Candidate lists grow; pieces and platforms are as many
   as the file has; walls get a hierarchy of stretches.
5. **Modes and proof.** `NUWORLD_TERPC_BROADPHASE=retail|bvh|check`: `check`
   runs both and compares every query's candidates, logging only where the old
   one was cut. `ter-retail` and the captures must stay identical except at
   the logged places.
6. **The file.** Nothing changes. An optional block (`BVHN`, minor 1, not
   "must be understood") may later carry a prebuilt hierarchy for slow
   machines; a reader without it builds its own.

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
