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

#pragma once

#include "Algorithm.h"
#include "core/RGBImage.h"
#include "core/GrayscaleImage.h"
#include "core/Star.h"
#include "core/ImageMetadata.h"
#include <string>
#include <vector>
#include <map>

namespace blastro {

struct CatalogStar {
    double ra = 0.0;       // Right Ascension in degrees
    double dec = 0.0;      // Declination in degrees
    double gMag = 0.0;     // Gaia G mag or Johnson V mag
    double bpMag = 0.0;    // Gaia BP mag or Johnson B mag
    double rpMag = 0.0;    // Gaia RP mag or Johnson R mag
    std::vector<float> xpSpectrum; // Optional 343-sample Gaia DR3 XP spectrum (336-1020 nm, 2 nm step)

    bool hasXpSpectrum() const { return xpSpectrum.size() == 343; }
};

// Per-star match data for PCC scatter plot diagnostics
struct PCCStarMatch {
    double obsRG = 0.0;    // Observed R/G flux ratio
    double obsBG = 0.0;    // Observed B/G flux ratio
    double catRG = 0.0;    // Catalog RP/G flux ratio
    double catBG = 0.0;    // Catalog BP/G flux ratio
    double catGMag = 0.0;  // Catalog G magnitude (for reference)
};

class ColorCalibrationAlgorithm : public Algorithm {
public:
    ColorCalibrationAlgorithm() = default;
    ~ColorCalibrationAlgorithm() override = default;

    std::string name() const override { return "Color Calibration"; }

    void execute(WorkspaceRegistry& workspace,
                 const std::map<std::string, std::string>& config,
                 ProgressCallback progress = nullptr) override;

    // Direct image calibration helper (pixel transformation)
    static RGBImagePtr applyCalibration(RGBImagePtr src,
                                        double rShift, double gShift, double bShift,
                                        double rScale, double gScale, double bScale,
                                        double targetBg = 0.0);

    // Compute automatic calibration (background neutralization + star flux balance)
    static bool computeAutomaticCalibration(RGBImagePtr src,
                                            double& rShift, double& gShift, double& bShift,
                                            double& rScale, double& gScale, double& bScale,
                                            const std::string& bgMethod = "median",
                                            const std::string& wbMethod = "star_average",
                                            double minSnr = 5.0,
                                            int maxStars = 500);

    // Compute photometric calibration (WCS + catalog cross-matching)
    // Optionally fills starMatches with per-star diagnostic data for scatter plots
    static bool computePhotometricCalibration(RGBImagePtr src,
                                               double& rShift, double& gShift, double& bShift,
                                               double& rScale, double& gScale, double& bScale,
                                               std::string& infoMsg,
                                               const std::string& catalog = "gaia_dr3",
                                               const std::string& catalogPath = "",
                                               double matchRadiusArcsec = 5.0,
                                               int maxCatalogStars = 500,
                                               int maxImgStars = 500,
                                               double minMag = 8.0,
                                               double maxMag = 16.0,
                                               std::vector<PCCStarMatch>* starMatches = nullptr);

    // Compute spectrophotometric color calibration (Spectral calibration) using sensor QE + filter transmission profiles + white reference SED
    static bool computeSpectralCalibration(RGBImagePtr src,
                                            double& rShift, double& gShift, double& bShift,
                                            double& rScale, double& gScale, double& bScale,
                                            std::string& infoMsg,
                                            const std::string& catalog = "gaia_dr3",
                                            double matchRadiusArcsec = 5.0,
                                            int maxCatalogStars = 500,
                                            int maxImgStars = 500,
                                            double minMag = 8.0,
                                            double maxMag = 16.0,
                                            const std::string& sensorProfile = "imx571",
                                            const std::string& filterProfile = "baader_lrgb",
                                            const std::string& whiteRefProfile = "avg_spiral",
                                            std::vector<PCCStarMatch>* starMatches = nullptr);

    // Compute background offsets for R, G, B
    static void computeBackgroundOffsets(RGBImagePtr src,
                                          double& rShift, double& gShift, double& bShift,
                                          const std::string& method = "median");

    // Convert pixel (x, y) to (RA, Dec) in degrees using WCS metadata
    static bool pixelToSky(double x, double y, const ImageMetadata& meta, int width, int height, double& raOut, double& decOut);

    // Fetch catalog stars for field of view
    static std::vector<CatalogStar> fetchCatalogStars(double raCenter, double decCenter, double radiusDeg,
                                                      const std::string& catalog, const std::string& catalogPath,
                                                      std::string& infoMsg, int maxStars = 500,
                                                      double minMag = 8.0, double maxMag = 16.0);
};

} // namespace blastro
