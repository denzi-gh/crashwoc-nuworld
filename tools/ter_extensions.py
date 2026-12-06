"""Author TERP 1.1 collision extensions from a TERP 1.1 file and JSON."""

import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import struct
import zlib

HEADER = struct.Struct("<4sHHIIII8x")
BLOCK = struct.Struct("<4sIII")
TABLE = struct.Struct("<II")
HEIGHT = struct.Struct("<2f")
SHAPE = struct.Struct("<HHIHBB16f3f")
SKIN = struct.Struct("<4I4f")
VERSION = (1, 1)
NO_STRING = 0xFFFFFFFF
KINDS = {"sphere": (0, 1), "box": (1, 3), "capsule": (2, 2), "cylinder": (3, 2)}
IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]


def blocks_of(data):
    magic, major, minor, count, flags, size, crc = HEADER.unpack_from(data)
    if magic != b"TERP" or flags != 1 or size != len(data):
        raise ValueError("the base must be a CRC-sealed TERP file")
    if (major, minor) != VERSION:
        raise ValueError(f"unsupported base TERP version {major}.{minor}; expected {VERSION[0]}.{VERSION[1]}")
    if zlib.crc32(data[HEADER.size:]) != crc:
        raise ValueError("the base CRC does not match")
    end = HEADER.size + count * BLOCK.size
    if end > len(data):
        raise ValueError("the base block table is truncated")
    blocks, intervals = {}, []
    for index in range(count):
        key, flags, start, size = BLOCK.unpack_from(data, HEADER.size + index * BLOCK.size)
        stop = start + size
        if (key in blocks or start % 16 or start < end or stop > len(data)
                or any(start < high and low < stop for low, high in intervals)):
            raise ValueError(f"invalid base block {key!r}")
        intervals.append((start, stop))
        blocks[key] = (flags, data[start:stop])
    return blocks


def table_count(blocks, key, min_row):
    if key not in blocks:
        return 0
    body = blocks[key][1]
    count, row = TABLE.unpack_from(body)
    if row < min_row or TABLE.size + count * row > len(body):
        raise ValueError(f"invalid table {key!r}")
    return count


def rows_of(blocks, key, layout):
    count = table_count(blocks, key, layout.size)
    body = blocks[key][1]
    stride = TABLE.unpack_from(body)[1]
    return [layout.unpack_from(body, TABLE.size + i * stride) for i in range(count)]


def subtract(a, b):
    return tuple(x - y for x, y in zip(a, b))


def cross(a, b):
    return (a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0])


def dot(a, b):
    return sum(x*y for x, y in zip(a, b))


def edge_masks(blocks):
    vertices = rows_of(blocks, b"VERT", struct.Struct("<3f"))
    triangles = rows_of(blocks, b"TRIS", struct.Struct("<4H2B"))
    meshes = rows_of(blocks, b"MESH", struct.Struct("<6I"))
    masks = bytearray(len(triangles))
    for _, first_v, count_v, first_t, count_t, _ in meshes:
        if first_v + count_v > len(vertices) or first_t + count_t > len(triangles):
            raise ValueError("mesh range outside VERT or TRIS")
        incidence = defaultdict(list)
        for i in range(first_t, first_t + count_t):
            *indices, surface, layer, flags = triangles[i]
            if max(indices) >= count_v:
                raise ValueError(f"TRIS row {i} has a vertex outside its mesh")
            points = [vertices[first_v + index] for index in indices]
            if not all(math.isfinite(value) for point in points for value in point):
                raise ValueError(f"TRIS row {i} has a nonfinite vertex")
            normal = cross(subtract(points[2], points[0]), subtract(points[1], points[0]))
            length = math.hypot(*normal)
            unit = tuple(x/length for x in normal) if length else None
            for side, start in enumerate(points):
                end, opposite = points[(side + 1) % 3], points[(side + 2) % 3]
                incidence[tuple(sorted((start, end)))].append((i, side, start, end, opposite, unit, layer, flags & 1))
        for incident in incidence.values():
            if len(incident) != 2:
                continue
            a, b = incident
            ia, sa, start, end, pa, na, layer, crush = a
            ib, sb, other_start, other_end, pb, nb, other_layer, other_crush = b
            if (ia == ib or not na or not nb or start != other_end or end != other_start
                    or (layer, crush) != (other_layer, other_crush)):
                continue
            flat = dot(na, nb) > 0 and math.hypot(*cross(na, nb)) <= 1e-7
            toward_b, toward_a = subtract(pb, start), subtract(pa, start)
            concave = (dot(na, toward_b) > 1e-7 * math.hypot(*toward_b)
                       and dot(nb, toward_a) > 1e-7 * math.hypot(*toward_a))
            if flat or concave:
                masks[ia] |= 1 << sa
                masks[ib] |= 1 << sb
    return masks


