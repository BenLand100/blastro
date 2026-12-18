---
type: tools
title: BLastro Developer & Diagnostic Tools
description: Reusable Python CLI utilities in tools/ for inspecting FITS files and downloading local Siril Gaia DR3 / SPCC catalog data.
tags: [tools, python, fits, diagnostics, cli, siril, catalogs, gaia, spcc]
resource: tools/
timestamp: 2026-12-16T19:00:00Z
---

# BLastro Developer & Diagnostic Tools

Reusable developer and diagnostic utilities live in [`tools/`](../tools/). Prefer adding or extending general-purpose tools here rather than running ad-hoc one-off inline Python scripts.

---

## `tools/fits_inspect.py`

Inspects FITS headers and computes sampled per-channel pixel statistics (`min`, `p01`, `p05`, `p50`/median, `p95`, `p99`, `max`, negative/zero/NaN counts) for grayscale and multi-plane RGB FITS files using only the Python standard library.

### Usage

```bash
# Per-channel pixel statistics (default stride=100)
./tools/fits_inspect.py /path/to/image.fits

# Print selected header keywords + full-resolution stats
./tools/fits_inspect.py --headers --filter NAXIS BITPIX IMAGETYP EXPTIME GAIN BAYERPAT --stats --stride 1 /path/to/image.fits
```

---

## `tools/fits_crop.py`

Extracts a centered (or custom-offset) rectangular crop from a 2D or 3D uncompressed FITS image using only the Python 3 standard library. Preserves all FITS header cards while updating `NAXIS1`/`NAXIS2` and shifting `CRPIX1`/`CRPIX2` if WCS keywords are present. Useful for creating small real-sky test fixtures from full-frame stacks.

### Usage

```bash
# Centered 1024x1024 crop
./tools/fits_crop.py /path/to/full_stack.fit tests/reference/sh2_190_osc_crop_1024.fits --size 1024

# Custom region
./tools/fits_crop.py input.fit output.fits --width 800 --height 600 --x0 2000 --y0 1500
```

---

## `tools/download_siril_data.py`

Downloads, verifies (MD5), and extracts the open-source **Siril Gaia DR3** HEALPix catalogs and **Siril SPCC sensor/filter JSON database** using only the Python 3 standard library. Supports resumable downloads, parallel workers, dry-run manifest inspection, and writing the resulting paths directly into BLastro's `QSettings` configuration (`~/.config/BLastro/BLastro.conf`).

### Datasets & Directory Layout

| Component (`--components`) | Subdirectory | Upstream Source |
| :--- | :--- | :--- |
| `astrometry` | `<dest>/astrometry/` | Zenodo record `14692304` (`siril_cat_healpix8_astro.dat.bz2`) |
| `spcc-catalog` | `<dest>/spcc_catalog/` | Zenodo record `14697692` (resolves latest, e.g. `14738271`; or `17988559` with `--spcc-uncompressed`) |
| `spcc-database` | `<dest>/spcc_database/` | GitLab `free-astro/siril-spcc-database` (`main` archive) |

### Usage

```bash
# Preview file counts and download sizes without downloading
./tools/download_siril_data.py --dest /path/to/SirilData --dry-run

# Download all datasets, decompress .dat.bz2 to .dat, and update BLastro preferences
./tools/download_siril_data.py --dest /path/to/SirilData --jobs 4 --write-config

# Download only the SPCC sensor/filter JSON database and astrometry catalog
./tools/download_siril_data.py --dest /path/to/SirilData --components spcc-database astrometry --write-config

# Keep .dat.bz2 archives compressed instead of extracting
./tools/download_siril_data.py --dest /path/to/SirilData --keep-compressed

# Only write catalog paths into ~/.config/BLastro/BLastro.conf (or a custom --config-file) without downloading
./tools/download_siril_data.py --dest /path/to/SirilData --write-config-only
./tools/download_siril_data.py --dest /path/to/SirilData --write-config-only --config-file /path/to/BLastro.conf
```

---

## `tools/siril_catalog_inspect.py`

Inspects Siril HEALpixel binary catalog files (`.dat`) — printing header metadata, HEALPix level/chunk bounds, record size validation, total star count, and decoded sample star records (`astro` and `xpsamp` formats).

### Usage

```bash
./tools/siril_catalog_inspect.py /path/to/SirilData/spcc_catalog/siril_cat1_healpix8_xpsamp_0.dat --samples 5
```

---

## `tools/siril_spcc_inspect.py`

Inspects a local **Siril SPCC equipment database** (`free-astro/siril-spcc-database`, produced by the Siril team, GPLv3) — summarizing available OSC/Mono sensors, filters, LPFs, and white-reference SEDs, listing curves by category, or searching by model/manufacturer with wavelength coverage, effective wavelength, peak value, quality marker, and data source.

### Usage

```bash
# Category summary
./tools/siril_spcc_inspect.py /path/to/SirilData/spcc_database --summary

# List all OSC sensors or search for a specific chip/filter
./tools/siril_spcc_inspect.py /path/to/SirilData/spcc_database --list osc_sensors
./tools/siril_spcc_inspect.py /path/to/SirilData/spcc_database --search IMX571
```
