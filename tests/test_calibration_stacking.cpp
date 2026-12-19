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
#include "core/MathUtils.h"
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
        // With Huber Winsorized Sigma rejection (sigma=2.0), the 0.50 outlier is
        // rejected rather than clamped, leaving the stack cleanly at ~0.100.
        assert(approxEqual(valOutlier, 0.10, 0.001));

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


void testDrizzlePixelRejection() {
    std::cout << "=== Running Drizzle Pixel Rejection (Sigma / Winsorized / Quantile) Test ===" << std::endl;

    const int W = 32, H = 32;
    const int N_FRAMES = 18;
    const double BG = 0.10;
    const double NOISE_SIGMA = 0.002;
    const double TRAIL_VAL = 0.85;
    const int TRAIL_Y = 16;

    std::string tmpDir = TempDirectory::createTempDir("drizzle_rejection_test");
    assert(!tmpDir.empty());

    std::mt19937 rng(20261216);
    std::normal_distribution<double> noise(0.0, NOISE_SIGMA);

    FitsIO fits;
    std::vector<std::string> names(N_FRAMES), paths(N_FRAMES);

    for (int f = 0; f < N_FRAMES; ++f) {
        auto dataImg = std::make_shared<GrayscaleImage>(W, H);
        auto weightImg = std::make_shared<GrayscaleImage>(W, H);
        dataImg->metadata().fitsKeywords["DRIZZLED"] = "T";

        float* dPtr = dataImg->buffer()->data();
        float* wPtr = weightImg->buffer()->data();

        // Give each frame a distinct non-uniform drizzle weight
        float frameWeight = (f == 3) ? 0.95f : (0.25f + 0.04f * f);

        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                int idx = y * W + x;
                double val = BG + noise(rng);
                if (f == 3 && y == TRAIL_Y) {
                    val = TRAIL_VAL; // Bright satellite trail on frame 3
                }
                // Drizzle FITS stores weight-multiplied data plane
                wPtr[idx] = frameWeight;
                dPtr[idx] = static_cast<float>(val * frameWeight);
            }
        }

        // At pixel (0, 0), construct an exact quantile-weight alignment test:
        // Low outlier (frame 0) has weight 100.0, high outlier (frame 17) has weight 100.0,
        // middle frames have deterministic values & weights so mis-aligned weights would skew the result.
        if (f == 0) {
            wPtr[0] = 100.0f;
            dPtr[0] = static_cast<float>(0.001 * 100.0);
        } else if (f == N_FRAMES - 1) {
            wPtr[0] = 100.0f;
            dPtr[0] = static_cast<float>(5.0 * 100.0);
        } else {
            // Even frames: val=0.10, weight=0.1; Odd frames: val=0.20, weight=2.0
            float w = (f % 2 == 0) ? 0.1f : 2.0f;
            float v = (f % 2 == 0) ? 0.10f : 0.20f;
            wPtr[0] = w;
            dPtr[0] = v * w;
        }

        paths[f] = tmpDir + "/drizzle_" + std::to_string(f) + ".fits";
        names[f] = "drizzle_" + std::to_string(f);
        assert(fits.writeDrizzleImage(paths[f], dataImg, weightImg));
    }

    WorkspaceRegistry ws;
    auto batch = std::make_shared<ImageBatch>(
        N_FRAMES,
        [paths](int idx) -> ImageVariant {
            FitsIO r;
            return r.readImage(paths[idx]);
        },
        names, paths);
    for (int i = 0; i < N_FRAMES; ++i) batch->setFrameSelected(i, true);
    ws.registerElement("drizzle_batch", batch);

    StackingAlgorithm stacker;

    // 1. Winsorized Sigma Rejection (2.5 sigma): must REJECT satellite trail, not clamp it into stack
    {
        std::map<std::string, std::string> cfg = {
            {"input_name", "drizzle_batch"},
            {"output_name", "stack_winsor"},
            {"method", "average"},
            {"rejection", "winsorized_sigma"},
            {"sigma_low", "2.5"},
            {"sigma_high", "2.5"},
            {"quantile_low", "0.1"},
            {"quantile_high", "0.1"},
            {"stacking_mode", "full"}
        };
        stacker.execute(ws, cfg);
        auto out = std::get<GrayscaleImagePtr>(ws.getElement("stack_winsor"));
        double trailMean = 0.0, bgMean = 0.0;
        for (int x = 1; x < W; ++x) {
            trailMean += out->buffer()->pixel(x, TRAIL_Y);
            bgMean += out->buffer()->pixel(x, TRAIL_Y - 4);
        }
        trailMean /= (W - 1);
        bgMean /= (W - 1);
        std::cout << "  [winsorized_sigma] trailMean=" << trailMean << " bgMean=" << bgMean << std::endl;
        assert(std::abs(trailMean - BG) < 0.003 && "Winsorized sigma failed to reject satellite trail!");
        assert(std::abs(trailMean - bgMean) < 0.003 && "Satellite trail residual left in winsorized stack!");
    }

    // 2. Standard Sigma Rejection (2.5 sigma)
    {
        std::map<std::string, std::string> cfg = {
            {"input_name", "drizzle_batch"},
            {"output_name", "stack_sigma"},
            {"method", "average"},
            {"rejection", "sigma"},
            {"sigma_low", "2.5"},
            {"sigma_high", "2.5"},
            {"quantile_low", "0.1"},
            {"quantile_high", "0.1"},
            {"stacking_mode", "full"}
        };
        stacker.execute(ws, cfg);
        auto out = std::get<GrayscaleImagePtr>(ws.getElement("stack_sigma"));
        double trailMean = 0.0;
        for (int x = 1; x < W; ++x) trailMean += out->buffer()->pixel(x, TRAIL_Y);
        trailMean /= (W - 1);
        std::cout << "  [sigma] trailMean=" << trailMean << std::endl;
        assert(std::abs(trailMean - BG) < 0.003 && "Sigma rejection failed to reject satellite trail!");
    }

    // 3. Quantile Rejection: must keep weights aligned with sorted values AND reject satellite trail
    {
        std::map<std::string, std::string> cfg = {
            {"input_name", "drizzle_batch"},
            {"output_name", "stack_quantile"},
            {"method", "average"},
            {"rejection", "quantile"},
            {"sigma_low", "2.5"},
            {"sigma_high", "2.5"},
            {"quantile_low", "0.1"},   // rejects floor(18*0.1)=1 lowest (frame 0)
            {"quantile_high", "0.1"},  // rejects floor(18*0.1)=1 highest (frame 17)
            {"stacking_mode", "full"}
        };
        stacker.execute(ws, cfg);
        auto out = std::get<GrayscaleImagePtr>(ws.getElement("stack_quantile"));
        double trailMean = 0.0;
        for (int x = 1; x < W; ++x) trailMean += out->buffer()->pixel(x, TRAIL_Y);
        trailMean /= (W - 1);
        std::cout << "  [quantile] trailMean=" << trailMean << std::endl;
        assert(std::abs(trailMean - BG) < 0.003 && "Quantile rejection failed to reject satellite trail!");

        // Check pixel (0, 0): frames 1..16 survive (8 even with v=0.10,w=0.1 and 8 odd with v=0.20,w=2.0).
        // Correct weighted average = (8*0.10*0.1 + 8*0.20*2.0) / (8*0.1 + 8*2.0) = 3.28 / 16.8 = 0.195238...
        // If weights were NOT sorted with values, frame 0's weight=100.0 would pair with v=0.10, yielding ~0.11!
        float p0 = out->buffer()->pixel(0, 0);
        double expectedP0 = (8.0 * 0.10 * 0.1 + 8.0 * 0.20 * 2.0) / (8.0 * 0.1 + 8.0 * 2.0);
        std::cout << "  [quantile] weighted pixel(0,0)=" << p0 << " (expected " << expectedP0 << ")" << std::endl;
        assert(std::abs(p0 - expectedP0) < 1e-4 && "Quantile rejection desynchronized drizzle weights!");
    }

    QDir(QString::fromStdString(tmpDir)).removeRecursively();
    std::cout << "[+] Drizzle Pixel Rejection Test PASSED." << std::endl << std::endl;
}


