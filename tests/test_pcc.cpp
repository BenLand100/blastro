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

#include "algorithms/ColorCalibrationAlgorithm.h"
#include "io/FitsIO.h"
#include "core/RGBImage.h"
#include "core/GrayscaleImage.h"
#include <QApplication>
#include <QFile>
#include <iostream>
#include <string>
#include <cassert>
#include <cstdlib>

using namespace blastro;

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    std::string imagePath = "Image1.fit";
    if (argc > 1) {
        imagePath = argv[1];
    }

    std::cout << "========================================" << std::endl;
    std::cout << "Testing Photometric Color Calibration..." << std::endl;
    std::cout << "Target FITS File: " << imagePath << std::endl;
    std::cout << "========================================" << std::endl;

    if (!QFile::exists(QString::fromStdString(imagePath))) {
        std::cerr << "Error: File not found: " << imagePath << std::endl;
        std::cerr << "Usage: " << argv[0] << " [path/to/solved_image.fit]" << std::endl;
        return 1;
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
    std::cout << "WCS Solved: " << (meta.wcsSolved ? "YES" : "NO") << std::endl;
    if (!meta.wcsSolved) {
        std::cerr << "Error: FITS image is not WCS plate-solved." << std::endl;
        return 1;
    }

    std::cout << "WCS Center: RA=" << meta.wcsRaCenter << " deg, DEC=" << meta.wcsDecCenter << " deg" << std::endl;
    std::cout << "WCS Pixel Scale: " << meta.wcsPixelScale << " arcsec/px, Rotation: " << meta.wcsRotation << " deg" << std::endl;

    double rShift = 0.0, gShift = 0.0, bShift = 0.0;
    double rScale = 1.0, gScale = 1.0, bScale = 1.0;
    std::string infoMsg;

    std::cout << "\n[1/2] Testing PCC with Gaia DR3 catalog..." << std::endl;
    bool okGaia = ColorCalibrationAlgorithm::computePhotometricCalibration(img, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg, "gaia_dr3", "", 5.0, 500, 500, 7.0, 16.0);
    std::cout << "Result: " << (okGaia ? "SUCCESS" : "FAILED") << " (" << infoMsg << ")" << std::endl;

    if (!okGaia) {
        std::cerr << "Gaia DR3 Photometric Color Calibration failed!" << std::endl;
        return 1;
    }

    std::cout << "\n[2/3] Testing PCC with APASS DR9 catalog..." << std::endl;
    bool okApass = ColorCalibrationAlgorithm::computePhotometricCalibration(img, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg, "apass", "", 5.0, 500, 500, 7.0, 16.0);
    std::cout << "Result: " << (okApass ? "SUCCESS" : "FAILED") << " (" << infoMsg << ")" << std::endl;

    if (!okApass) {
        std::cerr << "APASS DR9 Photometric Color Calibration failed!" << std::endl;
        return 1;
    }

    std::cout << "\n[3/3] Testing SPCC (Spectrophotometric Color Calibration)..." << std::endl;
    bool okSpcc = ColorCalibrationAlgorithm::computeSpectralCalibration(img, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg, "gaia_dr3", 5.0, 500, 500, 7.0, 16.0, "imx571", "baader_lrgb", "avg_spiral");
    std::cout << "Result: " << (okSpcc ? "SUCCESS" : "FAILED") << " (" << infoMsg << ")" << std::endl;

    if (!okSpcc) {
        std::cerr << "Spectrophotometric Color Calibration (SPCC) failed!" << std::endl;
        return 1;
    }

    std::cout << "\n========================================" << std::endl;
    std::cout << "Photometric & SPCC Color Calibration Test PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;

    return 0;
}
