#!/usr/bin/env python3
"""Generate compact and dynamic AMT overlays for test_edunits edanim."""

import argparse
from pathlib import Path


CONTROLS = """object {
    name amt_gate
    trigger terrain
    delay 0.04
}
object {
    name amt_once
    trigger terrain_once
    delay 0.04
}
object {
    name amt_loop
    trigger terrain_loop
}
object {
    name amt_switch
    trigger switch_once
    switch 3
    delay 0.04
}
object {
    name amt_audio
    sound {
        name amt_left
        every 1
        pos -2 0 0
    }
    sound {
        name amt_right
        every 1
        pos 3 0 0
    }
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("overlay", type=Path)
    args = parser.parse_args()
    extra = "    sound {\n        name amt_unused\n        every 1\n    }\n" * 7
    for level, sounds in (("CASTLE_C", ""), ("CASTLE", extra)):
        path = args.overlay / "LEVELS" / "A" / level / f"{level}.AMT"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(CONTROLS + sounds + "}\n", encoding="utf-8")


if __name__ == "__main__":
    main()
