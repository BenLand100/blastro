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

#include "algorithms/FrameAlignmentAlgorithm.h"
#include "algorithms/ConstellationMatcher.h"
#include "algorithms/StarFinder.h"
#include "algorithms/Warping.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/Logger.h"
#include "core/MathUtils.h"
#include "core/Preferences.h"

#include <QElapsedTimer>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <omp.h>
#include <stdexcept>

namespace blastro {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg2Rad = kPi / 180.0;
constexpr double kRad2Deg = 180.0 / kPi;

static bool isWcsFitsKey(const std::string& key) {
    static const char* kExactKeys[] = {
        "CTYPE1", "CTYPE2", "CRVAL1", "CRVAL2", "CRPIX1", "CRPIX2",
        "CD1_1", "CD1_2", "CD2_1", "CD2_2",
        "CDELT1", "CDELT2", "PC1_1", "PC1_2", "PC2_1", "PC2_2",
        "CROTA1", "CROTA2", "CUNIT1", "CUNIT2",
        "RADESYS", "EQUINOX", "LONPOLE", "LATPOLE",
        "WCS_SLVD", "WCSAXES",
        "A_ORDER", "B_ORDER", "AP_ORDER", "BP_ORDER"
    };
    for (const char* k : kExactKeys) {
        if (key == k) return true;
    }
    // SIP polynomial coefficients: A_p_q, B_p_q, AP_p_q, BP_p_q
    auto isSipCoeff = [&](const std::string& prefix) -> bool {
        if (key.size() <= prefix.size() + 2) return false;
        if (key.compare(0, prefix.size(), prefix) != 0) return false;
        size_t pos = prefix.size();
        size_t us = key.find('_', pos);
        if (us == std::string::npos || us == pos || us + 1 >= key.size()) return false;
        for (size_t i = pos; i < us; ++i) {
            if (!std::isdigit(static_cast<unsigned char>(key[i]))) return false;
        }
        for (size_t i = us + 1; i < key.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(key[i]))) return false;
        }
        return true;
    };
    return isSipCoeff("A_") || isSipCoeff("B_") || isSipCoeff("AP_") || isSipCoeff("BP_");
}

static void getImageDimensionsAndMeta(const ImageVariant& img,
                                      int& width, int& height,
                                      ImageMetadata& meta) {
    if (std::holds_alternative<GrayscaleImagePtr>(img)) {
        auto g = std::get<GrayscaleImagePtr>(img);
        if (!g) throw std::runtime_error("FrameAlignment: null grayscale image.");
        width = g->width();
        height = g->height();
        meta = g->metadata();
    } else if (std::holds_alternative<RGBImagePtr>(img)) {
        auto rgb = std::get<RGBImagePtr>(img);
        if (!rgb) throw std::runtime_error("FrameAlignment: null RGB image.");
        width = rgb->width();
        height = rgb->height();
        meta = rgb->metadata();
    } else {
        throw std::runtime_error("FrameAlignment requires single Grayscale or RGB images.");
    }
}

static GrayscaleImagePtr extractDetectionGrayscale(const ImageVariant& img) {
    if (std::holds_alternative<GrayscaleImagePtr>(img)) {
        return std::get<GrayscaleImagePtr>(img);
    }
    auto rgb = std::get<RGBImagePtr>(img);
    const int w = rgb->width();
    const int h = rgb->height();
    auto lumBuf = std::make_shared<ImageBuffer>(w, h);
    float* out = lumBuf->data();
    const float* r = rgb->r()->buffer()->data();
    const float* g = rgb->g()->buffer()->data();
    const float* b = rgb->b()->buffer()->data();
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);

    #pragma omp parallel for
    for (long long i = 0; i < static_cast<long long>(total); ++i) {
        float rv = r[i], gv = g[i], bv = b[i];
        float sum = 0.0f;
        int cnt = 0;
        if (std::isfinite(rv)) { sum += rv; ++cnt; }
        if (std::isfinite(gv)) { sum += gv; ++cnt; }
        if (std::isfinite(bv)) { sum += bv; ++cnt; }
        out[i] = (cnt > 0) ? (sum / static_cast<float>(cnt)) : std::numeric_limits<float>::quiet_NaN();
    }

    auto outImg = std::make_shared<GrayscaleImage>(lumBuf);
    outImg->setMetadata(rgb->metadata());
    return outImg;
}

