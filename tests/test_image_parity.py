import sys
import tempfile
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))
import image_parity  # noqa: E402
from title_frames import png_write  # noqa: E402

W, H = 48, 32


def picture() -> bytearray:
    """A reference with gradients, dark and saturated areas: where the eye and the channels disagree."""
    out = bytearray()
    for y in range(H):
        for x in range(W):
            out += bytes(((x * 5) % 256, (y * 7) % 256, (x * y) % 200 + 20))
    return out


def check(cap: bytes, **options) -> image_parity.Report:
    return image_parity.compare((W, H, bytes(picture())), (W, H, bytes(cap)), **options)


class Ciede2000Test(unittest.TestCase):
    def test_reference_pairs(self):
        # Sharma, Wu and Dalal's test data.
        pairs = [((50.0, 2.6772, -79.7751), (50.0, 0.0, -82.7485), 2.0425),
                 ((50.0, 0.0, 0.0), (50.0, -1.0, 2.0), 2.3669),
                 ((50.0, 2.49, -0.001), (50.0, -2.49, 0.0009), 7.1792),
                 ((50.0, 2.5, 0.0), (73.0, 25.0, -18.0), 27.1492),
                 ((60.2574, -34.0099, 36.2677), (60.4626, -34.1751, 39.4387), 1.2644),
                 ((2.0776, 0.0795, -1.1350), (0.9033, -0.0636, -0.5514), 0.9082)]
        for a, b, want in pairs:
            self.assertAlmostEqual(image_parity.ciede2000(a, b), want, places=4)


class ParityTest(unittest.TestCase):
    def test_identical_passes(self):
        r = check(picture())
        self.assertEqual(r.failures, [])
        self.assertEqual(r.peak, 0)

    def test_within_tolerance_passes(self):
        cap = picture()
        for k, i in enumerate(range(0, len(cap), 7)):
            cap[i] = max(0, min(255, cap[i] + (2 if k % 2 else -2)))  # noise of both signs: no mean shift
        self.assertEqual(check(cap).failures, [])

    def test_known_brighter_deviation(self):
        cap = picture()
        for i in (3 * (5 * W + 5), 3 * (20 * W + 30), 3 * (11 * W + 40) + 1):
            cap[i] = min(255, cap[i] + 5)
        cap[3 * (20 * W + 30) + 2] -= 1  # the rounding of another channel, within the tolerance
        self.assertEqual(check(cap, brighter=6).failures, [])
        failures = check(cap).failures
        self.assertTrue(any(f.startswith("channels") for f in failures), failures)

    def test_darker_is_never_known(self):
        cap = picture()
        cap[3 * (10 * W + 10)] -= 5
        failures = check(cap, brighter=6).failures
        self.assertTrue(any(f.startswith("channels") for f in failures), failures)

    def test_allow_mask(self):
        cap = picture()
        cap[3 * (10 * W + 10)] -= 9
        mask = bytearray(W * H * 3)
        mask[3 * (10 * W + 10)] = 255
        self.assertEqual(check(cap, allow=bytes(mask)).failures, [])

    # Positive controls: each must fail.
    def test_plus_one_everywhere_fails_the_mean(self):
        cap = bytes(min(255, v + 1) for v in picture())
        failures = check(cap).failures
        self.assertTrue(any(f.startswith("mean") for f in failures), failures)

    def test_moved_object_fails(self):
        ref = picture()
        cap = bytearray(ref)
        for y in range(H):
            cap[y * W * 3 + 3:(y + 1) * W * 3] = ref[y * W * 3:(y + 1) * W * 3 - 3]
        failures = check(cap).failures
        self.assertTrue(any(f.startswith("clusters") for f in failures), failures)

    def test_changed_texture_fails_clusters_and_eye(self):
        cap = picture()
        for y in range(8, 18):
            for x in range(10, 20):
                cap[3 * (y * W + x)] = min(255, cap[3 * (y * W + x)] + 6)
        failures = check(cap).failures
        self.assertTrue(any(f.startswith("clusters") for f in failures), failures)
        self.assertTrue(any(f.startswith("eye") for f in failures), failures)
        # +6 is within the known deviation's numbers: the eye still sees it.
        failures = check(cap, brighter=6).failures
        self.assertTrue(any(f.startswith("eye") for f in failures), failures)

    def test_known_deviation_over_a_surface(self):
        # +3 on every other pixel of a 12 x 20 surface: one large group past the tolerance, mean +0.23.
        cap = picture()
        for y in range(4, 16):
            for x in range(4, 24):
                if (x + y) % 2 == 0:
                    cap[3 * (y * W + x)] = min(255, cap[3 * (y * W + x)] + 3)
        self.assertEqual(check(cap, brighter=6).failures, [])
        failures = check(cap).failures
        self.assertTrue(any(f.startswith("mean") for f in failures), failures)
        self.assertTrue(any(f.startswith("clusters") for f in failures), failures)

    def test_plus_one_everywhere_fails_even_with_brighter(self):
        cap = bytes(min(255, v + 1) for v in picture())
        failures = check(cap, brighter=6).failures
        self.assertTrue(any(f.startswith("mean") for f in failures), failures)

    def test_darker_surface_fails_the_mean_even_with_brighter(self):
        cap = bytearray(max(0, v - 1) for v in picture())
        failures = check(cap, brighter=6).failures
        self.assertTrue(any(f.startswith("mean") for f in failures), failures)

    def test_main_writes_the_map(self):
        with tempfile.TemporaryDirectory() as tmp:
            a, b, m = Path(tmp, "a.png"), Path(tmp, "b.png"), Path(tmp, "m.png")
            a.write_bytes(png_write(W, H, bytes(picture())))
            cap = picture()
            cap[0] = min(255, cap[0] + 9)
            b.write_bytes(png_write(W, H, bytes(cap)))
            self.assertEqual(image_parity.main([str(a), str(b), "--map", str(m)]), 1)
            self.assertTrue(m.exists())
            self.assertEqual(image_parity.main([str(a), str(a)]), 0)


if __name__ == "__main__":
    unittest.main()
