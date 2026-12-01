#!/usr/bin/env python3
"""Compile persistent GSP bindings and optional OBP paths for an authored OBT."""

import argparse
import json
from math import isfinite
from pathlib import Path
import struct
import sys

from obj_convert import _tables, f32, pack_container, pack_schema, write_obp_tracks


def identifier(value):
    if not isinstance(value, str) or not value or "\0" in value:
        raise ValueError("expected a nonempty ID or special name")
    return value


def write_gsp(bindings):
    fields = (("scene", 6, 0), ("id", 6, 4), ("special", 6, 8), ("kind", 1, 12))
    strings = bytearray()
    offsets = {}
    rows = []
    checked = set()
    for binding in bindings:
        scene = identifier(binding.get("scene", "main"))
        name = identifier(binding["id"])
        special = identifier(binding["special"])
        kind = {"instance": 0, "collision": 1}[binding["kind"]]
        key = (scene, kind, name)
        if key in checked:
            raise ValueError(f"{scene}/{name}: duplicate GSP binding")
        checked.add(key)
        for value in (scene, name, special):
            if value not in offsets:
                offsets[value] = len(strings)
                strings += value.encode("utf-8") + b"\0"
        rows.append(struct.pack("<IIIB3x", offsets[scene], offsets[name], offsets[special], kind))
    return pack_container(b"GSCP", 1, 0, (
        (b"META", _tables()),
        (b"SCHM", pack_schema((("binding", 16, fields),))),
        (b"STRS", strings),
        (b"BIND", _tables((0, rows))),
    ))


def numeric_vector(values, count):
    if len(values) != count or not all(isfinite(x) for x in values):
        raise ValueError(f"expected a finite vector with {count} components")
    return tuple(values)


def authored_tracks(paths, hz):
    names = set()
    for path in paths:
        name = identifier(path["id"])
        if name in names:
            raise ValueError(f"{name}: duplicate OBP path")
        names.add(name)
        origin = numeric_vector(path["origin"], 3)
        points = path["points"]
        if len(points) < 2 or points[0]["at"] != 0:
            raise ValueError(f"{name}: at least two points starting at time zero are required")
        channels = [[] for _ in range(6)]
        previous = 0
        for point in points:
            frame = f32(1 + point["at"] * hz)
            if not isfinite(frame) or frame <= previous:
                raise ValueError(f"{name}: point times must increase at OBP precision")
            previous = frame
            pose = numeric_vector(point["position"], 3) + numeric_vector(point.get("rotation", [0] * 3), 3)
            slopes = numeric_vector(point.get("slope", [0] * 6), 6)
            for channel, component, slope in zip(channels, pose, slopes):
                channel.append((frame, component, slope / hz))
        yield name, origin, previous, channels


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, help="JSON with bindings and optional paths")
    parser.add_argument("level", type=Path, help="output level stem beside the OBT")
    args = parser.parse_args()
    try:
        source = json.loads(args.source.read_text(encoding="utf-8"))
        hz = f32(source.get("sample_hz", 60))
        if not isfinite(hz) or hz <= 0:
            raise ValueError("expected a positive OBP sample rate")
        bindings = write_gsp(source["bindings"])
        paths = source.get("paths", [])
        binary = write_obp_tracks(authored_tracks(paths, hz), hz) if paths else None
        gsp = args.level.with_suffix(".GSP")
        gsp.write_bytes(bindings)
        if binary is not None:
            args.level.with_suffix(".OBP").write_bytes(binary)
    except (OSError, KeyError, TypeError, ValueError, OverflowError, struct.error) as error:
        print(f"Native OBJ: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
