---
type: design
title: External Tool Integrations (StarNet, GraXpert, and Cross-Platform Support)
description: Research and integration architecture for optional external CLI tools (StarNet2 / legacy StarNet++ and GraXpert), plus a cross-platform compatibility matrix across Linux, macOS, and Windows.
tags: [external-tools, starnet, graxpert, cross-platform, cli, integration]
resource: algorithms/
timestamp: 2026-12-18T13:45:00Z
---

# External Tool Integrations: StarNet, GraXpert & Cross-Platform Analysis

This document captures research and an architectural blueprint for integrating **StarNet** (modern `starnet2` CLI and legacy `starnet++` CLI) and **GraXpert** (v3.x CLI) into BLastro when installed on the user's system, along with a cross-platform compatibility assessment covering all of BLastro's external tool integrations.

> [!NOTE]
> BLastro already implements a clean, battle-tested pattern for external CLI AI tools in `RcAstroClient`, `RcAstroAlgorithm`, and `RcAstroDialog`. Both StarNet and GraXpert should follow this same out-of-process `QProcess` + temporary-directory + metadata-preservation architecture so they automatically inherit `WorkflowRunner`, `PresetBar`, `ParameterSchema`, `OperationHistory`, and Undo/Redo support.

---

## 1. StarNet Integration Research

StarNet exists in two distinct CLI generations that users may have installed. Supporting both (with automatic capability detection) ensures smooth compatibility without breaking older installations.

### 1.1 Modern StarNet2 CLI (`starnet2`, v2.5.4 / v2.6.x+) — Recommended

Modern StarNet2 CLI releases (distributed at `starnetastro.com/cli-tools/`) are self-contained packages backed by **ONNX Runtime (ORT)** on Linux/Windows and **CoreML** on Apple Silicon macOS.

- **Invocation Syntax**:
  ```bash
  starnet2 [options] -i <input> -o <starless_output>
  ```
- **Key CLI Flags**:

| Flag | Long Flag | Purpose |
| :--- | :--- | :--- |
| `-i <path>` | `--input <path>` | Input image. Natively supports **32-bit float FITS**, TIFF (8/16-bit), and PNG. |
| `-o <path>` | `--output <path>` | Output starless image (depth/format derived from extension/input). |
| `-m <path>` | `--mask <path>` | Optional binary/soft star mask output. |
| `-n <path>` | `--unscreen <path>` | Optional extracted star-only ("unscreen") layer output. |
| `-s <int>` | `--stride <int>` | Tile stride (even integer `2..512`, default typically `256` or `128`). |
| `-u` | `--upsample` | 2x intermediate upsampling during inference (reduces artifacts around small stars). |
| `--linear` | — | Applies internal per-channel MTF stretch for linear data, then reverses the stretch and restores clipped shadows automatically. |
| — | `--shadows-clipping <float>` | Linear MTF shadows-clipping factor in normalized MAD units (negative float). |
| — | `--target-background <float>` | Linear MTF target background in `(0, 1)`. |
| `-d` | `--disable-highlights-protection` | Disables starless highlight protection. |
| `-w <path>` | `--weights <path>` | Override path to custom weights file (`.onnx` / `.pb` / `.mlpackage`). |
| `-q` | `--quiet` | Suppresses routine console chatter while preserving errors/warnings. |
| — | `--machine-info` | Prints single JSON object with product/version/capabilities to `stdout` and exits. |
| — | `--machine-progress` | Streams **JSON Lines (JSONL)** progress and status events to `stderr`. |

- **Data Exchange**:
  - Pass **32-bit floating-point FITS** directly via `FitsIO` — no quantization loss and preserves linear dynamic range (including negative calibrated values).
  - Verify `ROWORDER` (`TOP-DOWN` vs `BOTTOM-UP`) on returned FITS images and restore original BLastro `ImageMetadata` (WCS, FITS keywords, `operationHistory`, appended `HISTORY`), exactly as `RcAstroAlgorithm.cpp` does.
- **Detection & Probing**:
  - Run `starnet2 --machine-info` (with short timeout, e.g., 5 s). A valid JSON response confirms modern `starnet2` CLI and exposes version/backend capabilities.

### 1.2 Legacy StarNet++ v2 CLI (`starnet++` / `starnetcli`) — Fallback

Many existing astrophotography setups still have the older TensorFlow-based StarNet++ v2 CLI installed (commonly configured for Siril).

- **Invocation Syntax (Positional Only)**:
  ```bash
  starnet++ <input.tif> <output.tif> [stride]
  ```
