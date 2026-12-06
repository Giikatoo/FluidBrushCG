"""Make a nearest-neighbor enlarged comparison of two linear RGB PPM captures.

Requires Pillow. The third panel exaggerates absolute linear RGB error 8x.
"""

import argparse
from pathlib import Path

from PIL import Image


def srgb(value):
    value = min(1.0, max(0.0, value))
    encoded = 12.92 * value if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055
    return round(encoded * 255)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("midpoint", type=Path)
    parser.add_argument("euler", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()

    midpoint = Image.open(args.midpoint).convert("RGB")
    euler = Image.open(args.euler).convert("RGB")
    if midpoint.size != euler.size:
        parser.error("input image sizes must match")

    def convert(image):
        return Image.frombytes("RGB", image.size, bytes(srgb(v / 255) for v in image.tobytes()))

    differences = bytes(
        srgb(abs(a - b) * 8 / 255) for a, b in zip(midpoint.tobytes(), euler.tobytes())
    )
    diff = Image.frombytes("RGB", midpoint.size, differences)
    width, height = midpoint.size
    panel = Image.new("RGB", (width * 3, height))
    for index, image in enumerate((convert(midpoint), convert(euler), diff)):
        panel.paste(image, (width * index, 0))
    panel.resize((width * 24, height * 8), Image.Resampling.NEAREST).save(args.output)


if __name__ == "__main__":
    main()