def f32(n):
    value, = struct.unpack("<f", struct.pack("<f", n))
    if not math.isfinite(value):
        raise ValueError("use finite numbers, or null for an open wall end")
    return value


def matrix_of(shape):
    if "matrix" in shape and "position" in shape:
        raise ValueError("a shape takes a matrix or a position")
    matrix = [f32(n) for n in shape.get("matrix", IDENTITY)]
    if "position" in shape:
        x, y, z = (f32(n) for n in shape["position"])
        matrix[12:15] = x, y, z
    if len(matrix) != 16 or [matrix[i] for i in (3, 7, 11, 15)] != [0, 0, 0, 1]:
        raise ValueError("a matrix takes 16 floats in row order, including the affine last column")
    a, b, c = (matrix[4*i:4*i + 3] for i in range(3))
    axes = (a, b, c)
    if any(abs(sum(x*y for x, y in zip(axis, other)) - (i == j)) > 1e-4
           for i, axis in enumerate(axes) for j, other in enumerate(axes[i:], start=i)):
        raise ValueError("the shape's matrix needs orthonormal axes")
    det = (a[0]*(b[1]*c[2] - b[2]*c[1]) + a[1]*(b[2]*c[0] - b[0]*c[2])
           + a[2]*(b[0]*c[1] - b[1]*c[0]))
    if abs(det - 1) > 2e-4:
        raise ValueError("the shape's matrix needs a proper rotation")
    return matrix


def write_skins(blocks, strings, bindings):
    vertex_count = table_count(blocks, b"VERT", 12)
    piece_count = table_count(blocks, b"PIEC", 80)
    meshes = rows_of(blocks, b"MESH", struct.Struct("<6I"))
    flags, body = blocks[b"PIEC"]
    pieces = bytearray(body)
    _, stride = TABLE.unpack_from(pieces)
    if b"SKIN" in blocks:
        if table_count(blocks, b"SKIN", SKIN.size) != vertex_count:
            raise ValueError("the base SKIN count differs from VERT")
        previous = blocks[b"SKIN"][1]
        _, skin_stride = TABLE.unpack_from(previous)
        skins = bytearray(previous)
    else:
        skin_stride = SKIN.size
        empty = SKIN.pack(*([NO_STRING] * 4), 0, 0, 0, 0)
        skins = bytearray(TABLE.pack(vertex_count, skin_stride) + empty * vertex_count)
    names = {}
    offset = 0
    while offset < len(strings):
        end = strings.find(b"\0", offset)
        if end < 0:
            raise ValueError("unterminated STRS entry")
        names.setdefault(bytes(strings[offset:end]), offset)
        offset = end + 1

    def reference(name):
        if not isinstance(name, str) or not name or "\0" in name:
            raise ValueError("rig and bone names must be nonempty strings")
        key = name.encode("utf-8")
        if key not in names:
            names[key] = len(strings)
            strings.extend(key + b"\0")
        return names[key]

    seen = set()
    amended = {}
    for binding in bindings:
        if not isinstance(binding, dict) or set(binding) != {"piece", "rig", "weights"}:
            raise ValueError("a skin takes piece, rig and weights")
        index = binding["piece"]
        if type(index) is not int or not 0 <= index < piece_count or index in seen:
            raise ValueError(f"unknown or duplicate skinned piece {index!r}")
        seen.add(index)
        at = TABLE.size + index * stride
        mesh_index, = struct.unpack_from("<I", pieces, at + 8)
        if mesh_index >= len(meshes):
            raise ValueError(f"piece {index} has a missing mesh")
        _, first, count, _, triangles, _ = meshes[mesh_index]
        weights = binding["weights"]
        if not isinstance(weights, list) or len(weights) != count or first + count > vertex_count or not triangles:
            raise ValueError("a skin needs one weight dictionary per vertex of its mesh")
        for j, items in enumerate(weights):
            if not isinstance(items, dict) or not 1 <= len(items) <= 4:
                raise ValueError("a vertex needs one to four bone influences")
            influences = sorted((reference(bone), f32(weight)) for bone, weight in items.items())
            if any(not 0 < w <= 1 for _, w in influences) or abs(sum(w for _, w in influences) - 1) > 1e-5:
                raise ValueError("positive bone weights must sum to one per vertex")
            influences += [(NO_STRING, 0)] * (4 - len(influences))
            refs, values = zip(*influences)
            packed = SKIN.pack(*refs, *values)
            vertex = first + j
            if vertex in amended and amended[vertex] != packed:
                raise ValueError("skinned pieces sharing a mesh must share its weights")
            amended[vertex] = packed
            target = TABLE.size + vertex * skin_stride
            skins[target:target + SKIN.size] = packed
        struct.pack_into("<HH", pieces, at + 4, 2, 0)
        struct.pack_into("<I", pieces, at + 12, reference(binding["rig"]))
    blocks[b"PIEC"] = flags, pieces
    blocks[b"SKIN"] = 1, skins


