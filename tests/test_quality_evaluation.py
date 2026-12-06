import unittest

from tools.quality_evaluation import image_metrics, make_stroke, render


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


if __name__ == "__main__":
    unittest.main()