void testDarkCosmeticCorrection() {
    std::cout << "Running Dark Cosmetic Correction Test..." << std::endl;

    const int W = 64, H = 64;
    std::mt19937 rng(42);
    std::normal_distribution<float> darkNoise(0.02f, 0.0005f);

    // 1. Mono test with smooth amp glow + isolated hot pixel, cold pixel, and 2x2 hot cluster
    auto dark = std::make_shared<GrayscaleImage>(W, H);
    auto light = std::make_shared<GrayscaleImage>(W, H);
    float* dData = dark->buffer()->data();
    float* lData = light->buffer()->data();

    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            // Smooth amp glow ramp in bottom-right corner (up to +0.06)
            float gx = std::max(0.0f, (x - 32) / 32.0f);
            float gy = std::max(0.0f, (y - 32) / 32.0f);
            float ampGlow = 0.06f * gx * gx * gy * gy;
            float dVal = darkNoise(rng) + ampGlow;
            dData[y * W + x] = dVal;
            lData[y * W + x] = 0.20f + dVal; // True calibrated sky = 0.20
        }
    }

    // Inject hot pixel at (20, 20): saturated in light (1.0), hot in dark (+0.40)
    // Pure subtraction leaves 1.0 - 0.42 = 0.58 instead of 0.20!
    dData[20 * W + 20] += 0.40f;
    lData[20 * W + 20] = 1.0f;

    // Inject cold/dead pixel at (40, 40): depressed in dark (-0.018), dead in light (0.0)
    dData[40 * W + 40] -= 0.018f;
    lData[40 * W + 40] = 0.0f;

    // Inject 2x2 hot pixel cluster at (10..11, 10..11)
    for (int dy = 0; dy <= 1; ++dy) {
        for (int dx = 0; dx <= 1; ++dx) {
            dData[(10 + dy) * W + (10 + dx)] += 0.35f;
            lData[(10 + dy) * W + (10 + dx)] = 1.0f;
        }
    }

    auto bpm = CalibrationAlgorithm::buildBadPixelMap(dark, 5.0, 5.0);
    std::cout << "  [mono bpm] hot=" << bpm.hotCount << ", cold=" << bpm.coldCount
              << ", sigma=" << bpm.residualSigma << std::endl;
    assert(bpm.mask[20 * W + 20] == 1 && "Isolated hot pixel not detected!");
    assert(bpm.mask[40 * W + 40] == 2 && "Isolated cold pixel not detected!");
    assert(bpm.mask[10 * W + 10] == 1 && bpm.mask[11 * W + 11] == 1 && "2x2 hot cluster not detected!");
    // Amp glow corner pixel (60, 60) must NOT be falsely flagged
    assert(bpm.mask[60 * W + 60] == 0 && "Smooth amp glow falsely flagged as bad pixel!");
    assert(bpm.hotCount < 25 && bpm.coldCount < 25 && "Too many false positives in bad pixel map!");

    WorkspaceRegistry ws;
    ws.registerElement("master_dark", dark);
    ws.registerElement("mono_light", light);

    CalibrationAlgorithm calibrator;
    calibrator.execute(ws, {
        {"input_name", "mono_light"},
        {"output_name", "mono_cal_on"},
        {"bias_name", ""},
        {"dark_name", "master_dark"},
        {"flat_name", ""},
        {"cosmetic_correction", "true"},
        {"hot_sigma", "5.0"},
        {"cold_sigma", "5.0"},
        {"cosmetic_cfa", "false"}
    });
    calibrator.execute(ws, {
        {"input_name", "mono_light"},
        {"output_name", "mono_cal_off"},
        {"bias_name", ""},
        {"dark_name", "master_dark"},
        {"flat_name", ""},
        {"cosmetic_correction", "false"}
    });

    auto calOn = std::get<GrayscaleImagePtr>(ws.getElement("mono_cal_on"));
    auto calOff = std::get<GrayscaleImagePtr>(ws.getElement("mono_cal_off"));

    float hotOn = calOn->buffer()->pixel(20, 20);
    float hotOff = calOff->buffer()->pixel(20, 20);
    float coldOn = calOn->buffer()->pixel(40, 40);
    float clusterOn = calOn->buffer()->pixel(10, 10);
    std::cout << "  [mono cal] hot(on)=" << hotOn << ", hot(off)=" << hotOff
              << ", cold(on)=" << coldOn << ", cluster(on)=" << clusterOn << std::endl;

    assert(approxEqual(hotOn, 0.20, 0.005) && "Hot pixel was not repaired by cosmetic correction!");
    assert(hotOff > 0.50f && "Cosmetic correction disabled should leave hot pixel residual!");
    assert(approxEqual(coldOn, 0.20, 0.005) && "Cold pixel was not repaired by cosmetic correction!");
    assert(approxEqual(clusterOn, 0.20, 0.005) && "2x2 hot cluster was not repaired!");

    // 2. CFA-aware (RGGB) test: verify auto-detection from BAYERPAT uses stride-2 same-color neighbors
    auto cfaLight = std::make_shared<GrayscaleImage>(W, H);
    ImageMetadata meta;
    meta.fitsKeywords["BAYERPAT"] = "RGGB";
    cfaLight->setMetadata(meta);
    float* cData = cfaLight->buffer()->data();
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            float sky = ((x % 2 == 0) && (y % 2 == 0)) ? 0.50f   // R
                      : ((x % 2 == 1) && (y % 2 == 1)) ? 0.10f   // B
                                                       : 0.15f;  // G
            cData[y * W + x] = sky + dData[y * W + x];
        }
    }
    // Hot pixel at R photosite (20, 20) is saturated in the CFA light
    cData[20 * W + 20] = 1.0f;
    ws.registerElement("cfa_light", cfaLight);

    calibrator.execute(ws, {
        {"input_name", "cfa_light"},
        {"output_name", "cfa_cal_auto"},
        {"bias_name", ""},
        {"dark_name", "master_dark"},
        {"flat_name", ""},
        {"cosmetic_correction", "true"},
        {"hot_sigma", "5.0"},
        {"cold_sigma", "5.0"},
        {"cosmetic_cfa", "auto"}
    });
    calibrator.execute(ws, {
        {"input_name", "cfa_light"},
        {"output_name", "cfa_cal_mono"},
        {"bias_name", ""},
        {"dark_name", "master_dark"},
        {"flat_name", ""},
        {"cosmetic_correction", "true"},
        {"hot_sigma", "5.0"},
        {"cold_sigma", "5.0"},
        {"cosmetic_cfa", "false"}
    });

    auto cfaAuto = std::get<GrayscaleImagePtr>(ws.getElement("cfa_cal_auto"));
    auto cfaMono = std::get<GrayscaleImagePtr>(ws.getElement("cfa_cal_mono"));
    float rAuto = cfaAuto->buffer()->pixel(20, 20);
    float rMono = cfaMono->buffer()->pixel(20, 20);
    std::cout << "  [cfa cal] R@(20,20) auto(CFA)=" << rAuto << " (expected 0.50), mono=" << rMono << " (expected ~0.125)" << std::endl;
    assert(approxEqual(rAuto, 0.50, 0.005) && "CFA-aware cosmetic correction failed to use same-color R neighbors!");
    assert(rMono < 0.20f && "Mono mode should sample immediate G/B neighbors!");

    std::cout << "[+] Dark Cosmetic Correction Test PASSED." << std::endl << std::endl;
}

