# NAME_PC.AI: creatures, spawners and behaviours (design)

**Status: design proposal, 2026-12-06. Nothing is implemented yet.** This page
analyses the game's AI data and code and proposes the PC format and the work
plan that replaces them. The last section lists the decisions still open.

`NAME_PC.AI` will be **the creatures of one level**: where each enemy, animal,
collectible or boss appears, which behaviour it runs, and when it may appear.
It replaces the game's `NAME.AI`, a raw dump of positions, and sits beside it
(`LEVELS/A/VOLCANO/VOLCANO_PC.AI` next to `VOLCANO.AI`). The behaviours
themselves, today compiled into the executable, move to text libraries
(`.AIB`) that a modder can read and extend.

This page is for:

- people who will **implement** the reader, the converter and the bridge;
- people who will write **tools** (an editor page, a Blender exporter);
- people who want to know **what limits the original AI has** and which ones
  the PC format removes.

## At a glance

- **Text, not binary.** Where a creature stands and what it does are
  decisions, not motion. Following the project rule "binary for what moves,
  text for what you decide", spawners and behaviours are text in the NuCorePC
  syntax ([README.md](README.md#text-files)), like `NAME_PC.LGT`, `NAME_PC.PTL`
  and `NAME.OBT`. The only recorded motion in the AI family is the four rival
  jeeps of one level; it becomes ANP clips (the animation family).
- **Two modes, as LGT and PTL have.** `ai 1` holds only what the original game
  can express and loads into the game's own tables: converted levels play
  **exactly** as before. `ai 2` adds the PC features (parameters, names,
  facing, per-spawner ranges, conditions, events, more creatures at once,
  state-machine programs).
- **Behaviour is data.** The 107 creature types and their 88 programs leave
  the executable for a behaviour library, `assets/ai/retail.aib`, generated
  from the decompilation's tables. A level may add or override creatures.
- **Names, never addresses or table positions.** Creatures, characters,
  labels, native functions and game flags are named. Today the game binds a
  spawner to a 16-byte English string and decides some rules from a type's
  position in a C table; it also keeps code and variable addresses inside the
  behaviour data.
- **No fixed counts in the file.** Spawners, points and programs are as many
  as the file holds. How many creatures run at once is a runtime setting with
  the retail value as its default.

## 1. How the original AI works

You need this to understand the fields and the parity rules. Line numbers
refer to `decomp/src/game/ai.c` and `decomp/src/game/creature.c`.

### 1.1 Spawners: `NAME.AI`

The disc has 35 level `.AI` files (689 spawners, 1,206 points, 84 of the 107
types used; the largest, `CORAL.AI`, has 69). Layout, little-endian, no
signature, no version:

```text
i32 count
count times:
    char  name[16]     type name, zero-padded ("crab", "lizard a-b", "droid4 2")
    i32   points       how many points follow
    f32   x, y, z      `points` times
```

`LoadAI` (ai.c 3830) reads the file into the chase scratch buffer
(`Chase[3]`, 90,072 bytes), finds the type by name **and** point count
(`FindAIType`, linear `strcmp` over the 107 types), and appends an entry to
`AITab[96]` (`struct aitab_s`: type index, status, rail position, timers,
`pos[8]`, origin). An entry whose name or point count does not match is
dropped silently. `SaveAI` writes the same layout; only the in-game editor
(`edai.c`, the "AI Editor" debug menu) wrote these files.

`ResetAI` then computes each spawner's origin (the mean of its points), its
position along the level's rails (`GetALONG` on point 0) and whether it is
ahead of the last checkpoint (`AheadOfCheckpoint`): spawners behind the
checkpoint stay inactive after a restart.

### 1.2 Creature types and programs: in the executable

`AIType[107]` (ai.c 2933) maps a type name to a character (one of the game's
191, `CData`), a point count, a program and a respawn delay:

```c
{ 24, 2, CMD_CRAB, "crab", 0.0f },
{ 55, 2, CMD_SEAL, "seal", 3.0f },        /* respawns 3 s after dying */
{ 35, 4, CMD_ROOFSCORPION, "roof scorpion 4", 0.0f },
```

A program is an array of 12-byte commands `{ s32 cmd; nusintptr i; f32 f; }`.
There are **88 programs, 2,544 commands, up to 214 in one program**; nine
programs are shared by several types (`CMD_GEM` by five gems, `CMD_STAMPEDER`
by four animals). Variants that differ only in point count are separate types
("roof scorpion 2" and "roof scorpion 4", "droid4 2" and "droid4 4").

### 1.3 The interpreter: `MoveCreature`

`MoveCreature` (ai.c 4044) runs a creature's program once per game tick. The
instruction set has 142 opcodes ([appendix](#appendix-a-the-retail-instruction-set));
111 are used by the tables. Most opcodes are **instant**: they set a field and
the next command runs in the same tick. A few **wait**:

- `WAIT` (0x8A) runs the *tick step*: `ai.time += 0.02` (1/60 on NTSC), move
  the creature by its movement flags (straight to a target over a duration,
  along the points, in a circle, hopping, swimming…), turn it by its rotation
  flags, follow the terrain by its terrain flags, then test the armed events.
  The wait ends when `0 < duration <= time`, or when an event fires. A
  duration of 0 waits for an event only.
- `DIE` (0x8F) and `END` (0x90) run one tick step and then kill the creature.

Control flow:

- `LABEL n` marks a place; `GOTO n` jumps to it. Labels are found by a
  **linear search of the program at every jump** (`FindAILabel`). A missing
  label lands on command 0, which restarts the program (it happens once in
  the retail tables, in `CMD_DIVER`, after a wait that never ends).
- **Tests** (0x7E–0x84) evaluate a condition (player within a distance, on a
  side of the line between two points, dead, all crates broken, a point
  index, a counter, an action, a game flag…) and consume the next command,
  `IF_TRUE_GOTO` or `IF_FALSE_GOTO`.
- **Events** are interrupts for waits. A creature has **two event slots**;
  each is armed with a kind (20 kinds: player near or far in 3D or on the
  ground plane, near a point, touching, hitting, crates done, a C function
  returning true…), a distance, an optional point and a branch label. During
  a wait, the first slot that fires disarms both and jumps.

What the programs reach outside the creature:

- **C functions through pointers in the data.** `CALL_C` (0x85) calls the
  function whose address is in `i`; `EVENT0_FUNC` (0x76) polls one. Used by
  the three boss programs (water crunch, space crunch, space Cortex): 13
  functions, 23 commands.
- **Game variables through pointers in the data.** `POKE_GLOBAL` (0x5D) and
  `TEST_GLOBAL` (0x83) write and compare an `s32` at the address in `i`
  (`DrainDamage_Intro`, `CrunchTime_Intro`, `SpaceCortex_Back`,
  `SpaceCortex_Defeated`, `SpaceCrunch_Punch`).
- Animations by action number, sounds by id, debris and projectiles by type
  number, the pad's rumble, camera 0's judder.

### 1.4 The spawn manager: `ManageCreatures`

`ManageCreatures` (creature.c 1878) runs once per tick:

1. **Eight creature slots** (`Character[1..8]`; slot 0 is the player).
   A creature whose spawner origin is farther from the player than the
   activation range is switched off and removed two ticks later.
2. It picks one slot: the first free one, otherwise the next one in turn.
3. It looks for the **nearest eligible spawner** (by point 0) that has no
   creature: active (ahead of the checkpoint), its character's model loaded
   in this level, its respawn timer elapsed, and its type's special rule met.
4. If that spawner is nearer than the slot's current one, the slot's creature
   is switched off to make room, or, when the slot is free, the new creature
   is added if its origin is within range. **At most one creature starts per
   tick.**

The activation range is `AIVISRANGE = 25` units (the level's far clip on the
hub and on flagged levels); NuWorld's widescreen option already scales it
(`port/patches/70-widescreen`). A creature that dies with a delay of 0 does
not come back until a restart revives the spawners ahead of the checkpoint;
with a delay it comes back after that many seconds.

**Collectibles are creatures.** Crystals, clocks, crate gems, bonus gems,
coloured gems, power-up icons and the level's probe are AI types, and they
compete with the enemies for the eight slots. Their rules ("not if the crystal
was already taken", "not in a time trial", "only after the boss is beaten"…)
are hard-coded in `ManageCreatures` **by the type's position in `AIType`**
(cases 0x4C–0x5E). The interpreter also tests positions: `SET_VULNERABLE`
treats types below 0x3E differently, and the second part of a level keeps
only type 0x4F (the flying clock).

**The level decides which characters exist.** A type spawns only if its
character's model is in the level's model list, a table compiled into the
game (`game.c`, `LData[44]`). A spawner for a character the level does not
load never appears, and nothing says so.

### 1.5 The rival jeeps: `WEST_A.AI0` to `WEST_A.AI3`

These four files are **not** spawners. They are the recorded drives of the four
rival jeeps of *Smokey and the Bandicoot*, loaded by `LoadWesternArenaData`
(`jeep.c`, "loading Ai Paths") into the PS2's scratch memory. Each file is an
array of 28-byte records sampled 60 times a second (4,510 to 5,450 records):

```text
f32  quat[4]         body orientation
i16  x               x / 128
i16  y               y / 16384
i16  z               z / 80 + 380        (an offset that only fits this level)
u16  wheel_angle     steering, 65536 = one turn
i8   wheel_height[4] / 256
```

The playback interpolates two records (position linearly, orientation with
`NuQuatSlerp`, steering the short way round). The file index is the last letter
of the extension; the count is fixed at four.

### 1.6 AI that is not in the `.AI` files

For completeness, the same game keeps other AI elsewhere. This format does not
cover these systems yet ([road D](#road-d-the-other-hard-coded-ai)):

| System | Where it lives |
|---|---|
| Chases (boulders, bears, waves) | scene splines found by name (`chase_NN_trigger`, `…_trigger_event_KK`) and per-level tables in `game.c` |
| Vehicle-level enemies (gliders, bombs, subs) | `vehicle.c`, hard-coded |
| Boss logic beyond the programs | `UpdateCRUNCHTIME`, `UpdateDRAINDAMAGE` and friends in `ai.c` |
| The level's model list | `LData[]` in `game.c` |

## 2. The limits, and what the PC format does about them

| # | Limit today | Where | What it costs | PC answer |
|---|---|---|---|---|
| 1 | No signature, version or checks; a malformed file is read as garbage | `LoadAI` | no way to evolve the file | `ai 1` / `ai 2` header; errors with file and line |
| 2 | A spawner names its type with a 16-byte string; a wrong name or point count drops it silently | `FindAIType` | typos lose enemies without a word | names of any length; an unknown name is an error |
| 3 | Behaviour is compiled into the executable | `AIType`, `CMD_*` | nobody can add or change a creature without rebuilding the game | behaviour libraries in text (`.AIB`), level-local creatures |
| 4 | No per-spawner settings: no facing, speed, delay, range, condition | `aitab_s` | variants by copying types ("roof scorpion 2/4") | `ai 2` spawner fields and program parameters |
| 5 | At most 8 points per spawner, unnamed | `aitab_s.pos[8]` | path-shaped behaviours cannot have longer paths | any number of points, optionally named |
| 6 | At most 96 spawners, **not checked when loading** (a 97th overwrites memory); the editor stops at 96; a creature stores its spawner index in a `signed char` (127 at most) | `AITab[96]`, `creature_s.i_aitab` | a hard ceiling for bigger levels | spawners in a growable table, a wider index |
| 7 | At most 256 types (`u8 ai_type`), 107 in the game | `aitab_s.ai_type` | no room for libraries | indices assigned at load, no limit in the file |
| 8 | The file is read into the chase scratch buffer, size not checked | `LoadAI` | a file over 90,072 bytes overwrites memory | its own allocation |
| 9 | Eight creature slots, nearest first, one start per tick; collectibles use the same slots | `ManageCreatures` | in 9 of the 35 levels more than 8 spawners lie within 25 units of one spot (GARDEN 25, SNOW 14, CASTLE_C 13); far creatures pop in and out, more so with a wider view | `ai 2`: capacity, priority classes, several starts per tick |
| 10 | One activation range for every creature (25 units) | `AIVISRANGE` | big or flying creatures appear late; small ones are kept too long | range per creature type and per spawner |
| 11 | Code and variable addresses stored in the behaviour data | 0x5D, 0x76, 0x83, 0x85 | data that cannot leave the executable | natives and flags bound by name |
| 12 | Collectible rules and two interpreter tests depend on a type's position in `AIType` | `ManageCreatures`, 0x38 | reordering or extending the table breaks the game | named rules and flags on the creature |
| 13 | A creature appears only if the level's compiled model list loads its character, silently | `LData`, `CRemap` | adding a creature to a level needs a code change | the level file declares its characters ([road B](#road-b-runtime-capacity-mode-pc)) |
| 14 | Labels found by a linear search at every jump; a missing label restarts the program | `FindAILabel` | slow and error-prone | labels resolved at load; a missing label is an error |
| 15 | Times run in fixed ticks (`0.02` s, `1/60` on NTSC); turn rates and wobble speeds are angle steps *per tick*; angles are 1/65536 of a turn | `MoveCreature`, `port/values/hz.toml` | behaviour that depends on the refresh rate | explicit units in the text; per-tick values allowed only where retail used them |
| 16 | Two event slots per creature | `AI_s.event[2]` | complex reactions need workarounds | unlimited conditions in `ai 2` state programs |
| 17 | Rival jeeps: quantised samples with a level-specific offset, exactly four, index in the extension letter | `jeep.c` | one level only; no editing | ANP clips, float keys, any number of rivals |
| 18 | The disc revisions differ: 5 `.AI` files changed between the older and the later discs | `src/vfs/canon_table.inc` | a converter reading the raw disc can differ from what the game loads | convert from the files the VFS serves |

Things that are **not** limits and stay: the creatures' movement and turning
arithmetic, the terrain probes, the projectile, debris and sound calls. They
are game logic, not storage; `ai 1` runs them unchanged.

## 3. What the later engines of the same lineage did

Traveller's Tales kept developing this engine. Two later games show where the
AI went (read from the *LEGO Star Wars: The Complete Saga* decompilation,
`github.com/opensagadev/saga-pc`, its Android data, and the files of
*LEGO DC Super-Villains*):

| | Crash WoC (2001) | LEGO Star Wars TCS (2007) | LEGO DC Super-Villains (2018) |
|---|---|---|---|
| Placement | `NAME.AI`: name + points | `ai/NAME.ai2`: binary, version 1–20 gates each field; paths (node graphs with precomputed routes), areas, locators, locator sets, creatures (spawners with formation, respawn counts and times, activation, 4 script parameters, view/hear ranges), avoidance volumes | `NAME_AI.LED`: a self-describing object stream (class list with versioned, named fields); spawners with waves, caps and triggers; convex nav graph and a navmesh |
| Behaviour | 107 types, bytecode tables compiled into the game | text state machines (`.scp`): `state { Conditions { if X goto S } Actions { … } }`, sub-behaviours with a return state, global and level libraries listed in `script.txt`, level-wide scripts without a creature | a C-like script language (`.SF`) with states, variables, functions and loops |
| Binding to code | addresses in the data | condition and action **names**, looked up once at load in game and engine tables (~380 actions, ~220 conditions) | names, through action classes |
| Communication | addresses of C globals | named float "messages" | named values and hashes |

What we take from them:

- **Placement apart from behaviour**, with a global library and per-level
  additions looked up in a fixed order (TCS's `Source=Global|Level`).
- **Name binding resolved once at load** to indices, with arguments typed and
  parsed once (TCS kept action arguments as strings parsed again at run time;
  we do not).
- **State machines** with conditions that jump and actions that report "done"
  or "not yet" (TCS). They fit the retail model: a wait is an action that is
  not done yet; an event is a condition.
- **Spawner records with real settings** (respawn, activation, parameters,
  formation later), with defaults that make converted retail entries identical.
- **A shared board of named values.** NuWorld already has one: the signal
  registry ([README.md](README.md#signals-and-events)).
- What to avoid: TCS's 16-character names, `u8` counts and untagged sections
  that only a version number can tell apart (one of its shipped tails is read
  differently by the PC reader than it was written).

## 4. Design

### 4.1 Files

| File | Kind | Holds |
|---|---|---|
| `LEVELS/…/NAME_PC.AI` | text, `ai 1` or `ai 2` | the level's spawners, level settings, and creatures or programs that only this level uses |
| `assets/ai/retail.aib` | text, `aib 1` | the 107 retail creature types and their 88 programs, generated from the decompilation |
| `assets/ai/characters.txt` | text | the game's character names and numbers (the role `surfaces.txt` has for collision) |
| `assets/ai/natives.txt` | text | the names of the C functions and game flags programs may use, with their argument types |
| `*.AIB` in an overlay or mod | text, `aib 1` | more creatures and programs |
| `NAME_RIVALn.ANP` | binary, ANP | a recorded drive (the rival jeeps) |

Lookup order for a creature or program name: the level file, then `.AIB`
files of the overlay, then `retail.aib`. A name defined twice at the same
level is an error. Overriding a retail creature in a level is allowed and
reported in the log.

**Why text and no binary twin.** All retail behaviour is 2,544 lines; the
biggest level has 69 spawners. Parsing that is a fraction of the level load,
and the reader resolves everything (names, labels, units) once. A binary
cache can come later if a measurement asks for it.

### 4.2 The level file

```text
ai 1
; VOLCANO_PC.AI, converted from VOLCANO.AI

spawner {
    creature    crab
    point       -12.5 0.75 33.0
    point       -8.0 0.75 33.0
}

spawner {
    creature    "lizard a-b"
    point       4.0 1.0 -20.0
    point       6.0 1.0 -18.0
    point       8.0 1.0 -16.0
    point       10.0 1.0 -14.0
    point       12.0 1.0 -12.0
}
```

`ai 1` vocabulary:

| Word | Values | |
|---|---|---|
| `spawner { }` | block, repeats | one creature placement, in the order of the original file |
| `creature` | name | required; quoted when it has spaces |
| `point` | x y z | repeats; exactly as many as the creature declares |

Rules: coordinates are in the game's space; a converter writes each float so
that it reads back to the same bits (shortest round-trip form). Order is kept:
the game uses spawner order to break ties.

`ai 2` adds, per spawner:

| Word | Values | Default | |
|---|---|---|---|
| `name` | identifier | none | used by signals, events and tools |
| `point` | `[name] x y z` | | named points (`from`, `to`) when the creature declares names |
| `facing` | degrees | none | initial heading, when the program does not set one |
| `range` | units | the creature's, else the level's | activation radius |
| `respawn` | `never`, seconds, `checkpoint` | the creature's | when it may come back |
| `when` | condition | always | a spawn condition on signals and game state |
| `param` | name value | the program's | a program parameter for this spawner |
| `on_spawn`, `on_death` | event name | none | raised in the signal registry |

and, at the top of the file, a `level { }` block: `capacity` (creatures alive
at once), `starts_per_tick`, `range`, `despawn_margin` (a spawner switches off
a little farther than it switches on, so creatures do not flicker at the
edge), and `characters` (models the level must load for its creatures).

### 4.3 Creatures and programs: the `.AIB` library

```text
aib 1
; generated from decomp/src/game/ai.c

creature clam {
    character   clam
    points      1
    program     clam
}

creature seal {
    character   seal
    points      2
    program     seal
    respawn     3s
}

creature crystal {
    character   crystal
    points      1
    program     crystal
    rule        crystal
}

program clam {
    init
    set_obj_flags       0x5000
    place               0
    reset_anim          34
    probe_ground
    snap_to_ground
    set_rot_flags       0x0004
    set_turn_rate       1.7962646484375deg/tick
    duration_none
    wait
    end
}
```

A `creature` block:

| Word | Values | |
|---|---|---|
| `character` | name from `characters.txt` | the model and its animations |
| `points` | count, or names | how many points a spawner gives (names in `ai 2` libraries) |
| `program` | name | its behaviour |
| `respawn` | seconds | the retail `delay`; absent: never |
| `rule` | `crystal`, `clock`, `crate_gem`, `bonus_gem`, `red_gem`, `green_gem`, `blue_gem`, `yellow_gem`, `purple_gem`, `super_slam`, `power_icon` | the retail collectible rules, by name instead of by table position |
| `flags` | `second_part`, `legacy_vulnerable` | the two other position-based behaviours: kept in a level's second part (the flying clock), and the extra vulnerability bits `SET_VULNERABLE` gives types below 0x3E |

A `program` in `ai 1` / `aib 1` is a list of **operations**, one per retail
command, in the original order. The appendix gives the word for every opcode.
Operands are typed:

| Operand | Written as | Retail field |
|---|---|---|
| point | its index, or its name | `i` |
| angle | degrees, `90deg` (every 1/65536 of a turn is a finite decimal, so the conversion is exact) | `i`, u16 |
| turn rate | `deg/tick` for retail values (they are per tick on PAL and NTSC alike); `deg/s` in `ai 2` | `i` |
| duration | seconds, `2.5s` | `f` |
| speed | units per second | `f` |
| distance | units | `f` |
| probability | a fraction, `0.25` | `i` / 65536 |
| action, sound, debris, projectile | number today; names when the shared tables exist | `i` |
| flags | named bits; `0x…` accepted until the bit catalogue is done (phase A1) | `i` |
| label | a name (`label attack`, `goto attack`) | `i` |
| native | a name from `natives.txt` (`call water_crunch.punch1`) | `i`, a code address in retail |
| game flag | a name from `natives.txt` (`set_flag crunch_time.intro 1`) | `i`, a variable address in retail |

Retail label numbers are character codes (`97` is `a`); the generator writes
them as such (`label a`). The one retail jump to a missing label (`CMD_DIVER`)
becomes the explicit word `restart`.

Operands the interpreter never reads (the `f` of `WAIT` in the penguin
programs, of `IF_TRUE_GOTO` in the crab, of `CAMERA_JUDDER`) are not written.

### 4.4 State programs (`ai 2`)

New behaviours are easier to write as state machines, the model TT moved to.
A state lists conditions that jump and actions that run in order; an action
reports "not done" to be run again next tick, like a retail wait.

```text
program guard {
    param       speed       3.0
    param       sight       8.0

    state patrol {
        when    player.near $sight          goto chase
        when    signal castle.alarm == 1    goto chase
        do      walk_to to speed $speed
        do      walk_to from speed $speed
        do      repeat
    }

    state chase {
        when    player.far 12               goto patrol
        when    player.near 1.5             goto attack
        do      run_towards player speed $speed * 1.5
    }

    state attack {
        do      anim attack
        do      hit_player
        do      goto chase
    }
}
```

- Conditions and actions bind by name to the native tables once at load; an
  unknown name or a wrong argument type is an error with file and line.
- Times and rates are per second; the runtime advances them by the game tick,
  so a behaviour is the same at 50 or 60 ticks a second.
- Signals: `signal NAME` reads the registry, `set NAME value` writes it,
  `raise NAME` raises an event. The retail boss flags become signals
  (`crunch_time.intro`).
- `program level { }` without a creature runs once per level (TCS's level
  scripts): waves, arena doors, boss phases.
- A program is either operations or states, not both.

### 4.5 Rival recordings

```text
rival {
    clip        WEST_A_RIVAL1        ; WEST_A_RIVAL1.ANP
}
```

A clip holds the body as vector curves (position: linear; orientation: a
quaternion, spherical), keyed at 60 frames a second, and the steering angle
and the four wheel heights as named scalar curves. Conversion writes the
values the game computes (`x / 128`, `y / 16384` and `z / 80 + 380`, in float
arithmetic, so the floats are bit-identical) and unwraps the steering angle so
that straight interpolation follows the game's shortest turn.

ANP today has no named scalar curves outside joints. NXG CUT already has them
(`SIGS`, `signal { name, curve }`); the proposal is to add the same table to
ANP as **ANP 1.2**. A reader that predates it skips the table.

Whether `NuQuatSlerp` matches ANP's spherical rule (shortest way, straight
blend above 0.9995) must be checked before claiming parity.

## 5. Loading it into the game: road A (parity)

Road A changes **where the data comes from**, not what the game does. The
game's own `MoveCreature` and `ManageCreatures` keep running; the bridge
fills their tables from the PC files.

```text
src/port/aipc/              the PC library, no game dependency
    aipc_text.c             tokens to a model (the NuCorePC text reader)
    aipc_library.c          creatures and programs, lookup order, overrides
    aipc_ops.c              the operation table: word, opcode, operand types
    aipc_compile.c          program to command records: labels, units, natives
    aipc_check.c            validation, messages with file and line
src/port/aipc_bridge.c      the only file that sees both worlds
port/patches/99-aipc-*      concerns (hooks and capacity), under NW_HOST
tools/ai_tables.py          decomp tables to retail.aib, and back (check)
tools/ai_convert.py         NAME.AI to NAME_PC.AI (stdlib; the editor can use it)
```

What the bridge does, in order:

1. Read `retail.aib`, the overlay's `.AIB` files and `NAME_PC.AI`; resolve
   names; refuse the level on any error (and fall back to `NAME.AI` with a
   log line, as the other PC formats do).
2. Compile every program used by the level into retail command records:
   operations to opcodes, degrees to angle steps, labels to retail label ids,
   native and flag names to the addresses the game has.
3. Build the creature-type table with the **retail types first, in retail
   order** (so the position-based checks still see the same positions), then
   the new types. Fill `AITab` from the spawners and call the game's
   `ResetAI` as before.

Patches the bridge needs (concerns, legacy path unchanged when off):

| Concern | Change |
|---|---|
| `99-aipc-load` | `InitAI` asks the bridge first; `LoadAI` stays for the fallback |
| `99-aipc-capacity` | `AITab` and `AIType` become growable; `creature_s.i_aitab` and `aitab_s.ai_type` widen; `pos[8]` becomes a pointer into a points array; the scratch buffer is no longer used |
| `99-aipc-rules` | the collectible cases, the second-part test and the `SET_VULNERABLE` test read the creature's `rule` and `flags` instead of its table position |

Switch: `NUWORLD_AIPC=off|on|check`, like `NUWORLD_TERPC`. `check` loads both
files and compares the tables field by field at load.

**How parity is verified** (the project rule: logic and data bit-exact):

1. **Library round trip.** `tools/ai_tables.py` compiles `retail.aib` back to
   88 arrays and compares them with the decompilation's, command by command:
   identical except the unread operands listed in 4.3 and the one `restart`.
2. **Levels.** All 35 `.AI` files, read through the VFS, convert and load
   into `AITab` with every float bit-identical (`check` mode, and a ctest
   like `ter-retail`).
3. **Gameplay.** The 37 recorded gameplay replays run with `off` and `on`
   and must give the same creature state every tick (position, heading,
   action, slot) and identical captures on one GPU.
4. **Rival jeeps.** Sampling the ANP clips gives the same position,
   orientation, steering and wheel heights as the legacy playback at every
   tick of a replay of the level.

## Road B: runtime capacity (mode pc)

These change what the player sees, so they are **declared choices in `ai 2`**,
never applied to `ai 1` files.

- **Capacity.** The number of creature slots comes from `level { capacity }`
  (default 8). `Character[9]` becomes a pool sized at level load.
- **Priorities.** Collectibles and the level's probe never lose their slot to
  an enemy; bosses are pinned.
- **Starts per tick.** More than one creature may start in a tick.
- **Ranges.** Per creature and per spawner, with a despawn margin; the
  widescreen scaling folds into the level's range.
- **Characters.** The level's `characters` line adds models to the level's
  load list; a creature whose character is not loaded is an error at load,
  not a silent absence.
- **Search.** With hundreds of spawners the nearest-spawner scan moves to a
  coarse grid; the retail levels (69 at most) do not need it.

## Road C: the PC behaviour runtime

A new interpreter, `NuAIPCRun`, beside the legacy one, for `ai 2` state
programs: separate code, a `PC` name, one bridge, as for the other PC systems.

- Instructions are pre-compiled: labels and states are indices, natives are
  indices into a table, arguments are typed values. No string handling and no
  search at run time.
- Native actions and conditions are C functions registered by name with an
  argument signature (`natives.txt` documents them for authors).
- Units are seconds and degrees; the runtime converts to the game tick.
- Movement and turning reuse the game's own routines (terrain probes,
  `NuAtan2D`, the creature's move info), so a PC creature walks on the same
  ground with the same collision.
- Later, if levels ask for it: named path graphs (nodes with a radius,
  connections, routes) as TCS had, for creatures that must find their way.

## Road D: the other hard-coded AI

After A to C, the same treatment can reach the AI that does not live in the
`.AI` files: chase triggers (scene splines found by name today), the vehicle
levels' enemies, the bosses' C logic and the level model lists. Each is its own
design; none is needed for the format above.

## 6. Writing and tooling

- **Editor.** A spawner overlay in the editor's 3D view (as the collision
  overlay), creature picker from the libraries, point snapping to the ground
  (the retail editor did it with `AdjustPosY`).
- **Blender.** Spawners as empties with the creature as a custom property and
  points as child empties, through glTF, like the other formats' bridges.
- **Install.** Conversion of `NAME.AI` and of the rival recordings joins the
  install-time conversion of the other PC formats.

## 7. Errors a reader must report

| Error | Example |
|---|---|
| unknown word, missing or extra value | `VOLCANO_PC.AI:12: 'pont': unknown word` |
| unknown creature, program, character, native or signal | `creature "crabb" not found (level, overlay, retail)` |
| wrong number of points | `crab needs 2 points, spawner has 3` |
| label or state not found | `program diver: goto 'x': no such label` |
| operand of the wrong type or unit | `set_turn_rate: 90deg/s is not allowed in an ai 1 program` |
| `ai 2` word in an `ai 1` file | `'facing' needs ai 2` |
| value out of range | `probability 1.5 not in [0, 1]` |

## 8. Decisions to take, and the plan

Decisions the project owner should confirm:

1. **`retail.aib` generated at build time** from the decompilation (proposed:
   the tables are code already in the repository; generating keeps one source
   of truth and puts no game data in the repository) or committed as a file.
2. **ANP 1.2 with named scalar curves** for the rival recordings (proposed),
   or a small format of the AI family.
3. The **default capacity for `ai 2` levels** (proposed: 8, the retail value;
   authors raise it per level).

Plan, each phase verified before the next:

| Phase | Work | Done when |
|---|---|---|
| A1 | `ai_tables.py`, `retail.aib`, the operation table, the flag-bit catalogue | the 88 arrays round-trip |
| A2 | `ai_convert.py`, `src/port/aipc/`, the bridge, `99-aipc-*`, `NUWORLD_AIPC` | 35 levels identical at load, replays identical |
| A3 | ANP 1.2 signals, rival clips, jeep playback from the clips | replays of *Smokey and the Bandicoot* identical |
| B | capacity, priorities, ranges, characters | an `ai 2` test level with 24 creatures |
| C | state programs, `NuAIPCRun`, natives registry, signals | a new creature written only in text |
| D | chases, vehicle enemies, boss logic | separate designs |

## Appendix A: the retail instruction set

The word each opcode gets in `ai 1` programs. "Uses" counts the 2,544 commands
of the 88 tables; opcodes with 0 uses exist in the interpreter only. Operand
letters: `p` point, `a` angle, `r` turn rate, `t` seconds, `v` speed, `d`
distance, `n` number, `F` flags, `L` label, `N` native, `G` game flag.

| Op | Word | Operands | What it does | Uses |
|---|---|---|---|---|
| 00 | `init` | | clear the creature's AI state | 88 |
| 01 | `place` | p | put the creature on point p; it becomes the current point | 88 |
| 02 | `place_player` | p | put the player on point p | 0 |
| 03 | `snap_to_ground` | | stand on the last probed ground (or hang from the roof) | 46 |
| 04 | `raise` | d | move up by d | 8 |
| 05 | `place_between` | n | put it at fraction n between the current two points | 3 |
| 06 | `place_beside_player` | | put it where the player projects on the current line | 0 |
| 07 | `place_between_points` | p p n | at fraction n between two given points | 2 |
| 08 | `place_last` | | put it on the last point | 1 |
| 09 | `target` | p | aim at point p | 35 |
| 0A | `target_here` | | aim at where it stands | 1 |
| 0B | `target_ground` | | lower the target to the ground | 1 |
| 0C | `target_raise` | d | raise the target | 2 |
| 0D | `target_between` | n | aim at a fraction of the current line | 0 |
| 0E | `target_beside_player` | | aim where the player projects on the line | 0 |
| 0F | `target_between_points` | p p n | aim at a fraction between two points | 2 |
| 10 | `target_next` | | aim at the next point (wraps) | 8 |
| 11 | `target_previous` | | aim at the previous point (wraps) | 1 |
| 12 | `target_last` | | aim at the last point | 0 |
| 13 | `target_random_in_sphere` | d | random point within d of the wobble centre | 1 |
| 14 | `target_random_on_sphere` | d | random point at d from the wobble centre | 0 |
| 15 | `target_random_point` | | aim at a random point | 1 |
| 16–1A | `count_set`, `count_random`, `count_add`, `count_up`, `count_down` | n | the creature's counter | 1 |
| 1B–1F | `hits_set`, `hits_random`, `hits_add`, `hits_up`, `hits_down` | n | the creature's hit counter | 2 |
| 21 | `heading` | a | set the heading | 1 |
| 22 | `face_point` | p | turn towards point p | 42 |
| 23 | `face_player` | | turn towards the player | 9 |
| 24 | `face_camera` | | turn towards camera 0 | 4 |
| 25 | `face_target` | | turn towards the target | 1 |
| 26 | `face_centre` | | turn towards the mean of the points | 1 |
| 27 | `face_creature` | | turn towards the nearest creature of the looked-for character | 0 |
| 28 | `face_look_point` | | turn towards the game's look point | 6 |
| 29 | `heading_random` | | random heading | 10 |
| 2A | `turn` | a | add to the heading | 10 |
| 2B | `rail_update` | n | recompute its rail position | 0 |
| 2C | `face_rail` | a | face along the rail, plus an offset | 0 |
| 2D | `set_turn_rate` | r | turning speed | 41 |
| 2E | `turn_rate_random` | r | random turning speed up to r | 1 |
| 2F | `wobble_centre` | | the wobble centres on where it stands | 12 |
| 30 | `wobble` | r d | wobble phase speed and size | 12 |
| 31 | `look_for` | character | character that `face_creature` looks for | 0 |
| 32 | `turn_rate_flip` | n | reverse the turn with probability n | 2 |
| 33 | `turn_offset` | a | offset added to turn targets | 1 |
| 34 | `forget_ground` | | no ground known | 7 |
| 35 | `probe_ground` | | probe the ground and its slope | 49 |
| 36 | `align_to_ground` | | tilt with the ground | 38 |
| 37 | `attack` | n | how its attack locators hurt | 50 |
| 38 | `vulnerable` | F | what can hurt it | 61 |
| 39 | `death_anim` | n | its death animation | 4 |
| 3A | `kill_anim` | n | the player's death animation when it kills | 2 |
| 3B | `attack_locators` | F d | which locators hurt, and their radius | 11 |
| 3C | `duration` | t | the next wait lasts t | 35 |
| 3D | `duration_from_speed` | v | the next wait lasts the trip to the target at v | 30 |
| 3E | `duration_anim` | n | the next wait lasts the next animation (n times) | 47 |
| 3F | `duration_to_frame` | n | lasts until animation frame n | 30 |
| 40 | `duration_anim_rest` | n | lasts the rest of the animation | 26 |
| 41 | `duration_none` | | the next wait ends only on an event | 69 |
| 42 | `duration_random` | t | random duration up to t | 24 |
| 43 | `duration_add` | t | longer by t | 21 |
| 44 | `duration_from_turn` | | lasts the turn to the target | 4 |
| 45 | `rumble` | n | pad rumble | 1 |
| 46 | `buzz` | n | pad buzz | 3 |
| 47 | `reset_anim` | action | start an action from its first frame | 90 |
| 48 | `anim` | action | blend to an action | 153 |
| 49 | `force_anim` | action | keep this action every tick (-1: off) | 1 |
| 4A | `idle_update` | n | run the character's idle logic every tick | 1 |
| 4B | `phase` | a | circle or swing phase | 0 |
| 4C | `phase_random` | | random phase | 5 |
| 4D | `speed` | v | movement speed | 7 |
| 4E | `speed_random` | v | random speed up to v | 0 |
| 4F | `speed_add` | v | faster by v | 0 |
| 50 | `direction` | n | circling sense | 0 |
| 51 | `direction_random` | n | random sense | 3 |
| 52 | `distance` | d | stored, never read | 0 |
| 53 | `radius` | d | circle radius | 2 |
| 54 | `height` | d | hop, hover or rise height | 4 |
| 55 | `set_move_flags` | F d | how waits move it (and hop height) | 126 |
| 56 | `set_rot_flags` | F n | how waits turn it (and spins) | 106 |
| 57 | `set_ground_flags` | F | how waits follow the terrain | 103 |
| 59 | `anim_frame` | n | jump to an animation frame | 3 |
| 5A | `anim_frame_random` | | random animation frame | 3 |
| 5B | `hide` | | invisible | 11 |
| 5C | `show` | | visible | 10 |
| 5D | `set_flag` | G n | write a game flag | 7 |
| 5E | `current_point` | p | first point of the current line | 9 |
| 5F | `other_point` | p | second point of the current line | 8 |
| 60 | `set_obj_flags` | F | set object flags (roof walker…) | 77 |
| 61 | `clear_obj_flags` | F | clear object flags | 17 |
| 62 | `projectile` | n | projectile type for `fire` | 10 |
| 63 | `projectile_target` | p | projectile aims at point p | 0 |
| 65 | `sound_volume` | n | volume of the next sound | 6 |
| 66 | `sound_pitch` | n | pitch of the next sound | 1 |
| 67 | `sound` | sound | a sound without position | 0 |
| 68 | `sound_here` | sound | a sound at the creature | 48 |
| 69 | `sound_here_volume` | sound n | with a volume | 2 |
| 6A | `explode` | p d | an explosion at a point or here | 5 |
| 6B | `fire` | F | fire from the selected locators | 10 |
| 6C | `camera_judder` | | shake camera 0 | 8 |
| 6D | `debris` | debris | debris at its feet | 12 |
| 6E | `debris_middle` | debris | debris at its middle | 1 |
| 6F | `scene_anim_reset` | | reset the bound scene object's animation | 1 |
| 70 | `scene_anim_start` | | start it | 1 |
| 71 | `kill_player` | n | kill the player | 1 |
| 72 | `push_player` | v | push the player along its heading | 1 |
| 73 | `scale` | n | the creature's scale | 12 |
| 74, 75 | `on0`, `on1` | kind d | arm event slot 0 or 1 | 64 |
| 76, 77 | `on0_native`, `on1_native` | N | arm a slot with a native condition | 2 |
| 78, 79 | `on0_goto`, `on1_goto` | L | where the slot jumps | 45 |
| 7A, 7B | `on0_point`, `on1_point` | p | the slot's point | 6 |
| 7C, 7D | `on0_flags`, `on1_flags` | F | the slot's flags | 0 |
| 7E | `test` | kind d | test a condition | 22 |
| 7F | `test_anim` | action | test the current action | 1 |
| 80 | `test_point` | p | test the current point | 2 |
| 81 | `test_count` | n | test the counter | 1 |
| 82 | `test_hits` | n | test the hit counter | 1 |
| 83 | `test_flag` | G n | test a game flag | 2 |
| 84 | `test_player` | character | test the player's character | 0 |
| 85 | `call` | N | call a native | 21 |
| 86 | `touch_mask` | F | what `test touch` looks at | 2 |
| 87 | `become` | character | change its character | 0 |
| 88 | `player_becomes` | character | change the player's character | 0 |
| 89 | `swap_with_player` | | swap characters with the player | 0 |
| 8A | `wait` | | run the tick step until the duration or an event | 265 |
| 8B | `label` | L | a jump target | 96 |
| 8C | `goto` | L | jump | 65 |
| 8D | `if_true` | L | after a test: jump if it held | 25 |
| 8E | `if_false` | L | after a test: jump if it did not | 4 |
| 8F | `die` | n | one tick step, then die | 11 |
| 90 | `end` | n | end of the program; dies like `die` | 88 |

Opcodes 0x20, 0x58 and 0x64 do not exist (the interpreter would treat them as
`wait`).

Event kinds for `on0`/`on1` (the distance is the operand): 0 player within
(body centres), 1 player within (feet), 2 and 3 player inside or outside the
current line's lateral range, 4 and 6 player near or far from the slot's
point on the ground plane, 5 and 7 the same in 3D, 8 in contact with the player
(contact type 2), 9 player dead, 10 and 11 player near or far, 12 and 13 the same on the ground
plane, 14 all crates broken, 16 touching the player, 18 hit by a kill contact,
19 hit by an attack, 20 a native condition. Kinds 15 and 17 do nothing.

Test kinds for `test`: 0 and 1 player near or far, 2 and 3 the same on the
ground plane, 4 and 5 inside or outside the lateral range, 6 player dead,
7 all crates broken, 8 and 9 the current or other point equals the operand,
10 and 11 the current or other point is the last, 12 and 13 the current point
is the first, 14 touching what `touch_mask` selects.

Retail quirks a re-implementation must keep for parity (road A keeps them by
running the game's own interpreter): `fire` takes its momentum from one
locator past the selected ones; `camera_judder` ignores its strength;
`projectile` and `touch_mask` hold only until the next wait in the same tick;
`on0_flags`/`on1_flags` write the event flags through the neighbouring field;
an `end` reached exactly as its wait elapses reads past the program.
