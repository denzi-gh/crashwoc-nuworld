#!/usr/bin/env python3
"""Parity of a capture against its reference (docs/lgt-format.md, phase 2; docs/gsp-spec.md, section 9.3).

The PC render paths never imitate the PS2, so their pictures are compared with the legacy path's, same inputs, same
frame, same GPU, by these rules:

  channels   no channel off by more than --tolerance (2) out of 255, except:
               pixels on --allow (a mask: the edges of alpha-tested materials), and
               with --brighter N, pixels whose channels past the tolerance are all brighter than the reference, by
               at most N (the GS's truncations, which a PC path does not repeat, only ever make the reference
               darker; the other channels stay within the tolerance);
  mean       the mean signed error of each channel within --mean (0.1): nothing slightly off everywhere;
  clusters   no group of touching pixels past the tolerance larger than --cluster (8): no shape, object or texture
             wrong;
  eye        the colour difference as the eye sees it: CIEDE2000 between the two pictures after both are averaged
             over 3x3 pixels in CIELAB (the eye does not resolve a single pixel; S-CIELAB's idea): no pixel past
             --delta-e (2.0), no group of touching pixels past 1.0 larger than --cluster. The per-pixel CIEDE2000 is
             printed too.

With --brighter the known deviation counts as known everywhere: a large surface the PC path draws is brighter by a
level or two all over, so the mean may be brighter by up to --mean-brighter (0.25; the deviation reached +0.20 over
the 37 levels, a colour +1 everywhere is +1.0) and darker by --mean as ever, and the groups (past the tolerance, and
past 1.0 for the eye) only fail when they hold a pixel no rule explains. The eye's per-pixel limit stays.

Prints the measures and every rule that fails; exit 0 when all hold, 1 when one fails. --map writes the differences:
grey up to the tolerance, red past it, yellow where only the eye rule fails.

Standard library only.
"""
from __future__ import annotations

import argparse
import math
import sys
from dataclasses import dataclass, field
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from title_frames import png_read, png_write  # noqa: E402


def srgb_to_lab(r: int, g: int, b: int) -> tuple[float, float, float]:
    def linear(c: int) -> float:
        v = c / 255.0
        return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4

    lr, lg, lb = linear(r), linear(g), linear(b)
    x = (0.4124564 * lr + 0.3575761 * lg + 0.1804375 * lb) / 0.95047
    y = 0.2126729 * lr + 0.7151522 * lg + 0.0721750 * lb
    z = (0.0193339 * lr + 0.1191920 * lg + 0.9503041 * lb) / 1.08883

    def f(t: float) -> float:
        return t ** (1.0 / 3.0) if t > 216.0 / 24389.0 else (24389.0 / 27.0 * t + 16.0) / 116.0

    fx, fy, fz = f(x), f(y), f(z)
    return 116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz)


