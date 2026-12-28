---
type: ui
title: User Interface and Viewport Guidelines
description: MDI subwindow lifecycle rules, live LUT and manual preview recipes, viewport zoom persistence, and AlgorithmDialog base class patterns.
tags: [ui, qt, mdi, preview, widgets]
resource: ui/
timestamp: 2026-08-03T08:57:33Z
---

# User Interface & Viewport Guidelines

This document specifies UI patterns, window lifecycles, dialog sizing rules, and viewport preview recipes in `blastro_ui`.

---

## 1. MDI Subwindow Lifecycle Rules

BLastro distinguishes strictly between persistent and transient subwindows:

### Persistent Subwindows (`WA_DeleteOnClose = false`)
- **Applies to**: `AlgorithmDialog` subclasses, `PreprocessingWizardDialog`, `HistoryDialog`, `WorkflowDialog`, `LogWindow`, and PCL Process Interface subwindows (`createPCLPluginSubWindow`).
- **Behavior**: Created once at startup or first launch and reused across open/close cycles.
- **PCL Window Lifetime Rationale**: PCL Process Interfaces bound to loaded `.so` modules maintain persistent internal C++ control objects. Deleting subwindow widgets on close (`WA_DeleteOnClose = true`) leaves dangling pointers in the module, triggering a segmentation fault if the interface is reopened.
- **The Hidden-Widget Fix**: When a `QMdiSubWindow` is closed, Qt sends a `QCloseEvent` to its inner child widget, marking it hidden. To reopen the subwindow without showing an empty gray box, call `show()` on **both** the inner child widget and the subwindow wrapper:
  ```cpp
  if (auto* innerWidget = m_subWindow->widget()) {
      innerWidget->show(); // Un-hide inner widget
  }
  m_subWindow->show(); // Show subwindow wrapper
  ```

### Transient Subwindows (`WA_DeleteOnClose = true`)
- **Applies to**: `WorkspaceImageWindow`, `PreferencesWindow`, `PCCResultsWindow`.
- **Behavior**: Instantiated fresh on each open request and destroyed on close.

### Maximize Button, 4-Tier Z-Order & Minimized Image Tiles (`WorkspaceSubWindow`, `MinimizedImageTile`, `MdiLayer`)
- `WorkspaceArea::addSubWindow()` wraps every MDI widget in `WorkspaceSubWindow` (a `QMdiSubWindow` subclass).
- **4-Tier Z-Order (`MdiLayer`)**: `WorkspaceArea::enforceLayerOrder()` maintains four strict stacking tiers while preserving normal last-focused occlusion order within each tier (with `QMainWindow` dockable toolbars always above the MDI area):
  1. `MdiLayer::Algorithm` (top of MDI): All `AlgorithmDialog` subclasses, `PreprocessingWizardDialog`, `WorkflowDialog`, RC-Astro/StarNet/GraXpert dialogs, and PCL/plugin subwindows.
  2. `MdiLayer::Informational`: `LogWindow` (Process Console), `HistoryDialog`, `PCCResultsWindow`, `PreferencesWindow`.
  3. **`MinimizedImageTile` layer**: Draggable 2D preview tiles for minimized `WorkspaceImageWindow` views (sits above open image windows and below informational/algorithm dialogs).
  4. `MdiLayer::Image` (bottom): Open `WorkspaceImageWindow` views.
