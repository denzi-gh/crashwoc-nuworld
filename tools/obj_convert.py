#!/usr/bin/env python3
"""Convert the selected VFS revision of WoC OBJ files to OBT and OBP."""

import argparse
from bisect import bisect_right
from collections import Counter
from math import cos, isfinite, sin, tau
from hashlib import sha256
import os
from pathlib import Path, PurePosixPath
import struct
import subprocess
import sys
import tempfile

from obj_legacy import Reader, read_obj


def f32(n):
    return struct.unpack("<f", struct.pack("<f", n))[0]


def source_keys(obj):
    frames = [1]
    points = obj.waypoints
    for point in points[:-1]:
        if point.ticks_to_next <= 0:
            raise ValueError(f"{obj.name}: nonpositive segment duration")
        frames.append(frames[-1] + point.ticks_to_next)
    if frames[-1] > 32:
        raise ValueError(f"{obj.name}: outside WoC's one-block path evaluator")

    channels = []
    for axis in range(6):
        rotation = axis >= 3
        values = [p.rotation[axis - 3] if rotation else p.position[axis] for p in points]
        keys = []
        for i, value in enumerate(values):
            first = i == 0
            last = i == len(points) - 1
            difference = f32(values[min(i + 1, len(points) - 1)] - values[max(i - 1, 0)])
            slope = difference * points[i].tangent_scale * (0.5 if first or last else 1)
            if axis == 2 and not (first or last):
                slope = -slope
            if not rotation:
                value = f32(value - values[0])
                if axis == 2:
                    value = -value
            keys.append((frames[i], value, f32(slope)))
        channels.append(keys)
    return frames, channels


def convert_path(obj, frames, channels):
    out = []
    for axis, keys in enumerate(channels):
        # Mirroring the Z basis flips translation Z and Euler X/Y.
        sign = -1 if axis in (2, 3, 4) else 1
        # WoC samples a hundredth early only when asked for the final frame.
        hold = f32(frames[-1] - 0.01)
        t0, v0, s0 = keys[-2]
        t1, v1, s1 = keys[-1]
        d = t1 - t0
        u = (hold - t0) / d
        a = 2 * (v0 - v1) + d * (s0 + s1)
        b = 3 * (v1 - v0) - d * (2 * s0 + s1)
        value = ((a * u + b) * u + d * s0) * u + v0
        out.append([(t, f32(sign * v), f32(sign * s))
                    for t, v, s in (*keys, (t1, value, 0))])
    return out


def legacy_matrix(obj, frames, channels, time, quantize):
    time = max(f32(time), 1)
    if time >= frames[-1]:
        time = f32(frames[-1] - 0.01)
    i = bisect_right(frames, time) - 1
    values = []
    for keys in channels:
        t0, v0, s0 = keys[i]
        t1, v1, s1 = keys[i + 1]
        dt = t1 - t0
        u = f32(f32(time - t0) * f32(1 / dt))
        a, b, c = f32(v0 - v1), f32(s0 * dt), f32(s1 * dt)
        inner = f32(f32(f32(u * f32(f32(f32(a + a) + b) + c)) + f32(a * -3)) - f32(b + b))
        values.append(f32(f32(u * f32(f32(u * f32(inner - c)) + b)) + v0))
    x, y, z, rx, ry, rz = values
    if quantize:
        rx, ry, rz = (int(f32(a * f32(10430.378))) * tau / 65536 for a in (rx, ry, rz))
    sx, sy, sz = sin(rx), sin(ry), sin(rz)
    cx, cy, cz = cos(rx), cos(ry), cos(rz)
    ox, oy, oz = obj.waypoints[0].position
    return (cy * cz, cy * sz, sy, 0,
            sx * sy * cz - cx * sz, sx * sy * sz + cx * cz, -sx * cy, 0,
            -cx * sy * cz - sx * sz, -cx * sy * sz + sx * cz, cx * cy, 0,
            f32(ox + x), f32(oy + y), f32(oz - z), 1)


