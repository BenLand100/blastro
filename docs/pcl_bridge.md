---
type: plugin
title: PixInsight PCL Bridge and Package Manager
description: Dynamic C++ ABI plugin loading, self-contained C ABI declarations, PCLImageMock wrappers, ANSI log stream parsing, and third-party repository updates.
tags: [pcl, plugins, dynamic-loading, update-manager, stubs]
resource: pcl/
timestamp: 2026-12-16T18:40:00Z
---

# PixInsight PCL Bridge Subsystem (Legacy)

> [!NOTE]
> PCL module loading is maintained as **legacy functionality**. For RC-Astro tools (`BlurXTerminator`, `StarXTerminator`, `NoiseXTerminator`), prefer the native **RC-Astro CLI** integration (`RcAstroClient`, `RcAstroAlgorithm`, `RcAstroDialog`), which auto-detects `rc-astro` on `PATH` and appears above the PCL section in the **Postprocessing** menu. Installed PCL plugins can be cleared anytime via **File -> Preferences -> PCL -> Clear Installed PCL Plugins...**.

This document covers `PCLBridge`, dynamic symbol stubbing, and third-party package management.

---

## 1. How PCL Bridge Works

`PCLBridge` enables loading compiled dynamic plugins (`.so`, `.dll`, `.dylib`) built for the PixInsight C++ Development Library (PCL) environment:

- **Dedicated Module (`blastro_pcl`)**: Lives in the top-level `pcl/` directory, split into `PCLApiDefs.h` (self-contained binary-compatible C ABI declarations), `PCLBridge.cpp` (module loading, process execution, interface lifecycle), `PCLCoreMocks.cpp` (PixelTraits LUT, memory, console ANSI parsing, image/view/window/settings/threading/timer C-API mocks), `PCLWidgetMocks.cpp` (Qt6 widget/layout/dialog C-API mocks), and `PCLStubs.cpp` (fallback stubs), keeping `blastro_core` completely free of `Qt6::Widgets` and `dl`.
- **Dynamic Loading**: Uses `dlopen`/`LoadLibrary` to inspect and load PCL modules at runtime.
- **Mock Interfaces**: Wraps BLastro `ImageBuffer` objects inside C++ mock classes (`PCLImageMock`, `PCLViewMock`) that present PCL-compatible method signatures to loaded modules.
- **ABI Stub Overrides**: `PCLStubs.cpp` provides default C-API fallback stubs, which `PCLBridge` dynamically overrides at runtime with BLastro engine functions.

---

## 2. Terminal ANSI Console Output Parsing

Console text emitted by PCL modules containing ANSI control codes (color and text formatting escape sequences) is intercepted by `PCLBridge`, parsed into standard HTML `<span>` tags with CSS inline colors, and rendered in the Process Console (`LogWindow`).

---

## 3. Third-Party Package Manager (`UpdateManagerDialog`)

- **XML Feed Manifests**: Queries PixInsight-compatible repository feeds (e.g. DeepSNR or RC-Astro) natively via `Qt6::Network` (`QNetworkAccessManager`), downloading and parsing `updates.xri` XML manifests.
- **Platform Constraints**: Dynamically matches updates against the host OS (Linux, macOS, Windows) and CPU architecture (`QSysInfo::currentCpuArchitecture()`).
- **Local Extraction**: Securely extracts installed packages into structured directories under `AppConfigLocation` (default `~/.config/BLastro/plugins/` on Linux, configurable in **File -> Preferences -> PCL**):
  - Shared library modules (`.so` / `.dll`) -> `<plugins>/bin/`
  - Auxiliary runtime libraries (TensorFlow) -> `<plugins>/lib/`
  - Neural network models (`.pb` files) -> `<plugins>/library/`
- **Library Preloading**: Scans `<plugins>/lib/` on startup to preload auxiliary libraries before loading dependent PCL modules.

---

## 4. PCL Process Interface Subwindow Persistence

- **Long-lived Interface Handle (`hInterface`)**: Loaded PCL process interfaces are instantiated as long-lived singletons inside the `.so` shared library.
- **Control Handle Lifetimes**: PCL UI control members bound to `hInterface` hold direct pointers to Qt `QWidget` instances created during `initFn` / `launchFn`.
- **Subwindow Management (`WA_DeleteOnClose = false`)**: To prevent widget destruction on close (which leaves dangling pointers in PCL's internal control objects and causes segmentation faults upon re-launching), PCL process subwindows are treated as persistent MDI subwindows (`WA_DeleteOnClose = false`). On close, the subwindow is hidden, and on re-launch both the inner child widget and subwindow frame are unhidden via `show()`.