def ciede2000(lab1: tuple[float, float, float], lab2: tuple[float, float, float]) -> float:
    """CIEDE2000 (Sharma, Wu and Dalal's formulation), kL = kC = kH = 1."""
    l1, a1, b1 = lab1
    l2, a2, b2 = lab2
    c1, c2 = math.hypot(a1, b1), math.hypot(a2, b2)
    cm7 = ((c1 + c2) / 2.0) ** 7
    g = 0.5 * (1.0 - math.sqrt(cm7 / (cm7 + 25.0 ** 7)))
    a1p, a2p = (1.0 + g) * a1, (1.0 + g) * a2
    c1p, c2p = math.hypot(a1p, b1), math.hypot(a2p, b2)
    h1p = math.degrees(math.atan2(b1, a1p)) % 360.0 if c1p else 0.0
    h2p = math.degrees(math.atan2(b2, a2p)) % 360.0 if c2p else 0.0
    dl, dc = l2 - l1, c2p - c1p
    if c1p * c2p == 0.0:
        dh = 0.0
    else:
        dh = h2p - h1p
        if dh > 180.0:
            dh -= 360.0
        elif dh < -180.0:
            dh += 360.0
    dhh = 2.0 * math.sqrt(c1p * c2p) * math.sin(math.radians(dh / 2.0))
    lm, cm = (l1 + l2) / 2.0, (c1p + c2p) / 2.0
    if c1p * c2p == 0.0:
        hm = h1p + h2p
    elif abs(h1p - h2p) <= 180.0:
        hm = (h1p + h2p) / 2.0
    else:
        hm = (h1p + h2p + 360.0) / 2.0 if h1p + h2p < 360.0 else (h1p + h2p - 360.0) / 2.0
    t = (1.0 - 0.17 * math.cos(math.radians(hm - 30.0)) + 0.24 * math.cos(math.radians(2.0 * hm))
         + 0.32 * math.cos(math.radians(3.0 * hm + 6.0)) - 0.20 * math.cos(math.radians(4.0 * hm - 63.0)))
    dtheta = 30.0 * math.exp(-(((hm - 275.0) / 25.0) ** 2))
    cm7p = cm ** 7
    rc = 2.0 * math.sqrt(cm7p / (cm7p + 25.0 ** 7))
    sl = 1.0 + 0.015 * (lm - 50.0) ** 2 / math.sqrt(20.0 + (lm - 50.0) ** 2)
    sc = 1.0 + 0.045 * cm
    sh = 1.0 + 0.015 * cm * t
    rt = -math.sin(math.radians(2.0 * dtheta)) * rc
    return math.sqrt((dl / sl) ** 2 + (dc / sc) ** 2 + (dhh / sh) ** 2 + rt * (dc / sc) * (dhh / sh))


def groups(marked: set[int], width: int, height: int) -> list[set[int]]:
    """The groups of touching (8 neighbours) marked pixels."""
    seen: set[int] = set()
    out = []
    for start in marked:
        if start in seen:
            continue
        seen.add(start)
        stack, group = [start], {start}
        while stack:
            i = stack.pop()
            x, y = i % width, i // width
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    nx, ny = x + dx, y + dy
                    j = ny * width + nx
                    if 0 <= nx < width and 0 <= ny < height and j in marked and j not in seen:
                        seen.add(j)
                        group.add(j)
                        stack.append(j)
        out.append(group)
    return out


def clusters(marked: set[int], width: int, height: int) -> list[int]:
    """Sizes of the groups of touching (8 neighbours) marked pixels, largest first."""
    return sorted((len(g) for g in groups(marked, width, height)), reverse=True)


@dataclass
class Report:
    width: int = 0
    height: int = 0
    peak: int = 0
    mean: list[float] = field(default_factory=lambda: [0.0, 0.0, 0.0])
    past: int = 0              # pixels past the tolerance, all
    allowed: int = 0           # of those, on the mask or a known brighter deviation
    unexplained: int = 0       # of those, neither
    past_clusters: list[int] = field(default_factory=list)
    delta_e_peak: float = 0.0  # per pixel, for information
    delta_e_mean: float = 0.0
    eye_peak: float = 0.0      # spatial: the eye rule's
    eye_past: int = 0          # spatial pixels past --delta-e
    eye_clusters: list[int] = field(default_factory=list)  # groups of spatial pixels past 1.0
    failures: list[str] = field(default_factory=list)


def _lab_image(rgb: bytes, n: int, cache: dict) -> list[tuple[float, float, float]]:
    out = []
    for i in range(n):
        p = rgb[i * 3:i * 3 + 3]
        lab = cache.get(p)
        if lab is None:
            lab = cache[p] = srgb_to_lab(*p)
        out.append(lab)
    return out


