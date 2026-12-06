"""Compare the C player with crashWoCEditor's Python evaluator on locally owned cuts.

    python tests/cut_nxg_pose_samples.py EDITOR_DIR CUT_DIR nuworld_test_gcutpc.exe

The default samples include the beginning, fractional frames, the middle and the end.
Use --step 0.5 to visit every half frame. Each converted scene is temporary.
"""
import argparse
import math
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def frames(duration, step):
    if step is not None:
        for i in range(math.ceil((duration - 1) / step)):
            yield 1 + i * step
        yield duration
        return
    yield from sorted({t for t in (1, 1.5, 7, 31.5, 32, 33, (1 + duration) / 2,
                                    duration - 0.5, duration, duration + 1) if 1 <= t <= duration + 1})


def matrix_values(matrix):
    return " ".join(f"{v:.9g}" for v in matrix)


def cast_samples(scene, doc, t, unf32):
    for i, ch in enumerate(doc["characters"] or []):
        body = ch["body"]
        values = scene.channel_values(body, t) if body is not None else {}
        matrix = scene.transform_matrix(body, t) if body is not None else list(map(unf32, ch["matrix"]))
        visible = int(bool(values.get("visible", ch["flags"] & 1)))
        animix = values.get("animix", ch["animix"])
        rate = values.get("animrate", unf32(ch["animrate"]))
        blend = values.get("blendframes", ch["blendframes"])
        weights = scene.channel_values(ch["face"], t) if ch["face"] is not None else {}
        yield (f"body {i} {t} {visible} {animix} {rate} {blend} {len(ch['joints'])} {len(weights)} "
               + matrix_values(matrix))
        for j, joint in enumerate(ch["joints"]):
            track = joint["transform"]
            if track is None:
                yield f"joint {i} {j} {t} -1"
            else:
                yield (f"joint {i} {j} {t} {doc['transforms'][track]['flags']} "
                       + matrix_values(scene.transform_matrix(track, t)))
        for weight, value in weights.items():
            yield f"weight {i} {weight} {t} {value}"
        for layer, transform in enumerate(ch.get("extra_faces", []), start=1):
            for weight, value in scene.channel_values(transform, t).items():
                yield f"face_layer {i} {layer} {weight} {t} {value}"


def locator_samples(scene, doc, t, unf32):
    for i, loc in enumerate((doc["locators"] or {}).get("locators", [])):
        base = list(map(unf32, loc["matrix"]))
        track = loc["transform"]
        values = {}
        matrix = base
        if track is not None:
            values = scene.channel_values(track, t)
            matrix = scene.transform_matrix(track, t)
            for axis in (12, 13, 14):
                matrix[axis] += base[axis]
        visible = int(bool(values.get("visible", loc["flags"] & 8)))
        value = values.get("value", unf32(loc["rate"]))
        yield f"locator {i} {t} {visible} {value} " + matrix_values(matrix)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("editor", "cuts", "player"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--step", type=float)
    args = parser.parse_args()
    if args.step is not None and (not math.isfinite(args.step) or args.step <= 0):
        parser.error("--step must be finite and positive")
    sys.path.insert(0, str(args.editor.resolve()))
    import csp_cut
    import csp_doc
    import csp_eval
    import cut_tool
    from csp_schema import unf32

    paths = [args.cuts] if args.cuts.is_file() else sorted(
        p for p in args.cuts.rglob("*") if p.suffix.lower() == ".cut" and not p.stem.lower().endswith("_nxg"))
    if not paths:
        parser.error("no .cut files found")
    with TemporaryDirectory() as tmp:
        root = Path(tmp)
        for path in paths:
            doc = csp_cut.from_cut(cut_tool.dump(path.read_bytes()))
            data = bytearray(csp_doc.to_bytes(doc))
            # The reference evaluator belongs to the separate editor; emit NXG CUT 1.0 here.
            data[:8] = b"CUT2\x01\x00\x00\x00"
            (root / "movie_NXG.CUT").write_bytes(data)
            scene = csp_eval.Scene(doc)
            with (root / "movie.SAMPLES").open("w", encoding="ascii") as samples:
                print("counts", len(doc["characters"] or []), len((doc["locators"] or {}).get("locators", [])),
                      file=samples)
                for t in frames(unf32(doc["meta"]["duration"]), args.step):
                    for sample in cast_samples(scene, doc, t, unf32):
                        print(sample, file=samples)
                    for sample in locator_samples(scene, doc, t, unf32):
                        print(sample, file=samples)
            print(path.name, flush=True)
            subprocess.run([str(args.player.resolve()), "--samples", tmp, "movie"], check=True)


if __name__ == "__main__":
    main()
