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
#include <atomic>
#include <functional>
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

// Per-star match data for PCC/SPCC scatter plot diagnostics
struct PCCStarMatch {
    double obsRG = 0.0;    // Observed R/G flux ratio
    double obsBG = 0.0;    // Observed B/G flux ratio
    double catRG = 0.0;    // Catalog / synthetic model R/G flux ratio
    double catBG = 0.0;    // Catalog / synthetic model B/G flux ratio
    double catGMag = 0.0;  // Catalog G magnitude (for reference)
};

// Full configuration for Spectrophotometric Color Calibration (SPCC)
struct SpccParameters {
    std::string catalog = "gaia_dr3";
    std::string spccMode = "auto";      // "auto", "osc", or "mono"
    std::string sensorProfile = "";     // Siril DB sensor ID/name or legacy ID (empty = auto-detect)
    std::string filterProfile = "";     // OSC filter ID/name OR Mono filter set model
    std::string oscLpfProfile = "";     // Optional OSC_LPF (DSLR built-in UV/IR blocking filter)
    std::string monoRFilter = "";       // Optional per-channel Mono R filter override
    std::string monoGFilter = "";       // Optional per-channel Mono G filter override
    std::string monoBFilter = "";       // Optional per-channel Mono B filter override
    std::string whiteRefProfile = "avg_spiral";
    std::string spccDbFolder = "";      // Empty = use Preferences::getSirilSpccDatabaseFolder()
    double matchRadiusArcsec = 5.0;
    int maxCatalogStars = 2000;
    int maxImgStars = 2000;
    double minMag = 8.0;
    double maxMag = 16.0;
};

// Detailed SPCC diagnostics including resolved equipment & effective system response curves
struct SpccDiagnostics {
    bool usedSirilEquipmentDb = false;
    bool usedGaiaXpSpectra = false;
    std::string resolvedMode;           // "osc" or "mono"
    std::string resolvedSensor;
    std::string resolvedFilterSummary;
    std::string resolvedWhiteRef;
    size_t matchedStars = 0;
    size_t activeStarsR = 0;
    size_t activeStarsB = 0;
    double rmsR = 0.0;
    double rmsB = 0.0;
    // Sampled total system response curves on the 343-point Gaia XP grid (336..1020 nm, 2 nm step)
    std::vector<double> wavelengthsNm;
    std::vector<double> responseR;
    std::vector<double> responseG;
    std::vector<double> responseB;
};

class ColorCalibrationAlgorithm : public Algorithm {
public:
    using StatusCallback = std::function<void(const std::string&)>;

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
                                            int maxStars = 500,
                                            const std::atomic<bool>* cancelFlag = nullptr,
                                            StatusCallback statusCb = nullptr);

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
                                               std::vector<PCCStarMatch>* starMatches = nullptr,
                                               const std::atomic<bool>* cancelFlag = nullptr,
                                               StatusCallback statusCb = nullptr);

    // Compute spectrophotometric color calibration (SPCC) using Siril equipment DB + Gaia DR3 XP spectra
    static bool computeSpectralCalibration(RGBImagePtr src,
                                            double& rShift, double& gShift, double& bShift,
                                            double& rScale, double& gScale, double& bScale,
                                            std::string& infoMsg,
                                            const SpccParameters& params,
                                            std::vector<PCCStarMatch>* starMatches = nullptr,
                                            SpccDiagnostics* diagnostics = nullptr,
                                            const std::atomic<bool>* cancelFlag = nullptr,
                                            StatusCallback statusCb = nullptr);

    // Convenience overload preserving legacy parameter signature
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
                                                      double minMag = 8.0, double maxMag = 16.0,
                                                      const std::atomic<bool>* cancelFlag = nullptr,
                                                      StatusCallback statusCb = nullptr);
};

} // namespace blastro