- **Image subwindows** (`WorkspaceImageWindow`, created via `WorkspaceArea::addElementView()`) disable the maximize override (`setMaximizeRestoresOriginalSize(false)`), retain standard MDI maximize/restore behavior, and enable tile minimization (`setMinimizeToTile(true)`). Minimizing an image window saves its normal geometry, hides the subwindow, and displays a `MinimizedImageTile` on `WorkspaceArea::viewport()`.
  - **Smart Preview Thumbnails**: `ImageView::renderThumbnail()` renders using the image's last active display mode once shown/configured (`m_hasShownDisplayMode`), or falls back to a non-mutating **Autostretch** preview when never shown so linear astro images are legible rather than black.
  - **Border Snapping & Alignment**: Dragging a tile snaps edges (with a 6 px border gutter) and top/bottom/left/right/center alignments to nearby tiles and viewport margins with cyan dashed guide lines (`TileSnapOverlay`; toggleable via `Preferences::getSnapImageTiles()` / `ui/snap_image_tiles`, bypassed by holding `Alt`).
  - **Tile Organization & Persistence**: `WorkspaceArea::arrangeMinimizedTiles()` supports `ByHierarchy` (`OperationHistory` prefix lineage, mask attachments, and name prefixes), `ByName`, `ByType`, `ByOrder`, and `SnapToGrid`. Tile coordinates (`tile_x`, `tile_y`, `has_tile_pos`) persist in `project.json`.
- **All other MDI subwindows** (`Algorithm` and `Informational`) keep standard Qt bottom-bar minimization and record their initial/original dimensions (`originalSize()`, captured on first show or before project-restore resizing). Triggering maximize (via the titlebar maximize button, double-clicking the titlebar, system menu, or `showMaximized()`) clears the maximized/minimized state and resizes the subwindow back to its original dimensions while preserving its current position.

---

## 2. UI Preview Recipes & Performance Strategy

### Recipe 1: Live Previews (Fast Algorithms < 100ms)
- **Use Case**: Histogram Transform, Generalized Hyperbolic Stretch (GHS), Curves.
- **Pattern**:
  - Connect slider parameter changes to a single-shot debounce timer (`QTimer* m_previewTimer`).
  - Precompute 1D LUTs (65536 entries for RGB/L and Saturation) and pass them to the viewport via `win->imageView()->setLivePreview(liveLut, liveSatLut)`.
  - Clear live preview via `win->restoreOriginalImage()` when unchecked or dialog closes.
  - **Signal Loop Protection**: Set an `m_ignoreImageUpdates = true` flag during preview clear to prevent recursive signal cascades with `imageUpdated()`.

### Recipe 2: Manual Update Previews (Computationally Intense Algorithms)
- **Use Case**: Background Extraction, Denoising, Star Finding.
- **Pattern**:
  - Provide a "Show Preview" checkbox and an "Update Preview" button.
  - Parameter changes do not auto-trigger execution. Clicking "Update Preview" executes the calculation once.
  - Pass the calculated preview buffer to `win->setPreviewImage(previewResult)` for display-only rendering without mutating workspace pointers.

### Global Preview Lifecycle Rule
All `AlgorithmDialog` subclasses implementing previews must override:
- `bool hasActivePreview() const`
- `void clearPreview()`
- `QMdiSubWindow* getTargetWindow() const`

`MainWindow` monitors window activations (`subWindowActivated`) and automatically calls `clearPreview()` if a dialog's target window loses focus.

---

## 3. Base Class Helpers in `AlgorithmDialog`

Never duplicate Qt widget tree traversals in dialog subclasses. Use the inherited helpers:
- `WorkspaceArea* findWorkspaceArea() const`: Walks the parent chain to locate the workspace area.
- `WorkspaceImageWindow* getActiveImageWindow() const`: Returns the currently active image window, automatically filtering out windows displaying active previews.

---

## 4. Dialog Layout and Resizing Rules

All algorithm dialogs follow these sizing rules:
1. **No size locks**: Do not call `setFixedSize()` or `QLayout::SetFixedSize`.
2. **Top-justify form controls**: Add `mainLayout->addStretch(1)` between form controls and the bottom button row.
3. **Horizontally expanding controls**: Wrap `QComboBox`, `QLineEdit`, and `QSlider` in layouts with stretch factor `1`.
4. **Priority view widgets**: View widgets (e.g. histogram displays) absorb vertical resize space using a stretch factor of `1`.

---

## 5. Algorithm & PCL Presets (`PresetBar` & `PresetRegistry`)

