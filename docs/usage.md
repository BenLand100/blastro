---
type: guide
title: BLastro User Guide and Controls
description: Viewport navigation, batch shortcuts, image operations, stretching, background extraction, color calibration, platesolving, Preprocessing Wizard, project management, CLI flags, and PCL plugin setup.
tags: [usage, guide, ui, shortcuts, cli, plugins, workflows]
resource: ui/
timestamp: 2026-12-15T09:40:00Z
---

# BLastro User Guide

This guide documents BLastro's viewport controls, keyboard shortcuts, core processing workflows, command-line options, and third-party PixInsight PCL plugin setup.

---

## 1. Image View Navigation & Selection Controls

| Control | Action | Details |
| :--- | :--- | :--- |
| **Left Click / Middle Click + Drag** | **Pan Viewport** | Pans/scrolls the image inside the viewport. |
| **Scroll Wheel** | **Zoom In / Out** | Zooms centered directly under the mouse pointer. |
| **Shift + Left Click & Drag** | **Create Region Selection** | Draws a rectangular crop/selection area with a dark stencil overlay outside the selection. |
| **Shift + Hover / Drag Edges** | **Resize Selection** | Hovering near selection edges or corners with `Shift` held displays resize cursors. |
| **Escape** | **Clear Selection** | Dismisses any active region selection. |

### Raw OSC / CFA Viewport Preview

For single-channel grayscale images and batches (such as raw un-debayered OSC frames), the image window header bar includes a **CFA** dropdown menu for display-only color preview without mutating the underlying data:

- **Grayscale (Off)**: Standard monochrome display.
- **RGB per Pixel (CFA Mosaic)**: Displays each raw photosite in its native Red, Green, or Blue channel when viewed at 1:1 or zoomed in, and per-channel box-averaged color when zoomed out.
- **On-the-Fly Debayer (Bilinear)**: Performs fast, zero-allocation bilinear demosaicing directly during viewport rendering.
- **Bayer Pattern**: Defaults to **Auto** (reads `BAYERPAT` from FITS metadata, falling back to `RGGB`), with manual overrides for `RGGB`, `BGGR`, `GRBG`, and `GBRG`.
- When either CFA preview mode is active, the **Channel Linking** (`🔗`) toggle (for color-balanced unlinked autostretch), **R/G/B/RGB** channel isolation buttons, 4-channel RGB histogram, and RGB cursor readout are automatically enabled.
- To enable a CFA preview mode automatically whenever opening raw OSC files containing `BAYERPAT`, configure **File -> Preferences -> General Settings -> Default Raw OSC Preview**.

---

## 2. Image Batch Controls

When an **Image Batch** window is focused:

- **Right Arrow**: Advance to the next frame.
- **Left Arrow**: Return to the previous frame.
- **Spacebar**: Toggle the check/selection status of the current frame (used to include/exclude frames during alignment, registration, or stacking).

---

## 3. Image Menu & Operations

Basic image mutations apply to the **active single-image MDI window** (`Image` menu):

- **Undo (`Ctrl + Z`) / Redo (`Ctrl + Y`)**: Reverts or reapplies image mutations (Flip, Mirror, Rotate, Crop, Stretching, Background Extraction).
- **Clone**: Duplicates the active image into a new workspace window.
- **Flip Vertical / Mirror Horizontal**: Flips the image vertically or horizontally.
- **Rotate 90° CW / 90° CCW / 180°**: Rotates the image and adjusts MDI window dimensions.
- **Crop (`Ctrl + K`)**: Crops to the active selection box (enabled only when a selection is drawn).

> [!NOTE]
> The undo stack keeps up to **20 history states** per single-image window to bound RAM usage. Batch windows do not maintain per-frame undo stacks.

---

## 4. Stretching (Histogram Transform, GHS & Curves)

Open **Postprocessing -> Stretching** to access three mutually exclusive stretching modes with live LUT preview:

- **Histogram Transform (HT) & Generalized Hyperbolic Stretch (GHS)**:
  - **Adjust Parameters**: Left-click and drag any vertical marker line (e.g., Black Point, Midpoint, Symmetry Point).
  - **Pan Histogram**: Right-click and drag horizontally over the histogram.
  - **Zoom Histogram**: Scroll the mouse wheel over the histogram centered on the cursor.
- **Curves (Monotone Cubic Spline)**:
  - **Add / Move Points**: Left-click on the curve or grid to add a control point; click and drag any point to adjust the curve.
  - **Remove Points**: Right-click (or double-click) on an existing control point to delete it.
  - **Interpolation**: Uses Fritsch-Carlson Monotone Cubic Spline interpolation to avoid unnatural overshoot or inversion.
  - **Channels**: `L` edits Luminance while preserving color; `S` adjusts Saturation only; `K`, `R`, `G`, and `B` adjust linked or individual channel intensities.

---

## 5. Background Extraction

Open **Preprocessing -> Background Extraction** or **Postprocessing -> Background Extraction** to model and remove sky gradients (light pollution, vignetting):

1. **Place Control Points**: With the dialog open, use **Ctrl + Left Click** on pure sky background regions (avoid stars, nebulosity, and galaxies) to add a sample point (ignored if an existing point is closer than the marker size). Use **Ctrl + Right Click** to remove the nearest existing point. Standard left-click drag still pans the viewport.
2. **Batch Processing**: When the active window is an `ImageBatch`, **Share Control Points Across Batch** is enabled by default so all frames share the same control points (automatically projected via registration transforms when frames are registered) and update live as you browse frames. Clicking **Apply** runs background extraction across every selected frame in the batch, refitting the surface model on each frame before correcting. Uncheck **Share Control Points Across Batch** to place independent per-frame points (or auto-generate a separate grid per frame).
3. **Execute**: Fits a 2D polynomial or RBF surface to the sample points and applies Subtraction or Division.
4. **Verify**: Because the viewport auto-stretches previews around the background median, check corner pixel readouts before/after subtraction and re-apply auto-stretch to observe improved target contrast.

---

## 6. Color Calibration (Automatic, Photometric, Spectral & Manual)

Open **Postprocessing -> Color Calibration** to neutralize sky background offsets and balance RGB channel gains:

- **Automatic Tab**:
  - Uses iterative $\sigma$-clipping on non-star background pixels to estimate per-channel sky offsets ($R_{\text{shift}}, G_{\text{shift}}, B_{\text{shift}}$).
  - Detects stars with `StarFinder` and equalizes integrated star flux ratios to a G2V white balance.
- **Photometric Tab (PCC)**:
  - Uses WCS astrometric headers to query online TAP catalogs (**Gaia DR3** or **APASS DR9** via VizieR, with primary/backup mirror failover configured in Preferences) or local catalog files.
  - Cross-matches detected stars to catalog stars and fits linear channel gains ($R_{\text{scale}}, G_{\text{scale}}, B_{\text{scale}}$).
  - Includes a **Platesolve Image...** shortcut if the image lacks a WCS solution.
