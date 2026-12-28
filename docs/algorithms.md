---
type: algorithm
title: Astronomical Processing Algorithms and Mathematics
description: Star detection grid optimization, stacking NaN propagation, alignment warping, astrometry WCS preservation, and PixelMath expression parsing.
tags: [algorithms, star-finder, stacking, alignment, astrometry, pixelmath]
resource: algorithms/
timestamp: 2026-12-17T04:52:00Z
---

# Astronomical Algorithms & Mathematics

This document details mathematical formulations, outlier rejection, star detection optimizations, and metadata preservation in `blastro_algorithms`.

---

## 1. High-Performance Star Detection & Refinement

To process large astronomical frames with thousands of stars quickly, `StarFinder` implements an adaptive multi-phase approach:

1. **Spatial Occupancy Grid**: Replaces pairwise distance checks with an $O(1)$ flat occupancy grid (marking a circular radius around fitted stars), preventing execution hangs on dense star fields.
2. **Centroid Pre-filtering & Total Star Counting**: Sub-microsecond moment-based centroid fitting pre-filters candidate local maxima before executing non-linear fits, computing noise-thresholded 2nd-order central moments ($M_{xx}, M_{yy}, M_{xy}$) to reject elongated streaks (`eccentricity >= maxEccentricity`) and oversized blobs (`fwhm > 20.0`). `StarFinder::findStars` optionally reports this full pre-cap total via `outTotalDetected` (stored in `FrameMetadata::starCount` by `StarFindingAlgorithm`) so frame-filtering statistics reflect the true total star count up to `maxStars` while keeping `FrameMetadata::stars` capped at `maxRefinedStars`.
3. **OpenMP Parallel Nelder-Mead Fits**: 2D Gaussian Nelder-Mead refinement prioritizes bright unsaturated candidates (`peak + background < 0.95`) ahead of saturated stars and refines in parallel batches (`#pragma omp parallel for schedule(dynamic)`) until `maxRefinedStars` valid stars are collected. Round stars whose degenerate ellipse angle (`theta`) prevents full coordinate-space shrinkage still succeed whenever the best simplex vertex improves the residual and passes physical FWHM/eccentricity/centroid checks.
4. **Bilinear Background Sampling Optimization**: Block background/noise grids are computed on a 1/16th sampled subset of pixels using `std::nth_element`, avoiding full-image interpolation overhead.

---

## 2. Image Stacking, Drizzle, and NaN Handling

`NaN` (Not a Number) values represent masked or missing pixel data (dithered frame boundaries, un-debayered sparse CFA points, mosaic overlaps).

### Handling Rules
- **NaN is Masked Data**: Treat `NaN` as missing observations, not outliers to reject.
- **Dynamic Normalization**: Pixel statistics (mean, median, sigma) are calculated strictly across valid non-NaN values. Summed intensity is divided by the count of valid contributing frames at that coordinate (`sum / valid_count`), not the total frame count.
- **All-NaN Pixel Propagation**: If every frame contains `NaN` at a pixel coordinate, the output pixel must be set to `NaN`.
- **Sorting Safety**: Always filter out `NaN` values before passing arrays to `std::sort` for median or quantile evaluation.

