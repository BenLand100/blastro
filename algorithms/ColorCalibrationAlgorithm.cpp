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

#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/SirilCatalogReader.h"
#include "algorithms/SirilSpccDatabase.h"
#include "algorithms/StarFinder.h"
#include "core/MathUtils.h"
#include "core/WorkspaceRegistry.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QByteArray>
#include <QElapsedTimer>
#include <QUrl>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <sstream>
#include <mutex>
#include <map>
#include <set>
#include <iomanip>

namespace blastro {

static std::mutex s_catalogCacheMutex;
static std::map<std::string, std::vector<CatalogStar>> s_catalogCache;

// ─────────────────────────────────────────────────────────────────────────────
// File-static helpers (downsample, star detection, aperture photometry, curl)
// ─────────────────────────────────────────────────────────────────────────────

static constexpr double kPi = 3.14159265358979323846;
static constexpr double kDeg2Rad = kPi / 180.0;
static constexpr double kRad2Deg = 180.0 / kPi;

static GrayscaleImagePtr downsample2x(GrayscaleImagePtr src) {
    int sw = src->width(), sh = src->height();
    int dw = sw / 2, dh = sh / 2;
    auto dst = std::make_shared<GrayscaleImage>(dw, dh);
    const float* s = src->buffer()->data();
    float* d = dst->buffer()->data();
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {
            float v00 = s[(2*y)*sw+(2*x)];
            float v01 = s[(2*y)*sw+(2*x+1)];
            float v10 = s[(2*y+1)*sw+(2*x)];
            float v11 = s[(2*y+1)*sw+(2*x+1)];
            float sum = 0.0f;
            int cnt = 0;
            if (std::isfinite(v00)) { sum += v00; ++cnt; }
            if (std::isfinite(v01)) { sum += v01; ++cnt; }
            if (std::isfinite(v10)) { sum += v10; ++cnt; }
            if (std::isfinite(v11)) { sum += v11; ++cnt; }
            d[y * dw + x] = (cnt > 0) ? (sum / cnt) : 0.0f;
        }
    }
    return dst;
}

static GrayscaleImagePtr computeLuminance(RGBImagePtr src) {
    int w = src->width(), h = src->height();
    auto lum = std::make_shared<GrayscaleImage>(w, h);
    const float* rData = src->r()->buffer()->data();
    const float* gData = src->g()->buffer()->data();
    const float* bData = src->b()->buffer()->data();
    float* lumData = lum->buffer()->data();
    size_t numPixels = static_cast<size_t>(w) * h;
    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < numPixels; ++i) {
        float r = std::isfinite(rData[i]) ? rData[i] : 0.0f;
        float g = std::isfinite(gData[i]) ? gData[i] : 0.0f;
        float b = std::isfinite(bData[i]) ? bData[i] : 0.0f;
        lumData[i] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    }
    return lum;
}

static std::vector<Star> detectImageStarsForCalibration(RGBImagePtr src, int maxImgStars, double minSnr = 5.0) {
    int w = src->width();
    int h = src->height();
    GrayscaleImagePtr lumProc = computeLuminance(src);
    double scaleFactor = 1.0;
    if (w > 2000 || h > 2000) {
        scaleFactor = 2.0;
        lumProc = downsample2x(lumProc);
    }

    // Scale minFwhm inversely with downsampling so sharp stars (e.g. FWHM 2.0-3.0 px)
    // on high-res sensors (>2000 px) are not rejected after 2x binning.
    double minFwhm = (scaleFactor > 1.0) ? 0.75 : 1.2;
    int patchRad = (scaleFactor > 1.0) ? 6 : 8;
    int maxRefined = std::max(100, maxImgStars / 2);

    std::vector<Star> imgStars = StarFinder::findStars(
        lumProc, maxImgStars, minSnr, "adaptive", patchRad, minFwhm, 0.85, maxRefined);

    if (scaleFactor > 1.0) {
        for (auto& st : imgStars) {
            st.x = st.x * scaleFactor + 0.5;
            st.y = st.y * scaleFactor + 0.5;
            st.fwhm *= scaleFactor;
        }
    }
    return imgStars;
}

// Great-circle angular separation in degrees (RA 0/360 wrap-safe)
static double angularSepDeg(double ra1Deg, double dec1Deg, double ra2Deg, double dec2Deg) {
    double dRa = ra2Deg - ra1Deg;
    if (dRa > 180.0) dRa -= 360.0;
    if (dRa < -180.0) dRa += 360.0;
    double sinHalfD = std::sin(0.5 * (dec2Deg - dec1Deg) * kDeg2Rad);
    double sinHalfR = std::sin(0.5 * dRa * kDeg2Rad);
    double a = sinHalfD * sinHalfD +
               std::cos(dec1Deg * kDeg2Rad) * std::cos(dec2Deg * kDeg2Rad) * sinHalfR * sinHalfR;
    a = std::clamp(a, 0.0, 1.0);
    return 2.0 * std::asin(std::sqrt(a)) * kRad2Deg;
}

static double computeFovRadiusDeg(const ImageMetadata& meta, int w, int h, double centerRa, double centerDec) {
    double maxCornerDeg = 0.0;
    const double corners[4][2] = {
        {0.0, 0.0},
        {static_cast<double>(w - 1), 0.0},
        {0.0, static_cast<double>(h - 1)},
        {static_cast<double>(w - 1), static_cast<double>(h - 1)}
    };
    for (int i = 0; i < 4; ++i) {
        double cRa = 0.0, cDec = 0.0;
        if (ColorCalibrationAlgorithm::pixelToSky(corners[i][0], corners[i][1], meta, w, h, cRa, cDec)) {
            double sep = angularSepDeg(centerRa, centerDec, cRa, cDec);
            if (std::isfinite(sep) && sep > maxCornerDeg && sep < 45.0) {
                maxCornerDeg = sep;
            }
        }
    }
    if (maxCornerDeg > 0.01) {
        return maxCornerDeg * 1.05; // 5% safety margin
    }
    double fallback = (std::max(w, h) * (meta.wcsPixelScale > 0.0 ? meta.wcsPixelScale : 1.0)) / 3600.0 * 0.7;
    return (fallback < 0.05) ? 0.5 : fallback;
}

// Measure circular aperture flux with local sky annulus median background subtraction.
// Falls back to global background shift if the annulus has too few valid pixels.
static bool measureStarAperture(const float* rData, const float* gData, const float* bData,
                                int w, int h, const Star& st,
                                float globalR, float globalG, float globalB,
                                double& sumR, double& sumG, double& sumB,
                                bool& outOfBounds, bool& saturated) {
    outOfBounds = false;
    saturated = false;
    sumR = sumG = sumB = 0.0;

    int cx = static_cast<int>(std::round(st.x));
    int cy = static_cast<int>(std::round(st.y));
    double fwhm = std::clamp(st.fwhm, 1.5, 16.0);
    int rad = std::max(2, static_cast<int>(std::ceil(fwhm * 1.5)));

    if (cx - rad < 0 || cx + rad >= w || cy - rad < 0 || cy + rad >= h) {
        outOfBounds = true;
        return false;
    }

    // Local sky annulus [rIn, rOut] for gradient- and nebula-immune photometry
    int rIn  = std::max(rad + 2, static_cast<int>(std::ceil(fwhm * 2.2)));
    int rOut = std::min(rIn + 6, std::max(rIn + 3, static_cast<int>(std::ceil(fwhm * 3.5))));
    int rIn2 = rIn * rIn;
    int rOut2 = rOut * rOut;

    std::vector<float> skyR, skyG, skyB;
    skyR.reserve(128);
    skyG.reserve(128);
    skyB.reserve(128);

    int yMin = std::max(0, cy - rOut);
    int yMax = std::min(h - 1, cy + rOut);
    int xMin = std::max(0, cx - rOut);
    int xMax = std::min(w - 1, cx + rOut);
    for (int y = yMin; y <= yMax; ++y) {
        int dy = y - cy;
        for (int x = xMin; x <= xMax; ++x) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 >= rIn2 && d2 <= rOut2) {
                size_t idx = static_cast<size_t>(y) * w + x;
                float pR = rData[idx], pG = gData[idx], pB = bData[idx];
                if (std::isfinite(pR) && std::isfinite(pG) && std::isfinite(pB)) {
                    skyR.push_back(pR);
                    skyG.push_back(pG);
                    skyB.push_back(pB);
                }
            }
        }
    }

    float bgR = (skyR.size() >= 8) ? MathUtils::computeMedian(skyR) : globalR;
    float bgG = (skyG.size() >= 8) ? MathUtils::computeMedian(skyG) : globalG;
    float bgB = (skyB.size() >= 8) ? MathUtils::computeMedian(skyB) : globalB;

    int rad2 = rad * rad;
    for (int dy = -rad; dy <= rad; ++dy) {
        for (int dx = -rad; dx <= rad; ++dx) {
            if (dx * dx + dy * dy > rad2) continue;
            size_t idx = static_cast<size_t>(cy + dy) * w + (cx + dx);
            float pR = rData[idx];
            float pG = gData[idx];
            float pB = bData[idx];
            if (!std::isfinite(pR) || !std::isfinite(pG) || !std::isfinite(pB)) {
                outOfBounds = true;
                return false;
            }
            if (pR > 0.95f || pG > 0.95f || pB > 0.95f) {
                saturated = true;
                return false;
            }
            sumR += std::max(0.0f, pR - bgR);
            sumG += std::max(0.0f, pG - bgG);
            sumB += std::max(0.0f, pB - bgB);
        }
    }
    return true;
}

struct StarCrossMatch {
    size_t imgIdx = 0;
    size_t catIdx = 0;
    double distArcsec = 0.0;
};

// 1-to-1 nearest cross-match between detected image stars and catalog stars within matchRadiusArcsec.
static std::vector<StarCrossMatch> crossMatchStars(const std::vector<Star>& imgStars,
                                                   const std::vector<CatalogStar>& catStars,
                                                   const ImageMetadata& meta,
                                                   int w, int h,
                                                   double matchRadiusArcsec,
                                                   double& medianResidualArcsecOut) {
    medianResidualArcsecOut = 0.0;
    double effRadiusArcsec = std::max(1.0, matchRadiusArcsec);
    double matchRadiusDeg = effRadiusArcsec / 3600.0;

    // For each catalog star, keep the single closest image star (enforces 1-to-1)
    std::map<size_t, StarCrossMatch> bestForCat;

    for (size_t i = 0; i < imgStars.size(); ++i) {
        double starRa = 0.0, starDec = 0.0;
        if (!ColorCalibrationAlgorithm::pixelToSky(imgStars[i].x, imgStars[i].y, meta, w, h, starRa, starDec)) {
            continue;
        }
        double cosDec = std::cos(starDec * kDeg2Rad);
        double minDistDeg = matchRadiusDeg;
        size_t bestCatIdx = static_cast<size_t>(-1);

        for (size_t j = 0; j < catStars.size(); ++j) {
            double dDec = catStars[j].dec - starDec;
            if (std::abs(dDec) > minDistDeg) continue;

            double rawDRa = catStars[j].ra - starRa;
            if (rawDRa > 180.0) rawDRa -= 360.0;
            if (rawDRa < -180.0) rawDRa += 360.0;
            double dRa = rawDRa * cosDec;
            if (std::abs(dRa) > minDistDeg) continue;

            double distDeg = std::sqrt(dRa * dRa + dDec * dDec);
            if (distDeg < minDistDeg) {
                minDistDeg = distDeg;
                bestCatIdx = j;
            }
        }

        if (bestCatIdx != static_cast<size_t>(-1)) {
            double distArcsec = minDistDeg * 3600.0;
            auto it = bestForCat.find(bestCatIdx);
            if (it == bestForCat.end() || distArcsec < it->second.distArcsec) {
                bestForCat[bestCatIdx] = StarCrossMatch{i, bestCatIdx, distArcsec};
            }
        }
    }

    std::vector<StarCrossMatch> matches;
    matches.reserve(bestForCat.size());
    std::vector<double> residuals;
    residuals.reserve(bestForCat.size());
    for (const auto& kv : bestForCat) {
        matches.push_back(kv.second);
        residuals.push_back(kv.second.distArcsec);
    }
    if (!residuals.empty()) {
        std::sort(residuals.begin(), residuals.end());
        medianResidualArcsecOut = residuals[residuals.size() / 2];
    }
    return matches;
}

