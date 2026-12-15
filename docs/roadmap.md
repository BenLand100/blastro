---
type: roadmap
title: BLastro Roadmap and Immediate Improvements
description: Prioritized immediate technical improvements identified via codebase audit alongside planned features and open TODOs.
tags: [roadmap, todo, tech-debt, stability, architecture]
resource: .
timestamp: 2026-12-15T14:30:00Z
---

# BLastro Roadmap & Immediate Improvements

This document tracks high-priority issues that need immediate attention as well as planned medium- and long-term features.

---

## 1. Technical Debt & Architectural Improvements

### Completed (Recent Audit Fixes)
- **Exit teardown & PCL thread safety**: `MainWindow::closeEvent()` now destroys persistent PCL subwindows before unloading PCL modules, and `PCLBridge` joins tracked worker threads before `dlclose`.
- **Logging & CLI**: Installed `blastroMessageHandler` in `main.cpp` (with clean teardown), fixed stale CLI checks in `closeEvent()`, fixed `addPCLProcessToMenu()` separator insertion, and eliminated the startup window geometry jump.
- **Build, CTest & Portability**: Enabled `-Wall -Wextra` (`/W4`), guarded `__PCL_LINUX`/`__PCL_MACOSX`/`__PCL_WINDOWS`, wired up CTest (`test_algorithms`), fixed Qt6 `QCheckBox::checkStateChanged` deprecations, moved `test_algorithms` FITS outputs to the system temp directory, and replaced `curl` + hardcoded Linux filtering in `UpdateManagerDialog` with `Qt6::Network` and dynamic OS/arch matching.
- **Hot Loops & Conventions**: Replaced `pixel()`/`setPixel()` in `StackingAlgorithm.cpp` patch copying with contiguous `std::memcpy` and fixed the relative include in `ui/StretchingDialog.cpp`.
- **End-to-End UI Workflow Automation & Meridian-Flip Registration**: Added `WorkflowRunner` (`--run-workflow <json>`), `test_ui_workflows` (OSC + MONO in CTest), fixed the `WorkspaceArea::~WorkspaceArea()` use-after-destroy exit crash, and upgraded `ConstellationMatcher` with coarse-bin Hough voting, global full-frame re-matching, and binary-searched triangle RANSAC (verified on real 6248×4176 meridian-flipped Sh2-261 data).

### Remaining Architectural Debt
- **Eliminate compiler warnings surfaced by `-Wall -Wextra`**: Clean up remaining unused-variable / unused-parameter / sign-compare warnings across legacy files.
- **Modularize oversized monolithic files**:
  - `core/PCLBridge.cpp` (~6,600 lines), `ui/PreprocessingWizardDialog.cpp` (~2,720 lines), `ui/MainWindow.cpp` (~2,620 lines), and `tests/test_algorithms.cpp` (~2,500 lines) would benefit from splitting by subsystem/concern.
  - Separate PCL UI widget mocks out of `blastro_core` so `blastro_core` no longer depends on `Qt6::Widgets`.

---

## 2. Planned Features & Open TODOs

