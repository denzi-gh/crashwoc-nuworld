#!/usr/bin/env python3
"""Convert retail particle files (.PTL, .CPT) to NuWorld's PTL 22 text, mode retail (docs/formats/ptl.md).

python tools/ptl_convert.py DISC OUT        writes NAME_PC.PTL / NAME_PC.CPT under OUT, mirroring DISC
python tools/ptl_convert.py DISC OUT --check  also reads every written file back and compares it with the disc

The check rebuilds, from the text alone, what the game's loader will put in its tables (the "bridge" of spec
section 8) and compares it with the disc: every field the game reads, and the 64 envelope samples the game bakes.
Samples are computed with the game's float rules (the port's 40-ee-faithful arithmetic), modelled below.
"""

import argparse
import hashlib
import math
import re
import struct
import sys
from decimal import Decimal
from fractions import Fraction
from pathlib import Path

# ---------------------------------------------------------------------------------------------------------------
# Float32 helpers and the game's arithmetic

FLT_MAX = struct.unpack("<f", b"\xff\xff\x7f\x7f")[0]
FLT_MIN = 1.1754943508222875e-38
RAND_MAX = 2147483647.0
TURN = 65536.0 / (2.0 * math.pi)  # binary angle units per radian
# Reference camera: fov 0.75 rad, aspect 0.75 (NuCameraCreate). The constants are written out so that every reader
# (this tool, src/port/ptlpc) uses the same doubles, whatever its tan(): K_X = 1536 cot(0.375), K_Y = 2048 cot(0.375).
K_X = float.fromhex("0x1.e7c59e18dd2fcp+11")  # GS units per game unit, horizontal
K_Y = float.fromhex("0x1.452e6965e8ca8p+12")  # vertical
UV_BIAS = 524288.0


def f32(x):
    """x rounded to the nearest float32 (Python floats are doubles)."""
    try:
        return struct.unpack("<f", struct.pack("<f", x))[0]
    except OverflowError:
        return math.copysign(math.inf, x)


