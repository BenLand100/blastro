---
type: guide
title: BLastro Installation & Build Guide
description: Prebuilt release installation (Linux AppImage/.deb/tarball, macOS Apple Silicon .dmg, Windows installer/portable zip), Gentoo ebuild, and platform-specific source build instructions.
tags: [install, build, packaging, linux, macos, windows, gentoo, release]
resource: packaging/
timestamp: 2026-12-22T12:00:00Z
---

# BLastro Installation & Build Guide

This guide covers installing prebuilt BLastro releases as well as building and installing from source on Linux, macOS, and Windows.

---

## 1. Prebuilt Releases (GitHub Releases)

Prebuilt binaries for tagged releases are published on the [GitHub Releases](https://github.com/BenLand100/blastro/releases) page along with `SHA256SUMS.txt`.

### Linux (`x86_64`)

- **AppImage (recommended for most distros)**:
  ```bash
  chmod +x BLastro-<version>-x86_64.AppImage
  ./BLastro-<version>-x86_64.AppImage
  ```
  *(On Ubuntu 22.04+, install `libfuse2` if AppImages do not launch, or run with `--appimage-extract-and-run`.)*
- **Debian / Ubuntu (`.deb`)**:
  ```bash
  sudo apt install ./blastro_<version>_amd64.deb
  ```
- **Portable Tarball (`.tar.gz`)**:
  Extract `BLastro-<version>-linux-x86_64.tar.gz` and run `bin/blastro` (requires system Qt6 and `libcfitsio` runtime libraries).

### macOS (Apple Silicon / `arm64`)

1. Download `BLastro-<version>-macos-arm64.dmg` and open it.
2. Drag **BLastro.app** into **Applications**.
3. **Gatekeeper note (unsigned builds)**: Because GitHub releases are ad-hoc signed rather than notarized with an Apple Developer ID, macOS may report that BLastro cannot be verified on first launch. Clear the quarantine attribute once:
   ```bash
   xattr -cr /Applications/BLastro.app
   ```
   Then launch BLastro normally (or right-click **BLastro.app → Open**).

### Windows (`x86_64`)

- **Installer (recommended)**: Run `BLastro-<version>-windows-x86_64-setup.exe`. Supports per-user installation without administrator privileges, Start Menu shortcut, optional Desktop icon, and non-intrusive **"Open With"** registration.
- **Portable ZIP**: Extract `BLastro-<version>-windows-x86_64.zip` anywhere and launch `blastro.exe`.

### File Associations ("Open With")

BLastro registers itself as an available **"Open With"** application for astronomical and raster image formats (`.fits`, `.fit`, `.fts`, `.fz`, `.xisf`, `.tif`, `.tiff`, `.png`, `.jpg`) across Linux (`.desktop` `MimeType`), macOS (`Info.plist` with `LSHandlerRank = Alternate`), and Windows (`Applications\blastro.exe\SupportedTypes`). **It does not override or claim default file associations.**

---

## 2. Building from Source

### Debian / Ubuntu / Linux Mint

```bash
sudo apt update
sudo apt install -y \
  build-essential cmake ninja-build \
  qt6-base-dev libcfitsio-dev \
  libtiff-dev liblz4-dev libzstd-dev

git clone https://github.com/BenLand100/blastro.git
cd blastro
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)

# Optional: run tests
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -j$(nproc)

# Optional: install system-wide (binary, .desktop entry, icons, AppStream metadata)
sudo cmake --install build --prefix /usr/local
```

### Fedora / RHEL

```bash
sudo dnf install -y \
  gcc-c++ cmake ninja-build \
  qt6-qtbase-devel cfitsio-devel \
  libtiff-devel lz4-devel libzstd-devel

git clone https://github.com/BenLand100/blastro.git
cd blastro
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
sudo cmake --install build --prefix /usr/local
```

### Arch Linux

```bash
sudo pacman -S --needed \
  base-devel cmake ninja \
  qt6-base cfitsio libtiff lz4 zstd

git clone https://github.com/BenLand100/blastro.git
cd blastro
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
sudo cmake --install build --prefix /usr/local
```

### Gentoo Linux (Example Ebuild)

Ready-to-use **EAPI 8** ebuilds (`blastro-release.ebuild.example` and live `blastro-9999.ebuild`) live in [`packaging/gentoo/sci-astronomy/blastro/`](../packaging/gentoo/sci-astronomy/blastro/). See [`packaging/gentoo/README.md`](../packaging/gentoo/README.md) for local overlay setup, or copy the package directory into your local overlay, rename `blastro-release.ebuild.example` to `blastro-<version>.ebuild`, and run:

```bash
sudo ebuild /var/db/repos/local/sci-astronomy/blastro/blastro-<version>.ebuild manifest
echo "sci-astronomy/blastro ~amd64" | sudo tee /etc/portage/package.accept_keywords/blastro
sudo emerge -av sci-astronomy/blastro
```

Supported `USE` flags: `+tiff`, `+lz4`, `+zstd`, `test`.

### macOS (Apple Silicon via Homebrew)

```bash
brew install cmake ninja qt cfitsio libtiff lz4 zstd libomp

git clone https://github.com/BenLand100/blastro.git
cd blastro
cmake -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt);$(brew --prefix)" \
  -DOpenMP_ROOT="$(brew --prefix libomp)"
cmake --build build -j$(sysctl -n hw.ncpu)

# Run directly
./build/blastro

# Or build a macOS .app bundle
cmake -B build-bundle -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DBLASTRO_MACOS_BUNDLE=ON \
  -DBUILD_TESTING=OFF \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt);$(brew --prefix)" \
  -DOpenMP_ROOT="$(brew --prefix libomp)"
cmake --build build-bundle -j$(sysctl -n hw.ncpu)
```

### Windows (MSYS2 UCRT64)

Install [MSYS2](https://www.msys2.org/) and open the **MSYS2 UCRT64** terminal:

```bash
pacman -Syu --needed \
  git \
  mingw-w64-ucrt-x86_64-gcc \
  mingw-w64-ucrt-x86_64-openmp \
  mingw-w64-ucrt-x86_64-cmake \
  mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-qt6-base \
  mingw-w64-ucrt-x86_64-cfitsio \
  mingw-w64-ucrt-x86_64-libtiff \
  mingw-w64-ucrt-x86_64-lz4 \
  mingw-w64-ucrt-x86_64-zstd

git clone https://github.com/BenLand100/blastro.git
cd blastro
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
./build/blastro.exe
```

---

## 3. CMake Build Options

| Option | Default | Description |
| :--- | :--- | :--- |
| `BUILD_TESTING` | `ON` | Build the CTest unit and integration test suites |
| `BLASTRO_ENABLE_TIFF` | `ON` | Enable native 8/16/32-bit float TIFF via `libtiff` |
| `BLASTRO_ENABLE_LZ4` | `ON` | Enable LZ4-compressed XISF support via `liblz4` |
| `BLASTRO_ENABLE_ZSTD` | `ON` | Enable Zstd-compressed XISF support via `libzstd` |
| `BLASTRO_MACOS_BUNDLE` | `OFF` | Build a macOS `BLastro.app` bundle (with `Info.plist`) |
| `BLASTRO_WIN32_GUI` | `ON` | Build Windows executable with the GUI subsystem (hides console window) |

---

## 4. Optional Runtime Tools & Catalogs

These tools are discovered automatically on `PATH` or configured under **File → Preferences**:

- **Platesolving**: `astrometry.net` (`solve-field`) or `astap`
- **External AI / Processing CLIs**: `rc-astro` (RC-Astro CLI), `starnet++` / `starnet2`, `graxpert`
- **Local Gaia DR3 & SPCC Catalogs**: Download Siril's open-source catalogs with `./tools/download_siril_data.py --dest /path/to/SirilData --write-config` (see [`docs/tools.md`](tools.md)).