- Every `AlgorithmDialog` (`installPresetBar()`), PCL Process Interface subwindow, and `PreprocessingWizardDialog` places a compact `PresetBar` down-arrow menu button at the bottom-left (`attachToLayout()`, inserted at index 0 of the bottom `QHBoxLayout` or appended in a bottom-left row). Clicking the down arrow opens a popup menu containing saved preset selection (`(Default)` + Project/Global presets), **Save**, **Save As New Preset…**, **Rename**, **Delete**, **Promote to Global / Copy to Project**, **Reset to Defaults**, and **Copy as Workflow Step JSON**.
- Presets are stored separately from `Preferences`:
  - **Global Library**: `~/.config/BLastro/presets.json`
  - **Project Scope**: `"presets"` array inside `project.json` (serialized independently of image data)
  - **Portable Packs**: `.blpresets.json` files imported/exported via the top-level **Presets** menu (**Import Presets…**, **Export Presets…**, **Manage Presets…**).
- `PresetBar` also includes **Pin to Toolbar ->** (to promote the selected preset or `(Default)` onto any dockable toolbar in one click), `applyPresetByName()` / `resetToDefaults()` public helpers, and **Copy as Workflow Step JSON** to export configured tool/preset settings directly into `WorkflowRunner` pipelines.
- **Customizable Dockable Toolbars (`ToolbarManager`, `ToolbarEditorDialog`, `ToolbarIconHelper`)**:
  - Persisted separately in `~/.config/BLastro/toolbars.json` (including Qt `QMainWindow::saveState()` dock/floating layout).
  - Ships with 3 starter toolbars (`File & Image`, `Preprocessing`, `Postprocessing`) dockable to top, bottom, left, or right edges (always on top of the MDI workspace).
  - Left-clicking an algorithm toolbar button opens the persistent dialog preserving its current state (or loads its pinned preset); right-clicking offers **Open & Reset to Default**, all saved Project/Global presets for that tool, and **Edit Button...**.
  - `ToolbarIconHelper` renders crisp vector icons with zero `Qt6::Svg` dependency and supports custom file icons, standalone monograms, and customizable badge text + accent colors.

- **Local Histogram (CLAHE) Rendering**: `ImageView::ensureLocalHistComputed()` computes the pre-stretched (`1e-6` MTF clamp) tile-normalized CLAHE buffers synchronously for both `drawBackground()` and offscreen/workflow `renderLocalHistImage(level)` exports, preventing empty-buffer fallbacks when no paint event has fired.
- **Zoomed-In Pixel Rendering**: When zoomed past 1:1 (`dx < 1.0 && dy < 1.0`), `ImageView::drawBackground()` defaults to crisp nearest-neighbor pixel sampling. Optional bilinear interpolation can be enabled via **Preferences → General Settings → Zoom Interpolation** (`Preferences::getInterpolateZoomedPixels()`, stored under `ui/interpolate_zoomed_pixels`).
- **Raw OSC / CFA Viewport Preview**: `ImageView` supports two display-only CFA preview modes (`CfaMosaic` for RGB-per-pixel photosite coloring and `CfaDebayer` for zero-allocation on-the-fly bilinear debayering) with `BAYERPAT` auto-detection and manual pattern override (`RGGB`/`BGGR`/`GRBG`/`GBRG`). Exposed via the **CFA** popup menu in `WorkspaceImageWindow` (for grayscale images and batches), dynamically showing the RGB channel-link and `RGB`/`R`/`G`/`B` isolation buttons when active, and optionally defaulted for `BAYERPAT` files via **Preferences → General Settings → Default Raw OSC Preview** (`ui/default_cfa_preview_mode`).

---

## 6. Undo/Redo Checkpointing, History Explorer & Workflow Builder