// Run curl with periodic cancellation checks instead of blocking for 60+ seconds.
static bool runCurlWithCancel(const QStringList& args, int totalTimeoutMs,
                              const std::atomic<bool>* cancelFlag,
                              QByteArray& stdOut, bool& wasCancelled, bool& timedOut) {
    wasCancelled = false;
    timedOut = false;
    stdOut.clear();

    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        wasCancelled = true;
        return false;
    }

    QProcess proc;
    proc.start("curl", args);
    if (!proc.waitForStarted(3000)) {
        return false;
    }

    QElapsedTimer timer;
    timer.start();
    while (proc.state() != QProcess::NotRunning) {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
            wasCancelled = true;
            proc.kill();
            proc.waitForFinished(1000);
            return false;
        }
        if (timer.elapsed() >= totalTimeoutMs) {
            timedOut = true;
            proc.kill();
            proc.waitForFinished(1000);
            return false;
        }
        proc.waitForFinished(100);
    }

    stdOut = proc.readAllStandardOutput();
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// pixelToSky, fetchCatalogStars, computeBackgroundOffsets — class member statics
// ─────────────────────────────────────────────────────────────────────────────

bool ColorCalibrationAlgorithm::pixelToSky(double px, double py,
                                            const ImageMetadata& meta,
                                            int width, int height,
                                            double& ra, double& dec) {
    auto getDouble = [&](const std::string& key, double& outVal) {
        auto it = meta.fitsKeywords.find(key);
        if (it != meta.fitsKeywords.end()) {
            try {
                outVal = std::stod(it->second);
                return std::isfinite(outVal);
            } catch (...) {}
        }
        return false;
    };

    double crval1 = meta.wcsRaCenter;
    double crval2 = meta.wcsDecCenter;
    getDouble("CRVAL1", crval1);
    getDouble("CRVAL2", crval2);

    double crpix1 = width / 2.0 + 0.5;
    double crpix2 = height / 2.0 + 0.5;
    getDouble("CRPIX1", crpix1);
    getDouble("CRPIX2", crpix2);

    // Resolve linear WCS transformation matrix CD (deg/pixel):
    // 1. Direct CD1_1..CD2_2
    // 2. FITS standard PC1_1..PC2_2 * CDELT1/CDELT2 (used by Siril, PixInsight, etc.)
    // 3. Classic CDELT1/CDELT2 + CROTA2
    // 4. Fallback from summary meta.wcsPixelScale / meta.wcsRotation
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
        double scaleDeg = (meta.wcsPixelScale > 0.0 ? meta.wcsPixelScale : 1.0) / 3600.0;
        double rotRad = meta.wcsRotation * kDeg2Rad;
        double cosT = std::cos(rotRad);
        double sinT = std::sin(rotRad);
        // Standard astronomical sky parity (RA increases left/East, Dec increases up/North in FITS Y)
        cd11 = -scaleDeg * cosT;
        cd12 =  scaleDeg * sinT;
        cd21 =  scaleDeg * sinT;
        cd22 =  scaleDeg * cosT;
    }

    // FITS CRPIX1/CRPIX2 are 1-based pixel centers; BLastro pixel coords (px, py) are 0-based
    // with row 0 = FITS row 1 (no Y-flip in FitsIO).
    double u = (px + 1.0) - crpix1;
    double v = (py + 1.0) - crpix2;

    // Apply forward SIP distortion polynomials (RA---TAN-SIP / DEC--TAN-SIP) when present
    double aOrderD = 0.0, bOrderD = 0.0;
    int aOrder = getDouble("A_ORDER", aOrderD) ? static_cast<int>(std::round(aOrderD)) : 0;
    int bOrder = getDouble("B_ORDER", bOrderD) ? static_cast<int>(std::round(bOrderD)) : 0;
    double uCorr = u;
    double vCorr = v;
    if (aOrder >= 2 && aOrder <= 9) {
        double fuv = 0.0;
        double uPow = 1.0;
        for (int p = 0; p <= aOrder; ++p) {
            double vPow = 1.0;
            for (int q = 0; q <= aOrder - p; ++q) {
                double coeff = 0.0;
                if (getDouble("A_" + std::to_string(p) + "_" + std::to_string(q), coeff)) {
                    fuv += coeff * uPow * vPow;
                }
                vPow *= v;
            }
            uPow *= u;
        }
        uCorr += fuv;
    }
    if (bOrder >= 2 && bOrder <= 9) {
        double guv = 0.0;
        double uPow = 1.0;
        for (int p = 0; p <= bOrder; ++p) {
            double vPow = 1.0;
            for (int q = 0; q <= bOrder - p; ++q) {
                double coeff = 0.0;
                if (getDouble("B_" + std::to_string(p) + "_" + std::to_string(q), coeff)) {
                    guv += coeff * uPow * vPow;
                }
                vPow *= v;
            }
            uPow *= u;
        }
        vCorr += guv;
    }

    double xiDeg  = cd11 * uCorr + cd12 * vCorr;
    double etaDeg = cd21 * uCorr + cd22 * vCorr;

    double xi = xiDeg * kDeg2Rad;
    double eta = etaDeg * kDeg2Rad;
    double ra0 = crval1 * kDeg2Rad;
    double dec0 = crval2 * kDeg2Rad;

    double r = std::sqrt(xi * xi + eta * eta);
    if (r < 1e-10) {
        ra = crval1;
        dec = crval2;
        while (ra < 0.0) ra += 360.0;
        while (ra >= 360.0) ra -= 360.0;
        return true;
    }

    double sinDec0 = std::sin(dec0);
    double cosDec0 = std::cos(dec0);
    double atanR = std::atan(r);
    double sinAtanR = std::sin(atanR);
    double cosAtanR = std::cos(atanR);

    double sinDec = std::clamp(cosAtanR * sinDec0 + (eta * sinAtanR * cosDec0) / r, -1.0, 1.0);
    double decRad = std::asin(sinDec);
    double raRad = ra0 + std::atan2(xi * sinAtanR, r * cosDec0 * cosAtanR - eta * sinDec0 * sinAtanR);

    ra = raRad * kRad2Deg;
    dec = decRad * kRad2Deg;

    while (ra < 0.0) ra += 360.0;
    while (ra >= 360.0) ra -= 360.0;
    return std::isfinite(ra) && std::isfinite(dec);
}

