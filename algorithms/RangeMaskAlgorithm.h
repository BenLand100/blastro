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
#include "core/ImageBatch.h"
#include <string>

namespace blastro {

class RangeMaskAlgorithm : public Algorithm {
public:
    enum class Quantity {
        Luminance,
        Lightness,
        Saturation,
        Chroma,
        Hue,
        Red,
        Green,
        Blue,
        Gradient
    };

    struct Params {
        Quantity quantity = Quantity::Luminance;
        float lowerLimit  = 0.0f;
        float upperLimit  = 1.0f;
        float fuzziness   = 0.0f;
        float smoothness  = 0.0f; // Gaussian sigma in pixels
        bool screening    = false;
        bool invert       = false;
    };

    RangeMaskAlgorithm() = default;
    ~RangeMaskAlgorithm() override = default;

    std::string name() const override { return "RangeMask"; }
    bool supportsMask() const override { return false; }

    void execute(WorkspaceRegistry& workspace,
                 const std::map<std::string, std::string>& config,
                 ProgressCallback progress = nullptr) override;

    static Quantity parseQuantity(const std::string& str);
    static std::string quantityToString(Quantity qty);
    static bool isRgbOnlyQuantity(Quantity qty);

    /// Extracts the normalized [0, 1] scalar quantity buffer for `src`.
    static ImageBufferPtr computeQuantityBuffer(const ImageVariant& src,
                                                Quantity qty,
                                                int threads = -1);

    /// Evaluates the range mask from a precomputed quantity buffer.
    static ImageBufferPtr evaluateRangeMask(const ImageBufferPtr& quantityBuf,
                                            const Params& params,
                                            int threads = -1);
};

} // namespace blastro