- **Critical Constraints**:
  1. **Strict 16-bit Uncompressed TIFF Only**: Legacy `starnet++` rejects FITS and 32-bit float TIFFs (`"Only Grayscale/RGB tif files with 16 bit per channel are supported"`). BLastro must export via `TiffIO` as **16-bit unsigned integer, uncompressed** TIFF (`ImageExportOptions`).
  2. **Working Directory Sensitivity**: Legacy builds look for `starnet2_weights.pb` relative to the **current working directory** (`QProcess::setWorkingDirectory` must be set to the directory containing the `starnet++` executable, while passing absolute paths for temp input/output `.tif` files).
  3. **No Native Linear Mode or Star-Layer Output**:
     - If the user enables **Linear Data**, BLastro should apply its own reversible MTF pre-stretch (using `StretchingAlgorithm::computeAutoStretchParams`) before writing the 16-bit TIFF, and apply the analytical inverse MTF to the returned starless image.
     - If the user requests a **Star Mask / Star Layer**, BLastro can synthesize it in-memory using unscreen blending (`stars = (orig - starless) / max(1e-6, 1 - starless)` for stretched data, or `max(0, orig - starless)` for linear data).
  4. **Progress Parsing**: Legacy `starnet++` prints text percentage lines (e.g., `Working: 42%` / `... done!`) to `stdout`; parse via simple regex.

### 1.3 Detection Priority & Binary Search

1. User-configured path in `Preferences` (`getStarNetBinaryPath()`).
2. `PATH` lookup via `QStandardPaths::findExecutable`: check `starnet2` first, then `starnet++` / `starnetcli`.
3. Optional probe: run `--machine-info` -> if exit code 0 and valid JSON, classify as `StarNetMode::ModernV2`; otherwise classify as `StarNetMode::LegacyV2` (if executable exists).

---

## 2. GraXpert Integration Research

**GraXpert** (`github.com/Steffenhir/GraXpert`, GPLv3) is a Python + ONNX Runtime AI tool distributed as standalone PyInstaller/packaged executables for Linux, macOS, and Windows, as well as installable from source/Python venv.

### 2.1 CLI Interface (GraXpert v3.0 / v3.1+)

GraXpert requires the **`-cli`** flag to run headlessly; omitting `-cli` launches the GUI.

- **Invocation Syntax**:
  ```bash
  <graxpert-binary> -cli -cmd <operation> [options] -output <output_path> <input_image>
  ```
- **Supported Operations (`-cmd`)**:

| `-cmd` Value | Description | Key Parameters |
| :--- | :--- | :--- |
| `background-extraction` | AI gradient removal (default) | `-smoothing <0.0..1.0>` (default `0.0`), `-correction <Subtraction\|Division>`, `-bg` (also save background model) |
| `denoising` | AI noise reduction | `-strength <0.0..1.0>` (default `0.5`), `-batch_size <int>` (e.g., `4`) |
| `deconv-obj` | AI deconvolution for extended objects (v3.1+) | `-strength <0.0..1.0>`, `-psfsize <float>`, `-batch_size <int>` |
| `deconv-stellar` | AI deconvolution for stars (v3.1+) | `-strength <0.0..1.0>`, `-psfsize <float>`, `-batch_size <int>` |