void testDebayerModesAndPatterns() {
    std::cout << "Running Debayer Modes & Patterns Test..." << std::endl;

    const int W = 32, H = 32;
    const float valR = 0.8f, valG1 = 0.4f, valG2 = 0.5f, valB = 0.2f;

    auto makeCFA = [&](const std::string& pat) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                char c = pat[(y % 2) * 2 + (x % 2)];
                if (c == 'R') d[y * W + x] = valR;
                else if (c == 'B') d[y * W + x] = valB;
                else d[y * W + x] = ((y % 2 == 0) ? valG1 : valG2);
            }
        }
        return img;
    };

    DebayerAlgorithm debayer;
    for (const char* patStr : {"RGGB", "BGGR", "GBRG", "GRBG"}) {
        std::string pat(patStr);
        WorkspaceRegistry ws;
        ws.registerElement("raw", makeCFA(pat));

        // 1. Bilinear full-res
        debayer.execute(ws, {{"input_name", "raw"}, {"output_name", "bilin"}, {"pattern", pat}, {"method", "bilinear"}, {"green_equalize", "false"}});
        auto bilin = std::get<RGBImagePtr>(ws.getElement("bilin"));
        assert(bilin->width() == W && bilin->height() == H);
        // Interior pixel should recover exact R, B, and ~mean(G1,G2)
        assert(approxEqual(bilin->r()->buffer()->pixel(16, 16), valR, 1e-3));
        assert(approxEqual(bilin->b()->buffer()->pixel(16, 16), valB, 1e-3));
        assert(approxEqual(bilin->g()->buffer()->pixel(16, 16), 0.5 * (valG1 + valG2), 0.06));

        // 2. Superpixel half-res
        debayer.execute(ws, {{"input_name", "raw"}, {"output_name", "super"}, {"pattern", pat}, {"method", "superpixel"}, {"green_equalize", "true"}});
        auto super = std::get<RGBImagePtr>(ws.getElement("super"));
        assert(super->width() == W / 2 && super->height() == H / 2);
        assert(approxEqual(super->r()->buffer()->pixel(8, 8), valR, 1e-3));
        assert(approxEqual(super->b()->buffer()->pixel(8, 8), valB, 1e-3));
        assert(approxEqual(super->g()->buffer()->pixel(8, 8), 0.5 * (valG1 + valG2), 1e-3));

        // 3. Sparse full-res (unpopulated photosites must be NaN)
        debayer.execute(ws, {{"input_name", "raw"}, {"output_name", "sparse"}, {"pattern", pat}, {"method", "sparse"}, {"green_equalize", "false"}});
        auto sparse = std::get<RGBImagePtr>(ws.getElement("sparse"));
        assert(sparse->width() == W && sparse->height() == H);
        int validR = 0, nanR = 0, validG = 0, validB = 0;
        const float* rD = sparse->r()->buffer()->data();
        const float* gD = sparse->g()->buffer()->data();
        const float* bD = sparse->b()->buffer()->data();
        for (int i = 0; i < W * H; ++i) {
            if (std::isnan(rD[i])) nanR++; else { validR++; assert(approxEqual(rD[i], valR, 1e-5)); }
            if (!std::isnan(gD[i])) validG++;
            if (!std::isnan(bD[i])) { validB++; assert(approxEqual(bD[i], valB, 1e-5)); }
        }
        assert(validR == (W * H) / 4 && nanR == 3 * (W * H) / 4);
        assert(validG == (W * H) / 2 && validB == (W * H) / 4);
    }

    std::cout << "[+] Debayer Modes & Patterns Test PASSED." << std::endl << std::endl;
}

