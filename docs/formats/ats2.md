# ATS V2: material effects

ATS is the game's format for animating materials. The original, **V1**, is a
small program per material: show a texture frame, wait, jump, repeat. **V2** is
NuWorld's: declared data, starting with the line `ats 2 NAME`.

Both are plain text and both load. A file without `ats 2` is V1 and runs as it
always did. A V2 effect replaces the V1 script of the same name.

| | V1 (original) | V2 |
|---|---|---|
| Shape | instructions: jumps, loops, subroutines | data: tracks with keys and properties |
| Animates | the texture frame, from the model's list | frames, UVs, flashes, named values for materials and direction |
| Time | whole game frames | seconds, or frames at any rate, exact; the game's clock or a cutscene's |
| Interpolation | none | step, linear, smooth, Bézier; cosine wave; pulses |
| Starts | when the material is created | from the clock, from an event, with a delay |
| Signals | 32 unnamed bits | a registry by name |
| Images | the model's list only | also a PNG beside the file |
| Errors | silent | file, line and reason |
| Editing | restart the game | hot reload |

Unlike ANP and NXG CUT this format has no binary part. An editor for it is a text
editor with a validator and, ideally, a timeline preview.

## Lexical rules

- `;` starts a comment that runs to the end of the line.
- One property per line: a word and its values, separated by spaces or tabs.
  No `=`, no commas, no terminators.
- A block opens with `{` at the end of the line, separated by a space, and
  closes with `}` on a line of its own.
- A value with spaces goes in double quotes.
- Numbers are decimals (`0.45`, `-1`) or ratios of whole numbers (`1/3`,
  `30000/1001`). A decimal needs a digit on both sides of the point: `.3` and
  `3.` are refused. No exponents.
- `a..b` is an inclusive range of whole numbers.
- Words are lower case. Unknown words, duplicates and wrong argument counts
  are errors.
- At most 24 words on a line, 255 characters a word, 31 characters a name.
- A file has no ceiling on its tracks, image rows, conditions or events: the
  reader grows them as the file asks. The only bound is 64 MB of memory an
  effect, against a broken file. A `param` has at most four parts.

## The head

The head lines come **in this order**. Only the first two are required.

| Line | Meaning |
|---|---|
| `ats 2 NAME` | version and the effect's name. A material finds the effect by this name, and it prefixes the effect's signals |
| `time seconds` \| `time frames RATE` | the unit of the file's times. `RATE` may be a ratio. Delays written with `after` are always seconds |
| `clock game` \| `clock cut` | where time comes from. `game` (default): the scene's time. `cut`: the time of the cutscene the effect belongs to |
| `mipmaps off` \| `generated` | for images: build the mip chain, or force level 0 |
| `sharing shared` \| `independent` | whether several materials share one state (default) or each has its own |
| `start EVENT [after S]` | the `param` tracks start from an event, `S` seconds later |
| `event ...` | the file's own events, as many as it needs, see [Events](#events) |

Then the tracks, in any order. A file may have events and no tracks.

## Tracks

### `param`: a value over time

A scalar curve. It publishes the signal `EFFECT.TRACK`, which materials and
the game read by name. It holds **exactly one** of `key`, `wave` or `pulse`.

```text
param level {
	playback    loop
	duration    2.05
	key         0       0       linear
	key         0.9     15
	key         1       0
}
```