### Core & Algorithms
- **XISF 1.0 Reader (`io/XisfIO`) — Next Session Bootstrap Spec**:
  - **Goal**: Read monolithic `.xisf` files natively across BLastro (single-image open, `ImageBatch`, and PPW calibration masters such as PixInsight WBPP `masterDark_*.xisf` / `masterFlat_*.xisf` / `masterBias_*.xisf`).
  - **Binary Monolithic Format (XISF 1.0 open spec)**:
    1. 8-byte ASCII signature: `"XISF0100"`.
    2. 4-byte little-endian `uint32` XML header length (`hdrLen`), followed by 4-byte reserved (`0`).
    3. `hdrLen` bytes of UTF-8 XML (`<xisf version="1.0">`) parseable with `QXmlStreamReader` (`Qt6::Core`, zero new required dependencies).
  - **XML `<Image>` Parsing**:
    - PixInsight WBPP masters contain multiple `<Image>` tags (`id="integration"`, `rejection_low`, `rejection_high`, `rejection_count`). Default to the first `<Image>` (or `id="integration"` if present).
    - Parse attributes:
      - `geometry="W:H:C"` (1 channel -> `GrayscaleImage`, 3 channels -> `RGBImage`).
      - `sampleFormat`: `Float32`, `Float64`, `UInt8`, `UInt16`, `UInt32` (normalize integers to `[0, 1]` using `bounds` or type max; respect `byteOrder="big"` if set, default `"little"`).
      - `pixelStorage`: `"Planar"` (default, contiguous plane-by-plane) or `"Normal"` (interleaved RGB).
      - `location`: `"attachment:<offset>:<size>"` (most common) or `"embedded"` (base64 text child).
      - `compression`: optional `"<codec>:<uncompressedSize>[:<itemSize>]"` where codec is `zlib`, `zlib+sh`, `lz4`, `lz4+sh`, `lz4hc`, `lz4hc+sh`, `zstd`, `zstd+sh`. Implement uncompressed + `zlib` / `zlib+sh` (byte-unshuffling by `itemSize`) first using `zlib` / `qUncompress`; optionally link `liblz4` / `libzstd` if found in CMake.
  - **Metadata & Header-Only Fast Path**:
    - Parse `<FITSKeyword name="..." value="..." comment="..."/>` children into `ImageMetadata::fitsKeywords`, populating `exposureTime`, `gain`, `filter`, and WCS fields (`CRVAL1/2`, `CRPIX1/2`, `CD*`, `CROTA2`) just like `FitsIO`.
    - Also inspect `<Image imageType="...">` (e.g., `"MasterDark"`, `"MasterFlat"`, `"MasterBias"`) and `<Property id="Instrument:FrameExposureTime" ...>` as fallbacks when FITS keywords are absent.
    - Provide a lightweight `readHeaderOnly(filepath)` helper (reads only the 16-byte header + `hdrLen` XML, skipping the 100+ MB pixel payload) for fast PPW file scanning and grouping.
  - **Integration Touchpoints**:
    1. `io/XisfIO.h`, `io/XisfIO.cpp` (implementing `ImageReader`), added to `io/CMakeLists.txt`.
    2. `io/ImageReader.cpp`: register `XisfIO` for `.xisf` extension dispatch.
    3. `algorithms/PreprocessingPipeline.cpp` (`groupFiles()` and calibration/stacking loaders): use `ImageReader` / `XisfIO::readHeaderOnly()` instead of assuming `FitsIO` everywhere; recognize `Master Dark` / `Master Flat` / `Master Bias` in `IMAGETYP` (note: a single master dark/flat/bias file should be usable directly as a master without re-stacking!).
    4. `ui/PreprocessingWizardDialog.cpp` (`onAddFiles`, `onAddDirectories`, `addInputDirectory`, `addFilesList`): include `*.xisf` in file filters and header scanning.
    5. `ui/MainWindow.cpp`: include `*.xisf` in Open File / Open Batch dialogs.
    6. `tests/test_algorithms.cpp`: add unit tests writing synthetic monolithic XISF 1.0 files (uncompressed Float32 Gray/RGB + `zlib+sh` compressed + `<FITSKeyword>` metadata) and verifying `XisfIO` round-trip + PPW master dark matching.
    7. Real-data verification: add `masters/masterDark_*.xisf` to `tests/workflows/sh2_261_mono.json` and verify dark calibration runs end-to-end.
- **Autocrop Border Audit**: Investigate why `autocrop: true` on mutually-aligned 6248×4176 (1.5× upscaled to 9372×6264) Sh2-261 stacks left `0.02%–0.60%` NaN border pixels uncropped.
- **OSC Workflow End-to-End Verification**: Run the automated OSC workflow (`tests/workflows/osc_example.json`) on real raw OSC telescope data (calibration, sparse debayer, drizzle, color calibration).
- **Drizzle Pixel Rejection Audit**: Verify sigma-clipping rejection with drizzle enabled (e.g., satellite trail rejection in Lion Nebula SII 18-frame stack at $2.5\sigma$).
- **Algorithm Parameter Schema & Documentation**: Formalize algorithm settings definitions, validation, and user-facing descriptions so UI and docs stay automatically aligned.
- **Scripting Interface**: Add a scripting/automation layer to chain algorithms and image manipulations with conditional logic.

### UI & UX
- **Algorithm & PCL Presets System**:
  - Store and recall named parameter presets for native `AlgorithmDialog`s and PCL processes.
  - Maintain a workspace-level preset cache persisted inside projects, plus a Presets menu to import/export presets independently of image data.
  - Allow the Preprocessing Wizard to select from saved algorithm presets.
- **Undo/Redo Hardening**: Extend and stabilize Undo/Redo across all mutations, especially in-place PCL module executions.

### PCL Bridge
- Continue implementing required unimplemented PCL API functions as third-party plugins exercise them.
- Audit uncalled PCL initialization hooks to determine which modules rely on them.
