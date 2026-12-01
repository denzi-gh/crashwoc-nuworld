# The `.SUB` subtitle format

A `.SUB` file contains all the subtitles for one game language. It stores dialogue timed to a voice recording and numbered lines that a cutscene can display on its own. The files are plain UTF-8 text, so you can edit them in a text editor such as Notepad.

## Read a `.SUB` file

```text
;; A line starting with a semicolon is a comment.

voice ITAIR01.VAG 11569
      0    4640  "Lo-Lo: So you're Crash Bandicoot? I've heard of you!"
   4640    7680  "Lo-Lo: Are you the hero I'm supposed to wipe out?"

text 5 "Crash: A line shown in a cutscene."
```

The example uses an Italian voice filename and English text to illustrate the syntax. In the actual language file, use that language's audio filenames and translations.

1. `voice ITAIR01.VAG 11569` starts a block for the audio file `ITAIR01.VAG`. The optional `11569` is the recording's duration in milliseconds (11.569 seconds). If you omit the duration, the game uses the end time of the last subtitle in the block.
2. Each timed line has a start time, an end time, and the text in double quotes. The first line appears from the start of the recording to 4.640 seconds in. The second runs from 4.640 to 7.680 seconds. Keep lines in chronological order and avoid overlaps. One line can start at the exact time the previous line ends.
3. `text 5` defines a standalone subtitle with ID `5`. A cutscene can display it using `text_id 5`. Its timing comes from the cutscene's `.TXT` file.

The game reads everything between the first and last double quotes on a line, so the subtitle itself can contain double quotes. A prefix like `Lo-Lo:` displays the speaker's name in a separate colour.

Use the voice file's basename, such as `ITAIR01.VAG`, from `SFX\VCE_.\`. Filenames are case-insensitive. Each language has its own voice files, such as `USAIR01.VAG` for English and `ITAIR01.VAG` for Italian.

Voice subtitle timing follows audio playback. This keeps the text synced with the voice during gameplay, during cutscenes, and after a skip.

## Find and edit your language file

The six source files are in `assets/subtitles/`.

| File | Language |
|---|---|
| `english.sub` | English |
| `french.sub` | French |
| `german.sub` | German |
| `italian.sub` | Italian |
| `spanish.sub` | Spanish |
| `dutch.sub` | Dutch |

- **Change text or timing.** Edit the existing line in the file for your language.
- **Add a line to an existing voice recording.** Insert a timed line in the right place under its `voice` header.
- **Add subtitles for a new voice recording.** Start a `voice` block with its `.VAG` filename, then add the timed lines below it.
- **Try changes without rebuilding.** Copy the full language file to `SUBTITLES\<LANGUAGE>.SUB` in the game data or a mod. For English, use `SUBTITLES\ENGLISH.SUB`. The game loads the file the first time it needs subtitles after launch. The copy replaces the entire built-in file for that language, so include all the entries you want to keep.

The build embeds the files from `assets/subtitles/` in the executable. If there is no override, the game uses the built-in subtitles. If an override contains an error, the log reports the line and the reason, and the game falls back to the built-in file for that language.

The subtitle data previously lived in C tables in `src/port/subtitles.inc`. The reader is now in `src/port/subtitle_catalog.c`.

## Display a subtitle in a cutscene

The `.TXT` file next to a `.CSP` can display a subtitle during a shot, including when no voice is playing. Use `text` to write the line directly or `text_id` to look it up in the active language's `.SUB` file.

```text
subtitle {
    text        "Coco: It's written right here."
    start_time  12
    end_time    18
}
subtitle {
    text_id     5
    start_time  30
}
```

Here, `start_time` and `end_time` are **frames within the shot**. The first block displays its text from frame 12 to frame 18. The second displays the language file's `text 5` from frame 30 through the end of the shot. If you omit `start_time`, the subtitle starts at the first frame. If you omit `end_time`, it stays until the last frame. When a voice subtitle and a cutscene subtitle are active at the same time, the game displays the voice subtitle.

## Change how subtitles look

The global settings live in the `subtitle` block in `assets/subtitles/style.txt`. To override them without rebuilding, place a copy at `SUBTITLES\STYLE.TXT` in the game data or a mod. You can also set the same fields in a cutscene's `subtitle` block to style that one line.

| Field | What it controls | Default |
|---|---|---|
| `colour` | Subtitle text colour. Choose `orange`, `red`, `gold`, `blue`, or `green`. | `orange` |
| `speaker_colour` | Colour of the `Name:` prefix. Uses the same five colours. | `blue` |
| `scale` | Text size. `1` is the game's original size and `0.8` is smaller. | `1` |
| `align` | Screen position. Choose `centre`, `top`, `top_right`, `right`, `bottom_right`, `bottom`, `bottom_left`, `left`, or `top_left`. | `bottom` |
| `pos x y` | Exact position. Each coordinate ranges from `-1` to `1`, from left to right and bottom to top. | Uses the position set by `align`. |

All fields in the default style file are commented out, so the subtitles keep the game's original appearance.

The game's font is built from 3D letter models with colours stored in their textures and vertices. This limits the available colours to the five listed above. Arbitrary RGB colours would require new textures or a different way to draw the letters. The game reads `fade_time` but skips applying it because the letters lack adjustable opacity. Using an image-based or TrueType font would require a new text renderer.

## Verification

- The six `.SUB` files reproduce the 324 voice entries and 1,226 subtitle lines from the original C tables byte for byte.
- The `subtitles` test checks every built-in line, the reader, and rejection of invalid input files. It also checks the default style, per-block style fields, and subtitle placement.
- The cutscene test covers `.TXT` subtitle blocks with both inline text and numbered references.
- Set `NUWORLD_SUBTITLES=1` to enable subtitles in a capture that skips reading the game settings.
