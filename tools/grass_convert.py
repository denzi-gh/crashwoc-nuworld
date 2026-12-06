#!/usr/bin/env python3
"""Convert retail level vegetation definitions to a GRT overlay."""

import argparse
import json
import math
import struct
from pathlib import Path


STRIDES = {1: 44, 2: 48, 3: 52}


def convert(data):
    if len(data) < 8:
        raise ValueError("truncated GRA header")
    version, groups = struct.unpack_from("<ii", data)
    if version not in STRIDES or groups < 0 or len(data) != 8 + groups * STRIDES[version]:
        raise ValueError("unsupported GRA version or invalid record count")

    lines = ["grass 1", "layout woc"]
    for index in range(groups):
        offset = 8 + index * STRIDES[version]
        name, count, x, y, z, radius, wind = struct.unpack_from("<20si5f", data, offset)
        reactive = struct.unpack_from("<i", data, offset + 44)[0] if version >= 2 else 1
        height = struct.unpack_from("<f", data, offset + 48)[0] if version >= 3 else 1.0
        name = name.split(b"\0", 1)[0].decode("ascii")
        if (not name or count < 0 or radius < 0 or wind < 0 or height < 0
                or not all(math.isfinite(value) for value in (x, y, z, radius, wind, height))):
            raise ValueError(f"invalid data in GRA group {index + 1}")
        lines += [
            "patch {",
            f'    id "retail-{index + 1:04d}"',
            f"    model {json.dumps(name)}",
            f"    centre {x:.9g} {y:.9g} {z:.9g}",
            f"    radius {radius:.9g}",
            f"    count {count}",
            f"    wind {wind:.9g}",
            f"    height {height:.9g}",
            f"    reactive {int(reactive != 0)}",
            "}",
        ]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc", type=Path, help="disc directory containing LEVELS")
    parser.add_argument("overlay", type=Path, help="output overlay directory")
    args = parser.parse_args()
    files = sorted(path for path in args.disc.rglob("*")
                   if path.is_file() and path.suffix.lower() == ".gra"
                   and path.relative_to(args.disc).parts[0].lower() == "levels")
    if not files:
        parser.error("no level GRA files found")
    outputs = {}
    for path in files:
        try:
            outputs[path.relative_to(args.disc).with_suffix(".GRT")] = convert(path.read_bytes())
        except ValueError as exc:
            parser.error(f"{path}: {exc}")
    for relative, content in outputs.items():
        target = args.overlay / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content, encoding="utf-8", newline="\n")
    print(f"Converted {len(outputs)} GRA files")


if __name__ == "__main__":
    main()