static ImageMetadata buildAlignedMetadata(const ImageMetadata& refMeta,
                                          const ImageMetadata& targetMeta) {
    ImageMetadata outMeta = targetMeta;

    // Strip stale target WCS keywords & cards
    for (auto it = outMeta.fitsKeywords.begin(); it != outMeta.fitsKeywords.end(); ) {
        if (isWcsFitsKey(it->first)) {
            it = outMeta.fitsKeywords.erase(it);
        } else {
            ++it;
        }
    }
    outMeta.fitsCards.erase(
        std::remove_if(outMeta.fitsCards.begin(), outMeta.fitsCards.end(),
                       [](const FitsCard& c) { return isWcsFitsKey(c.key); }),
        outMeta.fitsCards.end());

    // Inherit reference WCS if available, otherwise clear WCS status
    if (refMeta.wcsSolved) {
        outMeta.wcsSolved = true;
        outMeta.wcsRaCenter = refMeta.wcsRaCenter;
        outMeta.wcsDecCenter = refMeta.wcsDecCenter;
        outMeta.wcsPixelScale = refMeta.wcsPixelScale;
        outMeta.wcsRotation = refMeta.wcsRotation;

        for (const auto& [k, v] : refMeta.fitsKeywords) {
            if (isWcsFitsKey(k)) {
                outMeta.fitsKeywords[k] = v;
            }
        }
        for (const auto& card : refMeta.fitsCards) {
            if (isWcsFitsKey(card.key)) {
                outMeta.fitsCards.push_back(card);
            }
        }
    } else {
        outMeta.wcsSolved = false;
        outMeta.wcsRaCenter = 0.0;
        outMeta.wcsDecCenter = 0.0;
        outMeta.wcsPixelScale = 0.0;
        outMeta.wcsRotation = 0.0;
    }

    return outMeta;
}

static inline double evalSipPoly(const std::vector<FrameAlignmentAlgorithm::SipTerm>& terms,
                                 double u, double v) {
    double sum = 0.0;
    for (const auto& t : terms) {
        double up = 1.0;
        for (int i = 0; i < t.p; ++i) up *= u;
        double vp = 1.0;
        for (int j = 0; j < t.q; ++j) vp *= v;
        sum += t.coeff * up * vp;
    }
    return sum;
}

static inline void evalSipPolyAndGrad(const std::vector<FrameAlignmentAlgorithm::SipTerm>& terms,
                                      double u, double v,
                                      double& val, double& ddu, double& ddv) {
    val = 0.0;
    ddu = 0.0;
    ddv = 0.0;
    for (const auto& t : terms) {
        double up = 1.0;
        double upm1 = 0.0;
        if (t.p > 0) {
            for (int i = 0; i < t.p - 1; ++i) up *= u;
            upm1 = up;
            up *= u;
        }
        double vp = 1.0;
        double vpm1 = 0.0;
        if (t.q > 0) {
            for (int j = 0; j < t.q - 1; ++j) vp *= v;
            vpm1 = vp;
            vp *= v;
        }
        val += t.coeff * up * vp;
        if (t.p > 0) ddu += t.coeff * t.p * upm1 * vp;
        if (t.q > 0) ddv += t.coeff * t.q * up * vpm1;
    }
}

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// WcsModel implementation
// ─────────────────────────────────────────────────────────────────────────────

