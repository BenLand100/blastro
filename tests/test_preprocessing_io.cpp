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
#include "core/MathUtils.h"
#include "algorithms/BackgroundExtractionAlgorithm.h"
#include "algorithms/StretchingAlgorithm.h"
#include "algorithms/PreprocessingPipeline.h"
#include "algorithms/StretchingAlgorithmWrapper.h"
#include "core/OperationHistory.h"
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
#include "core/ProjectDataSerializer.h"
#include "core/Logger.h"
#include "io/FitsIO.h"
#include "io/XisfIO.h"
#include "io/TiffIO.h"
#include "io/QtImageIO.h"
#include "io/ImageReader.h"
#include <fitsio.h>
#include <QUuid>
#include <QtEndian>
#include <cstdint>
#include <atomic>
#include <thread>
#include <limits>
#include <memory>
#include <random>
#include <fstream>

using namespace blastro;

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

void testCFASparseDrizzlePipeline() {
    std::cout << "Running CFA Sparse Drizzle Pipeline End-to-End Test..." << std::endl;

    QString tmpRoot = QDir::temp().filePath("blastro_test_cfa_drizzle_" + QString::number(QCoreApplication::applicationPid()));
    QDir(tmpRoot).removeRecursively();
    QDir().mkpath(tmpRoot);
    std::string dir = tmpRoot.toStdString();
    std::string outDir = dir + "/process";

    const int w = 128, h = 128;
    // 14 well-separated stars for reliable constellation matching
    struct SyntheticStar { double x, y, peak; };
    const std::vector<SyntheticStar> stars = {
        {24.0, 22.0, 0.55}, {62.0, 20.0, 0.60}, {102.0, 26.0, 0.50},
        {30.0, 48.0, 0.58}, {76.0, 44.0, 0.65}, {108.0, 54.0, 0.52},
        {22.0, 76.0, 0.62}, {56.0, 72.0, 0.70}, {94.0, 78.0, 0.56},
        {34.0, 102.0, 0.54}, {70.0, 100.0, 0.64}, {104.0, 104.0, 0.58},
        {44.0, 32.0, 0.48}, {86.0, 60.0, 0.52}
    };

    // 8 dithered offsets covering all Bayer phases + sub-pixel shifts
    const std::vector<std::pair<double, double>> dithers = {
        {0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}, {1.0, 1.0},
        {0.5, 0.5}, {1.5, 0.5}, {0.5, 1.5}, {1.5, 1.5}
    };

    const double bgR = 0.10, bgG = 0.20, bgB = 0.05;
    FitsIO fits;
    std::string lightPathsJoined;

    for (size_t f = 0; f < dithers.size(); ++f) {
        auto img = std::make_shared<GrayscaleImage>(w, h);
        float* data = img->buffer()->data();
        const double dx = dithers[f].first;
        const double dy = dithers[f].second;

        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int px = x & 1, py = y & 1;
                // RGGB pattern: (0,0)=R, (1,0)=G, (0,1)=G, (1,1)=B
                double base = (px == 0 && py == 0) ? bgR : ((px == 1 && py == 1) ? bgB : bgG);
                // Add slight linear sky gradient to exercise CFA-aware BGE
                double grad = 0.02 * (static_cast<double>(x) / w - 0.5) + 0.015 * (static_cast<double>(y) / h - 0.5);
                double val = base + grad;

                // Evaluate stars in frame coordinates (shifted by -dx, -dy so transform is +dx, +dy)
                for (const auto& s : stars) {
                    double sx = s.x - dx;
                    double sy = s.y - dy;
                    double r2 = (x - sx) * (x - sx) + (y - sy) * (y - sy);
                    if (r2 < 64.0) {
                        double cScale = (px == 0 && py == 0) ? 0.9 : ((px == 1 && py == 1) ? 0.6 : 1.0);
                        val += s.peak * cScale * std::exp(-r2 / (2.0 * 1.6 * 1.6));
                    }
                }
                data[y * w + x] = static_cast<float>(val);
            }
        }
        img->metadata().exposureTime = 60.0;
        img->metadata().filter = "OSC";
        img->metadata().fitsKeywords["IMAGETYP"] = "Light";
        img->metadata().fitsKeywords["BAYERPAT"] = "RGGB";

        std::string path = dir + "/cfa_light_" + std::to_string(f) + ".fits";
        assert(fits.writeImage(path, img));
        if (!lightPathsJoined.empty()) lightPathsJoined += ";";
        lightPathsJoined += path;
    }

    // Verify planned steps skip Debayer when cfa_drizzle=true
    std::map<std::string, std::string> cfg1 = {
        {"stage", "calibrate_register"},
        {"light_files", lightPathsJoined},
        {"out_dir", outDir},
        {"out_prefix", "cfa_test"},
        {"use_cache", "false"},
        {"debayer", "true"},
        {"cfa_drizzle", "true"},
        {"bayer_pattern", "RGGB"},
        {"star_min_snr", "4.0"},
        {"star_min_fwhm", "1.0"},
        {"star_detection_method", "adaptive"},
        {"transformation_model", "rigid"}
    };
    auto planned = PreprocessingPipeline::getPlannedSteps(cfg1);
    for (const auto& step : planned) {
        assert(step.find("Debayer Lights") == std::string::npos && "CFA Sparse Drizzle must skip Debayer step");
    }

    // Run Stage 1
    WorkspaceRegistry ws;
    PreprocessingPipeline pipe;
    pipe.execute(ws, cfg1);

    std::string regBatchName = "cfa_test_preprocessed_lights_OSC";
    assert(ws.contains(regBatchName));
    auto regBatch = std::get<ImageBatchPtr>(ws.getElement(regBatchName));
    assert(regBatch && regBatch->count() == static_cast<int>(dithers.size()));

    // Verify frames remained un-debayered Grayscale and all registered cleanly
    ImageVariant firstFrame = regBatch->getImage(0);
    assert(std::holds_alternative<GrayscaleImagePtr>(firstFrame) && "CFA Sparse Drizzle Stage 1 must keep raw Grayscale frames");
    int registeredCount = 0;
    for (int i = 0; i < regBatch->count(); ++i) {
        if (regBatch->frameMetadata(i).registered) ++registeredCount;
    }
    assert(registeredCount == static_cast<int>(dithers.size()) && "Expected all dithered raw CFA frames to register");

    // Run Stage 2 (CFA-aware BGE + CFA Sparse Drizzle + Drizzle-weighted Stacking + Autocrop)
    std::map<std::string, std::string> cfg2 = {
        {"stage", "align_stack"},
        {"registered_light_batch_name", regBatchName},
        {"out_dir", outDir},
        {"out_prefix", "cfa_test"},
        {"use_cache", "false"},
        {"interpolation_method", "drizzle"},
        {"cfa_drizzle", "true"},
        {"bayer_pattern", "RGGB"},
        {"drizzle_scale", "1.0"},
        {"drop_shrink", "0.9"},
        {"run_bge", "true"},
        {"bge_poly_order", "1"},
        {"bge_grid_cols", "6"},
        {"bge_grid_rows", "6"},
        {"light_stack_method", "average"},
        {"light_rejection", "none"},
        {"scale_additive", "true"},
        {"scale_multiplicative", "true"},
        {"autocrop", "true"}
    };
    pipe.execute(ws, cfg2);

    std::string masterName = "cfa_test_preprocessed_lights_OSC_stacked";
    assert(ws.contains(masterName));
    WorkspaceElement masterElem = ws.getElement(masterName);
    assert(std::holds_alternative<RGBImagePtr>(masterElem) && "CFA Sparse Drizzle output master must be RGB");
    auto master = std::get<RGBImagePtr>(masterElem);
    assert(master->width() > 80 && master->height() > 80);
    assert(master->metadata().fitsKeywords.count("BAYERPAT") == 0 && "RGB master must not retain BAYERPAT");

    // Verify no NaNs in autocropped interior and accurate channel-isolated sky backgrounds
    int nanCount = 0;
    const int mw = master->width(), mh = master->height();
    for (int i = 0; i < mw * mh; ++i) {
        if (std::isnan(master->r()->buffer()->data()[i]) ||
            std::isnan(master->g()->buffer()->data()[i]) ||
            std::isnan(master->b()->buffer()->data()[i])) {
            ++nanCount;
        }
    }
    assert(nanCount == 0 && "Expected zero NaNs in autocropped 8-frame dithered CFA sparse drizzle master");

    double medR = 0, snR = 0, medG = 0, snG = 0, medB = 0, snB = 0;
    MathUtils::estimateImageStats(master->r()->buffer()->data(), mw * mh, medR, snR, 2000);
    MathUtils::estimateImageStats(master->g()->buffer()->data(), mw * mh, medG, snG, 2000);
    MathUtils::estimateImageStats(master->b()->buffer()->data(), mw * mh, medB, snB, 2000);
    std::cout << "  CFA Sparse Drizzle Master medians: R=" << medR << ", G=" << medG << ", B=" << medB << std::endl;
    assert(std::abs(medR - bgR) < 0.015 && "R channel median drifted or bled from G/B");
    assert(std::abs(medG - bgG) < 0.015 && "G channel median drifted or bled from R/B");
    assert(std::abs(medB - bgB) < 0.015 && "B channel median drifted or bled from R/G");

    QDir(tmpRoot).removeRecursively();
    std::cout << "[+] CFA Sparse Drizzle Pipeline End-to-End Test PASSED." << std::endl << std::endl;
}

