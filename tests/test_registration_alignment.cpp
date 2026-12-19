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


#include "tests/TestCommon.h"
#include "algorithms/StarFinder.h"
#include "algorithms/ImageOperations.h"
#include "algorithms/ConstellationMatcher.h"
#include "algorithms/StackingAlgorithm.h"
#include "algorithms/CalibrationAlgorithm.h"
#include "algorithms/DebayerAlgorithm.h"
#include "algorithms/RegisterAlgorithm.h"
#include "algorithms/StarFindingAlgorithm.h"
#include "algorithms/AlignAlgorithm.h"
#include "algorithms/FrameAlignmentAlgorithm.h"
#include "algorithms/Warping.h"
#include "core/MathUtils.h"
#include "algorithms/BackgroundExtractionAlgorithm.h"
#include "algorithms/StretchingAlgorithm.h"
#include "algorithms/PreprocessingPipeline.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "algorithms/PixelMathAlgorithm.h"
#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/SirilCatalogReader.h"
#include "core/WorkspaceRegistry.h"
#include "core/ImageBatch.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBuffer.h"
#include "core/TempDirectory.h"
#include "core/StageCache.h"
#include "core/Preferences.h"
#include "io/FitsIO.h"
#include "io/XisfIO.h"
#include "io/ImageReader.h"
#include <QUuid>
#include <QtEndian>
#include <limits>
#include <memory>
#include <random>
#include <fstream>

using namespace blastro;

void testGaussianStarFitting() {
    std::cout << "Running Gaussian Star Fitting Test..." << std::endl;

    const int width = 51;
    const int height = 51;
    auto img = std::make_shared<GrayscaleImage>(width, height);
    auto buffer = img->buffer();

    // Set up a synthetic star
    // True parameters:
    const double trueX = 25.3;
    const double trueY = 25.7;
    const double trueFwhm = 3.5;
    const double truePeak = 1.0;
    const double trueBg = 0.1;

    // Fill the image with a Gaussian profile + background
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            double dx = x - trueX;
            double dy = y - trueY;
            double r2 = dx * dx + dy * dy;
            // standard Gaussian formula: value = bg + peak * exp(-4 * ln(2) * r^2 / fwhm^2)
            double val = trueBg + truePeak * std::exp(-4.0 * std::log(2.0) * r2 / (trueFwhm * trueFwhm));
            buffer->setPixel(x, y, static_cast<float>(val));
        }
    }

    // 1. Test Nelder-Mead 2D Gaussian fitting (method = "gaussian")
    std::vector<Star> stars = StarFinder::findStars(img, 10, 3.0, "gaussian", 10, 1.5, 0.85);

    assert(!stars.empty() && "Nelder-Mead star finder returned 0 stars");

    Star foundStar = stars[0];
    std::cout << "[+] Nelder-Mead Star found at (" << foundStar.x << ", " << foundStar.y 
              << "), FWHM: " << foundStar.fwhm << ", Peak: " << foundStar.peak 
              << ", Bg: " << foundStar.background << std::endl;

    assert(approxEqual(foundStar.x, trueX, 0.1));
    assert(approxEqual(foundStar.y, trueY, 0.1));
    assert(approxEqual(foundStar.fwhm, trueFwhm, 0.2));
    assert(approxEqual(foundStar.peak, truePeak, 0.1));
    assert(approxEqual(foundStar.background, trueBg, 0.05));

    // 2. Test fast centroiding (method = "centroid")
    std::vector<Star> fastStars = StarFinder::findStars(img, 10, 3.0, "centroid", 10, 1.5, 0.85);
    assert(!fastStars.empty() && "Centroid star finder returned 0 stars");
    Star fastStar = fastStars[0];
    std::cout << "[+] Centroid Star found at (" << fastStar.x << ", " << fastStar.y << ")" << std::endl;
    assert(approxEqual(fastStar.x, trueX, 0.3));
    assert(approxEqual(fastStar.y, trueY, 0.3));

    // 3. Test Adaptive star finder (method = "adaptive")
    std::vector<Star> adaptiveStars = StarFinder::findStars(img, 10, 3.0, "adaptive", 10, 1.5, 0.85);
    assert(!adaptiveStars.empty() && "Adaptive star finder returned 0 stars");
    Star adaptiveStar = adaptiveStars[0];
    std::cout << "[+] Adaptive Star found at (" << adaptiveStar.x << ", " << adaptiveStar.y 
              << "), FWHM: " << adaptiveStar.fwhm << ", Peak: " << adaptiveStar.peak 
              << ", Bg: " << adaptiveStar.background << std::endl;
    assert(approxEqual(adaptiveStar.x, trueX, 0.15));
    assert(approxEqual(adaptiveStar.y, trueY, 0.15));

    // 4. Regression test: adaptive mode must prioritize bright unsaturated round stars over saturated flat-topped stars
    {
        auto field = std::make_shared<GrayscaleImage>(256, 256);
        float* fdata = field->buffer()->data();
        std::mt19937 frng(123);
        std::normal_distribution<float> fnoise(0.01f, 0.0005f);
        for (int i = 0; i < 256 * 256; ++i) fdata[i] = fnoise(frng);

        // Place 8 saturated flat-topped stars (clipped to 1.0)
        for (int s = 0; s < 8; ++s) {
            double sx = 24.0 + s * 28.0;
            double sy = 40.0;
            for (int y = 0; y < 256; ++y) {
                for (int x = 0; x < 256; ++x) {
                    double dx = x - sx, dy = y - sy;
                    double v = 5.0 * std::exp(-(dx * dx + dy * dy) / (2.0 * 3.0 * 3.0));
                    fdata[y * 256 + x] = std::min(1.0f, fdata[y * 256 + x] + static_cast<float>(v));
                }
            }
        }
        // Place 6 crisp unsaturated round stars (peak ~ 0.35)
        for (int s = 0; s < 6; ++s) {
            double sx = 30.0 + s * 36.0;
            double sy = 160.0;
            for (int y = 0; y < 256; ++y) {
                for (int x = 0; x < 256; ++x) {
                    double dx = x - sx, dy = y - sy;
                    double v = 0.35 * std::exp(-(dx * dx + dy * dy) / (2.0 * 1.4 * 1.4));
                    fdata[y * 256 + x] += static_cast<float>(v);
                }
            }
        }

        // Request maxRefinedStars = 6; unsaturated stars must be selected and refined first,
        // while outTotalDetected reports the full pre-cap star count (8 + 6 = 14).
        int totalDetected = 0;
        std::vector<Star> refined = StarFinder::findStars(field, 100, 4.0, "adaptive", 10, 1.5, 0.9, 6, &totalDetected);
        int unsatFound = 0;
        for (const auto& st : refined) {
            if (std::abs(st.y - 160.0) < 2.0) unsatFound++;
        }
        std::cout << "[+] Adaptive Saturated+Unsaturated Field: refined " << refined.size()
                  << " stars (" << unsatFound << "/6 unsaturated round stars found), totalDetected="
                  << totalDetected << std::endl;
        assert(unsatFound == 6);
        assert(totalDetected >= 6);
    }

    // 5. Total star counting beyond maxRefinedStars + 2nd-order moment eccentricity rejection
    {
        auto field = std::make_shared<GrayscaleImage>(512, 512);
        float* fdata = field->buffer()->data();
        std::mt19937 frng(456);
        std::normal_distribution<float> fnoise(0.01f, 0.0005f);
        for (int i = 0; i < 512 * 512; ++i) fdata[i] = fnoise(frng);

        // Place 20 crisp round stars on a 5x4 grid (spacing >= 60 px)
        for (int row = 0; row < 4; ++row) {
            for (int col = 0; col < 5; ++col) {
                double sx = 50.0 + col * 90.0;
                double sy = 50.0 + row * 80.0;
                for (int y = std::max(0, static_cast<int>(sy) - 12); y <= std::min(511, static_cast<int>(sy) + 12); ++y) {
                    for (int x = std::max(0, static_cast<int>(sx) - 12); x <= std::min(511, static_cast<int>(sx) + 12); ++x) {
                        double dx = x - sx, dy = y - sy;
                        double v = 0.35 * std::exp(-(dx * dx + dy * dy) / (2.0 * 1.4 * 1.4));
                        fdata[y * 512 + x] += static_cast<float>(v);
                    }
                }
            }
        }

        // Place 5 strongly elongated streaks (eccentricity ~ 0.986 > 0.85) along bottom row
        for (int s = 0; s < 5; ++s) {
            double sx = 60.0 + s * 95.0;
            double sy = 420.0;
            for (int y = std::max(0, static_cast<int>(sy) - 15); y <= std::min(511, static_cast<int>(sy) + 15); ++y) {
                for (int x = std::max(0, static_cast<int>(sx) - 20); x <= std::min(511, static_cast<int>(sx) + 20); ++x) {
                    double dx = x - sx, dy = y - sy;
                    double v = 0.35 * std::exp(-(dx * dx) / (2.0 * 6.0 * 6.0) - (dy * dy) / (2.0 * 1.0 * 1.0));
                    fdata[y * 512 + x] += static_cast<float>(v);
                }
            }
        }

        int totalDetected = 0;
        std::vector<Star> refined = StarFinder::findStars(field, 1000, 4.0, "adaptive", 10, 1.5, 0.85, 8, &totalDetected);
        std::cout << "[+] Adaptive Total Star Count + Eccentricity Filter: refined=" << refined.size()
                  << ", totalDetected=" << totalDetected << " (expected 8 refined, 20 total)" << std::endl;
        assert(refined.size() == 8);
        assert(totalDetected == 20);
    }

    std::cout << "[+] Gaussian Star Fitting Test PASSED." << std::endl << std::endl;
}