| Property | With | Meaning |
|---|---|---|
| `key T V [step\|linear\|smooth]` | keys | value `V` at time `T`; times strictly increase. The word says how the curve travels to the **next** key: `step` (default) holds, `linear` ramps, `smooth` eases in and out (`u*u*(3-2u)`) |
| `key T V bezier IN_DT IN_DV OUT_DT OUT_DV` | keys | a Bézier key with handles relative to it, the same cubic as in NXG CUT and ANP. `IN_DT` is 0 or negative, `OUT_DT` 0 or positive. When the next key is not a Bézier key its in handle is a third of the way back |
| `playback once\|loop` | keys | `loop` repeats and needs `duration` |
| `duration D` | keys | the loop's period, at least the last key's time. Only with `playback loop` |
| `wave cosine PERIOD` | wave | a raised cosine of that period between the two values of `range` |
| `pulse sine N SPACING WIDTH` | pulses | `N` sine pulses, one every `SPACING` units, `WIDTH` wide (whole numbers, width at most spacing) |
| `period P` | pulses | how often the series repeats (a whole number). Required |
| `jitter FRACTION SEED` | pulses | a random delay up to that fraction of the period (at most 1), with a fixed seed |
| `range LOW HIGH` | wave, pulses | the two values it moves between. Required |
| `start EVENT [after S]` | all | this track starts from an event; overrides the head's `start` |
| `parts A B [C [D]]` | keys | the track is two to four values with one set of key times. The first row of the block |
| `event NAME at\|below V after S` | all | an event tied to the curve, see below |

Before the first key the value is the first key's; after the last, the last
key's.

A param with `parts` is how a colour or a position moves as one thing:

```text
param tint {
	parts       r g b
	key         0       1 0 0       linear
	key         10      0 1 0.5
	key         20      0 0 1       smooth
	key         30      1 1 1
}
```

Each key gives a value a part, then `step`, `linear` or `smooth`, or `bezier`
followed by four handle numbers a part (`IN_DT IN_DV OUT_DT OUT_DV`, as a plain
Bézier key). The track writes one signal a part, `EFFECT.TRACK.PART`. It takes
`playback`, `duration` and `start`, not `wave`, `pulse` or `event`. A `.looks`
drive given `EFFECT.TRACK` takes the parts `r g b a` or `x y z w` for a field of
that many values. In a `clock cut` file no track may be called `frame`: that signal is the
clock's own.

### `sequence`: texture frames

The images of the model's texture list, one after another.

```text
sequence fill {
	frames      0..12
	step        0.6
	start       864.4
}
```

| Property | Meaning |
|---|---|
| `frames A..B` | indices into the model's list, shown in order |
| `step S` | above 0. How long one frame shows, in the file's units. `frames` and `step` come together |
| `image N TIME [to TIME]` | in place of `frames` and `step`: the next image of a list, for its own time, as many rows as it needs |
| `rest N` | the image between plays: before the start, around a period's play, after a `once` |
| `on SIGNAL` | the track starts when that event happens, or when that signal is first positive; it does not stop |
| `start T` | when it starts |
| `playback once\|loop\|pingpong` | default `once`. The length comes from `frames` and `step` (a `duration` here is refused) |
| `before first\|restore` | before the start: the first image (default) or the material as it was |
| `finish hold\|restore` | at the end: keep the last image (default) or restore |
| `source resource FILE.png` | a PNG beside the `.ats` instead of the model's list; needs `frames 0..0` |
| `period P` | the images play **once in each period** of `P` units instead of once in all. With `playback once` or `pingpong`, not `loop`. At least as long as one play |
| `jitter FRACTION SEED` | with `period`: each play first waits a random number of whole steps, up to that fraction of the period (at most 1, and the wait plus one play must fit the period). The seed fixes the pattern |
| `while SIGNAL`, `unless SIGNAL` | the track plays only while the signal is positive (`while`) or is not (`unless`). As many rows as it needs; all of them have to agree |

A sequence with a period is how something happens now and then, such as a
blink:

```text
sequence lid {
	frames      0..3
	step        2
	playback    pingpong
	period      120
	jitter      3/4 7
}
```

Every 120 units the lid closes and opens once (0 1 2 3 2 1, then back on 0),
starting somewhere in the first three quarters of the period. Within a period,
before the play the track is as before its start (`before`), and after it as
after its end (`finish`): a `pingpong` is back on its first image, a `once`
holds its last or restores.

