---
type: tools
title: BLastro Developer & Diagnostic Tools
description: Reusable Python CLI utilities in tools/ for inspecting FITS files and downloading local Siril Gaia DR3 / SPCC catalog data.
tags: [tools, python, fits, diagnostics, cli, siril, catalogs, gaia, spcc]
resource: tools/
timestamp: 2026-12-15T20:15:00Z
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
./tools/download_siril_data.py --dest /mnt/raid/media/astro/SirilData --dry-run

# Download all datasets, decompress .dat.bz2 to .dat, and update BLastro preferences
./tools/download_siril_data.py --dest /mnt/raid/media/astro/SirilData --jobs 4 --write-config

# Download only the SPCC sensor/filter JSON database and astrometry catalog
./tools/download_siril_data.py --dest /mnt/raid/media/astro/SirilData --components spcc-database astrometry --write-config

# Keep .dat.bz2 archives compressed instead of extracting
./tools/download_siril_data.py --dest /mnt/raid/media/astro/SirilData --keep-compressed

# Only write catalog paths into ~/.config/BLastro/BLastro.conf without downloading
./tools/download_siril_data.py --dest /mnt/raid/media/astro/SirilData --write-config-only
```

---

## `tools/siril_catalog_inspect.py`

Inspects Siril HEALpixel binary catalog files (`.dat`) — printing header metadata, HEALPix level/chunk bounds, record size validation, total star count, and decoded sample star records (`astro` and `xpsamp` formats).

### Usage

```bash
./tools/siril_catalog_inspect.py /mnt/raid/media/astro/SirilData/spcc_catalog/siril_cat1_healpix8_xpsamp_0.dat --samples 5
```