void testConstellationMatching() {
    std::cout << "Running Constellation Matching Test..." << std::endl;

    // Define 10 reference stars
    std::vector<Star> refStars;
    std::vector<std::pair<double, double>> coords = {
        {15.0, 20.0}, {40.0, 15.0}, {82.0, 78.0}, {115.0, 112.0}, {35.0, 95.0},
        {145.0, 30.0}, {90.0, 60.0}, {65.0, 125.0}, {110.0, 18.0}, {130.0, 80.0}
    };

    for (const auto& c : coords) {
        Star s;
        s.x = c.first;
        s.y = c.second;
        s.fwhm = 3.0;
        s.peak = 1.0;
        s.background = 0.1;
        refStars.push_back(s);
    }

    // Apply known transformation: dx = 8.5, dy = -5.2, theta = 0.20 radians
    const double trueDx = 8.5;
    const double trueDy = -5.2;
    const double trueTheta = 0.20;

    std::vector<Star> targetStars;
    for (const auto& s : refStars) {
        // We want target stars tx, ty such that:
        // s.x = tx * cos(theta) - ty * sin(theta) + dx
        // s.y = tx * sin(theta) + ty * cos(theta) + dy
        // Which means: tx, ty = R(-theta) * (ref - T)
        double rx = s.x - trueDx;
        double ry = s.y - trueDy;
        double tx = rx * std::cos(-trueTheta) - ry * std::sin(-trueTheta);
        double ty = rx * std::sin(-trueTheta) + ry * std::cos(-trueTheta);

        Star ts;
        // Add tiny coordinate noise to simulate measurement error
        ts.x = tx + 0.02; 
        ts.y = ty - 0.01;
        ts.fwhm = 3.0;
        ts.peak = 1.0;
        ts.background = 0.1;
        targetStars.push_back(ts);
    }

    // Add a spurious star in target set to test robustness
    Star spurious;
    spurious.x = 200.0;
    spurious.y = 200.0;
    spurious.fwhm = 3.0;
    spurious.peak = 1.0;
    targetStars.push_back(spurious);

    // Run Constellation Matcher
    AlignmentResult res = ConstellationMatcher::match(refStars, targetStars, 5, 3.0);

    std::cout << "[+] Match Result: Success=" << res.success 
              << ", dx=" << res.dx << ", dy=" << res.dy 
              << ", theta=" << res.theta << ", RMS=" << res.rmsError 
              << ", Matched Stars=" << res.matchedStars << std::endl;

    assert(res.success);
    assert(res.matchedStars >= 6); // Should match most stars
    assert(approxEqual(res.dx, trueDx, 0.1));
    assert(approxEqual(res.dy, trueDy, 0.1));
    assert(approxEqual(res.theta, trueTheta, 0.02));

    // Meridian flip + 0.45 deg cone error on a full-frame 6248x4176 sensor with 150 stars + outliers
    {
        std::mt19937 rng(777);
        std::uniform_real_distribution<double> ux(100.0, 6148.0);
        std::uniform_real_distribution<double> uy(100.0, 4076.0);
        std::uniform_real_distribution<double> usnr(20.0, 500.0);
        std::normal_distribution<double> jitter(0.0, 0.15);

        std::vector<Star> bigRef, bigTgt;
        const double flipTheta = M_PI + 0.008; // 180.46 deg (realistic meridian flip)
        const double flipDx = 6210.0;
        const double flipDy = 4120.0;
        const double cosF = std::cos(-flipTheta), sinF = std::sin(-flipTheta);

        for (int i = 0; i < 150; ++i) {
            Star r;
            r.x = ux(rng); r.y = uy(rng); r.snr = usnr(rng); r.fwhm = 3.0; r.peak = 1.0;
            bigRef.push_back(r);

            if (i < 120) { // 80% overlap
                double rx = r.x - flipDx;
                double ry = r.y - flipDy;
                double tx = rx * cosF - ry * sinF + jitter(rng);
                double ty = rx * sinF + ry * cosF + jitter(rng);
                if (tx >= 0 && tx < 6248 && ty >= 0 && ty < 4176) {
                    Star t;
                    t.x = tx; t.y = ty; t.snr = r.snr * 0.9; t.fwhm = 3.0; t.peak = 1.0;
                    bigTgt.push_back(t);
                }
            }
        }
        // Add 30 unrelated outlier stars in target
        for (int i = 0; i < 30; ++i) {
            Star t;
            t.x = ux(rng); t.y = uy(rng); t.snr = usnr(rng); t.fwhm = 3.0; t.peak = 1.0;
            bigTgt.push_back(t);
        }

        AlignmentResult flipRes = ConstellationMatcher::match(bigRef, bigTgt, 5, 3.0, true, 150);
        std::cout << "[+] Meridian Flip Match Result: Success=" << flipRes.success
                  << ", dx=" << flipRes.dx << ", dy=" << flipRes.dy
                  << ", theta=" << flipRes.theta << ", RMS=" << flipRes.rmsError
                  << ", Matched Stars=" << flipRes.matchedStars << std::endl;

        assert(flipRes.success);
        assert(flipRes.matchedStars >= 80); // Must match the full frame, not just 4-6 corner stars!
        assert(flipRes.rmsError < 0.5);
    }

    std::cout << "[+] Constellation Matching Test PASSED." << std::endl << std::endl;
}


