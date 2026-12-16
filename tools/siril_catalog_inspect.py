#!/usr/bin/env python3
"""
Inspect Siril HEALpixel binary catalog files (.dat) — header metadata,
index sanity, record size validation, and sample decoded star entries.

Supports both astrometric (type 1) and spectrophotometric xp_sampled (type 2)
Siril Gaia DR3 HEALPix catalogs.

Example:
  ./tools/siril_catalog_inspect.py /mnt/raid/media/astro/SirilData/spcc_catalog/siril_cat1_healpix8_xpsamp_0.dat --samples 5
"""

import argparse
import math
import os
import struct
import sys
from pathlib import Path

CAT_TYPES = {
    1: "astrometric (astro)",
    2: "spectrophotometric xp_sampled (xpsamp)",
    3: "spectrophotometric xp_continuous (xpcts)",
}

GAIA_VERSIONS = {
    0: "DR1",
    1: "DR2",
    2: "eDR3",
    3: "DR3",
    4: "DR4",
    5: "DR5",
}

RA_DEC_SCALE = 360.0 / 2147483647.0


def float16_to_float(bits: int) -> float:
    """Decode IEEE 754 binary16 (half-precision) uint16 to Python float."""
    sign = (bits >> 15) & 0x1
    exp = (bits >> 10) & 0x1F
    frac = bits & 0x3FF
    if exp == 0:
        val = math.ldexp(frac, -24)
    elif exp == 31:
        val = float("nan") if frac else float("inf")
    else:
        val = math.ldexp(1024 + frac, exp - 25)
    return -val if sign else val


def inspect_catalog(path: Path, num_samples: int = 3) -> int:
    if not path.exists():
        print(f"ERROR: File not found: {path}", file=sys.stderr)
        return 1

    file_size = path.stat().st_size
    if file_size < 128:
        print(f"ERROR: File too small ({file_size} bytes) to contain 128-byte header.", file=sys.stderr)
        return 1

    with path.open("rb") as f:
        hdr = f.read(128)
        title = hdr[:48].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
        gaia_ver, healpix_level, cat_type, chunked, chunk_level = struct.unpack("<BBBBB", hdr[48:53])
        chunk_idx, first_hpx, last_hpx = struct.unpack("<III", hdr[53:65])

        nside = 1 << healpix_level
        total_hpx = 12 * nside * nside
        if chunked:
            n_pixels = last_hpx - first_hpx + 1
        else:
            n_pixels = total_hpx

        index_bytes = n_pixels * 4
        data_offset = 128 + index_bytes
        if file_size < data_offset:
            print(f"ERROR: File truncated before end of index ({file_size} < {data_offset}).", file=sys.stderr)
            return 1

        # Read last uint32 in index for total star count
        f.seek(data_offset - 4)
        total_stars = struct.unpack("<I", f.read(4))[0]
        data_bytes = file_size - data_offset
        rec_size = (data_bytes / total_stars) if total_stars > 0 else 0.0

        print(f"=== {path.name} ===")
        print(f"  Title:         {title}")
        print(f"  Gaia Version:  {GAIA_VERSIONS.get(gaia_ver, str(gaia_ver))} ({gaia_ver})")
        print(f"  HEALPix Level: {healpix_level} (Nside={nside}, global pixels={total_hpx:,})")
        print(f"  Catalog Type:  {CAT_TYPES.get(cat_type, str(cat_type))} ({cat_type})")
        if chunked:
            print(f"  Chunking:      Level {chunk_level}, chunk={chunk_idx}, pixels=[{first_hpx:,}..{last_hpx:,}] ({n_pixels:,} pixels)")
        else:
            print(f"  Chunking:      Monolithic ({n_pixels:,} pixels)")
        print(f"  File Size:     {file_size:,} bytes (header=128, index={index_bytes:,}, data={data_bytes:,})")
        print(f"  Total Stars:   {total_stars:,}")
        print(f"  Record Size:   {rec_size:.4f} bytes/star")

        if num_samples > 0 and total_stars > 0 and rec_size == int(rec_size):
            rec_sz = int(rec_size)
            f.seek(data_offset)
            print(f"  First {min(num_samples, total_stars)} records:")
            for i in range(min(num_samples, total_stars)):
                raw = f.read(rec_sz)
                if cat_type == 2 and rec_sz == 701:
                    ra_s, dec_s, dra, ddec, gmag_s, fexpo = struct.unpack("<iihhhb", raw[:15])
                    flux_u16 = struct.unpack("<343H", raw[15:701])
                    scale = math.pow(10.0, -fexpo)
                    f_b = float16_to_float(flux_u16[57]) * scale   # 450 nm
                    f_g = float16_to_float(flux_u16[107]) * scale  # 550 nm
                    f_r = float16_to_float(flux_u16[157]) * scale  # 650 nm
                    print(
                        f"    [{i}] RA={ra_s * RA_DEC_SCALE:10.6f} deg, "
                        f"Dec={dec_s * RA_DEC_SCALE:+10.6f} deg, "
                        f"G={gmag_s / 1000.0:6.3f}, dRA={dra}, dDec={ddec}, "
                        f"fexpo={fexpo:+d}, F(450/550/650nm)=({f_b:.3e}, {f_g:.3e}, {f_r:.3e})"
                    )
                elif cat_type == 1 and rec_sz >= 14:
                    ra_s, dec_s, dra, ddec, gmag_s = struct.unpack("<iihhh", raw[:14])
                    extra = raw[14:]
                    extra_str = f", extra({len(extra)}B)={extra.hex()}" if extra else ""
                    print(
                        f"    [{i}] RA={ra_s * RA_DEC_SCALE:10.6f} deg, "
                        f"Dec={dec_s * RA_DEC_SCALE:+10.6f} deg, "
                        f"G={gmag_s / 1000.0:6.3f}, dRA={dra}, dDec={ddec}{extra_str}"
                    )
                else:
                    print(f"    [{i}] raw[:16]={raw[:16].hex()}")
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description="Inspect Siril HEALpixel binary catalog (.dat) files.")
    parser.add_argument("files", nargs="+", type=Path, help="Path(s) to Siril .dat catalog file(s).")
    parser.add_argument("--samples", type=int, default=3, help="Number of sample star records to decode (default: 3).")
    args = parser.parse_args()

    rc = 0
    for p in args.files:
        rc = inspect_catalog(p, num_samples=args.samples) or rc
    return rc


if __name__ == "__main__":
    sys.exit(main())
