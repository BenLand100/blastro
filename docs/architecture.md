---
type: architecture
title: Core Architecture and Workspace Registry
description: Comprehensive technical guidelines for blastro_core, ImageBuffer memory layout, OpenMP concurrency, and WorkspaceRegistry thread safety.
tags: [core, memory, threading, concurrency, openmp]
resource: core/
timestamp: 2026-08-03T08:57:33Z
---

# Core Architecture & Workspace Registry

This document details the core data structures, memory layout, and concurrency patterns governing the `blastro_core` library.

---

## 1. The Workspace Registry

The `WorkspaceRegistry` is the central repository for all loaded image data in BLastro.

- **Data Representation**: Elements are stored in a `std::variant<GrayscaleImagePtr, RGBImagePtr, ImageBatchPtr>`.
- **Execution Model**: Algorithms query or mutate workspace elements directly in place or register newly generated elements under unique names.
- **Reactive Workspace Event Callbacks**: 
  - Supports registering callbacks (`setElementRegisteredCallback`, `setElementUnregisteredCallback`, `setElementRenamedCallback`, `setMaskChangedCallback`).
  - **Thread Safety Constraint**: Callbacks MUST be invoked **outside** the registry's internal mutex locks (`std::lock_guard<std::mutex>`) to prevent recursive deadlocks.
  - **GUI Marshaling Constraint**: Actions that update Qt GUI state from registry events MUST be marshaled back to the main thread via `QMetaObject::invokeMethod` using queued connections (`Qt::QueuedConnection`).
- **Live Mask Attachments (`MaskAttachment` & `core/MaskUtils.h/.cpp`)**:
  - `WorkspaceRegistry` maps target image names to `MaskAttachment` (`maskName`, `enabled`, `inverted`, `visible`), resolving the live `GrayscaleImagePtr` from the registry and verifying dimension compatibility.
  - Automatically propagates target and mask renames, detaches masks when either image is unregistered or changes dimensions, and invokes `setMaskChangedCallback` outside the registry lock.
  - `MaskUtils::blendBufferWithMask()` / `blendImageWithMask()` perform OpenMP-parallel raw-pointer blending (`orig * (1 - w) + processed * w`, where `1.0` = editable and `0.0` = protected).

---

## 2. ImageBuffer Memory Layout and Access

`ImageBuffer` is the fundamental container for 32-bit floating-point single-channel pixel data.

### Contiguous Memory Allocation
- Pixel data is stored contiguously in a `std::vector<float, AlignedAllocator<float, 32>>`.
- The memory is 32-byte aligned to allow AVX/SIMD vectorization.

### Pixel Access Patterns
1. **Safe/Bounds-Checked Access**:
   - `buffer->pixel(x, y)` and `buffer->setPixel(x, y, val)`.
   - Out-of-bounds coordinates return `0.0f` safely or are ignored.
   - Recommended for localized operations such as interpolation, sampling, or stencil filters.
2. **Direct Raw Pointer (High Performance)**:
   - `buffer->data()` yields the raw `float*` data pointer.
   - In full-image processing loops, iterate directly over the contiguous array to avoid function call overhead.

### OpenMP Concurrency Guidelines
All full-image calculations (stretching, calibration, subtraction, math operations) must be parallelized over the raw pointer using OpenMP:

```cpp
float* pixels = buffer->data();
const int numPixels = buffer->width() * buffer->height();

#pragma omp parallel for
for (int i = 0; i < numPixels; ++i) {
    pixels[i] = processPixel(pixels[i]);
}
```

### Viewport Safety During Background Mutating Loops
`ImageBuffer` does not contain internal locks. Mutating buffer data on a background thread while the UI is actively rendering causes race conditions or visual artifacts. Always call `setUpdatesSuspended(true)` on the target view during execution to display a processing overlay.

---

## 3. Operation History & FITS Persistence

- **`OperationRecord` & `OperationHistory`** (`core/OperationHistory.h/.cpp`):
  - Records every image-mutating operation (`algorithm`, `pcl`, `image_op`, or non-replayable `unknown` fallback) with its canonical, target-agnostic `params` map (filtered via `ParameterSchema::filterPresettable`), optional structured `state` JSON (e.g. full 6-channel `StretchingDialog` state), UTC timestamp, and human-readable label.
  - Maintains a linear timeline (`entries` + active `cursor`) synced with `WorkspaceImageWindow` Undo/Redo, plus `toWorkflowJson(WorkflowExportOptions)` to compile recorded steps into composable `WorkflowRunner` JSON pipelines (`SingleWorkspace`, `MultiWorkspace`, `WorkspaceBatch`, or `DiskFiles`).
