#!/usr/bin/env python3
"""Compare paired NuWorld GPU captures and their stereo s16le SPU mixer output."""

import argparse
from array import array
import re
import struct
import sys
from pathlib import Path

from title_frames import png_read


EVENT = re.compile(r"capture-obj-sound (tick=\d+ pcm=\d+ record=\d+ id=\d+) active=([01])")


def compare_images(first: Path, second: Path) -> bool:
    files = [{p.name: p for p in (root / "png").glob("*.png")} for root in (first, second)]
    if not files[0] or files[0].keys() != files[1].keys():
        raise ValueError("the two runs must contain the same nonempty set of PNG frames")
    total = changed = changed_frames = peak = top_row = 0
    for frame in sorted(files[0], key=lambda name: int(Path(name).stem)):
        a = files[0][frame].read_bytes()
        b = files[1][frame].read_bytes()
        if a == b:
            width, height = struct.unpack_from(">2I", a, 16)
        else:
            width, height, rgb_a = png_read(a)
            w, h, rgb_b = png_read(b)
            if (width, height) != (w, h):
                raise ValueError(f"{frame} has different dimensions")
            delta = bytearray(abs(x - y) for x, y in zip(rgb_a, rgb_b))
            different = sum(bool(r or g or b) for r, g, b in zip(delta[::3], delta[1::3], delta[2::3]))
            if different:
                changed_frames += 1
                changed += different
                peak = max(peak, max(delta))
                top_row += sum(bool(r or g or b) for r, g, b in zip(
                    delta[:width * 3:3], delta[1:width * 3:3], delta[2:width * 3:3]))
        total += width * height
    print(f"GPU: {len(files[0])} frames, {changed_frames} different, {changed}/{total} pixels, max RGB delta {peak}")
    if changed:
        print(f"GPU: {top_row} changed pixels on the first row, {changed - top_row} elsewhere")
    return changed == 0


def pcm(path: Path) -> array:
    data = path.read_bytes()
    if not data or len(data) % 4:
        raise ValueError(f"{path}: expected complete stereo PCM frames")
    samples = array("h", data)
    if sys.byteorder == "big":
        samples.byteswap()
    return samples


def compare_audio(first: Path, second: Path) -> bool:
    a, b = (pcm(root / "mix.pcm") for root in (first, second))
    changed = peak = 0
    for x, y in zip(a, b):
        diff = abs(x - y)
        changed += diff != 0
        peak = max(peak, diff)
    changed += abs(len(a) - len(b))
    print(f"PCM: {len(a)//2}/{len(b)//2} stereo frames, {changed} different channel samples, max paired delta {peak}")
    print(f"PCM: {sum(x != 0 for x in a)}/{sum(x != 0 for x in b)} nonzero channel samples")
    return changed == 0


def compare_events(first: Path, second: Path) -> bool:
    a, b = (EVENT.findall((root / "output.log").read_text(encoding="utf-8", errors="replace"))
            for root in (first, second))
    same = [event for event, _ in a] == [event for event, _ in b]
    print(f"OBJ sound events: {len(a)}/{len(b)}, active OBP/OBT "
          f"{sum(active == '1' for _, active in a)}/{sum(active == '1' for _, active in b)}, "
          f"same timing and resource: {same}")
    return same


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("first", type=Path)
    parser.add_argument("second", type=Path)
    parser.add_argument("--report-only", action="store_true", help="report differences without failing")
    args = parser.parse_args()
    try:
        results = [compare(args.first, args.second) for compare in (compare_images, compare_audio, compare_events)]
    except (OSError, ValueError, struct.error) as error:
        print(error, file=sys.stderr)
        return 2
    return 0 if all(results) or args.report_only else 1


if __name__ == "__main__":
    raise SystemExit(main())