The wait is `hash(N * SEED) mod (steps + 1)` whole steps, where `N` is the
period's number from 1 and `steps` is the fraction of the period counted in
steps. It does not depend on
the images, so **tracks with the same period, step, jitter and seed start
together**, whatever their frames: two eyes, or a light and its glow, need no
link between them. The hash is `nw_curve_hash32` in `src/script/curves.c`, the
one behind a `param` track's `pulse` delays.

A sequence is either `frames` and `step`, or a list of `image` rows. A list
says each image and its time, in any order, and so the things a range cannot:
an eye that shuts faster than it opens, a pause on one image.

```text
sequence lid {
	image       2 1
	image       3 2 to 8
	image       2 1
	image       1 1
	rest        0
	period      100
	jitter      4/5 7
}
```

- `image N TIME`: image `N` for that time, in the file's units.
- `image N TIME to TIME`: for a seeded time between the two, in whole units,
  different at each play. It needs a `period` and a `jitter`, whose seed it
  uses (`jitter 0 SEED` for a seed and no wait).
- A list plays `once` or `loop`. There and back is written out, not
  `pingpong`. Its `jitter` waits whole units.
- `rest N` is the image the track is on when it is not playing. Without it a
  track is on its first image before its start and holds its last after;
  `before restore` and `finish restore` still restore.

A track with `on SIGNAL` waits for that signal: until it comes the track is
(note: "as before its start" means its first image, unless it has `rest` or
`before restore`; a track that should show nothing while it waits says
`before restore`)
as before its start, and then its time counts from there. For an event that
is when it happens; for any other signal, the first time it is positive. It
does not go back when the signal turns off, which is how V1's `On` without an
`Off` is written.

A track with `while` or `unless` rows **listens to signals**. While they do
not all let it play it shows nothing, as if it were not there. Its time counts
from the moment they last began to let it, so a `once` plays again each time
the signal comes on.

When two image tracks are on a material at the same instant, **the one
written later covers the other**. Write the plain state first and what
interrupts it after:

```text
sequence plain {
	frames      0..0
	step        1
}

sequence gold {
	frames      1..1
	step        1
	while       game.signal.2
}
```

The signal can be any name of the registry: a `param` track of another effect,
a cutscene's signal, an event, or one of the game's own (below).

### `uv`: moving coordinates

```text
uv flow {
	duration    4
	playback    loop
	offset linear {
		key     0   0 0
		key     4   1 0
	}
	scale       1 1
	pivot       0.5 0.5
	address     repeat
}
```

| Property | Meaning |
|---|---|
| `offset U V` \| `offset linear\|step { key T U V ... }` | shift: a constant or a curve |
| `scale U V` \| `scale linear\|step { key T U V ... }` | scale |
| `rotation G` \| `rotation linear\|step { key T G ... }` | rotation in degrees, clockwise |
| `pivot U V` | the centre of scale and rotation, a constant between 0 and 1 (default 0.5 0.5) |
| `address repeat\|clamp\|mirror` | what happens outside 0..1 |
| `start`, `duration`, `playback`, `before`, `finish` | as for sequences. `playback` other than `once`, and `finish restore`, need a `duration`, which must reach the last key |
| `while SIGNAL`, `unless SIGNAL`, `on SIGNAL` | as for sequences. A track its signals shut has no say on the material |
| `period P`, `jitter FRACTION SEED` | as for sequences, with a `duration`: the track plays once in each period (`playback once`), after a seeded wait of whole units |

Keys increase strictly; a curve needs at least one. Two tracks of one file,
other than `param` tracks, cannot share a name.

### `burst`: flashes

Switches between two images in bursts, driven by a deterministic integer
program (`src/script/bursts.c`).

```text
burst flashes {
	frames      0 1
	algorithm   hash_bursts_1
	slot        90
	seed        2654435761 40503
	seed_mode   fixed
	delay       0 39
	flashes     2 5
	on          2 4
	off         2 5
}
```