# Record layouts consumed through NuCorePC's field-name binder.
SCHEMA = (
    ("meta", 8, (("sample_hz", 5, 0), ("source_sha256", 6, 4))),
    ("path", 20, (("id", 6, 0), ("transform", 7, 4), ("origin", 5, 8, 3))),
    ("transform", 16, (("kind", 1, 0), ("flags", 1, 1), ("length", 5, 4),
                       ("first", 3, 8), ("count", 3, 12))),
    ("channel", 4, (("curve", 7, 0),)),
    ("curve", 16, (("kind", 1, 0), ("constant", 5, 4), ("first", 3, 8), ("count", 3, 12))),
    ("key_hermite", 12, (("t", 5, 0), ("v", 5, 4), ("slope", 5, 8))),
)


def _label(name):
    data = name.encode("ascii")
    return struct.pack("<H", len(data)) + data


def _tables(*tables):
    return struct.pack("<I", len(tables)) + b"".join(
        struct.pack("<II", kind, len(rows)) + b"".join(rows) for kind, rows in tables
    )


def pack_schema(records):
    schema = bytearray(struct.pack("<I", len(records)))
    for name, size, fields in records:
        schema += _label(name) + struct.pack("<II", size, len(fields))
        for field, kind, offset, *count in fields:
            schema += _label(field) + struct.pack("<BBHI", kind, 0, count[0] if count else 1, offset)
    return schema


def pack_container(signature, major, minor, sections):
    header = bytearray(struct.pack("<4sHHII16x", signature, major, minor, len(sections), 0))
    payload = bytearray()
    start = len(header) + 24 * len(sections)
    for tag, data in sections:
        payload += b"\0" * (-(start + len(payload)) % 16)
        header += struct.pack("<4sIQQ", tag, 1, start + len(payload), len(data))
        payload += data
    return header + payload


def write_obp_tracks(paths, hz, source_hash=None):
    strings = bytearray(source_hash.encode("ascii") + b"\0") if source_hash else bytearray()
    path_rows, transforms, channels, curves, keys = [], [], [], [], []
    for name, origin, end, track in paths:
        path_rows.append(struct.pack("<II3f", len(strings), len(transforms), *origin))
        strings += name.encode("utf-8") + b"\0"
        transforms.append(struct.pack("<BB2xfII", 1, 1, end, len(channels), 6))
        for channel in track:
            channels.append(struct.pack("<I", len(curves)))
            if all(value == channel[0][1] and slope == 0 for _, value, slope in channel):
                curves.append(struct.pack("<B3xfII", 0, channel[0][1], 0, 0))
            else:
                curves.append(struct.pack("<B3xfII", 3, 0, len(keys), len(channel)))
                keys.extend(struct.pack("<3f", *key) for key in channel)
    sections = (
        (b"META", _tables((0, [struct.pack("<fI", hz, 0 if source_hash else 0xFFFFFFFF)]))),
        (b"SCHM", pack_schema(SCHEMA)), (b"STRS", strings),
        (b"PATH", _tables((1, path_rows))),
        (b"XFRM", _tables((2, transforms), (3, channels))),
        (b"CURV", _tables((4, curves), (5, keys))),
    )
    return pack_container(b"OBJP", 1, 1, sections)


def write_obp(paths, hz, source_hash):
    tracks = ((f"path_{i + 1}", obj.waypoints[0].position, frames[-1], convert_path(obj, frames, source))
              for i, obj, frames, source in paths)
    return write_obp_tracks(tracks, hz, source_hash)


TRIGGERS = ("play", "switch", "switch_once", "switch_loop", "proximity", "proximity_once",
            "proximity_loop", "terrain", "terrain_once", "terrain_loop")


def number(value):
    if not isfinite(value):
        raise ValueError("nonfinite OBJ value")
    return format(value, ".9g")


def vector(values):
    return " ".join(map(number, values))


def token(name):
    if any(ord(c) < 32 or c == '"' for c in name):
        raise ValueError("OBJ name cannot be represented in NuCorePC text")
    return f'"{name}"'