- `WorkspaceImageWindow` pairs a bounded in-memory pixel snapshot stack (default depth 20, deep-copied via `ImageOperations::cloneImageVariant()`) with an unbounded lightweight `OperationHistory` (`m_history`) synced into `ImageMetadata::operationHistory`.
- If more than `m_maxUndoDepth` operations are executed, older pixel snapshots are evicted to cap RAM while their `OperationRecord` metadata remains available for inspection and workflow export (`snapshotFloorCursor()` marks the earliest jumpable state).
- `MainWindow`'s `elementRegisteredCallback` compares underlying `shared_ptr` identities (`sameElement`) and tracks `m_inPlaceUndoSaved` to avoid duplicate undo pushes or wiping the redo stack during undo/redo or registry syncs; non-in-place algorithms inherit the source image's applied history onto the newly created output window.
- Failed in-place algorithm executions and failed PCL module executions call `rollbackUndoState(true)` and re-sync `WorkspaceRegistry`, preventing partial buffer corruption or bogus undo/history entries.
- **`HistoryDialog` (`Image -> History...`, `Ctrl+H`)**: Tracks the active `WorkspaceImageWindow`, supports double-click multi-step undo/redo jumping within snapshot range, displays recorded parameters, and compiles checked operations into `WorkflowDialog` or `.blworkflow.json`.
- **`WorkflowDialog` (`Automation -> Workflow Builder & Runner...`)**: Reorders/edits recorded steps and executes them via `WorkflowRunner` across a single workspace image, multiple workspace images, a workspace `ImageBatch`, or a list/folder of files on disk. Kept enabled during `setProcessingState(true)` so users can click **Cancel**.
- **Specialized Dialogs & Widgets**:
  - `ExportImageDialog`: Multi-format export UI (TIFF/PNG/JPEG/XISF/BMP) with optional bake-current-display-stretch.
  - `BatchFilterDialog` & `StatsPlotWidget`: Interactive metric-range scatter filtering stored directly on `ImageBatch`. Effective frame inclusion (`ImageBatch::isFrameSelected`) is a dynamic logical AND of the frame's physical manual checkbox (`isFrameManuallySelected`) and all active metric filters. `StatsPlotWidget` renders 3-state dots (green filled = included, red filled = excluded by the plotted metric, red unfilled = excluded by manual checkbox or another metric) and only lists registration metrics (`dx`/`dy`/`theta`) when registered frames exist.
  - `BatchImageWidget`: Batch frame navigation and inclusion controls embedded in `WorkspaceImageWindow`. The checkbox and Spacebar toggle manual inclusion only, while the red `X` overlay and dropdown `[X]` styling reflect the dynamic logical AND.
  - `HistogramBaseWidget` (`HtWidget`, `GhsWidget`, `CurvesWidget`): Interactive histogram and spline stretch widgets used inside `StretchingDialog`.
  - `RangeMaskDialog` & `RangeHistogramWidget`: Persistent `AlgorithmDialog` for creating range masks with a cached quantity buffer, 256-bin quantity histogram strip (including a hue spectrum bar for `Hue`), and debounced live previews in both **Red Overlay on Image** (`setPreviewMaskOverlay`) and **Grayscale Mask** (`setPreviewImage(..., /*applyMask=*/false)`) modes.
  - `FrameAlignmentDialog`: Persistent `AlgorithmDialog` (`Postprocessing -> Frame Alignment`) with live Reference/Target dimension & WCS status badges, a Swap button, Auto/WCS/Constellation mode selection, and resampling/fill controls.
  - `ImageView` Mask Overlay & `WorkspaceImageWindow` Mask Badge: `ImageView::drawBackground()` blends live LUT previews against active masks and composites a translucent rubylith red overlay `(220, 40, 40)` over protected pixels (`(1 - w_eff) * 0.45`) when mask visibility is enabled; `WorkspaceImageWindow` displays a clickable mask status pill in its header bar.
  - `PCCResultsWindow`: Transient diagnostic window plotting R/G and B/G photometric regressions and SPCC system spectral response curves.

