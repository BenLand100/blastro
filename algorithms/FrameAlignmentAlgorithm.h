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
#include "core/ImageMetadata.h"
#include "core/WorkspaceRegistry.h"
#include <array>
#include <string>
#include <vector>

namespace blastro {

class FrameAlignmentAlgorithm : public Algorithm {
public:
    struct SipTerm {
        int p = 0;
        int q = 0;
        double coeff = 0.0;
    };

    // Pre-parsed gnomonic (TAN / TAN-SIP) astrometric WCS model for fast per-pixel reprojection.
    struct WcsModel {
        bool valid = false;
        double crval1 = 0.0; // degrees
        double crval2 = 0.0; // degrees
        double crpix1 = 0.0; // 1-based FITS pixel coordinate
        double crpix2 = 0.0;
        double cd11 = 0.0, cd12 = 0.0;
        double cd21 = 0.0, cd22 = 0.0;
        double invCd11 = 0.0, invCd12 = 0.0;
        double invCd21 = 0.0, invCd22 = 0.0;
        double pixelScaleArcsec = 0.0;

        // Precomputed 3D tangent-plane unit basis vectors on the celestial sphere
        std::array<double, 3> n = {1.0, 0.0, 0.0};
        std::array<double, 3> eXi = {0.0, 1.0, 0.0};
        std::array<double, 3> eEta = {0.0, 0.0, 1.0};

        // Optional SIP distortion polynomials
        std::vector<SipTerm> sipA;
        std::vector<SipTerm> sipB;
        std::vector<SipTerm> sipAP;
        std::vector<SipTerm> sipBP;

        static bool fromMetadata(const ImageMetadata& meta, int width, int height, WcsModel& out);

        // Maps 0-based BLastro pixel (px, py) to an unnormalized 3D ray on the celestial sphere.
        void pixelToRay(double px, double py, double& vx, double& vy, double& vz) const;

        // Maps a 3D celestial ray back to 0-based BLastro pixel (px, py).
        // Returns false if the ray lies in the opposite hemisphere or fails to converge.
        bool rayToPixel(double vx, double vy, double vz, double& px, double& py) const;

        // Convenience wrappers for (RA, Dec) in degrees.
        bool pixelToSky(double px, double py, double& raDeg, double& decDeg) const;
        bool skyToPixel(double raDeg, double decDeg, double& px, double& py) const;
    };

    struct Params {
        std::string method = "auto";              // "auto", "wcs", "constellation"
        std::string interpolation = "lanczos3";   // "lanczos3", "lanczos4", "bicubic", "bilinear"
        std::string fillMode = "zero";            // "zero", "nan"
        std::string transformModel = "affine";    // "affine", "rigid"
        bool allowScaleChange = true;
        double snrMin = 5.0;
        int maxStars = 250;
        double matchTolerance = 2.0;
        int threads = -1;
    };

    struct AlignmentInfo {
        ImageVariant alignedImage;
        std::string methodUsed;                   // "wcs" or "constellation"
        double centerDx = 0.0;
        double centerDy = 0.0;
        double rotationDeg = 0.0;
        double scaleRatio = 1.0;
        int matchedStars = 0;
        double rmsError = 0.0;
        std::array<double, 6> approxAffine = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    };

    FrameAlignmentAlgorithm() = default;
    ~FrameAlignmentAlgorithm() override = default;

    std::string name() const override { return "FrameAlignment"; }
    bool supportsMask() const override { return false; }

    void execute(WorkspaceRegistry& workspace,
                 const std::map<std::string, std::string>& config,
                 ProgressCallback progress = nullptr) override;

    // Direct programmatic entry point: transforms targetImg into the coordinate space &
    // dimensions of refImg using either exact WCS reprojection or constellation matching.
    static AlignmentInfo alignImages(const ImageVariant& refImg,
                                     const ImageVariant& targetImg,
                                     const Params& params,
                                     ProgressCallback progress = nullptr);

    // Helper: returns true if an ImageVariant carries a valid astrometric WCS solution.
    static bool hasValidWcs(const ImageVariant& img);
};

} // namespace blastro