- **Common Flags**:
  - `-output <path>`: Output file path. *(Note: depending on GraXpert version, `-output` may append the input extension or require an extension; BLastro should pass a dedicated filename inside a `QTemporaryDir` and scan for either `<base>.fits` or `<base>` if exact path isn't present.)*
  - `-bg`: When set during `background-extraction`, writes the extracted background model alongside the output (typically `<output_stem>_background.<ext>`). BLastro can register it as `<output>_bg` in `WorkspaceRegistry`.
  - `-gpu <true|false>`: Enables/disables GPU execution provider (DirectML on Windows, CUDA 12 on Linux, CoreML on macOS).
  - `-ai_version <ver>`: Optional explicit ONNX model version (e.g., `3.0.2`); omit to use GraXpert's latest cached/default model.
  - `-v` / `--version`: Query installed version (useful to gate `deconv-obj` / `deconv-stellar` on v3.1+).

### 2.2 Operational Caveats & Edge Cases

1. **FITS Orientation (`ROWORDER`)**: GraXpert processes 32-bit FITS natively (via `astropy`), but FITS bottom-up vs top-down conventions can occasionally flip output relative to BLastro's input. Always apply the same `normalizedRowOrder()` check and `ImageOperations::flipVertical()` guard used in `RcAstroAlgorithm.cpp`.
2. **First-Run Model Downloads**: If the user hasn't previously downloaded the selected AI model in GraXpert, the CLI will attempt to download the ONNX weights from GraXpert's S3 bucket on first invocation. Stream `stdout`/`stderr` live to `Logger` so the user sees download progress rather than an apparent hang, and use a generous process timeout (no short hard kill while output is actively streaming).
3. **PyInstaller Startup Overhead**: Standalone GraXpert binaries unpack a bundled Python environment on startup (typically 2–6 s latency per invocation). Avoid spawning GraXpert for lightweight UI probes on startup; instead cache version/availability lazily or on Preferences change.
4. **Output Filename Handling**: Because GraXpert's `-output` behavior has varied slightly across minor 3.x releases (with/without extension and `_background` suffix), isolate each run in a fresh `QTemporaryDir` and locate the produced output and optional background FITS files deterministically.

### 2.3 Detection Priority & Platform Paths

1. User-configured path in `Preferences` (`getGraXpertBinaryPath()`).
2. `PATH` lookup via `QStandardPaths::findExecutable`: `graxpert`, `GraXpert`, `GraXpert-linux`, `GraXpert-win64.exe`.
3. Platform-standard installation paths:
   - **macOS**: `/Applications/GraXpert.app/Contents/MacOS/GraXpert`, `/opt/homebrew/bin/graxpert`, `/usr/local/bin/graxpert`.
   - **Windows**: `%LOCALAPPDATA%\Programs\GraXpert\GraXpert.exe`, `C:\Program Files\GraXpert\GraXpert.exe`, `C:\Program Files\GraXpert\GraXpert-win64.exe`.
   - **Linux**: `/usr/bin/graxpert`, `/usr/local/bin/graxpert`, `~/Applications/GraXpert*.AppImage`.

*(On macOS, if a user selects `/Applications/GraXpert.app` in the file picker, automatically resolve the bundle directory to `<bundle>/Contents/MacOS/GraXpert`.)*

---

## 3. Proposed BLastro Architecture

To uphold BLastro's strict dependency hierarchy (`core` -> none; `algorithms`/`io` -> no `ui`; `ui` -> all):

| Layer | New Components | Responsibilities |
| :--- | :--- | :--- |
| `core/` | `Preferences` additions | `starNetBinaryPath`, `graXpertBinaryPath`, `graXpertUseGpu`, plus `resolveStarNetBinaryPath()` / `resolveGraXpertBinaryPath()` with macOS `.app` bundle resolution. |
| `algorithms/` | `StarNetClient`, `StarNetAlgorithm`, `GraXpertClient`, `GraXpertAlgorithm` | Capability probing, CLI arg construction, `QTemporaryDir` + `FitsIO`/`TiffIO` I/O, `QProcess` execution, JSONL/regex progress callbacks, `ROWORDER` + `ImageMetadata` preservation, multi-output registration (`_stars`, `_mask`, `_bg`), and `ParameterSchema` registration in `Algorithm.cpp`. |
| `ui/` | `StarNetDialog`, `GraXpertDialog`, `PreferencesWindow`, `MainWindow` | Persistent MDI `AlgorithmDialog` subclasses (`WA_DeleteOnClose = false`) with `PresetBar` and Undo/History integration. Menu items under **Postprocessing** (hidden or clearly marked unavailable until detected/configured, matching `RcAstroDialog` discoverability). |
| `workflows` | Automatic via `Algorithm::createByName()` | Immediately usable in `--run-algo StarNet`, `--run-algo GraXpert`, and `--run-workflow` JSON pipelines with presets and `${var}` substitution. |

### Optional Shared Utility Refactor
`RcAstroAlgorithm`, `StarNetAlgorithm`, and `GraXpertAlgorithm` all share:
- `normalizedRowOrder()` + `mergeResultMetadata()`
- `uniqueWorkspaceName()`
- `QTemporaryDir` creation inside `Preferences::getTemporaryFolder()`

Extracting a small internal helper header (e.g., `algorithms/ExternalCliUtils.h`) avoids duplicating FITS orientation and metadata-merging logic across three external CLI algorithms.

---

## 4. Cross-Platform Assessment of External Integrations

Because BLastro uses **Qt6 `QProcess`** and standard **FITS/TIFF file exchange** in temporary directories, the host-side integration code is **inherently cross-platform** across Linux, macOS, and Windows. The real portability differences come from the **external tools themselves** (packaging, GPU runtimes, sandboxing, and OS security policies).

### 4.1 Cross-Platform Support Matrix

| Integration | Linux (x86_64) | Linux (ARM64) | macOS (Apple Silicon) | macOS (Intel) | Windows (x64) | Overall Portability |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **StarNet2 CLI (`starnet2`)** | Official (ORT; NVIDIA CUDA / CPU) | Unofficial / limited | Official (**CoreML** / Neural Engine) | Official (CPU / Rosetta) | Official (ORT + **DirectML** any DX12 GPU) | **High** — single CLI contract across all 3 OSes. |
| **Legacy StarNet++ (`starnet++`)** | Official (TF CPU; manual CUDA swap) | No | Official (Gatekeeper quarantine friction) | Official | Official (CPU; manual CUDA swap) | **Medium** — 16-bit TIFF + CWD quirks + macOS quarantine. |
| **GraXpert CLI (`-cli`)** | Official binary / AppImage / pip (CUDA 12 or CPU) | Source / Python `venv` | Official `.app` / Homebrew (**CoreML**) | Official `.app` / Homebrew | Official installer (**DirectML** any DX12 GPU) | **High** — uniform `-cli` flags across all 3 OSes. |
| **RC-Astro CLI (`rc-astro`)** | Official (CUDA / CPU) | — | Official (CoreML / MPS) | Official | Official (DirectML / CUDA) | **Very High** — self-describing JSON schema + NDJSON across all 3 OSes. |
| **ASTAP** | Official (`.deb`/`.rpm`/tar) | Official (`aarch64`) | Official (Universal) | Official | Official installer | **Very High** — lightweight native CLI everywhere. |
| **Astrometry.net (`solve-field`)** | Native (`apt`/`dnf`) | Native | Homebrew / MacPorts | Homebrew | **Poor** (requires WSL or Cygwin/MSYS2) | **Medium** — Unix-native; ASTAP is strongly preferred on Windows. |
| **Legacy PixInsight PCL Bridge** | `.so` (`dlopen`) | No | `.dylib` (`dlopen`, ABI fragile) | `.dylib` | `.dll` (`LoadLibrary`, MSVC ABI) | **Low** — binary C++ ABI coupling; superseded by CLI tools. |

### 4.2 Platform-Specific Pitfalls to Handle in BLastro

1. **Windows**:
   - **No Shell Wrapping**: Always invoke `QProcess::start(program, QStringList args)` (never `cmd /c`) so spaces in paths like `C:\Program Files\GraXpert\GraXpert.exe` and temp directories with spaces are quoted safely without shell injection.
   - **Console Window Suppression**: `QProcess` on Windows suppresses flashing console windows for non-GUI child processes by default when started from a GUI subsystem app, but verify with `QProcess::setCreateProcessArgumentsModifier` (`CREATE_NO_WINDOW`) if a console flashes on StarNet/GraXpert launch.
   - **GPU Advantage**: Both modern StarNet2 and GraXpert use **DirectML** on Windows, meaning AMD, Intel, and NVIDIA GPUs all accelerate out-of-the-box without CUDA driver setup.
2. **macOS**:
   - **`.app` Bundle Resolution**: Users pointing Preferences at `/Applications/GraXpert.app` select a directory, not the Mach-O binary. Resolve `*.app` directories to `<bundle>/Contents/MacOS/<ExecutableName>` automatically.
   - **Gatekeeper Quarantine**: Downloaded standalone CLI binaries (especially StarNet) may be blocked by macOS Gatekeeper until the user runs `xattr -r -d com.apple.quarantine <dir>` or approves them in *System Settings -> Privacy & Security*. Surface clear diagnostics in `Logger` if `QProcess` fails with `FailedToStart` or `SIGKILL` (exit status 137 / code-signing rejection).
   - **GPU Advantage**: Both StarNet2 and GraXpert use **CoreML**, giving fast out-of-the-box acceleration on Apple Silicon.
3. **Linux**:
   - **GPU Fragmentation**: NVIDIA CUDA (CUDA 12 + cuDNN) is required for GPU acceleration in GraXpert and StarNet2; AMD ROCm and Intel GPUs typically fall back to CPU unless the user builds a custom Python/ONNX environment. Always expose a GPU toggle (or auto-fallback) so CPU-only systems work cleanly.
   - **Flatpak / Snap Sandboxing**: If BLastro (or GraXpert) is ever packaged as a Flatpak, sandboxed processes cannot directly execute host binaries outside the sandbox without `flatpak-spawn --host` or explicit filesystem permissions (e.g., via Flatseal). Native packages / AppImage builds avoid this friction.
   - **Executable Permissions**: Downloaded Linux binaries (`starnet2`, `GraXpert-linux`, `.AppImage`) often lack `+x` until `chmod +x` is run. Check `QFileInfo::isExecutable()` during validation and report an actionable message if the file exists but is not executable.
