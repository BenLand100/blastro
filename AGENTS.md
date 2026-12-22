# BLastro Developer & AI Agent Guide

Welcome to the BLastro developer documentation. This file is the single canonical orientation guide for both human contributors and AI coding assistants. Detailed subsystem specifications live in [`docs/`](docs/) using the **Open Knowledge Format (OKF)**.

---

## Project Layout & Module Responsibilities

| Location | CMake Target | Primary Responsibility | Allowed Dependencies |
| :--- | :--- | :--- | :--- |
| `core/` | `blastro_core` | Data structures (`ImageBuffer`, `GrayscaleImage`, `RGBImage`, `ImageBatch`, `ImageMetadata`, `Star`), `WorkspaceRegistry`, `MathUtils`, `Logger`, `Preferences`, `ParameterSchema`, `PresetRegistry`, `OperationHistory`, `ProjectDataSerializer`, `TempDirectory`, `StageCache` | `Qt6::Core`, `Qt6::Gui`, `OpenMP::OpenMP_CXX` |
| `pcl/` | `blastro_pcl` | PixInsight PCL C++ ABI bridge (`PCLApiDefs.h`, `PCLBridge`, `PCLCoreMocks`, `PCLWidgetMocks`, `PCLStubs`) | `blastro_core`, `Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets`, `dl` |
| `io/` | `blastro_io` | FITS, XISF, TIFF, and standard image readers/writers (`FitsIO`, `XisfIO`, `TiffIO`, `QtImageIO`, `ImageReader`, `ImageWriter`) | `blastro_core`, `Qt6::Gui`, cfitsio, *(optional: `libtiff`, `lz4`, `zstd`)* |
| `algorithms/` | `blastro_algorithms` | Astronomical processing (`Algorithm`, `CalibrationAlgorithm`, `DebayerAlgorithm`, `StarFinder`, `StarFindingAlgorithm`, `ConstellationMatcher`, `RegisterAlgorithm`, `AlignAlgorithm`, `FrameAlignmentAlgorithm`, `StackingAlgorithm`, `BackgroundExtractor`, `BackgroundExtractionAlgorithm`, `StretchingAlgorithm`, `StretchingAlgorithmWrapper`, `ColorCalibrationAlgorithm`, `SCNRAlgorithm`, `ChannelOperationsAlgorithm`, `RangeMaskAlgorithm`, `PlatesolveAlgorithm`, `PixelMathAlgorithm`, `ImageOperations`, `ExternalCliUtils`, `RcAstroClient`, `RcAstroAlgorithm`, `StarNetClient`, `StarNetAlgorithm`, `GraXpertClient`, `GraXpertAlgorithm`, `PreprocessingPipeline`, `Warping`, `SirilCatalogReader`, `SirilSpccDatabase`) | `blastro_core`, `blastro_io`, `OpenMP::OpenMP_CXX`, `Qt6::Network` |
| `ui/` | `blastro_ui` | Qt MDI Workspace (`MainWindow`, `MainWindowExecution`, `MainWindowImageOps`, `MainWindowProject`, `WorkspaceArea`, `ImageView`, `WorkspaceImageWindow`, `BatchImageWidget`), `AlgorithmDialog` subclasses (including `SCNRDialog`, `ChannelOperationsDialog`, `RangeMaskDialog`, `FrameAlignmentDialog`, and dynamic `RcAstroDialog`), `PreprocessingWizardDialog` (`PpwControlTab`, `PpwFilesAndPreview`, `PpwFrameSelection`, `PpwExecution`), `WorkflowRunner`, `WorkflowDialog`, `HistoryDialog`, `BatchFilterDialog`, `ExportImageDialog`, `PresetBar`, `StatsPlotWidget`, `PCCResultsWindow`, stretch widgets (`HistogramBaseWidget`, `HtWidget`, `GhsWidget`, `CurvesWidget`), `LogWindow`, `PreferencesWindow`, `UpdateManagerDialog`, `ProjectUISerializer` | `blastro_core`, `blastro_pcl`, `blastro_algorithms`, `blastro_io`, `Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets`, `Qt6::Network` |
| `main.cpp` | `blastro` (executable) | Application entry point, CLI parsing (`-i`/`--image`, `-p`/`--project`, `-s`/`--session`, `-n`/`--no-restore`, `-f`/`--fullscreen`, `--run-algo`, `--run-pcl`, `--run-workflow`, `--opts`, `--process-dir`, `--clean-cache`, `--test-register`/`--ref-idx`/`--method`, `-e`/`--exit`), startup bootstrap | All libraries above |
| `tests/` | `test_registration_alignment`, `test_calibration_stacking`, `test_processing_algorithms`, `test_preprocessing_io`, `test_pcl_bridge`, `test_ui_workflows`, `test_pcc` | Focused CTest suites (`test_registration_alignment`, `test_calibration_stacking`, `test_processing_algorithms`, `test_preprocessing_io` are headless; `test_pcl_bridge` tests the PCL UI bridge offscreen; `test_ui_workflows` runs OSC + MONO end-to-end; `test_pcc` runs real-sky `solve-field` + local Siril Gaia DR3 PCC/SPCC using `tests/test_config.local.json` + `tests/reference/` and skips cleanly if unconfigured) | Headless suites: `blastro_core`, `blastro_io`, `blastro_algorithms`, `Qt6::Core`, `Qt6::Gui`, `Qt6::Network`, OpenMP; `test_pcl_bridge`: `blastro_core`, `blastro_pcl`, `Qt6::Widgets` |
| `tools/` | *(Python CLI)* | Reusable developer & diagnostic utilities (e.g., `fits_inspect.py` for FITS header & per-channel statistics) | Python 3 stdlib |