def _mean3(lab: list[tuple[float, float, float]], w: int, h: int, x: int, y: int) -> tuple[float, float, float]:
    s0 = s1 = s2 = 0.0
    n = 0
    for yy in range(max(0, y - 1), min(h, y + 2)):
        for xx in range(max(0, x - 1), min(w, x + 2)):
            v = lab[yy * w + xx]
            s0 += v[0]
            s1 += v[1]
            s2 += v[2]
            n += 1
    return s0 / n, s1 / n, s2 / n


def compare(ref: tuple[int, int, bytes], cap: tuple[int, int, bytes], *, tolerance: int = 2, brighter: int = 0,
            allow: bytes | None = None, mean: float = 0.1, cluster: int = 8, delta_e: float = 2.0,
            diff_map: bytearray | None = None, mean_brighter: float = 0.25) -> Report:
    (w, h, a), (w2, h2, b) = ref, cap
    if (w, h) != (w2, h2):
        raise ValueError(f"sizes differ: {w}x{h} and {w2}x{h2}")
    r = Report(width=w, height=h)
    n = w * h
    sums = [0, 0, 0]
    past: set[int] = set()
    changed: list[int] = []
    cache: dict = {}
    lab_a, lab_b = _lab_image(a, n, cache), _lab_image(b, n, cache)
    total_e = 0.0
    for i in range(n):
        p = i * 3
        pa, pb = a[p:p + 3], b[p:p + 3]
        if pa == pb:
            continue
        changed.append(i)
        d = [pb[c] - pa[c] for c in range(3)]
        for c in range(3):
            sums[c] += d[c]
        worst = max(abs(v) for v in d)
        r.peak = max(r.peak, worst)
        de = ciede2000(lab_a[i], lab_b[i])
        total_e += de
        r.delta_e_peak = max(r.delta_e_peak, de)
        if worst > tolerance:
            past.add(i)
            on_mask = allow is not None and allow[p] > 127
            known = brighter > 0 and all(0 < v <= brighter for v in d if abs(v) > tolerance)
            if on_mask or known:
                r.allowed += 1
            else:
                r.unexplained += 1
    # The eye rule: both pictures averaged over 3x3 in CIELAB, wherever a pixel nearby differs.
    near: set[int] = set()
    for i in changed:
        x, y = i % w, i // w
        for yy in range(max(0, y - 1), min(h, y + 2)):
            for xx in range(max(0, x - 1), min(w, x + 2)):
                near.add(yy * w + xx)
    wrong = {i for i in past if not ((allow is not None and allow[i * 3] > 127) or
                                     (brighter > 0 and all(0 < b[i * 3 + c] - a[i * 3 + c] <= brighter
                                                           for c in range(3) if abs(b[i * 3 + c] - a[i * 3 + c])
                                                           > tolerance)))}
    eye: set[int] = set()
    eye_fail: set[int] = set()
    for i in near:
        x, y = i % w, i // w
        de = ciede2000(_mean3(lab_a, w, h, x, y), _mean3(lab_b, w, h, x, y))
        r.eye_peak = max(r.eye_peak, de)
        if de > delta_e:
            r.eye_past += 1
            eye_fail.add(i)
        if de > 1.0:
            eye.add(i)
    if diff_map is not None:
        for i in near:
            p = i * 3
            worst = max(abs(b[p + c] - a[p + c]) for c in range(3))
            shade = min(255, worst * 40)
            diff_map[p:p + 3] = (bytes((max(shade, 64), 0, 0)) if i in past
                                 else bytes((255, 255, 0)) if i in eye_fail else bytes((shade,) * 3))
    r.mean = [v / n for v in sums]
    r.past = len(past)
    r.past_clusters = clusters(past, w, h)
    r.delta_e_mean = total_e / n
    r.eye_clusters = clusters(eye, w, h)
    known = brighter > 0
    # With the known deviation, only groups holding (or touching) an unexplained pixel count.
    counted_past = clusters(wrong, w, h) if known else r.past_clusters
    counted_eye = r.eye_clusters
    if known:
        reach = {yy * w + xx for i in wrong for yy in range(max(0, i // w - 1), min(h, i // w + 2))
                 for xx in range(max(0, i % w - 1), min(w, i % w + 2))}
        counted_eye = sorted((len(g) for g in groups(eye, w, h) if g & reach), reverse=True)
    if r.unexplained:
        r.failures.append(f"channels: {r.unexplained} pixels past {tolerance}/255 that no rule explains")
    if any((m < -mean or m > mean_brighter) if known else (abs(m) > mean) for m in r.mean):
        limit = f"-{mean} / +{mean_brighter}" if known else f"{mean}"
        r.failures.append(f"mean: a channel's mean signed error is past {limit}")
    if counted_past and counted_past[0] > cluster:
        r.failures.append(f"clusters: {counted_past[0]} touching pixels past {tolerance}/255 (most {cluster})")
    if r.eye_past:
        r.failures.append(f"eye: {r.eye_past} pixels past deltaE2000 {delta_e} (3x3 in CIELAB)")
    if counted_eye and counted_eye[0] > cluster:
        r.failures.append(f"eye: {counted_eye[0]} touching pixels past deltaE2000 1.0 (3x3 in CIELAB, "
                          f"most {cluster})")
    return r


def describe(r: Report, tolerance: int) -> str:
    n = r.width * r.height
    return "\n".join([
        f"{r.width}x{r.height}: max {r.peak}/255, mean signed r {r.mean[0]:+.4f} g {r.mean[1]:+.4f} b {r.mean[2]:+.4f}",
        f"past {tolerance}/255: {r.past} pixels ({100.0 * r.past / n:.3f}%), {r.allowed} allowed, "
        f"{r.unexplained} unexplained; largest groups {r.past_clusters[:5]}",
        f"eye (deltaE2000 over 3x3 in CIELAB): max {r.eye_peak:.2f}, past the limit {r.eye_past}, "
        f"largest groups past 1.0 {r.eye_clusters[:5]}",
        f"deltaE2000 pixel by pixel, for information: max {r.delta_e_peak:.2f}, mean {r.delta_e_mean:.4f}",
    ])


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("reference", type=Path, help="the legacy path's capture")
    parser.add_argument("capture", type=Path, help="the PC path's capture of the same frame")
    parser.add_argument("--tolerance", type=int, default=2)
    parser.add_argument("--brighter", type=int, default=0, metavar="N",
                        help="allow pixels brighter on every channel by at most N (the GS's truncations)")
    parser.add_argument("--allow", type=Path, help="mask PNG, white where differences are allowed")
    parser.add_argument("--mean", type=float, default=0.1)
    parser.add_argument("--mean-brighter", type=float, default=0.25,
                        help="with --brighter: how much brighter the mean may be (the known deviation over a surface)")
    parser.add_argument("--cluster", type=int, default=8)
    parser.add_argument("--delta-e", type=float, default=2.0)
    parser.add_argument("--map", type=Path, help="write the differences there")
    args = parser.parse_args(argv)
    ref = png_read(args.reference.read_bytes())
    cap = png_read(args.capture.read_bytes())
    allow = png_read(args.allow.read_bytes())[2] if args.allow else None
    diff_map = bytearray(ref[0] * ref[1] * 3) if args.map else None
    r = compare(ref, cap, tolerance=args.tolerance, brighter=args.brighter, allow=allow, mean=args.mean,
                cluster=args.cluster, delta_e=args.delta_e, diff_map=diff_map, mean_brighter=args.mean_brighter)
    print(describe(r, args.tolerance))
    for failure in r.failures:
        print(f"FAIL {failure}")
    if args.map:
        args.map.write_bytes(png_write(ref[0], ref[1], bytes(diff_map)))
    print("PASS" if not r.failures else "FAILED")
    return 0 if not r.failures else 1


if __name__ == "__main__":
    sys.exit(main())
