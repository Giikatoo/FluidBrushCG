#!/usr/bin/env python3
"""Compare repeated bilinear resampling with one source sample after composition."""

import argparse
import json
import math
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.quality_evaluation import (  # noqa: E402
    ALPHA, EPSILON, distance_to_segment, image_metrics, make_stroke, marble,
    rd_segment, smoothstep,
)


def clamp(value, lower, upper):
    return max(lower, min(upper, value))


def sample(image, width, height, x, y):
    x = clamp(x, 0.0, width - 1.0)
    y = clamp(y, 0.0, height - 1.0)
    x0, y0 = int(x), int(y)
    x1, y1 = min(x0 + 1, width - 1), min(y0 + 1, height - 1)
    tx, ty = x - x0, y - y0
    return tuple(
        (1 - ty) * ((1 - tx) * image[y0 * width + x0][c] +
                    tx * image[y0 * width + x1][c]) +
        ty * ((1 - tx) * image[y1 * width + x0][c] +
              tx * image[y1 * width + x1][c])
        for c in range(3)
    )


def map_segment(point, segment, radius, alpha):
    a, b = segment
    distance = distance_to_segment(point, a, b)
    if distance >= 10 * radius:
        return point
    dx, dy = rd_segment(point, a, b, radius, alpha, "midpoint")
    weight = 1 - smoothstep(9 * radius, 10 * radius, distance)
    return point[0] + weight * dx, point[1] + weight * dy


def source_position(x, y, width, height, segments, radius, alpha):
    scale = 2.0 / min(width, height)
    point = ((x + 0.5 - width / 2) * scale, (y + 0.5 - height / 2) * scale)
    for segment in reversed(segments):
        point = map_segment(point, segment, radius, alpha)
        # Match the clamp-to-edge sampling used after each incremental pass.
        point = (
            clamp(point[0], (0.5 - width / 2) * scale,
                  (width - 0.5 - width / 2) * scale),
            clamp(point[1], (0.5 - height / 2) * scale,
                  (height - 0.5 - height / 2) * scale),
        )
    return point[0] / scale + width / 2 - 0.5, point[1] / scale + height / 2 - 0.5


def render_from(source, width, height, segments, radius=EPSILON, alpha=ALPHA):
    result = []
    for y in range(height):
        for x in range(width):
            sx, sy = source_position(x, y, width, height, segments, radius, alpha)
            result.append(sample(source, width, height, sx, sy))
    return result


def edge_energy(image, width, height):
    """Mean squared RGB difference between horizontal/vertical neighbors."""
    total = 0.0
    count = 0
    for y in range(height):
        for x in range(width):
            p = image[y * width + x]
            for nx, ny in ((x + 1, y), (x, y + 1)):
                if nx < width and ny < height:
                    q = image[ny * width + nx]
                    total += sum((a - b) ** 2 for a, b in zip(p, q))
                    count += 3
    return total / count


def srgb(value):
    value = clamp(value, 0.0, 1.0)
    encoded = 12.92 * value if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055
    return round(encoded * 255)


def save_image(image, width, height, path):
    from PIL import Image

    output = Image.new("RGB", (width, height))
    output.putdata([tuple(srgb(channel) for channel in pixel) for pixel in image])
    output.save(path)


def main():
    from PIL import Image, ImageDraw, ImageFont

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--width", type=int, default=128)
    parser.add_argument("--height", type=int, default=72)
    parser.add_argument("--segments", type=int, default=32)
    parser.add_argument("--radius", type=float, default=0.07)
    parser.add_argument("--output", type=Path, default=Path(__file__).resolve().parent)
    args = parser.parse_args()
    if min(args.width, args.height) < 2 or args.segments < 1:
        parser.error("width and height must be at least 2; segments must be positive")
    if not math.isfinite(args.radius) or not 0.02 <= args.radius <= 0.22:
        parser.error("radius must be between 0.02 and 0.22")

    args.output.mkdir(parents=True, exist_ok=True)
    source = [marble((x + 0.5) / args.width, (y + 0.5) / args.height)
              for y in range(args.height) for x in range(args.width)]
    segments = make_stroke(args.segments)
    checkpoints = sorted({1, max(1, args.segments // 4),
                          max(1, args.segments // 2), args.segments})
    current = source
    results = []
    for index, segment in enumerate(segments, 1):
        current = render_from(current, args.width, args.height, [segment], args.radius)
        if index not in checkpoints:
            continue
        reference = render_from(source, args.width, args.height, segments[:index], args.radius)
        metrics = image_metrics([c for pixel in current for c in pixel],
                                [c for pixel in reference for c in pixel])
        single_edge = edge_energy(reference, args.width, args.height)
        repeated_edge = edge_energy(current, args.width, args.height)
        result = {
            "segments": index,
            "psnr_db": metrics["psnr_db"],
            "mse_linear_rgb": metrics["mse"],
            "single_sample_edge_energy": single_edge,
            "repeated_edge_energy": repeated_edge,
            "repeated_vs_single_edge_energy_ratio": repeated_edge / single_edge,
        }
        results.append(result)
        print(json.dumps(result), flush=True)

    save_image(source, args.width, args.height, args.output / "source.png")
    save_image(reference, args.width, args.height, args.output / "single-sample.png")
    save_image(current, args.width, args.height, args.output / "repeated-resampling.png")
    difference = [tuple(min(1.0, abs(a - b) * 4) for a, b in zip(p, q))
                  for p, q in zip(reference, current)]
    save_image(difference, args.width, args.height, args.output / "difference-4x.png")

    upscale = 4
    comparison = Image.new("RGB", (args.width * upscale * 2, args.height * upscale + 70),
                           "white")
    for i, (filename, label) in enumerate((
        ("single-sample.png", "Single sample from original"),
        ("repeated-resampling.png", "Repeated bilinear resampling"),
    )):
        panel = Image.open(args.output / filename).resize(
            (args.width * upscale, args.height * upscale), Image.Resampling.NEAREST)
        comparison.paste(panel, (i * args.width * upscale, 50))
        ImageDraw.Draw(comparison).text((i * args.width * upscale + 8, 12), label,
                                        fill="black", font=ImageFont.load_default(size=20))
    comparison.save(args.output / "comparison.png")

    payload = {
        "settings": {
            "width": args.width, "height": args.height, "segments": args.segments,
            "radius": args.radius, "alpha": ALPHA, "integrator": "CPU float64 midpoint",
            "source": "procedural marble sampled once at pixel centers",
            "filter": "bilinear in linear RGB, clamp-to-edge",
            "repeated_storage": "float64; no intermediate 8-bit quantization",
            "single_sample_reference": "same discrete source raster and transforms",
            "note": "CPU controlled experiment, not app GPU performance or Clip Studio",
        },
        "results": results,
    }
    (args.output / "results.json").write_text(json.dumps(payload, indent=2) + "\n",
                                               encoding="utf-8")


if __name__ == "__main__":
    main()