void testLightFramePipeline() {
    std::cout << "Running Light Frame Pipeline Test..." << std::endl;

    // -----------------------------------------------------------------------
    // 0.  Constants & shared geometry
    // -----------------------------------------------------------------------
    const int W = 200, H = 200;
    const int N_LIGHT = 50;

    // Bias / noise parameters (same as the calibration test)
    const double NOISE_MEAN   = 0.01;
    const double NOISE_STDDEV = 0.0005;  // 10x quieter — prevents noise spikes from masquerading as stars

    // Fixed seed for reproducibility
    std::mt19937_64 rng(1234);
    std::normal_distribution<double>  noise(NOISE_MEAN, NOISE_STDDEV);
    std::uniform_real_distribution<double> dither(-15.0, 15.0);

    // -----------------------------------------------------------------------
    // 1.  Parabolic vignetting profile (identical to the flat test)
    //     profile = 0.1 + 0.4 * (1 – r²/r²_max)  → [0.1, 0.5]
    //     Normalised to its own mean so calibration preserves total flux.
    // -----------------------------------------------------------------------
    const double cx = (W - 1) / 2.0;
    const double cy = (H - 1) / 2.0;
    const double r2max = cx * cx + cy * cy;
    auto vigProfile = [&](int x, int y) -> double {
        double dx = x - cx, dy = y - cy;
        return 0.1 + 0.4 * (1.0 - (dx*dx + dy*dy) / r2max);
    };

    // Compute the mean of vigProfile over all pixels once
    double vigSum = 0.0;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            vigSum += vigProfile(x, y);
    const double vigMean = vigSum / (W * H);  // ≈ 0.3 for a parabola

    // -----------------------------------------------------------------------
    // 2.  X-direction additive gradient (sky gradient / amp-glow model)
    //     g(x) = 0.05 + 0.10 * (x / (W-1))  → [0.05, 0.15]
    //     This is constant across ALL frames (including bias frames),
    //     so the 100-frame bias master will contain it exactly, and
    //     bias subtraction will remove it from the lights.
    // -----------------------------------------------------------------------
    auto gradient = [&](int x) -> double {
        return 0.05 + 0.10 * (static_cast<double>(x) / (W - 1));
    };

    // -----------------------------------------------------------------------
    // 3.  Synthetic star catalogue: 5 stars near the image centre.
    //     They are positioned so that dithers of up to ±15 px and a
    //     180° rotation around the centre all keep every star at least
    //     30 px from the image edge after alignment.
    // -----------------------------------------------------------------------
    // True star positions in the *reference frame* (frame 0).
    // Deliberately asymmetric — prime-number-spaced positions so every triangle
    // has a unique (L1/L0, L2/L0) aspect ratio descriptor after normalisation.
    // All positions ≥40px from each edge so a ±15px dither keeps them in frame.
    struct StarDef { double x, y, peak, fwhm; };
    const std::vector<StarDef> trueCatalogue = {
        { 53.0,  43.0, 1.50, 5.0},
        { 97.0,  61.0, 1.20, 5.0},
        {141.0,  47.0, 1.10, 4.8},
        { 71.0,  89.0, 1.40, 5.2},
        {113.0, 103.0, 1.00, 4.6},
        {149.0,  83.0, 1.30, 5.0},
        { 59.0, 127.0, 1.25, 4.8},
        { 89.0, 153.0, 1.15, 4.9},
        {137.0, 139.0, 1.35, 5.1},
        {157.0, 121.0, 1.10, 4.7},
        { 43.0, 157.0, 1.20, 5.0},
        {109.0, 143.0, 1.15, 4.8},
    };

    // -----------------------------------------------------------------------
    // 4.  Generate per-frame dither offsets and rotation angles.
    //     Frames 0–24: small dithers, no rotation (theta = 0).
    //     Frames 25–49: same dithers but with 180° rotation (meridian flip).
    //     For a 180° rotation around the image centre the warping convention
    //     uses (dx, dy, theta) so we must express the flip correctly:
    //       - theta = π  (warp rotates by –theta about the output centre)
    //       - dx = dy = 0 keeps the rotation centred on the image
    //     The dither is then applied on top by an additional translation.
    // -----------------------------------------------------------------------
    struct FrameTransform { double dx, dy, theta; };
    std::vector<FrameTransform> transforms(N_LIGHT);
    for (int i = 0; i < N_LIGHT; ++i) {
        double ddx = dither(rng);
        double ddy = dither(rng);
        if (i < 25) {
            transforms[i] = {ddx, ddy, 0.0};
        } else {
            // Meridian flip: 180° rotation + dither
            transforms[i] = {ddx, ddy, M_PI};
        }
    }
    // Frame 0 is the reference — zero offset, zero rotation
    transforms[0] = {0.0, 0.0, 0.0};

    // -----------------------------------------------------------------------
    // 5.  Write 100 bias frames: pure readout noise, no sky signal.
    //     The gradient is sky glow and does NOT appear in bias frames.
    // -----------------------------------------------------------------------
    WorkspaceRegistry workspace;
    FitsIO fits;

    std::string biasDir = TempDirectory::createTempDir("light_test_bias");
    assert(!biasDir.empty());
    std::vector<std::string> biasNames(100), biasPaths(100);
    for (int i = 0; i < 100; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* buf = img->buffer()->data();
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                buf[y * W + x] = static_cast<float>(noise(rng));  // readout noise only
        std::string path = biasDir + "/bias_" + std::to_string(i) + ".fits";
        assert(fits.writeImage(path, ImageVariant{img}));
        biasNames[i] = "lbias_" + std::to_string(i);
        biasPaths[i] = path;
    }
    std::cout << "  [bias] Wrote 100 bias frames." << std::endl;

    // -----------------------------------------------------------------------
    // 6.  Write 100 flat frames: 2D vignetting profile + readout noise.
    //     Flats are taken against a uniform light source so they contain
    //     no sky gradient.  They capture only the optical vignetting.
    // -----------------------------------------------------------------------
    std::string flatDir = TempDirectory::createTempDir("light_test_flat");
    assert(!flatDir.empty());
    std::vector<std::string> flatNames(100), flatPaths(100);
    for (int i = 0; i < 100; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* buf = img->buffer()->data();
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                buf[y * W + x] = static_cast<float>(
                    vigProfile(x, y) + noise(rng));  // vignetting + readout noise
        std::string path = flatDir + "/flat_" + std::to_string(i) + ".fits";
        assert(fits.writeImage(path, ImageVariant{img}));
        flatNames[i] = "lflat_" + std::to_string(i);
        flatPaths[i] = path;
    }
    std::cout << "  [flat] Wrote 100 flat frames." << std::endl;

    // -----------------------------------------------------------------------
    // 7.  Write 50 light frames.
    //
    //     Physical model:
    //       pixel = (starSignal(x,y) + gradient(x)) * vigProfile(x,y)/vigMean
    //               + bias_noise
    //
    //     The sky gradient is an optical signal and is vignetted.
    //     The readout/bias noise is electronic and is added after vignetting.
    //
    //     After calibration:
    //       - subtract bias_master  →  removes bias_noise (≈ NOISE_MEAN)
    //       - divide by flat_master/flatMean  →  removes vigProfile/vigMean factor
    //     Residual = starSignal + gradient(x)   ← gradient remains
    //
    //     Background extraction then removes the gradient per frame.
    // -----------------------------------------------------------------------
    std::string lightDir = TempDirectory::createTempDir("light_test_lights");
    assert(!lightDir.empty());
    std::vector<std::string> lightNames(N_LIGHT), lightPaths(N_LIGHT);

    for (int i = 0; i < N_LIGHT; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* buf = img->buffer()->data();

        bool flipped = (i >= 25);

        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                // sky + optical signal (vignetted)
                double opticalSignal = gradient(x);   // sky glow only for now
                buf[y * W + x] = static_cast<float>(
                    opticalSignal * (vigProfile(x, y) / vigMean)
                    + noise(rng));                    // readout noise, not vignetted
            }
        }

        // Add star profiles on top of the vignetted sky, also vignetted
        for (auto& s : trueCatalogue) {
            double sx, sy;
            if (!flipped) {
                sx = s.x + transforms[i].dx;
                sy = s.y + transforms[i].dy;
            } else {
                // 180° rotation about image centre, then dither
                sx = (W - 1) - s.x + transforms[i].dx;
                sy = (H - 1) - s.y + transforms[i].dy;
            }
            // Stamp star into a temp buffer, vignette it, add to image
            int r = static_cast<int>(std::ceil(s.fwhm * 3));
            double sigma2 = (s.fwhm / 2.3548) * (s.fwhm / 2.3548);
            int x0 = std::max(0, static_cast<int>(sx) - r);
            int x1 = std::min(W - 1, static_cast<int>(sx) + r);
            int y0 = std::max(0, static_cast<int>(sy) - r);
            int y1 = std::min(H - 1, static_cast<int>(sy) + r);
            for (int py = y0; py <= y1; ++py) {
                for (int px = x0; px <= x1; ++px) {
                    double ddx = px - sx, ddy = py - sy;
                    double starVal = s.peak * std::exp(-(ddx*ddx + ddy*ddy) / (2.0 * sigma2));
                    buf[py * W + px] += static_cast<float>(
                        starVal * (vigProfile(px, py) / vigMean));
                }
            }
        }

        std::string path = lightDir + "/light_" + std::to_string(i) + ".fits";
        assert(fits.writeImage(path, ImageVariant{img}));
        lightNames[i] = "light_" + std::to_string(i);
        lightPaths[i] = path;
    }
    std::cout << "  [light] Wrote " << N_LIGHT << " light frames." << std::endl;

    // -----------------------------------------------------------------------
    // 8.  Register disk-backed batches
    // -----------------------------------------------------------------------
    auto makeDiskBatch = [](int n, const std::vector<std::string>& names,
                             const std::vector<std::string>& paths) {
        auto batch = std::make_shared<ImageBatch>(
            n,
            [paths](int idx) -> ImageVariant { FitsIO r; return r.readImage(paths[idx]); },
            names, paths);
        for (int i = 0; i < n; ++i) batch->setFrameSelected(i, true);
        return batch;
    };

    workspace.registerElement("bias_batch",  makeDiskBatch(100, biasNames, biasPaths));
    workspace.registerElement("flat_batch",  makeDiskBatch(100, flatNames, flatPaths));
    workspace.registerElement("light_batch", makeDiskBatch(N_LIGHT, lightNames, lightPaths));

    // -----------------------------------------------------------------------
    // 9.  Build bias master
    // -----------------------------------------------------------------------
    std::cout << "  [stack] Building bias master..." << std::endl;
    StackingAlgorithm stacker;
    stacker.execute(workspace, stackConfig("bias_batch", "bias_master"));

    // -----------------------------------------------------------------------
    // 10. Calibrate flats → calibrated flat batch → flat master
    // -----------------------------------------------------------------------
    std::cout << "  [calibrate] Calibrating flats..." << std::endl;
    CalibrationAlgorithm calibrator;
    calibrator.execute(workspace, {
        {"input_name",  "flat_batch"},
        {"output_name", "cal_flat_batch"},
        {"bias_name",   "bias_master"},
        {"dark_name",   ""},
        {"flat_name",   ""}
    });
    // mark all cal flats selected for stacking
    auto calFlatBatch = std::get<ImageBatchPtr>(workspace.getElement("cal_flat_batch"));
    for (int i = 0; i < 100; ++i) calFlatBatch->setFrameSelected(i, true);
    workspace.registerElement("cal_flat_batch", calFlatBatch);

    std::cout << "  [stack] Building flat master..." << std::endl;
    stacker.execute(workspace, stackConfig("cal_flat_batch", "flat_master"));

    // -----------------------------------------------------------------------
    // 11. Calibrate lights: subtract bias master + divide by normalised flat master
    // -----------------------------------------------------------------------
    std::cout << "  [calibrate] Calibrating light frames..." << std::endl;
    calibrator.execute(workspace, {
        {"input_name",  "light_batch"},
        {"output_name", "cal_light_batch"},
        {"bias_name",   "bias_master"},
        {"dark_name",   ""},
        {"flat_name",   "flat_master"}
    });
    auto calLightBatch = std::get<ImageBatchPtr>(workspace.getElement("cal_light_batch"));
    for (int i = 0; i < N_LIGHT; ++i) calLightBatch->setFrameSelected(i, true);
    workspace.registerElement("cal_light_batch", calLightBatch);

    // Sanity check on first calibrated light:
    //   - vignetting removed → star signals should be at their true peak values
    //   - bias removed → readout pedestal gone
    //   - sky gradient REMAINS (it's not in the flat/bias, only BGE removes it)
    {
        auto frame0var = calLightBatch->getImage(0);
        auto frame0 = std::get<GrayscaleImagePtr>(frame0var);
        // Pixel at brightest star position (53,43): star peak ~1.5 + sky gradient
        float starVal = frame0->buffer()->pixel(53, 43);
        // Sky-only pixel at centre (no star there in this catalogue)
        float skyVal  = frame0->buffer()->pixel(100, 100);
        // Corner pixel: just sky gradient(0) = 0.05
        float cornerVal = frame0->buffer()->pixel(0, 0);
        std::cout << "  [cal_light_0] star@(53,43)=" << starVal
                  << ", sky@(100,100)=" << skyVal
                  << ", corner=" << cornerVal
                  << " (gradient remains, BGE will remove it)" << std::endl;
        assert(starVal > 1.0f && "Star signal missing after calibration");
        assert(skyVal  > 0.0f && skyVal < 0.30f && "Sky-only pixel out of expected range");
        // Corner should have sky gradient value ≈ gradient(0) = 0.05 (within noise)
        assert(cornerVal > 0.0f && cornerVal < 0.20f && "Corner value out of expected range after calibration");
    }
    std::cout << "  [calibrate] Calibration sanity check PASSED." << std::endl;

    // -----------------------------------------------------------------------
    // 12. Background extraction: remove the per-frame sky gradient.
    //     After calibration each frame contains  stars + gradient(x).
    //     A linear (order=1) polynomial fit will capture and subtract the
    //     x-direction gradient cleanly, leaving only star signal + noise.
    // -----------------------------------------------------------------------
    std::cout << "  [bge] Applying per-frame background extraction..." << std::endl;
    BackgroundExtractionAlgorithm bge;
    bge.execute(workspace, {
        {"input_name",   "cal_light_batch"},
        {"output_name",  "bge_light_batch"},
        {"order",        "1"},       // linear surface sufficient for a 1-D gradient
        {"sigma_cut",    "3.0"},
        {"sample_frac",  "0.05"},
        {"huber_delta",  "5.0"},
        {"equalize",     "true"}     // lift floor above zero so StarFinder SNR check passes
    });
    auto bgeBatch = std::get<ImageBatchPtr>(workspace.getElement("bge_light_batch"));
    // BGE forwards selection state, but make sure
    for (int i = 0; i < N_LIGHT; ++i) bgeBatch->setFrameSelected(i, true);
    workspace.registerElement("bge_light_batch", bgeBatch);

    // Verify that the gradient is gone from the first BGE frame
    {
        auto bge0var = bgeBatch->getImage(0);
        auto bge0 = std::get<GrayscaleImagePtr>(bge0var);
        float starVal   = bge0->buffer()->pixel(53, 43);  // brightest star
        float cornerVal = bge0->buffer()->pixel(0, 0);
        std::cout << "  [bge_light_0] star@(53,43)=" << starVal
                  << ", corner=" << cornerVal
                  << " (expected: star≈peak, corner≈equalize floor)" << std::endl;
        assert(starVal > 0.80f && "Star signal lost after background extraction");
        // With equalize=true a positive floor (~3*sigma) is added so patchMin > 0
        // for the StarFinder. Corner should be small but non-negative.
        assert(cornerVal >= 0.0f && cornerVal < 0.30f && "BGE corner floor out of expected range");
    }
    std::cout << "  [bge] Background extraction sanity check PASSED." << std::endl;

    // Test user-placed control points BGE
    {
        std::cout << "  [bge_control_points] Testing background extraction with custom control points..." << std::endl;
        auto calBatch = std::get<ImageBatchPtr>(workspace.getElement("cal_light_batch"));
        auto firstImg = std::get<GrayscaleImagePtr>(calBatch->getImage(0));
        
        std::vector<std::pair<double, double>> pts = {
            {10.0, 10.0}, {50.0, 10.0}, {90.0, 10.0},
            {10.0, 50.0}, {50.0, 50.0}, {90.0, 50.0},
            {10.0, 90.0}, {50.0, 90.0}, {90.0, 90.0}
        };
        firstImg->buffer()->setBgeControlPoints(pts);
        
        workspace.registerElement("single_cal_light", firstImg);
        BackgroundExtractionAlgorithm bgeSingle;
        bgeSingle.execute(workspace, {
            {"input_name",   "single_cal_light"},
            {"output_name",  "single_bge_light"},
            {"order",        "1"},
            {"sigma_cut",    "3.0"},
            {"equalize",     "true"}
        });
        
        auto bgeSingleImg = std::get<GrayscaleImagePtr>(workspace.getElement("single_bge_light"));
        float cornerVal = bgeSingleImg->buffer()->pixel(0, 0);
        float starVal   = bgeSingleImg->buffer()->pixel(53, 43);
        assert(starVal > 0.80f && "Star signal lost after custom-points BGE");
        assert(cornerVal >= 0.0f && cornerVal < 0.30f && "Custom-points BGE corner floor out of expected range");
        std::cout << "  [bge_control_points] Custom control points BGE test PASSED." << std::endl;
    }

    // -----------------------------------------------------------------------
    // 13. Register: determine shifts and rotations (on BGE frames)
    // -----------------------------------------------------------------------
    std::cout << "  [register] Running star finding..." << std::endl;
    StarFindingAlgorithm starFinder;
    starFinder.execute(workspace, {
        {"input_name",       "bge_light_batch"},
        {"detection_method", "centroid"},
        {"snr_min",          "3.0"},
        {"min_fwhm",         "1.5"},
        {"max_stars",        "12"},    // exactly our injected star count — excludes noise peaks
        {"max_eccentricity", "0.90"}
    });

    std::cout << "  [register] Running star registration..." << std::endl;
    RegisterAlgorithm registrar;
    registrar.execute(workspace, {
        {"input_name",       "bge_light_batch"},
        {"ref_frame_index",  "0"},
        {"max_stars",        "12"},    // exactly our injected star count — excludes noise peaks
        {"match_tolerance",  "3.0"}
    });

    // Confirm that all 50 frames were registered and verify transforms
    int registeredCount = 0;
    int successfulFlips = 0;
    for (int i = 0; i < N_LIGHT; ++i) {
        if (!bgeBatch->isFrameSelected(i)) continue;
        FrameMetadata meta = bgeBatch->frameMetadata(i);
        if (!meta.registered) continue;
        registeredCount++;

        if (i == 0) {
            // Reference frame: no offset
            assert(std::abs(meta.dx) < 1.0 && std::abs(meta.dy) < 1.0);
            assert(std::abs(meta.theta) < 0.1);
            continue;
        }

        bool isFlip = (i >= 25);

        // The constellation matcher gives dx/dy relative to reference; for flipped
        // frames the shift will be (W-1 + dx_dither - (W-1)) = dx_dither but the
        // recovered theta should be near π (or −π).
        if (isFlip) {
            // theta should be near ±π
            double thetaMod = std::fmod(std::abs(meta.theta), 2 * M_PI);
            double flipErr  = std::min(std::abs(thetaMod - M_PI),
                                       std::abs(thetaMod - M_PI) );
            if (flipErr < 0.5) successfulFlips++;
        } else {
            // Non-flipped: theta should be near 0
            assert(std::abs(meta.theta) < 0.5 && "Non-flipped frame has unexpected rotation");
            // Registration reports the shift needed to bring the target onto the reference,
            // which is the negative of the dither that was applied to the target frame.
            double expectedDx = -transforms[i].dx;
            double expectedDy = -transforms[i].dy;
            assert(std::abs(meta.dx - expectedDx) < 5.0 &&
                   std::abs(meta.dy - expectedDy) < 5.0 &&
                   "Dither recovery exceeds 5-pixel tolerance");
        }
    }
    std::cout << "  [register] " << registeredCount << "/" << N_LIGHT
              << " frames registered, " << successfulFlips
              << "/25 meridian flips detected." << std::endl;
    assert(registeredCount >= 45 && "Too many frames failed registration");
    assert(successfulFlips >= 20 && "Too many meridian flips went undetected");

    // -----------------------------------------------------------------------
    // 14. Align (use BGE frames, which carry the registration metadata)
    // -----------------------------------------------------------------------
    std::cout << "  [align] Aligning frames (drizzle=1.0)..." << std::endl;
    AlignAlgorithm aligner;
    aligner.execute(workspace, {
        {"input_name",   "bge_light_batch"},
        {"output_name",  "aligned_batch"},
        {"drizzle_scale","1.0"},
        {"reference_mode","registration"},
        {"threads",      "4"},
        {"evict_cache",  "true"}
    });

    auto alignedBatch = std::get<ImageBatchPtr>(workspace.getElement("aligned_batch"));
    assert(alignedBatch->count() == registeredCount && "Aligned batch should contain only selected registered frames");
    for (int i = 0; i < alignedBatch->count(); ++i) {
        assert(alignedBatch->isFrameSelected(i));
    }

    // Test the "average_center" alignment mode separately to verify offset adjustments
    std::cout << "  [align] Testing 'average_center' reference mode..." << std::endl;
    AlignAlgorithm centermostAligner;
    centermostAligner.execute(workspace, {
        {"input_name",   "bge_light_batch"},
        {"output_name",  "aligned_batch_centermost"},
        {"drizzle_scale","1.0"},
        {"reference_mode","average_center"},
        {"threads",      "4"},
        {"evict_cache",  "true"}
    });
    auto centermostBatch = std::get<ImageBatchPtr>(workspace.getElement("aligned_batch_centermost"));
    int zeroOffsetCount = 0;
    for (int i = 0; i < centermostBatch->count(); ++i) {
        if (centermostBatch->isFrameSelected(i)) {
            auto meta = centermostBatch->frameMetadata(i);
            if (std::abs(meta.dx) < 1e-7 && std::abs(meta.dy) < 1e-7 && std::abs(meta.theta) < 1e-7) {
                zeroOffsetCount++;
            }
        }
    }
    assert(zeroOffsetCount == 1 && "Average center mode did not set exactly one reference frame offset to zero");
    workspace.unregisterElement("aligned_batch_centermost");
    std::cout << "  [align] 'average_center' reference mode test PASSED." << std::endl;

    // -----------------------------------------------------------------------
    // 14. Stack aligned frames
    // -----------------------------------------------------------------------
    std::cout << "  [stack] Stacking aligned frames..." << std::endl;
    stacker.execute(workspace, stackConfig("aligned_batch", "stacked_master", "ram"));

    assert(workspace.contains("stacked_master"));
    auto stackedVar = workspace.getElement("stacked_master");
    assert(std::holds_alternative<GrayscaleImagePtr>(stackedVar));
    auto stacked = std::get<GrayscaleImagePtr>(stackedVar);

    {
        // Sanity check: stacked master should have star signal
        float pCtr   = stacked->buffer()->pixel(53, 43);  // brightest star
        float pOther = stacked->buffer()->pixel(100, 100); // sky
        float pCorner= stacked->buffer()->pixel(0, 0);
        std::cout << "  [stack] stacked_master pixel@(53,43)=" << pCtr
                  << " pixel@(100,100)=" << pOther
                  << " pixel@(0,0)=" << pCorner << std::endl;
    }

    // -----------------------------------------------------------------------
    // 15. Run StarFinder on the stacked master and verify we recover 5 stars
    // -----------------------------------------------------------------------
    std::cout << "  [star_find] Running StarFinder on stacked master..." << std::endl;
    std::vector<Star> foundStars = StarFinder::findStars(
        stacked,
        /*maxStars=*/20,
        /*snrMin=*/3.0,
        /*method=*/"adaptive",
        /*patchRadius=*/12,
        /*minFwhm=*/1.5,
        /*maxEccentricity=*/0.90
    );

    std::cout << "  [star_find] Found " << foundStars.size() << " stars in stacked master." << std::endl;
    for (auto& s : foundStars) {
        std::cout << "    star at (" << s.x << ", " << s.y
                  << ")  peak=" << s.peak
                  << "  fwhm=" << s.fwhm << std::endl;
    }

    assert(foundStars.size() >= 8 && "StarFinder failed to recover at least 8 stars in stacked master");

    // Each found star should be near one of the true reference-frame positions
    // (which is where they land after alignment to frame 0).
    // Use a 10-pixel match radius to allow for sub-pixel shift residuals
    // and the PSF broadening from stacking NaN-bordered frames.
    for (auto& s : trueCatalogue) {
        bool matched = false;
        for (auto& fs : foundStars) {
            if (std::hypot(fs.x - s.x, fs.y - s.y) < 5.0) {
                matched = true;
                break;
            }
        }
        assert(matched && "A true catalogue star is missing from the stacked master");
    }
    std::cout << "  [star_find] Catalogue cross-match complete." << std::endl;

    // Cleanup
    TempDirectory::cleanup();

    std::cout << "[+] Light Frame Pipeline Test PASSED." << std::endl << std::endl;
}


