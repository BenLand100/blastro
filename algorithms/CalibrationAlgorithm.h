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
#include "core/GrayscaleImage.h"
#include "core/ImageBuffer.h"
#include <cstdint>
#include <vector>

namespace blastro {

class CalibrationAlgorithm : public Algorithm {
public:
    struct BadPixelMap {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> mask;     // 0 = good, 1 = hot, 2 = cold
        std::vector<int> badIndices;   // flat pixel indices where mask[i] != 0
        int hotCount = 0;
        int coldCount = 0;
        double residualSigma = 0.0;
    };

    CalibrationAlgorithm() = default;
    ~CalibrationAlgorithm() override = default;

    std::string name() const override { return "Calibration"; }
    bool supportsMask() const override { return false; }
    void execute(WorkspaceRegistry& workspace, 
                 const std::map<std::string, std::string>& config, 
                 ProgressCallback progress = nullptr) override;

    // Detect hot/cold pixels in a master dark using local 3x3 neighbor-median residuals.
    // Thresholds <= 0 disable that polarity.
    static BadPixelMap buildBadPixelMap(const GrayscaleImagePtr& dark,
                                        double hotSigma = 5.0,
                                        double coldSigma = 5.0);

    // Replace flagged bad pixels in-place with the median of unflagged neighbors.
    // When cfaAware is true, uses stride-2 same-color Bayer neighbors.
    static void applyCosmeticCorrection(ImageBuffer& buffer,
                                        const BadPixelMap& map,
                                        bool cfaAware = false);
};

} // namespace blastro
