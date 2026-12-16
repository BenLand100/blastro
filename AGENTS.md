# BLastro Developer & AI Agent Guide

Welcome to the BLastro developer documentation. This file is the single canonical orientation guide for both human contributors and AI coding assistants. Detailed subsystem specifications live in [`docs/`](docs/) using the **Open Knowledge Format (OKF)**.

---

## Project Layout & Module Responsibilities

| Location | CMake Target | Primary Responsibility | Allowed Dependencies |
| :--- | :--- | :--- | :--- |
| `core/` | `blastro_core` | Data structures (`ImageBuffer`, `GrayscaleImage`, `RGBImage`, `ImageBatch`, `ImageMetadata`), `WorkspaceRegistry`, `PCLBridge` / `PCLStubs`, `MathUtils`, `Logger`, `Preferences`, `ProjectDataSerializer`, `TempDirectory` | `Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets` (for `PCLBridge` UI mocking), `dl` |
| `io/` | `blastro_io` | FITS and standard image readers/writers (`FitsIO`, `QtImageIO`, `ImageReader`, `ImageWriter`) | `blastro_core`, `Qt6::Gui`, CCfits, cfitsio |
| `algorithms/` | `blastro_algorithms` | Astronomical processing (`CalibrationAlgorithm`, `DebayerAlgorithm`, `StarFinder`, `RegisterAlgorithm`, `AlignAlgorithm`, `StackingAlgorithm`, `BackgroundExtractor`, `StretchingAlgorithm`, `ColorCalibrationAlgorithm`, `PlatesolveAlgorithm`, `PixelMathAlgorithm`, `PreprocessingPipeline`, `Warping`) | `blastro_core`, `blastro_io`, `OpenMP::OpenMP_CXX`, `Qt6::Network` |
| `ui/` | `blastro_ui` | Qt MDI Workspace (`MainWindow`, `WorkspaceArea`, `ImageView`, `WorkspaceImageWindow`), `AlgorithmDialog` subclasses, `PreprocessingWizardDialog`, `LogWindow`, `PreferencesWindow`, `UpdateManagerDialog`, `ProjectUISerializer` | `blastro_core`, `blastro_algorithms`, `blastro_io`, `Qt6::Core`, `Qt6::Gui`, `Qt6::Widgets`, `Qt6::Network` |
| `main.cpp` | `blastro` (executable) | Application entry point, CLI parsing (`-i`/`--image`, `-p`/`--project`, `-s`/`--session`, `-n`/`--no-restore`, `--run-algo`, `--run-pcl`, `--run-workflow`, `--opts`, `-e`/`--exit`), startup bootstrap | All libraries above |
| `tests/` | `test_algorithms`, `test_ui_workflows`, `test_pcc` | C++ unit and integration tests (`test_algorithms` and `test_ui_workflows` run offline via `ctest`; `test_pcc` tests live Gaia/APASS TAP queries on a WCS-solved FITS file) | `blastro_core`, `blastro_algorithms`, `blastro_io`, `blastro_ui`, Qt6, OpenMP |
| `tools/` | *(Python CLI)* | Reusable developer & diagnostic utilities (e.g., `fits_inspect.py` for FITS header & per-channel statistics) | Python 3 stdlib |

---

## Critical Architectural Invariants (DO NOT VIOLATE)

1. **Strict Dependency Hierarchy**:
   - `core/` MUST NEVER include headers from `algorithms/`, `io/`, or `ui/`.
   - `algorithms/` and `io/` depend on `core/` (and `algorithms/` may depend on `io/`), but MUST NEVER depend on `ui/`.
   - `ui/` depends on `core/`, `io/`, and `algorithms/`.
   - *Note*: `blastro_core` currently links `Qt6::Widgets` only because `PCLBridge` implements PCL GUI widget mocks. Do not introduce new `Qt6::Widgets` dependencies into other `core/` classes.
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

# Run all offline unit and end-to-end UI workflow tests (OSC + MONO)
ctest --output-on-failure

# Or run individual test binaries directly
./test_algorithms
./test_ui_workflows ./blastro

# Optional: run online photometric/spectral calibration test (requires a WCS-solved FITS file & network)
./test_pcc /path/to/solved_image.fit

# Launch the application
./blastro
```

---

## Open Knowledge Format (OKF) Documentation Index

| Knowledge File | Type | Description |
| :--- | :--- | :--- |
| [`docs/usage.md`](docs/usage.md) | `guide` | End-user guide: viewport/batch controls, stretching, background extraction, color calibration, PPW, projects, CLI flags, and PCL plugin setup. |
| [`docs/architecture.md`](docs/architecture.md) | `architecture` | Core data structures (`ImageBuffer`), 32-byte memory alignment, OpenMP concurrency rules, and `WorkspaceRegistry` thread safety. |
| [`docs/ui_guidelines.md`](docs/ui_guidelines.md) | `ui` | MDI subwindow lifecycles, Live LUT & Manual preview recipes, dialog sizing rules, and `AlgorithmDialog` base class helpers. |
| [`docs/algorithms.md`](docs/algorithms.md) | `algorithm` | StarFinder optimizations, Stacking & Drizzle `NaN` handling rules, affine alignment, Astrometry WCS metadata, PixelMath, and Color Calibration (Auto/PCC/SPCC/Manual). |
| [`docs/preprocessing_pipeline.md`](docs/preprocessing_pipeline.md) | `pipeline` | Automated Preprocessing Pipeline (PPW) staged execution, calibration matching, mutual stack alignment, and output suffix auto-generation. |
| [`docs/pcl_bridge.md`](docs/pcl_bridge.md) | `plugin` | PixInsight PCL C++ ABI bridge, dynamic stubs, ANSI terminal output parsing, and third-party repository package manager. |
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
- [ ] `cmake --build build -j$(nproc)` builds cleanly and `./build/test_algorithms` passes.