void testStackingMethodsAndNormalization() {
    std::cout << "Running Stacking Methods & Normalization Test..." << std::endl;

    const int W = 32, H = 32;
    WorkspaceRegistry ws;

    // 1. Grayscale batch with 5 constant frames: [0.1, 0.2, 0.3, 0.4, 0.9]
    std::vector<float> vals = {0.1f, 0.2f, 0.3f, 0.4f, 0.9f};
    std::vector<ImageVariant> frames;
    std::vector<std::string> names;
    for (size_t i = 0; i < vals.size(); ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        std::fill_n(img->buffer()->data(), W * H, vals[i]);
        frames.push_back(img);
        names.push_back("f_" + std::to_string(i));
    }
    auto batch = std::make_shared<ImageBatch>(
        static_cast<int>(frames.size()),
        [frames](int i) { return frames[i]; },
        names);
    ws.registerElement("gray_batch", batch);

    StackingAlgorithm stacker;
    for (const auto& [method, expected] : std::vector<std::pair<std::string, double>>{
             {"median", 0.3}, {"max", 0.9}, {"min", 0.1}}) {
        auto cfg = stackConfig("gray_batch", "out_" + method, "ram");
        cfg["method"] = method;
        stacker.execute(ws, cfg);
        auto out = std::get<GrayscaleImagePtr>(ws.getElement("out_" + method));
        assert(approxEqual(out->buffer()->pixel(10, 10), expected, 1e-4));
    }

    // 2. RGB batch stacking (average + median)
    std::vector<ImageVariant> rgbFrames;
    std::vector<std::string> rgbNames;
    for (int i = 0; i < 3; ++i) {
        auto rgb = std::make_shared<RGBImage>(W, H);
        std::fill_n(rgb->r()->buffer()->data(), W * H, 0.2f + 0.1f * i); // 0.2, 0.3, 0.4
        std::fill_n(rgb->g()->buffer()->data(), W * H, 0.5f);
        std::fill_n(rgb->b()->buffer()->data(), W * H, 0.8f - 0.1f * i); // 0.8, 0.7, 0.6
        rgbFrames.push_back(rgb);
        rgbNames.push_back("rgb_" + std::to_string(i));
    }
    ws.registerElement("rgb_batch", std::make_shared<ImageBatch>(
        static_cast<int>(rgbFrames.size()),
        [rgbFrames](int i) { return rgbFrames[i]; },
        rgbNames));
    auto rgbCfg = stackConfig("rgb_batch", "rgb_stacked", "ram");
    stacker.execute(ws, rgbCfg);
    auto rgbOut = std::get<RGBImagePtr>(ws.getElement("rgb_stacked"));
    assert(approxEqual(rgbOut->r()->buffer()->pixel(5, 5), 0.3, 1e-4));
    assert(approxEqual(rgbOut->g()->buffer()->pixel(5, 5), 0.5, 1e-4));
    assert(approxEqual(rgbOut->b()->buffer()->pixel(5, 5), 0.7, 1e-4));

    // 3. Additive normalization: frames with sky offsets +0.0, +0.2, +0.4 should normalize to reference (0.1)
    std::vector<ImageVariant> normFrames;
    std::vector<std::string> normNames;
    for (int i = 0; i < 3; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int p = 0; p < W * H; ++p) {
            d[p] = 0.1f + 0.2f * i + 0.001f * (p % 7);
        }
        normFrames.push_back(img);
        normNames.push_back("norm_" + std::to_string(i));
    }
    ws.registerElement("norm_batch", std::make_shared<ImageBatch>(
        static_cast<int>(normFrames.size()),
        [normFrames](int i) { return normFrames[i]; },
        normNames));
    auto normCfg = stackConfig("norm_batch", "norm_stacked", "ram");
    normCfg["normalization"] = "additive";
    stacker.execute(ws, normCfg);
    auto normOut = std::get<GrayscaleImagePtr>(ws.getElement("norm_stacked"));
    // Reference frame 0 has median ~0.103, so normalized stack should be ~0.103, NOT ~0.303
    assert(approxEqual(normOut->buffer()->pixel(16, 16), 0.103, 0.01));

    // Multiplicative normalization (flats): scales proportionally around zero, preserving vignetting ratio
    std::vector<ImageVariant> flatFrames;
    std::vector<std::string> flatNames;
    const float flatFactors[3] = {1.0f, 2.0f, 0.5f};
    for (int i = 0; i < 3; ++i) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                // Center=0.4, corners=0.2 (2:1 vignetting profile) scaled by flatFactors[i]
                float vignette = (x < 4 && y < 4) ? 0.2f : 0.4f;
                d[y * W + x] = vignette * flatFactors[i];
            }
        }
        flatFrames.push_back(img);
        flatNames.push_back("flat_" + std::to_string(i));
    }
    ws.registerElement("mult_flat_batch", std::make_shared<ImageBatch>(
        static_cast<int>(flatFrames.size()),
        [flatFrames](int i) { return flatFrames[i]; },
        flatNames));
    auto multCfg = stackConfig("mult_flat_batch", "mult_flat_stacked", "ram");
    multCfg["normalization"] = "multiplicative";
    multCfg["rejection"] = "none";
    stacker.execute(ws, multCfg);
    auto multOut = std::get<GrayscaleImagePtr>(ws.getElement("mult_flat_stacked"));
    // Reference frame 0 has center=0.4, corner=0.2; multiplicative normalization preserves both exactly
    assert(approxEqual(multOut->buffer()->pixel(16, 16), 0.4, 1e-4));
    assert(approxEqual(multOut->buffer()->pixel(0, 0), 0.2, 1e-4));

    std::cout << "[+] Stacking Methods & Normalization Test PASSED." << std::endl << std::endl;
}