void testMutualStackAlignment() {
    std::cout << "Running Preprocessing Pipeline Mutual Alignment Test..." << std::endl;

    std::string tempDir = TempDirectory::createTempDir("mutual_align_test");
    assert(!tempDir.empty() && "Failed to create temp directory");

    std::string lightHa = tempDir + "/light_Ha_001.fits";
    std::string lightOiii = tempDir + "/light_Oiii_001.fits";

    createDummyFitsWithHeader(lightHa, "LIGHT", 10.0, "Ha", true);
    createDummyFitsWithHeader(lightOiii, "LIGHT", 10.0, "OIII", true);

    WorkspaceRegistry workspace;

    // Load light batches manually into workspace
    FitsIO fits;
    auto batchHa = std::make_shared<ImageBatch>(
        1,
        [lightHa](int) { FitsIO f; return f.readImage(lightHa); },
        std::vector<std::string>{"light_Ha_001"},
        std::vector<std::string>{lightHa}
    );
    batchHa->setFrameSelected(0, true);
    // Add dummy metadata so we skip calibration/registration step 1
    FrameMetadata metaHa;
    metaHa.registered = true;
    metaHa.dx = 0.0; metaHa.dy = 0.0; metaHa.theta = 0.0;
    metaHa.snr = 20.0;
    batchHa->setFrameMetadata(0, metaHa);
    workspace.registerElement("preprocessed_lights_Ha", batchHa);

    auto batchOiii = std::make_shared<ImageBatch>(
        1,
        [lightOiii](int) { FitsIO f; return f.readImage(lightOiii); },
        std::vector<std::string>{"light_Oiii_001"},
        std::vector<std::string>{lightOiii}
    );
    batchOiii->setFrameSelected(0, true);
    FrameMetadata metaOiii;
    metaOiii.registered = true;
    metaOiii.dx = 0.0; metaOiii.dy = 0.0; metaOiii.theta = 0.0;
    metaOiii.snr = 15.0; // slightly lower SNR so Ha is chosen as global reference
    batchOiii->setFrameMetadata(0, metaOiii);
    workspace.registerElement("preprocessed_lights_OIII", batchOiii);

    // Run stage 2 with align_mutually = true
    PreprocessingPipeline pipeline;
    std::map<std::string, std::string> configAlign = {
        {"stage", "align_stack"},
        {"registered_light_batch_name", "preprocessed_lights_Ha;preprocessed_lights_OIII"},
        {"drizzle_scale", "1.0"},
        {"align_ref_mode", "average_center"},
        {"align_mutually", "true"},
        {"keep_intermediate", "false"},
        {"out_dir", tempDir}
    };

    pipeline.execute(workspace, configAlign);

    assert(workspace.contains("preprocessed_lights_Ha_stacked"));
    assert(workspace.contains("preprocessed_lights_OIII_stacked"));

    // Run stage 2 with align_mutually = false
    workspace.unregisterElement("preprocessed_lights_Ha_stacked");
    workspace.unregisterElement("preprocessed_lights_OIII_stacked");
    workspace.registerElement("preprocessed_lights_Ha", batchHa);
    workspace.registerElement("preprocessed_lights_OIII", batchOiii);

    configAlign["align_mutually"] = "false";
    pipeline.execute(workspace, configAlign);

    assert(workspace.contains("preprocessed_lights_Ha_stacked"));
    assert(workspace.contains("preprocessed_lights_OIII_stacked"));

    std::cout << "[+] Preprocessing Pipeline Mutual Alignment Test PASSED." << std::endl << std::endl;
    QDir(QString::fromStdString(tempDir)).removeRecursively();
}


