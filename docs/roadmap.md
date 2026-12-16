---
type: roadmap
title: BLastro Roadmap and Immediate Improvements
description: Prioritized immediate technical improvements identified via codebase audit alongside planned features and open TODOs.
tags: [roadmap, todo, tech-debt, stability, architecture]
resource: .
timestamp: 2026-12-15T21:01:00Z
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

### Remaining Architectural Debt
- **Eliminate compiler warnings surfaced by `-Wall -Wextra`**: Clean up remaining unused-variable / unused-parameter / sign-compare warnings across legacy files.
- **Modularize oversized monolithic files**:
  - `core/PCLBridge.cpp` (~6,600 lines), `ui/PreprocessingWizardDialog.cpp` (~2,720 lines), `ui/MainWindow.cpp` (~2,620 lines), and `tests/test_algorithms.cpp` (~2,500 lines) would benefit from splitting by subsystem/concern.
  - Separate PCL UI widget mocks out of `blastro_core` so `blastro_core` no longer depends on `Qt6::Widgets`.

---

## 2. Planned Features & Open TODOs

### Core & Algorithms
- **XISF Real-Data Workflow Verification**: Add external `masters/masterDark_*.xisf` to `tests/workflows/sh2_261_mono.json` and verify dark calibration runs end-to-end on real PixInsight WBPP masters.
- **OSC Workflow End-to-End Verification**: Run the automated OSC workflow (`tests/workflows/osc_example.json`) on real raw OSC telescope data (calibration, sparse debayer, drizzle, color calibration).
- **Drizzle Pixel Rejection Audit**: Verify sigma-clipping rejection with drizzle enabled (e.g., satellite trail rejection in Lion Nebula SII 18-frame stack at $2.5\sigma$).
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