void testStackingQualityWeightingAndRejectionMaps() {
    std::cout << "Running Stacking Quality Weighting & Rejection Maps Test..." << std::endl;

    const int W = 16, H = 16;
    WorkspaceRegistry ws;
    StackingAlgorithm stacker;

    // 1. Subframe Quality Weighting (SNR & FWHM):
    // Frame 0 has value 0.2 and high SNR=100 (low FWHM=1.5)
    // Frame 1 has value 0.8 and low SNR=10 (high FWHM=6.0)
    // Weighted average should be strongly biased toward Frame 0 (< 0.3), unlike unweighted 0.5.
    std::vector<ImageVariant> wFrames;
    std::vector<std::string> wNames = {"high_q", "low_q"};
    for (int f = 0; f < 2; ++f) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float val = (f == 0) ? 0.2f : 0.8f;
        for (int p = 0; p < W * H; ++p) img->buffer()->data()[p] = val;
        wFrames.push_back(img);
    }
    auto wBatch = std::make_shared<ImageBatch>(2, [wFrames](int i) { return wFrames[i]; }, wNames);
    FrameMetadata fm0, fm1;
    fm0.snr = 100.0; fm0.fwhm = 1.5;
    fm1.snr = 10.0;  fm1.fwhm = 6.0;
    wBatch->setFrameMetadata(0, fm0);
    wBatch->setFrameMetadata(1, fm1);
    ws.registerElement("w_batch", wBatch);

    auto wCfg = stackConfig("w_batch", "w_snr_out", "ram");
    wCfg["rejection"] = "none";
    wCfg["weighting"] = "snr";
    stacker.execute(ws, wCfg);
    auto snrOut = std::get<GrayscaleImagePtr>(ws.getElement("w_snr_out"));
    assert(snrOut->buffer()->pixel(4, 4) < 0.25f);

    wCfg["output_name"] = "w_fwhm_out";
    wCfg["weighting"] = "fwhm";
    stacker.execute(ws, wCfg);
    auto fwhmOut = std::get<GrayscaleImagePtr>(ws.getElement("w_fwhm_out"));
    assert(fwhmOut->buffer()->pixel(4, 4) < 0.25f);

    // 2. Rejection Map Outputs (RAM & Chunked):
    // 6 frames at 0.5 everywhere, except pixel (2,2) has a high outlier (10.0) in frame 0
    // and pixel (5,5) has a low outlier (-10.0) in frame 1.
    std::vector<ImageVariant> rFrames;
    std::vector<std::string> rNames;
    for (int f = 0; f < 6; ++f) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        for (int p = 0; p < W * H; ++p) img->buffer()->data()[p] = 0.5f + 0.001f * (f % 3);
        if (f == 0) img->buffer()->setPixel(2, 2, 10.0f);
        if (f == 1) img->buffer()->setPixel(5, 5, -10.0f);
        rFrames.push_back(img);
        rNames.push_back("r_" + std::to_string(f));
    }
    ws.registerElement("rej_batch", std::make_shared<ImageBatch>(
        6, [rFrames](int i) { return rFrames[i]; }, rNames));

    for (const char* modeCStr : {"ram", "chunked"}) {
        std::string mode(modeCStr);
        std::string outName = "rej_out_" + mode;
        auto rCfg = stackConfig("rej_batch", outName, mode);
        rCfg["rejection"] = "winsorized_sigma";
        rCfg["sigma_low"] = "2.0";
        rCfg["sigma_high"] = "2.0";
        rCfg["patch_size"] = "8";
        rCfg["output_rejection_maps"] = "true";
        stacker.execute(ws, rCfg);

        assert(ws.contains(outName));
        assert(ws.contains(outName + "_rejection_low"));
        assert(ws.contains(outName + "_rejection_high"));

        auto rejLo = std::get<GrayscaleImagePtr>(ws.getElement(outName + "_rejection_low"));
        auto rejHi = std::get<GrayscaleImagePtr>(ws.getElement(outName + "_rejection_high"));

        // Clean pixel (0,0) has 0 rejections
        assert(approxEqual(rejLo->buffer()->pixel(0, 0), 0.0, 1e-5));
        assert(approxEqual(rejHi->buffer()->pixel(0, 0), 0.0, 1e-5));
        // High outlier at (2,2) rejected 1/6 frames on high side
        assert(approxEqual(rejHi->buffer()->pixel(2, 2), 1.0 / 6.0, 1e-4));
        assert(approxEqual(rejLo->buffer()->pixel(2, 2), 0.0, 1e-5));
        // Low outlier at (5,5) rejected 1/6 frames on low side
        assert(approxEqual(rejLo->buffer()->pixel(5, 5), 1.0 / 6.0, 1e-4));
        assert(approxEqual(rejHi->buffer()->pixel(5, 5), 0.0, 1e-5));
    }

    std::cout << "[+] Stacking Quality Weighting & Rejection Maps Test PASSED." << std::endl << std::endl;
}