def write_obt(objects, hz):
    seen = Counter(obj.name for obj in objects)
    lines = ["obj 1", f"source_hz {hz}"]
    for index, obj in enumerate(objects, 1):
        if not obj.waypoints or obj.speed <= 0 or not 0 <= obj.trigger < len(TRIGGERS):
            raise ValueError(f"record {index}: unsupported initial pose, speed or trigger")
        moving = len(obj.waypoints) > 1
        repeats = obj.trigger in (3, 6, 9) or (obj.repeats and obj.trigger not in (2, 5, 8))
        playback = "loop" if repeats else "once"
        if obj.oscillates:
            playback = f"ping_pong {playback}"
        lines += ["object {", "    scene main", f"    legacy_special {token(obj.name)}",
                  f"    legacy_record {index}", f"    origin {vector(obj.waypoints[0].position)}",
                  "    motion " + (f"path path_{index}" if moving else "static"),
                  f"    trigger {TRIGGERS[obj.trigger]}", f"    playback {playback}",
                  f"    speed {number(obj.speed)}", f"    start_offset {number((obj.start_offset - 1) / hz)}",
                  f"    pause {number(obj.pause / hz)}", f"    bounce {vector(obj.bounce)}"]
        if seen[obj.name] > 1:
            lines.append("    ; scene name shared by multiple retail records, binding requires review")
        if obj.switch_id >= 0:
            lines.append(f"    switch {obj.switch_id}")
        if obj.trigger in (4, 5, 6):
            lines.append(f"    distance {number(obj.trigger_value)}")
        if obj.trigger == 7:
            lines.extend((f"    contact_hold {number(10 / hz)}",
                          f"    initial_contact_hold {number(max(0, obj.trigger_value) / hz)}"))
        if obj.trigger == 8:
            lines.append(f"    delay {number(obj.trigger_delay / hz)}")
        for particle in obj.particles:
            if particle.name:
                lines += ["    particle {", f"        name {token(particle.name)}",
                          f"        rate {particle.rate}", f"        pos {vector(particle.position)}",
                          f"        rot_y {number(particle.rotation_y * 360 / 65536)}",
                          f"        rot_z {number(particle.rotation_z * 360 / 65536)}"]
                if particle.activation:
                    lines.append("        only_moving")
                lines.append("    }")
        for sound in obj.sounds:
            if sound.name:
                lines += ["    sound {", f"        name {token(sound.name)}", f"        pos {vector(sound.position)}"]
                if sound.mode == 1:
                    if int(sound.timing) <= 0:
                        raise ValueError(f"record {index}: nonpositive sound interval")
                    lines += [f"        every {number(int(sound.timing) / hz)}", "        clock level"]
                else:
                    lines += [f"        at {number((sound.timing - 1) / hz)}",
                              "        direction " + ("both" if obj.oscillates else "forward")]
                lines.append("    }")
        lines.append("}")
    return "\n".join(lines) + "\n"


def check_obp(helper, file, paths, key, reference):
    reply = Reader(subprocess.run([helper, "probe", file], check=True, stdout=subprocess.PIPE).stdout)
    count, = reply.take("I")
    if count != len(paths):
        raise ValueError("native OBP reader returned the wrong number of paths")
    samples = 0
    position = rotation = retail_rotation = 0.0
    native_samples = 0
    for index, obj, frames, keys in paths:
        times = [1 + step * 0.5 for step in range((frames[-1] - 1) * 2 + 1)]
        times += [f32(frames[-1] - 0.01), f32(frames[-1] - 0.005)]
        n, = reply.take("I")
        if n != len(times):
            raise ValueError("native OBP reader returned the wrong number of samples")
        native = reference.pop((key.as_posix(), index + 1), ())
        if native and len(native) != n:
            raise ValueError(f"{key} record {index + 1}: retail sampler returned the wrong number of poses")
        for sample, time in enumerate(times):
            actual = reply.take("16f")
            if not all(map(isfinite, actual)):
                raise ValueError(f"{obj.name}: nonfinite matrix at frame {time}")
            exact = legacy_matrix(obj, frames, keys, time, False)
            retail = native[sample] if native else legacy_matrix(obj, frames, keys, time, True)
            if not all(map(isfinite, retail)):
                raise ValueError(f"{obj.name}: nonfinite retail matrix at frame {time}")
            position = max(position, *(abs(actual[i] - expected[i]) for expected in (exact, retail)
                                       for i in range(12, 15)))
            rotation = max(rotation, *(abs(actual[i] - exact[i]) for i in range(12)))
            retail_rotation = max(retail_rotation, *(abs(actual[i] - retail[i]) for i in range(12)))
        samples += n
        native_samples += len(native)
    if reply.offset != len(reply.data):
        raise ValueError("unexpected data after native OBP samples")
    return samples, position, rotation, retail_rotation, native_samples