def bits(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


def rtz(x):
    """Round a double to float32 toward zero, flushing denormals and clamping at FLT_MAX: the EE's rounding."""
    if x == 0.0 or not math.isfinite(x):
        return x
    m, e = math.frexp(x)
    r = math.ldexp(math.trunc(math.ldexp(m, 24)), e - 24)
    if abs(r) > FLT_MAX:
        return math.copysign(FLT_MAX, r)
    return r if abs(r) >= FLT_MIN else math.copysign(0.0, r)


def ee_in(x):
    return math.copysign(0.0, x) if 0.0 < abs(x) < FLT_MIN else x


def guard(x, other):
    """The EE adder keeps one bit below the larger operand's last bit (nw_fpu_guard, nw_ee_guard)."""
    if x == 0.0 or other == 0.0:
        return x
    ex, eo = math.frexp(x)[1], math.frexp(other)[1]
    if ex >= eo:
        return x
    return math.ldexp(math.trunc(math.ldexp(x, 25 - eo)), eo - 25)


def ee_add(a, b):
    a, b = ee_in(a), ee_in(b)
    return rtz(guard(a, b) + guard(b, a))


def ee_sub(a, b):
    return ee_add(a, -b)


def ee_mul(a, b):
    return rtz(ee_in(a) * ee_in(b))


def ee_div(a, b):
    a, b = ee_in(a), ee_in(b)
    if abs(b) < FLT_MIN:
        return -FLT_MAX if math.copysign(1.0, a) != math.copysign(1.0, b) else FLT_MAX
    r = f32(a / b)
    return math.copysign(FLT_MAX, r) if abs(r) > FLT_MAX else r


def ee_lerp(a, dt, rng, b):
    """nw_ee_lerp: a + dt / range * (b - a)."""
    return ee_add(a, ee_mul(ee_div(dt, rng), ee_sub(b, a)))


def ee_s32(x):
    """NW_EE_S32: toward zero, saturating."""
    if x >= 2147483648.0:
        return 2147483647
    if x <= -2147483648.0:
        return -2147483648
    return int(x)


# ---------------------------------------------------------------------------------------------------------------
# Numbers in text

def parses_to(text, x):
    """True if strtof(text) (round to nearest, ties to even) gives exactly the float32 x."""
    if math.isinf(x) or x != x:
        return False
    q = Fraction(text)
    b = bits(x)
    sign = -1 if b >> 31 else 1
    mag = abs(Fraction(x))
    if (q < 0) != (sign < 0) and q != 0 and x != 0:
        return False
    q = abs(q)
    lower = abs(Fraction(struct.unpack("<f", struct.pack("<I", (b & 0x7FFFFFFF) - 1))[0])) if b & 0x7FFFFFFF else -mag
    upper_bits = (b & 0x7FFFFFFF) + 1
    upper = Fraction(struct.unpack("<f", struct.pack("<I", upper_bits))[0]) if upper_bits < 0x7F800000 else None
    lo_mid = (mag + lower) / 2
    if upper is None:
        hi_mid = mag + (mag - lower) / 2
    else:
        hi_mid = (mag + upper) / 2
    even = (b & 1) == 0
    if lo_mid < q < hi_mid:
        return True
    return even and (q == lo_mid or q == hi_mid)


def tidy(text):
    """Plain notation for ordinary magnitudes, an exponent only for very small or very large numbers."""
    if "e" not in text:
        return text
    mant, exp = text.split("e")
    exp = int(exp)
    if -5 <= exp < 9:
        plain = format(Decimal(text), "f")
        if "." in plain:
            plain = plain.rstrip("0").rstrip(".")
        return plain
    return f"{mant}e{exp}"


def number(x):
    """The shortest decimal that reads back as exactly this float32."""
    if x == 0.0:
        return "-0" if math.copysign(1.0, x) < 0 else "0"
    for digits in range(1, 10):
        text = f"{x:.{digits}g}"
        if parses_to(text, x):
            return tidy(text)
    raise ValueError(f"cannot write {x!r}")


def text_value(text):
    """strtof: the nearest float32 to a decimal."""
    q = Fraction(text)
    if q == 0:
        return -0.0 if text.lstrip().startswith("-") else 0.0
    x = f32(float(q))
    # correct a possible double rounding by checking the neighbours
    for cand in (x, f32(math.nextafter(x, math.inf)), f32(math.nextafter(x, -math.inf))):
        if math.isfinite(cand) and parses_to(text, cand):
            return cand
    return x


def dec_for(target, forward, guess):
    """The shortest decimal d (read as a double) with forward(d) == target, bit for bit.

    The loader reads scaled values (sizes, angles, random spans) as doubles and rounds once, to the nearest float,
    after scaling: a float written in the text could not reach every float on the disc through a scale like K_X."""
    target = f32(target)
    for g in (guess, math.nextafter(guess, math.inf), math.nextafter(guess, -math.inf)):
        for digits in range(1, 18):
            text = f"{g:.{digits}g}"
            y = forward(float(text))
            if math.isfinite(y) == math.isfinite(target) and bits(y) == bits(target):
                return tidy(text)
    raise ValueError(f"no decimal reads back as {target!r}")


# The bridge: how the loader turns text values back into the game's fields (spec section 8, "Valori esatti").
def to_gs_x(world):
    return f32(world * K_X)


def to_gs_y(world):
    return f32(world * K_Y)


def to_binary_angle(rad):
    return f32(rad * TURN)


def to_frames(seconds):
    return int(round(seconds * 60.0))


def ranscale_of(lo, hi):
    return f32((hi - lo) / RAND_MAX)


def zero(text):
    return float(text) == 0.0


def unused(variable, ranscale, axes):
    """True when the loader's default (variable +0, ranscale +0) is exactly the disc's value."""
    return all(bits(f32(variable[a])) == 0 and bits(f32(ranscale[a])) == 0 for a in axes)


# ---------------------------------------------------------------------------------------------------------------
# The file as the game reads it. The port's VFS serves some files of the PAL 1.03 disc in the later disc's form, for
# the default ("late") revision: the canon table (src/vfs/canon_table.inc, src/vfs/canon.c). FIRE_R.PTL is one. The
# converter starts from those bytes, as the TER converter does (crashWoCEditor/disc_canon.py).

CANON_TABLE = Path(__file__).resolve().parent.parent / "src" / "vfs" / "canon_table.inc"
_CANON_FILE = re.compile(r'\{ &(\w+), "([^"]+)", (NULL|"[0-9a-f]{64}"), "([0-9a-f]{64})", (\d+)u, (\d+)u, (\d+)u, '
                         r'(\d+)u, (true|false) \}')
_canon = None


def _canon_array(text, name):
    m = re.search(r"static const uint32_t " + name + r"\[\] = \{(.*?)\};", text, re.S)
    if not m:
        raise ValueError(f"{CANON_TABLE}: no {name}")
    return [int(v, 0) for v in re.findall(r"0x[0-9a-f]+|\d+", m.group(1))][:-1]


def canon_table():
    global _canon
    if _canon is None:
        text = CANON_TABLE.read_text(encoding="utf-8")
        words = _canon_array(text, "nw_canon_words")
        flat = _canon_array(text, "nw_canon_segs")
        segs = [tuple(flat[i:i + 3]) for i in range(0, len(flat), 3)]
        files = {}
        for m in _CANON_FILE.finditer(text):
            _, key, old, new, size, seg, count, word, _ = m.groups()
            if old != "NULL":
                files[(key, old.strip('"'))] = (new, int(size), int(seg), int(count), int(word))
        _canon = (words, segs, files)
    return _canon


def canonical(key, raw):
    """What the game reads for the disc file key ("LEVELS/A/FIRE_R/FIRE_R.PTL") whose bytes are raw."""
    words, segs, files = canon_table()
    entry = files.get((key.upper(), hashlib.sha256(raw).hexdigest()))
    if entry is None:
        return raw, False
    new, size, seg, count, w = entry
    if raw[:3] == b"RNC":
        raise ValueError(f"{key}: a packed file in the canon table")
    out = bytearray()
    for o, n, b in segs[seg:seg + count]:
        if o + n > len(raw):
            raise ValueError(f"{key}: a canon copy past the file")
        out += raw[o:o + n]
        k = (b + 3) // 4
        out += b"".join(v.to_bytes(4, "little") for v in words[w:w + k])[:b]
        w += k
    if len(out) != size or hashlib.sha256(out).hexdigest() != new:
        raise ValueError(f"{key}: the canon edits do not give the file the game reads")
    return bytes(out), True


# ---------------------------------------------------------------------------------------------------------------
# The retail binary (edptl.c FileLoadSingleEffectType, edppLoadEffects)

class Reader:
    def __init__(self, data):
        self.data, self.pos = data, 0

    def take(self, fmt):
        values = struct.unpack_from("<" + fmt, self.data, self.pos)
        self.pos += struct.calcsize("<" + fmt)
        return values

    def one(self, fmt):
        return self.take(fmt)[0]


def read_type(r, version):
    t = {}
    raw = r.data[r.pos:r.pos + 16]
    r.pos += 16
    t["raw_id"] = raw
    t["id"] = raw.split(b"\0")[0].decode("latin-1")
    (t["generate"], t["debnum"], t["ival_offset"], t["ival_on"], t["ival_on_ran"], t["ival_off"],
     t["ival_off_ran"]) = r.take("7h")
    t["gensort"], t["gencode"], t["mat"], t["efftab"] = r.take("4b")
    t["radius"] = r.one("f")
    t["cuton"], t["cutoff"] = (0.0, 25.0) if version < 6 else r.take("2f")
    t["drawcutoff"] = 0.0 if version < 10 else r.one("f")
    if version < 7:
        r.take("2i")
    t["emitmag"] = r.one("f")
    t["variable_emit"] = r.take("3f")
    t["variable_emit_ranscale"] = r.take("3f")
    t["variable_start"] = r.take("3f")
    t["variable_start_ranscale"] = r.take("3f")
    t["pos_range"], t["pos_base"], t["mom_range"], t["mom_base"] = (r.take("3f") for _ in range(4))
    t["grav"], t["etime"] = r.take("2f")
    t["uw"] = r.one("h")
    t["frames"], t["rate"] = r.take("2b")
    t["uvanim"] = r.one("f")
    t["jibxfreq"], t["jibxamp"], t["jibyfreq"], t["jibyamp"] = r.take("4f")
    t["colslot"] = [r.take("4f") for _ in range(8)]
    t["alpslot"] = [r.take("2f") for _ in range(8)]
    t["minsize"], t["maxsize"] = r.take("2f")
    t["wslot"] = [r.take("2f") for _ in range(8)]
    t["hslot"] = [r.take("2f") for _ in range(8)]
    t["minrot"], t["maxrot"] = r.take("2f")
    t["rotslot"] = [r.take("2f") for _ in range(8)]
    t["jibxslot"] = [r.take("2f") for _ in range(8)]
    t["jibyslot"] = [r.take("2f") for _ in range(8)]
    t["u1"], t["v1"], t["u2"], t["v2"] = r.take("4f")
    if version > 2:
        t["sphereslot"] = [r.take("2f") for _ in range(8)]
        t["numspheres"] = r.one("b")
    else:
        t["sphereslot"], t["numspheres"] = [(0.0, 0.0)] * 8, 0
    if version > 10:
        t["sounds"] = [r.take("3i") for _ in range(4)]
    else:
        t["sounds"] = [(-1, 0, 0)] * 4
    return t


def read_emitter(r, version):
    e = {"pos": r.take("3f")}
    if version < 7:
        e["rotz"], e["roty"] = 0, 0
        e["emitrotz"], e["emitroty"] = (((v + 0x8000) & 0xFFFF) - 0x8000 for v in r.take("2i"))
    else:
        e["rotz"], e["roty"], e["emitrotz"], e["emitroty"] = r.take("4h")
    e["offset"] = 0 if version < 8 else r.one("i")
    raw = r.data[r.pos:r.pos + 16]
    r.pos += 16
    e["name"] = raw.split(b"\0")[0].decode("latin-1")
    if version > 8:
        e["switchtype"], e["switchid"], e["switchvar"] = r.take("iif")
    else:
        e["switchtype"], e["switchid"], e["switchvar"] = 0, -1, 0.0
    if version > 11:
        e["refrotz"], e["refroty"], e["bounceoffset"] = r.take("hhf")
    else:
        e["refrotz"], e["refroty"], e["bounceoffset"] = 0, 0, 0.0
    e["bouncefactor"] = r.one("f") if version > 12 else f32(0.9)
    e["group"] = r.one("h") if version > 14 else 0
    return e


def read_disc(data, placed):
    r = Reader(data)
    version = r.one("i")
    if not 10 <= version <= 15:
        raise ValueError(f"version {version}: only 10 to 15 are converted")
    count = r.one("i")
    types = [read_type(r, version) for _ in range(count)]
    emitters = []
    if placed and r.pos + 4 <= len(data):
        n = r.one("i")
        emitters = [read_emitter(r, version) for _ in range(min(n, 256))]
    return version, types, emitters


def total_particles(etime, generate, on, on_ran, off):
    """UpdateTotalPtls (edptl.c): the game sets debnum to this at load, whatever the file says."""
    frames = int(rtz(f32(etime) * 60.0))
    total, count, offtimer = 0, 0, 1
    ontimer = frames if off == 0 else on + on_ran
    for _ in range(frames):
        if ontimer != 0:
            if generate >= 0:
                total += generate
            elif count % abs(generate) == 0:
                total += 1
            ontimer -= 1
            count += 1
            if ontimer == 0:
                offtimer = off
        else:
            offtimer -= 1
            if offtimer == 0:
                count = 0
                ontimer = on + on_ran
    return max(total, 1)


def effective_max(t):
    return total_particles(t["etime"], t["generate"], t["ival_on"], t["ival_on_ran"], t["ival_off"])


# ---------------------------------------------------------------------------------------------------------------
# Envelopes: the game's 64 samples and the spec's curves

CURVES = ("colour", "alpha", "width", "height", "angle")


def retail_slots(t, curve):
    """The 8 slots and the 9th the game reads past the table (the next field of debinfo_s)."""
    if curve == "colour":
        a = t["alpslot"]
        return t["colslot"] + [(a[0][0], a[0][1], a[1][0], a[1][1])]
    if curve == "alpha":
        return t["alpslot"] + [(t["minsize"], t["maxsize"])]
    if curve == "width":
        return t["wslot"] + [t["hslot"][0]]
    if curve == "height":
        return t["hslot"] + [(t["minrot"], t["maxrot"])]
    return t["rotslot"] + [t["jibxslot"][0]]


def sample_time(i):
    return f32(i * 0.015625)


def retail_values(slots, tt):
    """GenericDebinfoDmaTypeUpdate (with 40-ee-faithful): first segment containing t, else slots 7-8."""
    j = 0
    while j < 7 and not (slots[j][0] <= tt <= slots[j + 1][0]):
        j += 1
    dt = ee_sub(tt, slots[j][0])
    rng = ee_sub(slots[j + 1][0], slots[j][0])
    return tuple(ee_lerp(slots[j][c], dt, rng, slots[j + 1][c]) for c in range(1, len(slots[j])))


def spec_values(keys, tt):
    """Spec section 4, with the game's arithmetic: the loader samples the curves where the game did."""
    for k in keys:
        if k[0] == tt:
            return tuple(k[1:])
    if tt < keys[0][0]:
        return tuple(keys[0][1:])
    if tt > keys[-1][0]:
        return tuple(keys[-1][1:])
    a = max(i for i, k in enumerate(keys) if k[0] < tt)
    ka, kb = keys[a], keys[a + 1]
    dt = ee_sub(tt, ka[0])
    rng = ee_sub(kb[0], ka[0])
    return tuple(ee_lerp(ka[c], dt, rng, kb[c]) for c in range(1, len(ka)))


def pc_values(keys, tt):
    """Spec section 4 with the PC's arithmetic, as the PC render path samples it (src/port/ptlpc/look.c): float,
    round to nearest, a + dt / range * (b - a)."""
    for k in keys:
        if k[0] == tt:
            return tuple(k[1:])
    if tt < keys[0][0]:
        return tuple(keys[0][1:])
    if tt > keys[-1][0]:
        return tuple(keys[-1][1:])
    a = max(i for i, k in enumerate(keys) if k[0] < tt)
    ka, kb = keys[a], keys[a + 1]
    dt = f32(tt - ka[0])
    rng = f32(kb[0] - ka[0])
    return tuple(f32(ka[c] + f32(f32(dt / rng) * f32(kb[c] - ka[c]))) for c in range(1, len(ka)))


def pc_bytes(values):
    """The colour and alpha steps the PC path rounds a mode retail effect to (assets/shaders/pcptl.frag.glsl)."""
    return tuple(int(math.floor(min(255.0, max(0.0, v)))) if v == v else 0 for v in values)


def observe(curve, values):
    """What the game keeps of a sample: colour and alpha bytes, the trig indices of an angle, size floats."""
    if curve in ("colour", "alpha"):
        return tuple(ee_s32(v) & 0xFF for v in values)
    if curve == "angle":
        a = values[0]
        return (ee_s32(f32(ee_add(a, 16384.0))) & 0xFFFF, ee_s32(a) & 0xFFFF)
    return tuple(bits(v) for v in values)


def correction_value(curve, values):
    """The value written at a sample the curve does not reproduce: the byte for colour and alpha."""
    if curve in ("colour", "alpha"):
        return tuple(float(ee_s32(v) & 0xFF) for v in values)
    return tuple(values)


def build_curve(t, curve, notes):
    """The keys (game units) whose 64 samples equal the game's; corrections only where the game did otherwise."""
    slots = retail_slots(t, curve)
    keys = []
    for s in slots[:8]:
        if keys and s[0] < keys[-1][0]:
            break
        keys.append(tuple(s))
        if s[0] >= 1.0:
            break
    wanted = [observe(curve, retail_values(slots, sample_time(i))) for i in range(64)]
    raw = [retail_values(slots, sample_time(i)) for i in range(64)]
    added = 0
    for _ in range(65):
        # the game's loader (mode retail, the game's arithmetic) and the PC render path (the PC's arithmetic) must
        # both find the game's colour and alpha steps at every sample
        bad = [i for i in range(64) if observe(curve, spec_values(keys, sample_time(i))) != wanted[i] or
               (curve in ("colour", "alpha") and pc_bytes(pc_values(keys, sample_time(i))) != wanted[i])]
        if not bad:
            break
        i = bad[0]
        tt = sample_time(i)
        at = next((n for n, k in enumerate(keys) if k[0] >= tt), len(keys))
        keys.insert(at, (tt,) + correction_value(curve, raw[i]))
        added += 1
    else:
        raise ValueError(f"{t['id']}: {curve} does not converge")
    if added:
        notes.append(f"{curve}: {added} chiavi nei campioni")
    for i in range(64):
        values = raw[i]
        if any(abs(v) >= 1e30 for v in values):
            notes.append(f"{curve}: campione {i} enorme (divisione per zero nel gioco)")
            break
    return keys


# ---------------------------------------------------------------------------------------------------------------
# Materials, shapes, sounds

MATERIALS = {
    0: ("add", "on", "cutout", "linear"),
    1: ("opaque", "off", "off", "nearest"),
    2: ("alpha", "on", "off", "linear"),
    3: ("subtract", "on", "off", "linear"),
    4: ("alpha", "on", "off", "linear"),
    5: ("add", "on", "off", "linear"),
    6: ("opaque", "on", "cutout", "linear"),
}
MATERIAL_OF = {}
for _mat, _words in sorted(MATERIALS.items(), reverse=True):
    MATERIAL_OF[_words] = _mat  # 2 wins over 4 (4 is not on the disc)

SHAPES = {0: "box", 6: "radial", 7: "rotor", 8: "ellipsoid", 9: "bounce_floor", 10: "bounce_wall"}
GENSORT_OF = {v: k for k, v in SHAPES.items()}
SOUND_EVENTS = {1: "start", 2: "stop", 3: "particle", 4: "repeat"}
SOUND_TYPE_OF = {v: k for k, v in SOUND_EVENTS.items()}


def interval(variable, ranscale, axis, scale=1.0):
    """min and max as text: the loader sets variable = -(min * scale) and ranscale = (max - min) * scale / RAND_MAX."""
    var, rs = f32(variable[axis]), f32(ranscale[axis])
    lo = dec_for(f32(-var), lambda d: f32(-f32(-(d * scale))), -var / scale)
    lo_s = float(lo) * scale
    hi = dec_for(rs, lambda d: ranscale_of(lo_s, d * scale), (lo_s + rs * RAND_MAX) / scale)
    return lo, hi


def angle_text(binary):
    return dec_for(f32(binary), to_binary_angle, binary / TURN)


def seconds(frames):
    return number(f32(frames / 60.0))


# ---------------------------------------------------------------------------------------------------------------
# Writing

def quote(name):
    return '"' + name.replace('"', "") + '"'


def write_curve(lines, curve, keys):
    lines.append(f"    {curve} {{")
    for k in keys:
        t, values = k[0], k[1:]
        if curve in ("colour", "alpha"):
            out = [number(f32(v / 128.0)) for v in values]
        elif curve == "width":
            out = [dec_for(values[0], to_gs_x, values[0] / K_X)]
        elif curve == "height":
            out = [dec_for(values[0], to_gs_y, values[0] / K_Y)]
        else:
            out = [dec_for(values[0], to_binary_angle, values[0] / TURN)]
        lines.append("        key " + number(t) + "  " + " ".join(out))
    lines.append("    }")


def write_effect(lines, t, notes):
    if t["gencode"] != 0 or t["ival_offset"] != 0:
        raise ValueError(f"{t['id']}: gencode/ival_offset not supported (none on the disc)")
    if t["gensort"] not in SHAPES:
        raise ValueError(f"{t['id']}: gensort {t['gensort']} not supported (none on the disc)")
    if t["mat"] not in MATERIALS:
        raise ValueError(f"{t['id']}: mat {t['mat']}")
    lines.append("effect {")
    lines.append(f"    name {quote(t['id'])}")
    lines.append(f"    life {number(t['etime'])}")
    g = t["generate"]  # 0: no particle, an effect for its sounds (EARTH's SNDWAT)
    lines.append(f"    rate {number(f32(g * 60.0)) if g >= 0 else number(f32(60.0 / -g))}")
    on, on_r, off, off_r = t["ival_on"], t["ival_on_ran"], t["ival_off"], t["ival_off_ran"]
    if (on, off, on_r, off_r) != (1, 0, 0, 0):
        words = [seconds(on), seconds(off)] + ([seconds(on_r), seconds(off_r)] if on_r or off_r else [])
        lines.append("    cycle " + " ".join(words))
    lines.append(f"    max {effective_max(t)}")
    if (t["cuton"], t["cutoff"]) != (0.0, 25.0):
        lines.append(f"    emit_range {number(t['cuton'])} {number(t['cutoff'])}")
    if t["drawcutoff"] != 0.0:
        lines.append(f"    draw_range {number(t['drawcutoff'])}")
    shape = SHAPES[t["gensort"]]
    lines.append(f"    shape {shape}")
    ve, vr, vs, vsr = t["variable_emit"], t["variable_emit_ranscale"], t["variable_start"], t["variable_start_ranscale"]
    if shape in ("box", "bounce_floor", "bounce_wall"):
        lo, hi = zip(*(interval(vs, vsr, a) for a in range(3)))
        if not unused(vs, vsr, range(3)):
            lines.append("    start " + " ".join(lo) + "  " + " ".join(hi))
    if shape in ("box", "bounce_floor", "bounce_wall", "ellipsoid"):
        lo, hi = zip(*(interval(ve, vr, a) for a in range(3)))
        if not unused(ve, vr, range(3)):
            lines.append("    velocity " + " ".join(lo) + "  " + " ".join(hi))
    if shape == "ellipsoid":
        lines.append("    axes " + " ".join(number(v) for v in vs))
    if shape in ("radial", "rotor"):
        lines.append(f"    radius {number(vs[0])}")
        if bits(f32(vs[2])):
            lines.append(f"    tilt {angle_text(vs[2])}")
        if bits(f32(vs[1])):
            lines.append(f"    turn {angle_text(vs[1])}")
        if shape == "radial":
            for word, axis in (("tilt_spread", 2), ("turn_spread", 1)):
                lo, hi = interval(ve, vr, axis, TURN)
                if not unused(ve, vr, (axis,)):
                    lines.append(f"    {word} {lo} {hi}")
        else:
            for word, axis in (("tilt_step", 2), ("turn_step", 1)):
                if bits(f32(ve[axis])):
                    lines.append(f"    {word} {angle_text(ve[axis])}")
        lo, hi = interval(ve, vr, 0)
        if not unused(ve, vr, (0,)):
            lines.append(f"    speed {lo} {hi}")
    if t["emitmag"]:
        lines.append(f"    push {number(t['emitmag'])}")
    if t["grav"]:
        lines.append(f"    gravity {number(f32(t['grav'] * 2.0))}")
    u = [t["u1"] - UV_BIAS, t["v1"] - UV_BIAS, t["u2"] - UV_BIAS, t["v2"] - UV_BIAS]
    if any(f32(v + UV_BIAS) != orig for v, orig in zip(u, (t["u1"], t["v1"], t["u2"], t["v2"]))) or \
            any(v < -1024 for v in u):
        raise ValueError(f"{t['id']}: UV without the 524288 bias")
    lines.append("    rect " + " ".join(number(f32(v)) for v in u))
    blend, depth, write, filt = MATERIALS[t["mat"]]
    lines += [f"    blend {blend}", f"    depth_test {depth}", f"    depth_write {write}", f"    filter {filt}"]
    if t["jibxfreq"] or t["jibxamp"]:
        amp = dec_for(t["jibxamp"], to_gs_x, t["jibxamp"] / K_X)
        lines.append(f"    wobble_x {number(t['jibxfreq'])} {amp}")
    if t["jibyfreq"] or t["jibyamp"]:
        amp = dec_for(t["jibyamp"], to_gs_y, t["jibyamp"] / K_Y)
        lines.append(f"    wobble_y {number(t['jibyfreq'])} {amp}")
    for curve in CURVES:
        keys = build_curve(t, curve, notes)
        if curve == "angle" and all(k[1] == 0.0 for k in keys):
            continue
        write_curve(lines, curve, keys)
    if t["numspheres"]:
        keys = []
        for s in t["sphereslot"]:
            if keys and s[0] < keys[-1][0]:
                break
            keys.append(s)
            if s[0] >= 1.0:
                break
        if keys[0][0] > 0.0 or keys[-1][0] < 1.0 or any(a[0] == b[0] and a[1] != b[1] for a, b in zip(keys, keys[1:])):
            notes.append("sfere: la curva non copre la vita come nel gioco")
        lines.append(f"    spheres {t['numspheres']}")
        lines.append("    sphere_radius {")
        for k in keys:
            lines.append(f"        key {number(k[0])}  {number(k[1])}")
        lines.append("    }")
    for sid, stype, delay in t["sounds"]:
        if sid == -1:
            continue
        if stype not in SOUND_EVENTS:
            raise ValueError(f"{t['id']}: sound type {stype}")
        extra = f" {seconds(delay)}" if stype in (3, 4) and delay else ""
        lines.append(f"    sound {sid} {SOUND_EVENTS[stype]}{extra}")
    lines.append("}")


def write_emitter(lines, index, e):
    lines.append("emitter {")
    lines.append(f"    name e{index:03d}")
    lines.append(f"    effect {quote(e['name'])}")
    lines.append("    pos " + " ".join(number(v) for v in e["pos"]))
    if e["emitrotz"] or e["emitroty"]:
        lines.append(f"    aim {angle_text(e['emitrotz'])} {angle_text(e['emitroty'])}")
    if e["rotz"] or e["roty"]:
        lines.append(f"    orient {angle_text(e['rotz'])} {angle_text(e['roty'])}")
    if e["offset"]:
        lines.append(f"    delay {seconds(e['offset'])}")
    if e["switchtype"] == 1:
        lines.append(f"    switch {e['switchid']}")
    elif e["switchtype"] != 0:
        raise ValueError(f"emitter {index}: switch type {e['switchtype']}")
    bounce = (e["bounceoffset"], e["bouncefactor"], e["refrotz"], e["refroty"])
    if bounce != (0.0, f32(0.9), 0, 0):
        lines.append(f"    bounce {number(bounce[0])} {number(bounce[1])} {angle_text(bounce[2])} {angle_text(bounce[3])}")
    if e["group"]:
        lines.append(f"    group {e['group']}")
    lines.append("}")


def convert(data, placed):
    version, types, emitters = read_disc(data, placed)
    lines = ["PTL 22", "mode retail", ""]
    report, seen, kept = [], set(), []
    for t in types:
        if t["id"] in seen:
            report.append(f"{t['id']}: nome doppio, tolto (il gioco trova il primo)")
            continue
        seen.add(t["id"])
        kept.append(t)
        notes = []
        write_effect(lines, t, notes)
        lines.append("")
        report += [f"{t['id']}: {n}" for n in notes]
    for i, e in enumerate(emitters):
        write_emitter(lines, i, e)
        lines.append("")
    return "\n".join(lines).rstrip("\n") + "\n", report, version, kept, emitters


# ---------------------------------------------------------------------------------------------------------------
# Reading PTL 22 back (a minimal NuCorePC reader) and rebuilding the game's fields

def tokens(line):
    out, word, quoted, i = [], "", False, 0
    while i < len(line):
        c = line[i]
        if quoted:
            if c == '"':
                quoted = False
                out.append(word)
                word = ""
            else:
                word += c
        elif c == '"':
            quoted = True
        elif c == ";":
            break
        elif c.isspace():
            if word:
                out.append(word)
                word = ""
        else:
            word += c
        i += 1
    if quoted:
        raise ValueError("unclosed quote")
    if word:
        out.append(word)
    return out


def parse_blocks(text):
    lines = [(n + 1, tokens(l)) for n, l in enumerate(text.splitlines())]
    lines = [(n, w) for n, w in lines if w]
    if not lines or lines[0][1] != ["PTL", "22"]:
        raise ValueError("first line must be 'PTL 22'")
    pos = 1

    def block():
        nonlocal pos
        items = []
        while pos < len(lines):
            n, w = lines[pos]
            pos += 1
            if w == ["}"]:
                return items
            if w[-1] == "{":
                items.append((n, w[:-1], block()))
            else:
                items.append((n, w, None))
        return items

    items = block()
    return items


def fl(word):
    return text_value(word)


def rebuild(text):
    """The game's fields from PTL 22 text, as the loader fills them (spec section 8)."""
    types, emitters = [], []
    for n, w, body in parse_blocks(text):
        if w[0] == "mode":
            if w[1:] != ["retail"]:
                raise ValueError(f"line {n}: mode")
        elif w[0] == "effect":
            types.append(rebuild_effect(words_of(body)["name"][0], body))
        elif w[0] == "emitter":
            emitters.append(rebuild_emitter(body))
        else:
            raise ValueError(f"line {n}: unknown word {w[0]}")
    return types, emitters


def words_of(body):
    out = {}
    for n, w, sub in body:
        if w[0] in out and w[0] != "sound":
            raise ValueError(f"line {n}: {w[0]} repeated")
        if w[0] == "sound":
            out.setdefault("sound", []).append(w[1:])
        else:
            out[w[0]] = sub if sub is not None else w[1:]
    return out


def rebuild_effect(name, body):
    w = words_of(body)
    w.pop("name")
    t = {"id": name, "etime": fl(w["life"][0])}
    rate = fl(w["rate"][0])
    t["generate"] = 0 if rate == 0 else int(round(rate / 60.0)) if rate >= 60.0 else -int(round(60.0 / rate))
    cyc = [fl(x) for x in w.get("cycle", ["0.0166667", "0"])]
    t["ival_on"], t["ival_off"] = to_frames(cyc[0]), to_frames(cyc[1])
    t["ival_on_ran"], t["ival_off_ran"] = (to_frames(cyc[2]), to_frames(cyc[3])) if len(cyc) == 4 else (0, 0)
    t["debnum"] = int(w["max"][0]) if "max" in w else total_particles(
        t["etime"], t["generate"], t["ival_on"], t["ival_on_ran"], t["ival_off"])
    t["cuton"], t["cutoff"] = (fl(x) for x in w.get("emit_range", ["0", "25"]))
    t["drawcutoff"] = fl(w.get("draw_range", ["0"])[0])
    shape = w["shape"][0]
    t["gensort"] = GENSORT_OF[shape]
    zero3 = [0.0, 0.0, 0.0]
    ve, vr, vs, vsr = list(zero3), list(zero3), list(zero3), list(zero3)

    def box(word, var, scale):
        if word in w:
            vals = [float(x) for x in w[word]]
            for a in range(3):
                var[a] = f32(-vals[a])
                scale[a] = ranscale_of(vals[a], vals[3 + a])

    if shape in ("box", "bounce_floor", "bounce_wall"):
        box("start", vs, vsr)
    if shape in ("box", "bounce_floor", "bounce_wall", "ellipsoid"):
        box("velocity", ve, vr)
    if shape == "ellipsoid":
        vs = [fl(x) for x in w["axes"]]
    if shape in ("radial", "rotor"):
        vs[0] = fl(w["radius"][0])
        vs[2] = to_binary_angle(float(w.get("tilt", ["0"])[0]))
        vs[1] = to_binary_angle(float(w.get("turn", ["0"])[0]))
        if shape == "radial":
            for word, axis in (("tilt_spread", 2), ("turn_spread", 1)):
                if word in w:
                    lo, hi = (float(x) * TURN for x in w[word])
                    ve[axis], vr[axis] = f32(-f32(lo)), ranscale_of(lo, hi)
        else:
            for word, axis in (("tilt_step", 2), ("turn_step", 1)):
                ve[axis] = to_binary_angle(float(w.get(word, ["0"])[0]))
        if "speed" in w:
            lo, hi = (float(x) for x in w["speed"])
            ve[0], vr[0] = f32(-lo), ranscale_of(lo, hi)
    t["variable_emit"], t["variable_emit_ranscale"] = tuple(ve), tuple(vr)
    t["variable_start"], t["variable_start_ranscale"] = tuple(vs), tuple(vsr)
    t["emitmag"] = fl(w.get("push", ["0"])[0])
    t["grav"] = f32(fl(w.get("gravity", ["0"])[0]) * 0.5)
    rect = [f32(fl(x) + UV_BIAS) for x in w["rect"]]
    t["u1"], t["v1"], t["u2"], t["v2"] = rect
    t["mat"] = MATERIAL_OF[(w["blend"][0], w.get("depth_test", ["on"])[0], w.get("depth_write", ["off"])[0],
                            w.get("filter", ["linear"])[0])]
    jx = w.get("wobble_x", ["0", "0"])
    jy = w.get("wobble_y", ["0", "0"])
    t["jibxfreq"], t["jibxamp"] = fl(jx[0]), to_gs_x(float(jx[1]))
    t["jibyfreq"], t["jibyamp"] = fl(jy[0]), to_gs_y(float(jy[1]))
    for curve in CURVES:
        keys = []
        for n, kw, _ in w.get(curve, [(0, ["key", "0", "0"], None)]):
            tt = fl(kw[1])
            rest = [float(x) for x in kw[2:]]
            if curve in ("colour", "alpha"):
                rest = [f32(fl(x) * 128.0) for x in kw[2:]]
            elif curve == "width":
                rest = [to_gs_x(rest[0])]
            elif curve == "height":
                rest = [to_gs_y(rest[0])]
            else:
                rest = [to_binary_angle(rest[0])]
            keys.append((tt,) + tuple(rest))
        t["curve_" + curve] = keys
    t["numspheres"] = int(w["spheres"][0]) if "spheres" in w else 0
    t["sphere_keys"] = [tuple(fl(x) for x in kw[1:]) for _, kw, _ in w.get("sphere_radius", [])]
    t["sounds"] = []
    for s in w.get("sound", []):
        stype = SOUND_TYPE_OF[s[1]]
        t["sounds"].append((int(s[0]), stype, to_frames(fl(s[2])) if len(s) > 2 else 0))
    return t


def rebuild_emitter(body):
    w = words_of(body)
    e = {"name": w["effect"][0], "pos": tuple(fl(x) for x in w["pos"])}

    def binary(word):
        return int(round(float(word) * TURN))

    aim = w.get("aim", ["0", "0"])
    e["emitrotz"], e["emitroty"] = binary(aim[0]), binary(aim[1])
    orient = w.get("orient", ["0", "0"])
    e["rotz"], e["roty"] = binary(orient[0]), binary(orient[1])
    e["offset"] = to_frames(fl(w.get("delay", ["0"])[0]))
    if "switch" in w:
        e["switchtype"], e["switchid"] = 1, int(w["switch"][0])
    else:
        e["switchtype"], e["switchid"] = 0, -1
    b = w.get("bounce", ["0", "0.9", "0", "0"])
    e["bounceoffset"], e["bouncefactor"] = fl(b[0]), fl(b[1])
    e["refrotz"], e["refroty"] = binary(b[2]), binary(b[3])
    e["group"] = int(w.get("group", ["0"])[0])
    return e


def check(disc_types, disc_emitters, text):
    """Differences between the disc and what the loader rebuilds from the text; [] when identical."""
    types, emitters = rebuild(text)
    diffs = []
    if len(types) != len(disc_types):
        return [f"{len(types)} effects, disc {len(disc_types)}"]
    for d, t in zip(disc_types, types):
        name = d["id"]

        def same(key, a, b):
            if isinstance(a, (tuple, list)):
                ok = len(a) == len(b) and all(same(None, x, y) for x, y in zip(a, b))
            elif isinstance(a, float) or isinstance(b, float):
                ok = bits(f32(a)) == bits(f32(b))
            else:
                ok = a == b
            if not ok and key:
                diffs.append(f"{name}: {key} {a!r} != {b!r}")
            return ok

        same("id", d["id"], t["id"])
        same("generate", 1 if d["generate"] == -1 else d["generate"], 1 if t["generate"] == -1 else t["generate"])
        same("debnum (game)", effective_max(d), t["debnum"])
        for key in ("ival_on", "ival_off", "ival_on_ran", "ival_off_ran", "gensort", "mat",
                    "cuton", "cutoff", "drawcutoff", "emitmag", "grav", "etime", "jibxfreq", "jibxamp",
                    "jibyfreq", "jibyamp", "u1", "v1", "u2", "v2", "numspheres"):
            same(key, d[key], t[key])
        used = {0: ("s", "sr", "e", "er"), 9: ("s", "sr", "e", "er"), 10: ("s", "sr", "e", "er"),
                8: ("s", "e", "er"), 6: ("s", "e", "er"), 7: ("s", "e", "er0")}[d["gensort"]]
        if "s" in used:
            same("variable_start", d["variable_start"], t["variable_start"])
        if "sr" in used:
            same("variable_start_ranscale", d["variable_start_ranscale"], t["variable_start_ranscale"])
        if "e" in used:
            same("variable_emit", d["variable_emit"], t["variable_emit"])
        if "er" in used:
            same("variable_emit_ranscale", d["variable_emit_ranscale"], t["variable_emit_ranscale"])
        if "er0" in used:
            same("variable_emit_ranscale.x", d["variable_emit_ranscale"][0], t["variable_emit_ranscale"][0])
        for curve in CURVES:
            slots = retail_slots(d, curve)
            keys = t["curve_" + curve]
            for i in range(64):
                tt = sample_time(i)
                a = observe(curve, retail_values(slots, tt))
                b = observe(curve, spec_values(keys, tt))
                if a != b:
                    diffs.append(f"{name}: {curve} sample {i} {a} != {b}")
                    break
        if d["numspheres"]:
            keys = list(t["sphere_keys"])
            if len(keys) > 8:
                diffs.append(f"{name}: more than 8 sphere keys")
            slots = keys + [keys[-1]] * (8 - len(keys))
            for i in range(257):
                tt = f32(i / 256.0)
                if retail_values(d["sphereslot"] + [(0.0, 0.0)], tt) != retail_values(slots + [(0.0, 0.0)], tt):
                    diffs.append(f"{name}: sphere radius differs at {tt}")
                    break
        disc_sounds = [(s, ty, de if ty in (3, 4) else 0) for s, ty, de in d["sounds"] if s != -1]
        same("sounds", disc_sounds, t["sounds"])
    if len(emitters) != len(disc_emitters):
        diffs.append(f"{len(emitters)} emitters, disc {len(disc_emitters)}")
    for i, (d, e) in enumerate(zip(disc_emitters, emitters)):
        for key in ("name", "pos", "rotz", "roty", "emitrotz", "emitroty", "offset", "switchtype", "switchid",
                    "refrotz", "refroty", "bounceoffset", "bouncefactor", "group"):
            a, b = d[key], e[key]
            if isinstance(a, tuple):
                ok = all(bits(f32(x)) == bits(f32(y)) for x, y in zip(a, b))
            elif isinstance(a, float):
                ok = bits(f32(a)) == bits(f32(b))
            else:
                ok = a == b
            if not ok:
                diffs.append(f"emitter {i}: {key} {a!r} != {b!r}")
    return diffs


# ---------------------------------------------------------------------------------------------------------------

def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("disc", type=Path)
    ap.add_argument("out", type=Path)
    ap.add_argument("--check", action="store_true", help="read every file back and compare it with the disc")
    args = ap.parse_args(argv)
    files = sorted(p for p in args.disc.rglob("*") if p.suffix.upper() in (".PTL", ".CPT") and p.is_file()
                   and not p.stem.upper().endswith("_PC"))
    failed = 0
    for src in files:
        rel = src.relative_to(args.disc)
        placed = src.suffix.upper() == ".PTL" and src.stem.upper() != "GENERAL"
        try:
            data, canon = canonical(rel.as_posix(), src.read_bytes())
            text, report, version, kept, emitters = convert(data, placed)
            if canon:
                report.insert(0, "letto nella forma canonica (revisione predefinita), come lo legge il gioco")
        except (ValueError, struct.error) as err:
            print(f"{rel}: ERRORE {err}")
            failed += 1
            continue
        dst = args.out / rel.parent / f"{src.stem}_PC{src.suffix}"
        dst.parent.mkdir(parents=True, exist_ok=True)
        dst.write_text(text, encoding="utf-8", newline="\n")
        status = ""
        if args.check:
            diffs = check(kept, emitters, text)
            status = " identico" if not diffs else f" {len(diffs)} DIFFERENZE"
            for d in diffs[:20]:
                print(f"  {rel}: {d}")
            failed += bool(diffs)
        print(f"{rel} (v{version}): {len(kept)} effetti, {len(emitters)} emettitori{status}")
        for line in report:
            print(f"  {line}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
