# Test Reference Materials

This directory holds small, pre-cropped real-sky reference datasets (`1024x1024` centered, even-aligned for Bayer CFA phase preservation) used by local integration tests and the real-sky workflow configs in `tests/workflows/`:

- `sh2_190_osc_crop_1024.fits` — Stacked RGB crop used by `test_pcc` (`solve-field` + local Siril Gaia DR3 PCC/SPCC).
- `sh2_190_osc/` — 4 OSC raw RGGB lights + master dark + master flat (used by `tests/workflows/sh2_190_osc.json` and `sh2_190_osc_drizzle.json`).
- `sh2_261_mono/` — 3 Ha + 3 Oiii mono lights, 3 Ha + 3 Oiii flats, and cropped XISF master darks (`0.20s`, `0.80s`) (used by `tests/workflows/sh2_261_mono.json` and `sh2_261_mono_drizzle.json`).

Image and data files in this directory (`*.fits`, `*.fit`, `*.xisf`, `output/`) are gitignored to keep repository history lightweight.

## Regenerating Reference Crops

```bash
# Stacked OSC crop for test_pcc
./tools/fits_crop.py \
  /path/to/r_bkg_pp_2026-11-10_Sh2-190_Heart_Nebula_stacked.fit \
  tests/reference/sh2_190_osc_crop_1024.fits \
  --size 1024

# OSC raw subset (4 lights + master dark + master flat, 1024x1024 centered)
for i in 001 002 003 004; do
  ./tools/fits_crop.py "/path/to/Sh2-190/Light/2026-11-10_Sh2-190_Heart_Nebula_Light_${i}.fits" \
    "tests/reference/sh2_190_osc/Light/2026-11-10_Sh2-190_Heart_Nebula_Light_${i}.fits" --size 1024
done
./tools/fits_crop.py /path/to/Sh2-190/dark_master.fit tests/reference/sh2_190_osc/dark_master.fit --size 1024
./tools/fits_crop.py /path/to/Sh2-190/flat_master.fit tests/reference/sh2_190_osc/flat_master.fit --size 1024

# Mono subset (3 Ha + 3 Oiii lights and flats, 1024x1024 centered)
for filt in Ha Oiii; do
  for i in 001 002 003; do
    ./tools/fits_crop.py "/path/to/Sh2-261/Light/${filt}/2026-12-11_Sh2-261_Light_${filt}_${i}.fits" \
      "tests/reference/sh2_261_mono/Light/${filt}/2026-12-11_Sh2-261_Light_${filt}_${i}.fits" --size 1024
    ./tools/fits_crop.py "/path/to/Sh2-261/Flat/${filt}/2026-12-11_Sh2-261_Flat_${filt}_${i}.fits" \
      "tests/reference/sh2_261_mono/Flat/${filt}/2026-12-11_Sh2-261_Flat_${filt}_${i}.fits" --size 1024
  done
done
```
