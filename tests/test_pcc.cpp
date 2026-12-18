/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "tests/TestCommon.h"
#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "core/WorkspaceRegistry.h"
#include "io/FitsIO.h"
#include "core/RGBImage.h"
#include "core/GrayscaleImage.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <iostream>
#include <string>

using namespace blastro;

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    struct ScopedTempCleanup {
        ~ScopedTempCleanup() { TempDirectory::cleanup(); }
    } tempCleanup;

    blastro_test::TestConfig cfg = blastro_test::loadTestConfig(true);

    std::string imagePath;
    bool runOnlineApass = cfg.enableNetworkTests;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--online") {
            runOnlineApass = true;
        } else if (imagePath.empty()) {
            imagePath = arg;
        }
    }

    if (imagePath.empty()) {
        imagePath = cfg.referenceOscFits;
    }

    std::cout << "========================================" << std::endl;
    std::cout << "Testing Platesolve + PCC / SPCC..." << std::endl;
    if (cfg.loaded) {
        std::cout << "Test Config: " << cfg.configPath << std::endl;
        std::cout << "Siril SPCC Catalog: " << cfg.sirilSpccCatalogFolder << std::endl;
        std::cout << "solve-field Binary: " << cfg.solveFieldBinary << std::endl;
    }
    std::cout << "Target FITS File: " << imagePath << std::endl;
    std::cout << "========================================" << std::endl;

    if (imagePath.empty() || !QFile::exists(QString::fromStdString(imagePath))) {
        std::cout << "[SKIP] No reference FITS configured or found (create tests/test_config.local.json or pass a FITS path)." << std::endl;
        return 0;
    }

    FitsIO io;
    ImageVariant var = io.readImage(imagePath);
    RGBImagePtr img;
    if (std::holds_alternative<RGBImagePtr>(var)) {
        img = std::get<RGBImagePtr>(var);
    } else if (std::holds_alternative<GrayscaleImagePtr>(var)) {
        auto gray = std::get<GrayscaleImagePtr>(var);
        img = std::make_shared<RGBImage>(gray, gray, gray);
    }

    if (!img) {
        std::cerr << "Error: Failed to read image from " << imagePath << std::endl;
        return 1;
    }

    ImageMetadata meta = img->metadata();
    std::cout << "Image Dimensions: " << img->width() << "x" << img->height() << std::endl;
    std::cout << "WCS Solved (on load): " << (meta.wcsSolved ? "YES" : "NO") << std::endl;

    if (!meta.wcsSolved) {
        std::string solveFieldBin = Preferences::instance().getSolveFieldBinaryPath();
        if (solveFieldBin.empty() || !QFile::exists(QString::fromStdString(solveFieldBin))) {
            std::cout << "[SKIP] Image is not WCS-solved and solve-field binary not found at: " << solveFieldBin << std::endl;
            return 0;
        }

        std::cout << "\n[0/3] Running PlatesolveAlgorithm via solve-field..." << std::endl;
        WorkspaceRegistry workspace;
        workspace.registerElement("pcc_target", img);

        std::map<std::string, std::string> psConfig = {
            {"input_name", "pcc_target"},
            {"solver", "solve-field"},
            {"blind_solve", "false"}
        };

        PlatesolveAlgorithm psAlgo;
        psAlgo.execute(workspace, psConfig);

        auto elem = workspace.getElement("pcc_target");
        img = std::get<RGBImagePtr>(elem);
        meta = img->metadata();
        if (!meta.wcsSolved) {
            std::cerr << "Error: PlatesolveAlgorithm failed to produce a WCS solution." << std::endl;
            return 1;
        }
        std::cout << "Platesolve SUCCESS!" << std::endl;
    }

    std::cout << "WCS Center: RA=" << meta.wcsRaCenter << " deg, DEC=" << meta.wcsDecCenter << " deg" << std::endl;
    std::cout << "WCS Pixel Scale: " << meta.wcsPixelScale << " arcsec/px, Rotation: " << meta.wcsRotation << " deg" << std::endl;

    std::string spccFolder = Preferences::instance().getSirilSpccCatalogFolder();
    bool hasLocalSiril = !spccFolder.empty() && QDir(QString::fromStdString(spccFolder)).exists();
    if (!hasLocalSiril && !runOnlineApass) {
        std::cout << "[SKIP] Local Siril SPCC catalog not accessible (" << spccFolder
                  << ") and network tests disabled." << std::endl;
        return 0;
    }

    double rShift = 0.0, gShift = 0.0, bShift = 0.0;
    double rScale = 1.0, gScale = 1.0, bScale = 1.0;
    std::string infoMsg;

    std::cout << "\n[1/3] Testing Photometric calibration with Gaia DR3 catalog..." << std::endl;
    bool okGaia = ColorCalibrationAlgorithm::computePhotometricCalibration(
        img, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg,
        "gaia_dr3", "", 5.0, 500, 500, 7.0, 16.0);
    std::cout << "Result: " << (okGaia ? "SUCCESS" : "FAILED") << " (" << infoMsg << ")" << std::endl;
    if (!okGaia) {
        std::cerr << "Gaia DR3 Photometric calibration failed!" << std::endl;
        return 1;
    }

    std::cout << "\n[2/3] Testing Spectral calibration (SPCC) with Gaia DR3 XP spectra + Siril Equipment DB..." << std::endl;
    SpccParameters spccParams;
    spccParams.catalog           = "gaia_dr3";
    spccParams.spccMode          = "auto";
    spccParams.matchRadiusArcsec = 5.0;
    spccParams.maxCatalogStars   = 500;
    spccParams.maxImgStars       = 500;
    spccParams.minMag            = 7.0;
    spccParams.maxMag            = 16.0;
    spccParams.whiteRefProfile   = "avg_spiral";

    SpccDiagnostics spccDiag;
    bool okSpcc = ColorCalibrationAlgorithm::computeSpectralCalibration(
        img, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg,
        spccParams, nullptr, &spccDiag);
    std::cout << "Result: " << (okSpcc ? "SUCCESS" : "FAILED") << " (" << infoMsg << ")" << std::endl;
    if (!okSpcc) {
        std::cerr << "Spectral calibration failed!" << std::endl;
        return 1;
    }
    std::cout << "  SPCC Gains: R=" << rScale << " G=" << gScale << " B=" << bScale
              << " | Mode=" << spccDiag.resolvedMode
              << " | SirilDB=" << (spccDiag.usedSirilEquipmentDb ? "YES" : "NO")
              << " | GaiaXP=" << (spccDiag.usedGaiaXpSpectra ? "YES" : "NO")
              << " | ResponsePts=" << spccDiag.wavelengthsNm.size() << std::endl;

    std::string spccDbFolder = Preferences::instance().getSirilSpccDatabaseFolder();
    bool hasLocalSpccDb = !spccDbFolder.empty() && QDir(QString::fromStdString(spccDbFolder)).exists();
    if (hasLocalSpccDb && !spccDiag.usedSirilEquipmentDb) {
        std::cerr << "Error: Local Siril SPCC DB exists (" << spccDbFolder
                  << ") but SPCC did not use it!" << std::endl;
        return 1;
    }
    if (spccDiag.wavelengthsNm.size() != 343 || rScale <= 0.0 || bScale <= 0.0) {
        std::cerr << "Error: Invalid SPCC diagnostics or gains." << std::endl;
        return 1;
    }

    if (runOnlineApass) {
        std::cout << "\n[3/3] Testing Photometric calibration with APASS DR9 catalog (online)..." << std::endl;
        bool okApass = ColorCalibrationAlgorithm::computePhotometricCalibration(
            img, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg,
            "apass", "", 5.0, 500, 500, 7.0, 16.0);
        std::cout << "Result: " << (okApass ? "SUCCESS" : "FAILED") << " (" << infoMsg << ")" << std::endl;
        if (!okApass) {
            std::cerr << "APASS DR9 Photometric calibration failed!" << std::endl;
            return 1;
        }
    } else {
        std::cout << "\n[3/3] Skipping online APASS DR9 test (pass --online or set enable_network_tests=true)." << std::endl;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "Platesolve + PCC / SPCC Test PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
