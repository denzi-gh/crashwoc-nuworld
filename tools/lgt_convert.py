#!/usr/bin/env python3
"""Convert retail level lights (.LGT) to NuWorld's NAME_PC.LGT text (docs/lgt-spec.md)."""

import argparse
import math
import struct
from pathlib import Path

TYPES = ("ambient", "directional", "point", "shade")
GLOBAL, LOCAL = 4, 5
INTENSITY = {6: 2, 7: 1}


def float32(value):
    """The nearest 32-bit float: 9 digits read a float back exactly, not a double."""
    return struct.unpack("<f", struct.pack("<f", value))[0]


def number(value):
    return f"{float32(value):.9g}"


def vector(values):
    return " ".join(number(v) for v in values)


def read_lights(data):
    """The records of a retail .LGT, in file order, checked against what LoadLights and the game accept."""
    if len(data) < 16:
        raise ValueError("truncated LGT header")
    count = struct.unpack_from("<i", data)[0]
    if not 0 <= count <= 256:
        raise ValueError(f"unsupported light count {count}")
    offset, lights = 16, []
    for index in range(count):
        try:
            kind = struct.unpack_from("<i", data, offset)[0]
            pos = struct.unpack_from("<3f", data, offset + 4)
            radius = struct.unpack_from("<f", data, offset + 28)[0]
            rgb = data[offset + 32:offset + 35]
            offset += 47  # type, pos, radius_pos, radius, rgb, the editor's float colour
            if len(rgb) != 3:
                raise struct.error
            direction = None
            if kind in (1, 2):
                direction = struct.unpack_from("<3f", data, offset)
                offset += 12
            flag, brightness = struct.unpack_from("<2i", data, offset)
            offset += 8
        except struct.error:
            raise ValueError(f"light {index + 1} is truncated") from None
        where = f"light {index + 1}"
        if kind not in range(4):
            raise ValueError(f"{where} has unknown type {kind}")
        if flag not in (GLOBAL, LOCAL) or brightness not in INTENSITY:
            raise ValueError(f"{where} has global flag {flag} and brightness {brightness}")
        values = pos + (radius,) + (direction or ())
        if not all(math.isfinite(v) for v in values):
            raise ValueError(f"{where} has a value that is not finite")
        if flag == GLOBAL and kind not in (0, 1):
            raise ValueError(f"{where}: only ambient and directional lights can be global")
        if flag == LOCAL and radius <= 0:
            raise ValueError(f"{where} has radius {radius}")
        if kind == 1 and abs(math.sqrt(sum(c * c for c in direction)) - 1) > 1e-3:
            raise ValueError(f"{where} has a direction that is not of length 1")
        lights.append({"type": kind, "pos": pos, "radius": radius, "rgb": tuple(rgb), "dir": direction,
                       "global": flag == GLOBAL, "intensity": INTENSITY[brightness]})
    if offset != len(data):
        raise ValueError(f"{len(data) - offset} bytes after the last light")
    if sum(l["global"] and l["type"] == 0 for l in lights) > 1 or sum(l["global"] and l["type"] == 1 for l in lights) > 1:
        raise ValueError("more than one global light of a type")
    return lights


def convert(data):
    lines = ["lgt 1", "mode retail"]
    for index, light in enumerate(read_lights(data)):
        kind = TYPES[light["type"]]
        lines += ["light {", f'    name "{kind}_{index + 1:03d}"', f"    type {kind}"]
        if light["global"]:
            lines.append("    scope global")
        else:
            lines += [f"    pos {vector(light['pos'])}", f"    radius {number(light['radius'])}"]
        if kind == "directional":
            lines.append(f"    dir {vector(light['dir'])}")
        if kind != "shade":
            lines.append(f"    colour {vector(c / 255 for c in light['rgb'])}")
            if light["intensity"] != 1:
                lines.append(f"    intensity {light['intensity']}")
        lines.append("}")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc", type=Path, help="disc directory containing LEVELS")
    parser.add_argument("overlay", type=Path, help="output overlay directory")
    args = parser.parse_args()
    files = sorted(path for path in args.disc.rglob("*")
                   if path.is_file() and path.suffix.lower() == ".lgt"
                   and not path.stem.lower().endswith("_pc")
                   and path.relative_to(args.disc).parts[0].lower() == "levels")
    if not files:
        parser.error("no level LGT files found")
    outputs, lights = {}, 0
    for path in files:
        relative = path.relative_to(args.disc)
        try:
            text = convert(path.read_bytes())
        except ValueError as exc:
            parser.error(f"{path}: {exc}")
        outputs[relative.with_name(relative.stem + "_PC.LGT")] = text
        lights += text.count("light {")
    for relative, content in outputs.items():
        target = args.overlay / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(content, encoding="utf-8", newline="\n")
    print(f"Converted {len(outputs)} LGT files, {lights} lights")


if __name__ == "__main__":
    main()