std::vector<CatalogStar> ColorCalibrationAlgorithm::fetchCatalogStars(
        double raCenter, double decCenter, double radiusDeg,
        const std::string& catalog, const std::string& catalogPath,
        std::string& infoMsg, int maxStars, double minMag, double maxMag,
        const std::atomic<bool>* cancelFlag, StatusCallback statusCb) {
    std::vector<CatalogStar> result;
    auto reportStatus = [&](const std::string& msg) {
        if (statusCb) statusCb(msg);
    };
    auto isCancelled = [&]() -> bool {
        return cancelFlag && cancelFlag->load(std::memory_order_relaxed);
    };

    if (isCancelled()) {
        infoMsg = "Cancelled.";
        return result;
    }

    // Use the full field radius (clamped to [0.05, 5.0] deg) for both Siril and VizieR
    // so wide-field images receive catalog stars across the entire frame, not just the central 0.5 deg.
    double queryRadius = std::min(5.0, std::max(0.05, radiusDeg));
    std::string localFolder = (catalog == "gaia_dr3")
        ? (!catalogPath.empty() ? catalogPath : Preferences::instance().getSirilSpccCatalogFolder())
        : std::string();

    std::string cacheKey = (QString("%1_%2_%3_%4_%5_%6_%7_%8")
                            .arg(QString::fromStdString(catalog))
                            .arg(QString::fromStdString(localFolder))
                            .arg(raCenter, 0, 'f', 3)
                            .arg(decCenter, 0, 'f', 3)
                            .arg(queryRadius, 0, 'f', 3)
                            .arg(maxStars)
                            .arg(minMag, 0, 'f', 1)
                            .arg(maxMag, 0, 'f', 1)).toStdString();

    {
        std::lock_guard<std::mutex> lock(s_catalogCacheMutex);
        auto it = s_catalogCache.find(cacheKey);
        if (it != s_catalogCache.end() && !it->second.empty()) {
            return it->second;
        }
    }

    // Primary path for Gaia DR3: Siril HEALPix .dat catalog (1. local disk, 2. remote HTTP Range)
    // Legacy VizieR TAP / ASU servers below serve as automatic fallback.
    if (catalog == "gaia_dr3") {
        reportStatus(localFolder.empty()
            ? "Querying remote Siril Gaia DR3 XP catalog..."
            : "Reading Siril Gaia DR3 XP catalog...");
        std::string remotePrimary = Preferences::instance().getSirilRemotePrimaryUrl();
        std::string remoteBackup  = Preferences::instance().getSirilRemoteBackupUrl();

        std::string sirilSource, sirilErr;
        std::vector<SirilCatalogStar> sirilStars = SirilCatalogReader::querySpccCatalog(
            raCenter, decCenter, queryRadius,
            localFolder, remotePrimary, remoteBackup,
            sirilSource, sirilErr, maxStars, minMag, maxMag, cancelFlag);

        if (isCancelled()) {
            infoMsg = "Cancelled.";
            return result;
        }

        if (!sirilStars.empty()) {
            result.reserve(sirilStars.size());
            for (auto& s : sirilStars) {
                CatalogStar cs;
                cs.ra = s.ra;
                cs.dec = s.dec;
                cs.gMag = s.gMag;
                cs.bpMag = s.bpMag;
                cs.rpMag = s.rpMag;
                cs.xpSpectrum = std::move(s.xpSpectrum);
                result.push_back(std::move(cs));
            }
            Logger::info("ColorCalibration",
                         QString("Loaded %1 Gaia DR3 XP stars from Siril HEALPix catalog (%2)")
                             .arg(result.size())
                             .arg(QString::fromStdString(sirilSource)));
            std::lock_guard<std::mutex> lock(s_catalogCacheMutex);
            s_catalogCache[cacheKey] = result;
            return result;
        }

        Logger::warning("ColorCalibration",
                        QString("Siril Gaia DR3 catalog unavailable (%1); falling back to VizieR TAP/ASU servers.")
                            .arg(QString::fromStdString(sirilErr.empty() ? "no stars in cone" : sirilErr)));
    }

    std::string primaryUrl, backupUrl;
    QString adql;
    if (catalog == "gaia_dr3") {
        adql = QString(
            "SELECT TOP %1 RA_ICRS,DE_ICRS,Gmag,BPmag,RPmag "
            "FROM \"I/355/gaiadr3\" "
            "WHERE CONTAINS(POINT('ICRS',RA_ICRS,DE_ICRS),CIRCLE('ICRS',%2,%3,%4))=1 "
            "AND Gmag>%5 AND Gmag<%6 "
            "ORDER BY Gmag ASC")
            .arg(maxStars).arg(raCenter,0,'f',6).arg(decCenter,0,'f',6)
            .arg(queryRadius,0,'f',6).arg(minMag,0,'f',2).arg(maxMag,0,'f',2);
        primaryUrl = Preferences::instance().getGaiaPrimaryUrl();
        backupUrl  = Preferences::instance().getGaiaBackupUrl();
    } else if (catalog == "apass") {
        adql = QString(
            "SELECT TOP %1 RAJ2000,DEJ2000,Vmag,Bmag,\"r'mag\" FROM \"II/336/apass9\" "
            "WHERE CONTAINS(POINT('ICRS',RAJ2000,DEJ2000),CIRCLE('ICRS',%2,%3,%4))=1 "
            "AND Vmag>%5 AND Vmag<%6 ORDER BY Vmag ASC")
            .arg(maxStars).arg(raCenter,0,'f',6).arg(decCenter,0,'f',6)
            .arg(queryRadius,0,'f',6).arg(minMag,0,'f',2).arg(maxMag,0,'f',2);
        primaryUrl = Preferences::instance().getApassPrimaryUrl();
        backupUrl  = Preferences::instance().getApassBackupUrl();
    } else {
        infoMsg = "Unknown catalog: " + catalog;
        return result;
    }

    // Deduplicate CDS Strasbourg aliases (tapvizier.cds.unistra.fr & tapvizier.u-strasbg.fr
    // resolve to the same backend; retrying both doubles timeout stalls when CDS is overloaded).
    auto isCdsStrasbourgHost = [](const QString& host) {
        QString h = host.toLower();
        return h == "tapvizier.cds.unistra.fr" || h == "tapvizier.u-strasbg.fr";
    };

    std::vector<std::string> urlsToTry;
    bool addedCds = false;
    auto pushUrl = [&](const std::string& u) {
        if (u.empty()) return;
        for (const auto& existing : urlsToTry) {
            if (existing == u) return;
        }
        QString host = QUrl(QString::fromStdString(u)).host();
        if (isCdsStrasbourgHost(host)) {
            if (addedCds) return;
            addedCds = true;
        }
        urlsToTry.push_back(u);
    };
    pushUrl(primaryUrl);
    pushUrl(backupUrl);
    if (urlsToTry.empty()) {
        urlsToTry.push_back("https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync");
    }

    QStringList mirrorErrors;

    auto getShortMirrorName = [](const std::string& url, size_t idx) -> QString {
        QUrl u(QString::fromStdString(url));
        QString host = u.host();
        if (host.isEmpty()) host = QString::fromStdString(url);
        return (idx == 0) ? QString("Primary (%1)").arg(host) : QString("Backup (%1)").arg(host);
    };

    for (size_t urlIdx = 0; urlIdx < urlsToTry.size(); ++urlIdx) {
        if (isCancelled()) {
            infoMsg = "Cancelled.";
            return result;
        }

        const std::string& vizierUrl = urlsToTry[urlIdx];
        QString mirrorTag = getShortMirrorName(vizierUrl, urlIdx);
        reportStatus("Querying VizieR TAP (" + mirrorTag.toStdString() + ")...");

        QStringList args;
        args << "-s" << "-w" << "\nHTTP_STATUS:%{http_code}"
             << "--connect-timeout" << "8" << "-m" << "20"
             << "--data-urlencode" << ("QUERY=" + adql)
             << "-d" << "REQUEST=doQuery&LANG=ADQL&FORMAT=json&VERSION=1.0"
             << QString::fromStdString(vizierUrl);

        QByteArray raw;
        bool wasCancelled = false, timedOut = false;
        if (!runCurlWithCancel(args, 22000, cancelFlag, raw, wasCancelled, timedOut)) {
            if (wasCancelled) {
                infoMsg = "Cancelled.";
                return result;
            }
            mirrorErrors.push_back(QString("[%1: %2]").arg(mirrorTag, timedOut ? "Timeout (20s)" : "Failed to start curl"));
            continue;
        }
        if (raw.isEmpty()) {
            mirrorErrors.push_back(QString("[%1: Empty Response]").arg(mirrorTag));
            continue;
        }

        int statusMarker = raw.lastIndexOf("HTTP_STATUS:");
        int httpCode = 0;
        QByteArray jsonPayload = raw;
        if (statusMarker != -1) {
            jsonPayload = raw.left(statusMarker).trimmed();
            QString codeStr = QString::fromUtf8(raw.mid(statusMarker + 12)).trimmed();
            httpCode = codeStr.toInt();
        }

        if (httpCode != 200) {
            std::string codeDesc;
            if (httpCode == 0) codeDesc = "Connection Failed";
            else if (httpCode == 429) codeDesc = "HTTP 429 (Rate Limited)";
            else if (httpCode == 503) codeDesc = "HTTP 503 (Service Overloaded)";
            else if (httpCode == 500) codeDesc = "HTTP 500 (Server Error)";
            else codeDesc = "HTTP " + std::to_string(httpCode);
            mirrorErrors.push_back(QString("[%1: %2]").arg(mirrorTag).arg(QString::fromStdString(codeDesc)));
            continue;
        }

        if (jsonPayload.trimmed().startsWith('<')) {
            mirrorErrors.push_back(QString("[%1: Server Returned HTML Error Page]").arg(mirrorTag));
            continue;
        }

        QJsonParseError parseErr;
        QJsonDocument doc = QJsonDocument::fromJson(jsonPayload, &parseErr);
        if (doc.isNull() || !doc.isObject()) {
            mirrorErrors.push_back(QString("[%1: JSON Parse Error '%2']").arg(mirrorTag).arg(parseErr.errorString()));
            continue;
        }
        QJsonObject root = doc.object();
        if (!root.contains("data") || !root["data"].isArray()) {
            mirrorErrors.push_back(QString("[%1: Missing Data Array]").arg(mirrorTag));
            continue;
        }
        QJsonArray cols = root["metadata"].toArray();
        QJsonArray data = root["data"].toArray();
        if (catalog == "gaia_dr3") {
            int iRa=-1,iDec=-1,iG=-1,iBP=-1,iRP=-1;
            for (int i=0;i<cols.size();++i) {
                QString nm=cols[i].toObject()["name"].toString();
                if(nm=="ra"||nm=="RA_ICRS")iRa=i; else if(nm=="dec"||nm=="DE_ICRS")iDec=i;
                else if(nm=="phot_g_mean_mag"||nm=="Gmag")iG=i;
                else if(nm=="phot_bp_mean_mag"||nm=="BPmag")iBP=i;
                else if(nm=="phot_rp_mean_mag"||nm=="RPmag")iRP=i;
            }
            if(iRa<0||iDec<0||iG<0){
                mirrorErrors.push_back(QString("[%1: Unexpected Gaia DR3 Layout]").arg(mirrorTag));
                continue;
            }
            for(const auto& row:data){
                QJsonArray r=row.toArray();
                CatalogStar cs;
                cs.ra=r[iRa].toDouble(); cs.dec=r[iDec].toDouble(); cs.gMag=r[iG].toDouble();
                cs.bpMag=(iBP>=0&&!r[iBP].isNull())?r[iBP].toDouble():cs.gMag;
                cs.rpMag=(iRP>=0&&!r[iRP].isNull())?r[iRP].toDouble():cs.gMag;
                result.push_back(cs);
            }
        } else {
            int iRa=-1,iDec=-1,iV=-1,iB=-1,iR=-1;
            for(int i=0;i<cols.size();++i){
                QString nm=cols[i].toObject()["name"].toString();
                if(nm=="RAJ2000")iRa=i; else if(nm=="DEJ2000")iDec=i;
                else if(nm=="Vmag")iV=i; else if(nm=="Bmag")iB=i; else if(nm=="r_mag"||nm=="r'mag")iR=i;
            }
            if(iRa<0||iDec<0||iV<0){
                mirrorErrors.push_back(QString("[%1: Unexpected APASS Layout]").arg(mirrorTag));
                continue;
            }
            for(const auto& row:data){
                QJsonArray r=row.toArray();
                CatalogStar cs;
                cs.ra=r[iRa].toDouble(); cs.dec=r[iDec].toDouble(); cs.gMag=r[iV].toDouble();
                cs.bpMag=(iB>=0&&!r[iB].isNull())?r[iB].toDouble():cs.gMag;
                cs.rpMag=(iR>=0&&!r[iR].isNull())?r[iR].toDouble():cs.gMag;
                result.push_back(cs);
            }
        }
        if (!result.empty()) {
            std::lock_guard<std::mutex> lock(s_catalogCacheMutex);
            s_catalogCache[cacheKey] = result;
            return result;
        }
    }

    // Fallback 2: ASU TSV Endpoint if TAP endpoints return HTTP 503 or fail
    if (result.empty()) {
        if (isCancelled()) {
            infoMsg = "Cancelled.";
            return result;
        }
        Logger::info("ColorCalibration", "TAP database query unavailable/throttled. Falling back to VizieR ASU lightweight REST interface...");
        std::vector<std::string> asuUrls = {
            "https://vizier.cds.unistra.fr/viz-bin/asu-tsv",
            "https://vizier.cfa.harvard.edu/viz-bin/asu-tsv"
        };
        for (const auto& asuUrl : asuUrls) {
            if (isCancelled()) {
                infoMsg = "Cancelled.";
                return result;
            }
            QString host = QUrl(QString::fromStdString(asuUrl)).host();
            reportStatus("Querying VizieR ASU fallback (" + host.toStdString() + ")...");

            QString srcName = (catalog == "gaia_dr3") ? "I/355/gaiadr3" : "II/336/apass9";
            QString outCols = (catalog == "gaia_dr3") ? "RA_ICRS,DE_ICRS,Gmag,BPmag,RPmag" : "RAJ2000,DEJ2000,Vmag,Bmag,r'mag";
            QString magCol  = (catalog == "gaia_dr3") ? "Gmag" : "Vmag";
            double rArcsec = queryRadius * 3600.0;

            QStringList args;
            args << "-s" << "-w" << "\nHTTP_STATUS:%{http_code}"
                 << "--connect-timeout" << "8" << "-m" << "15"
                 << "-G"
                 << "--data-urlencode" << ("-source=" + srcName)
                 << "--data-urlencode" << QString("-c=%1 %2").arg(raCenter, 0, 'f', 6).arg(decCenter, 0, 'f', 6)
                 << "--data-urlencode" << QString("-c.rs=%1").arg(rArcsec, 0, 'f', 1)
                 << "--data-urlencode" << ("-out=" + outCols)
                 << "--data-urlencode" << QString("%1=%2..%3").arg(magCol).arg(minMag, 0, 'f', 2).arg(maxMag, 0, 'f', 2)
                 << "--data-urlencode" << ("-sort=" + magCol)
                 << "--data-urlencode" << QString("-out.max=%1").arg(maxStars)
                 << QString::fromStdString(asuUrl);

            QByteArray raw;
            bool wasCancelled = false, timedOut = false;
            if (!runCurlWithCancel(args, 17000, cancelFlag, raw, wasCancelled, timedOut)) {
                if (wasCancelled) {
                    infoMsg = "Cancelled.";
                    return result;
                }
                mirrorErrors.push_back(QString("[ASU %1: %2]").arg(host, timedOut ? "Timeout (15s)" : "Failed"));
                continue;
            }
            int statusMarker = raw.lastIndexOf("HTTP_STATUS:");
            int httpCode = 0;
            if (statusMarker != -1) {
                QString codeStr = QString::fromUtf8(raw.mid(statusMarker + 12)).trimmed();
                httpCode = codeStr.toInt();
                raw = raw.left(statusMarker).trimmed();
            }
            if (httpCode != 200 && httpCode != 0) {
                mirrorErrors.push_back(QString("[ASU %1: HTTP %2]").arg(host).arg(httpCode));
                continue;
            }

            QList<QByteArray> lines = raw.split('\n');
            bool dataStarted = false;
            for (const auto& line : lines) {
                QByteArray trimmed = line.trimmed();
                if (trimmed.startsWith('#') || trimmed.isEmpty()) continue;
                if (trimmed.startsWith("RA_ICRS") || trimmed.startsWith("RAJ2000") || trimmed.startsWith("---")) {
                    if (trimmed.startsWith("---")) dataStarted = true;
                    continue;
                }
                if (!dataStarted && !trimmed.contains('\t')) continue;

                QList<QByteArray> tokens = trimmed.split('\t');
                if (tokens.size() < 3) continue;

                bool ok1=false, ok2=false, ok3=false;
                double raVal = tokens[0].trimmed().toDouble(&ok1);
                double decVal = tokens[1].trimmed().toDouble(&ok2);
                double gVal = tokens[2].trimmed().toDouble(&ok3);
                if (!ok1 || !ok2 || !ok3) continue;

                if (gVal < minMag || gVal > maxMag) continue;

                CatalogStar cs;
                cs.ra = raVal;
                cs.dec = decVal;
                cs.gMag = gVal;
                cs.bpMag = (tokens.size() > 3) ? tokens[3].trimmed().toDouble() : gVal;
                cs.rpMag = (tokens.size() > 4) ? tokens[4].trimmed().toDouble() : gVal;
                if (cs.bpMag == 0.0) cs.bpMag = cs.gMag;
                if (cs.rpMag == 0.0) cs.rpMag = cs.gMag;

                result.push_back(cs);
            }

            if (!result.empty()) {
                std::lock_guard<std::mutex> lock(s_catalogCacheMutex);
                s_catalogCache[cacheKey] = result;
                return result;
            }
        }
    }

    if (result.empty()) {
        if (!mirrorErrors.isEmpty()) {
            infoMsg = "Catalog query failed: " + mirrorErrors.join(" | ").toStdString();
        } else {
            infoMsg = "No catalog stars matched criteria in search radius.";
        }
    }
    return result;
}

