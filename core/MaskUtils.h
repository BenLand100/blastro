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

#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include <string>

namespace blastro {

struct MaskAttachment {
    std::string maskName;
    bool enabled  = true;
    bool inverted = false;
    bool visible  = true;
};

namespace MaskUtils {

/// Returns the effective mask weight in [0.0, 1.0] (1.0 = editable, 0.0 = protected).
inline float effectiveWeight(float rawMaskValue, bool inverted) {
    float m = rawMaskValue;
    if (!(m >= 0.0f)) m = 0.0f; // handles NaN and negatives
    else if (m > 1.0f) m = 1.0f;
    return inverted ? (1.0f - m) : m;
}

/// Checks if a single image (Grayscale or RGB) and a grayscale mask have matching non-zero dimensions.
bool dimensionsMatch(const ImageVariant& target, const GrayscaleImagePtr& mask);

/// Blends `processed` in-place with `orig` using `mask` (1.0 = take processed, 0.0 = keep orig).
void blendBufferWithMask(const ImageBufferPtr& orig,
                         ImageBufferPtr& processed,
                         const ImageBufferPtr& mask,
                         bool inverted);

/// Blends `processed` in-place with `orig` (Grayscale or RGB) using `mask`.
/// No-op if types or dimensions do not match.
void blendImageWithMask(const ImageVariant& orig,
                        ImageVariant& processed,
                        const GrayscaleImagePtr& mask,
                        bool inverted);

} // namespace MaskUtils
} // namespace blastro
