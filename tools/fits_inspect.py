#!/usr/bin/env python3
"""
BLastro FITS Inspection Tool

Inspects FITS headers and computes per-channel pixel statistics (min, percentiles,
median, max, negative/zero/NaN counts) for grayscale and RGB FITS files using only
the Python standard library.

Usage:
    python3 tools/fits_inspect.py [--headers] [--stats] [--stride N] <file.fits> [...]
"""

import argparse
import math
import struct
import sys


def parse_fits_header(f):
    """Read primary FITS header cards and return (cards, keywords_dict)."""
    cards = []
    keywords = {}
    while True:
        block = f.read(2880)
        if not block:
            break
        done = False
        for i in range(0, len(block), 80):
            card = block[i:i + 80].decode("ascii", errors="replace").rstrip()
            if card.strip() == "END":
                done = True
                break
            if card.strip():
                cards.append(card)
                if "=" in card and not card.startswith(("COMMENT", "HISTORY")):
                    key, rest = card.split("=", 1)
                    key = key.strip()
                    val = rest.split("/", 1)[0].strip()
                    keywords[key] = val
        if done:
            break
    return cards, keywords


def read_plane_stats(f, width, height, bitpix, bzero, bscale, stride):
    """Compute sampled statistics for a single 2D FITS image plane."""
    total_pixels = width * height
    fmt_map = {
        -32: ("f", 4),
        -64: ("d", 8),
        16: ("h", 2),
        32: ("i", 4),
        8: ("B", 1),
    }
    if bitpix not in fmt_map:
        raise ValueError(f"Unsupported BITPIX={bitpix}")
    type_char, elem_size = fmt_map[bitpix]

    vals = []
    nan_count = 0
    neg_count = 0
    zero_count = 0
    sampled = 0

    chunk_px = 1_000_000
    remaining = total_pixels
    offset = 0
    while remaining > 0:
        n = min(remaining, chunk_px)
        raw = f.read(n * elem_size)
        if len(raw) < n * elem_size:
            break
        arr = struct.unpack(">" + type_char * n, raw)
        start = (stride - (offset % stride)) % stride
        for v in arr[start::stride]:
            if bitpix > 0:
                v = v * bscale + bzero
            sampled += 1
            if not math.isfinite(v):
                nan_count += 1
            else:
                if v < 0.0:
                    neg_count += 1
                elif v == 0.0:
                    zero_count += 1
                vals.append(v)
        offset += n
        remaining -= n

    vals.sort()
    valid_n = len(vals)
    if valid_n == 0:
        return {
            "sampled": sampled, "valid": 0, "nan": nan_count,
            "neg": neg_count, "zero": zero_count,
        }
    return {
        "sampled": sampled,
        "valid": valid_n,
        "nan": nan_count,
        "neg": neg_count,
        "zero": zero_count,
        "min": vals[0],
        "p01": vals[int(0.01 * (valid_n - 1))],
        "p05": vals[int(0.05 * (valid_n - 1))],
        "p50": vals[valid_n // 2],
        "p95": vals[int(0.95 * (valid_n - 1))],
        "p99": vals[int(0.99 * (valid_n - 1))],
        "max": vals[-1],
    }


def inspect_file(path, show_headers, show_stats, stride, header_filter):
    print(f"=== {path} ===")
    with open(path, "rb") as f:
        cards, kw = parse_fits_header(f)
        bitpix = int(kw.get("BITPIX", "-32"))
        naxis = int(kw.get("NAXIS", "0"))
        width = int(kw.get("NAXIS1", "0"))
        height = int(kw.get("NAXIS2", "0"))
        channels = int(kw.get("NAXIS3", "1")) if naxis >= 3 else 1
        bzero = float(kw.get("BZERO", "0.0"))
        bscale = float(kw.get("BSCALE", "1.0"))

        print(f"  Shape: {width}x{height}x{channels} (BITPIX={bitpix})")

        if show_headers:
            print("  Headers:")
            for card in cards:
                if not header_filter or any(card.startswith(p) for p in header_filter):
                    print(f"    {card}")

        if show_stats and width > 0 and height > 0:
            ch_names = ["R", "G", "B"] if channels == 3 else [f"C{i}" for i in range(channels)]
            if channels == 1:
                ch_names = ["Gray"]
            for ch in range(channels):
                s = read_plane_stats(f, width, height, bitpix, bzero, bscale, stride)
                if s["valid"] == 0:
                    print(f"  {ch_names[ch]}: no finite pixels (sampled={s['sampled']}, nan={s['nan']})")
                else:
                    print(
                        f"  {ch_names[ch]}: min={s['min']:.6f} p01={s['p01']:.6f} p05={s['p05']:.6f} "
                        f"p50={s['p50']:.6f} p95={s['p95']:.6f} p99={s['p99']:.6f} max={s['max']:.6f} "
                        f"(neg={s['neg']}/{s['sampled']}, zero={s['zero']}/{s['sampled']}, nan={s['nan']})"
                    )


def main():
    parser = argparse.ArgumentParser(description="Inspect FITS headers and per-channel pixel statistics.")
    parser.add_argument("files", nargs="+", help="FITS file paths to inspect")
    parser.add_argument("--headers", action="store_true", help="Print FITS header cards")
    parser.add_argument("--stats", action="store_true", help="Compute per-channel pixel statistics")
    parser.add_argument("--stride", type=int, default=100, help="Pixel sampling stride for stats (default: 100)")
    parser.add_argument("--filter", nargs="*", default=None, help="Optional FITS keyword prefixes to show with --headers")
    args = parser.parse_args()

    if not args.headers and not args.stats:
        args.stats = True

    for path in args.files:
        try:
            inspect_file(path, args.headers, args.stats, max(1, args.stride), args.filter)
        except Exception as e:
            print(f"ERROR inspecting {path}: {e}", file=sys.stderr)


if __name__ == "__main__":
    main()
