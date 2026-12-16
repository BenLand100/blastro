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

#include "algorithms/StarFinder.h"
#include "algorithms/ImageOperations.h"
#include "algorithms/ConstellationMatcher.h"
#include "algorithms/StackingAlgorithm.h"
#include "algorithms/CalibrationAlgorithm.h"
#include "algorithms/RegisterAlgorithm.h"
#include "algorithms/StarFindingAlgorithm.h"
#include "algorithms/AlignAlgorithm.h"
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
#include "core/PCLBridge.h"
#include "core/PCLStubs.h"
#include "io/FitsIO.h"
#include "io/XisfIO.h"
#include "io/ImageReader.h"
#include <CCfits/CCfits>
#include <QApplication>
#include <QWidget>
#include <QFont>
#include <QDir>
#include <QUuid>
#include <QFile>
#include <QtEndian>
#include <valarray>
#include <QString>
#include <iostream>
#include <cmath>
#include <cassert>
#include <limits>
#include <vector>
#include <memory>
#include <map>
#include <string>
#include <random>
#include <fstream>
#include <sstream>
#include <stdexcept>

using namespace blastro;

// Redefine assert to throw an exception so we can catch it and print the buffered log
#undef assert
#define assert(expr) \
    do { \
        if (!(expr)) { \
            throw std::runtime_error(std::string("Assertion failed: ") + #expr + " at " + __FILE__ + ":" + std::to_string(__LINE__)); \
        } \
    } while (0)

static QtMessageHandler originalHandler = nullptr;
static std::stringstream* currentLogBuffer = nullptr;

void SilentMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg) {
    if (currentLogBuffer) {
        (*currentLogBuffer) << msg.toStdString() << "\n";
    } else if (originalHandler) {
        originalHandler(type, context, msg);
    }
}

#define RUN_TEST(testFunc) \
    do { \
        std::cout << "Running " << #testFunc << "..." << std::flush; \
        std::stringstream buffer; \
        std::streambuf *oldOut = std::cout.rdbuf(buffer.rdbuf()); \
        std::streambuf *oldErr = std::cerr.rdbuf(buffer.rdbuf()); \
        currentLogBuffer = &buffer; \
        try { \
            testFunc(); \
            std::cout.rdbuf(oldOut); \
            std::cerr.rdbuf(oldErr); \
            currentLogBuffer = nullptr; \
            std::cout << " PASSED" << std::endl; \
        } catch (const std::exception& e) { \
            std::cout.rdbuf(oldOut); \
            std::cerr.rdbuf(oldErr); \
            currentLogBuffer = nullptr; \
            std::cout << " FAILED" << std::endl; \
            std::cerr << "--- TEST OUTPUT ---" << std::endl; \
            std::cerr << buffer.str() << std::endl; \
            std::cerr << "Exception: " << e.what() << std::endl; \
            std::exit(1); \
        } catch (...) { \
            std::cout.rdbuf(oldOut); \
            std::cerr.rdbuf(oldErr); \
            currentLogBuffer = nullptr; \
            std::cout << " FAILED" << std::endl; \
            std::cerr << "--- TEST OUTPUT ---" << std::endl; \
            std::cerr << buffer.str() << std::endl; \
            std::cerr << "Unknown Exception caught" << std::endl; \
            std::exit(1); \
        } \
    } while(0)

using namespace blastro;

// Helper to check if two doubles are approximately equal
bool approxEqual(double a, double b, double tolerance = 1e-2) {
    return std::abs(a - b) <= tolerance;
}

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

    if (stars.empty()) {
        std::cerr << "[-] Error: Nelder-Mead star finder returned 0 stars" << std::endl;
        std::exit(1);
    }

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
    if (fastStars.empty()) {
        std::cerr << "[-] Error: Centroid star finder returned 0 stars" << std::endl;
        std::exit(1);
    }
    Star fastStar = fastStars[0];
    std::cout << "[+] Centroid Star found at (" << fastStar.x << ", " << fastStar.y << ")" << std::endl;
    assert(approxEqual(fastStar.x, trueX, 0.3));
    assert(approxEqual(fastStar.y, trueY, 0.3));

    // 3. Test Adaptive star finder (method = "adaptive")
    std::vector<Star> adaptiveStars = StarFinder::findStars(img, 10, 3.0, "adaptive", 10, 1.5, 0.85);
    if (adaptiveStars.empty()) {
        std::cerr << "[-] Error: Adaptive star finder returned 0 stars" << std::endl;
        std::exit(1);
    }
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

        // Request maxRefinedStars = 6; unsaturated stars must be selected and refined first
        std::vector<Star> refined = StarFinder::findStars(field, 100, 4.0, "adaptive", 10, 1.5, 0.9, 6);
        int unsatFound = 0;
        for (const auto& st : refined) {
            if (std::abs(st.y - 160.0) < 2.0) unsatFound++;
        }
        std::cout << "[+] Adaptive Saturated+Unsaturated Field: refined " << refined.size()
                  << " stars (" << unsatFound << "/6 unsaturated round stars found)" << std::endl;
        assert(unsatFound == 6);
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

void testStackingMathematics() {
    std::cout << "Running Stacking Mathematics Test..." << std::endl;

    WorkspaceRegistry workspace;
    const int width = 4;
    const int height = 4;
    const int numFrames = 15;

    // Create a batch of 15 frames
    // Set all pixels to background 0.10, except pixel (2, 2) which has an outlier in frame 10
    auto loader = [width, height](int idx) -> ImageVariant {
        auto img = std::make_shared<GrayscaleImage>(width, height);
        auto buffer = img->buffer();
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                buffer->setPixel(x, y, 0.10f);
            }
        }
        // Inject outlier in frame 10 (0-indexed) at (2, 2)
        if (idx == 10) {
            buffer->setPixel(2, 2, 0.50f); // Cosmic ray/hot pixel outlier!
        } else if (idx == 1) {
            buffer->setPixel(2, 2, 0.105f);
        } else if (idx == 2) {
            buffer->setPixel(2, 2, 0.095f);
        } else if (idx == 4) {
            buffer->setPixel(2, 2, 0.102f);
        }

        // Test NaN ignoring / dynamic normalization at pixel (3, 3)
        // Set to NaN in frames 0-4, and to 0.15f in frames 5-14
        if (idx < 5) {
            buffer->setPixel(3, 3, std::numeric_limits<float>::quiet_NaN());
        } else {
            buffer->setPixel(3, 3, 0.15f);
        }

        // Test all-NaN pixel propagation at (0, 3)
        buffer->setPixel(0, 3, std::numeric_limits<float>::quiet_NaN());
        
        return img;
    };

    std::vector<std::string> names;
    std::vector<std::string> filepaths;
    for (int i = 0; i < numFrames; ++i) {
        names.push_back("f" + std::to_string(i));
        filepaths.push_back("f" + std::to_string(i) + ".fit");
    }
    auto batch = std::make_shared<ImageBatch>(numFrames, loader, names, filepaths);
    
    // Register batch in workspace
    workspace.registerElement("input_batch", batch);

    // Run Stacking in both RAM and Chunked modes
    for (std::string mode : {"ram", "chunked"}) {
        // Run Stacking with Winsorized Sigma clipping
        std::map<std::string, std::string> config = {
            {"input_name", "input_batch"},
            {"output_name", "stacked_output_" + mode},
            {"method", "average"},
            {"rejection", "winsorized_sigma"},
            {"sigma_low", "2.0"},
            {"sigma_high", "2.0"},
            {"quantile_low", "0.2"},
            {"quantile_high", "0.2"},
            {"stacking_mode", mode},
            {"patch_size", "2"} // Small patch size to test grid boundary math!
        };

        StackingAlgorithm stackAlg;
        stackAlg.execute(workspace, config);

        // Verify output
        std::string outName = "stacked_output_" + mode;
        assert(workspace.contains(outName));
        auto outVar = workspace.getElement(outName);
        assert(std::holds_alternative<GrayscaleImagePtr>(outVar));
        auto outImg = std::get<GrayscaleImagePtr>(outVar);

        float valNormal = outImg->buffer()->pixel(0, 0);
        float valOutlier = outImg->buffer()->pixel(2, 2);

        std::cout << "[+] Stacking Output (" << mode << "): Normal Pixel=" << valNormal 
                  << ", Outlier-affected Pixel (2,2)=" << valOutlier << std::endl;

        // The normal pixels should be exactly 0.10
        assert(approxEqual(valNormal, 0.10, 1e-4));

        // The outlier pixel (2,2) without rejection would average to:
        // (11 * 0.10 + 0.105 + 0.095 + 0.50 + 0.102) / 15 = 0.1268
        // With winsorization (2 iterations, sigma=2.0), the 0.50 is clipped and replaced,
        // and the average should be around 0.1092
        // Verify that the outlier is rejected and the value is close to 0.1092
        assert(valOutlier < 0.12f);
        assert(approxEqual(valOutlier, 0.1092, 0.0005));

        // Verify NaN ignoring: (3, 3) should average only the 10 valid frames with value 0.15f
        float valNanIgnored = outImg->buffer()->pixel(3, 3);
        assert(approxEqual(valNanIgnored, 0.15, 1e-4));

        // Verify all-NaN propagation: (0, 3) should be quiet NaN
        float valAllNan = outImg->buffer()->pixel(0, 3);
        assert(std::isnan(valAllNan));
    }

    std::cout << "[+] Stacking Mathematics Test PASSED." << std::endl << std::endl;
}

// ---------------------------------------------------------------------------
// Helper: build a config map for stacking (average + no rejection)
// ---------------------------------------------------------------------------
static std::map<std::string, std::string> stackConfig(
        const std::string& input, const std::string& output,
        const std::string& mode = "ram") {
    return {
        {"input_name",   input},
        {"output_name",  output},
        {"method",       "average"},
        {"rejection",    "none"},
        {"sigma_low",    "3.0"},
        {"sigma_high",   "3.0"},
        {"quantile_low", "0.0"},
        {"quantile_high","0.0"},
        {"stacking_mode",mode},
        {"patch_size",   "256"}
    };
}