void ColorCalibrationAlgorithm::computeBackgroundOffsets(RGBImagePtr src,
                                                          double& rShift, double& gShift, double& bShift,
                                                          const std::string& /*method*/) {
    if (!src) { rShift = gShift = bShift = 0.0; return; }
    size_t n = static_cast<size_t>(src->width()) * src->height();
    size_t step = std::max<size_t>(1, n / 50000);

    auto scMedian = [&](const float* ch) -> double {
        std::vector<float> v;
        v.reserve(n / step + 1);
        for (size_t i = 0; i < n; i += step) {
            float val = ch[i];
            if (std::isfinite(val)) {
                v.push_back(val);
            }
        }
        if (v.empty()) return 0.0;

        float m = MathUtils::computeMedian(v);
        for (int it = 0; it < 5; ++it) {
            std::vector<float> ad(v.size());
            for (size_t i = 0; i < v.size(); ++i) {
                ad[i] = std::abs(v[i] - m);
            }
            float mad = MathUtils::computeMedian(ad);
            float sigma = 1.4826f * mad;
            if (sigma < 1e-6f) break;

            std::vector<float> cl;
            cl.reserve(v.size());
            for (size_t i = 0; i < v.size(); ++i) {
                if (std::abs(v[i] - m) < 3.0f * sigma) {
                    cl.push_back(v[i]);
                }
            }
            if (cl.empty()) break;
            v = std::move(cl);
            m = MathUtils::computeMedian(v);
        }
        return static_cast<double>(m);
    };

    rShift = scMedian(src->r()->buffer()->data());
    gShift = scMedian(src->g()->buffer()->data());
    bShift = scMedian(src->b()->buffer()->data());
}

RGBImagePtr ColorCalibrationAlgorithm::applyCalibration(RGBImagePtr src,
                                                         double rShift, double gShift, double bShift,
                                                         double rScale, double gScale, double bScale,
                                                         double targetBg) {
    if (!src) return nullptr;
    int w = src->width();
    int h = src->height();
    size_t n = static_cast<size_t>(w) * h;
    auto dst = std::make_shared<RGBImage>(w, h);
    dst->setMetadata(src->metadata());

    const float* rS = src->r()->buffer()->data();
    const float* gS = src->g()->buffer()->data();
    const float* bS = src->b()->buffer()->data();

    float* rD = dst->r()->buffer()->data();
    float* gD = dst->g()->buffer()->data();
    float* bD = dst->b()->buffer()->data();

    float rs = static_cast<float>(rScale);
    float gs = static_cast<float>(gScale);
    float bs = static_cast<float>(bScale);
    float rSh = static_cast<float>(rShift);
    float gSh = static_cast<float>(gShift);
    float bSh = static_cast<float>(bShift);
    float tBg = static_cast<float>(targetBg);

    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < n; ++i) {
        rD[i] = std::clamp((rS[i] - rSh) * rs + tBg, 0.0f, 1.0f);
        gD[i] = std::clamp((gS[i] - gSh) * gs + tBg, 0.0f, 1.0f);
        bD[i] = std::clamp((bS[i] - bSh) * bs + tBg, 0.0f, 1.0f);
    }
    return dst;
}

bool ColorCalibrationAlgorithm::computeAutomaticCalibration(RGBImagePtr src,
                                                              double& rShift, double& gShift, double& bShift,
                                                              double& rScale, double& gScale, double& bScale,
                                                              const std::string& bgMethod,
                                                              const std::string& /*wbMethod*/,
                                                              double minSnr, int maxStars,
                                                              const std::atomic<bool>* cancelFlag,
                                                              StatusCallback statusCb) {
    if (!src) return false;
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) return false;
    if (statusCb) statusCb("Estimating sky background...");
    computeBackgroundOffsets(src, rShift, gShift, bShift, bgMethod);
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) return false;

    int w = src->width(), h = src->height();
    const float* rD = src->r()->buffer()->data();
    const float* gD = src->g()->buffer()->data();
    const float* bD = src->b()->buffer()->data();

    if (statusCb) statusCb("Detecting stars...");
    std::vector<Star> stars = detectImageStarsForCalibration(src, maxStars, minSnr);
    if (stars.empty()) return false;
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) return false;

    if (statusCb) statusCb("Measuring star color ratios...");
    float rSh = static_cast<float>(rShift);
    float gSh = static_cast<float>(gShift);
    float bSh = static_cast<float>(bShift);
    std::vector<float> rgRatios;
    std::vector<float> bgRatios;
    rgRatios.reserve(stars.size());
    bgRatios.reserve(stars.size());
    for (const auto& st : stars) {
        double sR = 0, sG = 0, sB = 0;
        bool oob = false, sat = false;
        if (!measureStarAperture(rD, gD, bD, w, h, st, rSh, gSh, bSh, sR, sG, sB, oob, sat)) {
            continue;
        }
        if (sR > 1e-4 && sG > 1e-4 && sB > 1e-4) {
            double rg = sR / sG;
            double bg = sB / sG;
            if (std::isfinite(rg) && std::isfinite(bg) && rg > 1e-3 && rg < 1e3 && bg > 1e-3 && bg < 1e3) {
                rgRatios.push_back(static_cast<float>(rg));
                bgRatios.push_back(static_cast<float>(bg));
            }
        }
    }
    if (rgRatios.size() < 3) return false;

    auto sigmaClippedMedian = [](std::vector<float>& vals) -> double {
        float med = MathUtils::computeMedian(vals);
        for (int iter = 0; iter < 3; ++iter) {
            std::vector<float> devs(vals.size());
            for (size_t i = 0; i < vals.size(); ++i) devs[i] = std::abs(vals[i] - med);
            float sigma = 1.4826f * MathUtils::computeMedian(devs);
            if (sigma < 1e-5f) break;
            std::vector<float> kept;
            kept.reserve(vals.size());
            for (float v : vals) {
                if (std::abs(v - med) <= 2.5f * sigma) kept.push_back(v);
            }
            if (kept.size() < 3 || kept.size() == vals.size()) break;
            vals = std::move(kept);
            med = MathUtils::computeMedian(vals);
        }
        return static_cast<double>(med);
    };

    double mRG = sigmaClippedMedian(rgRatios);
    double mBG = sigmaClippedMedian(bgRatios);
    gScale = 1.0;
    rScale = (mRG > 1e-6) ? (1.0 / mRG) : 1.0;
    bScale = (mBG > 1e-6) ? (1.0 / mBG) : 1.0;
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// computePhotometricCalibration
// ─────────────────────────────────────────────────────────────────────────────