void testDrizzleReadWrite() {
    std::cout << "Running Drizzle Read/Write Test..." << std::endl;
    std::string tempDir = TempDirectory::createTempDir("drizzle_test");
    std::string fitsGray = tempDir + "/drizzle_gray.fits";
    std::string fitsRgb = tempDir + "/drizzle_rgb.fits";

    // 1. Grayscale Drizzle Test
    auto dataG = std::make_shared<GrayscaleImage>(10, 10);
    auto weightG = std::make_shared<GrayscaleImage>(10, 10);
    for (int i = 0; i < 100; ++i) {
        dataG->buffer()->data()[i] = 0.5f + 0.001f * i;
        weightG->buffer()->data()[i] = 1.0f;
    }

    FitsIO fits;
    bool writeGSuccess = fits.writeDrizzleImage(fitsGray, dataG, weightG);
    assert(writeGSuccess && "Failed to write grayscale drizzle image");

    ImageVariant readG = fits.readImage(fitsGray);
    assert(std::holds_alternative<GrayscaleImagePtr>(readG) && "Expected GrayscaleImage from grayscale drizzle FITS");
    auto readGPtr = std::get<GrayscaleImagePtr>(readG);
    assert(readGPtr->width() == 10 && readGPtr->height() == 10);
    for (int i = 0; i < 100; ++i) {
        assert(approxEqual(readGPtr->buffer()->data()[i], 0.5f + 0.001f * i, 1e-4));
    }

    // 2. RGB Drizzle Test
    auto rData = std::make_shared<GrayscaleImage>(10, 10);
    auto rWeight = std::make_shared<GrayscaleImage>(10, 10);
    auto gData = std::make_shared<GrayscaleImage>(10, 10);
    auto gWeight = std::make_shared<GrayscaleImage>(10, 10);
    auto bData = std::make_shared<GrayscaleImage>(10, 10);
    auto bWeight = std::make_shared<GrayscaleImage>(10, 10);

    for (int i = 0; i < 100; ++i) {
        rData->buffer()->data()[i] = 0.1f + 0.001f * i;
        gData->buffer()->data()[i] = 0.2f + 0.001f * i;
        bData->buffer()->data()[i] = 0.3f + 0.001f * i;
        rWeight->buffer()->data()[i] = 1.0f;
        gWeight->buffer()->data()[i] = 1.0f;
        bWeight->buffer()->data()[i] = 1.0f;
    }

    bool writeRGBSuccess = fits.writeDrizzleRGBImage(fitsRgb, rData, rWeight, gData, gWeight, bData, bWeight);
    assert(writeRGBSuccess && "Failed to write RGB drizzle image");

    ImageVariant readRGB = fits.readImage(fitsRgb);
    assert(std::holds_alternative<RGBImagePtr>(readRGB) && "Expected RGBImage from RGB drizzle FITS");
    auto readRGBPtr = std::get<RGBImagePtr>(readRGB);
    assert(readRGBPtr->width() == 10 && readRGBPtr->height() == 10);
    for (int i = 0; i < 100; ++i) {
        assert(approxEqual(readRGBPtr->r()->buffer()->data()[i], 0.1f + 0.001f * i, 1e-4));
        assert(approxEqual(readRGBPtr->g()->buffer()->data()[i], 0.2f + 0.001f * i, 1e-4));
        assert(approxEqual(readRGBPtr->b()->buffer()->data()[i], 0.3f + 0.001f * i, 1e-4));
    }

    std::cout << "[+] Drizzle Read/Write Test PASSED." << std::endl << std::endl;
    QDir(QString::fromStdString(tempDir)).removeRecursively();
}

void testCFASparseDrizzleWarping() {
    std::cout << "Running CFA Sparse Drizzle Warping & Stats Test..." << std::endl;
    const int w = 32, h = 32;
    const std::vector<std::string> patterns = {"RGGB", "BGGR", "GBRG", "GRBG"};

    auto makeCfaImage = [&](const std::string& pat, float rVal, float gVal, float bVal) {
        auto img = std::make_shared<GrayscaleImage>(w, h);
        float* d = img->buffer()->data();
        int chanMap[2][2] = {{0, 1}, {1, 2}};
        if (pat == "BGGR") { chanMap[0][0] = 2; chanMap[0][1] = 1; chanMap[1][0] = 1; chanMap[1][1] = 0; }
        else if (pat == "GBRG") { chanMap[0][0] = 1; chanMap[0][1] = 2; chanMap[1][0] = 0; chanMap[1][1] = 1; }
        else if (pat == "GRBG") { chanMap[0][0] = 1; chanMap[0][1] = 0; chanMap[1][0] = 2; chanMap[1][1] = 1; }
        const float vals[3] = {rVal, gVal, bVal};
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                d[y * w + x] = vals[chanMap[y & 1][x & 1]];
            }
        }
        return img;
    };

    for (const auto& pat : patterns) {
        auto cfa = makeCfaImage(pat, 0.8f, 0.4f, 0.2f);

        // 1. Fast bilinear G extraction should yield uniform 0.4 with no R/B contamination
        auto gOnly = Warping::extractCFAGreenChannel(cfa, pat);
        assert(gOnly && gOnly->width() == w && gOnly->height() == h);
        const float* gPtr = gOnly->buffer()->data();
        for (int i = 0; i < w * h; ++i) {
            assert(approxEqual(gPtr[i], 0.4f, 1e-5) && "extractCFAGreenChannel contaminated by R/B");
        }

        // 2. CFA sparse drizzle with identity transform and dropShrink=0.7
        //    preserves exact channel separation and leaves true zero-weight sparse holes
        const std::array<double, 6> identity = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
        auto res = Warping::warpDrizzleCFA(cfa, identity, pat, 1.0, 0.7);
        assert(res.rData && res.rWeight && res.gData && res.gWeight && res.bData && res.bWeight);

        int rHit = 0, gHit = 0, bHit = 0;
        const float* rd = res.rData->buffer()->data();
        const float* rw = res.rWeight->buffer()->data();
        const float* gd = res.gData->buffer()->data();
        const float* gw = res.gWeight->buffer()->data();
        const float* bd = res.bData->buffer()->data();
        const float* bw = res.bWeight->buffer()->data();
        for (int i = 0; i < w * h; ++i) {
            if (rw[i] > 0.0f) { assert(approxEqual(rd[i] / rw[i], 0.8f, 1e-4)); ++rHit; }
            if (gw[i] > 0.0f) { assert(approxEqual(gd[i] / gw[i], 0.4f, 1e-4)); ++gHit; }
            if (bw[i] > 0.0f) { assert(approxEqual(bd[i] / bw[i], 0.2f, 1e-4)); ++bHit; }
        }
        assert(rHit == (w * h) / 4 && bHit == (w * h) / 4 && gHit == (w * h) / 2);
    }

    // 3. Verify drizzled FITS readImage divides by weight, sets zero-weight to NaN, and stats recover exact medians
    std::string tempDir = TempDirectory::createTempDir("cfa_drizzle_rw");
    std::string fitsPath = tempDir + "/cfa_sparse.fits";
    auto cfa = makeCfaImage("RGGB", 0.8f, 0.4f, 0.2f);
    const std::array<double, 6> identity = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    auto res = Warping::warpDrizzleCFA(cfa, identity, "RGGB", 1.0, 0.7);
    FitsIO fits;
    assert(fits.writeDrizzleRGBImage(fitsPath, res.rData, res.rWeight, res.gData, res.gWeight, res.bData, res.bWeight));

    ImageVariant loaded = fits.readImage(fitsPath);
    assert(std::holds_alternative<RGBImagePtr>(loaded));
    auto rgb = std::get<RGBImagePtr>(loaded);

    int nanCountR = 0;
    for (int i = 0; i < w * h; ++i) {
        if (std::isnan(rgb->r()->buffer()->data()[i])) ++nanCountR;
    }
    assert(nanCountR > 0 && "Zero-weight sparse drizzled pixels must read back as NaN");

    double medR = 0, snR = 0, medG = 0, snG = 0, medB = 0, snB = 0;
    MathUtils::estimateImageStats(rgb->r()->buffer()->data(), w * h, medR, snR, 500);
    MathUtils::estimateImageStats(rgb->g()->buffer()->data(), w * h, medG, snG, 500);
    MathUtils::estimateImageStats(rgb->b()->buffer()->data(), w * h, medB, snB, 500);
    assert(approxEqual(medR, 0.8, 1e-3) && "Sparse R median mismatch");
    assert(approxEqual(medG, 0.4, 1e-3) && "Sparse G median mismatch");
    assert(approxEqual(medB, 0.2, 1e-3) && "Sparse B median mismatch");

    QDir(QString::fromStdString(tempDir)).removeRecursively();
    std::cout << "[+] CFA Sparse Drizzle Warping & Stats Test PASSED." << std::endl << std::endl;
}

void testWarpingKernelsAndImageOperations() {
    std::cout << "Running Warping Kernels & Image Operations Test..." << std::endl;

    // 1. Warping::warpGrayscale & warpRGB across all interpolation kernels
    const int W = 40, H = 40;
    auto src = std::make_shared<GrayscaleImage>(W, H);
    float* sd = src->buffer()->data();
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            sd[y * W + x] = 0.2f + 0.01f * x + 0.005f * y;
        }
    }
    // Pure translation: target(x,y) maps to source(x-3, y-2) => forward tx=3, ty=2
    std::array<double, 6> shiftT = {1.0, 0.0, 3.0, 0.0, 1.0, 2.0};
    for (const char* interpStr : {"bilinear", "bicubic", "lanczos3", "lanczos4"}) {
        auto warped = Warping::warpGrayscale(src, shiftT, 1.0, interpStr);
        assert(warped->width() == W && warped->height() == H);
        // Out-of-bounds corner (0, 0) must be NaN
        assert(std::isnan(warped->buffer()->pixel(0, 0)));
        // Interior pixel (20, 20) should equal src(17, 18) = 0.2 + 0.17 + 0.09 = 0.46
        assert(approxEqual(warped->buffer()->pixel(20, 20), 0.46, 0.01));
    }

    auto srcRgb = std::make_shared<RGBImage>(W, H);
    std::fill_n(srcRgb->r()->buffer()->data(), W * H, 0.7f);
    std::fill_n(srcRgb->g()->buffer()->data(), W * H, 0.4f);
    std::fill_n(srcRgb->b()->buffer()->data(), W * H, 0.1f);
    auto warpedRgb = Warping::warpRGB(srcRgb, shiftT, 1.0, "lanczos3");
    assert(std::isnan(warpedRgb->r()->buffer()->pixel(0, 0)));
    assert(approxEqual(warpedRgb->r()->buffer()->pixel(20, 20), 0.7, 0.01));
    assert(approxEqual(warpedRgb->b()->buffer()->pixel(20, 20), 0.1, 0.01));

    // 2. Warping::warpDrizzleGrayscale (2x upscale, dropShrink=0.8)
    auto [drzData, drzWeight] = Warping::warpDrizzleGrayscale(src, {1.0, 0.0, 0.0, 0.0, 1.0, 0.0}, 2.0, 0.8);
    assert(drzData->width() == W * 2 && drzData->height() == H * 2);
    assert(drzWeight->width() == W * 2 && drzWeight->height() == H * 2);
    float wCenter = drzWeight->buffer()->pixel(40, 40);
    assert(wCenter > 0.0f);
    float vCenter = drzData->buffer()->pixel(40, 40) / wCenter;
    assert(approxEqual(vCenter, src->buffer()->pixel(20, 20), 0.05));

    // 3. ImageOperations: flipVertical, mirrorHorizontal, rotate180, rotate90CW/CCW, crop
    auto opImg = std::make_shared<GrayscaleImage>(4, 2);
    // Row 0: [1, 2, 3, 4], Row 1: [5, 6, 7, 8]
    for (int i = 0; i < 8; ++i) opImg->buffer()->data()[i] = static_cast<float>(i + 1);

    ImageVariant v = ImageOperations::cloneImage(opImg);
    ImageOperations::mirrorHorizontal(v);
    auto mImg = std::get<GrayscaleImagePtr>(v);
    assert(mImg->buffer()->pixel(0, 0) == 4.0f && mImg->buffer()->pixel(3, 0) == 1.0f);
    assert(mImg->buffer()->pixel(0, 1) == 8.0f && mImg->buffer()->pixel(3, 1) == 5.0f);

    ImageVariant vFlip = ImageOperations::cloneImage(opImg);
    ImageOperations::flipVertical(vFlip);
    auto fImg = std::get<GrayscaleImagePtr>(vFlip);
    assert(fImg->buffer()->pixel(0, 0) == 5.0f && fImg->buffer()->pixel(0, 1) == 1.0f);

    ImageVariant v180 = ImageOperations::cloneImage(opImg);
    ImageOperations::rotate180(v180);
    auto r180 = std::get<GrayscaleImagePtr>(v180);
    assert(r180->buffer()->pixel(0, 0) == 8.0f && r180->buffer()->pixel(3, 1) == 1.0f);

    auto cw = std::get<GrayscaleImagePtr>(ImageOperations::rotate90CW(ImageVariant{opImg}));
    assert(cw->width() == 2 && cw->height() == 4);
    auto backFromCw = std::get<GrayscaleImagePtr>(ImageOperations::rotate90CCW(ImageVariant{cw}));
    assert(backFromCw->width() == 4 && backFromCw->height() == 2);
    for (int i = 0; i < 8; ++i) assert(backFromCw->buffer()->data()[i] == opImg->buffer()->data()[i]);

    auto cropped = std::get<GrayscaleImagePtr>(ImageOperations::crop(ImageVariant{opImg}, QRect(1, 0, 2, 2)));
    assert(cropped->width() == 2 && cropped->height() == 2);
    assert(cropped->buffer()->pixel(0, 0) == 2.0f && cropped->buffer()->pixel(1, 1) == 7.0f);

    std::cout << "[+] Warping Kernels & Image Operations Test PASSED." << std::endl << std::endl;
}