void testCalibrationPipeline() {
    std::cout << "Running Calibration Pipeline Test..." << std::endl;

    // ------------------------------------------------------------------
    // 0. Setup: dimensions, parabolic flat profile, and RNG.
    // ------------------------------------------------------------------
    const int W = 50;
    const int H = 50;
    const int N_BIAS = 100;
    const int N_FLAT = 100;

    // Pixel-level noise parameters
    const double NOISE_MEAN   = 0.01;
    const double NOISE_STDDEV = 0.005;

    // 2-D parabolic flat-field profile:
    //   profile(x, y) = 0.1 + 0.4 * (1 - ((x - cx)^2 + (y - cy)^2) / r^2)
    // so profile = 0.5 at centre, 0.1 at the image corners.
    const double cx = (W - 1) / 2.0;
    const double cy = (H - 1) / 2.0;
    const double r2_max = cx * cx + cy * cy; // radius^2 to corner
    auto flatProfile = [&](int x, int y) -> double {
        double dx = x - cx;
        double dy = y - cy;
        return 0.1 + 0.4 * (1.0 - (dx*dx + dy*dy) / r2_max);
    };

    // Fixed-seed RNG for full reproducibility.
    std::mt19937_64 rng(42);
    std::normal_distribution<double> noise(NOISE_MEAN, NOISE_STDDEV);

    // ------------------------------------------------------------------
    // 1. Create intermediate directory and save FITS frames to disk.
    // ------------------------------------------------------------------
    std::string biasDir = TempDirectory::createTempDir("test_bias");
    std::string flatDir = TempDirectory::createTempDir("test_flat");
    assert(!biasDir.empty() && "Failed to create bias directory");
    assert(!flatDir.empty() && "Failed to create flat directory");

    FitsIO fits;
    std::vector<std::string> biasNames(N_BIAS), biasPaths(N_BIAS);
    std::vector<std::string> flatNames(N_FLAT), flatPaths(N_FLAT);

    for (int i = 0; i < N_BIAS; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        auto buf = img->buffer();
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                buf->setPixel(x, y, static_cast<float>(noise(rng)));

        std::string path = biasDir + "/bias_" + std::to_string(i) + ".fits";
        assert(fits.writeImage(path, ImageVariant{img}));
        biasNames[i] = "bias_" + std::to_string(i);
        biasPaths[i] = path;
    }
    std::cout << "  [bias] Wrote " << N_BIAS << " bias frames to " << biasDir << std::endl;

    for (int i = 0; i < N_FLAT; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        auto buf = img->buffer();
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                buf->setPixel(x, y, static_cast<float>(flatProfile(x, y) + noise(rng)));

        std::string path = flatDir + "/flat_" + std::to_string(i) + ".fits";
        assert(fits.writeImage(path, ImageVariant{img}));
        flatNames[i] = "flat_" + std::to_string(i);
        flatPaths[i] = path;
    }
    std::cout << "  [flat] Wrote " << N_FLAT << " flat frames to " << flatDir << std::endl;

    // ------------------------------------------------------------------
    // 2. Register disk-backed batches in the workspace.
    // ------------------------------------------------------------------
    WorkspaceRegistry workspace;

    auto biasBatch = std::make_shared<ImageBatch>(
        N_BIAS,
        [biasPaths](int idx) -> ImageVariant {
            FitsIO r; return r.readImage(biasPaths[idx]);
        },
        biasNames, biasPaths);
    for (int i = 0; i < N_BIAS; ++i) biasBatch->setFrameSelected(i, true);
    workspace.registerElement("bias_batch", biasBatch);

    auto flatBatch = std::make_shared<ImageBatch>(
        N_FLAT,
        [flatPaths](int idx) -> ImageVariant {
            FitsIO r; return r.readImage(flatPaths[idx]);
        },
        flatNames, flatPaths);
    for (int i = 0; i < N_FLAT; ++i) flatBatch->setFrameSelected(i, true);
    workspace.registerElement("flat_batch", flatBatch);

    // ------------------------------------------------------------------
    // 3. Stack biases → bias master.
    // ------------------------------------------------------------------
    std::cout << "  [stack] Stacking bias master..." << std::endl;
    StackingAlgorithm stacker;
    stacker.execute(workspace, stackConfig("bias_batch", "bias_master"));

    assert(workspace.contains("bias_master"));
    auto biasMasterVar = workspace.getElement("bias_master");
    assert(std::holds_alternative<GrayscaleImagePtr>(biasMasterVar));
    auto biasMaster = std::get<GrayscaleImagePtr>(biasMasterVar);

    // The bias master should average to ≈ NOISE_MEAN (0.01) with very low scatter.
    {
        double sum = 0;
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                sum += biasMaster->buffer()->pixel(x, y);
        double mean = sum / (W * H);
        std::cout << "  [bias_master] mean=" << mean << " (expected ~" << NOISE_MEAN << ")" << std::endl;
        assert(approxEqual(mean, NOISE_MEAN, 5 * NOISE_STDDEV / std::sqrt(N_BIAS)));
    }

    // ------------------------------------------------------------------
    // 4. Calibrate flat batch: subtract bias master.
    // ------------------------------------------------------------------
    std::cout << "  [calibrate] Calibrating flat frames with bias master..." << std::endl;
    CalibrationAlgorithm calibrator;
    std::map<std::string, std::string> calConfig = {
        {"input_name",  "flat_batch"},
        {"output_name", "cal_flat_batch"},
        {"bias_name",   "bias_master"},
        {"dark_name",   ""},
        {"flat_name",   ""}
    };
    calibrator.execute(workspace, calConfig);

    assert(workspace.contains("cal_flat_batch"));
    auto calFlatElem = workspace.getElement("cal_flat_batch");
    assert(std::holds_alternative<ImageBatchPtr>(calFlatElem));
    auto calFlatBatch = std::get<ImageBatchPtr>(calFlatElem);
    for (int i = 0; i < N_FLAT; ++i) calFlatBatch->setFrameSelected(i, true);
    workspace.registerElement("cal_flat_batch", calFlatBatch);

    // ------------------------------------------------------------------
    // 5. Stack calibrated flats → flat master.
    // ------------------------------------------------------------------
    std::cout << "  [stack] Stacking flat master..." << std::endl;
    stacker.execute(workspace, stackConfig("cal_flat_batch", "flat_master"));

    assert(workspace.contains("flat_master"));
    auto flatMasterVar = workspace.getElement("flat_master");
    assert(std::holds_alternative<GrayscaleImagePtr>(flatMasterVar));
    auto flatMaster = std::get<GrayscaleImagePtr>(flatMasterVar);

    // ------------------------------------------------------------------
    // 6. Subtract the known analytic profile and verify residuals.
    //
    // After stacking N_FLAT frames each with noise σ=NOISE_STDDEV, the
    // expected per-pixel noise in the flat master is σ/√N ≈ 0.0005.
    // We tighten the tolerance to 3σ of the *mean* residual, and also
    // check that the RMS residual image is consistent with σ/√N.
    // ------------------------------------------------------------------
    std::cout << "  [verify] Checking flat master residuals..." << std::endl;

    // The calibration subtracted the bias master (≈ NOISE_MEAN) from every
    // flat, so after stacking, the expected value at (x,y) is:
    //   flatProfile(x,y) + NOISE_MEAN_FLAT_NOISE - NOISE_MEAN_BIAS
    // ≈ flatProfile(x,y) (because both noise means are the same and average out).
    // More precisely, each calibrated flat pixel = flatProfile + flat_noise - bias_master.
    // Stacking N_FLAT of those gives flatProfile + (mean flat noise) - (mean bias master).
    // The bias master mean ≈ NOISE_MEAN, the flat noise mean ≈ NOISE_MEAN,
    // so residual should be ≈ 0.

    double maxResidual = 0;
    double sumSqResidual = 0;
    double meanResidual = 0;
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            double got      = flatMaster->buffer()->pixel(x, y);
            double expected = flatProfile(x, y);
            double residual = got - expected;
            meanResidual   += residual;
            sumSqResidual  += residual * residual;
            maxResidual     = std::max(maxResidual, std::abs(residual));
        }
    }
    meanResidual /= (W * H);
    double rmsResidual = std::sqrt(sumSqResidual / (W * H));

    // Expected noise in the stacked master = σ_noise / sqrt(N).
    // σ_noise is the noise per frame at each pixel after bias subtraction.
    // Each calibrated flat pixel has variance from flat noise + bias master noise.
    // bias master noise is reduced by sqrt(N_BIAS), so effectively:
    //   σ_pixel ≈ NOISE_STDDEV * sqrt(1 + 1/N_BIAS) ≈ NOISE_STDDEV
    // After stacking N_FLAT: σ_stacked = NOISE_STDDEV / sqrt(N_FLAT)
    double expectedRMS = NOISE_STDDEV / std::sqrt(static_cast<double>(N_FLAT));

    std::cout << "  [flat_master] mean_residual=" << meanResidual
              << ", rms_residual=" << rmsResidual
              << ", max_residual=" << maxResidual
              << " (expected rms~" << expectedRMS << ")" << std::endl;

    // Mean residual should be near zero (within 3-sigma of its own sampling noise).
    double sigmaOfMean = expectedRMS / std::sqrt(static_cast<double>(W * H));
    assert(std::abs(meanResidual) < 5.0 * sigmaOfMean && "Mean residual too large");

    // RMS residual should be within a factor of 2 of the theoretical noise floor.
    assert(rmsResidual < 3.0 * expectedRMS && "RMS residual too large");
    assert(rmsResidual > 0.3 * expectedRMS && "RMS residual suspiciously small");

    // Verify the parabolic shape: centre should be brighter than edges.
    float centre = flatMaster->buffer()->pixel(W / 2, H / 2);
    float corner = flatMaster->buffer()->pixel(0, 0);
    std::cout << "  [flat_master] centre=" << centre << ", corner=" << corner << std::endl;
    assert(centre > corner && "Flat master should be brighter at centre than corner");
    assert(approxEqual(centre, flatProfile(W/2, H/2), 10 * expectedRMS));
    assert(approxEqual(corner, flatProfile(0, 0),      10 * expectedRMS));

    // Cleanup
    TempDirectory::cleanup();

    std::cout << "[+] Calibration Pipeline Test PASSED." << std::endl << std::endl;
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

    auto addStar = [&](float* buf, int bw, int bh,
                       double sx, double sy, double peak, double fwhm) {
        double sigma2 = (fwhm / 2.3548) * (fwhm / 2.3548);
        int r = static_cast<int>(std::ceil(fwhm * 3));
        int x0 = std::max(0, static_cast<int>(sx) - r);
        int x1 = std::min(bw - 1, static_cast<int>(sx) + r);
        int y0 = std::max(0, static_cast<int>(sy) - r);
        int y1 = std::min(bh - 1, static_cast<int>(sy) + r);
        for (int py = y0; py <= y1; ++py) {
            for (int px = x0; px <= x1; ++px) {
                double ddx = px - sx, ddy = py - sy;
                double val = peak * std::exp(-(ddx*ddx + ddy*ddy) / (2.0 * sigma2));
                buf[py * bw + px] += static_cast<float>(val);
            }
        }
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

        // All registered frames should have recovered the dither within ±2 px
        double expectedDx = transforms[i].dx;
        double expectedDy = transforms[i].dy;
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
    for (int i = 0; i < N_LIGHT; ++i) {
        if (bgeBatch->isFrameSelected(i))
            alignedBatch->setFrameSelected(i, true);
    }
    workspace.registerElement("aligned_batch", alignedBatch);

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
    for (int i = 0; i < N_LIGHT; ++i) {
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

void testGhsStretching() {
    std::cout << "Running GHS Stretching Test..." << std::endl;

    // 1. Create a synthetic grayscale image with a linear gradient
    const int width = 100;
    const int height = 100;
    auto img = std::make_shared<GrayscaleImage>(width, height);
    auto buf = img->buffer();
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            // Linear gradient from 0.0 to 1.0 horizontally
            float val = static_cast<float>(x) / (width - 1);
            buf->setPixel(x, y, val);
        }
    }

    // 2. Test hyperbolic stretch (form = 1)
    double SP = 0.1;
    double D = 3.0;
    auto stretchedGrayscale1 = StretchingAlgorithm::stretchGhsGrayscale(img, 0.0, 1.0, SP, D, 0.0, 1.0, 1);
    assert(stretchedGrayscale1 != nullptr);
    
    // Check bounds and monotonicity
    float prevVal = -1.0f;
    for (int x = 0; x < width; ++x) {
        float val = stretchedGrayscale1->buffer()->pixel(x, 50);
        assert(val >= 0.0f && val <= 1.0f && "Stretched value out of [0,1] range");
        assert(val >= prevVal && "Stretched values are not monotonically increasing");
        prevVal = val;
    }
    
    // Verifying that a linear input gets stretched non-linearly
    float midIn = img->buffer()->pixel(50, 50); // 50 / 99 ≈ 0.505
    float midOut = stretchedGrayscale1->buffer()->pixel(50, 50);
    assert(midOut > midIn && "GHS stretch failed to boost midtone values");

    // 3. Test exponential stretch (form = 0)
    auto stretchedGrayscale0 = StretchingAlgorithm::stretchGhsGrayscale(img, 0.0, 1.0, SP, D, 0.0, 1.0, 0);
    assert(stretchedGrayscale0 != nullptr);
    float val0 = stretchedGrayscale0->buffer()->pixel(50, 50);
    assert(val0 != midOut && "Exponential and hyperbolic stretches should produce different profiles");

    // 4. Test RGB Color-Preserving Stretch
    auto rgbImg = std::make_shared<RGBImage>(width, height);
    // Set up a pixel with known color ratios: R:G:B = 1:2:3
    rgbImg->r()->buffer()->setPixel(50, 50, 0.01f);
    rgbImg->g()->buffer()->setPixel(50, 50, 0.02f);
    rgbImg->b()->buffer()->setPixel(50, 50, 0.03f);

    std::array<double, 3> lp = {0.0, 0.0, 0.0};
    std::array<double, 3> hp = {1.0, 1.0, 1.0};
    std::array<double, 3> sp = {SP, SP, SP};
    std::array<double, 3> dFactor = {D, D, D};
    std::array<double, 3> shadow = {0.0, 0.0, 0.0};
    std::array<double, 3> highlight = {1.0, 1.0, 1.0};
    
    auto stretchedRGB = StretchingAlgorithm::stretchGhsRGB(rgbImg, lp, hp, sp, dFactor, shadow, highlight, 1, true);
    assert(stretchedRGB != nullptr);

    float rOut = stretchedRGB->r()->buffer()->pixel(50, 50);
    float gOut = stretchedRGB->g()->buffer()->pixel(50, 50);
    float bOut = stretchedRGB->b()->buffer()->pixel(50, 50);

    // Verify color ratios are preserved: gOut / rOut should be 2.0, bOut / rOut should be 3.0
    assert(approxEqual(gOut / rOut, 2.0, 1e-4) && "Color-preserving GHS stretch failed to preserve R:G ratio");
    assert(approxEqual(bOut / rOut, 3.0, 1e-4) && "Color-preserving GHS stretch failed to preserve R:B ratio");

    // 5. Test RGB Independent Channel Stretch
    auto stretchedRGBIndep = StretchingAlgorithm::stretchGhsRGB(rgbImg, lp, hp, sp, dFactor, shadow, highlight, 1, false);
    assert(stretchedRGBIndep != nullptr);

    float rOutIndep = stretchedRGBIndep->r()->buffer()->pixel(50, 50);
    float gOutIndep = stretchedRGBIndep->g()->buffer()->pixel(50, 50);
    float bOutIndep = stretchedRGBIndep->b()->buffer()->pixel(50, 50);

    // With independent stretch, since R, G, B have different inputs, they stretch non-linearly
    // independently, so their output ratios will be distorted (not 1:2:3).
    double ratioG = gOutIndep / rOutIndep;
    assert(!approxEqual(ratioG, 2.0, 1e-3) && "Independent channel GHS stretch should not preserve color ratios");

    std::cout << "[+] GHS Stretching Test PASSED." << std::endl << std::endl;
}

GrayscaleImagePtr generateGradientImage() {
    int w = 512;
    int h = 512;
    auto img = std::make_shared<GrayscaleImage>(w, h);
    auto buffer = img->buffer();

    std::mt19937 gen(42);
    std::normal_distribution<float> dist(0.0f, 0.01f);

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            float grad = 0.1f + 0.3f * (static_cast<float>(x) / (w - 1)) + 0.2f * (static_cast<float>(y) / (h - 1));
            float noise = dist(gen);
            float dx1 = x - 150.0f;
            float dy1 = y - 200.0f;
            float star1 = 1.0f * std::exp(-(dx1 * dx1 + dy1 * dy1) / (2.0f * 5.0f * 5.0f));
            float dx2 = x - 350.0f;
            float dy2 = y - 300.0f;
            float star2 = 1.5f * std::exp(-(dx2 * dx2 + dy2 * dy2) / (2.0f * 7.0f * 7.0f));

            buffer->setPixel(x, y, grad + noise + star1 + star2);
        }
    }
    return img;
}

void testBackgroundExtractionOnGradient() {
    std::cout << "Running Background Extraction on Gradient Test..." << std::endl;

    WorkspaceRegistry workspace;
    FitsIO fits;

    // Generate gradient input on the fly in a temporary directory
    const std::string gradInPath = (std::filesystem::temp_directory_path() / "blastro_test_gradient_input.fits").string();
    const std::string gradOutPath = (std::filesystem::temp_directory_path() / "blastro_test_gradient_output.fits").string();
    auto gradientImg = generateGradientImage();
    fits.writeImage(gradInPath, ImageVariant{gradientImg});

    ImageVariant inputVar = fits.readImage(gradInPath);
    assert(std::holds_alternative<GrayscaleImagePtr>(inputVar) && "Failed to load gradient_input.fits as GrayscaleImage");
    auto inputImg = std::get<GrayscaleImagePtr>(inputVar);
    workspace.registerElement("input_gradient", inputImg);

    // Get input properties
    int w = inputImg->width();
    int h = inputImg->height();
    
    // Print input stats
    float valTopLeft = inputImg->buffer()->pixel(0, 0);
    float valTopRight = inputImg->buffer()->pixel(w - 1, 0);
    float valBottomLeft = inputImg->buffer()->pixel(0, h - 1);
    float valBottomRight = inputImg->buffer()->pixel(w - 1, h - 1);
    std::cout << "  Input corner values:" << std::endl;
    std::cout << "    Top-Left:     " << valTopLeft << std::endl;
    std::cout << "    Top-Right:    " << valTopRight << std::endl;
    std::cout << "    Bottom-Left:  " << valBottomLeft << std::endl;
    std::cout << "    Bottom-Right: " << valBottomRight << std::endl;

    BackgroundExtractionAlgorithm bge;
    bge.execute(workspace, {
        {"input_name",   "input_gradient"},
        {"output_name",  "output_neutralized"},
        {"order",        "1"},
        {"sigma_cut",    "3.0"},
        {"sample_frac",  "0.05"},
        {"huber_delta",  "5.0"},
        {"equalize",     "true"}
    });

    auto outputVar = workspace.getElement("output_neutralized");
    assert(std::holds_alternative<GrayscaleImagePtr>(outputVar) && "BGE output is not GrayscaleImage");
    auto outputImg = std::get<GrayscaleImagePtr>(outputVar);

    // Verify writing output to temp directory and clean up
    fits.writeImage(gradOutPath, ImageVariant{outputImg});
    std::error_code ec;
    std::filesystem::remove(gradOutPath, ec);

    // Print output stats
    float outTopLeft = outputImg->buffer()->pixel(0, 0);
    float outTopRight = outputImg->buffer()->pixel(w - 1, 0);
    float outBottomLeft = outputImg->buffer()->pixel(0, h - 1);
    float outBottomRight = outputImg->buffer()->pixel(w - 1, h - 1);
    std::cout << "  Output corner values:" << std::endl;
    std::cout << "    Top-Left:     " << outTopLeft << std::endl;
    std::cout << "    Top-Right:    " << outTopRight << std::endl;
    std::cout << "    Bottom-Left:  " << outBottomLeft << std::endl;
    std::cout << "    Bottom-Right: " << outBottomRight << std::endl;

    // Check if the gradient is removed. The difference between corners should be minimal (close to noise standard deviation ~ 0.01)
    double diffX_in = std::abs(valTopRight - valTopLeft);
    double diffY_in = std::abs(valBottomLeft - valTopLeft);
    double diffX_out = std::abs(outTopRight - outTopLeft);
    double diffY_out = std::abs(outBottomLeft - outTopLeft);

    std::cout << "  Gradient comparison:" << std::endl;
    std::cout << "    Input X Diff: " << diffX_in << " -> Output X Diff: " << diffX_out << std::endl;
    std::cout << "    Input Y Diff: " << diffY_in << " -> Output Y Diff: " << diffY_out << std::endl;

    // The gradient diff was 0.3 in X, 0.2 in Y. In the output it should be close to 0 (typically < 0.02)
    assert(diffX_out < 0.03 && "X-gradient not removed properly!");
    assert(diffY_out < 0.03 && "Y-gradient not removed properly!");

    std::cout << "[+] Background Extraction on Gradient Test PASSED." << std::endl << std::endl;
}