### Per-Frame Stacking Normalization (`normalization`)
- **`none`**: Leaves pixel values untouched ($I' = I$; default for Bias and Dark masters).
- **`additive`**: Aligns frame background medians via additive offset ($I' = I - m_i + m_{\text{ref}}$).
- **`additive_scaling`**: Aligns both median and Rousseeuw $S_n$ dispersion ($I' = \frac{s_{\text{ref}}}{s_i}(I - m_i) + m_{\text{ref}}$; default for Light frames).
- **`multiplicative`**: Scales proportionally around zero ($I' = I \cdot \frac{m_{\text{ref}}}{m_i}$; default for Flat masters to preserve vignetting ratios).

### Chunked Horizontal-Strip I/O & Single-Pass Statistics
- **Lock-Free Raw FITS Strip I/O (`FitsIO::probeRawLayout`, `readRawStripPlanes`)**: Uncompressed primary-HDU FITS frames (`BITPIX=-32` or `16`) are probed header-only once and then read in parallel across OpenMP threads using direct `pread()` (or binary stream reads) on contiguous horizontal strips (`width × stripH`, sized to the `patch_size²` memory budget), reading all data and drizzle weight planes per frame in a single `open`/`close`. This bypasses CFITSIO's global reentrancy mutex, eliminates persistent open-handle leaks (`EMFILE`), and achieves sequential disk throughput. Non-standard, compressed (`.fits.fz`), or non-FITS frames fall back automatically to raw CFITSIO `readImagePatch` or in-memory cropping.
- **Single-Pass Row-Subsampled Statistics & $O(n \log n)$ Rousseeuw $S_n$**: Normalization and subframe quality weighting share a single pass over the batch using `FitsIO::readRawSampledRows()` (sampling 32 evenly spaced full rows per frame instead of decoding full multi-hundred-MB frames twice) and an exact $O(n \log n)$ sorted binary-search `MathUtils::computeRousseeuwSn()`.
- **Direct In-RAM Master Assembly & Sorted Winsorization**: Chunked mode writes stacked strips and optional rejection maps directly into the final in-RAM master image without intermediate temp-file round-trips, and `winsorized_sigma` sorts each pixel's active sample vector once per outer iteration so all inner Huber clamping median evaluations run in $O(1)$.

---

## 3. High-Performance Image Alignment & Interpolation

- **Affine Transformation Solving**: RANSAC constellation matching fits a 6-element affine matrix (via centroid-centered 2x2 normal equations for numerical conditioning) or 2D rigid Procrustes transform mapping target coordinates to reference coordinates.
- **Matrix Composition & Center-Oriented Metrics**: Sub-pixel relative alignments compose $T_{\text{ref}}^{-1} \times T_{\text{frame}}$ (preserving full 6-DOF affine `ref_transform` across mutual stack alignment). Centermost-frame selection (`AlignAlgorithm::findCentermostFrame`) and reported/filtered `dx`/`dy` metrics (`MathUtils::centerShift`) evaluate the mapped geometric center $(c_x, c_y)$ so rotations and 180° meridian flips remain invariant.
- **Pixel-Center Coordinate Convention**: `StarFinder`, `ConstellationMatcher`, `Warping::warpGrayscale`, `Warping::warpDrizzle*`, and `ImageOperations::findLargestBoundingRectangle` share a unified pixel-center convention (`(x_out + 0.5) / scale - 0.5` for backward mapping, `(x_ref + 0.5) * scale` for drizzle forward splatting), guaranteeing zero half-pixel offset or blur on identity transforms and symmetric border coverage at `>1x` upscale.
- **Advanced Interpolators**: Supports Bilinear, Bicubic, Lanczos-3, Lanczos-4, standard Drizzle (mapping source pixel droplets to target grids tracking intensity and coverage weight maps), and **CFA Sparse Drizzle** (`Warping::warpDrizzleCFA`), which forward-maps raw un-debayered Bayer CFA photosites (`RGGB`, `BGGR`, `GBRG`, `GRBG`) directly into their native R, G, and B `(data, weight)` planes in a single OpenMP pass without prior demosaicing.
- **CFA-Aware Upstream Helpers**:
  - `Warping::extractCFAGreenChannel()` extracts an artifact-free full-resolution Green channel in memory for `StarFindingAlgorithm` and BGE reference-grid placement on raw Bayer frames.
  - `BackgroundExtractionAlgorithm` splits raw CFA frames (when `bayer_pattern` is specified) into 4 independent half-resolution Bayer phase sub-planes (`(0,0), (1,0), (0,1), (1,1)`) so each color channel's sky gradient is modeled and removed without cross-channel bleeding or demosaicing.
  - `FitsIO::readImage()` normalizes drizzled `DRIZZLED=1` FITS cubes by dividing each data plane by its weight plane (mapping `weight <= 0` holes to `NaN`), and `MathUtils::estimateImageStats()` uses an odd stride with a sparse fallback so 2x2 Bayer sparse frames compute accurate per-channel normalization statistics.

---

## 4. Astrometry & WCS Coordinates Preservation

- **`ImageMetadata`**: Stores WCS solution flags, RA/Dec centers, pixel scales, rotations, exposure parameters, and raw FITS header keywords.
- **1:1 Transformations**: Operations such as Debayering, Alignment, Calibration, and Background Subtraction deep-copy `ImageMetadata` from input to output.
- **Integration Operations**: Stacking copies metadata from the reference frame, updates `EXPTIME` with the total aggregated exposure time, and writes the `STACKCNT` keyword.
- **Platesolving**: `PlatesolveAlgorithm` executes external solvers (`solve-field` or ASTAP) asynchronously, parsing resulting `.wcs` files via `cfitsio` to populate WCS header keys.

---

## 5. PixelMath Expression Evaluation

PixelMath evaluates arbitrary math expressions on workspace images using ExprTk:
- **Symbol Precedence**: Active image names take top precedence over coordinates (`x`, `y`, `w`, `h`) or constants.
- **Dimension Protection**: All referenced images must be verified to have identical dimensions (width and height) prior to execution.
- **Suffix Namespaces**: Single-character channel suffixes use underscores (`_R`, `_G`, `_B`, `_K`).
- **Unary Invert Operator (`~x`)**: Expands `~x` to `(1 - x)` with highest unary precedence (binding tighter than `^`, `*`, `/`, `+`, `-`), enabling idioms such as screen blending `~(~starless * ~stars)`.

---

## 6. Color Calibration (Automatic, Photometric, Spectrophotometric & Manual)

`ColorCalibrationAlgorithm` neutralizes background sky glow and equalizes sensor channel gains via OpenMP-accelerated contiguous memory loops:

$$\text{Pixel}_{\text{out}}(C) = \max\left(0, \left(\text{Pixel}_{\text{in}}(C) - C_{\text{shift}}\right) \times C_{\text{scale}}\right), \quad C \in \{R, G, B\}$$

### Calibration Modes
1. **Manual Mode**: Directly applies user-configured shift offsets ($R_{\text{shift}}, G_{\text{shift}}, B_{\text{shift}}$) and scale gains ($R_{\text{scale}}, G_{\text{scale}}, B_{\text{scale}}$).
2. **Automatic Mode**:
   - **Background Neutralization**: Performs 3-iterative $2.5\sigma$-clipping on sub-sampled non-star background pixels per channel to compute median sky background levels ($C_{\text{shift}}$).
   - **Star Flux Ratio Balancing**: Detects star centroids using `StarFinder`, measures integrated aperture flux minus background ($\sum (I - C_{\text{shift}})$), and calculates median flux ratios to equalize average star colors to G2V white balance ($R_{\text{scale}} = k_R, G_{\text{scale}} = 1.0, B_{\text{scale}} = k_B$).
3. **Photometric Mode (Photometric calibration)**:
   - Uses solved WCS astrometric headers (`CRVAL1/2`, 1-based `CRPIX1/2`, `CD1_1..CD2_2`, FITS-standard `PC1_1..PC2_2` + `CDELT1/2`, `CDELT1/2` + `CROTA2`, and forward `TAN-SIP` distortion polynomials `A_p_q`/`B_p_q`) with gnomonic (TAN) projection to transform star pixel centroids $(x_i, y_i)$ to sky coordinates $(\text{RA}_i, \text{Dec}_i)$.
   - Computes the search cone radius directly from the 4 image corners (up to 5.0° for both Siril and VizieR queries) and queries Gaia DR3 (`I/355/gaiadr3`) or APASS DR9 (`II/336/apass9`) asynchronously on a background worker thread with cancellation support and bounded connect/transfer timeouts.
   - Performs 1-to-1 RA-wrap-safe cross-matching strictly within the configured `matchRadiusArcsec` (with `minFwhm` scaled inversely when 2× downsampling images >2000 px) and measures circular aperture fluxes using **local sky annulus median background subtraction** so gradients and nebulae do not corrupt star colors.
   - Fits SNR-weighted, iteratively $2.5\sigma$-clipped linear regression with a first-order color term between observed star flux ratios and catalog passband ratios, logging full star-matching funnel diagnostics (`imgStars`, `catStars`, WCS matches, median residual, saturated/low-flux/edge rejections).
4. **Spectral Mode (SPCC — Spectrophotometric Color Calibration)**:
   - **Siril Equipment Database (`SirilSpccDatabase`)**: Loads and caches measured sensor QE, OSC Bayer CFA, OSC filter/LPF, Mono RGB filter, and empirical white-reference SED curves from `Preferences/SirilSpccDatabaseFolder` (`free-astro/siril-spcc-database`, produced by the **Siril team**, GPLv3). Converts wavelength units (`nm`, `angstrom`, `micrometer`, `m`) to `nm`, normalizes by `values.range`, groups `OSC_SENSOR` R/G/B curves and `MONO_FILTER` sets by `model`, and supports FITS metadata auto-matching (`INSTRUME`, `FILTER`, `BAYERPAT`, `XPIXSZ`). Falls back cleanly to built-in analytic curves if the local database is not configured.
   - **System Spectral Response $R_C(\lambda)$**:
     - **OSC Mode**: $R_C(\lambda) = \text{QE}_{\text{OSC},C}(\lambda) \cdot T_{\text{OSC\_filter}}(\lambda) \cdot T_{\text{OSC\_LPF}}(\lambda)$
     - **Mono Mode**: $R_C(\lambda) = \text{QE}_{\text{mono}}(\lambda) \cdot T_{\text{filter},C}(\lambda)$
   - **Photon-Flux Integration (336–1020 nm)**: Integrates the **real 343-point Gaia DR3 `xp_sampled` spectrum** (2 nm step, from Siril local/remote HEALPix catalogs) — or a Planck blackbody fallback if using VizieR broadband magnitudes — using trapezoidal photon-counting integration (weighting energy flux density $F_\lambda$ by $\lambda$):
     $$N_C(\star) = \int_{336}^{1020} \lambda \cdot F_{\lambda,\star}(\lambda) \cdot R_C(\lambda) \, d\lambda, \qquad N_C(\text{ref}) = \int_{336}^{1020} \lambda \cdot I_{\text{ref}}(\lambda) \cdot R_C(\lambda) \, d\lambda$$
   - **Target Ratios & SNR-Weighted Fit**: Normalizes each star's expected channel ratios against the white reference ($\text{target}_{C/G} = (N_C(\star)/N_G(\star)) / (N_C(\text{ref})/N_G(\text{ref}))$) and solves channel gains via SNR-weighted ($w_i = I_{G,i}^{\text{obs}}$), iteratively $2.5\sigma$-clipped linear regression through the origin.
   - **FOSS Dataset Attribution**: Both the Gaia DR3 HEALPix XP catalogs and the `siril-spcc-database` equipment curves are produced and maintained by the **Siril team** (`https://siril.org`, GPLv3), derived from ESA Gaia DR3 open data and community/OEM measurements.

### Catalog Lookup Priority & Fallback Chain
For Gaia DR3 queries (`ColorCalibrationAlgorithm::fetchCatalogStars`), `SirilCatalogReader` executes a 3-tier lookup:
1. **Local Siril HEALPix `.dat` Catalog**: Reads `siril_cat1_healpix8_xpsamp_<chunk>.dat` directly from `Preferences/SirilSpccCatalogFolder` (or explicit `catalogPath`) in < 5 ms offline.
2. **Remote Siril HEALPix HTTP `Range` Requests**: Fetches only the needed HEALPix Level-8 index and record byte spans via `Qt6::Network` HTTP `206 Partial Content` from `Preferences/SirilRemotePrimaryUrl` (default Zenodo `17988559`), failing over to `Preferences/SirilRemoteBackupUrl` (default Hugging Face `siril-spcc/gaia`).
3. **Legacy VizieR TAP / ASU Fallback**: Automatically falls back to Primary/Backup VizieR TAP ADQL mirrors (`tapvizier.cds.unistra.fr` / `tapvizier.u-strasbg.fr`) and then VizieR ASU TSV endpoints if Siril catalogs are unavailable (or when `apass` is selected).

---

## 7. Drizzle Pixel Rejection, Quality Weighting, Rejection Maps & Parameter Schemas

- **Drizzle-Weighted Pixel Rejection (`StackingAlgorithm`)**:
  - `quantile` rejection sorts `(value, weight)` pairs together so drizzle weights remain strictly aligned with surviving samples.
  - `winsorized_sigma` performs iterative Huber $1.5\sigma$ Winsorization (with consistency factor `1.134`) solely to estimate a robust median and scale, then **rejects** original outlier pixels outside `[center - sigma_low * sigma, center + sigma_high * sigma]` while keeping drizzle weights aligned.
- **Subframe Quality Weighting (`StackingAlgorithm::computeFrameWeights`)**:
  - Supports `weighting=none|psf_signal|snr|fwhm|noise` (mean-normalized per-frame weights clamped to `[0.05, 20.0]`), multiplying directly with per-pixel drizzle coverage weights during `average` integration while leaving additive/multiplicative normalization unchanged.
  - Falls back automatically to inverse-variance `noise` weighting (`1 / Sn^2`) when star SNR or FWHM metadata is not populated.
- **Rejection Map Outputs (`output_rejection_maps=true`)**:
  - Tracks per-pixel low and high rejected frame fractions (`rejectedCount / validFrameCount`) in both RAM and horizontal-strip chunked stacking modes (Grayscale and RGB) and registers `<output_name>_rejection_low` and `<output_name>_rejection_high` in the workspace.
- **Formal Parameter Schema (`core/ParameterSchema.h` & `Algorithm::schemaForName`)**:
  - All 18 built-in algorithms (including `SCNR`, `ChannelOperations`, `RangeMask`, `FrameAlignment`, `RcAstro`/`CliPlugin`, `StarNet`, and `GraXpert`) expose typed `ParameterDef` metadata (type, default value, numeric bounds or enum choices, description, and `presettable` flag to strip transient workspace I/O bindings like `input_name`/`output_name`/`target`).
  - `Algorithm::createByName()` and `Algorithm::validateConfig()` provide a single canonical dispatch and validation path shared by `AlgorithmWorker`, `PresetRegistry`, and `WorkflowRunner`.
- **Headless Automated Helpers**:
  - `StretchingAlgorithm::computeAutoStretchParams()` / `computeAutoStretchParamsRGB()` power `StretchingAlgorithmWrapper` (`mode=autostretch`, `level=0|1|2`, `linked=true|false`) headlessly without requiring `ImageView` or `StretchingDialog`, using `1e-6` MTF `med`/`mp` clamps so deep linear stacks accurately reach their target sky median (`0.0625`, `0.125`, `0.25`).
  - `ColorCalibrationAlgorithm::execute()` supports `mode=automatic|auto|photometric|pcc|spectral|spcc|manual` and accepts `input_name` as an alias for `target`.

---

## 8. Dark-Based Cosmetic Correction (`CalibrationAlgorithm`)

When a Master Dark is provided and `cosmetic_correction=true` (default), `CalibrationAlgorithm` builds a bad pixel map once per dark channel before calibrating frames:

- **Amp-Glow-Immune Detection (`CalibrationAlgorithm::buildBadPixelMap`)**: Computes each pixel's residual against its local 3×3 (8-neighbor) median in the Master Dark, estimates the robust pixel-to-pixel scale $\sigma_{\text{dark}} = 1.4826 \times \text{MAD}(r)$ over an odd-stride sample (clamped to $\ge 10^{-6}$ for noiseless darks), and flags pixels exceeding `med + hot_sigma * sigma` (hot) or below `med - cold_sigma * sigma` (cold). Setting either threshold to `0` disables that polarity.
- **Disjoint Lock-Free Replacement (`CalibrationAlgorithm::applyCosmeticCorrection`)**: Applied immediately *after* `(Input - Dark - Bias) / (Flat / FlatMean)` so replacement uses calibrated neighbors. Iterates strictly over flagged `badIndices` and replaces each bad pixel with the median of its unflagged neighbors (falling back to a radius-2 ring for bad-pixel clusters).
- **CFA Awareness (`cosmetic_cfa=auto|true|false`)**: In `auto` mode, inspects FITS `BAYERPAT` metadata (`RGGB`, `BGGR`, `GRBG`, `GBRG`); when CFA is active, samples stride-2 neighbors (`±2 px`) to preserve exact Bayer sub-channel phase without cross-channel color bleeding before debayering or CFA Sparse Drizzle.

---

## 9. Background Extraction, Image Operations & RC-Astro CLI

- **Background Extraction (`BackgroundExtractor` & `BackgroundExtractionAlgorithm`)**:
  - Supports 2D **Polynomial** fitting (configurable order, scale-normalized Huber IRLS with Cholesky solve) and **RBF / Thin-Plate Spline** (`r^2 log r^2` LUT-accelerated with configurable `rbf_smoothing`, default `0.01`, and scale-normalized Huber IRLS). Each control point is sampled via a local patch median (radius up to `15 px`, `31×31` patch) rather than a small arithmetic mean.
  - Supports both **Subtraction** (`correction_mode=Subtraction`, additive sky gradient removal with additive median normalization) and **Division** (`correction_mode=Division`, multiplicative vignetting/flat-field correction with positive-floor safety and multiplicative median normalization).
  - Automatic grid sample placement (`generateGridPoints` / `generateGridPointsRGB`) spans to ~1 sample patch width (`31 px`, clamped to `8%` on small frames) from each image border and rejects stars and high-structure cells via deviation/structure thresholds (using combined luminance for RGB images); interactive manual control points are stored on `ImageBuffer` (single images) and shared across `ImageBatch` (`bgeControlPoints()` / `bgeControlPointsForFrame()`, projected via registration transforms when available). Per-point fit weights (`outSampleWeights`) are surfaced in `ImageView` and `BackgroundExtractionDialog` (cyan: active, amber: IRLS-downweighted, red `×`: unused/OOB/NaN). Batch BGE refits the model independently on every selected frame (`shared_points=true` by default; `shared_points=false` uses per-frame control points or per-frame auto-grids).
- **Subtractive Chromatic Noise Reduction (`SCNRAlgorithm`)**:
  - Suppresses Green (default), Red, or Blue chromatic noise via `average_neutral`, `maximum_neutral`, `minimum_neutral`, `maximum_mask`, and `additive_mask` protection methods with configurable `amount` (`0..1`) and optional Rec.709 `preserve_lightness`.
- **Channel Split, LRGB Combine & Narrowband Mixer (`ChannelOperationsAlgorithm`)**:
  - `split_rgb` extracts `R`, `G`, `B` (and optional Rec.709 `L`) grayscale images; `split_cfa` splits raw Bayer CFA (`RGGB`/`BGGR`/`GRBG`/`GBRG`) into 4 half-resolution `R`, `G1`, `G2`, `B` planes.
  - `combine_lrgb` combines grayscale `R`, `G`, `B`, and optional `L` channels with per-channel multipliers, luminance blending, saturation control, and optional Rousseeuw-Sn `linear_fit` channel matching.
  - `palette_mix` composes narrowband `SII`/`Ha`/`OIII` channels using `sho`, `hoo`, `hos`, `ohs`, dynamic non-linear `foraxx`, or a custom 3×3 row-normalized matrix with optional luminance injection and live preview.
- **Constellation Matching (`ConstellationMatcher`)**:
  - Builds k-nearest-neighbor triangle descriptors (`kNearest=7`) and matches candidate star constellations with RANSAC to solve similarity or 6-parameter affine transforms robustly across meridian flips and outliers. When `allowScaleChange=true` (with `useAffine=true`), triangle-ratio RANSAC solves an exact 3-point affine hypothesis across arbitrary scale ratios (`0.15×..6.5×`) and mirror flips for cross-rig / cross-scale frame alignment.
- **Postprocessing Frame Alignment (`FrameAlignmentAlgorithm`)**:
  - Transforms a moving Grayscale or RGB target image into the exact pixel grid, dimensions, and WCS metadata of a reference Grayscale or RGB image for downstream combination (PixelMath, LRGB/SHO mixing, blending).
  - Supports `method=auto|wcs|constellation`:
    - **WCS Reprojection (`wcs`)**: Pre-parses both images' TAN / TAN-SIP astrometric solutions (`CD`, `PC+CDELT`, `CDELT+CROTA2`, or summary scale/rotation + forward/inverse SIP polynomials) into 3D tangent-plane unit basis vectors (`WcsModel::pixelToRay` / `rayToPixel`) for zero-trig per-pixel backward reprojection with Newton-Raphson exact SIP inversion (`Warping::warpGrayscaleWithMapper` / `warpRGBWithMapper`).
    - **Constellation Matching (`constellation`)**: Detects stars on equal-weight luminance buffers (`StarFinder::findStars`), solves an `affine` (with optional `allow_scale_change`) or `rigid` transform via `ConstellationMatcher::match`, and warps directly into the reference canvas (`Warping::warpGrayscaleToSize` / `warpRGBToSize`).
  - Supports `lanczos3` (default), `lanczos4`, `bicubic`, and `bilinear` interpolation, `fill_mode=zero|nan` for out-of-bounds pixels, and inherits the reference image's WCS metadata onto the output image.
- **Image Operations (`ImageOperations`)**:
  - Provides deep-copy cloning (`cloneImageVariant`), vertical/horizontal flips, 90°/180° rotations, cropping, and `findLargestBoundingRectangle()` for NaN-free auto-cropping of rotated/dithered stacks.
- **RC-Astro CLI Integration (`RcAstroClient` & `RcAstroAlgorithm`)**:
  - Discovers installed products via `rc-astro --json` and per-product schema v6 (`rc-astro <product> --json`), streaming NDJSON progress updates over a temp FITS round-trip, preserving `ImageMetadata` and operation history, and registering companion multi-output images (e.g., star-only masks from StarXTerminator).

---

## 10. Masking Subsystem & Range Mask Generation (`RangeMaskAlgorithm`)

- **Universal Mask Enforcement (`Algorithm::executeWithMask` & `Algorithm::supportsMask`)**:
  - Pixel-modifying algorithms default to `supportsMask() == true`; geometric, metadata-only, and batch/structural algorithms (`Calibration`, `Debayer`, `StarFinding`, `Register`, `Align`, `Stacking`, `Platesolve`, `ChannelOperations`, `RangeMask`, `FrameAlignment`) opt out (`supportsMask() == false`).
  - When an in-place operation runs on a target image with an enabled mask in `WorkspaceRegistry`, `Algorithm::executeWithMask()` clones the pre-operation image, executes the algorithm, and blends pre- and post-operation pixels via `MaskUtils::blendImageWithMask()` (`1.0` = fully editable, `0.0` = protected, inverted flips weight to `1 - m`).
  - Direct UI apply paths (`StretchingDialog::onApplyClicked`) and legacy PCL runs (`MainWindow::executePCLProcessOnActiveImage`) apply the same post-process mask blend.
- **Range Mask Generator (`RangeMaskAlgorithm`)**:
  - Computes normalized `[0, 1]` scalar quantity buffers (`luminance`, CIE `lightness`, HSV `saturation`, `chroma`, `hue` with wrap-around interval support when `lower_limit > upper_limit`, `red`/`green`/`blue`, and Sobel `gradient` normalized by 99.5th percentile).
  - Evaluates range selection with C1 smoothstep `fuzziness` roll-off, optional `screening` (multiplying by the quantity), `invert`, separable OpenMP Gaussian `smoothness` (`sigma` in pixels), and optional `apply_as_mask` auto-attachment.


