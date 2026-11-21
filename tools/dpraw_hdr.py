#!/usr/bin/env python3
"""Blend full-resolution A+B and A Bayer planes from one Dual Pixel RAW shot.

Inputs are undemosaiced 16-bit PGM (P5) planes with identical dimensions.
This uses the existing half-photodiode exposure difference, not dual analog ISO.
"""

import argparse
import array
import sys


def read_pgm(path):
    with open(path, "rb") as stream:
        tokens = []
        while len(tokens) < 4:
            line = stream.readline()
            if not line:
                raise ValueError(f"{path}: incomplete PGM header")
            tokens.extend(line.split(b"#", 1)[0].split())
        if tokens[0] != b"P5" or len(tokens) != 4:
            raise ValueError(f"{path}: expected binary 16-bit PGM (P5)")
        width, height, maximum = map(int, tokens[1:])
        if width < 1 or height < 1 or maximum != 65535:
            raise ValueError(f"{path}: invalid dimensions or max value")
        pixels = array.array("H")
        pixels.frombytes(stream.read())
        if len(pixels) != width * height:
            raise ValueError(f"{path}: pixel count differs from header")
        if sys.byteorder == "little":
            pixels.byteswap()  # PGM stores 16-bit samples in big-endian order.
        return width, height, pixels


def blend_pixel(combined, half, black, white, scale, knee):
    base = max(0, combined - black)
    alternate = max(0, half - black) * scale
    lower = white - knee
    if combined <= lower:
        return combined
    weight = min(1.0, max(0.0, (combined - lower) / knee))
    value = base * (1.0 - weight) + alternate * weight
    return max(0, min(65535, round(black + value)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("combined", help="undemosaiced A+B 16-bit PGM")
    parser.add_argument("half", help="undemosaiced A-only 16-bit PGM")
    parser.add_argument("output", help="output 16-bit PGM Bayer plane")
    parser.add_argument("--black", type=int, required=True, help="RAW black level")
    parser.add_argument("--white", type=int, required=True, help="A+B clipping level")
    parser.add_argument("--scale", type=float, default=2.0,
                        help="A-only to A+B linear scale, default 2")
    parser.add_argument("--knee", type=int, default=512,
                        help="blend width below clipping, default 512 codes")
    args = parser.parse_args()
    if not 0 <= args.black < args.white <= 65535 or args.knee < 1 or args.scale <= 0:
        parser.error("require 0 <= black < white <= 65535, knee > 0, scale > 0")
    width, height, combined = read_pgm(args.combined)
    half_width, half_height, half = read_pgm(args.half)
    if (width, height) != (half_width, half_height):
        parser.error("the two Bayer planes must have identical dimensions")
    output = array.array("H", (blend_pixel(c, h, args.black, args.white,
                                          args.scale, args.knee)
                               for c, h in zip(combined, half)))
    if sys.byteorder == "little":
        output.byteswap()
    with open(args.output, "wb") as stream:
        stream.write(f"P5\n{width} {height}\n65535\n".encode("ascii"))
        output.tofile(stream)


if __name__ == "__main__":
    main()