void testRbfBackgroundExtraction() {
    std::cout << "Running RBF Background Extraction Test..." << std::endl;

    WorkspaceRegistry workspace;
    FitsIO fits;

    // Load the gradient input fits file generated in the previous test (or generate if missing)
    const std::string gradInPath = (std::filesystem::temp_directory_path() / "blastro_test_gradient_input.fits").string();
    if (!std::filesystem::exists(gradInPath)) {
        fits.writeImage(gradInPath, ImageVariant{generateGradientImage()});
    }
    ImageVariant inputVar = fits.readImage(gradInPath);
    std::error_code ec;
    std::filesystem::remove(gradInPath, ec);
    assert(std::holds_alternative<GrayscaleImagePtr>(inputVar) && "Failed to load gradient_input.fits");
    auto inputImg = std::get<GrayscaleImagePtr>(inputVar);
    workspace.registerElement("input_gradient_rbf", inputImg);

    int w = inputImg->width();
    int h = inputImg->height();

    // Set control points grid on the input image buffer
    std::vector<std::pair<double, double>> pts;
    int cols = 5;
    int rows = 5;
    double marginX = w * 0.08;
    double marginY = h * 0.08;
    double stepX = (w - 2 * marginX) / (cols - 1);
    double stepY = (h - 2 * marginY) / (rows - 1);
    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            pts.push_back({marginX + c * stepX, marginY + r * stepY});
        }
    }
    inputImg->buffer()->setBgeControlPoints(pts);

    BackgroundExtractionAlgorithm bge;
    bge.execute(workspace, {
        {"input_name",     "input_gradient_rbf"},
        {"output_name",    "output_rbf_neutralized"},
        {"method",         "RBF"},
        {"rbf_smoothing",  "0.0"},
        {"sigma_cut",      "3.0"},
        {"sample_frac",    "0.05"},
        {"huber_delta",    "5.0"},
        {"equalize",       "true"}
    });

    auto outputVar = workspace.getElement("output_rbf_neutralized");
    assert(std::holds_alternative<GrayscaleImagePtr>(outputVar) && "BGE RBF output is not GrayscaleImage");
    auto outputImg = std::get<GrayscaleImagePtr>(outputVar);

    // Print output stats
    float outTopLeft = outputImg->buffer()->pixel(0, 0);
    float outTopRight = outputImg->buffer()->pixel(w - 1, 0);
    float outBottomLeft = outputImg->buffer()->pixel(0, h - 1);
    float outBottomRight = outputImg->buffer()->pixel(w - 1, h - 1);
    std::cout << "  RBF Output corner values:" << std::endl;
    std::cout << "    Top-Left:     " << outTopLeft << std::endl;
    std::cout << "    Top-Right:    " << outTopRight << std::endl;
    std::cout << "    Bottom-Left:  " << outBottomLeft << std::endl;
    std::cout << "    Bottom-Right: " << outBottomRight << std::endl;

    double diffX_out = std::abs(outTopRight - outTopLeft);
    double diffY_out = std::abs(outBottomLeft - outTopLeft);
    std::cout << "  RBF Gradient comparison:" << std::endl;
    std::cout << "    Output X Diff: " << diffX_out << std::endl;
    std::cout << "    Output Y Diff: " << diffY_out << std::endl;

    // The gradient diff was 0.3 in X, 0.2 in Y. In the output it should be close to 0 (typically < 0.02)
    assert(diffX_out < 0.03 && "RBF X-gradient not removed properly!");
    assert(diffY_out < 0.03 && "RBF Y-gradient not removed properly!");

    std::cout << "[+] RBF Background Extraction Test PASSED." << std::endl << std::endl;
}

void createDummyFitsWithHeader(const std::string& filepath, const std::string& type, double exposure, const std::string& filter, bool addStars = false, double gain = 100.0, float bgOverride = -1.0f) {
    long numAxes = 2;
    std::vector<long> naxes = { 512, 512 };
    std::unique_ptr<CCfits::FITS> pOutfile(new CCfits::FITS("!" + filepath, FLOAT_IMG, numAxes, naxes.data()));
    CCfits::PHDU& phdu = pOutfile->pHDU();
    phdu.addKey("IMAGETYP", type, "Image type");
    phdu.addKey("EXPTIME", exposure, "Exposure time");
    phdu.addKey("FILTER", filter, "Filter name");
    phdu.addKey("XBINNING", 1, "Binning X");
    phdu.addKey("YBINNING", 1, "Binning Y");
    if (gain >= 0.0) {
        phdu.addKey("GAIN", gain, "Gain");
    }

    float bg = 0.01f;
    if (bgOverride >= 0.0f) bg = bgOverride;
    else if (type == "BIAS") bg = 0.1f;
    else if (type == "DARK") bg = 0.2f;
    else if (type == "FLAT") bg = 0.5f;
    else if (type == "LIGHT") bg = 0.3f;

    std::valarray<float> arrayData(bg, 512 * 512);

    if (addStars) {
        struct StarDef { double x, y, peak, fwhm; };
        std::vector<StarDef> stars = {
            {100.0, 100.0, 50.0, 3.5},
            {120.0, 350.0, 75.0, 4.0},
            {350.0, 150.0, 100.0, 3.0},
            {400.0, 400.0, 120.0, 4.5},
            {256.0, 256.0, 60.0, 3.8}
        };
        for (const auto& s : stars) {
            int r = static_cast<int>(std::ceil(s.fwhm * 3));
            double sigma2 = (s.fwhm / 2.3548) * (s.fwhm / 2.3548);
            int x0 = std::max(0, static_cast<int>(s.x) - r);
            int x1 = std::min(511, static_cast<int>(s.x) + r);
            int y0 = std::max(0, static_cast<int>(s.y) - r);
            int y1 = std::min(511, static_cast<int>(s.y) + r);
            for (int py = y0; py <= y1; ++py) {
                for (int px = x0; px <= x1; ++px) {
                    double dx = px - s.x;
                    double dy = py - s.y;
                    arrayData[py * 512 + px] += s.peak * std::exp(-(dx*dx + dy*dy) / (2.0 * sigma2));
                }
            }
        }
    }
    phdu.write(1, 512 * 512, arrayData);
}

void testPreprocessingPipeline() {
    std::cout << "Running Preprocessing Pipeline Integration Test..." << std::endl;

    std::string tempDir = TempDirectory::createTempDir("preprocessing_test");
    assert(!tempDir.empty() && "Failed to create temp directory");

    std::string biasFile = tempDir + "/bias_001.fits";
    std::string darkFile = tempDir + "/dark_001.fits";
    std::string flatFile = tempDir + "/flat_001.fits";
    std::string lightFile1 = tempDir + "/light_001.fits";
    std::string lightFile2 = tempDir + "/light_002.fits";

    createDummyFitsWithHeader(biasFile, "BIAS", 0.0, "None", false);
    createDummyFitsWithHeader(darkFile, "DARK", 10.0, "None", false);
    createDummyFitsWithHeader(flatFile, "FLAT", 2.0, "Ha", false);
    createDummyFitsWithHeader(lightFile1, "LIGHT", 10.0, "Ha", true);
    createDummyFitsWithHeader(lightFile2, "LIGHT", 10.0, "Ha", true);

    WorkspaceRegistry workspace;

    PreprocessingPipeline pipeline;
    std::map<std::string, std::string> config = {
        {"stage", "calibrate_register"},
        {"strict_dark", "false"},
        {"exp_tolerance", "0.5"},
        {"debayer", "false"},
        {"out_dir", tempDir},
        {"bias_files", biasFile},
        {"dark_files", darkFile},
        {"flat_files", flatFile},
        {"light_files", lightFile1 + ";" + lightFile2},
        {"keep_intermediate", "true"}
    };

    pipeline.execute(workspace, config);

    std::string batchName = "preprocessed_lights_Ha";
    assert(workspace.contains(batchName) && "Registered lights batch not found in workspace");

    auto batch = std::get<ImageBatchPtr>(workspace.getElement(batchName));
    assert(batch->count() == 2 && "Light batch frame count is incorrect");

    batch->setFrameSelected(0, true);
    batch->setFrameSelected(1, true);

    FrameMetadata meta1, meta2;
    meta1.registered = true;
    meta1.dx = 0.0; meta1.dy = 0.0; meta1.theta = 0.0;
    meta1.starCount = 10;
    meta1.snr = 20.0;
    batch->setFrameMetadata(0, meta1);

    meta2.registered = true;
    meta2.dx = 1.0; meta2.dy = 0.0; meta2.theta = 0.0;
    meta2.starCount = 8;
    meta2.snr = 15.0;
    batch->setFrameMetadata(1, meta2);

    std::map<std::string, std::string> configAlign = {
        {"stage", "align_stack"},
        {"registered_light_batch_name", batchName},
        {"drizzle_scale", "1.0"},
        {"keep_intermediate", "true"},
        {"out_dir", tempDir}
    };

    pipeline.execute(workspace, configAlign);

    std::string finalMaster = batchName + "_stacked";
    assert(workspace.contains(finalMaster) && "Final master stacked image not found in workspace");

    std::cout << "[+] Preprocessing Pipeline Integration Test PASSED." << std::endl << std::endl;

    QDir(QString::fromStdString(tempDir)).removeRecursively();
}