bool FrameAlignmentAlgorithm::WcsModel::fromMetadata(const ImageMetadata& meta,
                                                     int width, int height,
                                                     WcsModel& out) {
    out = WcsModel{};
    if (width <= 0 || height <= 0) return false;

    auto getDouble = [&](const std::string& key, double& val) -> bool {
        auto it = meta.fitsKeywords.find(key);
        if (it == meta.fitsKeywords.end()) return false;
        try {
            val = std::stod(it->second);
            return std::isfinite(val);
        } catch (...) {
            return false;
        }
    };

    double crval1 = meta.wcsRaCenter;
    double crval2 = meta.wcsDecCenter;
    const bool hasCrval = getDouble("CRVAL1", crval1) && getDouble("CRVAL2", crval2);
    if (!meta.wcsSolved && !hasCrval) {
        return false;
    }

    double crpix1 = width / 2.0 + 0.5;
    double crpix2 = height / 2.0 + 0.5;
    getDouble("CRPIX1", crpix1);
    getDouble("CRPIX2", crpix2);

    double cd11 = 0.0, cd12 = 0.0, cd21 = 0.0, cd22 = 0.0;
    bool hasMatrix = getDouble("CD1_1", cd11) && getDouble("CD1_2", cd12) &&
                     getDouble("CD2_1", cd21) && getDouble("CD2_2", cd22);

    if (!hasMatrix) {
        double cdelt1 = 0.0, cdelt2 = 0.0;
        if (getDouble("CDELT1", cdelt1) && getDouble("CDELT2", cdelt2)) {
            double pc11 = 1.0, pc12 = 0.0, pc21 = 0.0, pc22 = 1.0;
            bool hasPC = getDouble("PC1_1", pc11) || getDouble("PC1_2", pc12) ||
                         getDouble("PC2_1", pc21) || getDouble("PC2_2", pc22);
            if (hasPC) {
                getDouble("PC1_1", pc11);
                getDouble("PC1_2", pc12);
                getDouble("PC2_1", pc21);
                getDouble("PC2_2", pc22);
                cd11 = cdelt1 * pc11;
                cd12 = cdelt1 * pc12;
                cd21 = cdelt2 * pc21;
                cd22 = cdelt2 * pc22;
            } else {
                double crota2 = 0.0;
                getDouble("CROTA2", crota2);
                double rotRad = crota2 * kDeg2Rad;
                double cosR = std::cos(rotRad);
                double sinR = std::sin(rotRad);
                cd11 = cdelt1 * cosR;
                cd12 = -cdelt2 * sinR;
                cd21 = cdelt1 * sinR;
                cd22 = cdelt2 * cosR;
            }
            hasMatrix = true;
        }
    }

    if (!hasMatrix) {
        if (!meta.wcsSolved || meta.wcsPixelScale <= 0.0) {
            return false;
        }
        double scaleDeg = meta.wcsPixelScale / 3600.0;
        double rotRad = meta.wcsRotation * kDeg2Rad;
        double cosT = std::cos(rotRad);
        double sinT = std::sin(rotRad);
        cd11 = -scaleDeg * cosT;
        cd12 =  scaleDeg * sinT;
        cd21 =  scaleDeg * sinT;
        cd22 =  scaleDeg * cosT;
    }

    const double det = cd11 * cd22 - cd12 * cd21;
    if (!std::isfinite(det) || std::abs(det) < 1e-18) {
        return false;
    }

    out.crval1 = crval1;
    out.crval2 = crval2;
    out.crpix1 = crpix1;
    out.crpix2 = crpix2;
    out.cd11 = cd11;
    out.cd12 = cd12;
    out.cd21 = cd21;
    out.cd22 = cd22;
    out.invCd11 =  cd22 / det;
    out.invCd12 = -cd12 / det;
    out.invCd21 = -cd21 / det;
    out.invCd22 =  cd11 / det;
    out.pixelScaleArcsec = std::sqrt(std::abs(det)) * 3600.0;

    const double ra0 = crval1 * kDeg2Rad;
    const double dec0 = crval2 * kDeg2Rad;
    const double cosRa = std::cos(ra0), sinRa = std::sin(ra0);
    const double cosDec = std::cos(dec0), sinDec = std::sin(dec0);

    out.n    = { cosDec * cosRa,  cosDec * sinRa, sinDec };
    out.eXi  = { -sinRa,          cosRa,          0.0 };
    out.eEta = { -sinDec * cosRa, -sinDec * sinRa, cosDec };

    auto loadSip = [&](const std::string& orderKey, const std::string& prefix,
                       std::vector<SipTerm>& dst) {
        double orderD = 0.0;
        if (!getDouble(orderKey, orderD)) return;
        int order = static_cast<int>(std::round(orderD));
        if (order < 2 || order > 9) return;
        for (int p = 0; p <= order; ++p) {
            for (int q = 0; q <= order - p; ++q) {
                double coeff = 0.0;
                if (getDouble(prefix + std::to_string(p) + "_" + std::to_string(q), coeff) && coeff != 0.0) {
                    dst.push_back({p, q, coeff});
                }
            }
        }
    };

    loadSip("A_ORDER",  "A_",  out.sipA);
    loadSip("B_ORDER",  "B_",  out.sipB);
    loadSip("AP_ORDER", "AP_", out.sipAP);
    loadSip("BP_ORDER", "BP_", out.sipBP);

    out.valid = true;
    return true;
}