void testFindCentermostMeridianFlip() {
    std::cout << "[*] Testing Find Centermost Frame with 180-deg Meridian Flip..." << std::endl;

    const int W = 6000;
    const int H = 4000;
    const double cx = 0.5 * (W - 1);
    const double cy = 0.5 * (H - 1);

    // 5 frames: 2 pre-flip (theta=0), 3 post-flip (theta=pi).
    // Frame 2 is truly at the center of the dither cloud (center offset = (0, 0)),
    // while frame 0 and frame 4 are extreme outliers.
    // Under the old (dx, dy)-only average, a 180-deg flip has tx ≈ W, ty ≈ H, which
    // pulled the mean to ~(W/2, H/2) and selected an extreme edge frame instead of frame 2.
    struct Spec { double ditherX; double ditherY; double theta; };
    std::vector<Spec> specs = {
        { -30.0, -25.0, 0.0  }, // 0: pre-flip corner outlier
        { +28.0, +24.0, 0.0  }, // 1: pre-flip corner outlier (closest to (W/2,H/2) in raw tx/ty!)
        {   0.0,   0.0, M_PI }, // 2: post-flip, exact geometric center of dither cloud
        { -25.0, +20.0, M_PI }, // 3: post-flip corner outlier
        { +27.0, -19.0, M_PI }, // 4: post-flip corner outlier
    };

    auto batch = std::make_shared<ImageBatch>(
        static_cast<int>(specs.size()),
        [](int) -> ImageVariant { return std::make_shared<GrayscaleImage>(8, 8); }
    );

    for (size_t i = 0; i < specs.size(); ++i) {
        const double ct = std::cos(specs[i].theta);
        const double st = std::sin(specs[i].theta);
        // Transform mapping (cx, cy) -> (cx + ditherX, cy + ditherY) with rotation theta
        const double tx = (cx + specs[i].ditherX) - (ct * cx - st * cy);
        const double ty = (cy + specs[i].ditherY) - (st * cx + ct * cy);

        FrameMetadata meta;
        meta.registered = true;
        meta.dx = tx;
        meta.dy = ty;
        meta.theta = specs[i].theta;
        meta.transform = { ct, -st, tx, st, ct, ty };
        meta.sourceWidth = W;
        meta.sourceHeight = H;
        batch->setFrameMetadata(static_cast<int>(i), meta);
    }

    int chosen = AlignAlgorithm::findCentermostFrame(batch);
    assert(chosen == 2 && "Find Centermost must pick the geometric center frame across a 180-deg meridian flip");

    // Verify center-oriented dx/dy metrics via ImageBatch::frameMetricValue
    for (size_t i = 0; i < specs.size(); ++i) {
        double mDx = 0.0, mDy = 0.0;
        assert(batch->frameMetricValue(static_cast<int>(i), "dx", mDx));
        assert(batch->frameMetricValue(static_cast<int>(i), "dy", mDy));
        assert(approxEqual(mDx, specs[i].ditherX, 1e-6) && "Center-oriented dx must match true dither even across 180-deg flip");
        assert(approxEqual(mDy, specs[i].ditherY, 1e-6) && "Center-oriented dy must match true dither even across 180-deg flip");
    }

    std::cout << "[+] Find Centermost Frame with 180-deg Meridian Flip Test PASSED." << std::endl << std::endl;
}

void testDrizzlePixelCenterAndAffineMath() {
    std::cout << "[*] Testing Drizzle Pixel-Center Alignment & Centered Affine Fit..." << std::endl;

    // 1. Identity 1x drizzle (dropShrink=1.0 and 0.7): impulse at (10, 12) must land
    //    100% in output pixel (10, 12) with zero half-pixel shift or 2x2 blur.
    const int W = 24, H = 24;
    auto impulse = std::make_shared<GrayscaleImage>(W, H);
    std::fill_n(impulse->buffer()->data(), W * H, 0.0f);
    impulse->buffer()->setPixel(10, 12, 1.0f);
    const std::array<double, 6> identity = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};

    for (double drop : {1.0, 0.7}) {
        auto [dImg, wImg] = Warping::warpDrizzleGrayscale(impulse, identity, 1.0, drop);
        assert(wImg->buffer()->pixel(10, 12) > 0.0f);
        float centerVal = dImg->buffer()->pixel(10, 12) / wImg->buffer()->pixel(10, 12);
        assert(approxEqual(centerVal, 1.0, 1e-5) && "Identity drizzle shifted or blurred impulse pixel");
        assert(approxEqual(dImg->buffer()->pixel(9, 12), 0.0, 1e-6) && "Identity drizzle leaked into x-1");
        assert(approxEqual(dImg->buffer()->pixel(10, 11), 0.0, 1e-6) && "Identity drizzle leaked into y-1");
    }

    // 2. Identity 2x drizzle (dropShrink=1.0): full boundary coverage from 0 to 2*W-1
    auto flat = std::make_shared<GrayscaleImage>(W, H);
    std::fill_n(flat->buffer()->data(), W * H, 0.5f);
    auto [d2, w2] = Warping::warpDrizzleGrayscale(flat, identity, 2.0, 1.0);
    assert(approxEqual(w2->buffer()->pixel(0, 0), 1.0, 1e-5) && "2x drizzle lost left/top border weight");
    assert(approxEqual(w2->buffer()->pixel(2 * W - 1, 2 * H - 1), 1.0, 1e-5) && "2x drizzle lost right/bottom border weight");

    // 3. Identity 1x CFA sparse drizzle: R at (10,12) lands solely at output (10,12)
    auto cfaRes = Warping::warpDrizzleCFA(impulse, identity, "RGGB", 1.0, 1.0);
    assert(approxEqual(cfaRes.rWeight->buffer()->pixel(10, 12), 1.0, 1e-5));
    assert(approxEqual(cfaRes.rData->buffer()->pixel(10, 12), 1.0, 1e-5));
    assert(approxEqual(cfaRes.rData->buffer()->pixel(9, 12), 0.0, 1e-6));

    // 4. Centered 6-DOF affine fit on large sensor coordinates (6000x4000) with scale & shear
    std::vector<Star> refStars, tgtStars;
    const std::array<double, 6> trueAffine = {1.0015, -0.0020, 12.34, 0.0018, 0.9992, -8.76};
    for (int gy = 0; gy < 5; ++gy) {
        for (int gx = 0; gx < 5; ++gx) {
            double tx = 500.0 + gx * 1200.0 + (gy % 2) * 137.0;
            double ty = 400.0 + gy * 800.0  + (gx % 3) * 91.0;
            double rx = trueAffine[0] * tx + trueAffine[1] * ty + trueAffine[2];
            double ry = trueAffine[3] * tx + trueAffine[4] * ty + trueAffine[5];
            Star rs; rs.x = rx; rs.y = ry; rs.peak = 1.0; rs.snr = 100.0 - gx - gy;
            Star ts; ts.x = tx; ts.y = ty; ts.peak = 1.0; ts.snr = 100.0 - gx - gy;
            refStars.push_back(rs);
            tgtStars.push_back(ts);
        }
    }
    auto affRes = ConstellationMatcher::match(refStars, tgtStars, 7, 2.0, true, 100);
    assert(affRes.success && "Affine constellation match failed on large-sensor synthetic field");
    for (int k = 0; k < 6; ++k) {
        assert(approxEqual(affRes.transform[k], trueAffine[k], 1e-4) && "Centered affine solver failed to recover exact transform");
    }

    std::cout << "[+] Drizzle Pixel-Center Alignment & Centered Affine Fit Test PASSED." << std::endl << std::endl;
}