bool ColorCalibrationAlgorithm::computePhotometricCalibration(RGBImagePtr src,
                                                               double& rShift, double& gShift, double& bShift,
                                                               double& rScale, double& gScale, double& bScale,
                                                               std::string& infoMsg,
                                                               const std::string& catalog,
                                                               const std::string& catalogPath,
                                                               double matchRadiusArcsec,
                                                               int maxCatalogStars,
                                                               int maxImgStars,
                                                               double minMag,
                                                               double maxMag,
                                                               std::vector<PCCStarMatch>* starMatches,
                                                               const std::atomic<bool>* cancelFlag,
                                                               StatusCallback statusCb) {
    auto reportStatus = [&](const std::string& msg) {
        if (statusCb) statusCb(msg);
    };
    auto isCancelled = [&]() -> bool {
        return cancelFlag && cancelFlag->load(std::memory_order_relaxed);
    };

    if (!src) {
        infoMsg = "Invalid RGB image.";
        return false;
    }

    ImageMetadata meta = src->metadata();
    if (!meta.wcsSolved) {
        infoMsg = "Image is not platesolved. Please run Platesolving first.";
        return false;
    }

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    reportStatus("Estimating sky background...");
    computeBackgroundOffsets(src, rShift, gShift, bShift);

    int w = src->width();
    int h = src->height();
    const float* rData = src->r()->buffer()->data();
    const float* gData = src->g()->buffer()->data();
    const float* bData = src->b()->buffer()->data();

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    reportStatus("Detecting image stars...");
    std::vector<Star> imgStars = detectImageStarsForCalibration(src, maxImgStars, 5.0);
    if (imgStars.empty()) {
        infoMsg = "No stars detected in target image.";
        return false;
    }

    double centerRa = meta.wcsRaCenter, centerDec = meta.wcsDecCenter;
    pixelToSky(w / 2.0, h / 2.0, meta, w, h, centerRa, centerDec);
    double radiusDeg = computeFovRadiusDeg(meta, w, h, centerRa, centerDec);

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    std::vector<CatalogStar> catStars = fetchCatalogStars(
        centerRa, centerDec, radiusDeg, catalog, catalogPath, infoMsg,
        maxCatalogStars, minMag, maxMag, cancelFlag, statusCb);
    if (catStars.empty()) {
        return false;
    }

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    reportStatus("Cross-matching " + std::to_string(imgStars.size()) + " image stars with "
                 + std::to_string(catStars.size()) + " catalog stars...");

    // ── Cross-match + local-annulus aperture photometry ──────────────────────
    double medianResidArcsec = 0.0;
    std::vector<StarCrossMatch> xmatches = crossMatchStars(
        imgStars, catStars, meta, w, h, matchRadiusArcsec, medianResidArcsec);

    struct MatchedStar {
        double obsR     = 0.0;
        double obsG     = 0.0;
        double obsB     = 0.0;
        double catFluxR = 0.0;
        double catFluxG = 0.0;
        double catFluxB = 0.0;
    };

    std::vector<MatchedStar> matched;
    matched.reserve(xmatches.size());
    float rShiftF = static_cast<float>(rShift);
    float gShiftF = static_cast<float>(gShift);
    float bShiftF = static_cast<float>(bShift);

    size_t rejOob = 0, rejSat = 0, rejLowFlux = 0;

    for (const auto& xm : xmatches) {
        const Star& st = imgStars[xm.imgIdx];
        const CatalogStar& cat = catStars[xm.catIdx];

        double sumR = 0.0, sumG = 0.0, sumB = 0.0;
        bool oob = false, sat = false;
        if (!measureStarAperture(rData, gData, bData, w, h, st, rShiftF, gShiftF, bShiftF,
                                 sumR, sumG, sumB, oob, sat)) {
            if (oob) ++rejOob;
            else if (sat) ++rejSat;
            continue;
        }

        if (sumR <= 1e-4 || sumG <= 1e-4 || sumB <= 1e-4) {
            ++rejLowFlux;
            continue;
        }

        double catG  = std::pow(10.0, -0.4 * cat.gMag);
        double catBP = (cat.bpMag != 0.0) ? std::pow(10.0, -0.4 * cat.bpMag) : catG;
        double catRP = (cat.rpMag != 0.0) ? std::pow(10.0, -0.4 * cat.rpMag) : catG;

        MatchedStar ms;
        ms.obsR     = sumR;
        ms.obsG     = sumG;
        ms.obsB     = sumB;
        ms.catFluxR = catRP;
        ms.catFluxG = catG;
        ms.catFluxB = catBP;
        matched.push_back(ms);
    }

    Logger::info("ColorCalibration",
                 QString("PCC funnel: %1 img stars, %2 cat stars (FOV r=%3 deg), %4 WCS matches within %5\" (med resid %6\"), "
                         "%7 usable (rejected: %8 saturated, %9 low-flux, %10 edge/NaN)")
                     .arg(imgStars.size()).arg(catStars.size()).arg(radiusDeg, 0, 'f', 2)
                     .arg(xmatches.size()).arg(std::max(1.0, matchRadiusArcsec), 0, 'f', 1).arg(medianResidArcsec, 0, 'f', 2)
                     .arg(matched.size()).arg(rejSat).arg(rejLowFlux).arg(rejOob));

    if (matched.size() < 5) {
        std::ostringstream oss;
        oss << "Matched only " << matched.size() << " usable stars (requires >= 5). "
            << "[Detected " << imgStars.size() << " image stars, fetched " << catStars.size()
            << " catalog stars in r=" << std::fixed << std::setprecision(2) << radiusDeg << " deg, "
            << xmatches.size() << " within " << std::setprecision(1) << std::max(1.0, matchRadiusArcsec) << "\"";
        if (rejSat > 0 || rejLowFlux > 0 || rejOob > 0) {
            oss << "; rejected " << rejSat << " saturated, " << rejLowFlux << " low-flux, " << rejOob << " edge/NaN";
        }
        oss << "]";
        infoMsg = oss.str();
        return false;
    }

    // ── Ratio-space weighted least squares with first-order color term ────────
    //
    // For each matched star i with SNR weight w_i = obsG_i:
    //
    //   obsRG_i  ≈  (a0_R + a1_R * colorIdx_i) * catRG_i
    //   obsBG_i  ≈  (a0_B + a1_B * colorIdx_i) * catBG_i
    //
    // where colorIdx_i = BP_mag - RP_mag  (positive for blue stars)
    //
    // Expanding:  obsRG_i = a0_R * catRG_i + a1_R * (colorIdx_i * catRG_i)
    //
    // This is a 2-parameter weighted regression per channel (no intercept):
    //   basis vectors: [catRG,  colorIdx * catRG]
    //   solution via 2x2 normal equations: (Xᵀ W X) a = Xᵀ W y
    //
    // a1 ≠ 0 means the scale factor varies with stellar temperature — this is
    // exactly the color transform error that a simple single-gain fit cannot capture.
    //
    // SNR weighting: w_i = obsG_i  (∝ photon count, hence ∝ SNR²) ensures
    // bright well-measured stars dominate the fit.
    //
    // Sigma clipping: up to 5 iterations, rejecting >2.5σ weighted residuals
    // independently for the R/G and B/G channels.
    // ─────────────────────────────────────────────────────────────────────────

    struct RatioEntry {
        double obsRG;     // observed R/G flux ratio
        double obsBG;     // observed B/G flux ratio
        double catRG;     // catalog RP/G flux ratio
        double catBG;     // catalog BP/G flux ratio
        double colorIdx;  // BP_mag − RP_mag  (positive = bluer star)
        double weight;    // SNR proxy = observed G flux
        bool   active;    // survives sigma clipping
    };

    std::vector<RatioEntry> entries;
    entries.reserve(matched.size());

    for (const auto& ms : matched) {
        if (ms.catFluxG < 1e-20 || ms.obsG < 1e-6) continue;

        RatioEntry e;
        e.obsRG   = ms.obsR / ms.obsG;
        e.obsBG   = ms.obsB / ms.obsG;
        e.catRG   = ms.catFluxR / ms.catFluxG;
        e.catBG   = ms.catFluxB / ms.catFluxG;

        // Color index in magnitude units: BP_mag − RP_mag
        // Falls back to 0 if either band is missing (no color correction for that star)
        bool hasBP = (ms.catFluxB > 1e-20);
        bool hasRP = (ms.catFluxR > 1e-20);
        if (hasBP && hasRP) {
            double bpMag = -2.5 * std::log10(ms.catFluxB);
            double rpMag = -2.5 * std::log10(ms.catFluxR);
            e.colorIdx = bpMag - rpMag;
        } else {
            e.colorIdx = 0.0;
        }

        e.weight = ms.obsG;   // weight ∝ SNR²
        e.active = true;
        entries.push_back(e);
    }

    if (entries.size() < 5) {
        infoMsg = "Too few valid ratio entries for regression.";
        return false;
    }

    // ── 2-parameter weighted regression (no intercept) ───────────────────────
    // Fits:  y_i = p0 * x0_i + p1 * x1_i
    // Normal equations: [A00 A01] [p0]   [b0]
    //                   [A01 A11] [p1] = [b1]
    auto fitWeighted2 = [](const std::vector<RatioEntry>& ents,
                            auto getX0, auto getX1, auto getY,
                            double& p0, double& p1) -> bool {
        double A00 = 0, A01 = 0, A11 = 0, b0 = 0, b1 = 0;
        for (const auto& e : ents) {
            if (!e.active) continue;
            double w  = e.weight;
            double x0 = getX0(e);
            double x1 = getX1(e);
            double y  = getY(e);
            A00 += w * x0 * x0;
            A01 += w * x0 * x1;
            A11 += w * x1 * x1;
            b0  += w * x0 * y;
            b1  += w * x1 * y;
        }
        double det = A00 * A11 - A01 * A01;
        if (std::abs(det) < 1e-20) return false;
        p0 = ( A11 * b0 - A01 * b1) / det;
        p1 = (-A01 * b0 + A00 * b1) / det;
        return true;
    };

    // ── Weighted residual RMS ─────────────────────────────────────────────────
    auto residualRMS = [](const std::vector<RatioEntry>& ents,
                           auto getX0, auto getX1, auto getY,
                           double p0, double p1) -> double {
        double sumW = 0, sumWR2 = 0;
        for (const auto& e : ents) {
            if (!e.active) continue;
            double pred  = p0 * getX0(e) + p1 * getX1(e);
            double resid = getY(e) - pred;
            sumW   += e.weight;
            sumWR2 += e.weight * resid * resid;
        }
        return (sumW > 1e-12) ? std::sqrt(sumWR2 / sumW) : 0.0;
    };

    // ── Iterative sigma-clipping fit ─────────────────────────────────────────
    auto fitWithSigmaClip = [&](auto getX0, auto getX1, auto getY,
                                 double& p0, double& p1) -> bool {
        const int    maxIter     = 5;
        const double sigmaThresh = 2.5;

        if (!fitWeighted2(entries, getX0, getX1, getY, p0, p1)) return false;

        for (int iter = 0; iter < maxIter; ++iter) {
            double rms = residualRMS(entries, getX0, getX1, getY, p0, p1);
            if (rms < 1e-12) break;

            int rejected = 0;
            for (auto& e : entries) {
                if (!e.active) continue;
                double pred  = p0 * getX0(e) + p1 * getX1(e);
                double resid = std::abs(getY(e) - pred);
                if (resid > sigmaThresh * rms) {
                    e.active = false;
                    ++rejected;
                }
            }
            if (rejected == 0) break;

            // Ensure minimum survivors before re-fitting
            size_t nActive = std::count_if(entries.begin(), entries.end(),
                                           [](const RatioEntry& e){ return e.active; });
            if (nActive < 5) {
                // Too aggressive — restore all and accept previous fit
                for (auto& e : entries) e.active = true;
                fitWeighted2(entries, getX0, getX1, getY, p0, p1);
                break;
            }

            if (!fitWeighted2(entries, getX0, getX1, getY, p0, p1)) {
                for (auto& e : entries) e.active = true;
                fitWeighted2(entries, getX0, getX1, getY, p0, p1);
                break;
            }
        }
        return true;
    };

    // ── Fit R/G channel ───────────────────────────────────────────────────────
    // basis: [catRG,  colorIdx * catRG]   y: obsRG
    double a0_R = 1.0, a1_R = 0.0;
    {
        auto x0 = [](const RatioEntry& e) { return e.catRG; };
        auto x1 = [](const RatioEntry& e) { return e.colorIdx * e.catRG; };
        auto y  = [](const RatioEntry& e) { return e.obsRG; };
        if (!fitWithSigmaClip(x0, x1, y, a0_R, a1_R)) {
            infoMsg = "R/G regression failed (degenerate system — check catalog magnitudes).";
            return false;
        }
    }
    size_t activeR = std::count_if(entries.begin(), entries.end(),
                                    [](const RatioEntry& e){ return e.active; });

    // Reset active flags — B/G sigma clipping runs independently
    for (auto& e : entries) e.active = true;

    // ── Fit B/G channel ───────────────────────────────────────────────────────
    double a0_B = 1.0, a1_B = 0.0;
    {
        auto x0 = [](const RatioEntry& e) { return e.catBG; };
        auto x1 = [](const RatioEntry& e) { return e.colorIdx * e.catBG; };
        auto y  = [](const RatioEntry& e) { return e.obsBG; };
        if (!fitWithSigmaClip(x0, x1, y, a0_B, a1_B)) {
            infoMsg = "B/G regression failed (degenerate system — check catalog magnitudes).";
            return false;
        }
    }
    size_t activeB = std::count_if(entries.begin(), entries.end(),
                                    [](const RatioEntry& e){ return e.active; });

    // ── Evaluate scales at the median color index ─────────────────────────────
    // Using the population median BP-RP avoids bias from outlier spectral types.
    // This represents the "neutral" star the calibration targets.
    std::vector<double> allColors;
    allColors.reserve(entries.size());
    for (const auto& e : entries) allColors.push_back(e.colorIdx);
    std::sort(allColors.begin(), allColors.end());
    double medianColor = allColors[allColors.size() / 2];

    // Scale factor at median color:  obsRG = kR * catRG  →  kR = a0_R + a1_R * medianColor
    // To calibrate: we want obs/kR = cat  →  multiply channel by 1/kR
    double kR = a0_R + a1_R * medianColor;
    double kB = a0_B + a1_B * medianColor;

    gScale = 1.0;
    rScale = (std::abs(kR) > 1e-6) ? (1.0 / kR) : 1.0;
    bScale = (std::abs(kB) > 1e-6) ? (1.0 / kB) : 1.0;

    // ── Populate scatter-plot data ────────────────────────────────────────────
    // Store the color-term-corrected model prediction alongside the observed
    // ratio so the scatter plot shows the residual after color correction.
    if (starMatches) {
        starMatches->clear();
        for (const auto& ms : matched) {
            if (ms.catFluxG < 1e-20 || ms.obsG < 1e-6) continue;

            bool hasBP = (ms.catFluxB > 1e-20);
            bool hasRP = (ms.catFluxR > 1e-20);
            double ci = 0.0;
            if (hasBP && hasRP) {
                ci = (-2.5 * std::log10(ms.catFluxB)) - (-2.5 * std::log10(ms.catFluxR));
            }

            double kR_i = a0_R + a1_R * ci;  // per-star model prediction scale
            double kB_i = a0_B + a1_B * ci;

            PCCStarMatch sm;
            sm.obsRG   = ms.obsR / ms.obsG;
            sm.obsBG   = ms.obsB / ms.obsG;
            // Color-corrected model prediction: what our model says obs SHOULD be
            // A tight scatter around the 45° line here means the color term works
            sm.catRG   = ms.catFluxR / ms.catFluxG * kR_i;
            sm.catBG   = ms.catFluxB / ms.catFluxG * kB_i;
            sm.catGMag = (ms.catFluxG > 1e-20) ? (-2.5 * std::log10(ms.catFluxG)) : 0.0;
            starMatches->push_back(sm);
        }
    }

    infoMsg = "Photometric calibration solved: "
            + std::to_string(matched.size()) + " stars matched, "
            + std::to_string(activeR) + "/" + std::to_string(activeB)
            + " survived R/B sigma clipping. "
            + "Color terms: dR/G=" + std::to_string(a1_R).substr(0, 7)
            + " dB/G=" + std::to_string(a1_B).substr(0, 7)
            + " (median BP-RP=" + std::to_string(medianColor).substr(0, 5) + ").";
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// computeSpectralCalibration (SPCC)
// ─────────────────────────────────────────────────────────────────────────────

static double planckSedProfile(double lambdaNm, double tempK) {
    double lamM = lambdaNm * 1e-9;
    return 1.0 / (std::pow(lamM, 5.0) * (std::exp(1.438777e-2 / (lamM * tempK)) - 1.0));
}

bool ColorCalibrationAlgorithm::computeSpectralCalibration(RGBImagePtr src,
                                                            double& rShift, double& gShift, double& bShift,
                                                            double& rScale, double& gScale, double& bScale,
                                                            std::string& infoMsg,
                                                            const std::string& catalog,
                                                            double matchRadiusArcsec,
                                                            int maxCatalogStars,
                                                            int maxImgStars,
                                                            double minMag,
                                                            double maxMag,
                                                            const std::string& sensorProfile,
                                                            const std::string& filterProfile,
                                                            const std::string& whiteRefProfile,
                                                            std::vector<PCCStarMatch>* starMatches) {
    SpccParameters params;
    params.catalog           = catalog;
    params.spccMode          = "auto";
    params.sensorProfile     = sensorProfile;
    params.filterProfile     = filterProfile;
    params.whiteRefProfile   = whiteRefProfile;
    params.matchRadiusArcsec = matchRadiusArcsec;
    params.maxCatalogStars   = maxCatalogStars;
    params.maxImgStars       = maxImgStars;
    params.minMag            = minMag;
    params.maxMag            = maxMag;
    return computeSpectralCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale,
                                      infoMsg, params, starMatches, nullptr);
}

