#!/usr/bin/env python3
"""The .TXT of each original cutscene shot, from the game's own tables and code (decomp/src/game/cut.c).

    cut_txt.py [--check]

What a .TXT holds is what game/cut.c keeps for a shot (docs/formats/cut-nxg.md): its scene, sound, render group and the
next shot, and for the first shot of a movie the cast and the ATS scripts LoadCutMovie reads. The rates are
SetCutMovieRate's (0.6 cut frames a 50 Hz game frame, 30 a second; the outros' first shot 0.8 of that), the sound
StartCutMovie's and CutSceneNextFunction's (a track a language outside the titles; the shot waits for it).

The lights (ambient, light) are SetCutSceneLights's, in a block of their own between two marker lines. That block is
written into every shot's .TXT, also the ones the opening writes by hand (the intro after the station), whose other
lines are left alone. A shot the code lets keep the lights of the shot before (the intro's STORM) gets those lights.
A shot the code gives the level's lights gets no block.

A generated file keeps, after the line ";; The port's own", whatever was written there by hand (widen, wide_hold...).
--check: exit 1 when a file differs from what the code gives (a ctest).
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CUT_C = ROOT / "decomp" / "src" / "game" / "cut.c"
LEVELS = ROOT / "assets" / "levels"
MARK = ";; The port's own"
LIGHTS_BEGIN = ";; ---- lights: SetCutSceneLights in game/cut.c (tools/cut_txt.py) ----"
LIGHTS_END = ";; ---- end of lights ----"

# movie: (cut table, cast table, the ATS LoadCutMovie reads, what the last shot does)
MOVIES = {
    0: ("csd_titles", "csc_titles", ["ats\\levels\\pal\\title.ats"], "looping"),
    1: ("csd_intro1and2", "csc_intro1and2", ["ats\\splash\\ripples.ats"], "on_end          end_movie"),
    3: ("csd_outro", "csc_outro", ["ats\\elecy\\elecy2.ats"], "on_end          end_movie"),
    4: ("csd_outro2", "csc_outro2", ["ats\\elecy\\elecy2.ats", "ats\\splash\\ripples.ats"], "on_end          end_movie"),
}
# Shots whose .TXT the opening writes by hand (assets/levels/b): only their lights are written.
HAND = {"levels\\b\\intro\\inchambr"} | {f"levels\\b\\intro2\\{n}" for n in (
    "corridor", "surf", "sunny", "storm", "black", "washedup", "mystic", "house", "control")}


def table(source: str, name: str) -> list[list[str]]:
    """The rows of a C array of string/number records, each as its fields' text."""
    m = re.search(r"\b" + name + r"\[\d+\]\s*=\s*\{(.*?)\n\};", source, re.S)
    if not m:
        raise SystemExit(f"{CUT_C}: no table {name}")
    rows = []
    for row in re.findall(r"\{([^{}]*)\}", m.group(1)):
        fields = [f.strip() for f in re.findall(r'"(?:[^"\\]|\\.)*"|[^,]+', row)]
        if not fields or fields[0] == "0" and (len(fields) == 1 or fields[1] == "0"):
            continue  # the closing {0}
        rows.append([f[1:-1].replace("\\\\", "\\") if f.startswith('"') else f for f in fields])
    return rows


def number(text: str) -> str:
    """A C float literal as the .TXT writes it ("0.4f" -> "0.4")."""
    return text.strip().rstrip("fF")


def lights(source: str) -> dict[tuple[int, int], list[str]]:
    """(movie, shot) -> the .TXT lines of SetCutSceneLights's lights for it."""
    m = re.search(r"\nvoid SetCutSceneLights\(void\) \{\n(.*?)\n\}\n", source, re.S)
    if not m:
        raise SystemExit(f"{CUT_C}: no SetCutSceneLights")
    out: dict[tuple[int, int], list[str]] = {}
    movie = shot = None
    ambient, colours, directions = None, {}, {}
    for line in m.group(1).splitlines():
        text = line.strip()
        if (c := re.fullmatch(r"case (\d+):", text)) and line.startswith("    case"):
            movie, shot = int(c.group(1)), None
        elif (c := re.fullmatch(r"case (\d+):", text)) or (c := re.fullmatch(r"if \(cutworldix == (\d+)\) \{", text)):
            shot, ambient, colours, directions = int(c.group(1)), {}, {}, {}
        elif c := re.fullmatch(r"cutambcol\.([xyz]) = ([-0-9.]+f);", text):
            ambient[c.group(1)] = number(c.group(2))
        elif c := re.fullmatch(r"MakeDirLightColour\((\d), ([-0-9.]+f), ([-0-9.]+f), ([-0-9.]+f)\);", text):
            colours[int(c.group(1))] = [number(v) for v in c.group(2, 3, 4)]
        elif c := re.fullmatch(r"MakeLightDirection\((\d), ([-0-9.]+f), ([-0-9.]+f), ([-0-9.]+f)\);", text):
            directions[int(c.group(1))] = [number(v) for v in c.group(2, 3, 4)]
        elif text == "return;" and movie is not None and shot is not None:
            if ambient:
                lines = ["ambient         " + " ".join(ambient[k] for k in "xyz")]
                lines += [f"light           {i} dir {' '.join(directions[i])} colour {' '.join(colours[i])}"
                          for i in range(3)]
                out[(movie, shot)] = lines
            elif (movie, shot - 1) in out:  # the lights stay those of the shot before
                out[(movie, shot)] = [";; as the shot before: SetCutSceneLights keeps them"] + out[(movie, shot - 1)]
            shot = None
    return out