---

## Critical Architectural Invariants (DO NOT VIOLATE)

1. **Strict Dependency Hierarchy**:
   - `core/` MUST NEVER include headers from `pcl/`, `algorithms/`, `io/`, or `ui/`, and MUST NEVER depend on `Qt6::Widgets`.
   - `pcl/` depends on `core/` (and `Qt6::Widgets` / `dl` for PCL UI mocking and dynamic loading), but MUST NEVER depend on `io/`, `algorithms/`, or `ui/`.
   - `algorithms/` and `io/` depend on `core/` (and `algorithms/` may depend on `io/`), but MUST NEVER depend on `pcl/` or `ui/`.
   - `ui/` depends on `core/`, `pcl/`, `io/`, and `algorithms/`.
2. **Canonical Include Paths**:
   - Always include project headers with their module prefix: `#include "core/GrayscaleImage.h"`, `#include "io/ImageReader.h"`, `#include "algorithms/StarFinder.h"`.
   - Never use relative `../` include paths.
3. **High-Performance Pixel Loops**:
   - NEVER call bounds-checked `buffer->pixel(x, y)` or `buffer->setPixel(x, y, val)` inside full-image nested loops.
   - ALWAYS fetch the raw `float* data = buffer->data();` pointer and iterate contiguously with OpenMP (`#pragma omp parallel for`).
4. **WorkspaceRegistry Mutex & Thread Safety**:
   - `WorkspaceRegistry` protects its map with `std::lock_guard<std::mutex>`.
   - Callback notifications (`m_onRegister`, `m_onUnregister`, `m_onRename`) MUST be invoked **outside** registry locks to prevent recursive deadlocks.
   - GUI updates triggered by registry events MUST be marshaled to the main thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`.
5. **MDI Subwindow Lifecycle**:
   - **Persistent Dialogs** (`AlgorithmDialog` subclasses, `PreprocessingWizardDialog`, `LogWindow`, PCL Process Interface subwindows): Created with `WA_DeleteOnClose = false`. Reopening requires calling `show()` on **both** the inner widget and the `QMdiSubWindow` wrapper to prevent the hidden-child gray-box bug.
   - **Transient Windows** (`WorkspaceImageWindow`, `PreferencesWindow`): Created with `WA_DeleteOnClose = true` and destroyed on close.
6. **Documentation & UI Synchronization (Core Project Drive)**:
   - Keeping the OKF documentation in `docs/` accurate is a **core project drive**, equal in priority to keeping manual algorithm dialogs and the Preprocessing Wizard in sync with underlying algorithm changes. Whenever algorithm parameters, execution stages, CLI flags, or architecture models change, update the corresponding `docs/` files and UIs in the same change.
7. **Reusable Python Tools Over One-Off Scripts**:
   - Instead of building ad-hoc one-off `python3 -c` scripts for data inspection, diagnostics, or log analysis, create general, reusable executable (`chmod +x` with `#!/usr/bin/env python3`) Python CLI tools in `tools/`, invoke them directly, and document them in [`docs/tools.md`](docs/tools.md).