def extend(data, edits):
    blocks = blocks_of(data)
    if not isinstance(edits, dict) or edits.keys() - {"wall_heights", "shapes", "smooth_seams", "triangle_layers", "skins"}:
        raise ValueError("the JSON object takes wall_heights, shapes, smooth_seams, triangle_layers and skins")
    strings = bytearray(blocks[b"STRS"][1])
    layer_count = table_count(blocks, b"LAYR", 4)

    def layer_of(value):
        nonlocal layer_count
        if value == "none":
            return 0
        if type(value) is int and 0 <= value <= min(layer_count, 255):
            return value
        if not isinstance(value, str) or not value or "\0" in value:
            raise ValueError("layer must be a name, 0, or an existing LAYR row index plus one")
        flags, existing = blocks.get(b"LAYR", (0, TABLE.pack(0, 4)))
        _, stride = TABLE.unpack_from(existing)
        name = value.encode("utf-8")
        for i in range(layer_count):
            ref, = struct.unpack_from("<I", existing, TABLE.size + i * stride)
            end = strings.find(b"\0", ref)
            if end < 0:
                raise ValueError("LAYR has an invalid string reference")
            if name == strings[ref:end]:
                return i + 1
        if layer_count >= 255:
            raise ValueError("LAYR exceeds the layer-index byte")
        row_end = TABLE.size + layer_count * stride
        row = struct.pack("<I", len(strings)) + bytes(stride - 4)
        strings.extend(name + b"\0")
        layer_count += 1
        blocks[b"LAYR"] = flags, TABLE.pack(layer_count, stride) + existing[TABLE.size:row_end] + row + existing[row_end:]
        return layer_count

    if "wall_heights" in edits:
        heights = edits["wall_heights"]
        if not heights or len(heights) != table_count(blocks, b"WALL", 12):
            raise ValueError("wall_heights needs one pair for each WALL row")
        body = bytearray(TABLE.pack(len(heights), HEIGHT.size))
        for bottom, top in heights:
            low = math.nan if bottom is None else f32(bottom)
            high = math.nan if top is None else f32(top)
            if low > high:
                raise ValueError("wall bottom is higher than its top")
            body += HEIGHT.pack(low, high)
        blocks[b"WHGT"] = 1, body

    shapes = edits.get("shapes", [])
    if shapes:
        surface_count = table_count(blocks, b"SURF", 4)
        body = bytearray(TABLE.pack(len(shapes), SHAPE.size))
        for shape in shapes:
            if not isinstance(shape, dict) or shape.keys() - {"kind", "size", "surface", "layer",
                                                              "matrix", "position", "special"}:
                raise ValueError("a shape contains an unknown property")
            kind, dimensions = KINDS[shape["kind"]]
            sizes = [f32(n) for n in shape["size"]]
            surface, layer = shape["surface"], layer_of(shape.get("layer", 0))
            if len(sizes) != dimensions or any(n <= 0 for n in sizes):
                raise ValueError(f"{shape['kind']} needs {dimensions} positive sizes")
            if not isinstance(surface, int) or not 0 <= surface < surface_count:
                raise ValueError("surface must be an existing SURF row index")
            special = shape.get("special")
            reference = 0xFFFFFFFF
            if special is not None:
                if not isinstance(special, str) or not special or "\0" in special:
                    raise ValueError("special must be a nonempty scene name")
                reference = len(strings)
                strings += special.encode("utf-8") + b"\0"
            body += SHAPE.pack(kind, special is not None, reference, surface, layer, 0,
                               *matrix_of(shape), *sizes, *([0] * (3 - dimensions)))
        blocks[b"SHAP"] = 1, body

    triangle_layers = edits.get("triangle_layers", {})
    if not isinstance(triangle_layers, dict):
        raise ValueError("triangle_layers must map TRIS row indices to layers")
    if triangle_layers:
        count = table_count(blocks, b"TRIS", 10)
        flags, previous = blocks[b"TRIS"]
        rows = bytearray(previous)
        _, stride = TABLE.unpack_from(rows)
        updates = {}
        for key, name in triangle_layers.items():
            index = int(key)
            if not 0 <= index < count:
                raise ValueError(f"TRIS row {index} is outside the triangle table")
            updates[index] = layer_of(name)
        def starts_pair(index):
            return rows[TABLE.size + index * stride + 9] & 2
        for index, value in list(updates.items()):
            partner = index + 1 if starts_pair(index) else index - 1 if index and starts_pair(index - 1) else index
            if partner >= count or (partner in updates and updates[partner] != value):
                raise ValueError(f"paired triangles at TRIS row {index} need one shared layer")
            updates[partner] = value
        for index, value in updates.items():
            rows[TABLE.size + index * stride + 8] = value
        blocks[b"TRIS"] = flags, rows
    if "skins" in edits:
        if not isinstance(edits["skins"], list) or not edits["skins"]:
            raise ValueError("skins must be a nonempty list")
        write_skins(blocks, strings, edits["skins"])
    blocks[b"STRS"] = blocks[b"STRS"][0], strings

    if "smooth_seams" in edits or (triangle_layers and b"EDGE" in blocks):
        smooth = edits.get("smooth_seams", True)
        if smooth is True:
            masks = edge_masks(blocks)
            blocks[b"EDGE"] = 0, TABLE.pack(len(masks), 1) + masks
        elif smooth is False:
            blocks.pop(b"EDGE", None)
        else:
            raise ValueError("smooth_seams must be true or false")
    if not edits:
        raise ValueError("provide wall_heights, shapes, smooth_seams, triangle_layers or skins")
    result = bytearray(HEADER.size + len(blocks) * BLOCK.size)
    for index, (key, (flags, body)) in enumerate(blocks.items()):
        result += bytes(-len(result) % 16)
        BLOCK.pack_into(result, HEADER.size + index * BLOCK.size, key, flags, len(result), len(body))
        result += body
    result += bytes(-len(result) % 16)
    crc = zlib.crc32(result[HEADER.size:])
    HEADER.pack_into(result, 0, b"TERP", *VERSION, len(blocks), 1, len(result), crc)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("base", type=Path, help="input 1.1 NAME_PC.TER")
    parser.add_argument("edits", type=Path, help="JSON with wall_heights, shapes, smooth_seams, triangle_layers or skins")
    parser.add_argument("output", type=Path, help="output 1.1 NAME_PC.TER")
    args = parser.parse_args()
    if args.base.resolve() == args.output.resolve():
        parser.error("choose an output path distinct from the base")
    try:
        result = extend(args.base.read_bytes(), json.loads(args.edits.read_text(encoding="utf-8")))
        args.output.write_bytes(result)
    except (OSError, ValueError, TypeError, KeyError, OverflowError, struct.error) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