// ============================================================================
// Batch Selection Inheritance & Stacking Regression Test
// ============================================================================
void testBatchSelectionExcludesUnprocessedFrames() {
    std::cout << "[*] Testing Batch Selection Excludes Unprocessed Frames..." << std::endl;

    const int W = 32, H = 32;
    auto makeFrame = [&](float val) -> GrayscaleImagePtr {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* p = img->buffer()->data();
        for (int i = 0; i < W * H; ++i) p[i] = val;
        return img;
    };

    // Frame 0: selected & registered (val 0.2)
    // Frame 1: manually unselected (non-existent path / throwing loader)
    // Frame 2: selected & registered (val 0.4)
    // Frame 3: selected but NOT registered (must be excluded by AlignAlgorithm)
    // Frame 4: excluded by metric filter (fwhm=9.0 > max 4.0)
    std::vector<GrayscaleImagePtr> imgs = {
        makeFrame(0.2f), nullptr, makeFrame(0.4f), makeFrame(0.9f), nullptr
    };
    std::vector<std::string> names = {"f0", "f1_bad", "f2", "f3_unreg", "f4_metric_bad"};
    std::vector<std::string> paths = {"", "/nonexistent/f1_bad.fits", "", "", "/nonexistent/f4_metric_bad.fits"};

    auto batch = std::make_shared<ImageBatch>(
        5,
        [imgs](int idx) -> ImageVariant {
            if (!imgs[idx]) {
                throw std::runtime_error("Unselected frame loader should never be invoked!");
            }
            return imgs[idx];
        },
        names,
        paths
    );

    batch->setFrameManuallySelected(1, false);

    FrameMetadata m0; m0.registered = true;  m0.fwhm = 2.0; m0.snr = 10.0; batch->setFrameMetadata(0, m0);
    FrameMetadata m1; m1.registered = false; m1.fwhm = 2.0; m1.snr = 10.0; batch->setFrameMetadata(1, m1);
    FrameMetadata m2; m2.registered = true;  m2.fwhm = 2.5; m2.snr = 12.0; batch->setFrameMetadata(2, m2);
    FrameMetadata m3; m3.registered = false; m3.fwhm = 2.2; m3.snr = 11.0; batch->setFrameMetadata(3, m3);
    FrameMetadata m4; m4.registered = true;  m4.fwhm = 9.0; m4.snr = 10.0; batch->setFrameMetadata(4, m4);
    batch->setMetricFilter("fwhm", 0.0, 4.0);

    WorkspaceRegistry ws;
    ws.registerElement("raw_batch", batch);

    // 1. CalibrationAlgorithm must only process and emit the 3 selected frames (0, 2, 3)
    CalibrationAlgorithm calib;
    calib.execute(ws, {
        {"input_name", "raw_batch"},
        {"output_name", "calib_batch"},
        {"master_bias", ""},
        {"master_dark", ""},
        {"master_flat", ""},
        {"visible", "false"}
    });
    auto calibBatch = std::get<ImageBatchPtr>(ws.getElement("calib_batch"));
    assert(calibBatch->count() == 3 && "Calibration output batch must exclude unselected frames");
    for (int i = 0; i < calibBatch->count(); ++i) {
        assert(calibBatch->isFrameSelected(i));
        assert(calibBatch->frameName(i).find("_unselected") == std::string::npos);
    }

    // 2. DebayerAlgorithm must only process and emit the 3 selected frames
    DebayerAlgorithm debayer;
    debayer.execute(ws, {
        {"input_name", "raw_batch"},
        {"output_name", "debayer_batch"},
        {"pattern", "RGGB"},
        {"method", "bilinear"},
        {"green_equalize", "false"},
        {"visible", "false"}
    });
    auto debayerBatch = std::get<ImageBatchPtr>(ws.getElement("debayer_batch"));
    assert(debayerBatch->count() == 3 && "Debayer output batch must exclude unselected frames");
    for (int i = 0; i < debayerBatch->count(); ++i) {
        assert(debayerBatch->isFrameSelected(i));
    }

    // 3. BackgroundExtractionAlgorithm must only process and emit the 3 selected frames
    BackgroundExtractionAlgorithm bge;
    bge.execute(ws, {
        {"input_name", "raw_batch"},
        {"output_name", "bge_batch"},
        {"order", "1"},
        {"grid_size", "4"},
        {"huber_delta", "1.5"},
        {"normalize", "true"},
        {"visible", "false"}
    });
    auto bgeBatch = std::get<ImageBatchPtr>(ws.getElement("bge_batch"));
    assert(bgeBatch->count() == 3 && "BGE output batch must exclude unselected frames");
    for (int i = 0; i < bgeBatch->count(); ++i) {
        assert(bgeBatch->isFrameSelected(i));
        assert(bgeBatch->frameName(i).find("_unselected") == std::string::npos);
    }

    // 4. AlignAlgorithm (drizzle) must exclude BOTH unselected (1, 4) AND selected-unregistered (3)
    AlignAlgorithm aligner;
    aligner.execute(ws, {
        {"input_name", "raw_batch"},
        {"output_name", "aligned_batch"},
        {"drizzle_scale", "1.0"},
        {"interpolation_method", "drizzle"},
        {"reference_mode", "registration"},
        {"threads", "2"},
        {"evict_cache", "true"},
        {"visible", "false"}
    });
    auto alignedBatch = std::get<ImageBatchPtr>(ws.getElement("aligned_batch"));
    assert(alignedBatch->count() == 2 && "Align output batch must exclude unselected and unregistered frames");
    for (int i = 0; i < alignedBatch->count(); ++i) {
        assert(alignedBatch->isFrameSelected(i));
        assert(alignedBatch->frameName(i).find("_unselected") == std::string::npos);
        assert(alignedBatch->frameName(i).find("_unregistered") == std::string::npos);
        assert(QFileInfo::exists(QString::fromStdString(alignedBatch->frameFilepath(i))));
    }

    // 5. StackingAlgorithm (chunked) on aligned_batch must stack only the 2 aligned frames -> mean 0.3
    StackingAlgorithm stacker;
    stacker.execute(ws, {
        {"input_name", "aligned_batch"},
        {"output_name", "stacked_aligned"},
        {"method", "average"},
        {"rejection", "none"},
        {"sigma_low", "3.0"},
        {"sigma_high", "3.0"},
        {"quantile_low", "0.2"},
        {"quantile_high", "0.2"},
        {"stacking_mode", "chunked"},
        {"threads", "2"},
        {"visible", "false"}
    });
    auto stackedAligned = std::get<GrayscaleImagePtr>(ws.getElement("stacked_aligned"));
    assert(approxEqual(stackedAligned->buffer()->pixel(16, 16), 0.3f, 1e-3f) &&
           "Stacked aligned master should average only the 2 aligned frames (0.2 and 0.4 -> 0.3)");

    // 6. StackingAlgorithm directly on raw_batch (with throwing unselected frames 1 & 4)
    //    must ignore unselected frames and average only selected frames 0, 2, 3 -> (0.2+0.4+0.9)/3 = 0.5
    stacker.execute(ws, {
        {"input_name", "raw_batch"},
        {"output_name", "stacked_raw"},
        {"method", "average"},
        {"rejection", "none"},
        {"sigma_low", "3.0"},
        {"sigma_high", "3.0"},
        {"quantile_low", "0.2"},
        {"quantile_high", "0.2"},
        {"stacking_mode", "chunked"},
        {"threads", "2"},
        {"visible", "false"}
    });
    auto stackedRaw = std::get<GrayscaleImagePtr>(ws.getElement("stacked_raw"));
    assert(approxEqual(stackedRaw->buffer()->pixel(16, 16), 0.5f, 1e-3f) &&
           "Stacking must ignore unselected and metric-filtered frames");

    std::cout << "[+] Batch Selection Excludes Unprocessed Frames Test PASSED." << std::endl << std::endl;
}