- **`ImageMetadata` & FITS Serialization** (`core/ImageMetadata.h`, `io/FitsIO.cpp`):
  - `ImageMetadata` stores both ordered, typed FITS header cards (`fitsCards`, preserving original card types, inline comments, and `COMMENT` cards alongside the quick-lookup `fitsKeywords` map), upstream `fitsHistory` cards, and the structured `operationHistory` applied to an image so cloning, derived outputs, and disk I/O propagate lineage automatically.
  - `FitsIO::writeImage()` preserves exact WCS `CD1_1..CD2_2` matrices (avoiding parity/distortion corruption), writes `SWCREATE`/`DATE` provenance cards, preserves upstream FITS `HISTORY` cards, emits 70-char wrapped `HISTORY BLastro: <label>` cards in the Primary HDU, and appends a lossless 1D byte-array extension HDU (`EXTNAME = 'BLASTRO_HISTORY'`, `BLHISTV = 1`, `ENCODING = 'UTF-8/JSON'`) containing the exact applied `OperationHistory` JSON.
  - `FitsIO::readImage()` uses direct CFITSIO reads into `ImageBuffer::data()`, automatically advances to the first image HDU for multi-extension (MEF) and tile-compressed (`.fits.fz`) files, and restores `fitsCards`, `fitsKeywords`, upstream `HISTORY`, and `BLASTRO_HISTORY`.

---

## 4. Image I/O Architecture (`blastro_io`)

`blastro_io` routes reads automatically via `ImageReader::createForFile()` and separates native FITS saving from multi-format export (`ImageExportOptions` in `io/ImageWriter.h`):

- **`FitsIO`** (`io/FitsIO.h/.cpp`): Native 32-bit float FITS reader/writer backed by CFITSIO/CCfits with direct raw-pointer transfers, MEF/tile-compressed `.fz` reading, and full header/WCS/`BLASTRO_HISTORY` fidelity.
- **`XisfIO`** (`io/XisfIO.h/.cpp`): PixInsight XISF 1.0 reader (uncompressed, zlib, LZ4, Zstd, byte-shuffling) and 32-bit float XISF exporter.
- **`TiffIO`** (`io/TiffIO.h/.cpp`): Native `libtiff` reader/writer supporting 8-bit, 16-bit, and 32-bit IEEE float grayscale & RGB TIFFs with LZW/Deflate/None compression and horizontal/floating-point predictors (falls back to `QtImageIO` if built without `libtiff`).
- **`QtImageIO`** (`io/QtImageIO.h/.cpp`): High-bit-depth Qt image reader/writer (`QImageReader::setAllocationLimit(0)`) with OpenMP `scanLine()` loops, native 16-bit PNG read/write (`Format_Grayscale16` / `Format_RGBX64`), configurable JPEG quality (default 95%) & PNG compression, and optional sRGB ICC profile tagging.

---

## 5. Supporting Core Subsystems (`blastro_core`)

- **`StageCache` & `TempDirectory`** (`core/StageCache.h/.cpp`, `core/TempDirectory.h/.cpp`): Deterministic SHA-256 stage fingerprinting and `cache_manifest.json` persistence for PPW intermediate reuse, plus unique temporary working directory creation and cleanup under `{workdir}/process`.
- **`ParameterSchema` & `PresetRegistry`** (`core/ParameterSchema.h`, `core/PresetRegistry.h/.cpp`): Typed parameter schema definitions (`ParameterDef`) shared by algorithms, presets, and workflows; manages Global (`presets.json`), Project (`project.json`), and portable (`.blpresets.json`) presets.
- **`ProjectDataSerializer`** (`core/ProjectDataSerializer.h/.cpp`): Serializes and restores workspace image/batch references, copied portable assets, and metadata independently of Qt Widgets.
- **`Preferences` & `Logger`** (`core/Preferences.h/.cpp`, `core/Logger.h/.cpp`): `QSettings`-backed user configuration (catalogs, solver paths, RC-Astro/PCL paths, process directory templates) and callback-routed logging.
- **`MathUtils`** (`core/MathUtils.h/.cpp`): Shared numerical kernels (Gaussian elimination, Cholesky decomposition, 2D affine algebra, median/MAD/Rousseeuw $S_n$, Nelder-Mead optimization, GHS protection, and Fritsch-Carlson monotone cubic splines).
