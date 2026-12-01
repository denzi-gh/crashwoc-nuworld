#!/usr/bin/env python3
"""Generate the overlay for the optional native edobj integration test."""

import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from obj_convert import write_obp_tracks
from obj_native import authored_tracks, write_gsp


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("overlay", type=Path, help="directory to create for the test overlay")
    args = parser.parse_args()
    args.overlay.mkdir()
    stem = args.overlay / "LEVELS/A/CASTLE_C/CASTLE_C"
    stem.parent.mkdir(parents=True)
    stem.with_suffix(".OBJ").write_bytes(b"")
    objects = [f"object {{\n scene main\n instance object.{i}\n motion static\n}}\n" for i in range(64)]
    objects.append("""object {
 scene main
 instance object.64
 collision platform.collider
 motion path long.path
 trigger terrain_once
}
""")
    stem.with_suffix(".OBT").write_text("obj 2\n" + "".join(objects), encoding="utf-8")
    bindings = [{"kind": "instance", "id": f"object.{i}", "special": f"native_fixture_{i}"} for i in range(65)]
    bindings.append({"kind": "collision", "id": "platform.collider", "special": "native_fixture_64"})
    stem.with_suffix(".GSP").write_bytes(write_gsp(bindings))
    hz = 50
    points = [{"at": i / 5, "position": [i * 6 / 11, 0, 0]} for i in range(12)]
    tracks = authored_tracks([{"id": "long.path", "origin": [0, 0, 0], "points": points}], hz)
    stem.with_suffix(".OBP").write_bytes(write_obp_tracks(tracks, hz))


if __name__ == "__main__":
    main()