// ============================================================================
// Postprocessing Frame Alignment (WCS + SIP Reprojection & Constellation Match)
// ============================================================================
void testFrameAlignment() {
    std::cout << "[*] Testing Postprocessing Frame Alignment (WCS + Constellation)..." << std::endl;

    auto makeWcsMeta = [](double raDeg, double decDeg, double crpix1, double crpix2,
                          double scaleArcsec, double rotDeg, bool withSip) {
        ImageMetadata meta;
        meta.wcsSolved = true;
        meta.wcsRaCenter = raDeg;
        meta.wcsDecCenter = decDeg;
        meta.wcsPixelScale = scaleArcsec;
        meta.wcsRotation = rotDeg;

        const double scaleDeg = scaleArcsec / 3600.0;
        const double rad = rotDeg * M_PI / 180.0;
        const double cosT = std::cos(rad);
        const double sinT = std::sin(rad);
        const double cd11 = -scaleDeg * cosT;
        const double cd12 =  scaleDeg * sinT;
        const double cd21 =  scaleDeg * sinT;
        const double cd22 =  scaleDeg * cosT;

        meta.fitsKeywords["CTYPE1"] = withSip ? "RA---TAN-SIP" : "RA---TAN";
        meta.fitsKeywords["CTYPE2"] = withSip ? "DEC--TAN-SIP" : "DEC--TAN";
        meta.fitsKeywords["CRVAL1"] = std::to_string(raDeg);
        meta.fitsKeywords["CRVAL2"] = std::to_string(decDeg);
        meta.fitsKeywords["CRPIX1"] = std::to_string(crpix1);
        meta.fitsKeywords["CRPIX2"] = std::to_string(crpix2);
        meta.fitsKeywords["CD1_1"]  = std::to_string(cd11);
        meta.fitsKeywords["CD1_2"]  = std::to_string(cd12);
        meta.fitsKeywords["CD2_1"]  = std::to_string(cd21);
        meta.fitsKeywords["CD2_2"]  = std::to_string(cd22);
        if (withSip) {
            meta.fitsKeywords["A_ORDER"] = "2";
            meta.fitsKeywords["B_ORDER"] = "2";
            meta.fitsKeywords["A_2_0"]   = "1.5e-5";
            meta.fitsKeywords["A_1_1"]   = "-1.0e-5";
            meta.fitsKeywords["B_0_2"]   = "-1.2e-5";
            meta.fitsKeywords["B_1_1"]   = "0.8e-5";
        }
        return meta;
    };

    auto renderStars = [](int w, int h, const std::vector<std::tuple<double, double, double>>& stars) {
        auto img = std::make_shared<GrayscaleImage>(w, h);
        float* d = img->buffer()->data();
        std::fill_n(d, w * h, 0.05f);
        const double sigma = 1.6;
        const double inv2s2 = 1.0 / (2.0 * sigma * sigma);
        for (const auto& [sx, sy, amp] : stars) {
            int x0 = std::max(0, static_cast<int>(std::floor(sx - 8.0)));
            int x1 = std::min(w - 1, static_cast<int>(std::ceil(sx + 8.0)));
            int y0 = std::max(0, static_cast<int>(std::floor(sy - 8.0)));
            int y1 = std::min(h - 1, static_cast<int>(std::ceil(sy + 8.0)));
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    double dx = x - sx;
                    double dy = y - sy;
                    d[y * w + x] += static_cast<float>(amp * std::exp(-(dx * dx + dy * dy) * inv2s2));
                }
            }
        }
        return img;
    };

    // 1. WCS + SIP Reprojection across different dimensions, scale (1.4x), rotation (28 deg), and center
    const int refW = 240, refH = 190;
    const int tgtW = 300, tgtH = 240;
    ImageMetadata refMeta = makeWcsMeta(83.822, -5.391, 120.5, 95.5, 4.0, 0.0, false);
    ImageMetadata tgtMeta = makeWcsMeta(83.835, -5.382, 150.5, 120.5, 2.8, 28.0, true);

    FrameAlignmentAlgorithm::WcsModel refWcs, tgtWcs;
    assert(FrameAlignmentAlgorithm::WcsModel::fromMetadata(refMeta, refW, refH, refWcs));
    assert(FrameAlignmentAlgorithm::WcsModel::fromMetadata(tgtMeta, tgtW, tgtH, tgtWcs));

    // Verify WcsModel round-trip accuracy with SIP distortion (< 1e-6 px)
    {
        double ra = 0, dec = 0, px2 = 0, py2 = 0;
        assert(tgtWcs.pixelToSky(210.25, 175.75, ra, dec));
        assert(tgtWcs.skyToPixel(ra, dec, px2, py2));
        assert(approxEqual(px2, 210.25, 1e-6) && approxEqual(py2, 175.75, 1e-6) &&
               "WcsModel TAN-SIP forward/inverse round-trip failed");
    }

    // Generate 22 non-degenerate synthetic stars in reference pixel space, project to sky, then to target pixels
    std::mt19937 rng(42);
    std::uniform_real_distribution<double> distX(30.0, refW - 30.0);
    std::uniform_real_distribution<double> distY(25.0, refH - 25.0);
    std::uniform_real_distribution<double> distAmp(0.45, 0.95);

    std::vector<std::tuple<double, double, double>> refStarSpecs, tgtStarSpecs;
    while (refStarSpecs.size() < 22) {
        double rx = distX(rng);
        double ry = distY(rng);
        bool tooClose = false;
        for (const auto& [ox, oy, _] : refStarSpecs) {
            if (std::hypot(rx - ox, ry - oy) < 18.0) { tooClose = true; break; }
        }
        if (tooClose) continue;
        double ra = 0, dec = 0, tx = 0, ty = 0;
        if (!refWcs.pixelToSky(rx, ry, ra, dec)) continue;
        if (!tgtWcs.skyToPixel(ra, dec, tx, ty)) continue;
        if (tx < 20.0 || tx > tgtW - 20.0 || ty < 20.0 || ty > tgtH - 20.0) continue;
        double amp = distAmp(rng);
        refStarSpecs.emplace_back(rx, ry, amp);
        tgtStarSpecs.emplace_back(tx, ty, amp);
    }

    auto refImg = renderStars(refW, refH, refStarSpecs);
    refImg->setMetadata(refMeta);
    auto tgtImg = renderStars(tgtW, tgtH, tgtStarSpecs);
    tgtImg->setMetadata(tgtMeta);

    WorkspaceRegistry ws;
    ws.registerElement("ref_img", refImg);
    ws.registerElement("tgt_img", tgtImg);

    auto algo = Algorithm::createByName("FrameAlignment");
    assert(algo != nullptr && "Algorithm::createByName('FrameAlignment') returned null");
    assert(!algo->supportsMask() && "FrameAlignment should opt out of mask blending");

    // Run explicit WCS reprojection
    algo->execute(ws, {
        {"reference_name", "ref_img"},
        {"input_name", "tgt_img"},
        {"output_name", "aligned_wcs"},
        {"method", "wcs"},
        {"interpolation", "lanczos3"},
        {"fill_mode", "zero"},
        {"threads", "2"}
    });

    assert(ws.contains("aligned_wcs"));
    auto alignedWcs = std::get<GrayscaleImagePtr>(ws.getElement("aligned_wcs"));
    assert(alignedWcs->width() == refW && alignedWcs->height() == refH);
    assert(alignedWcs->metadata().wcsSolved &&
           approxEqual(alignedWcs->metadata().wcsRaCenter, refMeta.wcsRaCenter, 1e-6) &&
           "Aligned image must inherit reference WCS");

    auto foundWcsStars = StarFinder::findStars(alignedWcs, 100, 4.0, "adaptive", 8, 1.5, 0.9, 100);
    int matchedWcs = 0;
    for (const auto& [rx, ry, _] : refStarSpecs) {
        double bestErr = 1e9;
        for (const auto& s : foundWcsStars) {
            bestErr = std::min(bestErr, std::hypot(s.x - rx, s.y - ry));
        }
        if (bestErr < 0.25) ++matchedWcs;
    }
    assert(matchedWcs >= 18 && "WCS+SIP reprojection failed to align stars within 0.25 px");
    std::cout << "  [frame_align] WCS+SIP reprojection matched " << matchedWcs << "/"
              << refStarSpecs.size() << " stars within 0.25 px." << std::endl;

    // 2. Constellation Matching (unsolved, RGB target -> Mono reference, 1.35x scale, 22 deg rot, NaN fill)
    auto refUnsolved = renderStars(refW, refH, refStarSpecs);
    // Build target RGB image using a pure affine scale(1.35) + rot(22 deg) around image center + shift
    const int constTgtW = 190, constTgtH = 150;
    const double scaleTgtToRef = 1.35;
    const double rotRad = 22.0 * M_PI / 180.0;
    const double cosR = std::cos(rotRad), sinR = std::sin(rotRad);
    const double aC = scaleTgtToRef * cosR, bC = -scaleTgtToRef * sinR;
    const double cC = scaleTgtToRef * sinR, dC =  scaleTgtToRef * cosR;
    const double tgtCx = 0.5 * (constTgtW - 1), tgtCy = 0.5 * (constTgtH - 1);
    const double refCx = 0.5 * (refW - 1) + 22.0, refCy = 0.5 * (refH - 1) - 14.0;
    const std::array<double, 6> trueTgtToRef = {
        aC, bC, refCx - (aC * tgtCx + bC * tgtCy),
        cC, dC, refCy - (cC * tgtCx + dC * tgtCy)
    };
    const std::array<double, 6> trueRefToTgt = MathUtils::invertAffine(trueTgtToRef);

    std::vector<std::tuple<double, double, double>> constTgtSpecs;
    int expectedInsideTgt = 0;
    for (const auto& [rx, ry, amp] : refStarSpecs) {
        auto [tx, ty] = MathUtils::transformPoint(trueRefToTgt, rx, ry);
        constTgtSpecs.emplace_back(tx, ty, amp);
        if (tx >= 12.0 && tx <= constTgtW - 12.0 && ty >= 12.0 && ty <= constTgtH - 12.0) {
            ++expectedInsideTgt;
        }
    }
    auto tgtChR = renderStars(constTgtW, constTgtH, constTgtSpecs);
    auto tgtChG = renderStars(constTgtW, constTgtH, constTgtSpecs);
    auto tgtChB = renderStars(constTgtW, constTgtH, constTgtSpecs);
    auto tgtRgb = std::make_shared<RGBImage>(tgtChR, tgtChG, tgtChB);

    ws.registerElement("ref_unsolved", refUnsolved);
    ws.registerElement("tgt_rgb", tgtRgb);

    algo->execute(ws, {
        {"reference_name", "ref_unsolved"},
        {"input_name", "tgt_rgb"},
        {"output_name", "aligned_const_rgb"},
        {"method", "constellation"},
        {"transformation_model", "affine"},
        {"allow_scale_change", "true"},
        {"interpolation", "lanczos3"},
        {"fill_mode", "zero"},
        {"snr_min", "4.0"},
        {"max_stars", "100"},
        {"match_tolerance", "2.0"},
        {"threads", "2"}
    });

    assert(ws.contains("aligned_const_rgb"));
    auto alignedRgb = std::get<RGBImagePtr>(ws.getElement("aligned_const_rgb"));
    assert(alignedRgb->width() == refW && alignedRgb->height() == refH);
    assert(!alignedRgb->metadata().wcsSolved && "Aligned image from unsolved ref must not claim WCS solved");

    // Verify out-of-bounds fill_mode='zero' produced 0.0f in non-overlapping corners
    bool sawZeroBorder = false;
    const float* rData = alignedRgb->r()->buffer()->data();
    for (int i = 0; i < refW * refH; ++i) {
        if (rData[i] == 0.0f) { sawZeroBorder = true; break; }
    }
    assert(sawZeroBorder && "fill_mode='zero' must produce 0.0f for out-of-bounds pixels");

    auto foundConstStars = StarFinder::findStars(alignedRgb->g(), 100, 4.0, "adaptive", 8, 1.5, 0.9, 100);
    int matchedConst = 0;
    for (const auto& [rx, ry, _] : refStarSpecs) {
        double bestErr = 1e9;
        for (const auto& s : foundConstStars) {
            bestErr = std::min(bestErr, std::hypot(s.x - rx, s.y - ry));
        }
        if (bestErr < 0.35) ++matchedConst;
    }
    assert(matchedConst >= std::max(10, expectedInsideTgt - 2) &&
           "Constellation matching (1.35x scale + 22 deg rot) failed to align stars");
    std::cout << "  [frame_align] Constellation matching (1.35x scale, 22 deg rot, RGB) matched "
              << matchedConst << "/" << expectedInsideTgt << " overlapping stars within 0.35 px." << std::endl;

    // Also verify fill_mode='nan' produces NaNs outside overlap
    {
        FrameAlignmentAlgorithm::Params nanParams;
        nanParams.method = "constellation";
        nanParams.fillMode = "nan";
        nanParams.snrMin = 4.0;
        nanParams.threads = 2;
        auto nanRes = FrameAlignmentAlgorithm::alignImages(refUnsolved, tgtRgb, nanParams);
        auto nanRgb = std::get<RGBImagePtr>(nanRes.alignedImage);
        bool sawNan = false;
        const float* nd = nanRgb->r()->buffer()->data();
        for (int i = 0; i < refW * refH; ++i) {
            if (std::isnan(nd[i])) { sawNan = true; break; }
        }
        assert(sawNan && "fill_mode='nan' must produce NaN for out-of-bounds pixels");
    }

    // 3. Auto mode selection: WCS when both solved, Constellation fallback when unsolved
    FrameAlignmentAlgorithm::Params autoParams;
    autoParams.method = "auto";
    autoParams.threads = 2;
    auto autoWcsInfo = FrameAlignmentAlgorithm::alignImages(refImg, tgtImg, autoParams);
    assert(autoWcsInfo.methodUsed == "wcs" && "Auto mode must choose WCS when both images are solved");

    auto autoConstInfo = FrameAlignmentAlgorithm::alignImages(refUnsolved, tgtRgb, autoParams);
    assert(autoConstInfo.methodUsed == "constellation" && "Auto mode must fall back to constellation when unsolved");

    // 4. Explicit WCS mode on unsolved image must throw cleanly
    bool threw = false;
    try {
        FrameAlignmentAlgorithm::Params wcsOnly;
        wcsOnly.method = "wcs";
        FrameAlignmentAlgorithm::alignImages(refUnsolved, tgtRgb, wcsOnly);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    assert(threw && "Explicit WCS mode on unsolved images must throw std::runtime_error");

    std::cout << "[+] Postprocessing Frame Alignment Test PASSED." << std::endl << std::endl;
}


int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    blastro_test::installSilentMessageHandler();

    std::cout << "========================================" << std::endl;
    std::cout << "Starting Registration & Alignment Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testGaussianStarFitting);
    RUN_TEST(testConstellationMatching);
    RUN_TEST(testLightFramePipeline);
    RUN_TEST(testMutualStackAlignment);
    RUN_TEST(testDrizzleReadWrite);
    RUN_TEST(testCFASparseDrizzleWarping);
    RUN_TEST(testWarpingKernelsAndImageOperations);
    RUN_TEST(testFindCentermostMeridianFlip);
    RUN_TEST(testDrizzlePixelCenterAndAffineMath);
    RUN_TEST(testBatchSelectionExcludesUnprocessedFrames);
    RUN_TEST(testFrameAlignment);

    std::cout << "========================================" << std::endl;
    std::cout << "All Registration & Alignment Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
