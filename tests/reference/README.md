# Test Reference Materials

This directory holds small, real-sky reference FITS crops used by local integration tests (e.g., `test_pcc` for real-sky `solve-field` platesolving + local Siril Gaia DR3 PCC/SPCC).

FITS files in this directory are gitignored (`*.fits` / `*.fit`) to keep repository history lightweight.

## Regenerating Reference Crops

```bash
./tools/fits_crop.py \
  /path/to/r_bkg_pp_2026-11-10_Sh2-190_Heart_Nebula_stacked.fit \
  tests/reference/sh2_190_osc_crop_1024.fits \
  --size 1024
```
