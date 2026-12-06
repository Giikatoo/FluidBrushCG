import json
import subprocess
import sys
import unittest

from tools.quality_evaluation import affected_metrics, image_metrics, make_stroke, render


class QualityEvaluationTests(unittest.TestCase):
    def test_midpoint_is_closer_than_adaptive_euler_to_fine_step_reference(self):
        width, height = 32, 18
        stroke = make_stroke(6)
        reference = render(width, height, stroke, 0.025, "midpoint")
        midpoint = render(width, height, stroke, 0.1, "midpoint")
        euler = render(width, height, stroke, 0.1, "euler")

        midpoint_mse = image_metrics(midpoint, reference)["mse"]
        euler_mse = image_metrics(euler, reference)["mse"]
        self.assertLess(midpoint_mse, euler_mse)

    def test_affected_metrics_only_uses_selected_pixels(self):
        metrics = affected_metrics([0.0, 0.0, 0.0, 1.0, 1.0, 1.0],
                                   [1.0, 1.0, 1.0, 1.0, 1.0, 1.0],
                                   [True, False])
        self.assertEqual(metrics["mse"], 1.0)
        with self.assertRaises(ValueError):
            affected_metrics([0.0, 0.0, 0.0], [0.0, 0.0, 0.0], [False])

    def test_identical_image_has_json_safe_infinite_psnr(self):
        self.assertEqual(image_metrics([0.5], [0.5])["psnr_db"], "infinity")

    def test_radius_changes_brush_but_not_unstroked_texture(self):
        stroke = make_stroke(4)
        default = render(16, 9, stroke, 0.1, "midpoint", 0.07)
        wider = render(16, 9, stroke, 0.1, "midpoint", 0.12)
        self.assertNotEqual(default, wider)
        self.assertEqual(render(16, 9, [], 0.1, "midpoint", 0.07),
                         render(16, 9, [], 0.1, "midpoint", 0.12))

    def test_evaluator_accepts_app_maximum_brush_radius(self):
        result = subprocess.run(
            [sys.executable, "-m", "tools.quality_evaluation", "--width", "8",
             "--height", "8", "--segments", "1", "--brush-radius", "0.22"],
            check=True, capture_output=True, text=True,
        )
        self.assertEqual(json.loads(result.stdout)["settings"]["epsilon"], 0.22)


if __name__ == "__main__":
    unittest.main()
