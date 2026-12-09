import importlib.util
from pathlib import Path
import unittest

from tools.quality_evaluation import make_stroke


PATH = (Path(__file__).resolve().parents[1] / "evaluation" / "2026-12-09" /
        "resampling_experiment.py")
SPEC = importlib.util.spec_from_file_location("resampling_experiment", PATH)
experiment = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(experiment)


class ResamplingExperimentTests(unittest.TestCase):
    def test_bilinear_interpolation_and_edge_clamping(self):
        image = [(0.0, 0.0, 0.0), (1.0, 1.0, 1.0),
                 (1.0, 1.0, 1.0), (0.0, 0.0, 0.0)]
        self.assertEqual(experiment.sample(image, 2, 2, 0.5, 0.5), (0.5, 0.5, 0.5))
        self.assertEqual(experiment.sample(image, 2, 2, -3, 0), image[0])

    def test_no_stroke_and_first_increment_match_single_sample(self):
        width, height = 8, 6
        image = [(x / width, y / height, 0.5)
                 for y in range(height) for x in range(width)]
        unchanged = experiment.render_from(image, width, height, [])
        for actual, expected in zip(unchanged, image):
            for value, reference in zip(actual, expected):
                self.assertAlmostEqual(value, reference)
        segment = make_stroke(4)[0]
        incremental = experiment.render_from(image, width, height, [segment])
        single = experiment.render_from(image, width, height, make_stroke(4)[:1])
        self.assertEqual(incremental, single)

    def test_constant_image_is_preserved_by_repeated_sampling(self):
        image = [(0.2, 0.4, 0.6)] * 48
        for segment in make_stroke(4):
            image = experiment.render_from(image, 8, 6, [segment])
        for pixel in image:
            for value, expected in zip(pixel, (0.2, 0.4, 0.6)):
                self.assertAlmostEqual(value, expected)


if __name__ == "__main__":
    unittest.main()
