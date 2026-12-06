#!/usr/bin/env python3
"""Compare CPU implementations of the shader's adaptive stroke integrators."""

import argparse
import json
import math
from pathlib import Path


EPSILON = 0.07
ALPHA = 0.1
MAX_STEPS = 1024


def marble(u, v):
    x, y = (u - 0.5) * 12.0, (v - 0.5) * 8.0
    warp = math.sin(x * 1.7 + math.sin(y * 1.3)) * 0.9
    warp += math.sin(y * 3.4 + x * 0.4) * 0.35
    vein = abs(math.sin((x + warp + math.sin(y * 1.7) * 0.65) * 2.3))
    band = smoothstep(0.72, 0.94, vein)
    base_field = 0.5 + 0.5 * math.sin(x * 0.8 + math.cos(y * 0.8) * 1.5)
    base_mix = smoothstep(0.15, 0.9, base_field)
    base = tuple(a * (1.0 - base_mix) + b * base_mix
                 for a, b in zip((0.035, 0.10, 0.17), (0.22, 0.43, 0.48)))
    return tuple(
        (base[i] * (1.0 - band * 0.82) + (0.78, 0.79, 0.69)[i] * band * 0.82)
        for i in range(3)
    )


def smoothstep(edge0, edge1, value):
    t = min(1.0, max(0.0, (value - edge0) / (edge1 - edge0)))
    return t * t * (3.0 - 2.0 * t)


def body_kernel_product(r, dx, epsilon):
    radius = math.hypot(*r)
    radius_squared = radius * radius
    regularized = math.sqrt(radius_squared + epsilon * epsilon)
    a = 1.0 - radius * (radius_squared + 2.0 * epsilon * epsilon) / regularized**3
    b = epsilon * epsilon / (max(radius, epsilon * 1e-6) * regularized**3)
    projection = r[0] * dx[0] + r[1] * dx[1]
    return (
        (a - 1.0) * dx[0] + b * r[0] * projection,
        (a - 1.0) * dx[1] + b * r[1] * projection,
    )


def rd_segment(point, a, b, epsilon, alpha, integrator):
    x = [b[0], b[1]]
    r = [point[0] - b[0], point[1] - b[1]]
    direction = [a[0] - b[0], a[1] - b[1]]
    remaining = math.hypot(*direction)
    if remaining <= 1e-8:
        return (0.0, 0.0)
    direction = [component / remaining for component in direction]

    for _ in range(MAX_STEPS):
        if remaining <= 1e-7:
            break
        step = min(remaining, alpha * max(epsilon, math.hypot(*r)))
        dx = [step * direction[0], step * direction[1]]
        if integrator == "midpoint":
            first = body_kernel_product(r, dx, epsilon)
            midpoint = [r[0] + 0.5 * first[0], r[1] + 0.5 * first[1]]
            dr = body_kernel_product(midpoint, dx, epsilon)
        else:
            dr = body_kernel_product(r, dx, epsilon)
        r[0] += dr[0]
        r[1] += dr[1]
        x[0] += dx[0]
        x[1] += dx[1]
        remaining = max(0.0, remaining - step)
    if remaining > 1e-7:
        raise RuntimeError("Reference integration exceeded the shader's step guard")
    return (x[0] + r[0] - point[0], x[1] + r[1] - point[1])


def distance_to_segment(point, a, b):
    ab = (b[0] - a[0], b[1] - a[1])
    length_squared = ab[0] * ab[0] + ab[1] * ab[1]
    t = 0.0
    if length_squared > 0.0:
        t = min(1.0, max(0.0, ((point[0] - a[0]) * ab[0] +
                               (point[1] - a[1]) * ab[1]) / length_squared))
    return math.hypot(point[0] - (a[0] + t * ab[0]),
                      point[1] - (a[1] + t * ab[1]))


def make_stroke(segment_count):
    segments = []
    for i in range(segment_count):
        t0, t1 = i / segment_count, (i + 1) / segment_count
        segments.append((
            (-0.75 + 1.5 * t0, 0.25 * math.sin(2.0 * math.pi * t0)),
            (-0.75 + 1.5 * t1, 0.25 * math.sin(2.0 * math.pi * t1)),
        ))
    return segments


def render(width, height, segments, alpha, integrator, epsilon=EPSILON,
           return_mask=False):
    scale = 2.0 / min(width, height)
    pixels = []
    affected = []
    for y in range(height):
        for x in range(width):
            point = [(x + 0.5 - width * 0.5) * scale,
                     (y + 0.5 - height * 0.5) * scale]
            is_affected = False
            for a, b in reversed(segments):
                distance = distance_to_segment(point, a, b)
                if distance < 10.0 * epsilon:
                    is_affected = True
                    displacement = rd_segment(point, a, b, epsilon, alpha, integrator)
                    mask = 1.0 - smoothstep(9.0 * epsilon, 10.0 * epsilon, distance)
                    point[0] += mask * displacement[0]
                    point[1] += mask * displacement[1]
            uv = (0.5 + point[0] / (scale * width),
                  0.5 + point[1] / (scale * height))
            pixels.extend(marble(min(1.0, max(0.0, uv[0])),
                                 min(1.0, max(0.0, uv[1]))))
            affected.append(is_affected)
    return (pixels, affected) if return_mask else pixels