bool ColorCalibrationAlgorithm::computeSpectralCalibration(RGBImagePtr src,
                                                            double& rShift, double& gShift, double& bShift,
                                                            double& rScale, double& gScale, double& bScale,
                                                            std::string& infoMsg,
                                                            const SpccParameters& params,
                                                            std::vector<PCCStarMatch>* starMatches,
                                                            SpccDiagnostics* diagnostics,
                                                            const std::atomic<bool>* cancelFlag,
                                                            StatusCallback statusCb) {
    auto reportStatus = [&](const std::string& msg) {
        if (statusCb) statusCb(msg);
    };
    auto isCancelled = [&]() -> bool {
        return cancelFlag && cancelFlag->load(std::memory_order_relaxed);
    };

    if (!src) {
        infoMsg = "Invalid RGB image.";
        return false;
    }

    ImageMetadata meta = src->metadata();
    if (!meta.wcsSolved) {
        infoMsg = "Image is not platesolved. Please run Platesolving first.";
        return false;
    }

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    reportStatus("Estimating sky background...");
    computeBackgroundOffsets(src, rShift, gShift, bShift);

    int w = src->width();
    int h = src->height();
    const float* rData = src->r()->buffer()->data();
    const float* gData = src->g()->buffer()->data();
    const float* bData = src->b()->buffer()->data();

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    reportStatus("Detecting image stars...");
    std::vector<Star> imgStars = detectImageStarsForCalibration(src, params.maxImgStars, 5.0);
    if (imgStars.empty()) {
        infoMsg = "No stars detected in target image.";
        return false;
    }

    double centerRa = meta.wcsRaCenter, centerDec = meta.wcsDecCenter;
    pixelToSky(w / 2.0, h / 2.0, meta, w, h, centerRa, centerDec);
    double radiusDeg = computeFovRadiusDeg(meta, w, h, centerRa, centerDec);

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    std::vector<CatalogStar> catStars = fetchCatalogStars(
        centerRa, centerDec, radiusDeg, params.catalog, "", infoMsg,
        params.maxCatalogStars, params.minMag, params.maxMag, cancelFlag, statusCb);
    if (catStars.empty()) {
        return false;
    }

    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    reportStatus("Loading equipment spectral response curves...");

    // ── Resolve equipment spectral response curves from Siril SPCC database ──
    SirilSpccDatabase db = SirilSpccDatabase::load(params.spccDbFolder);
    SpccEquipmentMatch autoMatch = db.matchFromMetadata(meta);

    std::string mode = params.spccMode;
    std::transform(mode.begin(), mode.end(), mode.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (mode != "osc" && mode != "mono") {
        // Infer mode: explicit mono R/G/B filter overrides or mono filter set -> mono; else FITS match
        if (!params.monoRFilter.empty() || !params.monoGFilter.empty() || !params.monoBFilter.empty()) {
            mode = "mono";
        } else if (!params.filterProfile.empty() && db.findOscFilter(params.filterProfile)) {
            mode = "osc";
        } else if (!params.filterProfile.empty() && db.findMonoFilterSet(params.filterProfile)) {
            // If FITS strongly says OSC (e.g. legacy caller passed default "baader_lrgb" on an OSC image),
            // prefer OSC when the database has an OSC sensor match unless mode was explicitly "mono".
            mode = (autoMatch.mode == "osc" && params.filterProfile == "baader_lrgb" && db.hasSirilData())
                 ? "osc"
                 : "mono";
        } else {
            mode = autoMatch.mode;
        }
    }

    bool usedDbCurves = false;
    std::string resolvedSensorName;
    std::string resolvedFilterDesc;
    std::string resolvedWhiteRefName;

    constexpr int N_GRID = SirilCatalogReader::XP_NUM_SAMPLES; // 343 samples: 336..1020 nm, step 2 nm
    std::vector<double> gridLambda(N_GRID);
    std::vector<double> respR(N_GRID, 0.0);
    std::vector<double> respG(N_GRID, 0.0);
    std::vector<double> respB(N_GRID, 0.0);
    for (int k = 0; k < N_GRID; ++k) {
        gridLambda[k] = SirilCatalogReader::XP_LAMBDA_START_NM + k * SirilCatalogReader::XP_LAMBDA_STEP_NM;
    }

    if (mode == "osc") {
        std::string reqSensor = !params.sensorProfile.empty() ? params.sensorProfile : autoMatch.sensorId;
        const OscSensorProfile* oscSensor = db.findOscSensor(reqSensor);
        SpectralCurve cR, cG, cB;
        if (oscSensor) {
            cR = oscSensor->red;
            cG = oscSensor->green;
            cB = oscSensor->blue;
            resolvedSensorName = oscSensor->displayName() + " (Siril DB)";
            usedDbCurves = true;
        } else {
            std::string fallbackId = reqSensor.empty() ? "imx571" : reqSensor;
            cR = SirilSpccDatabase::makeAnalyticOscSensorChannel(fallbackId, 0);
            cG = SirilSpccDatabase::makeAnalyticOscSensorChannel(fallbackId, 1);
            cB = SirilSpccDatabase::makeAnalyticOscSensorChannel(fallbackId, 2);
            resolvedSensorName = fallbackId + " (analytic OSC fallback)";
        }

        // Optional OSC filter (UV/IR cut, LP filter, duoband, etc.)
        std::string reqFilter = params.filterProfile;
        if (reqFilter.empty() || reqFilter == "baader_lrgb") {
            reqFilter = autoMatch.oscFilterId;
        }
        const OscFilterProfile* oscFilter = db.findOscFilter(reqFilter);
        SpectralCurve fCurve = oscFilter ? oscFilter->transmission : SirilSpccDatabase::makeFlatCurve(1.0);
        if (oscFilter) {
            resolvedFilterDesc = oscFilter->displayName();
            usedDbCurves = true;
        } else {
            resolvedFilterDesc = "No filter";
        }

        // Optional OSC LPF (DSLR built-in UV/IR blocking filter)
        std::string reqLpf = !params.oscLpfProfile.empty() ? params.oscLpfProfile : autoMatch.oscLpfId;
        const OscFilterProfile* oscLpf = db.findOscLpf(reqLpf);
        SpectralCurve lpfCurve = oscLpf ? oscLpf->transmission : SirilSpccDatabase::makeFlatCurve(1.0);
        if (oscLpf) {
            resolvedFilterDesc += " + " + oscLpf->displayName();
            usedDbCurves = true;
        }

        for (int k = 0; k < N_GRID; ++k) {
            double lam = gridLambda[k];
            double t = fCurve.evaluate(lam) * lpfCurve.evaluate(lam);
            respR[k] = cR.evaluate(lam) * t;
            respG[k] = cG.evaluate(lam) * t;
            respB[k] = cB.evaluate(lam) * t;
        }
    } else {
        // Mono mode: Mono Sensor QE * per-channel R/G/B filter transmission
        std::string reqSensor = !params.sensorProfile.empty() ? params.sensorProfile : autoMatch.sensorId;
        const MonoSensorProfile* monoSensor = db.findMonoSensor(reqSensor);
        SpectralCurve qeCurve;
        if (monoSensor) {
            qeCurve = monoSensor->qe;
            resolvedSensorName = monoSensor->displayName() + " (Siril DB)";
            usedDbCurves = true;
        } else {
            std::string fallbackId = reqSensor.empty() ? "imx571" : reqSensor;
            qeCurve = SirilSpccDatabase::makeAnalyticMonoSensor(fallbackId);
            resolvedSensorName = fallbackId + " (analytic mono fallback)";
        }

        std::string reqSet = !params.filterProfile.empty() ? params.filterProfile : autoMatch.monoFilterSetModel;
        const MonoFilterSet* fSet = db.findMonoFilterSet(reqSet);

        std::string rId = !params.monoRFilter.empty() ? params.monoRFilter : (fSet ? fSet->redFilterId : "");
        std::string gId = !params.monoGFilter.empty() ? params.monoGFilter : (fSet ? fSet->greenFilterId : "");
        std::string bId = !params.monoBFilter.empty() ? params.monoBFilter : (fSet ? fSet->blueFilterId : "");

        const MonoFilterProfile* fR = db.findMonoFilter(rId, "RED");
        const MonoFilterProfile* fG = db.findMonoFilter(gId, "GREEN");
        const MonoFilterProfile* fB = db.findMonoFilter(bId, "BLUE");

        std::string fallbackFilter = reqSet.empty() ? "baader_lrgb" : reqSet;
        SpectralCurve cFR = fR ? fR->transmission : SirilSpccDatabase::makeAnalyticMonoFilter(fallbackFilter, 0);
        SpectralCurve cFG = fG ? fG->transmission : SirilSpccDatabase::makeAnalyticMonoFilter(fallbackFilter, 1);
        SpectralCurve cFB = fB ? fB->transmission : SirilSpccDatabase::makeAnalyticMonoFilter(fallbackFilter, 2);

        if (fR && fG && fB) {
            usedDbCurves = true;
            if (fSet && params.monoRFilter.empty() && params.monoGFilter.empty() && params.monoBFilter.empty()) {
                resolvedFilterDesc = fSet->model + " (Siril DB)";
            } else {
                resolvedFilterDesc = fR->displayName() + " / " + fG->displayName() + " / " + fB->displayName();
            }
        } else {
            resolvedFilterDesc = fallbackFilter + " (analytic fallback)";
        }

        for (int k = 0; k < N_GRID; ++k) {
            double lam = gridLambda[k];
            double qe = qeCurve.evaluate(lam);
            respR[k] = qe * cFR.evaluate(lam);
            respG[k] = qe * cFG.evaluate(lam);
            respB[k] = qe * cFB.evaluate(lam);
        }
    }

    // White Reference SED
    const WhiteRefProfile* wbRef = db.findWhiteRef(params.whiteRefProfile);
    SpectralCurve wbCurve;
    if (wbRef) {
        wbCurve = wbRef->sed;
        resolvedWhiteRefName = wbRef->displayName() + " (Siril DB)";
        usedDbCurves = true;
    } else {
        wbCurve = SirilSpccDatabase::makeAnalyticWhiteRef(params.whiteRefProfile);
        resolvedWhiteRefName = params.whiteRefProfile + " (analytic fallback)";
    }

    // ── Photon-flux trapezoidal integration of White Reference SED ───────────
    // CMOS/CCD sensors count photons: N_C = ∫ λ * F_λ(λ) * R_C(λ) dλ
    // (constant factor 1/(hc) and Δλ=2nm cancel out in all channel ratios)
    double whiteIntR = 0.0, whiteIntG = 0.0, whiteIntB = 0.0;
    for (int k = 0; k < N_GRID; ++k) {
        double trapW = (k == 0 || k == N_GRID - 1) ? 0.5 : 1.0;
        double lam = gridLambda[k];
        double photonFlux = trapW * lam * wbCurve.evaluate(lam);
        whiteIntR += photonFlux * respR[k];
        whiteIntG += photonFlux * respG[k];
        whiteIntB += photonFlux * respB[k];
    }
    if (whiteIntR <= 1e-30 || whiteIntG <= 1e-30 || whiteIntB <= 1e-30) {
        infoMsg = "White reference SED has zero overlap with selected sensor/filter passbands.";
        return false;
    }

    double whiteNormR = whiteIntR / whiteIntG;
    double whiteNormB = whiteIntB / whiteIntG;

    // ── Cross-match image stars with catalog stars & integrate stellar SEDs ──
    if (isCancelled()) { infoMsg = "Cancelled."; return false; }
    reportStatus("Cross-matching " + std::to_string(imgStars.size()) + " image stars with "
                 + std::to_string(catStars.size()) + " catalog stars...");

    double medianResidArcsec = 0.0;
    std::vector<StarCrossMatch> xmatches = crossMatchStars(
        imgStars, catStars, meta, w, h, params.matchRadiusArcsec, medianResidArcsec);

    struct SpccEntry {
        double obsRG    = 0.0; // Observed R/G flux ratio
        double obsBG    = 0.0; // Observed B/G flux ratio
        double targetRG = 0.0; // Expected white-balanced R/G ratio
        double targetBG = 0.0; // Expected white-balanced B/G ratio
        double weight   = 1.0; // SNR² weight = observed G flux
        double catGMag  = 0.0;
        bool   active   = true;
    };

    std::vector<SpccEntry> entries;
    entries.reserve(xmatches.size());
    float rShiftF = static_cast<float>(rShift);
    float gShiftF = static_cast<float>(gShift);
    float bShiftF = static_cast<float>(bShift);

    bool anyXpUsed = false;
    size_t rejOob = 0, rejSat = 0, rejLowFlux = 0, rejSyn = 0;

    for (const auto& xm : xmatches) {
        const Star& st = imgStars[xm.imgIdx];
        const CatalogStar& cat = catStars[xm.catIdx];

        double sumR = 0.0, sumG = 0.0, sumB = 0.0;
        bool oob = false, sat = false;
        if (!measureStarAperture(rData, gData, bData, w, h, st, rShiftF, gShiftF, bShiftF,
                                 sumR, sumG, sumB, oob, sat)) {
            if (oob) ++rejOob;
            else if (sat) ++rejSat;
            continue;
        }

        if (sumG < 1e-5 || sumR < 1e-5 || sumB < 1e-5) {
            ++rejLowFlux;
            continue;
        }

        // Photon-flux trapezoidal integration across full 336-1020 nm Gaia XP grid
        double synIntR = 0.0, synIntG = 0.0, synIntB = 0.0;
        if (cat.hasXpSpectrum()) {
            anyXpUsed = true;
            for (int k = 0; k < N_GRID; ++k) {
                double trapW = (k == 0 || k == N_GRID - 1) ? 0.5 : 1.0;
                double lam = gridLambda[k];
                double sSed = std::max(0.0, static_cast<double>(cat.xpSpectrum[static_cast<size_t>(k)]));
                double photonFlux = trapW * lam * sSed;
                synIntR += photonFlux * respR[k];
                synIntG += photonFlux * respG[k];
                synIntB += photonFlux * respB[k];
            }
        } else {
            double colorIdx = cat.bpMag - cat.rpMag;
            double teff = std::clamp(4600.0 / (0.92 * colorIdx + 1.70) + 3000.0, 2500.0, 30000.0);
            for (int k = 0; k < N_GRID; ++k) {
                double trapW = (k == 0 || k == N_GRID - 1) ? 0.5 : 1.0;
                double lam = gridLambda[k];
                double photonFlux = trapW * lam * planckSedProfile(lam, teff);
                synIntR += photonFlux * respR[k];
                synIntG += photonFlux * respG[k];
                synIntB += photonFlux * respB[k];
            }
        }

        if (synIntG <= 1e-35 || synIntR <= 1e-35 || synIntB <= 1e-35) {
            ++rejSyn;
            continue;
        }

        SpccEntry e;
        e.obsRG    = sumR / sumG;
        e.obsBG    = sumB / sumG;
        e.targetRG = (synIntR / synIntG) / whiteNormR;
        e.targetBG = (synIntB / synIntG) / whiteNormB;
        e.weight   = sumG;
        e.catGMag  = cat.gMag;
        e.active   = true;
        entries.push_back(e);
    }

    Logger::info("ColorCalibration",
                 QString("SPCC funnel: %1 img stars, %2 cat stars (FOV r=%3 deg), %4 WCS matches within %5\" (med resid %6\"), "
                         "%7 usable (rejected: %8 saturated, %9 low-flux, %10 edge/NaN, %11 zero-SED)")
                     .arg(imgStars.size()).arg(catStars.size()).arg(radiusDeg, 0, 'f', 2)
                     .arg(xmatches.size()).arg(std::max(1.0, params.matchRadiusArcsec), 0, 'f', 1).arg(medianResidArcsec, 0, 'f', 2)
                     .arg(entries.size()).arg(rejSat).arg(rejLowFlux).arg(rejOob).arg(rejSyn));

    if (entries.size() < 3) {
        std::ostringstream oss;
        oss << "Insufficient matching unsaturated stars found for Spectral calibration (" << entries.size()
            << " matched, requires >= 3). [Detected " << imgStars.size() << " image stars, fetched "
            << catStars.size() << " catalog stars in r=" << std::fixed << std::setprecision(2) << radiusDeg
            << " deg, " << xmatches.size() << " within " << std::setprecision(1)
            << std::max(1.0, params.matchRadiusArcsec) << "\"";
        if (rejSat > 0 || rejLowFlux > 0 || rejOob > 0 || rejSyn > 0) {
            oss << "; rejected " << rejSat << " saturated, " << rejLowFlux << " low-flux, "
                << rejOob << " edge/NaN, " << rejSyn << " zero-SED";
        }
        oss << "]";
        infoMsg = oss.str();
        return false;
    }

    // ── SNR-weighted, iteratively sigma-clipped 1-parameter regression ───────
    // Fits: obsRatio_i = k * targetRatio_i  ->  scale = 1 / k
    auto fitChannel = [&](auto getTarget, auto getObs, double& kOut, double& rmsOut, size_t& activeOut) -> bool {
        for (auto& e : entries) e.active = true;

        auto solveK = [&]() -> bool {
            double num = 0.0, den = 0.0;
            for (const auto& e : entries) {
                if (!e.active) continue;
                double x = getTarget(e);
                double y = getObs(e);
                num += e.weight * x * y;
                den += e.weight * x * x;
            }
            if (den <= 1e-20 || num <= 1e-20) return false;
            kOut = num / den;
            return true;
        };

        auto computeRms = [&]() -> double {
            double sumW = 0.0, sumWR2 = 0.0;
            for (const auto& e : entries) {
                if (!e.active) continue;
                double r = getObs(e) - kOut * getTarget(e);
                sumW   += e.weight;
                sumWR2 += e.weight * r * r;
            }
            return (sumW > 1e-12) ? std::sqrt(sumWR2 / sumW) : 0.0;
        };

        if (!solveK()) return false;
        rmsOut = computeRms();

        const int maxIter = 5;
        const double sigmaThresh = 2.5;
        for (int iter = 0; iter < maxIter; ++iter) {
            if (rmsOut < 1e-12) break;
            int rejected = 0;
            for (auto& e : entries) {
                if (!e.active) continue;
                double r = std::abs(getObs(e) - kOut * getTarget(e));
                if (r > sigmaThresh * rmsOut) {
                    e.active = false;
                    ++rejected;
                }
            }
            if (rejected == 0) break;

            size_t survivors = static_cast<size_t>(std::count_if(entries.begin(), entries.end(),
                                                                 [](const SpccEntry& e) { return e.active; }));
            if (survivors < 3) {
                for (auto& e : entries) e.active = true;
                solveK();
                rmsOut = computeRms();
                break;
            }
            if (!solveK()) {
                for (auto& e : entries) e.active = true;
                solveK();
                rmsOut = computeRms();
                break;
            }
            rmsOut = computeRms();
        }

        activeOut = static_cast<size_t>(std::count_if(entries.begin(), entries.end(),
                                                      [](const SpccEntry& e) { return e.active; }));
        return true;
    };

    double kR = 1.0, kB = 1.0;
    double rmsR = 0.0, rmsB = 0.0;
    size_t activeR = 0, activeB = 0;

    bool okR = fitChannel([](const SpccEntry& e) { return e.targetRG; },
                          [](const SpccEntry& e) { return e.obsRG; },
                          kR, rmsR, activeR);
    bool okB = fitChannel([](const SpccEntry& e) { return e.targetBG; },
                          [](const SpccEntry& e) { return e.obsBG; },
                          kB, rmsB, activeB);

    if (!okR || !okB || kR <= 1e-6 || kB <= 1e-6) {
        infoMsg = "Failed to solve Spectral calibration channel gains.";
        return false;
    }

    rScale = 1.0 / kR;
    gScale = 1.0;
    bScale = 1.0 / kB;

    if (starMatches) {
        starMatches->clear();
        starMatches->reserve(entries.size());
        for (const auto& e : entries) {
            PCCStarMatch sm;
            sm.obsRG   = e.obsRG;
            sm.obsBG   = e.obsBG;
            sm.catRG   = e.targetRG * kR;
            sm.catBG   = e.targetBG * kB;
            sm.catGMag = e.catGMag;
            starMatches->push_back(sm);
        }
    }

    if (diagnostics) {
        diagnostics->usedSirilEquipmentDb  = usedDbCurves;
        diagnostics->usedGaiaXpSpectra     = anyXpUsed;
        diagnostics->resolvedMode          = mode;
        diagnostics->resolvedSensor        = resolvedSensorName;
        diagnostics->resolvedFilterSummary = resolvedFilterDesc;
        diagnostics->resolvedWhiteRef      = resolvedWhiteRefName;
        diagnostics->matchedStars          = entries.size();
        diagnostics->activeStarsR          = activeR;
        diagnostics->activeStarsB          = activeB;
        diagnostics->rmsR                  = rmsR;
        diagnostics->rmsB                  = rmsB;
        diagnostics->wavelengthsNm         = std::move(gridLambda);
        diagnostics->responseR             = std::move(respR);
        diagnostics->responseG             = std::move(respG);
        diagnostics->responseB             = std::move(respB);
    }

    std::string modeTag = (mode == "osc") ? "OSC" : "Mono";
    infoMsg = "SPCC (" + modeTag + ") solved: " + std::to_string(entries.size())
            + " stars matched (" + std::to_string(activeR) + "/" + std::to_string(activeB)
            + " survived R/B 2.5σ clip). Sensor: " + resolvedSensorName
            + ", Filter: " + resolvedFilterDesc
            + ", WhiteRef: " + resolvedWhiteRefName
            + (anyXpUsed ? " [Gaia DR3 XP]." : " [Planck SED fallback].");
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// execute()
// ─────────────────────────────────────────────────────────────────────────────

void ColorCalibrationAlgorithm::execute(WorkspaceRegistry& workspace,
                                         const std::map<std::string, std::string>& config,
                                         ProgressCallback progress) {
    auto getString = [&](const std::string& key, const std::string& defVal) {
        auto it = config.find(key);
        return (it != config.end()) ? it->second : defVal;
    };

    auto getDouble = [&](const std::string& key, double defVal) {
        auto it = config.find(key);
        if (it != config.end()) {
            try { return std::stod(it->second); } catch (...) {}
        }
        return defVal;
    };

    auto getInt = [&](const std::string& key, int defVal) {
        auto it = config.find(key);
        if (it != config.end()) {
            try { return std::stoi(it->second); } catch (...) {}
        }
        return defVal;
    };

    auto getBool = [&](const std::string& key, bool defVal) {
        auto it = config.find(key);
        if (it != config.end()) {
            return (it->second == "true" || it->second == "1");
        }
        return defVal;
    };

    std::string inputName = getString("target", "");
    if (inputName.empty()) {
        inputName = getString("input_name", "");
    }
    if (inputName.empty() || !workspace.contains(inputName)) {
        throw std::runtime_error("Color Calibration: Target image '" + inputName + "' not found in workspace.");
    }

    std::string mode = getString("mode", "automatic");
    if (mode == "auto") mode = "automatic";
    else if (mode == "pcc") mode = "photometric";
    else if (mode == "spcc") mode = "spectral";
    std::string outputName = getString("output_name", inputName);

    WorkspaceElement elem = workspace.getElement(inputName);
    if (!std::holds_alternative<RGBImagePtr>(elem)) {
        throw std::runtime_error("Color Calibration requires a 3-channel RGB image.");
    }

    RGBImagePtr src = std::get<RGBImagePtr>(elem);

    double rShift = 0.0, gShift = 0.0, bShift = 0.0;
    double rScale = 1.0, gScale = 1.0, bScale = 1.0;
    double targetBg = getBool("preserve_bg", true) ? -1.0 : 0.0; // sentinel; handled below

    // When ColorCalibrationDialog has already solved shifts/scales in Calculate,
    // it passes use_cached_solution=true so Apply applies immediately without re-querying catalogs.
    if (getBool("use_cached_solution", false)) {
        rShift = getDouble("r_shift", 0.0);
        gShift = getDouble("g_shift", 0.0);
        bShift = getDouble("b_shift", 0.0);
        rScale = getDouble("r_scale", 1.0);
        gScale = getDouble("g_scale", 1.0);
        bScale = getDouble("b_scale", 1.0);
    } else if (mode == "automatic") {
        double minSnr = getDouble("min_snr", 5.0);
        int maxStars  = getInt("max_stars", 500);
        if (!computeAutomaticCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, "median", "star_average", minSnr, maxStars)) {
            throw std::runtime_error("Automatic Color Calibration failed.");
        }
    } else if (mode == "photometric") {
        std::string catalog     = getString("catalog", "gaia_dr3");
        std::string catalogPath = getString("catalog_path", "");
        double matchRadius      = getDouble("match_radius", 5.0);
        int maxCatStars         = getInt("max_catalog_stars", 2000);
        int maxImgStars         = getInt("max_img_stars", 2000);
        double minMag           = getDouble("min_mag", 8.0);
        double maxMag           = getDouble("max_mag", 16.0);
        std::string infoMsg;
        if (!computePhotometricCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg, catalog, catalogPath, matchRadius, maxCatStars, maxImgStars, minMag, maxMag)) {
            throw std::runtime_error("Photometric Color Calibration failed: " + infoMsg);
        }
    } else if (mode == "spectral") {
        SpccParameters spcc;
        spcc.catalog           = getString("catalog", "gaia_dr3");
        spcc.spccMode          = getString("spcc_mode", "auto");
        spcc.matchRadiusArcsec = getDouble("match_radius", 5.0);
        spcc.maxCatalogStars   = getInt("max_catalog_stars", 2000);
        spcc.maxImgStars       = getInt("max_img_stars", 2000);
        spcc.minMag            = getDouble("min_mag", 8.0);
        spcc.maxMag            = getDouble("max_mag", 16.0);
        spcc.sensorProfile     = getString("sensor_profile", "");
        spcc.filterProfile     = getString("filter_profile", "");
        spcc.oscLpfProfile     = getString("osc_lpf_profile", "");
        spcc.monoRFilter       = getString("mono_r_filter", "");
        spcc.monoGFilter       = getString("mono_g_filter", "");
        spcc.monoBFilter       = getString("mono_b_filter", "");
        spcc.whiteRefProfile   = getString("white_ref_profile", "avg_spiral");
        spcc.spccDbFolder      = getString("spcc_db_folder", "");
        std::string infoMsg;
        if (!computeSpectralCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg, spcc)) {
            throw std::runtime_error("Spectral Color Calibration failed: " + infoMsg);
        }
    } else if (mode == "manual") {
        rShift = getDouble("r_shift", 0.0);
        gShift = getDouble("g_shift", 0.0);
        bShift = getDouble("b_shift", 0.0);
        rScale = getDouble("r_scale", 1.0);
        gScale = getDouble("g_scale", 1.0);
        bScale = getDouble("b_scale", 1.0);
    } else {
        throw std::runtime_error("Unknown Color Calibration mode: " + mode);
    }

    // Apply calibration: if preserve_bg was requested, use the average background as targetBg
    double bgTarget = (targetBg < 0.0) ? ((rShift + gShift + bShift) / 3.0) : 0.0;
    Logger::info("ColorCalibration", QString("Applying %1 calibration to '%2': shifts=(R=%3, G=%4, B=%5), scales=(R=%6, G=%7, B=%8), targetBg=%9")
                 .arg(QString::fromStdString(mode), QString::fromStdString(inputName))
                 .arg(rShift, 0, 'f', 6).arg(gShift, 0, 'f', 6).arg(bShift, 0, 'f', 6)
                 .arg(rScale, 0, 'f', 4).arg(gScale, 0, 'f', 4).arg(bScale, 0, 'f', 4)
                 .arg(bgTarget, 0, 'f', 6));
    RGBImagePtr calibrated = applyCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, bgTarget);

    if (progress) progress(100);

    workspace.registerElement(outputName, calibrated);
}

} // namespace blastro
