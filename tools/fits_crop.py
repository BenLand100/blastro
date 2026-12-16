#!/usr/bin/env python3
"""Crop a 2D or 3D FITS image (standard Python stdlib, no astropy required).

Extracts a centered (or custom offset) rectangular crop from an uncompressed
2D (W x H) or 3D (W x H x C) FITS file, preserving all FITS header cards while
updating NAXIS1/NAXIS2 and shifting CRPIX1/CRPIX2 if WCS keywords are present.

Usage:
    ./tools/fits_crop.py input.fit output.fits --size 1024
    ./tools/fits_crop.py input.fit output.fits --width 1024 --height 1024 --x0 2500 --y0 1500
"""

import argparse
import os
import struct
import sys


BITPIX_BYTES = {8: 1, 16: 2, 32: 4, 64: 8, -32: 4, -64: 8}


def read_header_cards(f):
    cards = []
    while True:
        block = f.read(2880)
        if len(block) < 2880:
            raise ValueError("Unexpected EOF while reading FITS header")
        for i in range(0, 2880, 80):
            card = block[i:i + 80].decode("ascii", errors="replace")
            if card.startswith("END     ") or card.strip() == "END":
                return cards
            cards.append(card)


def parse_header_value(cards, key):
    prefix = f"{key:<8}="
    for card in cards:
        if card.startswith(prefix):
            val_part = card[9:].split("/", 1)[0].strip()
            return val_part
    return None


def format_numeric_card(key, value, comment=""):
    if isinstance(value, int):
        val_str = f"{value:>20d}"
    else:
        val_str = f"{value:>20.10g}"
    base = f"{key:<8}= {val_str}"
    if comment:
        base += f" / {comment}"
    return f"{base:<80}"[:80]


def update_cards(cards, new_w, new_h, x0, y0):
    updated = []
    for card in cards:
        key = card[:8].strip()
        if key == "NAXIS1":
            updated.append(format_numeric_card("NAXIS1", new_w, "length of data axis 1"))
        elif key == "NAXIS2":
            updated.append(format_numeric_card("NAXIS2", new_h, "length of data axis 2"))
        elif key == "CRPIX1":
            old_val = float(card[9:].split("/", 1)[0].strip())
            updated.append(format_numeric_card("CRPIX1", old_val - x0, "shifted by fits_crop"))
        elif key == "CRPIX2":
            old_val = float(card[9:].split("/", 1)[0].strip())
            updated.append(format_numeric_card("CRPIX2", old_val - y0, "shifted by fits_crop"))
        else:
            updated.append(card)
    return updated


def write_header(f, cards):
    raw = bytearray()
    for card in cards:
        raw.extend(f"{card:<80}"[:80].encode("ascii"))
    raw.extend(f"{'END':<80}".encode("ascii"))
    pad = (2880 - (len(raw) % 2880)) % 2880
    raw.extend(b" " * pad)
    f.write(raw)


def crop_fits(input_path, output_path, crop_w, crop_h, x0=None, y0=None):
    with open(input_path, "rb") as fin:
        cards = read_header_cards(fin)
        data_offset = fin.tell()

        bitpix = int(parse_header_value(cards, "BITPIX"))
        naxis = int(parse_header_value(cards, "NAXIS"))
        w = int(parse_header_value(cards, "NAXIS1"))
        h = int(parse_header_value(cards, "NAXIS2"))
        c = int(parse_header_value(cards, "NAXIS3")) if naxis >= 3 else 1

        if bitpix not in BITPIX_BYTES:
            raise ValueError(f"Unsupported BITPIX: {bitpix}")
        bps = BITPIX_BYTES[bitpix]

        crop_w = min(crop_w, w)
        crop_h = min(crop_h, h)
        if x0 is None:
            x0 = (w - crop_w) // 2
        if y0 is None:
            y0 = (h - crop_h) // 2
        x0 = max(0, min(x0, w - crop_w))
        y0 = max(0, min(y0, h - crop_h))

        out_cards = update_cards(cards, crop_w, crop_h, x0, y0)
        os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)

        plane_bytes = w * h * bps
        row_bytes = w * bps
        crop_row_bytes = crop_w * bps
        total_written = 0

        with open(output_path, "wb") as fout:
            write_header(fout, out_cards)
            for ch in range(c):
                plane_start = data_offset + ch * plane_bytes
                for row in range(y0, y0 + crop_h):
                    fin.seek(plane_start + row * row_bytes + x0 * bps)
                    buf = fin.read(crop_row_bytes)
                    if len(buf) != crop_row_bytes:
                        raise ValueError("Unexpected EOF while reading FITS pixel rows")
                    fout.write(buf)
                    total_written += len(buf)

            pad = (2880 - (total_written % 2880)) % 2880
            if pad:
                fout.write(b"\x00" * pad)

    print(
        f"Cropped {input_path} ({w}x{h}x{c}, BITPIX={bitpix}) -> "
        f"{output_path} ({crop_w}x{crop_h}x{c} @ [{x0},{y0}]) "
        f"({os.path.getsize(output_path) / (1024 * 1024):.2f} MB)"
    )


def main():
    parser = argparse.ArgumentParser(description="Crop a 2D/3D FITS image preserving metadata.")
    parser.add_argument("input", help="Input FITS file path")
    parser.add_argument("output", help="Output FITS file path")
    parser.add_argument("--size", type=int, default=1024, help="Square crop size (default: 1024)")
    parser.add_argument("--width", type=int, default=None, help="Crop width (overrides --size)")
    parser.add_argument("--height", type=int, default=None, help="Crop height (overrides --size)")
    parser.add_argument("--x0", type=int, default=None, help="Left pixel offset (default: centered)")
    parser.add_argument("--y0", type=int, default=None, help="Top/bottom pixel offset (default: centered)")
    args = parser.parse_args()

    crop_w = args.width if args.width is not None else args.size
    crop_h = args.height if args.height is not None else args.size
    crop_fits(args.input, args.output, crop_w, crop_h, args.x0, args.y0)


if __name__ == "__main__":
    main()