void FrameAlignmentAlgorithm::WcsModel::pixelToRay(double px, double py,
                                                   double& vx, double& vy, double& vz) const {
    const double u = (px + 1.0) - crpix1;
    const double v = (py + 1.0) - crpix2;

    double uCorr = u;
    double vCorr = v;
    if (!sipA.empty()) uCorr += evalSipPoly(sipA, u, v);
    if (!sipB.empty()) vCorr += evalSipPoly(sipB, u, v);

    const double xi  = (cd11 * uCorr + cd12 * vCorr) * kDeg2Rad;
    const double eta = (cd21 * uCorr + cd22 * vCorr) * kDeg2Rad;

    vx = n[0] + xi * eXi[0] + eta * eEta[0];
    vy = n[1] + xi * eXi[1] + eta * eEta[1];
    vz = n[2] + xi * eXi[2] + eta * eEta[2];
}

bool FrameAlignmentAlgorithm::WcsModel::rayToPixel(double vx, double vy, double vz,
                                                   double& px, double& py) const {
    const double denom = vx * n[0] + vy * n[1] + vz * n[2];
    if (denom <= 1e-9) {
        return false; // Point is >= 90 deg from tangent point
    }

    const double invDenom = 1.0 / denom;
    const double xiDeg  = ((vx * eXi[0]  + vy * eXi[1]  + vz * eXi[2])  * invDenom) * kRad2Deg;
    const double etaDeg = ((vx * eEta[0] + vy * eEta[1] + vz * eEta[2]) * invDenom) * kRad2Deg;

    const double uCorr = invCd11 * xiDeg + invCd12 * etaDeg;
    const double vCorr = invCd21 * xiDeg + invCd22 * etaDeg;

    double u = uCorr;
    double v = vCorr;

    if (!sipA.empty() || !sipB.empty()) {
        // Initial guess from inverse SIP polynomials AP/BP when available
        if (!sipAP.empty()) u = uCorr + evalSipPoly(sipAP, uCorr, vCorr);
        if (!sipBP.empty()) v = vCorr + evalSipPoly(sipBP, uCorr, vCorr);

        // Refine exact inverse of forward SIP via Newton-Raphson:
        //   F(u, v) = u + f(u, v) - uCorr = 0
        //   G(u, v) = v + g(u, v) - vCorr = 0
        for (int iter = 0; iter < 6; ++iter) {
            double fVal = 0.0, dfdu = 0.0, dfdv = 0.0;
            double gVal = 0.0, dgdu = 0.0, dgdv = 0.0;
            if (!sipA.empty()) evalSipPolyAndGrad(sipA, u, v, fVal, dfdu, dfdv);
            if (!sipB.empty()) evalSipPolyAndGrad(sipB, u, v, gVal, dgdu, dgdv);

            const double r1 = (u + fVal) - uCorr;
            const double r2 = (v + gVal) - vCorr;
            if (r1 * r1 + r2 * r2 < 1e-18) break;

            const double j11 = 1.0 + dfdu;
            const double j12 = dfdv;
            const double j21 = dgdu;
            const double j22 = 1.0 + dgdv;
            const double jDet = j11 * j22 - j12 * j21;
            if (std::abs(jDet) < 1e-12) return false;

            const double du = ( j22 * r1 - j12 * r2) / jDet;
            const double dv = (-j21 * r1 + j11 * r2) / jDet;
            u -= du;
            v -= dv;
            if (du * du + dv * dv < 1e-18) break;
        }
    }

    px = u + crpix1 - 1.0;
    py = v + crpix2 - 1.0;
    return std::isfinite(px) && std::isfinite(py);
}

