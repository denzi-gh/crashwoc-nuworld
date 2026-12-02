#!/usr/bin/env python3
"""Generate the overlay for the optional native edobj integration test: an OBT naming the test scene's specials, an OBP."""

import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from obj_convert import write_obp_tracks
from obj_native import authored_tracks


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("overlay", type=Path, help="directory to create for the test overlay")
    args = parser.parse_args()
    args.overlay.mkdir()
    stem = args.overlay / "LEVELS/A/CASTLE_C/CASTLE_C"
    stem.parent.mkdir(parents=True)
    stem.with_suffix(".OBJ").write_bytes(b"")
    objects = [f"object {{\n scene main\n instance native_fixture_{i}\n motion static\n}}\n" for i in range(64)]
    # Object 0 by its node's name instead: a .GSC's instance N is node N of its conversion ("node%04d"), and the test
    # scene puts special i on instance 64 - i.
    objects[0] = objects[0].replace("native_fixture_0", "node0064")
    objects.append("""object {
 scene main
 instance native_fixture_64
 collision native_fixture_64
 motion path long.path
 trigger terrain_once
}
""")
    stem.with_suffix(".OBT").write_text("obj 2\n" + "".join(objects), encoding="utf-8")
    hz = 50
    points = [{"at": i / 5, "position": [i * 6 / 11, 0, 0]} for i in range(12)]
    tracks = authored_tracks([{"id": "long.path", "origin": [0, 0, 0], "points": points}], hz)
    stem.with_suffix(".OBP").write_bytes(write_obp_tracks(tracks, hz))


if __name__ == "__main__":
    main()
