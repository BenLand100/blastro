---
type: roadmap
title: BLastro Roadmap and Immediate Improvements
description: Prioritized immediate technical improvements identified via codebase audit alongside planned features and open TODOs.
tags: [roadmap, todo, tech-debt, stability, architecture]
resource: .
timestamp: 2026-12-15T09:40:00Z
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

### Remaining Architectural Debt
- **Eliminate compiler warnings surfaced by `-Wall -Wextra`**: Clean up remaining unused-variable / unused-parameter / sign-compare warnings across legacy files.
- **Modularize oversized monolithic files**:
  - `core/PCLBridge.cpp` (~6,600 lines), `ui/PreprocessingWizardDialog.cpp` (~2,720 lines), `ui/MainWindow.cpp` (~2,620 lines), and `tests/test_algorithms.cpp` (~2,500 lines) would benefit from splitting by subsystem/concern.
  - Separate PCL UI widget mocks out of `blastro_core` so `blastro_core` no longer depends on `Qt6::Widgets`.

---

## 2. Planned Features & Open TODOs

### Core & Algorithms
- **OSC Workflow End-to-End Verification**: Run and automate full OSC workflow testing (calibration, sparse debayer, drizzle, color calibration).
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