bool FrameAlignmentAlgorithm::WcsModel::pixelToSky(double px, double py,
                                                   double& raDeg, double& decDeg) const {
    if (!valid) return false;
    double vx = 0.0, vy = 0.0, vz = 0.0;
    pixelToRay(px, py, vx, vy, vz);
    const double norm = std::sqrt(vx * vx + vy * vy + vz * vz);
    if (norm <= 0.0) return false;
    vx /= norm; vy /= norm; vz /= norm;

    decDeg = std::asin(std::clamp(vz, -1.0, 1.0)) * kRad2Deg;
    raDeg = std::atan2(vy, vx) * kRad2Deg;
    while (raDeg < 0.0) raDeg += 360.0;
    while (raDeg >= 360.0) raDeg -= 360.0;
    return std::isfinite(raDeg) && std::isfinite(decDeg);
}

bool FrameAlignmentAlgorithm::WcsModel::skyToPixel(double raDeg, double decDeg,
                                                   double& px, double& py) const {
    if (!valid) return false;
    const double ra = raDeg * kDeg2Rad;
    const double dec = decDeg * kDeg2Rad;
    const double cosDec = std::cos(dec);
    return rayToPixel(cosDec * std::cos(ra), cosDec * std::sin(ra), std::sin(dec), px, py);
}