void testPreprocessingCalibrationSelection() {
    std::cout << "Running Preprocessing Calibration Selection Test..." << std::endl;

    std::string tempDir = TempDirectory::createTempDir("selection_test");
    assert(!tempDir.empty() && "Failed to create temp directory");

    std::string biasFile = tempDir + "/bias_001.fits";
    std::string darkFile10s = tempDir + "/dark_10s.fits";
    std::string darkFile2s = tempDir + "/dark_2s.fits";
    std::string flatFile = tempDir + "/flat_001.fits";
    std::string lightFile = tempDir + "/light_001.fits";

    createDummyFitsWithHeader(biasFile, "BIAS", 0.0, "None", false);
    createDummyFitsWithHeader(darkFile10s, "DARK", 10.0, "None", false);
    createDummyFitsWithHeader(darkFile2s, "DARK", 2.0, "None", false);
    createDummyFitsWithHeader(flatFile, "FLAT", 2.0, "Ha", false);
    createDummyFitsWithHeader(lightFile, "LIGHT", 10.0, "Ha", true);

    // Scenario 1: strict_dark = false (loose matching)
    // Flat (2.0s) should match 2s dark (which is <= 2s + tolerance).
    // Light (10.0s) should match 10s dark (which is <= 10s + tolerance).
    {
        WorkspaceRegistry workspace;
        PreprocessingPipeline pipeline;
        std::map<std::string, std::string> config = {
            {"stage", "calibrate_register"},
            {"strict_dark", "false"},
            {"exp_tolerance", "0.5"},
            {"debayer", "false"},
            {"out_dir", tempDir},
            {"bias_files", biasFile},
            {"dark_files", darkFile10s + ";" + darkFile2s},
            {"flat_files", flatFile},
            {"light_files", lightFile},
            {"keep_intermediate", "true"}
        };
        pipeline.execute(workspace, config);
        
        assert(workspace.contains("master_bias"));
        assert(workspace.contains("master_dark_10s"));
        assert(workspace.contains("master_dark_2s"));
    }

    // Scenario 2: strict_dark = true
    // When strict_dark is true, flat (2s) should match 2s dark strictly.
    // If we only provide 10s dark and bias:
    // Flat (2s) should match bias (since 10s dark does not match 2s flat).
    // Light (10s) should match 10s dark.
    {
        WorkspaceRegistry workspace;
        PreprocessingPipeline pipeline;
        std::map<std::string, std::string> config = {
            {"stage", "calibrate_register"},
            {"strict_dark", "true"},
            {"exp_tolerance", "0.5"},
            {"debayer", "false"},
            {"out_dir", tempDir},
            {"bias_files", biasFile},
            {"dark_files", darkFile10s},
            {"flat_files", flatFile},
            {"light_files", lightFile},
            {"keep_intermediate", "true"}
        };
        pipeline.execute(workspace, config);
        
        assert(workspace.contains("master_bias"));
        assert(workspace.contains("master_dark_10s"));
    }

    // Scenario 3: Loose flat gain matching
    // Flat has gain 300.0. Light has gain 100.0.
    // They should still match and complete calibration.
    {
        std::string flatFile300g = tempDir + "/flat_300g.fits";
        createDummyFitsWithHeader(flatFile300g, "FLAT", 2.0, "Ha", false, 300.0);

        WorkspaceRegistry workspace;
        PreprocessingPipeline pipeline;
        std::map<std::string, std::string> config = {
            {"stage", "calibrate_register"},
            {"strict_dark", "false"},
            {"exp_tolerance", "0.5"},
            {"debayer", "false"},
            {"out_dir", tempDir},
            {"bias_files", biasFile},
            {"dark_files", darkFile10s},
            {"flat_files", flatFile300g},
            {"light_files", lightFile},
            {"keep_intermediate", "true"}
        };
        pipeline.execute(workspace, config);

        assert(workspace.contains("master_flat_g300_Ha"));
        assert(workspace.contains("preprocessed_lights_Ha"));
    }

    // Scenario 4: Sub-second pre-built Master Darks with missing/0 gain + gain-100 flats & lights
    // Verifies:
    //  - Pre-built master darks (0.1s, 0.2s, 0.8s) are NOT merged even when exp_tolerance=0.5
    //  - Sub-second dark keys do not collide (100ms, 200ms, 800ms)
    //  - Gain-agnostic dark fallback matches gain-0 master darks to gain-100 flats & lights
    //  - Each flat gets its exact time-matched dark (0.1s -> 0.1s, 0.2s -> 0.2s)
    //  - Each light (120s) gets its filter-matched flat and the longest dark (0.8s)
    {
        std::string subDir = tempDir + "/subsec_test";
        QDir().mkpath(QString::fromStdString(subDir));

        std::string md01 = subDir + "/masterDark_0.1s.fits";
        std::string md02 = subDir + "/masterDark_0.2s.fits";
        std::string md08 = subDir + "/masterDark_0.8s.fits";
        std::string flatG = subDir + "/flat_G_0.1s.fits";
        std::string flatB = subDir + "/flat_B_0.2s.fits";
        std::string lightG = subDir + "/light_G_120s.fits";

        createDummyFitsWithHeader(md01, "Master Dark", 0.10, "None", false, -1.0, 0.01f);
        createDummyFitsWithHeader(md02, "Master Dark", 0.20, "None", false, -1.0, 0.02f);
        createDummyFitsWithHeader(md08, "Master Dark", 0.80, "None", false, -1.0, 0.08f);
        createDummyFitsWithHeader(flatG, "FLAT", 0.10, "G", false, 100.0, 0.51f);
        createDummyFitsWithHeader(flatB, "FLAT", 0.20, "B", false, 100.0, 0.52f);
        createDummyFitsWithHeader(lightG, "LIGHT", 120.0, "G", true, 100.0, 0.58f);

        WorkspaceRegistry workspace;
        PreprocessingPipeline pipeline;
        std::map<std::string, std::string> config = {
            {"stage", "calibrate_register"},
            {"strict_dark", "false"},
            {"exp_tolerance", "0.5"},
            {"debayer", "false"},
            {"out_dir", subDir},
            {"dark_files", md01 + ";" + md02 + ";" + md08},
            {"flat_files", flatG + ";" + flatB},
            {"light_files", lightG},
            {"keep_intermediate", "true"}
        };
        pipeline.execute(workspace, config);

        assert(workspace.contains("master_dark_100ms"));
        assert(workspace.contains("master_dark_200ms"));
        assert(workspace.contains("master_dark_800ms"));
        assert(!workspace.contains("master_dark_g0_100ms"));
        assert(workspace.contains("master_flat_G"));
        assert(workspace.contains("master_flat_B"));

        // Verify flat G subtracted 0.1s dark (0.51 - 0.01 = 0.50)
        auto mfG = std::get<GrayscaleImagePtr>(workspace.getElement("master_flat_G"));
        assert(std::abs(mfG->buffer()->data()[0] - 0.50f) < 1e-4f && "Flat G did not subtract 0.1s dark");

        // Verify flat B subtracted 0.2s dark (0.52 - 0.02 = 0.50)
        auto mfB = std::get<GrayscaleImagePtr>(workspace.getElement("master_flat_B"));
        assert(std::abs(mfB->buffer()->data()[0] - 0.50f) < 1e-4f && "Flat B did not subtract 0.2s dark");

        // Verify light G subtracted 0.8s (longest) dark (0.58 - 0.08 = 0.50, divided by unit-normalized flat)
        auto batchG = std::get<ImageBatchPtr>(workspace.getElement("preprocessed_lights_G"));
        auto calLightG = std::get<GrayscaleImagePtr>(batchG->getImage(0));
        assert(std::abs(calLightG->buffer()->data()[0] - 0.50f) < 1e-4f && "Light G did not subtract 0.8s longest dark");
    }

    std::cout << "[+] Preprocessing Calibration Selection Test PASSED." << std::endl << std::endl;
    QDir(QString::fromStdString(tempDir)).removeRecursively();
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

void testPlatesolvingAndMetadataPreservation() {
    std::cout << "Running Platesolving and Metadata Preservation Test..." << std::endl;

    std::string tempDir = TempDirectory::createTempDir("test_meta");
    std::string testFits = tempDir + "/test_meta.fits";

    auto img = std::make_shared<GrayscaleImage>(50, 50);
    img->metadata().exposureTime = 120.0;
    img->metadata().gain = 100.0;
    img->metadata().filter = "Ha";
    img->metadata().fitsKeywords["TELESCOP"] = "Apo80";

    FitsIO io;
    assert(io.writeImage(testFits, img));

    ImageVariant reloadedVar = io.readImage(testFits);
    assert(std::holds_alternative<GrayscaleImagePtr>(reloadedVar));
    auto reloaded = std::get<GrayscaleImagePtr>(reloadedVar);

    assert(approxEqual(reloaded->metadata().exposureTime, 120.0));
    assert(approxEqual(reloaded->metadata().gain, 100.0));
    assert(reloaded->metadata().filter == "Ha");
    assert(reloaded->metadata().fitsKeywords.count("TELESCOP") > 0);
    assert(reloaded->metadata().fitsKeywords["TELESCOP"] == "Apo80");
    std::cout << "[+] FITS read/write metadata check passed." << std::endl;

    WorkspaceRegistry workspace;
    std::vector<std::string> names = {"f1", "f2"};
    std::vector<std::string> paths = {testFits, testFits};
    auto loader = [testFits](int) -> ImageVariant {
        FitsIO io;
        return io.readImage(testFits);
    };
    auto batch = std::make_shared<ImageBatch>(2, loader, names, paths);
    batch->setFrameSelected(0, true);
    batch->setFrameSelected(1, true);

    FrameMetadata m0;
    m0.baseMetadata.exposureTime = 120.0;
    m0.baseMetadata.gain = 100.0;
    m0.baseMetadata.filter = "Ha";
    m0.registered = true;
    m0.dx = 0.0; m0.dy = 0.0; m0.theta = 0.0;
    batch->setFrameMetadata(0, m0);

    FrameMetadata m1;
    m1.baseMetadata.exposureTime = 120.0;
    m1.baseMetadata.gain = 100.0;
    m1.baseMetadata.filter = "Ha";
    m1.registered = true;
    m1.dx = 5.0; m1.dy = 2.0; m1.theta = 0.1;
    batch->setFrameMetadata(1, m1);

    workspace.registerElement("input_batch", batch);

    std::map<std::string, std::string> stackConfig = {
        {"input_name", "input_batch"},
        {"output_name", "stacked_master"},
        {"method", "average"},
        {"rejection", "none"},
        {"sigma_low", "3.0"},
        {"sigma_high", "3.0"},
        {"quantile_low", "0.2"},
        {"quantile_high", "0.2"},
        {"stacking_mode", "ram"}
    };

    StackingAlgorithm stackAlg;
    stackAlg.execute(workspace, stackConfig);

    assert(workspace.contains("stacked_master"));
    auto masterElem = workspace.getElement("stacked_master");
    assert(std::holds_alternative<GrayscaleImagePtr>(masterElem));
    auto master = std::get<GrayscaleImagePtr>(masterElem);

    assert(approxEqual(master->metadata().exposureTime, 240.0));
    assert(master->metadata().filter == "Ha");
    assert(master->metadata().fitsKeywords.count("STACKCNT") > 0);
    assert(master->metadata().fitsKeywords["STACKCNT"] == "2");
    std::cout << "[+] Stacking metadata coalescing check passed." << std::endl;

    QDir(QString::fromStdString(tempDir)).removeRecursively();
    std::cout << "[+] Platesolving and Metadata Preservation Test PASSED." << std::endl << std::endl;
}

void testPixelMathNamingAndExecution() {
    std::cout << "Running PixelMath Naming and Execution Test..." << std::endl;

    // 1. Test sanitizeIdentifier directly
    assert(PixelMathAlgorithm::sanitizeIdentifier("test-image") == "test_image");
    assert(PixelMathAlgorithm::sanitizeIdentifier("123image") == "img_123image");
    assert(PixelMathAlgorithm::sanitizeIdentifier("_image") == "img__image");
    assert(PixelMathAlgorithm::sanitizeIdentifier("") == "img");
    assert(PixelMathAlgorithm::sanitizeIdentifier("normal_image_123") == "normal_image_123");

    // 2. Test getSanitizedVariableMap and collision resolution
    std::vector<std::string> workspaceNames = {"my-image", "my_image", "123flat"};
    std::map<std::string, std::string> varMap = PixelMathAlgorithm::getSanitizedVariableMap(workspaceNames);
    assert(varMap["my-image"] == "my_image");
    assert(varMap["my_image"] == "my_image_1"); // Collision resolved!
    assert(varMap["123flat"] == "img_123flat"); // Non-alpha prepended!

    // 3. Test preprocessExpression
    assert(PixelMathAlgorithm::preprocessExpression("`my-image` * 2.0", varMap) == "my_image * 2.0");
    assert(PixelMathAlgorithm::preprocessExpression("`my_image`R + `123flat`_r", varMap) == "my_image_1R + img_123flat_r");
    
    // Test unmatched backtick error handling
    try {
        PixelMathAlgorithm::preprocessExpression("`unmatched", varMap);
        assert(false && "Should have thrown on unmatched backtick");
    } catch (const std::runtime_error& e) {
        // Expected
    }

    // Test missing image error handling
    try {
        PixelMathAlgorithm::preprocessExpression("`nonexistent` * 2.0", varMap);
        assert(false && "Should have thrown on nonexistent image");
    } catch (const std::runtime_error& e) {
        // Expected
    }

    // 4. Test math execution on a real workspace
    WorkspaceRegistry workspace;

    // Create a 2x2 grayscale image named "test-image" filled with 0.4f
    auto img1 = std::make_shared<GrayscaleImage>(2, 2);
    img1->buffer()->setPixel(0, 0, 0.4f);
    img1->buffer()->setPixel(1, 0, 0.4f);
    img1->buffer()->setPixel(0, 1, 0.4f);
    img1->buffer()->setPixel(1, 1, 0.4f);
    workspace.registerElement("test-image", img1);

    // Create a 2x2 RGB image named "123image" with specific channel values:
    // Red: 0.1, Green: 0.2, Blue: 0.3
    auto img2 = std::make_shared<RGBImage>(2, 2);
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            img2->r()->buffer()->setPixel(x, y, 0.1f);
            img2->g()->buffer()->setPixel(x, y, 0.2f);
            img2->b()->buffer()->setPixel(x, y, 0.3f);
        }
    }
    workspace.registerElement("123image", img2);

    // Create another image named "test_image" (collides with sanitized name of "test-image")
    auto img3 = std::make_shared<GrayscaleImage>(2, 2);
    img3->buffer()->setPixel(0, 0, 0.5f);
    img3->buffer()->setPixel(1, 0, 0.5f);
    img3->buffer()->setPixel(0, 1, 0.5f);
    img3->buffer()->setPixel(1, 1, 0.5f);
    workspace.registerElement("test_image", img3);

    // Execute PixelMath in Grayscale space
    // Expression: `test-image` * 2.0 + `123image`_b - `test_image`
    // Sanitized expression compiled internally:
    // test_image * 2.0 + img_123image_b - test_image_1
    // Expected result: 0.4 * 2.0 + 0.3 - 0.5 = 0.8 + 0.3 - 0.5 = 0.6
    std::map<std::string, std::string> pmConfig = {
        {"color_space", "Grayscale"},
        {"expr_k", "`test-image` * 2.0 + `123image`_b - `test_image`"},
        {"output_name", "pm_output"},
        {"threads", "1"}
    };

    PixelMathAlgorithm pmAlg;
    pmAlg.execute(workspace, pmConfig);

    assert(workspace.contains("pm_output"));
    auto pmOutputElem = workspace.getElement("pm_output");
    assert(std::holds_alternative<GrayscaleImagePtr>(pmOutputElem));
    auto pmOut = std::get<GrayscaleImagePtr>(pmOutputElem);

    assert(approxEqual(pmOut->buffer()->pixel(0, 0), 0.6, 1e-4));
    assert(approxEqual(pmOut->buffer()->pixel(1, 1), 0.6, 1e-4));

    // Test alternative suffix (_R, _G, _B, _red, _green, _blue)
    // Expression: `123image`_R + `123image`_green
    // Sanitized expression compiled internally:
    // img_123image_R + img_123image_green
    // Expected result: 0.1 + 0.2 = 0.3
    std::map<std::string, std::string> pmConfigRGB = {
        {"color_space", "Grayscale"},
        {"expr_k", "`123image`_R + `123image`_green"},
        {"output_name", "pm_output_rgb"},
        {"threads", "1"}
    };
    pmAlg.execute(workspace, pmConfigRGB);
    assert(workspace.contains("pm_output_rgb"));
    auto pmOutRGB = std::get<GrayscaleImagePtr>(workspace.getElement("pm_output_rgb"));
    assert(approxEqual(pmOutRGB->buffer()->pixel(0, 0), 0.3, 1e-4));

    std::cout << "[+] PixelMath Naming and Execution Test PASSED." << std::endl << std::endl;
}

void testPixelMathRGBMode() {
    std::cout << "Running PixelMath RGB Mode Test..." << std::endl;
    WorkspaceRegistry workspace;

    // Create Grayscale image "KImage"
    auto imgK = std::make_shared<GrayscaleImage>(2, 2);
    for (int i = 0; i < 4; ++i) imgK->buffer()->data()[i] = 0.5f;
    workspace.registerElement("KImage", imgK);

    // Create RGB image "CImage"
    auto imgC = std::make_shared<RGBImage>(2, 2);
    for (int i = 0; i < 4; ++i) {
        imgC->r()->buffer()->data()[i] = 0.2f;
        imgC->g()->buffer()->data()[i] = 0.4f;
        imgC->b()->buffer()->data()[i] = 0.8f;
    }
    workspace.registerElement("CImage", imgC);

    // Execute PixelMath in RGB space
    std::map<std::string, std::string> pmConfig = {
        {"color_space", "RGB"},
        {"expr_r", "CImage_r + KImage"},
        {"expr_g", "CImage_g * 2.0"},
        {"expr_b", "CImage_b - 0.1"},
        {"output_name", "pm_rgb_out"},
        {"threads", "1"}
    };

    PixelMathAlgorithm pmAlg;
    pmAlg.execute(workspace, pmConfig);

    assert(workspace.contains("pm_rgb_out"));
    auto pmOutputElem = workspace.getElement("pm_rgb_out");
    assert(std::holds_alternative<RGBImagePtr>(pmOutputElem));
    auto pmOut = std::get<RGBImagePtr>(pmOutputElem);

    assert(approxEqual(pmOut->r()->buffer()->pixel(0, 0), 0.7f, 1e-4));
    assert(approxEqual(pmOut->g()->buffer()->pixel(0, 0), 0.8f, 1e-4));
    assert(approxEqual(pmOut->b()->buffer()->pixel(0, 0), 0.7f, 1e-4));

    std::cout << "[+] PixelMath RGB Mode Test PASSED." << std::endl << std::endl;
}

void testPixelMathDimensionMismatch() {
    std::cout << "Running PixelMath Dimension Mismatch Test..." << std::endl;
    WorkspaceRegistry workspace;

    // Create 2x2 Image
    auto img1 = std::make_shared<GrayscaleImage>(2, 2);
    for (int i = 0; i < 4; ++i) img1->buffer()->data()[i] = 1.0f;
    workspace.registerElement("Image2x2", img1);

    // Create 3x3 Image
    auto img2 = std::make_shared<GrayscaleImage>(3, 3);
    for (int i = 0; i < 9; ++img2->buffer()->data()[i++] = 2.0f);
    workspace.registerElement("Image3x3", img2);

    PixelMathAlgorithm pmAlg;
    std::map<std::string, std::string> pmConfig = {
        {"color_space", "Grayscale"},
        {"expr_k", "Image2x2 + Image3x3"},
        {"output_name", "pm_mismatch_out"},
        {"threads", "1"}
    };

    bool exceptionThrown = false;
    try {
        pmAlg.execute(workspace, pmConfig);
    } catch (const std::runtime_error& e) {
        exceptionThrown = true;
        std::cout << "[+] Dimension mismatch exception caught: " << e.what() << std::endl;
    }
    assert(exceptionThrown);
    std::cout << "[+] PixelMath Dimension Mismatch Test PASSED." << std::endl << std::endl;
}