- **Spectral Tab (SPCC)**:
  - Uses real 343-point **Gaia DR3 XP** stellar spectra (from the Siril HEALPix catalog) and measured sensor QE, filter transmission, DSLR LPF, and empirical white-reference SED curves from the **Siril SPCC equipment database** (`Preferences/SirilSpccDatabaseFolder`), performing full 336–1020 nm photon-flux integration and SNR-weighted $2.5\sigma$-clipped fitting.
  - Supports both **OSC** (Bayer sensor + optional OSC filter + optional Camera LPF) and **Mono** (mono sensor + RGB filter set or individual R/G/B filters), plus **Auto-Detect FITS** to match camera mode, sensor, and filter from FITS headers (`INSTRUME`, `FILTER`, `BAYERPAT`, `XPIXSZ`).
  - Displays both R/G & B/G scatter plots and the combined system spectral response curve ($\text{QE}(\lambda) \times \text{Filter}(\lambda)$) in the **SPCC Results** window.
  - *Dataset Attribution:* The open-source Gaia DR3 HEALPix catalogs and `siril-spcc-database` equipment curves are produced and maintained by the **Siril team** ([siril.org](https://siril.org), GPLv3), built on ESA Gaia DR3 open data.
- **Manual Tab**:
  - Direct sliders and spinboxes for per-channel shifts and scale gains, with **Sample Background Neutralization** and **Reset Gains to 1.0** shortcuts.
- **Live Preview**: Toggle **Live Preview** to inspect calibration adjustments in the viewport before applying.

### Downloading & Configuring Local Siril Catalogs (Optional)

To avoid VizieR TAP rate limits and prepare local Gaia DR3 / SPCC datasets (licensed under **GPLv3** packaging with **ESA Gaia DR3** open astronomical data), BLastro provides [`tools/download_siril_data.py`](../tools/download_siril_data.py):

```bash
# Download all three datasets, extract .dat.bz2 files, and update ~/.config/BLastro/BLastro.conf
./tools/download_siril_data.py --dest /path/to/SirilData --write-config
```

This creates three subdirectories under your chosen root folder:

| Subdirectory | Dataset | Upstream Source | Approx. Size |
| :--- | :--- | :--- | :--- |
| `astrometry/` | Siril Gaia DR3 Astrometry Catalogue (`siril_cat_healpix8_astro.dat`) | Zenodo [`14692304`](https://zenodo.org/records/14692304) | ~1.06 GB compressed |
| `spcc_catalog/` | Siril Gaia DR3 Spectrophotometric XP Catalogue (48 HEALPix `.dat` chunks) | Zenodo [`14697692`](https://zenodo.org/records/14697692) (latest [`14738271`](https://zenodo.org/records/14738271)) or uncompressed [`17988559`](https://zenodo.org/records/17988559) | ~9.83 GB compressed / ~20 GB unpacked |
| `spcc_database/` | Siril SPCC Sensor QE, Filter Transmission & White-Ref JSONs | GitLab [`free-astro/siril-spcc-database`](https://gitlab.com/free-astro/siril-spcc-database) | < 5 MB |

To configure or change these paths in the GUI, open **File -> Preferences -> Catalogs** and set:
- **Astrometry Catalog Folder** (`Preferences/SirilAstrometryCatalogFolder`)
- **SPCC XP Catalog Folder** (`Preferences/SirilSpccCatalogFolder`)
- **SPCC Sensor/Filter DB Folder** (`Preferences/SirilSpccDatabaseFolder`)
- **Remote Range Primary / Backup URLs** (`Preferences/SirilRemotePrimaryUrl`, `Preferences/SirilRemoteBackupUrl`) — used automatically via HTTP `Range` requests when local `.dat` files are not installed, before falling back to legacy VizieR TAP/ASU servers.

---

## 7. Astrometry & Platesolving

Open **Postprocessing -> Platesolving** to solve WCS coordinates on an image or frame batch:

- **Solver Setup**: Configure executable paths for **ASTAP** or **solve-field** in **File -> Preferences** (General Settings).
- **Hints**: Providing focal length, pixel size, and approximate RA/Dec (degrees) constrains the search radius for faster solving.
- **Metadata**: Writes WCS keywords (`CRVAL1/2`, `CRPIX1/2`, `CD` matrix / `CROTA2`) into `ImageMetadata`, which are preserved through downstream alignment and stacking.

---

## 7b. Masking & Range Mask Generator

BLastro supports live grayscale masking to protect selected regions of an image from pixel-modifying operations (Stretching, Background Extraction, Color Calibration, SCNR, PixelMath, CLI plugins, and PCL plugins):

- **Mask Polarity**: White (`1.0`) pixels are fully editable; black (`0.0`) pixels are protected; gray values blend linearly between original and processed pixels. Protected regions are tinted translucent rubylith red when the overlay is shown.
- **Range Mask Generator (`Image -> Mask -> Create Range Mask...` or `Postprocessing -> Create Range Mask...`)**:
  - Generate grayscale masks from **Luminance (Rec.709)**, **Lightness (CIE L\*)**, **Saturation**, **Chroma**, **Hue** (supports wrap-around when Lower > Upper, e.g., `0.90` to `0.10` for red emission), **Red/Green/Blue** channels, or **Local Gradient (Edges)**.
  - Fine-tune with **Lower Limit**, **Upper Limit**, **Fuzziness** (smoothstep roll-off), **Smoothness** (Gaussian blur $\sigma$ in pixels), **Screening**, and **Invert Mask**, with live **Red Overlay** or **Grayscale Mask** viewport previews.
- **Mask Menu Controls (`Image -> Mask`)**:
  - **Select Mask…**: Attach any dimension-matching grayscale image in the workspace as the active image's mask.
  - **Show Mask (`Ctrl + Shift + M`)**: Toggle the rubylith overlay (also clickable via the header bar mask badge).
  - **Invert Mask (`Ctrl + Shift + I`)**: Invert which regions are protected.
  - **Enable Mask**: Temporarily bypass or re-enable mask protection without detaching it.
  - **Remove Mask**: Detach the mask from the active image.

---

## 7c. Frame Alignment (Postprocessing)

Open **Postprocessing -> Frame Alignment** to transform any single Grayscale or RGB image into the exact pixel coordinate space, dimensions, and WCS metadata of another reference image for downstream combination (e.g., PixelMath, LRGB/SHO Channel Combine, multi-rig or multi-night composites):

- **Alignment Methods**:
  - **Auto (Default)**: Automatically uses exact **Image Solution (WCS Reprojection)** when both Reference and Target images carry a plate solution, and falls back to **Constellation Matching** otherwise.
  - **Image Solution (WCS Reprojection)**: Performs exact per-pixel TAN / TAN-SIP astrometric reprojection across arbitrary focal lengths, sensor dimensions, rotations, flips, and optical distortion.
  - **Constellation Matching (Stars)**: Detects stars in both images and matches star constellations using `Affine` (supporting scale/focal-length changes and flips) or `Rigid` models.
- **Resampling & Fill**: Choose `Lanczos-3` (recommended), `Lanczos-4`, `Bicubic`, or `Bilinear` interpolation, and fill out-of-bounds pixels with `Black (0.0)` (ready for PixelMath / channel mixing) or `NaN`.
- **Metadata**: The aligned output inherits the reference image's astrometric WCS solution (if solved) and records the alignment in `OperationHistory`.

---

## 8. Preprocessing Wizard (PPW)

Open **Automation -> Preprocessing Wizard** to automate calibration, star detection, registration, background normalization, alignment, and stacking:

- **Supported Formats**: Accepts FITS (`.fits`, `.fit`, `.fts`) and monolithic XISF 1.0 (`.xisf`) files, including pre-built PixInsight WBPP calibration masters (`MasterBias`, `MasterDark`, `MasterFlat`) which are loaded directly without re-stacking.
- **Stage 1 (Calibration, Star Finding & Registration)**: Matches bias/dark/flat masters to light frames by sensor gain, dimensions, exposure, binning, and filter, then detects stars and registers frames so you can inspect and filter them before stacking.
- **Stage 2 (Background Normalization, Alignment & Stacking)**: Re-projects reference background sample grids onto target frames, performs single-pass mutual alignment (defaulting to **Drizzle** at `1.0×` scale for both mono and OSC), and stacks with selectable normalization (`None`, `Additive`, `Additive + Scaling`, or `Multiplicative`).
- **Output Controls**:
  - **Open Calibration Stacks / Open Light Masters**: Automatically opens master frames in the workspace upon completion.
  - **Keep Intermediate Files**: Moves calibrated flats, calibrated/debayered lights, and aligned lights into structured subfolders (`flat_calib`, `light_calib`, `light_align`) inside your output directory.

> [!TIP]
> **OSC CFA Sparse Drizzle**: For sharper OSC stacks without prior demosaicing interpolation, enable **CFA Sparse Drizzle (Un-debayered OSC)** in **Alignment Settings** (PPW or **Image Alignment & Drizzle** dialog) with **Alignment Mode = Drizzle** and your sensor's **Bayer Pattern** (`RGGB`, `BGGR`, `GBRG`, `GRBG`). In PPW, enabling this before Stage 1 skips debayering, performs star detection on an in-memory Green channel, runs per-phase CFA background normalization, and drizzles raw Bayer photosites directly into 6-plane RGB data+weight FITS files before stacking. In workflow JSONs, set `"cfa_drizzle": true` under `"ppw"`.

---

## 9. Image Format Support (Save vs. Export)

BLastro follows the **GIMP Save vs. Export model**: **Save Active Image (`Ctrl + S`)** writes BLastro's native lossless **32-bit float FITS** format (preserving full floating-point dynamic range, typed/commented FITS header cards, exact WCS `CD` matrices, `HISTORY` cards, and the lossless `BLASTRO_HISTORY` JSON extension HDU). All other formats are accessed via **File -> Export Active Image (`Ctrl + Shift + E`)**, which opens the **Export Options** dialog.

### Supported Image Formats

| Format | Extensions | Read Support | Save / Export | Bit Depths & Notes |
| :--- | :--- | :--- | :--- | :--- |
| **FITS** *(Native)* | `.fits`, `.fit`, `.fts`, `.fz` | 8/16/32-bit int, 32/64-bit float; 2D grayscale, 3D RGB/Batch/Drizzle cubes, MEF & tile-compressed `.fits.fz` | **Save** (`Ctrl + S`) | Writes 32-bit IEEE float (`FLOAT_IMG`), preserves FITS card types/comments, exact WCS `CD` matrices, `COMMENT`/`HISTORY`, `SWCREATE`/`DATE`, and lossless `BLASTRO_HISTORY` HDU. |
| **TIFF** | `.tif`, `.tiff` | Native `libtiff`: 8/16/32-bit int & 32/64-bit IEEE float (grayscale & RGB, chunky/planar) | **Export** (`Ctrl + Shift + E`) | 16-bit int (default), **32-bit IEEE float** (linear/HDR), or 8-bit int; LZW, Deflate/ZIP, or Uncompressed. |
| **PNG** | `.png` | 8-bit & **16-bit** (grayscale & RGB) | **Export** (`Ctrl + Shift + E`) | 16-bit (default) or 8-bit; true grayscale output; configurable compression (0–9); optional sRGB ICC profile. |
| **JPEG** | `.jpg`, `.jpeg` | 8-bit (grayscale & RGB) | **Export** (`Ctrl + Shift + E`) | 8-bit with configurable Quality (1–100%, default 95%) and optional sRGB ICC profile. |
| **PixInsight XISF** | `.xisf` | 8/16/32-bit int & 32/64-bit float (uncompressed, zlib, LZ4, Zstd, byte-shuffling) | **Export** (`Ctrl + Shift + E`) | Exports 32-bit float XISF with FITS keywords & WCS metadata preserved. |
| **BMP** | `.bmp` | 8-bit (grayscale & RGB) | **Export** (`Ctrl + Shift + E`) | 8-bit uncompressed standard image. |

### Apply Current Display Stretch on Export
In the **Export Options** dialog, check **Apply current display stretch** to bake the active viewport's current display mode (**Manual Stretch**, **Autostretch**, or **Local Histogram**) into the exported pixels at full 32-bit float precision before encoding—without modifying your linear workspace image.
- Defaults **ON** for display formats (PNG, JPEG, BMP) when the viewport is stretched so linear astro images don't export nearly black.
- Defaults **OFF** for linear astronomical interchange formats (TIFF, XISF), and is always user-toggleable.

---

## 10. Project Management & Session Persistence

- **Work Folder (`File -> Set Work Folder`)**: Changes the current working directory (`{workdir}`), which controls where relative paths and `{workdir}/process` intermediates/caches resolve without creating or overwriting a project.
- **Projects (`File -> Open Project` / `Save Project` / `Save Project As`)**: Stored as a directory containing `project.json` (window layout, dialog parameters, image references) and optional copied image files for portability. **Save Project** stays disabled until a project has been opened or saved via **Save Project As**. Opening or saving a project also sets the working directory (`{workdir}`), directing intermediate `{workdir}/process` outputs into the project folder.
- **Session Auto-Restore**: Closing BLastro saves window geometry and dialog settings to `~/.config/BLastro/last_session.json` and restores them on the next launch (bypass with `--no-restore`).

---

## 11. Command-Line Interface (CLI)

| Flag | Description |
| :--- | :--- |
| `[images...]` or `-i, --image <path>` | Load one or more image files on startup (repeatable). |
| `-p, --project <dir>` | Open a saved project directory on startup. |
| `-s, --session <file>` | Restore layout and dialog settings from a specific session JSON file. |
| `-n, --no-restore` | Skip restoring the previous session. |
| `-f, --fullscreen` | Start the main window in fullscreen mode. |
| `--run-algo <name>` | Run a built-in algorithm by name (e.g., `Register`, `Stack`). |
| `--run-pcl <plugin_path>` | Load a PCL module and execute its process on the active image. |
| `--run-workflow <json>` | Execute an automated end-to-end UI workflow (OSC or MONO) from a JSON spec (see `tests/workflows/`). |
| `--process-dir <template>` | Override the intermediate/cache directory template (default `{workdir}/process`; `{workdir}` expands to CWD and may be omitted for an absolute path). |
| `--clean-cache` | Remove cached stage intermediates in `{processDir}/cache` before running. |
| `--opts <k=v,...>` | Comma-separated `key=value` options for `--run-algo` or `--run-pcl`. |
| `--test-register <cube_path>` | Run a headless registration benchmark on a 3D FITS cube (optional `--ref-idx <index>`, `--method <method>`). |
| `-e, --exit` | Automatically exit after completing CLI actions. |
| `-h, --help` / `-v, --version` | Display CLI help or BLastro version. |

---

## 12. CLI Plugins (RC-Astro, Third-Party), StarNet, GraXpert & Legacy PCL

### Schema-Driven CLI Plugins (RC-Astro & Third-Party)
BLastro natively supports schema-driven CLI plugins (wire-compatible with the **RC-Astro CLI** v6 JSON schema & NDJSON streaming protocol — see [`docs/cli_plugin_protocol.md`](cli_plugin_protocol.md)):

- **Auto-Detection & Configuration**: BLastro automatically discovers `rc-astro` on `PATH`, any executable placed in **CLI Plugins Folder** (`~/.config/BLastro/cli_plugins/` on Linux), and any explicitly added binaries under **File -> Preferences -> General Settings -> RC-Astro CLI Tools**.
- **Postprocessing Menu**: Discovered tools appear in the **Postprocessing** menu directly above the legacy PCL section, with their bundled `rsc/<key>.svg` icons.
- **Dynamic Tool Dialogs**: Each tool opens a persistent MDI dialog (`RcAstroDialog`) dynamically built from `<plugin> <key> --json`, supporting grouped controls, linear/logarithmic sliders, mutually exclusive preset modes, conditional visibility/disabling (`visibleIf`/`disabledIf`, including enum `==`/`!=`), optional compute device / ML version / licensing controls, `PresetBar` presets, and Undo/History integration.
- **Multi-Output Support**: Tools emitting companion images (e.g., StarXTerminator **Generate Star Image**) automatically register secondary images (e.g., `<output>_stars`) in the workspace.
- **Licensing**: For commercial plugins declaring a `license` object (such as RC-Astro), click **License...** inside the dialog to view live account status or activate an 8-letter code.

### StarNet & GraXpert Optional External Integrations
If installed on `PATH`, in platform-standard install locations (including `/Applications/GraXpert.app` on macOS), or configured in **File -> Preferences -> General Settings**:
- **StarNet Star Removal (`StarNet`)**: Auto-probes `starnet2` (native 32-bit FITS, `--linear`, `--upsample`, `-m` star mask, `-n` unscreen star layer, `--machine-progress` JSONL) and falls back cleanly to legacy `starnet++` (16-bit uncompressed TIFF, reversible auto-MTF pre/post-stretch, CWD weight lookup, and in-memory star-layer synthesis).
- **GraXpert AI (`GraXpert`)**: Supports `-cmd background-extraction` (`-smoothing`, `-correction Subtraction|Division`, `-bg` background model), `-cmd denoising`, and v3.1+ `-cmd deconv-obj` / `-cmd deconv-stellar`, with configurable GPU acceleration (`-gpu`).
- Both appear in the **Postprocessing** menu when detected and work headlessly via `--run-algo StarNet`, `--run-algo GraXpert`, and `--run-workflow`.

### Legacy PixInsight PCL Plugins
BLastro retains legacy support for loading PixInsight-compatible PCL modules (`.so` / `.dll` / `.dylib`) and repository feeds:

1. **Configure Repository Feeds**: Open **File -> Preferences -> PCL** (e.g., DeepSNR `https://pixinsight.deepsnrastro.com/`).
2. **Install / Load Packages**: Use **File -> PCL Repo Packages** or **File -> Load PCL Module**.
3. **Clear Installed PCL Plugins**: In **File -> Preferences -> PCL -> PCL Settings**, click **Clear Installed PCL Plugins...** to remove installed files from the PCL `bin`, `lib`, and `library` folders and clear PCL menu entries.

---

## 13. Presets & Composable Workflow Pipelines

### Saving and Sharing Presets
- Every native algorithm window, PCL process interface, and the Preprocessing Wizard includes a compact **down-arrow (`▾`) preset menu button** at the bottom-left corner.
- Click the down-arrow button to switch between saved presets or choose **Save Preset** / **Save As New Preset** to store settings in either your **Global** user library (`presets.json`, stored separately from application preferences) or the current **Project** (`project.json`).
- Use the top-level **Presets** menu to **Import**, **Export** (`.blpresets.json`), or **Manage** presets independently of image data.

### Composable `--run-workflow <json>` Pipelines
In addition to the legacy `ppw` + `post_steps` workflow schema, `--run-workflow` accepts a general ordered `"steps"` array with optional `"presets_file"` and `"vars"`:
- `load` / `save` / `unload` (FITS, XISF, TIFF, PNG, JPEG, BMP, or `format: "screenshot"`)
- `ppw` (with optional `"preset"` and `"outputs"` list variable binding)
- `algorithm` (any of the 14 built-in algorithms including `RcAstro`/`CliPlugin`, `StarNet`, and `GraXpert`, supporting `"preset"` lookup + inline `"params"` overrides + `${var}` substitution; `Stretching` also accepts full 6-channel `stretch_state` JSON)
- `pcl` (execute loaded PCL processes with optional `"preset"` / `"params"`)
- `image_op` (`flip_vertical`, `mirror_horizontal`, `rotate_180`, `rotate_90_cw`, `rotate_90_ccw`, `crop`, `clone`)
- `batch_apply` (iterate over selected frames of a workspace `ImageBatch`, applying inner `steps` in-place or to a new batch / output folder)
- `foreach` (iterate over list variables, explicit arrays, or `"workspace"`)
- `if` (branch on `is_rgb:<name>`, `is_gray:<name>`, `has_wcs:<name>`, `exists:<name>`, `!` negation, `${var} == value`, `${var} != value`, or truthy variable evaluation)

### Operation History & Converting History to Workflows
- **Operation History (`Image -> History`, `Ctrl+H`)**: Every algorithm, PCL process, stretch, and image transform applied to an image is recorded alongside Undo/Redo with its exact parameters. Double-click any entry (within the in-memory snapshot window) to jump directly to that state, or inspect its parameters in the details pane.
- **FITS & Project Persistence**: Saving an image to FITS writes concise human-readable `HISTORY BLastro: ...` cards to the Primary HDU (preserving upstream `HISTORY` cards) and embeds the lossless JSON history in a standard `BLASTRO_HISTORY` extension HDU. Reopening that FITS file—or reopening a saved BLastro project—restores its operation history in the History Explorer.
- **Turn History into a Workflow**: Check the desired operations in **Operation History** and click **Create Workflow...** to open **Automation -> Workflow Builder & Runner** (or **Export JSON...** to save a `.blworkflow.json` file). From the Workflow Builder, you can reorder steps, edit parameters, save/load `.blworkflow.json` files (compatible with `--run-workflow`), and run the pipeline on a **Single Image**, **Multiple Images**, a workspace **Image Batch**, or **Files on Disk**.

---

## 14. Workspace Image Tiles & Customizable Dockable Toolbars

### 2D Minimized Image Preview Tiles
- Minimizing any image or batch window collapses it into a draggable **preview tile** on the 2D workspace canvas (sitting above open image windows and below informational/algorithm dialogs). Minimized algorithm and tool windows continue docking neatly along the bottom edge.
- **Smart Non-Black Previews**: Tiles display the image's last active stretch/display mode, or automatically render a non-mutating **Autostretch** preview if the image was never shown yet so linear astronomical data is always clearly visible.
- **Border Snapping & Alignment Guides**: Drag tiles anywhere on the workspace; nearby tile borders and edges/centers snap automatically with cyan alignment guides (hold `Alt` while dragging to bypass snapping, or toggle via **Window -> Image Tiles -> Snap Borders & Align**).
- **Organizing & Bulk Actions**: Use **Window -> Image Tiles** or right-click any tile / empty workspace canvas to **Minimize All Images**, **Restore All Images**, or **Arrange Tiles** by **Hierarchy (Lineage)**, **Name**, **Type**, **Creation Order**, or **Snap All to Grid**. Double-click any tile to restore its window to its saved geometry. Tile positions are saved with projects (`project.json`).

### Customizable Dockable Toolbars
- BLastro starts with three dockable toolbars (**File & Image**, **Preprocessing**, and **Postprocessing**) that can be docked under the menu bar, along the left/right sides, at the bottom, or floated freely—always remaining above the MDI workspace.
- **Presets & Right-Click Quick Menu**: Left-clicking a default algorithm button opens the dialog preserving your current settings; left-clicking a preset-pinned button opens the dialog with that preset applied. **Right-clicking** any algorithm toolbar button lets you **Open & Reset to Default**, launch any saved Project/Global preset for that tool, or **Edit Button...**.
- **Pinning & Customizing**:
  - From any dialog's `PresetBar` (`▾`), choose **Pin to Toolbar ->** to add the active preset directly to any toolbar (or a new toolbar).
  - Open **Window -> Toolbars -> Customize Toolbars...** (or right-click any toolbar) to create/delete/reorder toolbars, toggle icon-only vs. text-under/beside-icon labels, bind buttons to any action/algorithm/preset/plugin, and customize each button's icon or **badge text and color**. Toolbar layouts are persisted in `~/.config/BLastro/toolbars.json`.


