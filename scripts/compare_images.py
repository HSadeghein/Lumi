"""Compares two PNGs pixel by pixel, for scripts/golden.ps1.

    python scripts/compare_images.py reference.png current.png
        [--tolerance 8] [--max-bad-percent 0.5]

A pixel is "bad" when any channel differs by more than --tolerance 8-bit
steps. Exits 0 when the bad pixels are at most --max-bad-percent of the
image, 1 otherwise, 2 when an image is missing or the sizes differ. Prints one
summary line, and on failure writes <current>.diff.png: bad pixels in red over
a dimmed copy of the current image.
"""

import argparse
import sys

from PIL import Image, ImageChops


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("reference")
    parser.add_argument("current")
    parser.add_argument("--tolerance", type=int, default=8)
    parser.add_argument("--max-bad-percent", type=float, default=0.5)
    args = parser.parse_args()

    try:
        reference = Image.open(args.reference).convert("RGB")
        current = Image.open(args.current).convert("RGB")
    except OSError as error:
        print(f"cannot open image: {error}")
        return 2
    if reference.size != current.size:
        print(f"size differs: {reference.size} vs {current.size}")
        return 2

    difference = ImageChops.difference(reference, current)
    # Per pixel, the largest channel difference.
    channels = difference.split()
    largest = ImageChops.lighter(ImageChops.lighter(channels[0], channels[1]), channels[2])
    histogram = largest.histogram()
    total = reference.size[0] * reference.size[1]
    bad = sum(histogram[args.tolerance + 1 :])
    worst = max((value for value, count in enumerate(histogram) if count), default=0)
    bad_percent = 100.0 * bad / total

    print(f"{bad_percent:.3f}% over tolerance, worst channel diff {worst}")
    if bad_percent <= args.max_bad_percent:
        return 0

    mask = largest.point(lambda value: 255 if value > args.tolerance else 0)
    dimmed = Image.blend(current, Image.new("RGB", current.size), 0.6)
    red = Image.new("RGB", current.size, (255, 0, 0))
    Image.composite(red, dimmed, mask).save(args.current[:-4] + ".diff.png")
    return 1


if __name__ == "__main__":
    sys.exit(main())
