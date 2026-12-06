#!/usr/bin/env python3
"""Read WoC OBJ versions 11–13 and check a local LEVELS corpus."""

import argparse
from collections import Counter
from dataclasses import dataclass
from pathlib import Path
import struct
import sys


Vec3 = tuple[float, float, float]


@dataclass(frozen=True)
class Waypoint:
    position: Vec3
    tangent_scale: float
    rotation: Vec3
    ticks_to_next: int


@dataclass(frozen=True)
class Particle:
    name: str
    rate: int
    activation: int
    position: Vec3
    rotation_z: int
    rotation_y: int


@dataclass(frozen=True)
class Sound:
    name: str
    mode: int
    timing: float
    position: Vec3


@dataclass(frozen=True)
class LevelObject:
    name: str
    speed: float
    oscillates: bool
    repeats: bool
    pause: float
    trigger: int
    switch_id: int
    trigger_value: float
    trigger_delay: float
    start_offset: int
    waypoints: tuple[Waypoint, ...]
    particles: tuple[Particle, ...]
    sounds: tuple[Sound, ...]
    bounce: Vec3


class Reader:
    def __init__(self, data: bytes):
        self.data = data
        self.offset = 0

    def take(self, fmt: str) -> tuple:
        layout = struct.Struct("<" + fmt)
        if self.offset + layout.size > len(self.data):
            raise ValueError(f"truncated OBJ at offset {self.offset:#x}")
        values = layout.unpack_from(self.data, self.offset)
        self.offset += layout.size
        return values


def _name(raw: bytes) -> str:
    return raw.split(b"\0", 1)[0].decode("ascii")


def _read_object(reader: Reader, version: int) -> LevelObject:
    (name, speed, oscillates, repeats, pause, waypoint_count, particle_count, sound_count,
     trigger, switch_id, trigger_value, trigger_delay) = reader.take("20sfiifiiiiiff")
    if not all(0 <= count <= 8 for count in (waypoint_count, particle_count, sound_count)):
        raise ValueError(f"{_name(name)}: count outside the retail OBJ limits")
    particles = []
    for _ in range(particle_count):
        label, rate, activation, x, y, z = reader.take("16sii3f")
        rot_z, rot_y = reader.take("2h") if version >= 13 else (0, 0)
        particles.append(Particle(_name(label), rate, activation, (x, y, z), rot_z, rot_y))
    start_offset, = reader.take("i")
    waypoints = []
    for _ in range(waypoint_count):
        x, y, z, scale, rx, ry, rz, ticks = reader.take("7fi")
        waypoints.append(Waypoint((x, y, z), scale, (rx, ry, rz), ticks))
    sounds = []
    for _ in range(sound_count):
        label, mode, timing, x, y, z = reader.take("16sif3f")
        sounds.append(Sound(_name(label), mode, timing, (x, y, z)))
    bounce = reader.take("3f") if version >= 12 else (0.0, 0.0, 0.0)
    return LevelObject(_name(name), speed, bool(oscillates), bool(repeats), pause, trigger, switch_id,
                       trigger_value, trigger_delay, start_offset, tuple(waypoints), tuple(particles),
                       tuple(sounds), bounce)


def read_obj(data: bytes) -> tuple[int, tuple[LevelObject, ...]]:
    reader = Reader(data)
    version, count = reader.take("2i")
    if version not in (11, 12, 13):
        raise ValueError(f"unsupported OBJ version {version}")
    if not 0 <= count <= 64:
        raise ValueError(f"invalid retail OBJ object count {count}")
    objects = tuple(_read_object(reader, version) for _ in range(count))
    if reader.offset != len(data):
        raise ValueError(f"unexpected trailing bytes at offset {reader.offset:#x}")
    return version, objects


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("levels", type=Path, help="directory containing the local level files")
    args = parser.parse_args()
    files = sorted(path for path in args.levels.rglob("*") if path.suffix.casefold() == ".obj" and path.is_file())
    if not files:
        parser.error(f"no OBJ files found under {args.levels}")
    versions = Counter()
    triggers = Counter()
    counts = Counter()
    for path in files:
        try:
            version, objects = read_obj(path.read_bytes())
        except (OSError, ValueError) as error:
            print(f"{path}: {error}", file=sys.stderr)
            return 1
        versions[version] += 1
        for obj in objects:
            triggers[obj.trigger] += 1
            counts["objects"] += 1
            counts["paths"] += len(obj.waypoints) > 1
            counts["waypoints"] += len(obj.waypoints)
            counts["particles"] += len(obj.particles)
            counts["sounds"] += len(obj.sounds)
    print(f"{len(files)} OBJ files")
    print("versions:", dict(sorted(versions.items())))
    print("records:", dict(counts))
    print("triggers:", dict(sorted(triggers.items())))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
