---
type: roadmap
title: BLastro Roadmap and Immediate Improvements
description: Prioritized immediate technical improvements identified via codebase audit alongside planned features and open TODOs.
tags: [roadmap, todo, tech-debt, stability, architecture]
resource: .
timestamp: 2026-12-16T19:05:00Z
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
- **XISF 1.0 Reader & Writer (`io/XisfIO`) & Direct Calibration Master Support**: Implemented native monolithic `.xisf` reading (multi-`<Image>` `id="integration"` selection, `UInt8`/`UInt16`/`UInt32`/`UInt64`/`Float32`/`Float64`, `Planar`/`Normal` storage, `attachment`/`embedded`/`inline` locations, uncompressed + `zlib`/`zlib+sh` + optional `liblz4`/`libzstd` + byte unshuffling, `<FITSKeyword>`/`<Property>` metadata, and fast `readHeaderOnly()`) and Float32 `zlib+sh` writing via **Save Image As**, unified `ImageReader` auto-dispatch across `MainWindow`, `PreprocessingWizardDialog`, `PreprocessingPipeline`, and `StackingAlgorithm`, added direct loading of single-file pre-built Master Bias/Dark/Flat files without re-stacking, and added unit tests in `test_algorithms`.
- **Real-Data Mono & OSC Workflows, StageCache, Local SPCC Catalogs & PPW Frame Review**: Verified real-data Mono XISF master dark calibration (`sh2_261_mono.json`, `sh2_261_mono_drizzle.json`) and real-data OSC pipelines (`sh2_190_osc.json` Auto CC, `sh2_190_osc_drizzle.json` Drizzle + Platesolve + SPCC); added persistent `StageCache` with `{workdir}/process` expansion, local/HTTP Range Siril Gaia DR3/SPCC catalog support, FITS metadata preservation across RGB drizzle/stacking/stretching, platesolve hint auto-sampling, and PPW manual frame review with non-destructive outlier flags and best-frame stacking reference selection.
- **Zero-Warning Clean Build (`-Wall -Wextra`)**: Eliminated all 143 compiler warnings across 20 files (`-Wreorder`, `-Wunused-but-set-variable`, `-Wunused-variable`, `-Wunused-function`, `-Wsign-compare`, `-Wmisleading-indentation`, and ABI-mandated `-Wunused-parameter`).
- **Modularization & `blastro_pcl` Extraction**:
  - Extracted the PCL bridge into a top-level `pcl/` module (`blastro_pcl`), split `PCLBridge.cpp` into `pcl/PCLBridge.cpp`, `pcl/PCLCoreMocks.cpp`, and `pcl/PCLWidgetMocks.cpp`, and removed `Qt6::Widgets` and `${CMAKE_DL_LIBS}` from `blastro_core`.
  - Split `ui/PreprocessingWizardDialog.cpp` into `PreprocessingWizardDialog.cpp`, `PpwControlTab.cpp`, `PpwFilesAndPreview.cpp`, `PpwFrameSelection.cpp`, and `PpwExecution.cpp`.
  - Split `ui/MainWindow.cpp` into `MainWindow.cpp`, `MainWindowExecution.cpp`, `MainWindowImageOps.cpp`, and `MainWindowProject.cpp`.
  - Split `tests/test_algorithms.cpp` into 5 focused CTest suites under `tests/CMakeLists.txt` (`test_registration_alignment`, `test_calibration_stacking`, `test_processing_algorithms`, `test_preprocessing_io` — all headless — plus `test_pcl_bridge`), sharing `tests/TestCommon.h`, and added local test configuration (`tests/test_config.example.json` / gitignored `tests/test_config.local.json`), `tools/fits_crop.py`, and headless real-sky `test_pcc` (`solve-field` + local Siril Gaia DR3 PCC/SPCC) in CTest.

### Remaining Architectural Debt
*(None — all items from the codebase audit have been resolved.)*

---

## 2. Planned Features & Open TODOs

### Core & Algorithms
- **Drizzle Pixel Rejection Audit**:
  - Audit and fix pixel rejection interactions with drizzle weights in `algorithms/StackingAlgorithm.cpp` (specifically: `quantile` rejection currently sorts/slices `threadActiveValues` without reordering/slicing `threadActiveWeights`, and `winsorized_sigma` clamps rather than rejecting outliers after robust sigma estimation).
  - Add synthetic satellite-trail drizzle rejection unit tests in `tests/test_calibration_stacking.cpp` and verify on real data (e.g., Lion Nebula SII 18-frame stack at $2.5\sigma$).
- **CFA Sparse Drizzle (Optional OSC Enhancement)**: *(Real-data OSC calibration, debayer, drizzle, platesolve, and Auto/SPCC color calibration are now verified; true un-debayered Bayer/CFA sparse drizzle remains a future enhancement if needed.)*
- **Algorithm Parameter Schema & Documentation**: Formalize algorithm settings definitions, validation, and user-facing descriptions so UI and docs stay automatically aligned.
- **General Scriptable Pipeline (`WorkflowRunner` Evolution)**:
  - Evolve `WorkflowRunner` (`--run-workflow <json>`) from its current hardcoded `PPW -> ColorCalib -> Autostretch -> Export` state machine into a general composable pipeline driven by an ordered `steps` array (while keeping backward compatibility with the existing `ppw` + `post_steps` schema).
  - Support step types for `load` / `save`, `ppw` (binding produced master names to variables), arbitrary built-in `algorithm` dispatch via `AlgorithmWorker` / `executeAlgorithmSlot` (all 11 core algorithms), `foreach` iteration over workspace items/masters, conditional logic, and eventually `pcl` plugin execution.
  - Move/expose dialog-only auto-parameter helpers (e.g., `StretchingDialog::runAutomatedAutostretch`, `ColorCalibrationDialog::runAutomatedCalibration`) inside the core `Algorithm::execute()` configuration layer so every step is reproducible headlessly without relying on UI dialog helpers (and optionally extract a pure headless pipeline runner into `algorithms/`).
  - **Shared Configuration Parameters & Presets Integration**: Align pipeline step configuration maps with the **Algorithm Parameter Schema** and **Algorithm & PCL Presets System** below—allowing workflow steps to reference named presets (with optional inline parameter overrides) and enabling users to export configured dialog/preset sequences as reusable workflow scripts.

### UI & UX
- **Algorithm & PCL Presets System**:
  - Store and recall named parameter presets for native `AlgorithmDialog`s and PCL processes.
  - Maintain a workspace-level preset cache persisted inside projects, plus a Presets menu to import/export presets independently of image data.
  - Allow the Preprocessing Wizard and **General Scriptable Pipeline** workflow steps to select and override saved algorithm/PCL presets.
- **Undo/Redo Hardening**: Extend and stabilize Undo/Redo across all mutations, especially in-place PCL module executions.

### PCL Bridge
- Continue implementing required unimplemented PCL API functions as third-party plugins exercise them.
- Audit uncalled PCL initialization hooks to determine which modules rely on them.