bool FrameAlignmentAlgorithm::hasValidWcs(const ImageVariant& img) {
    try {
        int w = 0, h = 0;
        ImageMetadata meta;
        getImageDimensionsAndMeta(img, w, h, meta);
        WcsModel model;
        return WcsModel::fromMetadata(meta, w, h, model);
    } catch (...) {
        return false;
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Core Alignment Entry Point
// ─────────────────────────────────────────────────────────────────────────────

FrameAlignmentAlgorithm::AlignmentInfo FrameAlignmentAlgorithm::alignImages(
        const ImageVariant& refImg,
        const ImageVariant& targetImg,
        const Params& params,
        ProgressCallback progress) {

    int refW = 0, refH = 0;
    int tgtW = 0, tgtH = 0;
    ImageMetadata refMeta, tgtMeta;
    getImageDimensionsAndMeta(refImg, refW, refH, refMeta);
    getImageDimensionsAndMeta(targetImg, tgtW, tgtH, tgtMeta);

    int threads = params.threads;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    const float fillValue = (params.fillMode == "nan")
        ? std::numeric_limits<float>::quiet_NaN()
        : 0.0f;

    WcsModel refWcs, tgtWcs;
    const bool refHasWcs = WcsModel::fromMetadata(refMeta, refW, refH, refWcs);
    const bool tgtHasWcs = WcsModel::fromMetadata(tgtMeta, tgtW, tgtH, tgtWcs);

    std::string chosenMethod = params.method;
    if (chosenMethod == "auto") {
        chosenMethod = (refHasWcs && tgtHasWcs) ? "wcs" : "constellation";
    } else if (chosenMethod != "wcs" && chosenMethod != "constellation") {
        throw std::runtime_error("FrameAlignment: unknown method '" + chosenMethod +
                                 "' (expected 'auto', 'wcs', or 'constellation').");
    }

    AlignmentInfo info;
    info.methodUsed = chosenMethod;

    if (progress) progress(5);

    if (chosenMethod == "wcs") {
        if (!refHasWcs || !tgtHasWcs) {
            std::string missing;
            if (!refHasWcs && !tgtHasWcs) missing = "neither the reference nor the target image has";
            else if (!refHasWcs) missing = "the reference image does not have";
            else missing = "the target image does not have";
            throw std::runtime_error("FrameAlignment (WCS): " + missing +
                                     " a valid astrometric WCS solution. Plate-solve both images first or use Constellation Matching.");
        }

        // Compute local affine diagnostics around reference image center
        const double cx = 0.5 * (refW - 1);
        const double cy = 0.5 * (refH - 1);
        auto mapRefToTgt = [&](double xr, double yr, double& xt, double& yt) -> bool {
            double vx = 0.0, vy = 0.0, vz = 0.0;
            refWcs.pixelToRay(xr, yr, vx, vy, vz);
            return tgtWcs.rayToPixel(vx, vy, vz, xt, yt);
        };

        double tx0 = 0.0, ty0 = 0.0, tx1 = 0.0, ty1 = 0.0, tx2 = 0.0, ty2 = 0.0;
        if (mapRefToTgt(cx, cy, tx0, ty0) &&
            mapRefToTgt(cx + 1.0, cy, tx1, ty1) &&
            mapRefToTgt(cx, cy + 1.0, tx2, ty2)) {
            // Local Jacobian of backward map (ref -> tgt): J_inv = [ia, ib; ic, id]
            const double ia = tx1 - tx0, ib = tx2 - tx0;
            const double ic = ty1 - ty0, id = ty2 - ty0;
            const double itx = tx0 - (ia * cx + ib * cy);
            const double ity = ty0 - (ic * cx + id * cy);
            const std::array<double, 6> invApprox = {ia, ib, itx, ic, id, ity};
            info.approxAffine = MathUtils::invertAffine(invApprox);

            const double a = info.approxAffine[0];
            const double b = info.approxAffine[1];
            const double c = info.approxAffine[3];
            const double d = info.approxAffine[4];
            info.scaleRatio = std::sqrt(std::abs(a * d - b * c));
            info.rotationDeg = std::atan2(c - b, a + d) * kRad2Deg;
            auto [cdx, cdy] = MathUtils::centerShift(info.approxAffine, tgtW, tgtH);
            info.centerDx = cdx;
            info.centerDy = cdy;
        }

        if (progress) progress(15);

        if (std::holds_alternative<GrayscaleImagePtr>(targetImg)) {
            auto warped = Warping::warpGrayscaleWithMapper(
                std::get<GrayscaleImagePtr>(targetImg),
                refW, refH, mapRefToTgt, params.interpolation, fillValue);
            if (!warped) throw std::runtime_error("FrameAlignment: WCS grayscale warping failed.");
            warped->setMetadata(buildAlignedMetadata(refMeta, tgtMeta));
            info.alignedImage = warped;
        } else {
            auto warped = Warping::warpRGBWithMapper(
                std::get<RGBImagePtr>(targetImg),
                refW, refH, mapRefToTgt, params.interpolation, fillValue);
            if (!warped) throw std::runtime_error("FrameAlignment: WCS RGB warping failed.");
            warped->setMetadata(buildAlignedMetadata(refMeta, tgtMeta));
            info.alignedImage = warped;
        }

        if (progress) progress(100);
        return info;
    }

    // ── Constellation Matching mode ─────────────────────────────────────────
    auto refGray = extractDetectionGrayscale(refImg);
    auto tgtGray = extractDetectionGrayscale(targetImg);

    const int maxRefined = std::max(params.maxStars, 250);
    auto refStars = StarFinder::findStars(refGray, 10000, params.snrMin, "adaptive", 10, 1.5, 0.9, maxRefined);
    if (progress) progress(35);

    auto tgtStars = StarFinder::findStars(tgtGray, 10000, params.snrMin, "adaptive", 10, 1.5, 0.9, maxRefined);
    if (progress) progress(60);

    if (refStars.size() < 3) {
        throw std::runtime_error("FrameAlignment: found too few stars in reference image (" +
                                 std::to_string(refStars.size()) + "). Try lowering Min Star SNR.");
    }
    if (tgtStars.size() < 3) {
        throw std::runtime_error("FrameAlignment: found too few stars in target image (" +
                                 std::to_string(tgtStars.size()) + "). Try lowering Min Star SNR.");
    }

    const bool useAffine = (params.transformModel != "rigid");
    const bool allowScale = useAffine && params.allowScaleChange;

    auto alignRes = ConstellationMatcher::match(
        refStars, tgtStars, 7, params.matchTolerance, useAffine, params.maxStars, allowScale);

    if (!alignRes.success) {
        throw std::runtime_error("FrameAlignment: constellation matching failed to find a valid transform (" +
                                 std::to_string(refStars.size()) + " ref stars, " +
                                 std::to_string(tgtStars.size()) + " target stars). "
                                 "Try adjusting Min Star SNR, Match Tolerance, or enabling Affine + Scale Change.");
    }

    if (progress) progress(75);

    info.approxAffine = alignRes.transform;
    info.matchedStars = alignRes.matchedStars;
    info.rmsError = alignRes.rmsError;

    const double a = alignRes.transform[0];
    const double b = alignRes.transform[1];
    const double c = alignRes.transform[3];
    const double d = alignRes.transform[4];
    info.scaleRatio = std::sqrt(std::abs(a * d - b * c));
    info.rotationDeg = std::atan2(c - b, a + d) * kRad2Deg;
    auto [cdx, cdy] = MathUtils::centerShift(alignRes.transform, tgtW, tgtH);
    info.centerDx = cdx;
    info.centerDy = cdy;

    if (std::holds_alternative<GrayscaleImagePtr>(targetImg)) {
        auto warped = Warping::warpGrayscaleToSize(
            std::get<GrayscaleImagePtr>(targetImg),
            alignRes.transform, refW, refH, params.interpolation, fillValue);
        if (!warped) throw std::runtime_error("FrameAlignment: affine grayscale warping failed.");
        warped->setMetadata(buildAlignedMetadata(refMeta, tgtMeta));
        info.alignedImage = warped;
    } else {
        auto warped = Warping::warpRGBToSize(
            std::get<RGBImagePtr>(targetImg),
            alignRes.transform, refW, refH, params.interpolation, fillValue);
        if (!warped) throw std::runtime_error("FrameAlignment: affine RGB warping failed.");
        warped->setMetadata(buildAlignedMetadata(refMeta, tgtMeta));
        info.alignedImage = warped;
    }

    if (progress) progress(100);
    return info;
}

// ─────────────────────────────────────────────────────────────────────────────
// Algorithm::execute
// ─────────────────────────────────────────────────────────────────────────────

void FrameAlignmentAlgorithm::execute(WorkspaceRegistry& workspace,
                                      const std::map<std::string, std::string>& config,
                                      ProgressCallback progress) {
    const std::string refName = config.count("reference_name") ? config.at("reference_name") : "";
    const std::string inputName = config.count("input_name") ? config.at("input_name") : "";
    std::string outputName = config.count("output_name") ? config.at("output_name") : "";

    if (refName.empty()) {
        throw std::runtime_error("FrameAlignment: missing 'reference_name'.");
    }
    if (inputName.empty()) {
        throw std::runtime_error("FrameAlignment: missing 'input_name'.");
    }
    if (outputName.empty()) {
        outputName = inputName + "_aligned";
    }
    if (!workspace.contains(refName)) {
        throw std::runtime_error("FrameAlignment: reference image '" + refName + "' not found in workspace.");
    }
    if (!workspace.contains(inputName)) {
        throw std::runtime_error("FrameAlignment: target image '" + inputName + "' not found in workspace.");
    }

    WorkspaceElement refElem = workspace.getElement(refName);
    WorkspaceElement tgtElem = workspace.getElement(inputName);

    auto toImageVariant = [](const WorkspaceElement& elem, const std::string& label) -> ImageVariant {
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            return std::get<GrayscaleImagePtr>(elem);
        }
        if (std::holds_alternative<RGBImagePtr>(elem)) {
            return std::get<RGBImagePtr>(elem);
        }
        throw std::runtime_error("FrameAlignment: '" + label + "' must be a single Grayscale or RGB image (not a batch).");
    };

    ImageVariant refImg = toImageVariant(refElem, refName);
    ImageVariant tgtImg = toImageVariant(tgtElem, inputName);

    Params p;
    if (config.count("method") && !config.at("method").empty())
        p.method = config.at("method");
    if (config.count("interpolation") && !config.at("interpolation").empty())
        p.interpolation = config.at("interpolation");
    if (config.count("fill_mode") && !config.at("fill_mode").empty())
        p.fillMode = config.at("fill_mode");
    if (config.count("transformation_model") && !config.at("transformation_model").empty())
        p.transformModel = config.at("transformation_model");
    if (config.count("allow_scale_change"))
        p.allowScaleChange = (config.at("allow_scale_change") == "true");
    if (config.count("snr_min") && !config.at("snr_min").empty())
        p.snrMin = std::stod(config.at("snr_min"));
    if (config.count("max_stars") && !config.at("max_stars").empty())
        p.maxStars = std::stoi(config.at("max_stars"));
    if (config.count("match_tolerance") && !config.at("match_tolerance").empty())
        p.matchTolerance = std::stod(config.at("match_tolerance"));
    if (config.count("threads") && !config.at("threads").empty())
        p.threads = std::stoi(config.at("threads"));

    Logger::header("FrameAlignment",
                   QString("Aligning '%1' -> reference '%2' (output: '%3', method: %4, interp: %5, fill: %6)")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(refName))
                       .arg(QString::fromStdString(outputName))
                       .arg(QString::fromStdString(p.method))
                       .arg(QString::fromStdString(p.interpolation))
                       .arg(QString::fromStdString(p.fillMode)));

    QElapsedTimer timer;
    timer.start();

    AlignmentInfo result = alignImages(refImg, tgtImg, p, progress);

    // Record operation history entry on output image metadata
    auto recordHistory = [&](ImageMetadata& meta) {
        auto histParams = config;
        histParams["method_used"] = result.methodUsed;
        meta.operationHistory.push(OperationRecord::makeAlgorithm(
            "FrameAlignment",
            histParams,
            QJsonObject(),
            "FrameAlignment (" + result.methodUsed + ") -> ref '" + refName + "'"));
    };

    if (std::holds_alternative<GrayscaleImagePtr>(result.alignedImage)) {
        auto g = std::get<GrayscaleImagePtr>(result.alignedImage);
        ImageMetadata m = g->metadata();
        recordHistory(m);
        g->setMetadata(m);
        if (workspace.contains(outputName)) workspace.unregisterElement(outputName);
        workspace.registerElement(outputName, g);
    } else {
        auto rgb = std::get<RGBImagePtr>(result.alignedImage);
        ImageMetadata m = rgb->metadata();
        recordHistory(m);
        rgb->setMetadata(m);
        if (workspace.contains(outputName)) workspace.unregisterElement(outputName);
        workspace.registerElement(outputName, rgb);
    }

    if (result.methodUsed == "wcs") {
        Logger::success("FrameAlignment",
                        QString("Aligned '%1' into '%2' via WCS reprojection (scale=%3x, rot=%4 deg, center shift=(%5, %6) px) in %7 ms.")
                            .arg(QString::fromStdString(inputName))
                            .arg(QString::fromStdString(outputName))
                            .arg(result.scaleRatio, 0, 'f', 4)
                            .arg(result.rotationDeg, 0, 'f', 3)
                            .arg(result.centerDx, 0, 'f', 2)
                            .arg(result.centerDy, 0, 'f', 2)
                            .arg(timer.elapsed()));
    } else {
        Logger::success("FrameAlignment",
                        QString("Aligned '%1' into '%2' via Constellation Matching (%3 stars, RMS=%4 px, scale=%5x, rot=%6 deg, center shift=(%7, %8) px) in %9 ms.")
                            .arg(QString::fromStdString(inputName))
                            .arg(QString::fromStdString(outputName))
                            .arg(result.matchedStars)
                            .arg(result.rmsError, 0, 'f', 3)
                            .arg(result.scaleRatio, 0, 'f', 4)
                            .arg(result.rotationDeg, 0, 'f', 3)
                            .arg(result.centerDx, 0, 'f', 2)
                            .arg(result.centerDy, 0, 'f', 2)
                            .arg(timer.elapsed()));
    }
}

} // namespace blastro
