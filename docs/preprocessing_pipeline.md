---
type: pipeline
title: Automated Preprocessing Pipeline
description: Staged execution rules, sensor gain matching, batch normalization, mutual stack alignment, and suffix auto-generation.
tags: [pipeline, preprocessing, batch, calibration, registration]
resource: algorithms/PreprocessingPipeline.cpp
timestamp: 2026-12-17T04:52:00Z
---

# Automated Preprocessing Pipeline (PPW)

This document covers the execution phases, frame matching, and batch alignment mechanisms in `PreprocessingPipeline`.

---

## 1. Staged Execution Architecture

The pipeline is split into two primary asynchronous execution phases to support user frame review:
1. **Stage 1 (`calibrate_register`)**:
   - Scans FITS (`.fits`, `.fit`, `.fts`) and monolithic XISF 1.0 (`.xisf`) headers via `ImageReader::readHeaderInfoAuto()` (fast header-only parsing that skips pixel payloads).
   - Groups calibration frames (bias, darks, flats) and light frames, recognizing pre-built masters (`Master Bias`, `Master Dark`, `Master Flat` in `IMAGETYP` or XISF `imageType`, as well as calibration frames with `STACKCNT > 1` or `master` in the filename such as Siril's `dark_master.fit` / `flat_master.fit`). Single-file pre-built masters are kept in individual groups (never merged across exposures) and loaded directly without re-stacking or re-calibrating.
   - Matches calibration frames to flat and light frames by image dimensions, binning, filter, sensor `GAIN` (falling back to a gain-agnostic match if no exact-gain master exists, e.g., PixInsight XISF masters that omit `GAIN`), and exposure time using two-tier dark selection: first picking the closest dark within `exp_tolerance` (supporting sub-second exposures), and otherwise—when `strict_dark` is disabled—falling back to the longest available dark `<= exposure + exp_tolerance`. Each Flat and Light calibration step logs its matched Dark, Bias, and Flat names/exposures.
   - Executes calibration (with dark-based hot/cold pixel **Cosmetic Correction** enabled by default for Lights via `cosmetic_correction`, `hot_sigma`, `cold_sigma`, using CFA stride-2 neighbor replacement when `debayer` or `cfa_drizzle` is active; disabled for short-exposure Flats), optional debayering (skipped automatically when **CFA Sparse Drizzle** is enabled, keeping raw calibrated CFA frames on disk and extracting an in-memory bilinear Green channel for artifact-free star detection), star detection (recording per-frame `starCount`, `fwhm`, `snr`, `skyBackground` median, and FITS `DATE-OBS` in `FrameMetadata`), and registration.
2. **User Frame Selection (Interactive Review)**:
   - Displays a sortable per-filter review table (`Use`, `Frame Name`, `Date/Time`, `Star Count`, `FWHM`, `SNR`, `Sky Bg`, `Flags`) paired with `StatsPlotWidget` (including `Sky Background` as a plottable/filterable metric). Metric sliders write non-destructively to `ImageBatch` metric filters while row checkboxes control manual inclusion; effective frame inclusion is their dynamic logical AND, and `StatsPlotWidget` distinguishes included (green filled), excluded-by-this-metric (red filled), and excluded-by-other (red unfilled) frames.
   - Computes **non-destructive** per-batch robust outlier flags (`Low Stars`, `High FWHM`, `Low SNR`, `High Sky`) via median/MAD and highlights flagged rows in amber with comparison tooltips without auto-deselecting them (only unregistered frames are auto-unchecked).
   - Supports keyboard-driven manual review: **Up/Down** moves selection, highlights the point in the plot, and blinks an open `BatchImageWidget` to that frame; **Space** toggles Keep/Reject; **Enter** or double-click opens/focuses the batch viewer at that frame.
3. **Stage 2 (`align_stack`)**:
   - Executes mutual alignment, batch background normalization (using 4-phase sub-channel CFA BGE when **CFA Sparse Drizzle** is enabled), single-pass warping (standard RGB/mono interpolation/drizzle or **CFA Sparse Drizzle** `cfa_drizzle=true` directly from raw Bayer frames into 6-plane RGB drizzled FITS), and final master stacking. `StackingAlgorithm::selectReferenceFrame()` anchors per-frame stacking normalization (`none`, `additive`, `additive_scaling`, `multiplicative`) and coalesced FITS metadata to the highest-SNR selected frame (tie-breaking on lower `skyBackground`, then lower `fwhm`, falling back to zero-offset registered frame or lowest `skyBackground`).

---

## 2. Optimized Mutual Stack Alignment

During batch alignment, frames across all batches are aligned to a single global reference batch (the batch with the highest SNR).

- **Matrix Composition**: For each frame, a combined transformation matrix is computed as:
  $$T_{\text{final}} = T_{\text{mutual}} \times T_{\text{local\_inv}} \times T_{\text{original}}$$
  where $T_{\text{local\_inv}}$ is the inverse transform of the batch's local best frame, and $T_{\text{mutual}}$ maps the local best frame to the global reference batch.
- **Single-Pass Warping**: Applies local frame registration and mutual batch-to-batch alignment in a single combined warping pass.

---

## 3. Batch Background Normalization

Background extraction is executed after registration is finalized. By using the combined affine transformations, sample grids defined on the reference frame are re-projected onto target frames using:
$$T_{\text{ref} \to \text{target}} = T_{\text{target}}^{-1} \times T_{\text{ref}}$$

---

## 4. Autocrop Postprocessing

When `autocrop` is enabled, Phase 4 computes the largest axis-aligned bounding rectangle (`ImageOperations::findLargestBoundingRectangle`) contained within the valid interior of every registered frame:

- **Source Dimension Preservation**: `AlignAlgorithm` records each frame's original un-upscaled `sourceWidth` and `sourceHeight` in `FrameMetadata`. `PreprocessingPipeline` passes these original dimensions (along with `drizzleScale` and the final post-reference `transform`) so upscaled outputs (`drizzleScale != 1.0`) crop all four borders accurately without reloading aligned FITS files from disk.
- **Interpolation Kernel Margins**: Interior source bounds match `Warping::warpGrayscale` / `Warping::warpDrizzleGrayscale` support radii (`bilinear`: `[0, N-1)`, `bicubic` / `drizzle`: `[1, N-2)`, `lanczos3`: `[2, N-3)`, `lanczos4`: `[3, N-4)`), with a small floating-point safety epsilon (`1e-5`) to prevent strict upper-bound NaN leaks.
- **Mutual vs. Per-Stack Cropping**: When `align_mutually` is enabled, a single common rectangle is computed across all batches and applied to every stacked master; otherwise each stack is cropped independently.

---

## 5. Persistent Stage Cache & Process Directory (`{workdir}/process`)

Intermediates and per-stage caches are stored inside the configurable **Process / Cache Directory** (default `{workdir}/process`, configured in **File -> Preferences**, `--process-dir`, or workflow JSON `"process_dir"`):
- `{workdir}` expands to the current working directory (where outputs go and relative paths resolve from). Omitting `{workdir}` resolves a relative subpath against `{workdir}` or uses an absolute path directly (e.g., `/mnt/nvme/blastro_cache`).
- Intermediates are **never** automatically deleted on application exit; clean them manually, via the **Clear Cache** button in PPW, or via `--clean-cache`.
- When **Use stage cache** (`use_cache=true`, default) is enabled, `StageCache` stores deterministic stage folders under `{processDir}/cache/` (`calib_*`, `debayer_*`, `stars_*`, `register_*`, `bge_*`, `align_*`) along with a `cache_manifest.json` containing the SHA-256 fingerprint of input file signatures (`path|size|mtime`) and stage parameters.
- Changing only downstream parameters (e.g., switching Alignment from Lanczos-3 to Drizzle `1.0×` or tweaking Stacking rejection) reuses all unchanged upstream stages (including cached star lists and registration transforms) without recomputing them.

---

## 6. Suffix Auto-generation for Output Naming

To prevent overwriting previous runs when re-executing pipelines or stacking passes, `PreprocessingPipeline` checks for naming collisions in the `WorkspaceRegistry` and automatically appends an increasing numeric suffix (e.g. `_1`, `_2`).