def image_metrics(candidate, reference):
    if len(candidate) != len(reference) or not reference:
        raise ValueError("Images must have identical nonzero RGB data lengths")
    mse = sum((a - b) ** 2 for a, b in zip(candidate, reference)) / len(reference)
    psnr = "infinity" if mse == 0.0 else 10.0 * math.log10(1.0 / mse)
    mean_a = sum(candidate) / len(candidate)
    mean_b = sum(reference) / len(reference)
    variance_a = sum((value - mean_a) ** 2 for value in candidate) / len(candidate)
    variance_b = sum((value - mean_b) ** 2 for value in reference) / len(reference)
    covariance = sum((a - mean_a) * (b - mean_b)
                     for a, b in zip(candidate, reference)) / len(reference)
    c1, c2 = 0.01**2, 0.03**2
    ssim = ((2 * mean_a * mean_b + c1) * (2 * covariance + c2) /
            ((mean_a**2 + mean_b**2 + c1) * (variance_a + variance_b + c2)))
    return {"mse": mse, "psnr_db": psnr, "global_ssim": ssim}


def affected_metrics(candidate, reference, mask):
    if len(candidate) != len(reference) or len(candidate) != len(mask) * 3:
        raise ValueError("RGB images and affected-pixel mask dimensions must match")
    selected_candidate = []
    selected_reference = []
    for i, selected in enumerate(mask):
        if selected:
            selected_candidate.extend(candidate[3 * i:3 * i + 3])
            selected_reference.extend(reference[3 * i:3 * i + 3])
    if not selected_candidate:
        raise ValueError("No pixels were affected by the stroke")
    return image_metrics(selected_candidate, selected_reference)


def read_ppm(path):
    with Path(path).open("rb") as image:
        if image.readline().strip() != b"P6":
            raise ValueError("GPU capture must be a binary P6 PPM")
        dimensions = image.readline().split()
        if len(dimensions) != 2 or image.readline().strip() != b"255":
            raise ValueError("Unsupported PPM header")
        width, height = (int(value) for value in dimensions)
        pixels = image.read()
    if width <= 0 or height <= 0 or len(pixels) != width * height * 3:
        raise ValueError("PPM dimensions do not match its RGB payload")
    return width, height, [value / 255.0 for value in pixels]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--width", type=int, default=64)
    parser.add_argument("--height", type=int, default=36)
    parser.add_argument("--segments", type=int, default=8)
    parser.add_argument("--brush-radius", type=float, default=EPSILON)
    parser.add_argument("--reference-alpha", type=float, default=0.025)
    parser.add_argument("--gpu-capture", help="compare a captured P6 PPM canvas")
    args = parser.parse_args()
    if (min(args.width, args.height, args.segments) <= 0 or
            not math.isfinite(args.reference_alpha) or args.reference_alpha <= 0.0 or
            not math.isfinite(args.brush_radius) or not 0.02 <= args.brush_radius <= 0.22):
        parser.error("dimensions, segment count, and reference alpha must be positive; "
                     "brush radius must be between 0.02 and 0.22")

    stroke = make_stroke(args.segments)
    reference, affected = render(args.width, args.height, stroke, args.reference_alpha,
                                 "midpoint", args.brush_radius, return_mask=True)
    midpoint = render(args.width, args.height, stroke, ALPHA, "midpoint", args.brush_radius)
    results = {
        "settings": {
            "width": args.width,
            "height": args.height,
            "segments": args.segments,
            "epsilon": args.brush_radius,
            "alpha": ALPHA,
            "reference_alpha": args.reference_alpha,
            "reference": "CPU float64 adaptive midpoint, same kernel and mask",
            "metric_scope": (
                "CPU methods use float64; optional GPU metrics use the captured "
                "RGBA8 canvas converted to RGB"
            ),
            "affected_region": (
                "pixels whose CPU reference reverse path enters 10 brush radii of a segment"
            ),
            "affected_pixels": sum(affected),
        },
        "adaptive_midpoint": image_metrics(midpoint, reference),
        "adaptive_euler_baseline": image_metrics(
            render(args.width, args.height, stroke, ALPHA, "euler", args.brush_radius), reference
        ),
    }
    if args.gpu_capture:
        capture_width, capture_height, capture = read_ppm(args.gpu_capture)
        if (capture_width, capture_height) != (args.width, args.height):
            parser.error("GPU capture dimensions must match --width and --height")
        results["gpu_capture_vs_reference"] = image_metrics(capture, reference)
        results["gpu_capture_vs_reference_affected"] = affected_metrics(
            capture, reference, affected
        )
        results["gpu_capture_vs_cpu_midpoint"] = image_metrics(capture, midpoint)
    print(json.dumps(results, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