- Everything is required except `seed_mode`. `frames` is the OFF and ON pair;
  `delay`, `flashes`, `on`, `off` are inclusive whole-number ranges.
- `slot`, and the low ends of `flashes` and `on`, are above 0.
- `seed_mode fixed` (default) repeats the same burst every run; `session`
  mixes in a value chosen by the game.
- `start` and `before` are allowed; `playback`, `duration` and `finish` are
  not: a burst has no last frame.
- `chance N`, 0 to 100, is how likely a burst is in each slot (100 when not
  given).
- `while SIGNAL` and `unless SIGNAL` switch the track as they do a sequence. A
  burst has no `on SIGNAL`: `on` is its own word, how long a flash is lit.

### `legacy_script`: the original language

A script track holds a program in the game's original scripting language,
the one V1 files are written in. It is a bridge, kept while effects are being
rewritten as sequences: it is for effects that have to behave
exactly as an original script: the game's own interpreter runs it, so it
shows the same images on the same frames and draws the same random numbers.

```text
ats 2 CrtxBlnk

time        frames 60

legacy_script {
	scriptname CrtxBlnk
Start:
	rate 1 0
	tex 0
BlinkLoop:
	wait 0 180
	tex 1
	wait 0 7
	tex 2
	tex 0
	goto BlinkLoop
}
```

- A script is its file's **only track**, and the head is `ats 2 NAME` and
  `time frames 60` with nothing else: the interpreter steps once a game frame
  and knows nothing of clocks, events or other tracks.
