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

## 1. Immediate Improvements Needed (Codebase Audit)

### Reliability & Crash Prevention
- **Fix exit segfault / shutdown ordering (`ui/MainWindow.cpp`, `core/PCLBridge.cpp`)**:
  - `MainWindow::closeEvent()` calls `m_pclBridge.reset()` (which unloads PCL `.so` modules via `dlclose`) *before* `QMainWindow::closeEvent(event)` destroys the MDI subwindows holding PCL widgets/callbacks. Unloading shared libraries while Qt widgets still reference symbols/slots in those libraries is a direct cause of exit segfaults.
  - `core/PCLBridge.cpp` spawns detached `std::thread`s (`PCLBridge.cpp:2095`) that are never tracked or joined on shutdown. Track worker threads and ensure clean teardown before unloading modules.
- **Re-enable or remove dead `blastroMessageHandler` (`main.cpp`)**:
  - `blastroMessageHandler()` is defined in `main.cpp:31` to forward Qt log messages to `LogWindow`, but `qInstallMessageHandler(blastroMessageHandler)` is never called. Either install it during startup or remove the dead code.
- **Fix stale CLI flag checks in `MainWindow::closeEvent()` (`ui/MainWindow.cpp:992`)**:
  - `closeEvent()` checks for `--test-load` and `--load-plugin`, which do not exist in `main.cpp` (actual flags are `--run-pcl`, `--run-algo`, `--exit`).

### Build, Testing & Hygiene
- **Enable compiler warnings & fix existing Qt6 deprecations (`CMakeLists.txt`)**:
  - `CMakeLists.txt` does not set `-Wall -Wextra` (or MSVC `/W4`), so warnings go unnoticed.
  - Fix the 3 active Qt6 deprecation warnings for `QCheckBox::stateChanged(int)` (use `checkStateChanged()` in `core/PCLBridge.cpp:2534,2536` and `ui/StretchingDialog.cpp:462`).
- **Make `CMakeLists.txt` platform-aware & wire up CTest**:
  - `__PCL_LINUX` is defined unconditionally on line 42 even though cross-platform (Windows/macOS) logic exists elsewhere. Guard it with `if(UNIX AND NOT APPLE)`.
  - Add `enable_testing()` and `add_test(NAME algorithms COMMAND test_algorithms)` so `ctest` works out of the box.
- **Stop `test_algorithms` from polluting the repository root**:
  - Running `./build/test_algorithms` writes `gradient_input.fits` and `gradient_output.fits` directly into the current working directory. Write test outputs to `std::filesystem::temp_directory_path()` and clean them up.
- **Clean up uncommitted/stray files**:
  - `ui/StretchingDialog.cpp:26` violates the canonical include convention (`#include "../core/MathUtils.h"` instead of `#include "core/MathUtils.h"`).
  - `ui/MainWindow.cpp:1378` calls `m_algoMenu->insertAction(m_loadPluginAct, m_pclSeparatorBelow)`, but `m_loadPluginAct` belongs to `m_fileMenu`, not `m_algoMenu`.

### Cross-Platform & Portability
- **Replace `curl` shell-out and hardcoded Linux platform filter in `UpdateManagerDialog` (`ui/UpdateManagerDialog.cpp`)**:
  - `UpdateManagerDialog` shells out to `curl` even though `blastro_ui` already links `Qt6::Network`.
  - `UpdateManagerDialog::platformMatches()` hardcodes `targetOS == "linux"` and `x86_64`/`x64`, breaking package updates on Windows/macOS builds.

### Performance & Maintainability
- **Replace `pixel()` / `setPixel()` in `StackingAlgorithm.cpp` patch copy loops (`algorithms/StackingAlgorithm.cpp:38-61`)**:
  - Uses bounds-checked `pixel()`/`setPixel()` inside nested `(x, y)` loops instead of contiguous row copies (`std::memcpy` / raw `float*`).
- **Modularize oversized monolithic files**:
  - `core/PCLBridge.cpp` (~6,560 lines), `ui/PreprocessingWizardDialog.cpp` (~2,720 lines), `ui/MainWindow.cpp` (~2,600 lines), and `tests/test_algorithms.cpp` (~2,500 lines) would benefit from splitting by subsystem/concern.
  - Longer-term: separate PCL UI widget mocks out of `blastro_core` so `blastro_core` no longer depends on `Qt6::Widgets`.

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
- **Smooth Startup Session Restore**: Eliminate the visual "jump" on startup where `MainWindow::show()` renders default geometry before `QTimer::singleShot(100, ...)` applies the restored session (`main.cpp:159-163`).

### PCL Bridge
- Continue implementing required unimplemented PCL API functions as third-party plugins exercise them.
- Audit uncalled PCL initialization hooks to determine which modules rely on them.