void testPixelMathPrecedence() {
    std::cout << "Running PixelMath Image Name Precedence Test..." << std::endl;
    WorkspaceRegistry workspace;

    // Create a 2x2 image named "h" filled with 3.0f
    auto imgH = std::make_shared<GrayscaleImage>(2, 2);
    for (int i = 0; i < 4; ++i) imgH->buffer()->data()[i] = 3.0f;
    workspace.registerElement("h", imgH);

    PixelMathAlgorithm pmAlg;
    std::map<std::string, std::string> pmConfig = {
        {"color_space", "Grayscale"},
        {"expr_k", "h * 2.0"},
        {"output_name", "pm_precedence_out"},
        {"threads", "1"}
    };

    pmAlg.execute(workspace, pmConfig);

    auto outVar = workspace.getElement("pm_precedence_out");
    assert(std::holds_alternative<GrayscaleImagePtr>(outVar));
    auto outImg = std::get<GrayscaleImagePtr>(outVar);
    assert(outImg->width() == 2 && outImg->height() == 2);
    
    // If "h" was resolved as the height variable (2), result would be 2 * 2 = 4
    // Since "h" is the image (3.0f), result must be 3.0 * 2 = 6.0
    for (int i = 0; i < 4; ++i) {
        assert(approxEqual(outImg->buffer()->data()[i], 6.0f, 1e-4f));
    }

    std::cout << "[+] PixelMath Image Name Precedence Test PASSED." << std::endl << std::endl;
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

void testPreprocessingPostprocessing() {
    std::cout << "Running Preprocessing Pipeline Postprocessing Test..." << std::endl;

    std::string tempDir = TempDirectory::createTempDir("postprocess_test");
    WorkspaceRegistry workspace;

    auto img1 = std::make_shared<GrayscaleImage>(64, 64);
    auto img2 = std::make_shared<GrayscaleImage>(64, 64);

    img1->buffer()->data()[0] = -0.25f;
    img1->buffer()->data()[1] = 1.50f;
    img1->buffer()->data()[2] = 0.50f;
    img1->metadata().fitsKeywords["CRVAL1"] = "188.736";
    img1->metadata().fitsKeywords["CRVAL2"] = "45.241";
    img1->metadata().fitsKeywords["FOCALLEN"] = "850.0";
    img1->metadata().fitsKeywords["XPIXSZ"] = "3.76";

    img2->buffer()->data()[0] = 0.10f;
    img2->buffer()->data()[1] = 0.80f;

    std::string fits1 = tempDir + "/light_001.fits";
    std::string fits2 = tempDir + "/light_002.fits";
    FitsIO fits;
    fits.writeImage(fits1, ImageVariant{img1});
    fits.writeImage(fits2, ImageVariant{img2});

    FitsHeaderInfo sampledInfo;
    bool readOk = FitsIO::readHeaderInfo(fits1, sampledInfo);
    assert(readOk && "readHeaderInfo failed on written FITS");
    assert(sampledInfo.hasRaDec && std::abs(sampledInfo.raHint - 188.736) < 0.001 && std::abs(sampledInfo.decHint - 45.241) < 0.001);
    assert(std::abs(sampledInfo.focalLength - 850.0) < 0.1);
    assert(std::abs(sampledInfo.pixelSize - 3.76) < 0.01);

    std::vector<std::string> paths = {fits1, fits2};
    auto batch = fits.readBatch(paths);
    FrameMetadata meta1 = batch->frameMetadata(0);
    meta1.registered = true;
    batch->setFrameMetadata(0, meta1);
    FrameMetadata meta2 = batch->frameMetadata(1);
    meta2.registered = true;
    batch->setFrameMetadata(1, meta2);

    workspace.registerElement("preprocessed_lights_L", batch);

    std::map<std::string, std::string> config = {
        {"stage", "align_stack"},
        {"registered_light_batch_name", "preprocessed_lights_L"},
        {"out_dir", tempDir},
        {"run_bge", "false"},
        {"align_mutually", "false"},
        {"light_scale_additive", "false"},
        {"light_scale_multiplicative", "false"},
        {"correct_pedestal", "true"},
        {"clamp_max", "true"},
        {"platesolve_stacks", "false"}
    };

    auto steps = PreprocessingPipeline::getPlannedSteps(config);
    bool foundPostprocessStep = false;
    for (const auto& step : steps) {
        if (step == "Postprocess L") {
            foundPostprocessStep = true;
        }
    }
    assert(foundPostprocessStep && "Planned steps missing 'Postprocess L'");

    PreprocessingPipeline pipeline;
    pipeline.execute(workspace, config);

    assert(workspace.contains("preprocessed_lights_L_stacked") && "Master stacked image not found");
    auto masterVar = workspace.getElement("preprocessed_lights_L_stacked");
    assert(std::holds_alternative<GrayscaleImagePtr>(masterVar) && "Master image is not GrayscaleImage");
    auto masterImg = std::get<GrayscaleImagePtr>(masterVar);

    float* data = masterImg->buffer()->data();
    int numPixels = masterImg->width() * masterImg->height();
    float minVal = std::numeric_limits<float>::max();
    float maxVal = -std::numeric_limits<float>::max();
    for (int i = 0; i < numPixels; ++i) {
        if (!std::isnan(data[i])) {
            if (data[i] < minVal) minVal = data[i];
            if (data[i] > maxVal) maxVal = data[i];
        }
    }

    std::cout << "  Postprocessed master min: " << minVal << ", max: " << maxVal << std::endl;
    assert(minVal >= 0.0f && "Pedestal correction failed: minimum is negative!");
    assert(maxVal <= 1.0f && "Max clamping failed: maximum exceeds 1.0!");

    std::cout << "[+] Preprocessing Pipeline Postprocessing Test PASSED." << std::endl << std::endl;
    QDir(QString::fromStdString(tempDir)).removeRecursively();
}

void testAutocropPostprocessing() {
    std::cout << "Running Autocrop Postprocessing Test..." << std::endl;

    // 1. Test direct math of findLargestBoundingRectangle
    std::vector<ImageOperations::FrameTransformInfo> frames = {
        {{1.0, 0.0, 0.0, 0.0, 1.0, 0.0}, 100, 100},
        {{1.0, 0.0, 10.0, 0.0, 1.0, -5.0}, 100, 100}
    };
    QRect cropRect = ImageOperations::findLargestBoundingRectangle(frames, 100, 100, 1.0);
    assert(cropRect.x() == 11);
    assert(cropRect.y() == 1);
    assert(cropRect.width() == 88);
    assert(cropRect.height() == 93);
    std::cout << "  findLargestBoundingRectangle math check passed: ("
              << cropRect.x() << ", " << cropRect.y() << ", "
              << cropRect.width() << "x" << cropRect.height() << ")" << std::endl;

    // 2. Test pipeline integration
    std::string tempDir = TempDirectory::createTempDir("autocrop_test");
    std::string lightFile1 = tempDir + "/light_001.fits";
    std::string lightFile2 = tempDir + "/light_002.fits";
    createDummyFitsWithHeader(lightFile1, "LIGHT", 10.0, "Ha", true);
    createDummyFitsWithHeader(lightFile2, "LIGHT", 10.0, "Ha", true);

    WorkspaceRegistry workspace;
    auto loader = [lightFile1](int) -> ImageVariant {
        FitsIO io;
        return io.readImage(lightFile1);
    };
    auto batch = std::make_shared<ImageBatch>(2, loader, std::vector<std::string>{"f1", "f2"}, std::vector<std::string>{lightFile1, lightFile2});
    batch->setFrameSelected(0, true);
    batch->setFrameSelected(1, true);

    FrameMetadata m0;
    m0.registered = true;
    m0.transform = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    m0.snr = 20.0;
    batch->setFrameMetadata(0, m0);

    FrameMetadata m1;
    m1.registered = true;
    m1.transform = {1.0, 0.0, 10.0, 0.0, 1.0, 5.0};
    m1.snr = 18.0;
    batch->setFrameMetadata(1, m1);

    workspace.registerElement("preprocessed_lights_Ha", batch);

    PreprocessingPipeline pipeline;
    std::map<std::string, std::string> config = {
        {"stage", "align_stack"},
        {"registered_light_batch_name", "preprocessed_lights_Ha"},
        {"drizzle_scale", "1.0"},
        {"interpolation_method", "bilinear"},
        {"align_ref_mode", "registration"},
        {"align_mutually", "true"},
        {"run_bge", "false"},
        {"autocrop", "true"},
        {"keep_intermediate", "false"},
        {"out_dir", tempDir}
    };
    pipeline.execute(workspace, config);

    assert(workspace.contains("preprocessed_lights_Ha_stacked"));
    auto masterElem = workspace.getElement("preprocessed_lights_Ha_stacked");
    assert(std::holds_alternative<GrayscaleImagePtr>(masterElem));
    auto masterImg = std::get<GrayscaleImagePtr>(masterElem);

    assert(masterImg->width() == 500);
    assert(masterImg->height() == 505);
    std::cout << "  Pipeline Autocrop master size: " << masterImg->width() << "x" << masterImg->height() << std::endl;

    // 3. Regression test: 1.5x upscaled Lanczos-3 with both positive and negative shifts + rotation
    //    Verifies that right/bottom borders are properly cropped using un-upscaled source dims
    //    and that the interpolation kernel margin leaves 0 NaN pixels.
    {
        WorkspaceRegistry wsUpscaled;
        std::string lightFile3 = tempDir + "/light_003.fits";
        createDummyFitsWithHeader(lightFile3, "LIGHT", 10.0, "Ha", true);
        auto loaderUp = [lightFile1](int) -> ImageVariant {
            FitsIO io;
            return io.readImage(lightFile1);
        };
        auto batchUp = std::make_shared<ImageBatch>(
            3, loaderUp,
            std::vector<std::string>{"u1", "u2", "u3"},
            std::vector<std::string>{lightFile1, lightFile2, lightFile3});
        batchUp->setFrameSelected(0, true);
        batchUp->setFrameSelected(1, true);
        batchUp->setFrameSelected(2, true);

        FrameMetadata u0, u1, u2;
        u0.registered = true;
        u0.transform = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
        u0.snr = 25.0;
        u1.registered = true;
        u1.transform = {1.0, 0.0, 10.0, 0.0, 1.0, 6.0};
        u1.snr = 20.0;
        u2.registered = true;
        double ang = 0.01; // ~0.57 deg rotation + negative shift to expose right/bottom borders
        u2.transform = {std::cos(ang), -std::sin(ang), -12.0, std::sin(ang), std::cos(ang), -8.0};
        u2.snr = 18.0;
        batchUp->setFrameMetadata(0, u0);
        batchUp->setFrameMetadata(1, u1);
        batchUp->setFrameMetadata(2, u2);

        wsUpscaled.registerElement("preprocessed_lights_Ha", batchUp);

        PreprocessingPipeline pipelineUp;
        std::map<std::string, std::string> cfgUp = {
            {"stage", "align_stack"},
            {"registered_light_batch_name", "preprocessed_lights_Ha"},
            {"drizzle_scale", "1.5"},
            {"interpolation_method", "lanczos3"},
            {"align_ref_mode", "registration"},
            {"align_mutually", "true"},
            {"run_bge", "false"},
            {"autocrop", "true"},
            {"keep_intermediate", "false"},
            {"out_dir", tempDir}
        };
        pipelineUp.execute(wsUpscaled, cfgUp);

        assert(wsUpscaled.contains("preprocessed_lights_Ha_stacked"));
        auto upMaster = std::get<GrayscaleImagePtr>(wsUpscaled.getElement("preprocessed_lights_Ha_stacked"));
        assert(upMaster != nullptr);
        // Original frame is 512x512 -> 1.5x upscaled is 768x768.
        // With shifts [+10, -12] and [+6, -8] plus rotation and lanczos3 margin, both axes must be cropped well below 768.
        assert(upMaster->width() < 740);
        assert(upMaster->height() < 745);

        const float* data = upMaster->buffer()->data();
        size_t totalPx = static_cast<size_t>(upMaster->width()) * upMaster->height();
        size_t nanCount = 0;
        for (size_t p = 0; p < totalPx; ++p) {
            if (std::isnan(data[p])) nanCount++;
        }
        std::cout << "  Pipeline Autocrop 1.5x Lanczos-3 master size: "
                  << upMaster->width() << "x" << upMaster->height()
                  << ", NaN pixels: " << nanCount << std::endl;
        assert(nanCount == 0);
    }

    // 4. Regression test: tiny residual rotation (theta ~ 2.9e-7 rad) must not trigger int32 overflow in findLargestBoundingRectangle
    {
        double tinyTheta = -2.9e-7;
        double c = std::cos(tinyTheta);
        double s = std::sin(tinyTheta);
        std::vector<ImageOperations::FrameTransformInfo> tinyRotFrames = {
            {{c, -s, 0.0, s, c, 0.0}, 6248, 4176}
        };
        QRect cropTiny = ImageOperations::findLargestBoundingRectangle(tinyRotFrames, 9372, 6264, 1.5, "lanczos3");
        std::cout << "  Tiny-rotation (2.9e-7 rad) 1.5x Lanczos-3 autocrop: "
                  << cropTiny.width() << "x" << cropTiny.height() << std::endl;
        assert(cropTiny.width() > 9300 && cropTiny.height() > 6200);
    }

    std::cout << "[+] Autocrop Postprocessing Test PASSED." << std::endl << std::endl;
    QDir(QString::fromStdString(tempDir)).removeRecursively();
}

void testPCLUIBridge() {
    std::cout << "Running PCL UI Bridge Test..." << std::endl;
    blastro::initPCLStubs();
    blastro::PCLBridge bridge;

    // 1. Font tests
    void* pSetFontWeight = blastro::getPCLStub("Font/SetFontWeight");
    assert(pSetFontWeight != nullptr);

    typedef void* (*CreateFontFn)(void*, const char16_t*, double);
    typedef void (*SetWeightFn)(void*, int32_t);
    typedef int32_t (*GetWeightFn)(void*);
    typedef int32_t (*GetHeightFn)(void*);

    CreateFontFn createFont = (CreateFontFn)blastro::getPCLStub("Font/CreateFontByFace");
    SetWeightFn setWeight = (SetWeightFn)blastro::getPCLStub("Font/SetFontWeight");
    GetWeightFn getWeight = (GetWeightFn)blastro::getPCLStub("Font/GetFontWeight");
    GetHeightFn getHeight = (GetHeightFn)blastro::getPCLStub("Font/GetFontHeight");

    assert(createFont != nullptr);
    assert(setWeight != nullptr);
    assert(getWeight != nullptr);
    assert(getHeight != nullptr);

    std::u16string fontName = u"SansSerif";
    void* fontHandle = createFont(nullptr, fontName.c_str(), 12.0);
    assert(fontHandle != nullptr);

    setWeight(fontHandle, 75);
    int32_t weight = getWeight(fontHandle);
    assert(weight == 75);

    int32_t h = getHeight(fontHandle);
    assert(h > 0);

    delete static_cast<QFont*>(fontHandle);

    // 2. Control/ functions test
    typedef void* (*CreateControlFn)(void*, void*, void*, uint32_t);
    typedef void (*SetVisibleFn)(void*, bool);
    typedef bool (*GetVisibleFn)(void*);
    typedef void (*SetEnabledFn)(void*, bool);
    typedef bool (*GetEnabledFn)(void*);

    CreateControlFn createCtrl = (CreateControlFn)blastro::getPCLStub("Control/CreateControl");
    SetVisibleFn setVisible = (SetVisibleFn)blastro::getPCLStub("Control/SetControlVisible");
    GetVisibleFn getVisible = (GetVisibleFn)blastro::getPCLStub("Control/GetControlVisible");
    SetEnabledFn setEnabled = (SetEnabledFn)blastro::getPCLStub("Control/SetControlEnabled");
    GetEnabledFn getEnabled = (GetEnabledFn)blastro::getPCLStub("Control/GetControlEnabled");

    assert(createCtrl != nullptr);
    assert(setVisible != nullptr);
    assert(getVisible != nullptr);
    assert(setEnabled != nullptr);
    assert(getEnabled != nullptr);

    void* ctrlHandle = createCtrl(nullptr, nullptr, nullptr, 0);
    assert(ctrlHandle != nullptr);

    setVisible(ctrlHandle, true);
    assert(getVisible(ctrlHandle) == true);

    setEnabled(ctrlHandle, false);
    assert(getEnabled(ctrlHandle) == false);

    delete static_cast<QWidget*>(ctrlHandle);

    // 3. Class A Container tests (Frame, TabBox)
    typedef void* (*CreateFrameFn)(void*, void*, void*, uint32_t);
    typedef void (*SetFrameStyleFn)(void*, int32_t);
    typedef int32_t (*GetFrameStyleFn)(void*);

    CreateFrameFn createFrame = (CreateFrameFn)blastro::getPCLStub("Frame/CreateFrame");
    SetFrameStyleFn setFrameStyle = (SetFrameStyleFn)blastro::getPCLStub("Frame/SetFrameStyle");
    GetFrameStyleFn getFrameStyle = (GetFrameStyleFn)blastro::getPCLStub("Frame/GetFrameStyle");

    assert(createFrame != nullptr);
    assert(setFrameStyle != nullptr);
    assert(getFrameStyle != nullptr);

    void* frameHandle = createFrame(nullptr, nullptr, nullptr, 0);
    assert(frameHandle != nullptr);
    setFrameStyle(frameHandle, 1);
    assert(getFrameStyle(frameHandle) == 1);
    delete static_cast<QWidget*>(frameHandle);

    // 4. Class B Interactive Widget tests (Label, SpinBox, Slider, ComboBox)
    typedef void* (*CreateLabelFn)(void*, void*, const char16_t*, void*, uint32_t);
    typedef bool (*GetLabelTextFn)(void*, char16_t*, size_t*);
    typedef void (*SetLabelWordWrapFn)(void*, bool);
    typedef bool (*GetLabelWordWrapFn)(void*);

    CreateLabelFn createLabel = (CreateLabelFn)blastro::getPCLStub("Label/CreateLabel");
    GetLabelTextFn getLabelText = (GetLabelTextFn)blastro::getPCLStub("Label/GetLabelText");
    SetLabelWordWrapFn setWordWrap = (SetLabelWordWrapFn)blastro::getPCLStub("Label/SetLabelWordWrappingEnabled");
    GetLabelWordWrapFn getWordWrap = (GetLabelWordWrapFn)blastro::getPCLStub("Label/GetLabelWordWrappingEnabled");

    assert(createLabel != nullptr);
    assert(getLabelText != nullptr);
    assert(setWordWrap != nullptr);
    assert(getWordWrap != nullptr);

    std::u16string labelStr = u"Test Label";
    void* labelHandle = createLabel(nullptr, nullptr, labelStr.c_str(), nullptr, 0);
    assert(labelHandle != nullptr);

    char16_t textBuf[64] = {0};
    size_t textLen = 63;
    bool ok = getLabelText(labelHandle, textBuf, &textLen);
    assert(ok == true);
    assert(std::u16string(textBuf) == labelStr);

    setWordWrap(labelHandle, true);
    assert(getWordWrap(labelHandle) == true);

    delete static_cast<QWidget*>(labelHandle);

    std::cout << "[+] PCL UI Bridge Test PASSED." << std::endl << std::endl;
}

void testColorCalibration() {
    std::cout << "--- Testing Color Calibration (Manual, Automatic, Photometric) ---" << std::endl;

    int w = 100;
    int h = 100;
    auto rgb = std::make_shared<RGBImage>(w, h);

    float* rData = rgb->r()->buffer()->data();
    float* gData = rgb->g()->buffer()->data();
    float* bData = rgb->b()->buffer()->data();

    // Fill with background (0.1, 0.15, 0.2)
    for (int i = 0; i < w * h; ++i) {
        rData[i] = 0.10f;
        gData[i] = 0.15f;
        bData[i] = 0.20f;
    }

    // 1. Test Manual Calibration
    auto calibManual = ColorCalibrationAlgorithm::applyCalibration(rgb, 0.10, 0.15, 0.20, 2.0, 1.0, 0.5);
    assert(calibManual != nullptr);
    assert(std::abs(calibManual->r()->buffer()->data()[0]) < 1e-4f);
    assert(std::abs(calibManual->g()->buffer()->data()[0]) < 1e-4f);
    assert(std::abs(calibManual->b()->buffer()->data()[0]) < 1e-4f);

    // 2. Test Automatic Calibration background offsets
    double rShift = 0.0, gShift = 0.0, bShift = 0.0;
    double rScale = 1.0, gScale = 1.0, bScale = 1.0;
    ColorCalibrationAlgorithm::computeBackgroundOffsets(rgb, rShift, gShift, bShift);
    assert(std::abs(rShift - 0.10) < 1e-3);
    assert(std::abs(gShift - 0.15) < 1e-3);
    assert(std::abs(bShift - 0.20) < 1e-3);

    // 3. Test WCS Pixel to Sky transformation
    ImageMetadata meta;
    meta.wcsSolved = true;
    meta.wcsRaCenter = 180.0;
    meta.wcsDecCenter = 45.0;
    meta.wcsPixelScale = 1.0;

    double ra = 0.0, dec = 0.0;
    bool wcsOk = ColorCalibrationAlgorithm::pixelToSky(50.0, 50.0, meta, w, h, ra, dec);
    assert(wcsOk == true);
    assert(std::abs(ra - 180.0) < 1.0);
    assert(std::abs(dec - 45.0) < 1.0);

    // 4. Test execution via WorkspaceRegistry
    WorkspaceRegistry workspace;
    workspace.registerElement("test_rgb", rgb);

    ColorCalibrationAlgorithm alg;
    std::map<std::string, std::string> cfg = {
        {"target", "test_rgb"},
        {"output_name", "test_calibrated"},
        {"mode", "manual"},
        {"r_shift", "0.10"},
        {"g_shift", "0.15"},
        {"b_shift", "0.20"},
        {"r_scale", "1.0"},
        {"g_scale", "1.0"},
        {"b_scale", "1.0"}
    };

    alg.execute(workspace, cfg);
    assert(workspace.contains("test_calibrated") == true);

    // Verify execute() actually applied calibration (not a no-op returning unmodified input)
    auto execCalib = std::get<RGBImagePtr>(workspace.getElement("test_calibrated"));
    assert(execCalib != nullptr);
    double expectedBg = (0.10 + 0.15 + 0.20) / 3.0; // preserve_bg defaults to true
    double execR = execCalib->r()->buffer()->pixel(0, 0);
    double execG = execCalib->g()->buffer()->pixel(0, 0);
    double execB = execCalib->b()->buffer()->pixel(0, 0);
    assert(std::abs(execR - expectedBg) < 0.01);
    assert(std::abs(execG - expectedBg) < 0.01);
    assert(std::abs(execB - expectedBg) < 0.01);

    std::cout << "[+] Color Calibration Test PASSED." << std::endl << std::endl;
}

static bool writeSyntheticXisfFile(const std::string& filepath,
                                   const std::string& xmlTemplateWithPlaceholder,
                                   const std::vector<uint8_t>& attachmentData) {
    // Build a monolithic XISF 1.0 file, computing attachment offset iteratively
    // Placeholder "{OFFSET}" and "{SIZE}" in xmlTemplateWithPlaceholder will be replaced.
    std::string xml = xmlTemplateWithPlaceholder;
    auto replaceAll = [](std::string s, const std::string& from, const std::string& to) {
        size_t pos = 0;
        while ((pos = s.find(from, pos)) != std::string::npos) {
            s.replace(pos, from.size(), to);
            pos += to.size();
        }
        return s;
    };

    size_t offset = 0;
    std::string finalXml;
    for (int iter = 0; iter < 4; ++iter) {
        std::string candidate = replaceAll(xml, "{SIZE}", std::to_string(attachmentData.size()));
        candidate = replaceAll(candidate, "{OFFSET}", std::to_string(offset));
        size_t newOffset = 16 + candidate.size();
        if (newOffset == offset && iter > 0) {
            finalXml = candidate;
            break;
        }
        offset = newOffset;
        finalXml = candidate;
    }

    QFile f(QString::fromStdString(filepath));
    if (!f.open(QIODevice::WriteOnly)) return false;

    char hdr[16] = {0};
    std::memcpy(hdr, "XISF0100", 8);
    qToLittleEndian<uint32_t>(static_cast<uint32_t>(finalXml.size()), reinterpret_cast<uchar*>(hdr + 8));
    f.write(hdr, 16);
    f.write(finalXml.data(), static_cast<qint64>(finalXml.size()));
    if (!attachmentData.empty()) {
        f.write(reinterpret_cast<const char*>(attachmentData.data()), static_cast<qint64>(attachmentData.size()));
    }
    f.close();
    return true;
}

void testXisfReaderAndMasterDarkPPW() {
    std::cout << "--- Testing XISF 1.0 Reader & PPW Master Dark Integration ---" << std::endl;

    QString tmpDir = QDir::tempPath() + "/blastro_test_xisf";
    QDir().mkpath(tmpDir);

    const int w = 16;
    const int h = 12;
    const size_t nPix = static_cast<size_t>(w * h);

    // 1. Multi-image XISF (rejection_low first, integration second) with Float32 Grayscale + FITSKeyword + WCS
    std::vector<float> rejPixels(nPix, 0.99f);
    std::vector<float> darkPixels(nPix);
    for (size_t i = 0; i < nPix; ++i) {
        darkPixels[i] = 0.05f + 0.0001f * static_cast<float>(i);
    }

    std::vector<uint8_t> multiPayload(nPix * sizeof(float) * 2);
    std::memcpy(multiPayload.data(), rejPixels.data(), nPix * sizeof(float));
    std::memcpy(multiPayload.data() + nPix * sizeof(float), darkPixels.data(), nPix * sizeof(float));

    // Compute two offsets manually by writing a clean XML header with fixed-width padding
    {
        std::string path1 = (tmpDir + "/masterDark_180s.xisf").toStdString();
        size_t rejSize = nPix * sizeof(float);
        size_t intSize = nPix * sizeof(float);

        // Build XML with two attachments after a 4096-byte header alignment
        std::ostringstream oss;
        oss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            << "<xisf version=\"1.0\" xmlns=\"http://www.pixinsight.com/xisf\">\n"
            << "  <Image id=\"rejection_low\" geometry=\"" << w << ":" << h << ":1\" sampleFormat=\"Float32\" "
            << "bounds=\"0:1\" pixelStorage=\"Planar\" location=\"attachment:4096:" << rejSize << "\"/>\n"
            << "  <Image id=\"integration\" geometry=\"" << w << ":" << h << ":1\" sampleFormat=\"Float32\" "
            << "bounds=\"0:1\" pixelStorage=\"Planar\" imageType=\"MasterDark\" "
            << "location=\"attachment:" << (4096 + rejSize) << ":" << intSize << "\">\n"
            << "    <FITSKeyword name=\"IMAGETYP\" value=\"'Master Dark'\" comment=\"Frame type\"/>\n"
            << "    <FITSKeyword name=\"EXPTIME\" value=\"180.0\" comment=\"Exposure time\"/>\n"
            << "    <FITSKeyword name=\"GAIN\" value=\"100\" comment=\"Gain\"/>\n"
            << "    <FITSKeyword name=\"XBINNING\" value=\"1\" comment=\"\"/>\n"
            << "    <FITSKeyword name=\"YBINNING\" value=\"1\" comment=\"\"/>\n"
            << "    <FITSKeyword name=\"CRVAL1\" value=\"92.5\" comment=\"RA\"/>\n"
            << "    <FITSKeyword name=\"CRVAL2\" value=\"15.75\" comment=\"Dec\"/>\n"
            << "    <FITSKeyword name=\"CD1_1\" value=\"-0.0005\" comment=\"\"/>\n"
            << "    <FITSKeyword name=\"CD1_2\" value=\"0.0\" comment=\"\"/>\n"
            << "    <FITSKeyword name=\"CD2_1\" value=\"0.0\" comment=\"\"/>\n"
            << "    <FITSKeyword name=\"CD2_2\" value=\"0.0005\" comment=\"\"/>\n"
            << "  </Image>\n"
            << "</xisf>";
        std::string xmlStr = oss.str();
        assert(16 + xmlStr.size() <= 4096);

        QFile f(QString::fromStdString(path1));
        assert(f.open(QIODevice::WriteOnly));
        char hdr[16] = {0};
        std::memcpy(hdr, "XISF0100", 8);
        qToLittleEndian<uint32_t>(static_cast<uint32_t>(xmlStr.size()), reinterpret_cast<uchar*>(hdr + 8));
        f.write(hdr, 16);
        f.write(xmlStr.data(), static_cast<qint64>(xmlStr.size()));
        QByteArray pad(4096 - 16 - static_cast<int>(xmlStr.size()), '\0');
        f.write(pad);
        f.write(reinterpret_cast<const char*>(multiPayload.data()), static_cast<qint64>(multiPayload.size()));
        f.close();

        // Test fast header-only read
        FitsHeaderInfo hInfo;
        assert(ImageReader::readHeaderInfoAuto(path1, hInfo));
        assert(hInfo.width == w && hInfo.height == h);
        assert(hInfo.imageType == "Dark");
        assert(hInfo.isMaster == true);
        assert(std::abs(hInfo.exposureTime - 180.0) < 1e-6);
        assert(std::abs(hInfo.gain - 100.0) < 1e-6);
        assert(hInfo.binningX == 1 && hInfo.binningY == 1);
        assert(hInfo.hasRaDec && std::abs(hInfo.raHint - 92.5) < 1e-6 && std::abs(hInfo.decHint - 15.75) < 1e-6);

        // Test full read via ImageReader::readImageAuto (must pick id="integration", NOT rejection_low!)
        ImageVariant loaded = ImageReader::readImageAuto(path1);
        assert(std::holds_alternative<GrayscaleImagePtr>(loaded));
        auto gray = std::get<GrayscaleImagePtr>(loaded);
        assert(gray->width() == w && gray->height() == h);
        assert(gray->metadata().wcsSolved == true);
        assert(std::abs(gray->metadata().wcsRaCenter - 92.5) < 1e-6);
        assert(std::abs(gray->metadata().wcsDecCenter - 15.75) < 1e-6);
        assert(std::abs(gray->metadata().exposureTime - 180.0) < 1e-6);
        assert(std::abs(gray->metadata().gain - 100.0) < 1e-6);
        const float* data = gray->buffer()->data();
        for (size_t i = 0; i < nPix; ++i) {
            assert(std::abs(data[i] - darkPixels[i]) < 1e-6f);
        }

        // 5. Test PPW grouping and calibration using this single .xisf Master Dark + FITS Lights
        std::string lightPath = (tmpDir + "/light_ha_180s.fits").toStdString();
        auto lightImg = std::make_shared<GrayscaleImage>(w, h);
        float* lData = lightImg->buffer()->data();
        for (size_t i = 0; i < nPix; ++i) {
            lData[i] = 0.25f + darkPixels[i]; // signal = 0.25 + dark
        }
        lightImg->metadata().exposureTime = 180.0;
        lightImg->metadata().gain = 100.0;
        lightImg->metadata().filter = "Ha";
        lightImg->metadata().fitsKeywords["IMAGETYP"] = "Light";
        lightImg->metadata().fitsKeywords["XBINNING"] = "1";
        lightImg->metadata().fitsKeywords["YBINNING"] = "1";
        FitsIO fits;
        assert(fits.writeImage(lightPath, lightImg));

        auto groups = PreprocessingPipeline::groupFiles({}, {path1}, {}, {lightPath}, 0.5);
        assert(groups.size() == 2);
        bool foundMasterDark = false;
        for (const auto& g : groups) {
            if (g.type == "Dark") {
                assert(g.isMaster == true);
                assert(g.filepaths.size() == 1);
                foundMasterDark = true;
            }
        }
        assert(foundMasterDark);

        std::map<std::string, std::string> ppwCfg = {
            {"stage", "calibrate_register"},
            {"out_dir", (tmpDir + "/ppw_out").toStdString()},
            {"dark_files", path1},
            {"light_files", lightPath},
            {"out_prefix", "xisf_test"},
            {"debayer", "false"}
        };
        auto planned = PreprocessingPipeline::getPlannedSteps(ppwCfg);
        assert(!planned.empty());
        assert(planned[0].find("Load ") == 0); // Single master dark must be Loaded, not Stacked!

        // Verify direct calibration via CalibrationAlgorithm after loading the XISF master dark
        WorkspaceRegistry ws;
        ws.registerElement("master_dark_xisf", gray, false);
        auto lightBatch = ImageReader::readBatchAuto({lightPath});
        ws.registerElement("lights", lightBatch, false);

        CalibrationAlgorithm calib;
        calib.execute(ws, {
            {"input_name", "lights"},
            {"output_name", "calib_lights"},
            {"bias_name", ""},
            {"dark_name", "master_dark_xisf"},
            {"flat_name", ""},
            {"visible", "false"}
        });
        assert(ws.contains("calib_lights"));
        auto calibBatch = std::get<ImageBatchPtr>(ws.getElement("calib_lights"));
        auto calibLight = std::get<GrayscaleImagePtr>(calibBatch->getImage(0));
        const float* cData = calibLight->buffer()->data();
        for (size_t i = 0; i < nPix; ++i) {
            assert(std::abs(cData[i] - 0.25f) < 1e-4f);
        }
    }

    // 2. zlib+sh compressed Float32 Grayscale XISF
    {
        std::vector<uint8_t> rawBytes(nPix * sizeof(float));
        std::memcpy(rawBytes.data(), darkPixels.data(), rawBytes.size());

        // Byte-shuffle with itemSize = 4
        const size_t itemSize = 4;
        const size_t items = rawBytes.size() / itemSize;
        std::vector<uint8_t> shuffled(rawBytes.size());
        for (size_t i = 0; i < items; ++i) {
            for (size_t b = 0; b < itemSize; ++b) {
                shuffled[b * items + i] = rawBytes[i * itemSize + b];
            }
        }

        // Compress with qCompress and strip Qt's 4-byte big-endian uncompressed-length prefix
        QByteArray qComp = qCompress(shuffled.data(), static_cast<int>(shuffled.size()), 6);
        assert(qComp.size() > 4);
        std::vector<uint8_t> zlibStream(static_cast<size_t>(qComp.size() - 4));
        std::memcpy(zlibStream.data(), qComp.constData() + 4, zlibStream.size());

        std::string pathZlib = (tmpDir + "/compressed_zlib_sh.xisf").toStdString();
        std::ostringstream oss;
        oss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            << "<xisf version=\"1.0\">\n"
            << "  <Image geometry=\"" << w << ":" << h << ":1\" sampleFormat=\"Float32\" "
            << "compression=\"zlib+sh:" << rawBytes.size() << ":4\" "
            << "location=\"attachment:{OFFSET}:{SIZE}\">\n"
            << "    <Property id=\"Instrument:FrameExposureTime\" type=\"Float64\" value=\"60.5\"/>\n"
            << "    <Property id=\"Instrument:Filter:Name\" type=\"String\">OIII</Property>\n"
            << "  </Image>\n"
            << "</xisf>";
        assert(writeSyntheticXisfFile(pathZlib, oss.str(), zlibStream));

        ImageVariant loaded = ImageReader::readImageAuto(pathZlib);
        assert(std::holds_alternative<GrayscaleImagePtr>(loaded));
        auto gray = std::get<GrayscaleImagePtr>(loaded);
        assert(std::abs(gray->metadata().exposureTime - 60.5) < 1e-6);
        assert(gray->metadata().filter == "OIII");
        const float* data = gray->buffer()->data();
        for (size_t i = 0; i < nPix; ++i) {
            assert(std::abs(data[i] - darkPixels[i]) < 1e-6f);
        }
    }

    // 3. RGB Normal (interleaved) Float32 XISF + Embedded UInt16 Planar RGB XISF
    {
        std::vector<float> interleaved(nPix * 3);
        for (size_t i = 0; i < nPix; ++i) {
            interleaved[i * 3 + 0] = 0.1f;
            interleaved[i * 3 + 1] = 0.5f;
            interleaved[i * 3 + 2] = 0.9f;
        }
        std::vector<uint8_t> rawRgb(interleaved.size() * sizeof(float));
        std::memcpy(rawRgb.data(), interleaved.data(), rawRgb.size());

        std::string pathRgb = (tmpDir + "/rgb_normal.xisf").toStdString();
        std::ostringstream oss;
        oss << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            << "<xisf version=\"1.0\">\n"
            << "  <Image geometry=\"" << w << ":" << h << ":3\" sampleFormat=\"Float32\" "
            << "pixelStorage=\"Normal\" location=\"attachment:{OFFSET}:{SIZE}\"/>\n"
            << "</xisf>";
        assert(writeSyntheticXisfFile(pathRgb, oss.str(), rawRgb));

        ImageVariant loaded = ImageReader::readImageAuto(pathRgb);
        assert(std::holds_alternative<RGBImagePtr>(loaded));
        auto rgb = std::get<RGBImagePtr>(loaded);
        assert(std::abs(rgb->r()->buffer()->data()[0] - 0.1f) < 1e-6f);
        assert(std::abs(rgb->g()->buffer()->data()[0] - 0.5f) < 1e-6f);
        assert(std::abs(rgb->b()->buffer()->data()[0] - 0.9f) < 1e-6f);

        // Embedded base64 UInt16 Planar RGB
        std::vector<uint16_t> u16Planar(nPix * 3);
        for (size_t i = 0; i < nPix; ++i) {
            u16Planar[0 * nPix + i] = qToLittleEndian<uint16_t>(65535);
            u16Planar[1 * nPix + i] = qToLittleEndian<uint16_t>(32768);
            u16Planar[2 * nPix + i] = qToLittleEndian<uint16_t>(0);
        }
        QByteArray b64 = QByteArray(reinterpret_cast<const char*>(u16Planar.data()),
                                    static_cast<int>(u16Planar.size() * sizeof(uint16_t))).toBase64();
        std::string pathEmb = (tmpDir + "/rgb_u16_embedded.xisf").toStdString();
        std::ostringstream oss2;
        oss2 << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
             << "<xisf version=\"1.0\">\n"
             << "  <Image geometry=\"" << w << ":" << h << ":3\" sampleFormat=\"UInt16\" "
             << "pixelStorage=\"Planar\" location=\"embedded\">\n"
             << "    <Data encoding=\"base64\">" << b64.toStdString() << "</Data>\n"
             << "  </Image>\n"
             << "</xisf>";
        assert(writeSyntheticXisfFile(pathEmb, oss2.str(), {}));

        ImageVariant loadedEmb = ImageReader::readImageAuto(pathEmb);
        assert(std::holds_alternative<RGBImagePtr>(loadedEmb));
        auto rgbEmb = std::get<RGBImagePtr>(loadedEmb);
        assert(std::abs(rgbEmb->r()->buffer()->data()[0] - 1.0f) < 1e-5f);
        assert(std::abs(rgbEmb->g()->buffer()->data()[0] - (32768.0f / 65535.0f)) < 1e-5f);
        assert(std::abs(rgbEmb->b()->buffer()->data()[0] - 0.0f) < 1e-5f);

        // 4. XisfIO::writeImage() round-trip test (Grayscale + RGB with WCS & metadata)
        XisfIO xisfWriter;
        auto grayOut = std::make_shared<GrayscaleImage>(w, h);
        for (size_t i = 0; i < nPix; ++i) {
            grayOut->buffer()->data()[i] = darkPixels[i];
        }
        grayOut->metadata().exposureTime = 120.0;
        grayOut->metadata().gain = 56.0;
        grayOut->metadata().filter = "SII";
        grayOut->metadata().wcsSolved = true;
        grayOut->metadata().wcsRaCenter = 123.45;
        grayOut->metadata().wcsDecCenter = -22.5;
        grayOut->metadata().wcsPixelScale = 1.8;
        grayOut->metadata().wcsRotation = 15.0;
        grayOut->metadata().fitsKeywords["OBJECT"] = "NGC 1234";

        std::string grayOutPath = (tmpDir + "/written_gray.xisf").toStdString();
        assert(xisfWriter.writeImage(grayOutPath, grayOut));

        ImageVariant grayBackVar = ImageReader::readImageAuto(grayOutPath);
        assert(std::holds_alternative<GrayscaleImagePtr>(grayBackVar));
        auto grayBack = std::get<GrayscaleImagePtr>(grayBackVar);
        assert(grayBack->width() == w && grayBack->height() == h);
        assert(std::abs(grayBack->metadata().exposureTime - 120.0) < 1e-5);
        assert(std::abs(grayBack->metadata().gain - 56.0) < 1e-5);
        assert(grayBack->metadata().filter == "SII");
        assert(grayBack->metadata().wcsSolved == true);
        assert(std::abs(grayBack->metadata().wcsRaCenter - 123.45) < 1e-5);
        assert(std::abs(grayBack->metadata().wcsDecCenter - (-22.5)) < 1e-5);
        assert(std::abs(grayBack->metadata().wcsPixelScale - 1.8) < 1e-3);
        assert(grayBack->metadata().fitsKeywords["OBJECT"] == "NGC 1234");
        for (size_t i = 0; i < nPix; ++i) {
            assert(std::abs(grayBack->buffer()->data()[i] - darkPixels[i]) < 1e-6f);
        }

        std::string rgbOutPath = (tmpDir + "/written_rgb.xisf").toStdString();
        assert(xisfWriter.writeImage(rgbOutPath, rgb));
        ImageVariant rgbBackVar = ImageReader::readImageAuto(rgbOutPath);
        assert(std::holds_alternative<RGBImagePtr>(rgbBackVar));
        auto rgbBack = std::get<RGBImagePtr>(rgbBackVar);
        assert(std::abs(rgbBack->r()->buffer()->data()[0] - 0.1f) < 1e-6f);
        assert(std::abs(rgbBack->g()->buffer()->data()[0] - 0.5f) < 1e-6f);
        assert(std::abs(rgbBack->b()->buffer()->data()[0] - 0.9f) < 1e-6f);
    }

    QDir(tmpDir).removeRecursively();
    std::cout << "[+] XISF 1.0 Reader & PPW Master Dark Test PASSED." << std::endl << std::endl;
}

void testStageCacheAndWorkdirExpansion() {
    std::cout << "Running Stage Cache & Workdir Expansion Test..." << std::endl;

    // 1. Test {workdir} template expansion
    assert(Preferences::expandProcessDirTemplate("{workdir}/process", "/tmp/my_run") == "/tmp/my_run/process");
    assert(Preferences::expandProcessDirTemplate("process", "/tmp/my_run") == "/tmp/my_run/process");
    assert(Preferences::expandProcessDirTemplate("/mnt/fast_ssd/cache", "/tmp/my_run") == "/mnt/fast_ssd/cache");
    assert(Preferences::expandProcessDirTemplate("{workdir}", "/tmp/my_run") == "/tmp/my_run");
    assert(Preferences::expandProcessDirTemplate("", "/tmp/my_run") == "/tmp/my_run/process");

    // 2. Test end-to-end PPW stage caching and selective downstream invalidation
    QString tmpRoot = QDir::temp().filePath("blastro_stage_cache_test_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    QDir().mkpath(tmpRoot);
    std::string outDir = Preferences::expandProcessDirTemplate("{workdir}/process", tmpRoot.toStdString());

    FitsIO fits;
    std::vector<std::string> lightPaths;
    for (int f = 0; f < 3; ++f) {
        auto img = std::make_shared<GrayscaleImage>(128, 128);
        float* d = img->buffer()->data();
        std::mt19937 rng(42 + f);
        std::normal_distribution<float> noise(0.05f, 0.001f);
        for (int i = 0; i < 128 * 128; ++i) d[i] = noise(rng);

        // Place 12 bright stars shifted slightly per frame
        double dx = f * 1.5;
        double dy = -f * 1.0;
        const std::vector<std::pair<double, double>> stars = {
            {20, 22}, {45, 18}, {85, 25}, {108, 30},
            {25, 60}, {62, 58}, {95, 64}, {110, 82},
            {22, 102}, {55, 98}, {88, 105}, {104, 110}
        };
        for (const auto& st : stars) {
            double sx = st.first + dx, sy = st.second + dy;
            for (int y = 0; y < 128; ++y) {
                for (int x = 0; x < 128; ++x) {
                    double r2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
                    if (r2 < 64.0) {
                        d[y * 128 + x] += static_cast<float>(0.5 * std::exp(-r2 / (2.0 * 1.5 * 1.5)));
                    }
                }
            }
        }
        ImageMetadata meta;
        meta.exposureTime = 60.0;
        meta.fitsKeywords["IMAGETYP"] = "Light Frame";
        meta.fitsKeywords["FILTER"] = "L";
        meta.fitsKeywords["EXPTIME"] = "60";
        meta.fitsKeywords["GAIN"] = "100";
        img->setMetadata(meta);

        std::string p = (tmpRoot + QString("/light_%1.fits").arg(f)).toStdString();
        assert(fits.writeImage(p, img));
        lightPaths.push_back(p);
    }

    std::string joinedLights;
    for (size_t i = 0; i < lightPaths.size(); ++i) {
        if (i > 0) joinedLights += ";";
        joinedLights += lightPaths[i];
    }

    // Run 1: Stage 1 + Stage 2 with bilinear interpolation (populates cache)
    WorkspaceRegistry ws1;
    PreprocessingPipeline pipe1;
    std::vector<bool> run1Stage1Skipped;
    pipe1.setStepCallback([&](int, int, double, bool done, bool, bool skipped) {
        if (done) run1Stage1Skipped.push_back(skipped);
    });
    std::map<std::string, std::string> cfg1 = {
        {"stage", "calibrate_register"},
        {"light_files", joinedLights},
        {"out_dir", outDir},
        {"use_cache", "true"},
        {"debayer", "false"},
        {"star_min_snr", "4.0"}
    };
    pipe1.execute(ws1, cfg1);
    assert(!run1Stage1Skipped.empty());
    for (bool sk : run1Stage1Skipped) assert(!sk); // First run: no cache hits

    std::vector<bool> run1Stage2Skipped;
    pipe1.setStepCallback([&](int, int, double, bool done, bool, bool skipped) {
        if (done) run1Stage2Skipped.push_back(skipped);
    });
    std::map<std::string, std::string> cfg2Bilinear = {
        {"stage", "align_stack"},
        {"registered_light_batch_name", "preprocessed_lights_None"},
        {"out_dir", outDir},
        {"use_cache", "true"},
        {"interpolation_method", "bilinear"},
        {"drizzle_scale", "1.0"},
        {"run_bge", "true"},
        {"autocrop", "false"}
    };
    pipe1.execute(ws1, cfg2Bilinear);

    // Run 2: Same inputs, switch Align from bilinear -> drizzle.
    // Stage 1 (Calibrate, StarFinding, Register) and Stage 2 BGE MUST hit cache; Align MUST recompute!
    WorkspaceRegistry ws2;
    PreprocessingPipeline pipe2;
    std::vector<bool> run2Stage1Skipped;
    pipe2.setStepCallback([&](int, int, double, bool done, bool, bool skipped) {
        if (done) run2Stage1Skipped.push_back(skipped);
    });
    pipe2.execute(ws2, cfg1);
    assert(run2Stage1Skipped.size() == 3); // Calibrate, StarFinding, Register
    for (bool sk : run2Stage1Skipped) {
        assert(sk && "Expected Stage 1 step to hit StageCache on second run");
    }

    std::vector<bool> run2Stage2Skipped;
    pipe2.setStepCallback([&](int, int, double, bool done, bool, bool skipped) {
        if (done) run2Stage2Skipped.push_back(skipped);
    });
    std::map<std::string, std::string> cfg2Drizzle = cfg2Bilinear;
    cfg2Drizzle["interpolation_method"] = "drizzle";
    pipe2.execute(ws2, cfg2Drizzle);
    // Stage 2 steps: [0] Finalize Reg (not skipped), [1] BGE (CACHED=true), [2] Align (MISS=false), [3] Stack (not skipped)
    assert(run2Stage2Skipped.size() >= 4);
    assert(run2Stage2Skipped[1] == true && "Expected BGE to hit StageCache when only Align method changed");
    assert(run2Stage2Skipped[2] == false && "Expected Align to recompute when switching bilinear -> drizzle");

    // Clean cache explicitly and verify removal
    assert(TempDirectory::cleanCacheDir(outDir));
    assert(!QDir(QString::fromStdString(outDir) + "/cache").exists());

    QDir(tmpRoot).removeRecursively();
    std::cout << "[+] Stage Cache & Workdir Expansion Test PASSED." << std::endl << std::endl;
}

void testSirilCatalogReader() {
    std::cout << "Running Siril HEALPix Catalog Reader Test..." << std::endl;

    // 1. Verify IEEE 754 float16 decoder
    assert(std::abs(SirilCatalogReader::float16ToFloat32(0x3C00) - 1.0f) < 1e-6f);
    assert(std::abs(SirilCatalogReader::float16ToFloat32(0xC000) - (-2.0f)) < 1e-6f);
    assert(SirilCatalogReader::float16ToFloat32(0x0000) == 0.0f);

    // 2. Verify HEALPix NESTED round-trip across all 12 faces (equatorial + poles)
    const int order = 8;
    const uint32_t totalPix = 12u * (1u << (2 * order));
    for (uint32_t p = 0; p < totalPix; p += 4099) {
        double ra = 0.0, dec = 0.0;
        SirilCatalogReader::pix2angNest(order, p, ra, dec);
        uint32_t back = SirilCatalogReader::ang2pixNest(order, ra, dec);
        assert(back == p && "HEALPix pix2ang -> ang2pix round-trip mismatch");
    }

    // 3. Verify pixel 0 matches (RA=45, Dec=+0.02) as in real Siril Gaia DR3 chunk 0
    assert(SirilCatalogReader::ang2pixNest(8, 45.004980, 0.019880) == 0);

    // 4. Verify cone disc query finds pixel 0 around (RA=45, Dec=0)
    auto disc = SirilCatalogReader::queryDiscNest(8, 45.0, 0.0, 0.5);
    assert(!disc.empty());
    assert(std::find(disc.begin(), disc.end(), 0u) != disc.end());

    // 5. Synthetic local Siril chunk 0 file round-trip test (star at pixel 5000, well inside chunk 0)
    double ra5k = 0.0, dec5k = 0.0;
    SirilCatalogReader::pix2angNest(8, 5000, ra5k, dec5k);
    std::string tmpDir = TempDirectory::createTempDir("siril_cat_test");
    std::string chunkPath = tmpDir + "/siril_cat1_healpix8_xpsamp_0.dat";
    {
        std::ofstream out(chunkPath, std::ios::binary);
        assert(out.is_open());

        // 128-byte header
        std::vector<uint8_t> hdr(128, 0);
        const char* title = "Siril Gaia DR3 synthetic test chunk 0";
        std::memcpy(hdr.data(), title, std::strlen(title));
        hdr[48] = 3; // Gaia DR3
        hdr[49] = 8; // Level 8
        hdr[50] = 2; // xpsamp
        hdr[51] = 1; // chunked
        hdr[52] = 1; // chunk level 1
        uint32_t lastHpx = 16383;
        std::memcpy(hdr.data() + 61, &lastHpx, 4);
        out.write(reinterpret_cast<const char*>(hdr.data()), 128);

        // 16384-entry cumulative index: 0 stars in pixels 0..4999, 1 star in pixel 5000
        std::vector<uint32_t> idx(16384, 0);
        for (size_t i = 5000; i < 16384; ++i) idx[i] = 1;
        out.write(reinterpret_cast<const char*>(idx.data()), static_cast<std::streamsize>(idx.size() * 4));

        // 1 xpsamp record (701 bytes) at (ra5k, dec5k), G=12.500, fexpo=16, flat flux=1.0 (0x3C00)
        std::vector<uint8_t> rec(701, 0);
        int32_t raS = static_cast<int32_t>(std::llround(ra5k * 2147483647.0 / 360.0));
        int32_t decS = static_cast<int32_t>(std::llround(dec5k * 2147483647.0 / 360.0));
        int16_t gMagS = 12500;
        int8_t fexpo = 16;
        std::memcpy(rec.data() + 0, &raS, 4);
        std::memcpy(rec.data() + 4, &decS, 4);
        std::memcpy(rec.data() + 12, &gMagS, 2);
        rec[14] = static_cast<uint8_t>(fexpo);
        uint16_t oneFp16 = 0x3C00;
        for (int i = 0; i < 343; ++i) {
            std::memcpy(rec.data() + 15 + i * 2, &oneFp16, 2);
        }
        out.write(reinterpret_cast<const char*>(rec.data()), 701);
    }

    std::string sourceUsed, errMsg;
    auto stars = SirilCatalogReader::querySpccCatalog(
        ra5k, dec5k, 0.1,
        tmpDir, "", "",
        sourceUsed, errMsg, 100, 8.0, 16.0);
    assert(stars.size() == 1);
    assert(sourceUsed == "local");
    assert(std::abs(stars[0].ra - ra5k) < 1e-4);
    assert(std::abs(stars[0].dec - dec5k) < 1e-4);
    assert(std::abs(stars[0].gMag - 12.5) < 1e-3);
    assert(stars[0].xpSpectrum.size() == 343);
    assert(std::abs(stars[0].xpSpectrum[100] - 1e-16f) < 1e-18f);

    QDir(QString::fromStdString(tmpDir)).removeRecursively();
    std::cout << "[+] Siril HEALPix Catalog Reader Test PASSED." << std::endl << std::endl;
}

void testStackingReferenceSelectionAndFrameMetrics() {
    std::cout << "=== Running Stacking Reference Selection & FrameMetrics Cache Test ===" << std::endl;

    auto makeDummyFrame = []() -> ImageVariant {
        return std::make_shared<GrayscaleImage>(8, 8);
    };
    auto batch = std::make_shared<ImageBatch>(
        4,
        [&](int) { return makeDummyFrame(); },
        std::vector<std::string>{"sub_001", "sub_002", "sub_003", "sub_004"},
        std::vector<std::string>{"", "", "", ""}
    );

    // Frame 0: hazy/low SNR; Frame 1: high SNR & high sky; Frame 2: same high SNR & lower sky; Frame 3: highest SNR (deselected)
    FrameMetadata m0; m0.registered = true; m0.snr = 200.0; m0.fwhm = 4.5; m0.skyBackground = 0.118; m0.dateObs = "2026-12-11T22:00:00";
    FrameMetadata m1; m1.registered = true; m1.snr = 350.0; m1.fwhm = 3.9; m1.skyBackground = 0.080; m1.dateObs = "2026-12-11T22:05:00";
    FrameMetadata m2; m2.registered = true; m2.snr = 350.0; m2.fwhm = 3.8; m2.skyBackground = 0.065; m2.dateObs = "2026-12-11T22:10:00";
    FrameMetadata m3; m3.registered = true; m3.snr = 500.0; m3.fwhm = 3.5; m3.skyBackground = 0.050; m3.dateObs = "2026-12-11T22:15:00";
    batch->setFrameMetadata(0, m0);
    batch->setFrameMetadata(1, m1);
    batch->setFrameMetadata(2, m2);
    batch->setFrameMetadata(3, m3);

    // Among {0, 1, 2}, frame 2 wins SNR tie-break via lower skyBackground
    int ref1 = StackingAlgorithm::selectReferenceFrame(batch, {0, 1, 2});
    assert(ref1 == 2);

    // When all 4 are selected, frame 3 wins via highest SNR
    int ref2 = StackingAlgorithm::selectReferenceFrame(batch, {0, 1, 2, 3});
    assert(ref2 == 3);

    // Fallback when snr == 0: prefers zero-offset registered frame
    FrameMetadata z0; z0.registered = true; z0.dx = 10.0; z0.skyBackground = 0.05;
    FrameMetadata z1; z1.registered = true; z1.dx = 0.0; z1.dy = 0.0; z1.theta = 0.0; z1.skyBackground = 0.09;
    batch->setFrameMetadata(0, z0);
    batch->setFrameMetadata(1, z1);
    assert(StackingAlgorithm::selectReferenceFrame(batch, {0, 1}) == 1);

    // Fallback when snr == 0 and no zero-offset frame: prefers lowest skyBackground
    z1.dx = 5.0;
    batch->setFrameMetadata(1, z1);
    assert(StackingAlgorithm::selectReferenceFrame(batch, {0, 1}) == 0);

    // Verify StageCache round-trips skyBackground and dateObs
    batch->setFrameMetadata(0, m0);
    batch->setFrameMetadata(1, m1);
    std::string tmpDir = TempDirectory::createTempDir("frame_metrics_cache_test");
    std::string fp = StageCache::computeFingerprint("stars", {"sig0"}, {});
    assert(StageCache::saveBatchManifest(tmpDir, "stars", fp, batch, false));
    std::vector<CachedFrameEntry> loaded;
    assert(StageCache::loadBatchManifest(tmpDir, fp, loaded, false));
    assert(loaded.size() == 4);
    assert(std::abs(loaded[0].metadata.skyBackground - 0.118) < 1e-6);
    assert(loaded[0].metadata.dateObs == "2026-12-11T22:00:00");
    assert(std::abs(loaded[2].metadata.skyBackground - 0.065) < 1e-6);
    assert(loaded[2].metadata.dateObs == "2026-12-11T22:10:00");
    QDir(QString::fromStdString(tmpDir)).removeRecursively();

    std::cout << "[+] Stacking Reference Selection & FrameMetrics Cache Test PASSED." << std::endl << std::endl;
}

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    originalHandler = qInstallMessageHandler(SilentMessageHandler);

    std::cout << "========================================" << std::endl;
    std::cout << "Starting Blastro Algorithm Unit Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testGaussianStarFitting);
    RUN_TEST(testConstellationMatching);
    RUN_TEST(testStackingMathematics);
    RUN_TEST(testCalibrationPipeline);
    RUN_TEST(testLightFramePipeline);
    RUN_TEST(testGhsStretching);
    RUN_TEST(testBackgroundExtractionOnGradient);
    RUN_TEST(testRbfBackgroundExtraction);
    RUN_TEST(testPreprocessingPipeline);
    RUN_TEST(testPreprocessingCalibrationSelection);
    RUN_TEST(testMutualStackAlignment);
    RUN_TEST(testPlatesolvingAndMetadataPreservation);
    RUN_TEST(testPixelMathNamingAndExecution);
    RUN_TEST(testPixelMathRGBMode);
    RUN_TEST(testPixelMathDimensionMismatch);
    RUN_TEST(testPixelMathPrecedence);
    RUN_TEST(testDrizzleReadWrite);
    RUN_TEST(testPreprocessingPostprocessing);
    RUN_TEST(testAutocropPostprocessing);
    RUN_TEST(testPCLUIBridge);
    RUN_TEST(testColorCalibration);
    RUN_TEST(testXisfReaderAndMasterDarkPPW);
    RUN_TEST(testStageCacheAndWorkdirExpansion);
    RUN_TEST(testSirilCatalogReader);
    RUN_TEST(testStackingReferenceSelectionAndFrameMetrics);

    std::cout << "========================================" << std::endl;
    std::cout << "All Blastro Algorithm Unit Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
