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
#include "core/RGBImage.h"
#include <string>

namespace blastro {

class SCNRAlgorithm : public Algorithm {
public:
    SCNRAlgorithm() = default;
    ~SCNRAlgorithm() override = default;

    std::string name() const override { return "SCNR"; }
    void execute(WorkspaceRegistry& workspace,
                 const std::map<std::string, std::string>& config,
                 ProgressCallback progress = nullptr) override;

    // Direct OpenMP-accelerated SCNR on an RGB image.
    // color: "green", "red", "blue"
    // protection: "average_neutral", "maximum_neutral", "minimum_neutral",
    //             "maximum_mask", "additive_mask"
    // amount: [0.0, 1.0]
    // preserveLightness: rescales RGB to maintain original Rec.709 luminance
    static RGBImagePtr applySCNR(RGBImagePtr src,
                                 const std::string& color = "green",
                                 const std::string& protection = "average_neutral",
                                 double amount = 1.0,
                                 bool preserveLightness = true,
                                 ProgressCallback progress = nullptr);
};

} // namespace blastro
