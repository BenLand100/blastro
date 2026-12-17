# BLastro

![BLastro Logo](ui/icons/blastro_icon_256.png)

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

### Local Star Catalogs & SPCC Data (Optional)

BLastro's local astrometry, Gaia DR3 XP spectrophotometric catalogs, and SPCC equipment curves leverage the open-source FOSS datasets produced and maintained by the **Siril team** ([siril.org](https://siril.org), GPLv3) — specifically [`free-astro/siril-spcc-database`](https://gitlab.com/free-astro/siril-spcc-database) and the Siril Gaia DR3 HEALPix catalogs (built on ESA Gaia DR3 open data):

```bash
# Inspect download sizes without downloading
./tools/download_siril_data.py --dest /path/to/SirilData --dry-run

# Download all datasets (astrometry ~1.1 GB, SPCC XP catalog ~9.8 GB compressed / ~20 GB unpacked, SPCC sensor/filter DB)
# and write the paths into ~/.config/BLastro/BLastro.conf
./tools/download_siril_data.py --dest /path/to/SirilData --write-config
```

You can also view or edit the local catalog paths under **File -> Preferences -> Catalogs**. See [`docs/usage.md`](docs/usage.md) and [`docs/tools.md`](docs/tools.md) for manual Zenodo/GitLab download links and component options.

## Acknowledgments

- **Siril Team ([siril.org](https://siril.org))**: Thank you to the Siril developers and community contributors for producing, curating, and openly sharing the GPLv3 Gaia DR3 HEALPix catalogs and `siril-spcc-database` sensor/filter/white-reference curves.
- **ESA Gaia Mission**: Gaia DR3 open astronomical data.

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
| [Developer & CLI Tools](docs/tools.md) | Users & Developers | Reusable Python CLI utilities in `tools/` (`fits_inspect.py`, `download_siril_data.py`). |
| [Roadmap & Immediate Improvements](docs/roadmap.md) | Contributors | Tracked TODOs, planned features, and prioritized technical debt. |

## Contributing

Contributions are welcome! Please read [`AGENTS.md`](AGENTS.md) before making changes so your code adheres to BLastro's module boundaries, threading invariants, and documentation synchronization policy.

## License

BLastro is licensed under the GNU General Public License v3.0 (GPL v3). See [LICENSE](LICENSE) for the full license text.