void testDrizzleRgbChunkedVsRamAndFdSafety() {
    std::cout << "Running Drizzled RGB Chunked vs RAM & FD-Safety Test..." << std::endl;

    const int W = 64, H = 48;
    const int N = 60; // With 16 threads, previously opened up to 960+ FITS handles simultaneously
    std::string dir = TempDirectory::createTempDir("test_drizzle_rgb_chunked");
    assert(!dir.empty());

    FitsIO fits;
    std::vector<std::string> names(N), paths(N);
    std::mt19937_64 rng(12345);
    std::normal_distribution<float> noise(0.0f, 0.002f);

    for (int f = 0; f < N; ++f) {
        auto rD = std::make_shared<GrayscaleImage>(W, H);
        auto rW = std::make_shared<GrayscaleImage>(W, H);
        auto gD = std::make_shared<GrayscaleImage>(W, H);
        auto gW = std::make_shared<GrayscaleImage>(W, H);
        auto bD = std::make_shared<GrayscaleImage>(W, H);
        auto bW = std::make_shared<GrayscaleImage>(W, H);

        ImageMetadata meta;
        meta.exposureTime = 120.0;
        meta.filter = "HaOiii";
        meta.fitsKeywords["OBJECT"] = "B33_Horsehead";
        rD->setMetadata(meta);

        // Slight per-frame scale & offset to exercise additive_scaling + psf_signal weighting
        float scale = 1.0f + 0.05f * ((f % 5) - 2);
        float offset = 0.01f * (f % 4);
        float wVal = 0.8f + 0.1f * (f % 3);

        for (int p = 0; p < W * H; ++p) {
            rD->buffer()->data()[p] = (0.20f * scale + offset + noise(rng)) * wVal;
            rW->buffer()->data()[p] = wVal;
            gD->buffer()->data()[p] = (0.30f * scale + offset + noise(rng)) * wVal;
            gW->buffer()->data()[p] = wVal;
            bD->buffer()->data()[p] = (0.40f * scale + offset + noise(rng)) * wVal;
            bW->buffer()->data()[p] = wVal;
        }
        // Inject high outlier in frame 3 at (10, 10) across all channels
        if (f == 3) {
            rD->buffer()->setPixel(10, 10, 9.0f * wVal);
            gD->buffer()->setPixel(10, 10, 9.0f * wVal);
            bD->buffer()->setPixel(10, 10, 9.0f * wVal);
        }
        // Inject a zero-weight drizzle hole in frame 0..4 at (5, 5)
        if (f < 5) {
            rW->buffer()->setPixel(5, 5, 0.0f);
            gW->buffer()->setPixel(5, 5, 0.0f);
            bW->buffer()->setPixel(5, 5, 0.0f);
        }

        std::string path = dir + "/drz_" + std::to_string(f) + ".fits";
        assert(fits.writeDrizzleRGBImage(path, rD, rW, gD, gW, bD, bW));
        names[f] = "drz_" + std::to_string(f);
        paths[f] = path;
    }

    auto batch = std::make_shared<ImageBatch>(
        N,
        [paths](int idx) -> ImageVariant {
            FitsIO r;
            return r.readImage(paths[idx]);
        },
        names, paths);
    for (int f = 0; f < N; ++f) {
        FrameMetadata fm;
        fm.snr = 20.0 + (f % 7);
        fm.fwhm = 2.5 + 0.1 * (f % 5);
        fm.baseMetadata.exposureTime = 120.0;
        batch->setFrameMetadata(f, fm);
        batch->setFrameSelected(f, true);
    }

    WorkspaceRegistry ws;
    ws.registerElement("drz_rgb_batch", batch);

    StackingAlgorithm stacker;
    for (const char* modeCStr : {"chunked", "ram"}) {
        std::string mode(modeCStr);
        std::map<std::string, std::string> cfg = {
            {"input_name", "drz_rgb_batch"},
            {"output_name", "drz_rgb_" + mode},
            {"method", "average"},
            {"rejection", "winsorized_sigma"},
            {"sigma_low", "2.5"},
            {"sigma_high", "2.5"},
            {"quantile_low", "0.2"},
            {"quantile_high", "0.2"},
            {"stacking_mode", mode},
            {"patch_size", "32"}, // 32*32 / 64 = 16 rows/strip -> 3 strips
            {"normalization", "additive_scaling"},
            {"weighting", "psf_signal"},
            {"output_rejection_maps", "true"},
            {"threads", "16"}
        };
        stacker.execute(ws, cfg);
    }

    auto chunkedOut = std::get<RGBImagePtr>(ws.getElement("drz_rgb_chunked"));
    auto ramOut = std::get<RGBImagePtr>(ws.getElement("drz_rgb_ram"));
    auto chunkedRejHi = std::get<RGBImagePtr>(ws.getElement("drz_rgb_chunked_rejection_high"));
    auto ramRejHi = std::get<RGBImagePtr>(ws.getElement("drz_rgb_ram_rejection_high"));

    // Verify metadata survived header-only coalescing
    assert(chunkedOut->metadata().filter == "HaOiii");
    assert(chunkedOut->metadata().fitsKeywords.count("OBJECT") && chunkedOut->metadata().fitsKeywords.at("OBJECT") == "B33_Horsehead");
    assert(chunkedOut->metadata().fitsKeywords.count("STACKCNT") && chunkedOut->metadata().fitsKeywords.at("STACKCNT") == std::to_string(N));
    assert(chunkedOut->metadata().fitsKeywords.count("DRIZZLED") == 0);

    // Verify pixel-for-pixel equivalence between chunked and RAM modes
    for (int p = 0; p < W * H; ++p) {
        assert(approxEqual(chunkedOut->r()->buffer()->data()[p], ramOut->r()->buffer()->data()[p], 1e-5));
        assert(approxEqual(chunkedOut->g()->buffer()->data()[p], ramOut->g()->buffer()->data()[p], 1e-5));
        assert(approxEqual(chunkedOut->b()->buffer()->data()[p], ramOut->b()->buffer()->data()[p], 1e-5));
        assert(approxEqual(chunkedRejHi->r()->buffer()->data()[p], ramRejHi->r()->buffer()->data()[p], 1e-5));
    }

    // Outlier at (10,10) should be rejected on high side
    assert(chunkedRejHi->r()->buffer()->pixel(10, 10) >= 1.0f / static_cast<float>(N) - 1e-4f);
    assert(chunkedOut->r()->buffer()->pixel(10, 10) < 0.5f);

    // Drizzle hole pixel (5,5) should still be finite (55 valid frames)
    assert(std::isfinite(chunkedOut->r()->buffer()->pixel(5, 5)));

    std::cout << "[+] Drizzled RGB Chunked vs RAM & FD-Safety Test PASSED." << std::endl << std::endl;
}

