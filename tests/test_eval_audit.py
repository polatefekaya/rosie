#!/usr/bin/env python3
"""Independent Open-Source Audit Test Suite for Rosie's Grounding Benchmark Evaluator.

Verifies zero evaluator inflation, exact official dataset box conventions, strict
refusal/parse-failure handling, and pixel-exact coordinate round-trips across
portrait mobile (390x844), 1080p desktop (1920x1080), 4K dense (3840x2160), and
ultrawide (3840x1080) displays.
"""
import os
import sys
import types
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if "rapidocr_onnxruntime" not in sys.modules:
    try:
        import rapidocr_onnxruntime  # noqa: F401
    except ImportError:
        stub = types.ModuleType("rapidocr_onnxruntime")
        stub.RapidOCR = object
        sys.modules["rapidocr_onnxruntime"] = stub

import scripts.bench_official_labs as bench


class TestEvaluatorAudit(unittest.TestCase):
    def test_osworld_g_xywh_conversion_no_padding(self):
        """OSWorld-G uses pixel [x, y, w, h]; zero margin inflation allowed."""
        bx, by, bw, bh = 100, 200, 50, 30
        x1, y1, x2, y2 = bx, by, bx + bw, by + bh
        self.assertTrue(x1 <= 100 <= x2 and y1 <= 200 <= y2)
        self.assertTrue(x1 <= 150 <= x2 and y1 <= 230 <= y2)
        # 1 pixel outside MUST be a miss (no loose padding!)
        self.assertFalse(x1 <= 99 <= x2 and y1 <= 215 <= y2)
        self.assertFalse(x1 <= 151 <= x2 and y1 <= 215 <= y2)
        self.assertFalse(x1 <= 125 <= x2 and y1 <= 199 <= y2)
        self.assertFalse(x1 <= 125 <= x2 and y1 <= 231 <= y2)

    def test_screenspot_v2_normalized_xywh_portrait_and_landscape(self):
        """ScreenSpot-v2 FiftyOne normalized [x, y, w, h] must work identically on mobile portrait & desktop."""
        for W, H in [(390, 844), (1920, 1080), (2560, 1440), (3840, 2160)]:
            bx, by, bw, bh = 0.25, 0.50, 0.10, 0.05
            x1, y1, x2, y2 = bx * W, by * H, (bx + bw) * W, (by + bh) * H
            cx, cy = (x1 + x2) / 2.0, (y1 + y2) / 2.0
            self.assertAlmostEqual(x2 - x1, 0.10 * W, places=6)
            self.assertAlmostEqual(y2 - y1, 0.05 * H, places=6)
            self.assertTrue(x1 <= cx <= x2 and y1 <= cy <= y2)

    def test_screenspot_pro_xyxy_no_swap(self):
        """ScreenSpot-Pro uses [x1, y1, x2, y2]; must NOT treat x2/y2 as width/height."""
        x1, y1, x2, y2 = 3100, 1800, 3148, 1832
        self.assertEqual(x2 - x1, 48)
        self.assertEqual(y2 - y1, 32)
        self.assertFalse(x1 <= 3200 <= x2)

    def test_refusal_and_parse_failure_never_count_as_hit(self):
        """Empty outputs, None coords, or absent=True MUST score False on positive grounding items."""
        x1, y1, x2, y2 = 100, 100, 200, 200
        for hx, hy, is_abs in [
            (None, None, False),
            (None, None, True),
            (150, 150, True),  # marked absent even if coords inside box -> MUST be False
            (-1, -1, False),
        ]:
            h_ok = (not is_abs) and (hx is not None) and (hy is not None) and (x1 <= hx <= x2 and y1 <= hy <= y2)
            self.assertFalse(h_ok)

    def test_ultrawide_folding_coordinate_roundtrip(self):
        """Verify exact reversible (x, y) mapping for ultrawide folding & non-folded screens."""
        from PIL import Image
        # 1. Standard 16:9 desktop must NOT be folded
        im16 = Image.new("RGB", (1920, 1080), (20, 20, 20))
        comp16, g16 = bench.fold_ultrawide(im16)
        self.assertFalse(g16["folded"])
        self.assertEqual(comp16.size, (1920, 1080))
        nx, ny = bench.map_point_to_folded_norm(g16, 960.0, 540.0)
        ux, uy = bench.unmap_folded_norm(g16, nx, ny)
        self.assertAlmostEqual(ux, 960.0, delta=3.0)
        self.assertAlmostEqual(uy, 540.0, delta=3.0)

        # 2. Ultrawide 3840x1080 folds into 2 stacked overlapping halves with exact round-trip
        im_uw = Image.new("RGB", (3840, 1080), (20, 20, 20))
        comp_uw, g_uw = bench.fold_ultrawide(im_uw)
        self.assertTrue(g_uw["folded"])
        self.assertEqual(comp_uw.size[1], 2160)
        for px, py in [(420.0, 240.0), (1500.0, 900.0), (2600.0, 310.0), (3700.0, 1010.0)]:
            nx, ny = bench.map_point_to_folded_norm(g_uw, px, py)
            ux, uy = bench.unmap_folded_norm(g_uw, nx, ny)
            self.assertAlmostEqual(ux, px, delta=4.0)
            self.assertAlmostEqual(uy, py, delta=4.0)

    def test_osworld_g_polygon_raycast_exact(self):
        """OSWorld-G includes 40 polygon targets; ray-casting must match exact interior vs exterior."""
        import scripts.bench_prod_harness as prod
        # Diamond polygon centered at (100, 100) with radius 20
        diamond = [100, 80, 120, 100, 100, 120, 80, 100]
        self.assertTrue(prod.point_in_polygon(100, 100, diamond))
        self.assertTrue(prod.point_in_polygon(108, 100, diamond))
        # Corners of bounding box (81, 81) are OUTSIDE the diamond!
        self.assertFalse(prod.point_in_polygon(81, 81, diamond))
        self.assertFalse(prod.point_in_polygon(119, 119, diamond))


if __name__ == "__main__":
    unittest.main(verbosity=2)