- The commands are those listed under [Converting V1 scripts](#converting-v1-scripts),
  in any case, with their values **apart by spaces**. `scriptname` repeats the
  effect's name. A row of one word ending in `:` is a label.
- Unlike the original reader, this one checks: an unknown command, a missing
  or extra value, a value that is not a whole number, a jump to a label the
  script does not have, a label written twice are errors, with their line.
- A script file takes the place of the original at the same path: the game
  reads it where it reads its scripts. It cannot be named in `ats.txt` or a
  cutscene's `ats` word, and it is not reloaded while the game runs.
- What it cannot do is what the other tracks can: be sampled at any instant,
  follow a cutscene's clock, move UVs, write signals.

## Events

An event is a signal that happens once, at an instant. An event no file
declares never happens.

| Where | Line | When it happens |
|---|---|---|
| in a `param` | `event NAME at V after S` | the curve reaches `V`, plus `S` seconds |
| in a `param` | `event NAME below V after S` | the curve, having reached `V`, drops below it |
| in the head | `event NAME after EVENT [S]` | `S` seconds after another event; chains work in any order |
| in the head, `clock cut` only | `event NAME frame F [after S]` | the effect's cutscene reaches frame `F` |

Events are resolved until none fires, so a chain completes within one frame. A
track may start from an event of its own file.

Example: one effect declares `bolt.first` when its `formed` curve reaches 1,
plus half a second; a second effect starts 0.8 s after `bolt.first`, a third
0.25 s after it.

## Signals

A registry by name, shared with cutscenes
([README.md](README.md#signals-and-events)).

- Every `param` track writes `EFFECT.TRACK`, created on first use.
- Every `clock cut` effect writes `EFFECT.frame`.
- Events are signals: 0 until they happen.
- The game writes `game.signal.0` to `game.signal.31`, 1 while it holds that
  texture signal on. They are the signals V1 scripts follow with `On` and
  `Off`. The ones the game ever turns on:

  | Signal | On while |
  |---|---|
  | `game.signal.1` | the player is dead as an angel or frozen. In the logos movie: it plays from its start |
  | `game.signal.2` | the player's mask is the golden one. In the logos movie: it was resumed at the title |
  | `game.signal.5` | the player is dead |
  | `game.signal.6` | the level is number 0x17 |
  | `game.signal.8` | the weather boss's skeleton timer runs |
  | `game.signal.9` | the weather boss is dead (it stays on) |

## How an effect reaches the screen

**Per model.** An effect with a `sequence`, `uv` or `burst` binds to the
materials that name it (the model's or scene's `scriptname`, in any case) and
advances by itself.

**Per scene.** An effect with only `param` tracks or only events needs no
model: it lives with the scene that lists it.

**In place of an original script.** With `NUWORLD_ATSPC=on`, when the game asks
for one of its scripts (`ATS\CRASH\RIGHTEYE.ATS`) it reads the V2 effect at
that same path instead: a loose file of the data folder or of a mod, else the
one NuWorld ships in `assets/ats`. The effect plays in the levels the game
loads that script in. A path without an effect, or whose effect does not
read, is left to the original script, and the log says why. The bridge is
`src/port/atspc.c`.

Otherwise an effect is listed in one of two places:

- the `ats` word of a cutscene's `.TXT` ([cut-nxg.md](cut-nxg.md#the-text-nametxt));
- `ats.txt`, where `cut N` and `level N` open a section and the indented lines
  name `.ats` files:

  ```text
  cut 0
  	opening/logos.ats
  	opening/vortex.ats
  ```

Files are looked for in a live folder if one is set, then on the disc and in
mods, then among the files built into the executable.

**Hot reload.** With `NUWORLD_OPENING_LIVE` set to a folder shaped like the
disc, the game checks the folder once a second and reloads changed `.ats` and
`.looks` files from the instant it is at. A file with an error is reported
(file, line, reason) and the previous version stays in use.

## The `.looks` file

Beside a model (`TITLE.LOOKS` beside `TITLE.GHG`), it says **how a material is
made** and **which signal moves its fields**. The `.ats` says how a value
changes over time; the `.looks` says how a material reacts to it.

```text
looks 1

material button gloss {
	lit         .95 .10 .05
	shade       .35 0 0
	lamp        .15
	glow        .6 .05 .02
	drive       lamp    button.glow
	drive       glow    button.glow     multiply
}

slot 7 button
```

| Line | Meaning |
|---|---|
| `looks 1` | the format version, first |
| `material NAME SHADER { ... }` | a recipe. `SHADER` is `gloss`, `metal` or `vortex`; inside, its fields by name. Fields left out are 0 |
| `drive FIELD SIGNAL [scale N] [offset N] [multiply] [when SIGNAL]` | inside a material: the field takes `signal * scale + offset`; `multiply` multiplies the recipe's value instead; `when` applies it only while the other signal is positive |
| `slot N NAME` | the model's material `N` wears the recipe |
| `default NAME` | the recipe for slots not listed |
| `split N PREFIXa..b GROUP` | the joints `PREFIXa`..`PREFIXb` each get their own copy of material `N`: the group's slots 1, 2... |
| `count GROUP SIGNAL off NAME lit NAMEa..b [soft N] [times SIGNAL]` | slot `n` of the group wears `lit` `n` while the signal is above `n - 0.5`, else `off`. With `soft` it passes from one to the other as the signal goes from `n - 1` to `n - 1 + N`; `times` is how much of `lit` there is, 0 to 1 |
| `object NAME { slot ... default ... }` | in a scene: only for that object's geometry |

The field names of each shader are in `src/gfx/material_schema.h`. Note that
`.looks` numbers follow looser rules than `.ats` (`.95` is accepted there). A
`drive` naming a signal nobody writes is an error.

`glow` is a material's own light, blurred round it by the renderer: its strength
is its colour, which may pass 1, and it reaches as far at any resolution. The
`metal`'s `electricity` glows by itself.

## Validating a file

The reference is `compile()` in `src/port/nutexanm.c`, about 650 lines with
its helpers; every refusal has a fixed English message, reported as
`file:line: reason`. `tests/c/test_texanim.c` lists dozens of texts that must
be refused. A validator worth having:

1. reads the head in order, then the tracks;
2. keeps times as exact fractions rather than floats, as the game does (it
   converts everything to whole ticks of a common clock and refuses a file
   whose clock would not fit 64 bits);
3. checks each track's property set after its closing brace (one generator per
   `param`, required properties, `loop` with `duration`, `frames` and `step` or
   `image` rows, a period long enough for the longest play and the jitter);
4. checks names: 1 to 31 characters, no duplicate `param`, no duplicate among
   the other tracks.

## Converting V1 scripts

There are two ways, and V1 files keep loading meanwhile.

**As a `legacy_script` track, by a program.** Every V1 script converts without a
person: its commands go into a `legacy_script` block under the V2 head. Nothing is
approximated, since the same interpreter runs them. The rules:

1. The head is `ats 2 NAME` (the name the script gives with `Scriptname`) and
   `time frames 60`.
2. Values are written apart by spaces (V1 also took commas).
3. What the original interpreter skipped in silence is left out: a word that
   is no command, values past a command's own, the rest of a line after a
   label. A label written twice keeps its last place, as it did.
4. A value that is not written, which the original read as 0, is written 0.

All 34 scripts of the disc convert this way; two had a label written twice.

Checked in the game: with the 34 converted files in place of the originals,
39 levels were played to frame 900 and 15 frames of each compared with the
original scripts'. In 34 levels every frame is the same picture, pixel for
pixel. The other five (`volcano`, `water`, `fire_r`, `fire_b`, `seashell`)
do not give the same pictures twice with the original scripts either, so
they say nothing. No converted file was refused.

**As sequences, by hand.** Rewriting a script with `sequence` tracks gives an
effect that can be sampled at any instant, follows a cutscene, reloads while
the game runs. It is not the same frames where the original uses random
numbers. The rest of this section says how.

For reference, V1 is a list of commands (any case; values separated by spaces,
tabs or commas), run once per game frame, 60 ticks a second at 60 Hz:

```text
Scriptname <name>        the name models find it by
Tex <n>                  show frame n, then wait the rate
TexAdj <step>,<lo>,<hi>  move the frame by step within lo..hi, then wait the rate
Rate <ticks>,<rand>      the wait after Tex and TexAdj (plus up to rand-1 at random)
Wait <ticks>,<rand>      wait
Repeat <n>,<rand> ... RepEnd       repeat n times (0: for ever)
UntilTex <cond> <n>      ... or until the frame compares so with n
Btex <cond> <n> <label>  branch on the current frame
Goto / Gosub <label>, Ret, Label <name>, End
On <s> / Off <s>         where to go when the game turns signal s (0-31) on or off
XDef <name>, XRef <name> entry points shared between scripts
```

What maps cleanly:

| V1 pattern | V2 |
|---|---|
| `Tex a` ... `Tex b` in order at a fixed `Rate r`, for ever | `sequence` with `frames a..b`, `step r+1` under `time frames 60`, `playback loop` |
| the same, played once and ending on `End` | `playback once` (the last frame holds) |
| `TexAdj 1,lo,hi` up, then `TexAdj -1,lo,hi` down, for ever | `playback pingpong` |
| `Repeat` ... `TexAdj 1,lo,hi` ... `UntilTex = hi`, then back to the start | `frames lo..hi`, `playback loop`: counting up to an image needs no branch |
| a fixed `Wait` before starting | `start T` |
| a random `Wait`, a few frames, back to the rest image, for ever (a blink) | `period` and `jitter` |
| a master script calling slaves with `XRef` at each blink | the same `period`, `step`, `jitter` and seed on each track |
| `On s` ... `End`, `Off s` ... `End` | one track `while game.signal.s`, one `unless game.signal.s` |
| `On s` playing a few frames once | a `playback once` track `while game.signal.s`: it plays from each time the signal comes on |
| two signals that both matter (an eye: dead, angel) | a track a state, the plain one first: a later track covers an earlier one |
| `Tex` rows out of order, or of different lengths | `image N TIME` rows |
| `Wait n,rand` holding an image | `image N TIME to TIME` |
| the image shown while waiting | `rest N` |
| `On s` with no `Off s` | `on game.signal.s` |

Worked examples, each with the V1 script it comes from, are in
[examples/ats](examples/ats): a blink, a master and its slave, a switch, an
eye, a loop.

What does not come out the same:

- **Random numbers.** V1 draws its waits, one after another, from the engine's
  global random number generator, which the cloud and water effects draw from
  too: its frames depend on how many numbers were drawn before. V2 uses a
  seeded hash of the period's number, so that any instant can be sampled on
  its own. A converted blink looks the same and is not the same frames.

The rest carries over: a random hold is `image N TIME to TIME`, images out of
order are a list of `image` rows, the image between blinks is `rest N`, and
`On s` with no `Off s` is `on game.signal.s`.

Read by hand on the disc (PAL 1.03, `ATS.DAT`, 34 scripts), with those
differences:

| | Scripts |
|---|---|
| a plain loop (`holo`, `ripples`) | 2 |
| a blink or a flicker (`crtxblnk`, `blkfd`, `blkfd2`, two `blink`, `titlelgt`) | 6 |
| a master and its slaves (`eelmstr`/`eelslv`, `lnkmstr`/`lnkslv`, `elecy`/`elecy2`/`elecys`) | 7 |
| an image switched by a game signal (`akuaku`, `angel`, `crunch`, and Crunch's `lnkmstr`, `lnkslv`, `lnkslv2`) | 6 |
| eyes: blink, dead, angel (`lefteye`, `righteye`, `lefteyec`, `rghteyec`, `crncheye`) | 5 |
| the title's vortex (two scripts; NuWorld already replaces it with a V2 effect) | 2 |
| an image on and off for random times both ways (`blink2`, `blink_01`): only with a fixed on time | 2 |
| waiting for signals 0, 3 or 4, which the game never turns on (`splash`, `jeepbrk`, `jeepind`, `font`): a still image | 4 |

**All 34 are written this way** in `assets/ats`, each at its script's path,
and play in the game with `NUWORLD_ATSPC=on`. Each was compared with its
script over 40,000 frames, the two run side by side with the signals the game
sends (the original language run by an interpreter of it, the effect by a
sampler that follows the game's):

| | Effects |
|---|---|
| the same image on every frame | 14 |
| the same images, for the same share of the time (within 3%), in as many plays: random waits | 16 |
| different on purpose | 4 |

The four are the eyes of Crash and Coco. In the original, once the player
has died the eye no longer blinks (the script ends after reopening it) until
the player has been an angel; the effect's eye goes on blinking. Leaving
that signal out, they are the same look too.

An effect may be worn by models whose texture lists differ. A track that asks
a model for an image it does not have is left out for that model, with a line
in the log, and the effect's other tracks play (in the original, such a
command read past the end of the list).

In the running game the effects were played in the 39 levels to frame 900
with no effect refused. They have not been looked at on screen one by one.

Two things the comparison found on the way, worth knowing when writing one:
a track that waits with `on` shows its first image unless it says
`before restore`; and a `period` a frame too long makes an effect that
hardly rests visibly slower.

**Mind the rate.** After `Tex`, V1 waits `r` more frames: under `Rate r` an
image stays `r + 1` game frames (`Rate 1` is two frames an image, what the
original scripts' notes call 30 fps). Under `time frames 60` a V2 `step` is in
those same frames, so the step is `r + 1`.

One script has been swapped into the running game to check this: `holo`, which
22 materials wear in the hub. With `frames 0..3`, `step 2`, `playback loop` the
V2 effect puts every one of them on the same image as the V1 script on every
frame compared (40 in a row from the level's start). With `step 1` it ran
twice as fast, which is how the rule above was found.

## Known gaps

- Lists of PNGs as a sequence and texture atlases are not supported.
- Material recipes are applied by the remade opening only, not yet to every
  model that has a `.looks` file.