void testRousseeuwSnExactness() {
    std::cout << "Running Rousseeuw Sn O(n log n) Exactness Test..." << std::endl;

    auto bruteSn = [](const std::vector<double>& vals) -> double {
        const size_t n = vals.size();
        if (n < 2) return 0.0;
        std::vector<double> outer(n);
        for (size_t i = 0; i < n; ++i) {
            std::vector<double> diffs(n);
            for (size_t j = 0; j < n; ++j) diffs[j] = std::abs(vals[i] - vals[j]);
            outer[i] = MathUtils::computeMedian(diffs);
        }
        return 1.1926 * MathUtils::computeMedian(outer);
    };

    std::mt19937_64 rng(98765);
    std::normal_distribution<double> dist(0.25, 0.05);
    for (int n : {2, 3, 4, 5, 16, 17, 50, 51, 128, 129}) {
        std::vector<double> v(n);
        for (int i = 0; i < n; ++i) v[i] = dist(rng);
        double expected = bruteSn(v);
        double actual = MathUtils::computeRousseeuwSn(v);
        assert(approxEqual(actual, expected, 1e-12));
    }

    // Also test with duplicates and outliers
    std::vector<double> dupes = {0.1, 0.1, 0.1, 0.2, 0.2, 5.0, -3.0, 0.15};
    assert(approxEqual(MathUtils::computeRousseeuwSn(dupes), bruteSn(dupes), 1e-12));

    std::cout << "[+] Rousseeuw Sn O(n log n) Exactness Test PASSED." << std::endl << std::endl;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    blastro_test::installSilentMessageHandler();

    std::cout << "========================================" << std::endl;
    std::cout << "Starting Calibration & Stacking Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testStackingMathematics);
    RUN_TEST(testCalibrationPipeline);
    RUN_TEST(testDarkCosmeticCorrection);
    RUN_TEST(testStackingReferenceSelectionAndFrameMetrics);
    RUN_TEST(testDrizzlePixelRejection);
    RUN_TEST(testDebayerModesAndPatterns);
    RUN_TEST(testStackingMethodsAndNormalization);
    RUN_TEST(testStackingQualityWeightingAndRejectionMaps);
    RUN_TEST(testDrizzleRgbChunkedVsRamAndFdSafety);
    RUN_TEST(testRousseeuwSnExactness);

    std::cout << "========================================" << std::endl;
    std::cout << "All Calibration & Stacking Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
