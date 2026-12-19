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
#include "algorithms/Algorithm.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include <array>
#include <string>

namespace blastro {

struct SplitRGBResult {
    GrayscaleImagePtr r;
    GrayscaleImagePtr g;
    GrayscaleImagePtr b;
    GrayscaleImagePtr l; // optional luminance
};

struct SplitCFAResult {
    GrayscaleImagePtr r;
    GrayscaleImagePtr g1;
    GrayscaleImagePtr g2;
    GrayscaleImagePtr b;
};

class ChannelOperationsAlgorithm : public Algorithm {
public:
    ChannelOperationsAlgorithm() = default;
    ~ChannelOperationsAlgorithm() override = default;

    std::string name() const override { return "ChannelOperations"; }
    bool supportsMask() const override { return false; }
    void execute(WorkspaceRegistry& workspace,
                 const std::map<std::string, std::string>& config,
                 ProgressCallback progress = nullptr) override;

    // Linear-fit src to match ref's median and Rousseeuw Sn dispersion
    static GrayscaleImagePtr linearFitChannel(GrayscaleImagePtr src, GrayscaleImagePtr ref);

    // Split RGB into R, G, B (and optional Rec.709 L)
    static SplitRGBResult splitRGB(RGBImagePtr src, bool extractLuminance = false);

    // Split raw Bayer CFA Grayscale into 4 half-resolution sub-planes (R, G1, G2, B)
    static SplitCFAResult splitCFA(GrayscaleImagePtr src, const std::string& bayerPattern = "RGGB");

    // Combine R, G, B (and optional L) into RGB with optional Linear Fit & saturation control
    static RGBImagePtr combineLRGB(GrayscaleImagePtr r,
                                   GrayscaleImagePtr g,
                                   GrayscaleImagePtr b,
                                   GrayscaleImagePtr l = nullptr,
                                   double wR = 1.0,
                                   double wG = 1.0,
                                   double wB = 1.0,
                                   double lWeight = 1.0,
                                   double saturation = 1.0,
                                   bool linearFit = false,
                                   const std::string& linearFitRef = "G");

    // Preset 3x3 mixing matrices for narrowband palettes:
    // [r_sii, r_ha, r_oiii, g_sii, g_ha, g_oiii, b_sii, b_ha, b_oiii]
    static std::array<double, 9> presetMatrix(const std::string& palette);

    // Mix SII, Ha, OIII into RGB via preset ("sho", "hoo", "hos", "ohs", "foraxx", "custom")
    static RGBImagePtr mixNarrowband(GrayscaleImagePtr sii,
                                     GrayscaleImagePtr ha,
                                     GrayscaleImagePtr oiii,
                                     const std::string& palette = "sho",
                                     const std::array<double, 9>& customMatrix = {1,0,0, 0,1,0, 0,0,1},
                                     bool linearFit = false,
                                     GrayscaleImagePtr l = nullptr,
                                     double lWeight = 1.0,
                                     double saturation = 1.0);
};

} // namespace blastro