void testOperationHistoryFitsAndWorkflow() {
    std::cout << "Running OperationHistory, FITS Serialization & Workflow Compilation Test..." << std::endl;

    // 1. OperationHistory timeline: push, undo, redo, branch truncation, rollback
    OperationHistory hist;
    assert(hist.empty() && !hist.canUndo() && !hist.canRedo());

    hist.push(OperationRecord::makeImageOp("flip_vertical"));
    hist.push(OperationRecord::makeAlgorithm("BackgroundExtraction", {
        {"method", "RBF"}, {"rbf_smoothing", "0.10"}, {"grid_size", "12"}
    }));
    QJsonObject stretchState;
    stretchState["mode"] = 1; // GHS
    stretchState["sp_point"] = QJsonArray{0.15, 0.5, 0.5, 0.5, 0.5, 0.5};
    stretchState["stretch_factor"] = QJsonArray{2.5, 0.0, 0.0, 0.0, 0.0, 0.0};
    stretchState["shadow_protect"] = QJsonArray{0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    stretchState["highlight_protect"] = QJsonArray{1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
    hist.push(OperationRecord::makeAlgorithm("Stretching", {{"mode", "ghs"}}, stretchState));

    assert(hist.size() == 3 && hist.cursor() == 3);
    hist.stepUndo();
    assert(hist.cursor() == 2 && hist.canRedo());
    assert(hist.lastApplied()->name == "BackgroundExtraction");
    assert(hist.nextRedo()->name == "Stretching");

    // Pushing after undo truncates redo tail
    hist.push(OperationRecord::makeImageOp("crop", {{"x", "4"}, {"y", "4"}, {"width", "24"}, {"height", "24"}}));
    assert(hist.size() == 3 && hist.cursor() == 3 && !hist.canRedo());

    // Rollback removes last pushed op
    hist.push(OperationRecord::makeImageOp("rotate_180"));
    assert(hist.size() == 4);
    hist.rollbackLast();
    assert(hist.size() == 3 && hist.cursor() == 3);

    // Put the Stretching op back so we test structured state round-trip in FITS
    hist.push(OperationRecord::makeAlgorithm("Stretching", {{"mode", "ghs"}}, stretchState));
    assert(hist.cursor() == 4);

    // 2. FITS write/read round-trip (Primary HDU HISTORY cards + BLASTR0_HISTORY extension HDU)
    QString tmpDir = QDir::temp().filePath("blastro_hist_fits_test_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    QDir().mkpath(tmpDir);

    auto img = std::make_shared<RGBImage>(32, 32);
    for (int i = 0; i < 32 * 32; ++i) {
        img->r()->buffer()->data()[i] = 0.1f + 0.0005f * static_cast<float>(i);
        img->g()->buffer()->data()[i] = 0.15f + 0.0004f * static_cast<float>(i);
        img->b()->buffer()->data()[i] = 0.2f + 0.0003f * static_cast<float>(i);
    }
    img->metadata().fitsHistory.push_back("Upstream tool calibration step");
    img->metadata().operationHistory = hist.appliedClone();

    FitsIO fits;
    std::string fitsPath1 = QDir(tmpDir).filePath("with_history_1.fits").toStdString();
    assert(fits.writeImage(fitsPath1, img));

    ImageVariant loadedVar = fits.readImage(fitsPath1);
    assert(std::holds_alternative<RGBImagePtr>(loadedVar));
    auto loaded = std::get<RGBImagePtr>(loadedVar);

    // Verify upstream HISTORY preserved without duplicating BLastro lines
    assert(loaded->metadata().fitsHistory.size() == 1);
    assert(loaded->metadata().fitsHistory[0] == "Upstream tool calibration step");

    // Verify lossless BLASTR0_HISTORY extension restored exact records, params, and stretch state
    const OperationHistory& loadedHist = loaded->metadata().operationHistory;
    assert(loadedHist.cursor() == 4 && loadedHist.size() == 4);
    assert(loadedHist.entries()[0].kind == "image_op" && loadedHist.entries()[0].name == "flip_vertical");
    assert(loadedHist.entries()[1].kind == "algorithm" && loadedHist.entries()[1].name == "BackgroundExtraction");
    assert(loadedHist.entries()[1].params.at("method") == "RBF");
    assert(loadedHist.entries()[1].params.at("rbf_smoothing") == "0.10");
    assert(loadedHist.entries()[2].name == "crop" && loadedHist.entries()[2].params.at("width") == "24");
    assert(loadedHist.entries()[3].name == "Stretching");
    assert(!loadedHist.entries()[3].state.isEmpty());
    assert(loadedHist.entries()[3].state["mode"].toInt() == 1);

    // Re-save and re-read to ensure upstream HISTORY does not duplicate
    std::string fitsPath2 = QDir(tmpDir).filePath("with_history_2.fits").toStdString();
    assert(fits.writeImage(fitsPath2, loaded));
    auto loaded2 = std::get<RGBImagePtr>(fits.readImage(fitsPath2));
    assert(loaded2->metadata().fitsHistory.size() == 1);
    assert(loaded2->metadata().operationHistory.cursor() == 4);

    // 3. StretchingAlgorithmWrapper replay of stretch_state JSON
    WorkspaceRegistry ws;
    ws.registerElement("in_rgb", img, false);
    StretchingAlgorithmWrapper stretchAlgo;
    QJsonObject stretchStep = loadedHist.entries()[3].toWorkflowStep("in_rgb");
    assert(stretchStep["type"].toString() == "algorithm");
    assert(stretchStep["name"].toString() == "Stretching");
    std::map<std::string, std::string> stretchCfg;
    stretchCfg["input_name"] = "in_rgb";
    stretchCfg["output_name"] = "out_rgb";
    QJsonObject spObj = stretchStep["params"].toObject();
    for (auto it = spObj.begin(); it != spObj.end(); ++it) {
        stretchCfg[it.key().toStdString()] = it.value().toString().toStdString();
    }
    assert(stretchCfg.count("stretch_state") == 1);
    stretchAlgo.execute(ws, stretchCfg);
    assert(ws.contains("out_rgb"));
    auto stretched = std::get<RGBImagePtr>(ws.getElement("out_rgb"));
    // GHS D=2.5 around SP=0.15 should brighten pixels above SP relative to original
    assert(stretched->r()->buffer()->data()[500] > img->r()->buffer()->data()[500]);

    // 4. Workflow JSON compilation across target modes
    WorkflowExportOptions optsMulti;
    optsMulti.workflowName = "Multi Test";
    optsMulti.targetMode = WorkflowExportOptions::TargetMode::MultiWorkspace;
    optsMulti.workspaceTargets = {"imgA", "imgB"};
    optsMulti.inPlace = false;
    optsMulti.outputSuffix = "_wf";
    QJsonObject wfMulti = loadedHist.toWorkflowJson(optsMulti);
    assert(wfMulti["mode"].toString() == "steps");
    assert(wfMulti["steps"].toArray().size() == 1);
    assert(wfMulti["steps"].toArray()[0].toObject()["type"].toString() == "foreach");
    assert(wfMulti["steps"].toArray()[0].toObject()["steps"].toArray().size() == 5); // clone + 4 ops

    WorkflowExportOptions optsDisk;
    optsDisk.targetMode = WorkflowExportOptions::TargetMode::DiskFiles;
    optsDisk.diskInputFiles = {QString::fromStdString(fitsPath1)};
    optsDisk.outputDir = tmpDir;
    optsDisk.outputSuffix = "_diskproc";
    optsDisk.outputFormat = "fits";
    QJsonObject wfDisk = loadedHist.toWorkflowJson(optsDisk);
    assert(wfDisk["steps"].toArray().size() == 7); // load + 4 ops + save + unload

    QDir(tmpDir).removeRecursively();
    std::cout << "[+] OperationHistory, FITS Serialization & Workflow Compilation Test PASSED." << std::endl << std::endl;
}

void testFitsMetadataAndStandardFormats() {
    std::cout << "Running FITS Metadata/MEF & Standard Image Format (TIFF/PNG/JPEG) Tests..." << std::endl;

    QString tmpDir = QDir::temp().filePath("blastro_io_formats_test_" + QUuid::createUuid().toString(QUuid::WithoutBraces));
    QDir().mkpath(tmpDir);

    // 1. FITS WCS CD matrix parity (det(CD) < 0), card types/comments, COMMENT, SWCREATE, long HISTORY wrapping
    {
        auto img = std::make_shared<RGBImage>(16, 16);
        for (int i = 0; i < 16 * 16; ++i) {
            img->r()->buffer()->data()[i] = static_cast<float>(i) / 255.0f;
            img->g()->buffer()->data()[i] = 0.25f;
            img->b()->buffer()->data()[i] = 0.75f;
        }
        auto& meta = img->metadata();
        meta.wcsSolved = true;
        meta.wcsRaCenter = 83.8221;
        meta.wcsDecCenter = -5.3911;
        meta.wcsPixelScale = 1.8;
        meta.wcsRotation = 12.5;
        // Standard negative-parity sky CD matrix (det < 0)
        meta.fitsKeywords["CD1_1"] = "-0.00048815";
        meta.fitsKeywords["CD1_2"] = "0.00010822";
        meta.fitsKeywords["CD2_1"] = "0.00010822";
        meta.fitsKeywords["CD2_2"] = "0.00048815";
        meta.fitsKeywords["OBJECT"] = "12345"; // Numeric string must stay a string if typed as String
        FitsCard objCard;
        objCard.key = "OBJECT";
        objCard.value = "12345";
        objCard.comment = "Target catalog identifier";
        objCard.type = FitsCard::Type::String;
        meta.fitsCards.push_back(objCard);
        FitsCard comCard;
        comCard.key = "COMMENT";
        comCard.value = "Preserved observatory comment line";
        comCard.type = FitsCard::Type::Comment;
        meta.fitsCards.push_back(comCard);
        // Long BLastro history record (>70 chars) to test wrapping & reload deduplication
        meta.operationHistory.push(OperationRecord::makeAlgorithm(
            "BackgroundExtraction",
            {{"method", "RBF"}, {"rbf_smoothing", "0.10"}},
            QJsonObject(),
            "BackgroundExtraction (method=RBF, smoothing=0.10, sample_grid=24x24, sigma_clip=2.5, long_extra_metadata_suffix)"));

        FitsIO fits;
        std::string fpath = QDir(tmpDir).filePath("wcs_cards.fits").toStdString();
        assert(fits.writeImage(fpath, img));

        auto reloaded = std::get<RGBImagePtr>(fits.readImage(fpath));
        const auto& rmeta = reloaded->metadata();
        assert(rmeta.wcsSolved);
        // Exact negative CD1_1 preserved (not overwritten with positive synthetic cos!)
        double cd11 = std::stod(rmeta.fitsKeywords.at("CD1_1"));
        double cd22 = std::stod(rmeta.fitsKeywords.at("CD2_2"));
        assert(std::abs(cd11 - (-0.00048815)) < 1e-8);
        assert(std::abs(cd22 - 0.00048815) < 1e-8);
        // Provenance cards written
        assert(rmeta.fitsKeywords.count("SWCREATE") == 1);
        assert(rmeta.fitsKeywords.at("SWCREATE").rfind("BLastro", 0) == 0);
        assert(rmeta.fitsKeywords.count("DATE") == 1);
        // Card type, comment, and COMMENT card preserved
        bool foundObj = false, foundComment = false;
        for (const auto& c : rmeta.fitsCards) {
            if (c.key == "OBJECT") {
                foundObj = true;
                assert(c.type == FitsCard::Type::String);
                assert(c.value == "12345");
                assert(c.comment == "Target catalog identifier");
            }
            if (c.type == FitsCard::Type::Comment && c.value == "Preserved observatory comment line") {
                foundComment = true;
            }
        }
        assert(foundObj && foundComment);
        // Wrapped BLastro HISTORY lines must NOT leak into upstream fitsHistory
        assert(rmeta.fitsHistory.empty());
        assert(rmeta.operationHistory.cursor() == 1);
    }

    // 2. Multi-Extension FITS (Primary HDU NAXIS=0, Image in HDU 2)
    {
        std::string mefPath = QDir(tmpDir).filePath("mef_ext2.fits").toStdString();
        fitsfile* fptr = nullptr;
        int status = 0;
        std::string createPath = "!" + mefPath;
        assert(fits_create_file(&fptr, createPath.c_str(), &status) == 0);
        // Primary HDU: empty (NAXIS = 0) with primary keyword
        assert(fits_create_img(fptr, SHORT_IMG, 0, nullptr, &status) == 0);
        assert(fits_write_key(fptr, TSTRING, "INSTRUME", const_cast<char*>("MEF_CAM"), "Primary cam", &status) == 0);
        // Extension HDU 2: 8x8 float image
        long naxes[2] = {8, 8};
        assert(fits_create_img(fptr, FLOAT_IMG, 2, naxes, &status) == 0);
        std::vector<float> pix(64);
        for (int i = 0; i < 64; ++i) pix[i] = 0.01f * static_cast<float>(i);
        assert(fits_write_img(fptr, TFLOAT, 1, 64, pix.data(), &status) == 0);
        assert(fits_close_file(fptr, &status) == 0);

        FitsIO fits;
        auto mefVar = fits.readImage(mefPath);
        assert(std::holds_alternative<GrayscaleImagePtr>(mefVar));
        auto mefImg = std::get<GrayscaleImagePtr>(mefVar);
        assert(mefImg->width() == 8 && mefImg->height() == 8);
        assert(std::abs(mefImg->buffer()->data()[25] - 0.25f) < 1e-5f);
        assert(mefImg->metadata().fitsKeywords.at("INSTRUME") == "MEF_CAM");
    }

    // 3. 16-bit PNG round-trip (Grayscale & RGB) verifying >8-bit precision
    {
        auto gray = std::make_shared<GrayscaleImage>(16, 16);
        // Values spaced by ~1/10000 (indistinguishable in 8-bit, exact in 16-bit)
        for (int i = 0; i < 256; ++i) {
            gray->buffer()->data()[i] = 0.5f + static_cast<float>(i) * 0.0001f;
        }
        QtImageIO qtio;
        ImageExportOptions png16Opts;
        png16Opts.bitDepth = 16;
        png16Opts.pngCompression = 6;
        png16Opts.embedSrgbProfile = true;

        std::string grayPng = QDir(tmpDir).filePath("gray16.png").toStdString();
        assert(qtio.writeImage(grayPng, gray, png16Opts));
        auto loadedGrayVar = ImageReader::readImageAuto(grayPng);
        assert(std::holds_alternative<GrayscaleImagePtr>(loadedGrayVar));
        auto loadedGray = std::get<GrayscaleImagePtr>(loadedGrayVar);
        for (int i = 0; i < 256; ++i) {
            float expected = 0.5f + static_cast<float>(i) * 0.0001f;
            // 16-bit quantization error is <= 0.5/65535 (~7.6e-6), vs 8-bit ~2e-3
            assert(std::abs(loadedGray->buffer()->data()[i] - expected) < 3e-5f);
        }

        auto rgb = std::make_shared<RGBImage>(16, 16);
        for (int i = 0; i < 256; ++i) {
            rgb->r()->buffer()->data()[i] = 0.2f + static_cast<float>(i) * 0.0001f;
            rgb->g()->buffer()->data()[i] = 0.4f + static_cast<float>(i) * 0.0001f;
            rgb->b()->buffer()->data()[i] = 0.6f + static_cast<float>(i) * 0.0001f;
        }
        std::string rgbPng = QDir(tmpDir).filePath("rgb16.png").toStdString();
        assert(qtio.writeImage(rgbPng, rgb, png16Opts));
        auto loadedRgbVar = ImageReader::readImageAuto(rgbPng);
        assert(std::holds_alternative<RGBImagePtr>(loadedRgbVar));
        auto loadedRgb = std::get<RGBImagePtr>(loadedRgbVar);
        assert(std::abs(loadedRgb->r()->buffer()->data()[100] - 0.21f) < 3e-5f);
        assert(std::abs(loadedRgb->g()->buffer()->data()[100] - 0.41f) < 3e-5f);
        assert(std::abs(loadedRgb->b()->buffer()->data()[100] - 0.61f) < 3e-5f);

        // JPEG export with high quality
        ImageExportOptions jpgOpts;
        jpgOpts.bitDepth = 8;
        jpgOpts.jpegQuality = 95;
        std::string rgbJpg = QDir(tmpDir).filePath("rgb95.jpg").toStdString();
        assert(qtio.writeImage(rgbJpg, rgb, jpgOpts));
        auto loadedJpg = std::get<RGBImagePtr>(ImageReader::readImageAuto(rgbJpg));
        assert(loadedJpg->width() == 16 && loadedJpg->height() == 16);
        assert(std::abs(loadedJpg->r()->buffer()->data()[128] - 0.2128f) < 0.02f);
    }

    // 4. Native libtiff TIFF round-trip (16-bit int & 32-bit float, Grayscale & RGB, LZW/Deflate)
    if (TiffIO::isAvailable()) {
        TiffIO tiff;

        // 32-bit float RGB TIFF with Deflate compression (including HDR values > 1.0!)
        auto rgbF = std::make_shared<RGBImage>(16, 16);
        for (int i = 0; i < 256; ++i) {
            rgbF->r()->buffer()->data()[i] = 0.001234f * static_cast<float>(i);
            rgbF->g()->buffer()->data()[i] = 1.5f + 0.001f * static_cast<float>(i);
            rgbF->b()->buffer()->data()[i] = 0.5f;
        }
        ImageExportOptions tif32Opts;
        tif32Opts.bitDepth = 32;
        tif32Opts.isFloat = true;
        tif32Opts.tiffCompression = ImageExportOptions::TiffCompression::Deflate;

        std::string tif32Path = QDir(tmpDir).filePath("rgb_float32.tif").toStdString();
        assert(tiff.writeImage(tif32Path, rgbF, tif32Opts));
        auto loadedTif32 = std::get<RGBImagePtr>(ImageReader::readImageAuto(tif32Path));
        assert(std::abs(loadedTif32->r()->buffer()->data()[100] - 0.1234f) < 1e-6f);
        assert(std::abs(loadedTif32->g()->buffer()->data()[100] - 1.6f) < 1e-6f);
        assert(std::abs(loadedTif32->b()->buffer()->data()[100] - 0.5f) < 1e-6f);

        // 16-bit grayscale TIFF with LZW compression
        auto gray16 = std::make_shared<GrayscaleImage>(16, 16);
        for (int i = 0; i < 256; ++i) {
            gray16->buffer()->data()[i] = 0.3f + static_cast<float>(i) * 0.0001f;
        }
        ImageExportOptions tif16Opts;
        tif16Opts.bitDepth = 16;
        tif16Opts.isFloat = false;
        tif16Opts.tiffCompression = ImageExportOptions::TiffCompression::LZW;

        std::string tif16Path = QDir(tmpDir).filePath("gray16.tiff").toStdString();
        assert(tiff.writeImage(tif16Path, gray16, tif16Opts));
        auto loadedTif16 = std::get<GrayscaleImagePtr>(ImageReader::readImageAuto(tif16Path));
        assert(std::abs(loadedTif16->buffer()->data()[123] - (0.3f + 123 * 0.0001f)) < 3e-5f);
    }

    QDir(tmpDir).removeRecursively();
    std::cout << "[+] FITS Metadata/MEF & Standard Image Format (TIFF/PNG/JPEG) Tests PASSED." << std::endl << std::endl;
}

void testCoreSubsystemsAndThreadSafety() {
    std::cout << "Running Core Subsystems & Thread Safety Test..." << std::endl;

    // 1. ImageBuffer 32-byte alignment and out-of-bounds safety
    auto buf = std::make_shared<ImageBuffer>(128, 64, std::vector<float>(128 * 64, 0.25f));
    assert(reinterpret_cast<std::uintptr_t>(buf->data()) % 32 == 0 && "ImageBuffer must be 32-byte aligned");
    assert(approxEqual(buf->pixel(0, 0), 0.25, 1e-6));
    assert(buf->pixel(-1, 0) == 0.0f && buf->pixel(128, 0) == 0.0f && buf->pixel(0, 64) == 0.0f);
    buf->setPixel(-5, -5, 9.0f);
    buf->setPixel(999, 999, 9.0f);

    // 2. MathUtils: Linear solvers, Affine algebra, Stats, Nelder-Mead, Monotone Cubic Spline
    {
        // 3x3 SPD system: A = [[4,1,0],[1,3,1],[0,1,2]], x_true = [1, 2, 3], B = [6, 10, 8]
        std::vector<double> A = {4, 1, 0,  1, 3, 1,  0, 1, 2};
        std::vector<double> B = {6, 10, 8};
        auto xGauss = MathUtils::solveGaussianElimination(A, B, 3);
        auto xChol  = MathUtils::solveCholesky(A, B, 3);
        assert(xGauss.size() == 3 && xChol.size() == 3);
        for (int i = 0; i < 3; ++i) {
            assert(approxEqual(xGauss[i], i + 1.0, 1e-6));
            assert(approxEqual(xChol[i],  i + 1.0, 1e-6));
        }

        // Affine multiply & invert round-trip
        std::array<double, 6> T = {0.8, -0.6, 12.5, 0.6, 0.8, -7.25};
        auto Tinv = MathUtils::invertAffine(T);
        auto I = MathUtils::multiplyAffine(T, Tinv);
        assert(approxEqual(I[0], 1.0, 1e-9) && approxEqual(I[1], 0.0, 1e-9) && approxEqual(I[2], 0.0, 1e-9));
        assert(approxEqual(I[3], 0.0, 1e-9) && approxEqual(I[4], 1.0, 1e-9) && approxEqual(I[5], 0.0, 1e-9));
        auto p = MathUtils::transformPoint(T, 10.0, 20.0);
        auto pBack = MathUtils::transformPoint(Tinv, p.first, p.second);
        assert(approxEqual(pBack.first, 10.0, 1e-9) && approxEqual(pBack.second, 20.0, 1e-9));

        // Median, MAD, Rousseeuw Sn
        std::vector<double> vals = {1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 100.0};
        double med = MathUtils::computeMedian(vals);
        assert(approxEqual(med, 4.0, 1e-9));
        double mad = MathUtils::computeMAD(vals);
        assert(mad > 0.0);
        double sn = MathUtils::computeRousseeuwSn(vals);
        assert(sn > 0.0 && sn < 20.0); // Robust against outlier 100.0

        // Nelder-Mead minimization
        auto nm = MathUtils::nelderMead(
            [](const std::vector<double>& v) {
                return (v[0] - 3.0) * (v[0] - 3.0) + (v[1] + 2.0) * (v[1] + 2.0);
            },
            {0.0, 0.0}, 1e-7, 1000);
        assert(nm.success && approxEqual(nm.x[0], 3.0, 1e-3) && approxEqual(nm.x[1], -2.0, 1e-3));

        // Monotone cubic spline & curves LUT
        MathUtils::MonotoneCubicSpline spline({0.0, 0.25, 0.75, 1.0}, {0.0, 0.4, 0.85, 1.0});
        assert(approxEqual(spline.evaluate(0.0), 0.0, 1e-6));
        assert(approxEqual(spline.evaluate(0.25), 0.4, 1e-6));
        assert(approxEqual(spline.evaluate(0.75), 0.85, 1e-6));
        assert(approxEqual(spline.evaluate(1.0), 1.0, 1e-6));
        double prev = -1.0;
        for (int k = 0; k <= 20; ++k) {
            double y = spline.evaluate(k / 20.0);
            assert(y >= prev - 1e-9 && "Monotone spline must be non-decreasing");
            prev = y;
        }
        auto lut = MathUtils::computeCurvesLUT({0.0, 0.5, 1.0}, {0.0, 0.7, 1.0});
        assert(lut.size() == 65536);
        assert(approxEqual(lut[0], 0.0, 1e-4) && approxEqual(lut[32768], 0.7, 1e-2) && approxEqual(lut[65535], 1.0, 1e-4));
    }

    // 3. Logger callback routing
    {
        int infoCount = 0, warnCount = 0, errCount = 0;
        Logger::registerCallback([&](Logger::Level lvl, const QString& ch, const QString& msg) {
            if (ch == "TestCh" && !msg.isEmpty()) {
                if (lvl == Logger::Level::Info) infoCount++;
                else if (lvl == Logger::Level::Warning) warnCount++;
                else if (lvl == Logger::Level::Error) errCount++;
            }
        });
        Logger::info("TestCh", "hello");
        Logger::warning("TestCh", "warn");
        Logger::error("TestCh", "err");
        Logger::registerCallback(nullptr);
        assert(infoCount == 1 && warnCount == 1 && errCount == 1);
    }

    // 4. WorkspaceRegistry re-entrant callback deadlock-freedom & concurrent access
    {
        WorkspaceRegistry ws;
        std::atomic<int> regCallbacks{0};
        std::atomic<int> renameCallbacks{0};
        ws.setElementRegisteredCallback([&](const std::string& name, bool) {
            // Re-entrantly query the registry from inside callback (must NOT deadlock!)
            assert(ws.contains(name));
            auto names = ws.elementNames();
            assert(!names.empty());
            regCallbacks++;
        });
        ws.setElementRenamedCallback([&](const std::string&, const std::string& newName) {
            assert(ws.contains(newName));
            renameCallbacks++;
        });

        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t) {
            workers.emplace_back([&, t]() {
                for (int i = 0; i < 25; ++i) {
                    std::string n = "t" + std::to_string(t) + "_" + std::to_string(i);
                    ws.registerElement(n, std::make_shared<GrayscaleImage>(8, 8));
                    assert(ws.contains(n));
                    auto el = ws.getElement(n);
                    assert(std::holds_alternative<GrayscaleImagePtr>(el));
                    ws.unregisterElement(n);
                }
            });
        }
        for (auto& th : workers) th.join();
        assert(regCallbacks.load() == 100);

        ws.registerElement("orig_name", std::make_shared<GrayscaleImage>(8, 8));
        assert(ws.renameElement("orig_name", "new_name"));
        assert(!ws.contains("orig_name") && ws.contains("new_name"));
        assert(renameCallbacks.load() == 1);
    }

    // 5. ProjectDataSerializer headless save/load & externalReferences round-trip
    {
        QString projDir = QDir::tempPath() + "/blastro_test_proj_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QString extDir  = QDir::tempPath() + "/blastro_test_ext_"  + QUuid::createUuid().toString(QUuid::WithoutBraces);
        QDir().mkpath(projDir);
        QDir().mkpath(extDir);

        std::string extFits = QDir(extDir).filePath("frame0.fits").toStdString();
        auto f0 = std::make_shared<GrayscaleImage>(8, 8);
        FitsIO fits;
        assert(fits.writeImage(extFits, f0));

        WorkspaceRegistry wsOut;
        auto batch = std::make_shared<ImageBatch>(
            1, [f0](int) -> ImageVariant { return f0; },
            std::vector<std::string>{"frame0"}, std::vector<std::string>{extFits});
        FrameMetadata fm;
        fm.registered = true;
        fm.dx = 1.5;
        fm.dy = -2.25;
        fm.theta = 0.01;
        fm.starCount = 42;
        fm.fwhm = 3.2;
        fm.snr = 25.0;
        fm.baseMetadata.wcsSolved = true;
        fm.baseMetadata.wcsRaCenter = 38.5;
        fm.baseMetadata.wcsDecCenter = 61.2;
        fm.baseMetadata.filter = "Ha";
        batch->setFrameMetadata(0, fm);
        wsOut.registerElement("lights", batch);

        auto extRefs = ProjectDataSerializer::externalReferences(projDir, wsOut);
        assert(extRefs.size() == 1);
        assert(ProjectDataSerializer::saveProjectData(projDir, wsOut));
        assert(QFile::exists(QDir(projDir).filePath("project.json")));

        WorkspaceRegistry wsIn;
        assert(ProjectDataSerializer::loadProjectData(projDir, wsIn));
        assert(wsIn.contains("lights"));
        auto bLoaded = std::get<ImageBatchPtr>(wsIn.getElement("lights"));
        assert(bLoaded->count() == 1);
        FrameMetadata fmLoaded = bLoaded->frameMetadata(0);
        assert(fmLoaded.registered && fmLoaded.starCount == 42);
        assert(approxEqual(fmLoaded.dx, 1.5, 1e-6) && approxEqual(fmLoaded.dy, -2.25, 1e-6));
        assert(fmLoaded.baseMetadata.wcsSolved && approxEqual(fmLoaded.baseMetadata.wcsRaCenter, 38.5, 1e-6));
        assert(fmLoaded.baseMetadata.filter == "Ha");

        QDir(projDir).removeRecursively();
        QDir(extDir).removeRecursively();
    }

    std::cout << "[+] Core Subsystems & Thread Safety Test PASSED." << std::endl << std::endl;
}

void testFitsXisfTiffBitDepthsAndErrors() {
    std::cout << "Running FITS/XISF/TIFF Bit Depths & Error Handling Test..." << std::endl;

    QString tmpDir = QDir::tempPath() + "/blastro_test_bitdepths_" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    QDir().mkpath(tmpDir);
    FitsIO fits;

    // 1. 16-bit unsigned FITS (USHORT_IMG via BZERO=32768) & 64-bit DOUBLE_IMG
    {
        std::string u16Path = QDir(tmpDir).filePath("u16.fits").toStdString();
        fitsfile* fptr = nullptr;
        int status = 0;
        long naxes[2] = {16, 16};
        assert(fits_create_file(&fptr, ("!" + u16Path).c_str(), &status) == 0);
        assert(fits_create_img(fptr, USHORT_IMG, 2, naxes, &status) == 0);
        std::vector<uint16_t> px(256);
        for (int i = 0; i < 256; ++i) px[i] = static_cast<uint16_t>(i * 256);
        assert(fits_write_img(fptr, TUSHORT, 1, 256, px.data(), &status) == 0);
        assert(fits_close_file(fptr, &status) == 0);

        auto loaded = std::get<GrayscaleImagePtr>(fits.readImage(u16Path));
        assert(loaded->width() == 16 && loaded->height() == 16);
        assert(approxEqual(loaded->buffer()->data()[0], 0.0, 1e-6));
        assert(approxEqual(loaded->buffer()->data()[1], 256.0 / 65535.0, 1e-5));
        assert(approxEqual(loaded->buffer()->data()[255], (255.0 * 256.0) / 65535.0, 1e-5));
        assert(loaded->buffer()->data()[255] <= 1.0f);

        // 8-bit unsigned FITS (BYTE_IMG)
        std::string u8FitsPath = QDir(tmpDir).filePath("u8.fits").toStdString();
        status = 0;
        assert(fits_create_file(&fptr, ("!" + u8FitsPath).c_str(), &status) == 0);
        assert(fits_create_img(fptr, BYTE_IMG, 2, naxes, &status) == 0);
        std::vector<uint8_t> u8px(256);
        for (int i = 0; i < 256; ++i) u8px[i] = static_cast<uint8_t>(i);
        assert(fits_write_img(fptr, TBYTE, 1, 256, u8px.data(), &status) == 0);
        assert(fits_close_file(fptr, &status) == 0);

        auto loadedU8 = std::get<GrayscaleImagePtr>(fits.readImage(u8FitsPath));
        assert(approxEqual(loadedU8->buffer()->data()[0], 0.0, 1e-6));
        assert(approxEqual(loadedU8->buffer()->data()[128], 128.0 / 255.0, 1e-5));
        assert(approxEqual(loadedU8->buffer()->data()[255], 1.0, 1e-6));

        // 16-bit signed FITS (SHORT_IMG, no BZERO)
        std::string s16Path = QDir(tmpDir).filePath("s16.fits").toStdString();
        status = 0;
        assert(fits_create_file(&fptr, ("!" + s16Path).c_str(), &status) == 0);
        assert(fits_create_img(fptr, SHORT_IMG, 2, naxes, &status) == 0);
        std::vector<int16_t> s16px(256, 16384);
        assert(fits_write_img(fptr, TSHORT, 1, 256, s16px.data(), &status) == 0);
        assert(fits_close_file(fptr, &status) == 0);

        auto loadedS16 = std::get<GrayscaleImagePtr>(fits.readImage(s16Path));
        assert(approxEqual(loadedS16->buffer()->data()[0], 16384.0 / 65535.0, 1e-5));

        // 16-bit unsigned 3D RGB FITS (USHORT_IMG, NAXIS=3)
        std::string u16RgbPath = QDir(tmpDir).filePath("u16_rgb.fits").toStdString();
        status = 0;
        long naxes3[3] = {16, 16, 3};
        assert(fits_create_file(&fptr, ("!" + u16RgbPath).c_str(), &status) == 0);
        assert(fits_create_img(fptr, USHORT_IMG, 3, naxes3, &status) == 0);
        std::vector<uint16_t> rgbPx(16 * 16 * 3);
        for (int i = 0; i < 256; ++i) {
            rgbPx[i] = 10000;
            rgbPx[256 + i] = 32768;
            rgbPx[512 + i] = 50000;
        }
        assert(fits_write_img(fptr, TUSHORT, 1, 16 * 16 * 3, rgbPx.data(), &status) == 0);
        assert(fits_close_file(fptr, &status) == 0);

        auto loadedU16Rgb = std::get<RGBImagePtr>(fits.readImage(u16RgbPath));
        assert(approxEqual(loadedU16Rgb->r()->buffer()->data()[0], 10000.0 / 65535.0, 1e-5));
        assert(approxEqual(loadedU16Rgb->g()->buffer()->data()[0], 32768.0 / 65535.0, 1e-5));
        assert(approxEqual(loadedU16Rgb->b()->buffer()->data()[0], 50000.0 / 65535.0, 1e-5));

        // 32-bit unsigned FITS (ULONG_IMG via BZERO=2147483648)
        std::string u32Path = QDir(tmpDir).filePath("u32.fits").toStdString();
        status = 0;
        assert(fits_create_file(&fptr, ("!" + u32Path).c_str(), &status) == 0);
        assert(fits_create_img(fptr, ULONG_IMG, 2, naxes, &status) == 0);
        std::vector<uint32_t> u32px(256, 2147483648u);
        assert(fits_write_img(fptr, TUINT, 1, 256, u32px.data(), &status) == 0);
        assert(fits_close_file(fptr, &status) == 0);

        auto loaded32 = std::get<GrayscaleImagePtr>(fits.readImage(u32Path));
        assert(approxEqual(loaded32->buffer()->data()[0], 0.5, 1e-4));

        std::string f64Path = QDir(tmpDir).filePath("f64.fits").toStdString();
        status = 0;
        assert(fits_create_file(&fptr, ("!" + f64Path).c_str(), &status) == 0);
        assert(fits_create_img(fptr, DOUBLE_IMG, 2, naxes, &status) == 0);
        std::vector<double> dpx(256, 0.375);
        assert(fits_write_img(fptr, TDOUBLE, 1, 256, dpx.data(), &status) == 0);
        assert(fits_close_file(fptr, &status) == 0);

        auto loaded64 = std::get<GrayscaleImagePtr>(fits.readImage(f64Path));
        assert(approxEqual(loaded64->buffer()->data()[10], 0.375, 1e-5));
    }

    // 2. NaN pixel round-trip in 32-bit float FITS
    {
        auto nanImg = std::make_shared<GrayscaleImage>(8, 8);
        nanImg->buffer()->data()[0] = 0.5f;
        nanImg->buffer()->data()[7] = std::numeric_limits<float>::quiet_NaN();
        std::string nanPath = QDir(tmpDir).filePath("nan.fits").toStdString();
        assert(fits.writeImage(nanPath, nanImg));
        auto reloaded = std::get<GrayscaleImagePtr>(fits.readImage(nanPath));
        assert(approxEqual(reloaded->buffer()->data()[0], 0.5, 1e-6));
        assert(std::isnan(reloaded->buffer()->data()[7]));
    }

    // 3. Error handling on missing / corrupt files
    {
        bool threwFits = false;
        try { fits.readImage(QDir(tmpDir).filePath("does_not_exist.fits").toStdString()); }
        catch (const std::exception&) { threwFits = true; }
        assert(threwFits && "FitsIO should throw on missing file");

        std::string badXisf = QDir(tmpDir).filePath("corrupt.xisf").toStdString();
        { std::ofstream out(badXisf, std::ios::binary); out << "NOT_A_VALID_XISF_HEADER"; }
        XisfIO xisf;
        bool threwXisf = false;
        try { xisf.readImage(badXisf); }
        catch (const std::exception&) { threwXisf = true; }
        assert(threwXisf && "XisfIO should throw on corrupt file");
    }

    // 4. Additional TIFF bit depths (8-bit uncompressed Gray, 32-bit float Gray, 16-bit RGB)
    if (TiffIO::isAvailable()) {
        TiffIO tiff;
        auto g = std::make_shared<GrayscaleImage>(16, 16);
        for (int i = 0; i < 256; ++i) g->buffer()->data()[i] = i / 255.0f;

        ImageExportOptions u8Opts;
        u8Opts.bitDepth = 8;
        u8Opts.isFloat = false;
        u8Opts.tiffCompression = ImageExportOptions::TiffCompression::None;
        std::string u8Path = QDir(tmpDir).filePath("gray8.tif").toStdString();
        assert(tiff.writeImage(u8Path, g, u8Opts));
        auto u8Loaded = std::get<GrayscaleImagePtr>(tiff.readImage(u8Path));
        assert(approxEqual(u8Loaded->buffer()->data()[128], 128.0 / 255.0, 1e-2));

        ImageExportOptions f32Opts;
        f32Opts.bitDepth = 32;
        f32Opts.isFloat = true;
        f32Opts.tiffCompression = ImageExportOptions::TiffCompression::Deflate;
        std::string f32Path = QDir(tmpDir).filePath("gray32f.tif").toStdString();
        assert(tiff.writeImage(f32Path, g, f32Opts));
        auto f32Loaded = std::get<GrayscaleImagePtr>(tiff.readImage(f32Path));
        assert(approxEqual(f32Loaded->buffer()->data()[123], 123.0 / 255.0, 1e-5));
    }

    QDir(tmpDir).removeRecursively();
    std::cout << "[+] FITS/XISF/TIFF Bit Depths & Error Handling Test PASSED." << std::endl << std::endl;
}

void testRealReferenceFitsNormalization() {
    std::cout << "=== Test: Real Reference FITS Normalization & Metadata ===" << std::endl;
    QString refRoot = QString::fromUtf8(BLASTRO_SOURCE_DIR) + "/tests/reference";
    QString oscLight = refRoot + "/sh2_190_osc/Light/2026-11-10_Sh2-190_Heart_Nebula_Light_001.fits";
    QString monoLight = refRoot + "/sh2_261_mono/Light/Ha/2026-12-11_Sh2-261_Light_Ha_001.fits";
    QString darkMaster = refRoot + "/sh2_190_osc/dark_master.fit";
    QString flatMaster = refRoot + "/sh2_190_osc/flat_master.fit";
    QString rgbStack = refRoot + "/sh2_190_osc_crop_1024.fits";

    if (!QFile::exists(oscLight)) {
        std::cout << "  [SKIP] Reference datasets not present under tests/reference/" << std::endl << std::endl;
        return;
    }

    FitsIO fits;
    auto checkNormalizedPlane = [](const float* data, size_t n, double minMed, double maxMed, double maxValLimit, const char* label) {
        std::vector<float> sample;
        size_t step = std::max<size_t>(1, n / 20000);
        sample.reserve(n / step + 1);
        float minV = std::numeric_limits<float>::infinity();
        float maxV = -std::numeric_limits<float>::infinity();
        for (size_t i = 0; i < n; ++i) {
            float v = data[i];
            assert(std::isfinite(v) && "Reference FITS pixel must be finite");
            if (v < minV) minV = v;
            if (v > maxV) maxV = v;
            if (i % step == 0) sample.push_back(v);
        }
        std::nth_element(sample.begin(), sample.begin() + sample.size() / 2, sample.end());
        float med = sample[sample.size() / 2];
        std::cout << "  " << label << ": min=" << minV << " med=" << med << " max=" << maxV << std::endl;
        assert(minV >= 0.0f && maxV <= maxValLimit && "Pixel range must be normalized into [0, 1]");
        assert(med >= minMed && med <= maxMed && "Median outside expected normalized astronomical range");
    };

    // 1. Real 16-bit unsigned OSC camera light (BITPIX=16, BZERO=32768 -> USHORT_IMG)
    {
        auto img = std::get<GrayscaleImagePtr>(fits.readImage(oscLight.toStdString()));
        assert(img && img->width() == 1024 && img->height() == 1024);
        checkNormalizedPlane(img->buffer()->data(), 1024u * 1024u, 0.005, 0.15, 1.0, "OSC 16-bit light");
        assert(img->metadata().exposureTime > 0.0);
        assert(img->metadata().fitsKeywords.count("BAYERPAT") > 0);

        // Verify readImagePatch matches readImage pixel-for-pixel on a 16-bit unsigned FITS
        auto patch = std::get<GrayscaleImagePtr>(fits.readImagePatch(oscLight.toStdString(), 100, 120, 32, 32));
        assert(patch && patch->width() == 32 && patch->height() == 32);
        for (int y = 0; y < 32; ++y) {
            for (int x = 0; x < 32; ++x) {
                float fullPx = img->buffer()->data()[(120 + y) * 1024 + (100 + x)];
                float patchPx = patch->buffer()->data()[y * 32 + x];
                assert(approxEqual(fullPx, patchPx, 1e-6));
            }
        }
    }

    // 2. Real 16-bit unsigned Mono camera light
    if (QFile::exists(monoLight)) {
        auto img = std::get<GrayscaleImagePtr>(fits.readImage(monoLight.toStdString()));
        assert(img && img->width() == 1024 && img->height() == 1024);
        checkNormalizedPlane(img->buffer()->data(), 1024u * 1024u, 0.005, 0.15, 1.0, "Mono 16-bit light");
        assert(img->metadata().exposureTime > 0.0);
    }

    // 3. Real 32-bit float masters
    if (QFile::exists(darkMaster)) {
        auto img = std::get<GrayscaleImagePtr>(fits.readImage(darkMaster.toStdString()));
        checkNormalizedPlane(img->buffer()->data(), static_cast<size_t>(img->width()) * img->height(), 0.001, 0.1, 1.0, "Dark master (32f)");
    }
    if (QFile::exists(flatMaster)) {
        auto img = std::get<GrayscaleImagePtr>(fits.readImage(flatMaster.toStdString()));
        checkNormalizedPlane(img->buffer()->data(), static_cast<size_t>(img->width()) * img->height(), 0.05, 0.9, 1.0, "Flat master (32f)");
    }

    // 4. Real 32-bit float 3D RGB stack
    if (QFile::exists(rgbStack)) {
        auto img = std::get<RGBImagePtr>(fits.readImage(rgbStack.toStdString()));
        assert(img && img->width() == 1024 && img->height() == 1024);
        checkNormalizedPlane(img->r()->buffer()->data(), 1024u * 1024u, 0.001, 0.1, 1.0, "RGB stack R (32f)");
        checkNormalizedPlane(img->g()->buffer()->data(), 1024u * 1024u, 0.001, 0.1, 1.0, "RGB stack G (32f)");
        checkNormalizedPlane(img->b()->buffer()->data(), 1024u * 1024u, 0.001, 0.1, 1.0, "RGB stack B (32f)");
    }

    std::cout << "[+] Real Reference FITS Normalization & Metadata Test PASSED." << std::endl << std::endl;
}


void testBatchDynamicFilteringAndSerialization() {
    std::cout << "--- Testing ImageBatch Dynamic Logical-AND Filtering & Serialization ---" << std::endl;

    auto dummyLoader = [](int) -> ImageVariant {
        return std::make_shared<GrayscaleImage>(8, 8);
    };
    ImageBatchPtr batch = std::make_shared<ImageBatch>(
        4, dummyLoader,
        std::vector<std::string>{"f0", "f1", "f2", "f3"},
        std::vector<std::string>{"/tmp/f0.fits", "/tmp/f1.fits", "/tmp/f2.fits", "/tmp/f3.fits"});

    // Populate star-found (unregistered!) metadata
    const int stars[4] = {100, 80, 40, 120};
    const double fwhms[4] = {2.0, 2.5, 4.5, 3.5};
    const double snrs[4] = {50.0, 45.0, 20.0, 60.0};
    const double skies[4] = {0.01, 0.02, 0.05, 0.015};
    for (int i = 0; i < 4; ++i) {
        FrameMetadata meta;
        meta.registered = false;
        meta.starCount = stars[i];
        meta.fwhm = fwhms[i];
        meta.snr = snrs[i];
        meta.skyBackground = skies[i];
        batch->setFrameMetadata(i, meta);
    }

    // 1. Initially all frames are included
    for (int i = 0; i < 4; ++i) {
        assert(batch->isFrameManuallySelected(i));
        assert(batch->isFrameSelected(i));
        assert(batch->frameFilterStatus(i, "fwhm") == FrameFilterStatus::Included);
    }

    // 2. Filtering on FWHM in an unregistered batch must NOT exclude all frames due to dx/dy/theta
    batch->setMetricFilter("fwhm", 1.5, 3.0);
    assert(batch->isFrameSelected(0) == true);   // fwhm 2.0
    assert(batch->isFrameSelected(1) == true);   // fwhm 2.5
    assert(batch->isFrameSelected(2) == false);  // fwhm 4.5
    assert(batch->isFrameSelected(3) == false);  // fwhm 3.5

    // Manual checkboxes remain checked even when excluded by metric filter
    for (int i = 0; i < 4; ++i) {
        assert(batch->isFrameManuallySelected(i) == true);
    }

    // 3. Check 3-state status on FWHM vs Star Count
    assert(batch->frameFilterStatus(0, "fwhm") == FrameFilterStatus::Included);
    assert(batch->frameFilterStatus(2, "fwhm") == FrameFilterStatus::ExcludedByMetric);
    assert(batch->frameFilterStatus(2, "starCount") == FrameFilterStatus::ExcludedByOther);

    // 4. Add a second metric filter (starCount >= 90) and uncheck frame 0 manually
    batch->setMetricFilter("starCount", 90.0, 150.0);
    batch->setFrameManuallySelected(0, false);

    // Frame 0: passes fwhm & starCount, fails manual -> ExcludedByOther on both metrics
    assert(batch->isFrameSelected(0) == false);
    assert(batch->frameFilterStatus(0, "fwhm") == FrameFilterStatus::ExcludedByOther);
    assert(batch->frameFilterStatus(0, "starCount") == FrameFilterStatus::ExcludedByOther);

    // Frame 1: passes fwhm (2.5), fails starCount (80 < 90), manual true
    assert(batch->isFrameSelected(1) == false);
    assert(batch->frameFilterStatus(1, "fwhm") == FrameFilterStatus::ExcludedByOther);
    assert(batch->frameFilterStatus(1, "starCount") == FrameFilterStatus::ExcludedByMetric);

    // Frame 2: fails both fwhm and starCount
    assert(batch->isFrameSelected(2) == false);
    assert(batch->frameFilterStatus(2, "fwhm") == FrameFilterStatus::ExcludedByMetric);
    assert(batch->frameFilterStatus(2, "starCount") == FrameFilterStatus::ExcludedByMetric);

    // Frame 3: fails fwhm (3.5), passes starCount (120)
    assert(batch->isFrameSelected(3) == false);
    assert(batch->frameFilterStatus(3, "fwhm") == FrameFilterStatus::ExcludedByMetric);
    assert(batch->frameFilterStatus(3, "starCount") == FrameFilterStatus::ExcludedByOther);

    // 5. ProjectDataSerializer round-trip preserves manual selection and metric filters
    WorkspaceRegistry reg;
    reg.registerElement("test_batch", batch);
    QJsonObject serialized = ProjectDataSerializer::serializeWorkspace("/tmp", reg);

    WorkspaceRegistry restoredReg;
    ProjectDataSerializer::restoreWorkspaceData(serialized, "/tmp", restoredReg);
    assert(restoredReg.contains("test_batch"));
    auto restoredBatch = std::get<ImageBatchPtr>(restoredReg.getElement("test_batch"));
    assert(restoredBatch->count() == 4);
    assert(restoredBatch->isFrameManuallySelected(0) == false);
    assert(restoredBatch->isFrameManuallySelected(1) == true);
    assert(restoredBatch->hasMetricFilter("fwhm"));
    assert(restoredBatch->hasMetricFilter("starCount"));
    assert(std::abs(restoredBatch->metricFilter("fwhm").second - 3.0) < 1e-9);
    assert(restoredBatch->isFrameSelected(0) == false);
    assert(restoredBatch->isFrameSelected(1) == false);

    // 6. Clearing all metric filters restores frames 1, 2, 3 while keeping frame 0 manually unchecked
    batch->clearAllMetricFilters();
    assert(batch->isFrameSelected(0) == false);
    assert(batch->isFrameSelected(1) == true);
    assert(batch->isFrameSelected(2) == true);
    assert(batch->isFrameSelected(3) == true);

    std::cout << "[+] ImageBatch Dynamic Logical-AND Filtering & Serialization Test PASSED." << std::endl << std::endl;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    blastro_test::installSilentMessageHandler();

    std::cout << "========================================" << std::endl;
    std::cout << "Starting Preprocessing & I/O Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testPreprocessingPipeline);
    RUN_TEST(testPreprocessingCalibrationSelection);
    RUN_TEST(testPreprocessingPostprocessing);
    RUN_TEST(testAutocropPostprocessing);
    RUN_TEST(testXisfReaderAndMasterDarkPPW);
    RUN_TEST(testStageCacheAndWorkdirExpansion);
    RUN_TEST(testCFASparseDrizzlePipeline);
    RUN_TEST(testOperationHistoryFitsAndWorkflow);
    RUN_TEST(testFitsMetadataAndStandardFormats);
    RUN_TEST(testCoreSubsystemsAndThreadSafety);
    RUN_TEST(testFitsXisfTiffBitDepthsAndErrors);
    RUN_TEST(testRealReferenceFitsNormalization);
    RUN_TEST(testBatchDynamicFilteringAndSerialization);

    std::cout << "========================================" << std::endl;
    std::cout << "All Preprocessing & I/O Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