def base(path: str) -> str:
    return path[: -len(".cut")] if path.lower().endswith(".cut") else path


def shots(source: str):
    """(movie, index, base path, generated text or None for a hand-written .TXT) of each shot."""
    for movie, (cuts, cast, ats, last) in MOVIES.items():
        rows = table(source, cuts)
        for i, (gsc, cut, sfx, group) in enumerate(rows):
            name = base(cut)
            if name in HAND:
                yield movie, i, name, None
                continue
            first = i == 0
            lines = [f";; {cut.upper()}: shot {i} of movie {movie}, {cuts}[{i}] in game/cut.c. Written by "
                     "tools/cut_txt.py from the game's tables;", ";; edit only below \"The port's own\".",
                     "fpsec           " + ("24" if movie in (3, 4) and first else "30")
                     + "          ;; SetCutMovieRate",
                     f"scene           main    {gsc}"]
            if int(sfx) != -1:
                lines.append(f"sfx             {sfx}" + ("     per_language" if movie != 0 else ""))
                lines.append("holdaudio                   ;; the shot waits for its track to play")
            if first:
                lines.append("ats             " + " ".join(ats))
            if int(group) >= 0:
                lines.append(f"render_group    {group}")
            if i + 1 < len(rows):
                lines.append(f"next_cut_scene  {base(rows[i + 1][1])}")
                lines.append("on_end          " + ("title_menu" if movie == 0 else "next"))
            else:
                lines.append(last)
            if first:
                lines.append("")
                lines.append(";; The movie's cast, loaded before its first shot.")
                lines += [f"character       {path} {name_}" for _, path, name_ in table(source, cast)]
            yield movie, i, name, "\n".join(lines) + "\n"


def path_of(name: str) -> Path:
    return LEVELS / (name.split("\\", 1)[1].replace("\\", "/") + ".txt")


def with_lights(text: str, block: list[str] | None) -> str:
    """text with its lights block replaced by block (none: taken out); a new one goes before the port's own part,
    or at the end."""
    lines = text.splitlines()
    if LIGHTS_BEGIN in lines and LIGHTS_END in lines:
        a, b = lines.index(LIGHTS_BEGIN), lines.index(LIGHTS_END)
        del lines[a:b + 1]
        if a > 0 and a <= len(lines) and lines[a - 1] == "" and (a == len(lines) or lines[a] == ""):
            del lines[a - 1]
    if block:
        new = [LIGHTS_BEGIN] + block + [LIGHTS_END]
        at = next((i for i, l in enumerate(lines) if l.startswith(MARK)), len(lines))
        while at > 0 and lines[at - 1] == "":
            at -= 1
        lines[at:at] = [""] + new
    return "\n".join(lines) + "\n"


def with_hand_part(text: str, path: Path) -> str:
    """The generated text, then what the file already had from the port's own mark on."""
    if not path.exists():
        return text
    old = path.read_text(encoding="utf8")
    at = old.find(MARK)
    return text + ("\n" + old[at:] if at >= 0 else "")


def main(argv: list[str]) -> int:
    check = "--check" in argv
    source = CUT_C.read_text(encoding="utf8", errors="replace")
    lit = lights(source)
    stale = []
    for movie, index, name, text in shots(source):
        path = path_of(name)
        have = path.read_text(encoding="utf8") if path.exists() else None
        if text is None:
            want = with_lights(have or "", lit.get((movie, index)))
        else:
            want = with_lights(with_hand_part(text, path), lit.get((movie, index)))
        if have == want:
            continue
        if check:
            stale.append(str(path.relative_to(ROOT)))
        else:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(want, encoding="utf8", newline="\n")
            print(f"wrote {path.relative_to(ROOT)}")
    if stale:
        print("not as game/cut.c gives them (run tools/cut_txt.py):", *stale, sep="\n  ")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