---

## Build & Test Commands

BLastro uses CMake 3.16+ with `CMAKE_EXPORT_COMPILE_COMMANDS ON` (generating `build/compile_commands.json`).

```bash
# Configure and build
mkdir -p build && cd build
cmake ..
cmake --build . -j$(nproc)

# Run all unit, integration, and end-to-end UI workflow tests in parallel (7 CTest suites)
ctest --output-on-failure -j$(nproc)

# Or run individual test binaries directly
./tests/test_registration_alignment
./tests/test_calibration_stacking
./tests/test_processing_algorithms
./tests/test_preprocessing_io
./tests/test_pcl_bridge
./tests/test_ui_workflows ./blastro
./tests/test_pcc                     # Uses tests/test_config.local.json + tests/reference/ (pass --online to also run APASS)

# Launch the application
./blastro
```

---

## Open Knowledge Format (OKF) Documentation Index

| Knowledge File | Type | Description |
| :--- | :--- | :--- |
| [`docs/installation.md`](docs/installation.md) | `guide` | Prebuilt release installation (Linux AppImage/`.deb`/tarball, macOS `arm64` `.dmg`, Windows installer/zip), Gentoo ebuild, and platform source build instructions. |
| [`docs/usage.md`](docs/usage.md) | `guide` | End-user guide: viewport/batch controls, stretching, background extraction, color calibration, PPW, projects, CLI flags, and PCL plugin setup. |
| [`docs/architecture.md`](docs/architecture.md) | `architecture` | Core data structures (`ImageBuffer`), 32-byte memory alignment, OpenMP concurrency rules, and `WorkspaceRegistry` thread safety. |
| [`docs/ui_guidelines.md`](docs/ui_guidelines.md) | `ui` | MDI subwindow lifecycles, Live LUT & Manual preview recipes, dialog sizing rules, and `AlgorithmDialog` base class helpers. |
| [`docs/algorithms.md`](docs/algorithms.md) | `algorithm` | StarFinder optimizations, Stacking & Drizzle `NaN` handling rules, affine alignment, Astrometry WCS metadata, PixelMath, and Color Calibration (Auto/PCC/SPCC/Manual). |
| [`docs/preprocessing_pipeline.md`](docs/preprocessing_pipeline.md) | `pipeline` | Automated Preprocessing Pipeline (PPW) staged execution, calibration matching, mutual stack alignment, and output suffix auto-generation. |
| [`docs/pcl_bridge.md`](docs/pcl_bridge.md) | `plugin` | PixInsight PCL C++ ABI bridge, dynamic stubs, ANSI terminal output parsing, and third-party repository package manager. |
| [`docs/external_integrations.md`](docs/external_integrations.md) | `design` | Research and integration blueprint for optional external CLI tools (StarNet2 / legacy StarNet++ and GraXpert) and cross-platform compatibility matrix. |
| [`docs/cli_plugin_protocol.md`](docs/cli_plugin_protocol.md) | `plugin` | Schema-driven third-party CLI plugin protocol specification (wire-compatible with RC-Astro CLI v6 JSON schema & NDJSON streaming). |
| [`docs/tools.md`](docs/tools.md) | `tools` | Reusable Python diagnostic and inspection CLI tools in `tools/`. |
| [`docs/roadmap.md`](docs/roadmap.md) | `roadmap` | Planned features, open TODOs, and prioritized technical debt / immediate improvements. |

---

## Contribution Checklist

Before submitting changes:
- [ ] Header includes use canonical module prefixes (`#include "core/..."`, `#include "algorithms/..."`, etc.).
- [ ] Full-image processing loops use raw `float*` pointers parallelized with `#pragma omp parallel for`.
- [ ] Module dependency hierarchy is respected (`core` -> none; `io`/`algorithms` -> no `ui`).
- [ ] Background worker threads never touch Qt GUI widgets directly.
- [ ] New algorithm parameters are exposed with sane defaults in both manual dialogs and Preprocessing Wizard controls (where applicable).
- [ ] Relevant OKF files in `docs/` are updated to match code/UI changes.
- [ ] `cmake --build build -j$(nproc)` builds with zero warnings and `ctest --test-dir build --output-on-failure -j$(nproc)` passes.
