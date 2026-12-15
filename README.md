# BLastro

![BLastro Logo](ui/icons/bl_spacey_icon.png)

**BLastro** is an open-source astronomical image processing toolkit built with C++17, Qt6, and OpenMP. It supports end-to-end processing of both OSC (One-Shot Color) and Monochrome astrophotography data, from raw calibration frames to final stretched images.

## Key Features

- **Full Processing Pipeline:** Calibration, Debayering (including sparse CFA for native color integrity), Background Extraction & Normalization, Star Finding, Registration, Alignment (Bilinear, Bicubic, Lanczos, and mathematically rigorous Drizzle), Stacking, and an automated **Preprocessing Wizard (PPW)**.
- **Advanced Image Processing:** Histogram Transform (HT), Generalized Hyperbolic Stretch (GHS), Monotone Cubic Spline Curves, Color Calibration (Automatic, Photometric via Gaia DR3/APASS DR9, Spectrophotometric/SPCC, and Manual), Astrometric Platesolving (`solve-field` / ASTAP), and ExprTk-based PixelMath.
- **PixInsight PCL Compatibility:** A built-in `PCLBridge` dynamically loads and runs select compiled PixInsight PCL modules (`.so` / `.dll` / `.dylib`) directly inside BLastro, with ANSI console color parsing and a built-in repository package manager (`File -> PCL Repo Packages`).
- **MDI Workspace & Projects:** Work with multiple images and frame batches simultaneously, with session auto-restore and portable project directories.
- **FITS & Standard Image I/O:** Comprehensive FITS support via CCfits/cfitsio (including WCS metadata and multi-plane drizzle outputs) alongside standard image formats.

## Getting Started

### Prerequisites

- CMake (3.16+)
- C++17 compiler (GCC, Clang, or MinGW)
- Qt6 (`Core`, `Gui`, `Widgets`, `Network`)
- OpenMP
- CCfits & cfitsio

### Building from Source

```bash
mkdir -p build && cd build
cmake ..
cmake --build . -j$(nproc)
```

### Running

```bash
# Launch the GUI
./build/blastro

# Preload images on startup (positional arguments or -i/--image)
./build/blastro /path/to/image1.fits /path/to/image2.fits
./build/blastro -i /path/to/image1.fits -i /path/to/image2.fits

# Open a project directory or start with a clean workspace
./build/blastro --project /path/to/project_dir
./build/blastro --no-restore
```

Run `./build/blastro --help` for the full list of CLI flags (including batch automation options `--run-algo`, `--run-pcl`, `--opts`, and `--exit`).

### Running Tests

```bash
./build/test_algorithms
```

## Documentation

All detailed user and developer documentation lives in [`docs/`](docs/) using the **Open Knowledge Format (OKF)**:

| Document | Audience | Summary |
| :--- | :--- | :--- |
| [User Guide](docs/usage.md) | Users | Viewport & batch controls, stretching, background extraction, color calibration, PPW, projects, CLI flags, and third-party PCL plugin setup. |
| [Developer & Agent Guide](AGENTS.md) | Contributors & AI Agents | Repository architecture, module dependency invariants, build/test commands, and contribution checklist. |
| [Core Architecture](docs/architecture.md) | Developers | `ImageBuffer` memory alignment, OpenMP concurrency rules, and `WorkspaceRegistry` thread safety. |
| [Algorithms & Math](docs/algorithms.md) | Developers | StarFinder, stacking/drizzle `NaN` rules, affine alignment, WCS metadata, PixelMath, and color calibration. |
| [Preprocessing Pipeline](docs/preprocessing_pipeline.md) | Developers | Staged PPW execution, calibration matching, mutual stack alignment, and output naming. |
| [UI Guidelines](docs/ui_guidelines.md) | Developers | MDI subwindow lifecycles, live LUT & manual preview recipes, and dialog layout rules. |
| [PCL Bridge](docs/pcl_bridge.md) | Developers | Dynamic PCL C++ ABI loading, stub generation, ANSI console parsing, and package management. |
| [Roadmap & Immediate Improvements](docs/roadmap.md) | Contributors | Tracked TODOs, planned features, and prioritized technical debt. |

## Contributing

Contributions are welcome! Please read [`AGENTS.md`](AGENTS.md) before making changes so your code adheres to BLastro's module boundaries, threading invariants, and documentation synchronization policy.

## License

BLastro is licensed under the GNU General Public License v3.0 (GPL v3). See [LICENSE](LICENSE) for the full license text.
