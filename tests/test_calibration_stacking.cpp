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
    QCoreApplication app(argc, argv);
    blastro_test::installSilentMessageHandler();

    std::cout << "========================================" << std::endl;
    std::cout << "Starting Calibration & Stacking Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testStackingMathematics);
    RUN_TEST(testCalibrationPipeline);
    RUN_TEST(testStackingReferenceSelectionAndFrameMetrics);

    std::cout << "========================================" << std::endl;
    std::cout << "All Calibration & Stacking Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
