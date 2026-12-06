#!/usr/bin/env python3
"""Write a NAME_PC.SKY (docs/formats/sky.md) for every level of a disc: the game's own fog, drawn natively.

The disc has no sky file to convert. What a level's fog is lives in the game: its level table, and the changes
gameplay makes to it each frame. A converted profile therefore says only where the fog comes from, `source game`,
and that it covers the sky as the game's does. The numbers stay the game's, frame by frame.
"""

import argparse
from pathlib import Path

PROFILE = """sky 1
; The level's fog as the game submits it each frame, drawn by the PC's own fog pass.
fog {
    source game
    affect_sky on
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("disc", type=Path, help="disc directory containing LEVELS")
    parser.add_argument("overlay", type=Path, help="output overlay directory")
    args = parser.parse_args()
    # The game looks for a profile beside a level's lights, under their name.
    stems = sorted({path.relative_to(args.disc).with_suffix("")
                    for path in args.disc.rglob("*")
                    if path.is_file() and path.suffix.lower() == ".lgt"
                    and not path.stem.lower().endswith("_pc")
                    and path.relative_to(args.disc).parts[0].lower() == "levels"})
    if not stems:
        parser.error("no level LGT files found")
    for stem in stems:
        target = args.overlay / stem.with_name(stem.name + "_PC.SKY")
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(PROFILE, encoding="utf-8", newline="\n")
    print(f"Wrote {len(stems)} SKY profiles")


if __name__ == "__main__":
    main()
