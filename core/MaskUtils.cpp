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

#include "core/MaskUtils.h"
#include <algorithm>
#include <cmath>

namespace blastro {
namespace MaskUtils {

bool dimensionsMatch(const ImageVariant& target, const GrayscaleImagePtr& mask) {
    if (!mask || !mask->buffer()) return false;
    const int mw = mask->width();
    const int mh = mask->height();
    if (mw <= 0 || mh <= 0) return false;

    if (std::holds_alternative<GrayscaleImagePtr>(target)) {
        auto img = std::get<GrayscaleImagePtr>(target);
        return img && img->buffer() && img->width() == mw && img->height() == mh;
    }
    if (std::holds_alternative<RGBImagePtr>(target)) {
        auto img = std::get<RGBImagePtr>(target);
        return img && img->r() && img->g() && img->b() &&
               img->width() == mw && img->height() == mh;
    }
    return false;
}

void blendBufferWithMask(const ImageBufferPtr& orig,
                         ImageBufferPtr& processed,
                         const ImageBufferPtr& mask,
                         bool inverted) {
    if (!orig || !processed || !mask) return;
    const int w = processed->width();
    const int h = processed->height();
    if (orig->width() != w || orig->height() != h ||
        mask->width() != w || mask->height() != h) {
        return;
    }

    const float* origData = orig->data();
    float* procData = processed->data();
    const float* maskData = mask->data();
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);

    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < total; ++i) {
        const float wEff = effectiveWeight(maskData[i], inverted);
        if (wEff <= 0.0f) {
            procData[i] = origData[i];
        } else if (wEff < 1.0f) {
            procData[i] = origData[i] * (1.0f - wEff) + procData[i] * wEff;
        }
    }
}

void blendImageWithMask(const ImageVariant& orig,
                        ImageVariant& processed,
                        const GrayscaleImagePtr& mask,
                        bool inverted) {
    if (!mask || !mask->buffer()) return;
    if (orig.index() != processed.index()) return;

    if (std::holds_alternative<GrayscaleImagePtr>(orig)) {
        auto o = std::get<GrayscaleImagePtr>(orig);
        auto p = std::get<GrayscaleImagePtr>(processed);
        if (!o || !p) return;
        ImageBufferPtr pBuf = p->buffer();
        blendBufferWithMask(o->buffer(), pBuf, mask->buffer(), inverted);
    } else if (std::holds_alternative<RGBImagePtr>(orig)) {
        auto o = std::get<RGBImagePtr>(orig);
        auto p = std::get<RGBImagePtr>(processed);
        if (!o || !p || !o->r() || !o->g() || !o->b() || !p->r() || !p->g() || !p->b()) return;
        ImageBufferPtr pR = p->r()->buffer();
        ImageBufferPtr pG = p->g()->buffer();
        ImageBufferPtr pB = p->b()->buffer();
        blendBufferWithMask(o->r()->buffer(), pR, mask->buffer(), inverted);
        blendBufferWithMask(o->g()->buffer(), pG, mask->buffer(), inverted);
        blendBufferWithMask(o->b()->buffer(), pB, mask->buffer(), inverted);
    }
}

} // namespace MaskUtils
} // namespace blastro