def retail_reference(args):
    if not args.retail_check:
        return {}
    env = dict(os.environ, NUWORLD_TEST_DATA=str(args.data_dir.resolve() / "disc"),
               NUWORLD_OBJ_REFERENCE=args.revision)
    lines = subprocess.run([args.retail_check, "edobj"], env=env, check=True,
                           stdout=subprocess.PIPE).stdout.decode("ascii", "replace")
    poses = {}
    for line in lines.splitlines():
        if line.startswith("OBJPOSE "):
            _, file, index, *elements = line.split()
            if len(elements) != 16:
                raise ValueError("malformed retail matrix")
            poses.setdefault((file.replace("\\", "/"), int(index)), []).append(tuple(map(float, elements)))
    if not poses:
        raise ValueError("retail checker returned no pose samples")
    return poses


def convert(args):
    source = Reader(subprocess.run([args.helper, "source", args.data_dir, args.revision],
                                  check=True, stdout=subprocess.PIPE).stdout)
    hz, = source.take("I")
    if hz not in (50, 60):
        raise ValueError("unexpected VFS sample frequency")
    files = objects_total = path_count = samples = duplicate_records = 0
    native_samples = 0
    reference = retail_reference(args)
    max_pos = max_rot = max_retail_rot = 0.0
    with tempfile.TemporaryDirectory(prefix="obj-convert-", dir=args.out.parent) as temp:
        staged = Path(temp) / "output"
        staged.mkdir()
        while (length := source.take("I")[0]) != 0:
            size, = source.take("I")
            key = PurePosixPath(source.take(f"{length}s")[0].decode("ascii"))
            if key.parts[0] != "LEVELS" or ".." in key.parts or key.suffix != ".OBJ":
                raise ValueError(f"unexpected VFS path {key}")
            raw_obj, = source.take(f"{size}s")
            _, objects = read_obj(raw_obj)
            paths = [(i, o, *source_keys(o)) for i, o in enumerate(objects) if len(o.waypoints) >= 2]
            output = staged.joinpath(*key.parts)
            output.parent.mkdir(parents=True, exist_ok=True)
            output.with_suffix(".OBT").write_text(write_obt(objects, hz), encoding="utf-8", newline="\n")
            if paths:
                obp = output.with_suffix(".OBP")
                obp.write_bytes(write_obp(paths, hz, sha256(raw_obj).hexdigest()))
                n, pos, rot, retail_rot, native = check_obp(args.helper, obp, paths, key, reference)
                samples += n
                native_samples += native
                max_pos, max_rot, max_retail_rot = max(max_pos, pos), max(max_rot, rot), max(max_retail_rot, retail_rot)
            files += 1
            objects_total += len(objects)
            path_count += len(paths)
            duplicate_records += sum(n for n in Counter(o.name for o in objects).values() if n > 1)
        if source.offset != len(source.data) or not files or reference:
            raise ValueError("incomplete or empty VFS OBJ stream")
        if max_pos > 0.0005 or max_rot > 0.00002 or max_retail_rot > 0.0003:
            raise ValueError(f"pose comparison failed: position {max_pos:g}, rotation {max_rot:g}, retail {max_retail_rot:g}")
        staged.rename(args.out)
    print(f"{args.revision}, {hz} Hz: {files} OBT, {objects_total} records, {path_count} paths, {samples} pose samples")
    print(f"maximum position error {max_pos:.8g}, rotation matrix error {max_rot:.8g}; with WoC angles {max_retail_rot:.8g}")
    if args.retail_check:
        print(f"{native_samples} samples compared with the native WoC evaluator")
    print(f"{duplicate_records} records share a special name within their level; binding review pending")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--helper", type=Path, required=True, help="built nuworld_obj_io executable")
    parser.add_argument("--data-dir", type=Path, required=True, help="NuWorld data directory containing disc/")
    parser.add_argument("--revision", choices=("1.03", "late"), required=True)
    parser.add_argument("--out", type=Path, required=True, help="new directory in an existing writable parent")
    parser.add_argument("--retail-check", type=Path, help="nuworld_test_edunits executable with OBJ pose tracing")
    args = parser.parse_args()
    if args.out.exists():
        parser.error("--out must be a new directory")
    try:
        convert(args)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"OBJ conversion: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
