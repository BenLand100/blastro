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
#include "core/ImageBuffer.h"
#include <array>
#include <functional>
#include <string>

namespace blastro {

class Warping {
public:
    using BackwardMapFn = std::function<bool(double xOut, double yOut, double& xSrc, double& ySrc)>;

    // Warps a source image using backward-mapping interpolation based on a 6-element affine matrix.
    // drizzleScale controls the upsampling (1.0 = no upscale, 2.0 = 2x drizzle, etc.).
    // Out-of-bound pixels are set to NaN so that stacking algorithms can ignore them.
    static GrayscaleImagePtr warpGrayscale(GrayscaleImagePtr src,
                                          const std::array<double, 6>& transform,
                                          double drizzleScale = 1.0,
                                          const std::string& interpolation = "bilinear");

    static RGBImagePtr warpRGB(RGBImagePtr src,
                               const std::array<double, 6>& transform,
                               double drizzleScale = 1.0,
                               const std::string& interpolation = "bilinear");

    // Warps a source image into an explicit output canvas (outWidth x outHeight) using a
    // forward affine transform (src -> out) and backward-mapping interpolation.
    // Out-of-bound or NaN-contaminated pixels are filled with fillValue (default 0.0f).
    static GrayscaleImagePtr warpGrayscaleToSize(GrayscaleImagePtr src,
                                                 const std::array<double, 6>& transform,
                                                 int outWidth, int outHeight,
                                                 const std::string& interpolation = "lanczos3",
                                                 float fillValue = 0.0f);

    static RGBImagePtr warpRGBToSize(RGBImagePtr src,
                                     const std::array<double, 6>& transform,
                                     int outWidth, int outHeight,
                                     const std::string& interpolation = "lanczos3",
                                     float fillValue = 0.0f);

    // Warps a source image into an explicit output canvas (outWidth x outHeight) using an
    // arbitrary backward-mapping function (xOut, yOut) -> (xSrc, ySrc) (e.g. exact WCS+SIP reprojection).
    // If mapOutToSrc returns false, the output pixel is set to fillValue.
    static GrayscaleImagePtr warpGrayscaleWithMapper(GrayscaleImagePtr src,
                                                     int outWidth, int outHeight,
                                                     const BackwardMapFn& mapOutToSrc,
                                                     const std::string& interpolation = "lanczos3",
                                                     float fillValue = 0.0f);

    static RGBImagePtr warpRGBWithMapper(RGBImagePtr src,
                                         int outWidth, int outHeight,
                                         const BackwardMapFn& mapOutToSrc,
                                         const std::string& interpolation = "lanczos3",
                                         float fillValue = 0.0f);

    // Drizzle forward-mapping
    // Returns a pair: {Data Image, Weight Image}
    static std::pair<GrayscaleImagePtr, GrayscaleImagePtr> warpDrizzleGrayscale(
        GrayscaleImagePtr src,
        const std::array<double, 6>& transform,
        double drizzleScale = 1.0,
        double dropShrink = 1.0);

    struct DrizzleRGBResult {
        GrayscaleImagePtr rData;
        GrayscaleImagePtr rWeight;
        GrayscaleImagePtr gData;
        GrayscaleImagePtr gWeight;
        GrayscaleImagePtr bData;
        GrayscaleImagePtr bWeight;
    };

    // Normalizes a Bayer pattern string (trims whitespace/quotes, uppercases; defaults to "RGGB").
    static std::string normalizeBayerPattern(const std::string& pattern);

    // Extracts a full-resolution bilinear-interpolated Green channel from a raw CFA image
    // for artifact-free star detection and background grid placement without full demosaicing.
    static GrayscaleImagePtr extractCFAGreenChannel(GrayscaleImagePtr src,
                                                    const std::string& bayerPattern = "RGGB");

    // True un-debayered Bayer/CFA sparse drizzle forward-mapping.
    // Maps each raw Bayer photosite directly into its native R, G, or B data/weight plane
    // in a single pass without prior demosaicing.
    static DrizzleRGBResult warpDrizzleCFA(
        GrayscaleImagePtr src,
        const std::array<double, 6>& transform,
        const std::string& bayerPattern = "RGGB",
        double drizzleScale = 1.0,
        double dropShrink = 1.0);
};

} // namespace blastro
