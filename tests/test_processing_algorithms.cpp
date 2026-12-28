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
#include "core/PresetRegistry.h"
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
#include "core/MathUtils.h"
#include "algorithms/PreprocessingPipeline.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "algorithms/RcAstroClient.h"
#include "algorithms/RcAstroAlgorithm.h"
#include "core/OperationHistory.h"
#include "algorithms/StarNetClient.h"
#include "algorithms/GraXpertClient.h"
#include "algorithms/SCNRAlgorithm.h"
#include "algorithms/ChannelOperationsAlgorithm.h"
#include "algorithms/RangeMaskAlgorithm.h"
#include "core/MaskUtils.h"
#include "algorithms/BackgroundExtractor.h"
#include <QFile>
#include <QTemporaryDir>
#include "algorithms/PixelMathAlgorithm.h"
#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/SirilCatalogReader.h"
#include "algorithms/SirilSpccDatabase.h"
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

    // With independent stretch, since R, G, B have different inputs, they stretch non-linearly
    // independently, so their output ratios will be distorted (not 1:2:3).
    double ratioG = gOutIndep / rOutIndep;
    assert(!approxEqual(ratioG, 2.0, 1e-3) && "Independent channel GHS stretch should not preserve color ratios");

    std::cout << "[+] GHS Stretching Test PASSED." << std::endl << std::endl;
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

    // Verify writing output to temp directory and clean up both temp files
    fits.writeImage(gradOutPath, ImageVariant{outputImg});
    std::error_code ec;
    std::filesystem::remove(gradInPath, ec);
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

    // Generate a fresh gradient input so this test is independent of other tests
    const std::string gradInPath = (std::filesystem::temp_directory_path() / "blastro_test_rbf_gradient_input.fits").string();
    fits.writeImage(gradInPath, ImageVariant{generateGradientImage()});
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


void testMetadataPreservationAndStackingCoalescing() {
    std::cout << "Running Metadata Preservation and Stacking Coalescing Test..." << std::endl;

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
    ColorCalibrationAlgorithm::computeBackgroundOffsets(rgb, rShift, gShift, bShift);
    assert(std::abs(rShift - 0.10) < 1e-3);
    assert(std::abs(gShift - 0.15) < 1e-3);
    assert(std::abs(bShift - 0.20) < 1e-3);

    // 3. Test WCS Pixel to Sky transformation (CD, PC+CDELT, SIP, RA wraparound)
    {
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

        // 3a. Exact CD matrix + 1-based CRPIX
        ImageMetadata cdMeta;
        cdMeta.wcsSolved = true;
        cdMeta.wcsRaCenter = 0.01;
        cdMeta.wcsDecCenter = 10.0;
        cdMeta.fitsKeywords["CRVAL1"] = "0.01";
        cdMeta.fitsKeywords["CRVAL2"] = "10.0";
        cdMeta.fitsKeywords["CRPIX1"] = "51.0"; // 1-based -> 0-based x=50.0
        cdMeta.fitsKeywords["CRPIX2"] = "51.0"; // 1-based -> 0-based y=50.0
        cdMeta.fitsKeywords["CD1_1"]  = "-0.001"; // -3.6"/px
        cdMeta.fitsKeywords["CD1_2"]  = "0.0";
        cdMeta.fitsKeywords["CD2_1"]  = "0.0";
        cdMeta.fitsKeywords["CD2_2"]  = "0.001";

        assert(ColorCalibrationAlgorithm::pixelToSky(50.0, 50.0, cdMeta, w, h, ra, dec));
        assert(std::abs(ra - 0.01) < 1e-9);
        assert(std::abs(dec - 10.0) < 1e-9);

        // Moving +20 px in X shifts RA by -0.02/cos(10°) -> wraps cleanly below 0° into 359.98..°
        assert(ColorCalibrationAlgorithm::pixelToSky(70.0, 50.0, cdMeta, w, h, ra, dec));
        assert(ra > 359.9 && ra < 360.0);
        assert(std::abs(dec - 10.0) < 1e-3);

        // 3b. PC + CDELT (FITS standard WCS without CD keywords)
        ImageMetadata pcMeta;
        pcMeta.wcsSolved = true;
        pcMeta.wcsRaCenter = 120.0;
        pcMeta.wcsDecCenter = 30.0;
        pcMeta.fitsKeywords["CRVAL1"] = "120.0";
        pcMeta.fitsKeywords["CRVAL2"] = "30.0";
        pcMeta.fitsKeywords["CRPIX1"] = "51.0";
        pcMeta.fitsKeywords["CRPIX2"] = "51.0";
        pcMeta.fitsKeywords["CDELT1"] = "-0.001";
        pcMeta.fitsKeywords["CDELT2"] = "0.001";
        pcMeta.fitsKeywords["PC1_1"]  = "1.0";
        pcMeta.fitsKeywords["PC1_2"]  = "0.0";
        pcMeta.fitsKeywords["PC2_1"]  = "0.0";
        pcMeta.fitsKeywords["PC2_2"]  = "1.0";
        assert(ColorCalibrationAlgorithm::pixelToSky(50.0, 60.0, pcMeta, w, h, ra, dec));
        assert(std::abs(dec - 30.01) < 1e-5);
        assert(std::abs(ra - 120.0) < 1e-5);

        // 3c. SIP forward distortion (A_ORDER=2, A_2_0=0.001 -> at u=10, du=+0.1 px)
        ImageMetadata sipMeta = cdMeta;
        sipMeta.fitsKeywords["A_ORDER"] = "2";
        sipMeta.fitsKeywords["A_2_0"]   = "0.001";
        double raNoSip = 0.0, decNoSip = 0.0;
        double raSip = 0.0, decSip = 0.0;
        assert(ColorCalibrationAlgorithm::pixelToSky(60.0, 50.0, cdMeta, w, h, raNoSip, decNoSip));
        assert(ColorCalibrationAlgorithm::pixelToSky(60.0, 50.0, sipMeta, w, h, raSip, decSip));
        double dRaSip = raSip - raNoSip;
        if (dRaSip > 180.0) dRaSip -= 360.0;
        if (dRaSip < -180.0) dRaSip += 360.0;
        // u=10 -> f(u,v)=+0.1 px -> xi changes by -0.0001 deg -> dRa ≈ -0.0001 / cos(10°)
        double expectedDRa = -0.0001 / std::cos(10.0 * 3.14159265358979323846 / 180.0);
        assert(std::abs(dRaSip - expectedDRa) < 1e-6);

        // 3d. Immediate cancellation in computePhotometricCalibration
        std::atomic<bool> cancelFlag{true};
        std::string cancelMsg;
        rgb->setMetadata(cdMeta);
        double cRs = 0, cGs = 0, cBs = 0, cRg = 1, cGg = 1, cBg = 1;
        bool cancelOk = ColorCalibrationAlgorithm::computePhotometricCalibration(
            rgb, cRs, cGs, cBs, cRg, cGg, cBg, cancelMsg, "gaia_dr3", "", 5.0, 100, 100, 8.0, 16.0,
            nullptr, &cancelFlag);
        assert(!cancelOk);
        assert(cancelMsg.find("Cancel") != std::string::npos);
    }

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

void testSirilSpccDatabase() {
    std::cout << "Running Siril SPCC Equipment Database Test..." << std::endl;

    std::string tmpDir = TempDirectory::createTempDir("siril_spcc_db_test");
    QDir root(QString::fromStdString(tmpDir));
    root.mkpath("osc_sensors");
    root.mkpath("mono_sensors");
    root.mkpath("osc_filters");
    root.mkpath("mono_filters");
    root.mkpath("wb_refs");

    auto writeText = [&](const std::string& relPath, const std::string& content) {
        std::ofstream f(tmpDir + "/" + relPath);
        assert(f.good());
        f << content;
    };

    // 1. OSC sensor (3 channels in nm, range=1)
    writeText("osc_sensors/Test_IMX571.json", R"([
      {"model":"Sony IMX571","name":"Sony IMX571 Red","type":"OSC_SENSOR","channel":"RED","manufacturer":"Sony","dataQualityMarker":2,"dataSource":"test","version":1,
       "wavelength":{"value":[550,610,700],"units":"nm"},"values":{"value":[0.05,0.85,0.20],"range":1}},
      {"model":"Sony IMX571","name":"Sony IMX571 Green","type":"OSC_SENSOR","channel":"GREEN","manufacturer":"Sony","dataQualityMarker":2,"dataSource":"test","version":1,
       "wavelength":{"value":[470,530,610],"units":"nm"},"values":{"value":[0.10,0.90,0.10],"range":1}},
      {"model":"Sony IMX571","name":"Sony IMX571 Blue","type":"OSC_SENSOR","channel":"BLUE","manufacturer":"Sony","dataQualityMarker":2,"dataSource":"test","version":1,
       "wavelength":{"value":[400,460,530],"units":"nm"},"values":{"value":[0.20,0.80,0.05],"range":1}}
    ])");

    // 2. Mono sensor (nm, range=100)
    writeText("mono_sensors/Test_Mono.json", R"([
      {"model":"Sony IMX","name":"Sony IMX411/455/461/533/571","type":"MONO_SENSOR","manufacturer":"Sony","dataQualityMarker":2,"dataSource":"test","version":1,
       "wavelength":{"value":[400,530,700],"units":"nm"},"values":{"value":[70,91,50],"range":100}}
    ])");

    // 3. OSC filter in Angstroms with range=100 + OSC_LPF in Angstroms
    writeText("osc_filters/UV_IR.json", R"([
      {"model":"UV/IR-Cut","name":"UV/IR-Cut","type":"OSC_FILTER","manufacturer":"Generic","dataQualityMarker":3,"dataSource":"test","version":1,
       "wavelength":{"value":[3800,4000,6800,7000],"units":"angstrom"},"values":{"value":[0,98,98,0],"range":100}}
    ])");
    writeText("osc_filters/Canon_LPF.json", R"([
      {"model":"Canon LPF","name":"Canon Blocking Filter","type":"OSC_LPF","manufacturer":"Canon","dataQualityMarker":2,"dataSource":"test","version":1,
       "wavelength":{"value":[3800,4200,6600,7000],"units":"angstrom"},"values":{"value":[0.01,0.95,0.85,0.02],"range":1}}
    ])");

    // 4. Mono RGB filter set
    writeText("mono_filters/Baader_LRGB.json", R"([
      {"model":"Baader LRGB Filters","name":"Baader R","type":"MONO_FILTER","channel":"RED","manufacturer":"Baader","dataQualityMarker":3,"dataSource":"test","version":1,
       "wavelength":{"value":[580,600,680,700],"units":"nm"},"values":{"value":[0,0.95,0.95,0],"range":1}},
      {"model":"Baader LRGB Filters","name":"Baader G","type":"MONO_FILTER","channel":"GREEN","manufacturer":"Baader","dataQualityMarker":3,"dataSource":"test","version":1,
       "wavelength":{"value":[480,500,570,590],"units":"nm"},"values":{"value":[0,0.95,0.95,0],"range":1}},
      {"model":"Baader LRGB Filters","name":"Baader B","type":"MONO_FILTER","channel":"BLUE","manufacturer":"Baader","dataQualityMarker":3,"dataSource":"test","version":1,
       "wavelength":{"value":[390,410,500,520],"units":"nm"},"values":{"value":[0,0.95,0.95,0],"range":1}}
    ])");

    // 5. White Reference SED in Angstroms
    writeText("wb_refs/Average_spiral_galaxy.json", R"([
      {"model":"avgspiral","name":"Average Spiral Galaxy","type":"WB_REF","manufacturer":"SWIRE","dataQualityMarker":3,"dataSource":"test","version":1,
       "wavelength":{"value":[3000,5500,10500],"units":"angstrom"},"values":{"value":[0.5,1.0,0.8],"range":1}}
    ])");

    SirilSpccDatabase db = SirilSpccDatabase::load(tmpDir, true);
    assert(db.hasSirilData());
    assert(db.oscSensors().size() == 1);
    assert(db.monoSensors().size() == 1);
    assert(db.oscFilters().size() == 1);
    assert(db.oscLpfs().size() == 1);
    assert(db.monoFilters().size() == 3);
    assert(db.monoFilterSets().size() == 1);
    assert(db.whiteRefs().size() == 1);

    // Check unit conversion (Angstrom -> nm) & range normalization (100 -> 1.0)
    const auto* uv = db.findOscFilter("UV/IR");
    assert(uv != nullptr);
    assert(std::abs(uv->transmission.evaluate(540.0) - 0.98) < 1e-6);
    assert(std::abs(uv->transmission.evaluate(350.0)) < 1e-6);

    const auto* monoS = db.findMonoSensor("imx571");
    assert(monoS != nullptr);
    assert(std::abs(monoS->qe.evaluate(530.0) - 0.91) < 1e-6);

    // Check OSC sensor & effective wavelength
    const auto* oscS = db.findOscSensor("imx571");
    assert(oscS != nullptr && oscS->isValid());
    assert(oscS->red.effectiveWavelengthNm() > oscS->green.effectiveWavelengthNm());
    assert(oscS->green.effectiveWavelengthNm() > oscS->blue.effectiveWavelengthNm());

    // Check White Ref lookup by legacy alias
    const auto* wb = db.findWhiteRef("avg_spiral");
    assert(wb != nullptr);
    assert(std::abs(wb->sed.evaluate(550.0) - 1.0) < 1e-6);

    // Check FITS metadata auto-matching (OSC & Mono)
    ImageMetadata oscMeta;
    oscMeta.fitsKeywords["INSTRUME"] = "ZWO ASI2600MC Pro";
    oscMeta.fitsKeywords["BAYERPAT"] = "RGGB";
    SpccEquipmentMatch oscMatch = db.matchFromMetadata(oscMeta);
    assert(oscMatch.mode == "osc");
    assert(oscMatch.sensorId == "Sony IMX571");

    ImageMetadata monoMeta;
    monoMeta.fitsKeywords["INSTRUME"] = "ZWO ASI2600MM Pro";
    monoMeta.fitsKeywords["FILTER"]   = "Baader";
    SpccEquipmentMatch monoMatch = db.matchFromMetadata(monoMeta);
    assert(monoMatch.mode == "mono");
    assert(monoMatch.monoFilterSetModel == "Baader LRGB Filters");
    assert(monoMatch.monoRFilterId == "Baader R");

    QDir(QString::fromStdString(tmpDir)).removeRecursively();
    std::cout << "[+] Siril SPCC Equipment Database Test PASSED." << std::endl << std::endl;
}


void testParameterSchemaAndAutoHelpers() {
    std::cout << "=== Running Parameter Schema & Core Automated Helpers Test ===" << std::endl;

    // 1. Verify all 16 built-in algorithms are creatable and expose valid schemas
    auto names = Algorithm::registeredNames();
    assert(names.size() == 18);
    auto schemas = Algorithm::allSchemas();
    assert(schemas.size() == 18);

    for (const auto& name : names) {
        auto alg = Algorithm::createByName(name);
        assert(alg != nullptr);
        ParameterSchema schema = alg->parameterSchema();
        assert(!schema.parameters().empty());
        assert(!schema.summary().empty());

        // Default values + dummy required workspace refs must validate cleanly
        auto cfg = schema.defaultValues(false);
        for (const auto& p : schema.parameters()) {
            if (p.required && cfg[p.key].empty()) {
                cfg[p.key] = "dummy_ws_item";
            }
        }
        std::string err;
        assert(alg->validateConfig(cfg, &err));

        // Presettable filter must strip input_name/output_name/target
        auto presetCfg = schema.filterPresettable(cfg);
        assert(presetCfg.count("input_name") == 0);
        assert(presetCfg.count("output_name") == 0);
        assert(presetCfg.count("target") == 0);
    }

    // 2. Verify schema validation rejects invalid enum / out-of-range numeric values
    {
        ParameterSchema stackSchema = Algorithm::schemaForName("Stacking");
        std::string err;
        std::map<std::string, std::string> badEnum = {
            {"input_name", "a"}, {"output_name", "b"}, {"method", "invalid_op"}
        };
        assert(!stackSchema.validate(badEnum, &err));
        assert(!err.empty());

        std::map<std::string, std::string> badRange = {
            {"input_name", "a"}, {"output_name", "b"}, {"sigma_low", "-5.0"}
        };
        assert(!stackSchema.validate(badRange, &err));
    }

    // 3. Verify headless StretchingAlgorithmWrapper mode=autostretch
    {
        WorkspaceRegistry ws;
        auto img = std::make_shared<GrayscaleImage>(32, 32);
        float* ptr = img->buffer()->data();
        for (int i = 0; i < 32 * 32; ++i) {
            ptr[i] = 0.01f + 0.00005f * (i % 64);
        }
        ws.registerElement("linear_img", img);

        auto stretchAlg = Algorithm::createByName("Stretching");
        assert(stretchAlg != nullptr);
        stretchAlg->execute(ws, {
            {"input_name", "linear_img"},
            {"output_name", "auto_stretched"},
            {"mode", "autostretch"},
            {"level", "1"}
        });
        assert(ws.contains("auto_stretched"));
        auto out = std::get<GrayscaleImagePtr>(ws.getElement("auto_stretched"));
        float outMed = out->buffer()->pixel(16, 16);
        assert(outMed > 0.05f && outMed < 0.5f);
    }

    std::cout << "[+] Parameter Schema & Core Automated Helpers Test PASSED." << std::endl << std::endl;
}


void testPresetRegistryPersistenceAndScoping() {
    std::cout << "=== Running PresetRegistry Persistence & Scoping Test ===" << std::endl;

    std::string tmpDir = TempDirectory::createTempDir("preset_registry_test");
    QString globalPath = QString::fromStdString(tmpDir) + "/presets.json";
    QString exportPath = QString::fromStdString(tmpDir) + "/pack.blpresets.json";

    auto& reg = PresetRegistry::instance();
    assert(reg.loadGlobalPresets(globalPath));
    reg.clearProjectPresets();

    PresetEntry gEntry;
    gEntry.targetType = "algorithm";
    gEntry.targetId   = "Stacking";
    gEntry.name       = "Fast Drizzle";
    gEntry.scope      = PresetScope::Global;
    gEntry.params     = {{"method", "average"}, {"rejection", "winsorized_sigma"}, {"sigma_high", "2.5"}};
    reg.savePreset(gEntry);

    PresetEntry pEntry = gEntry;
    pEntry.scope = PresetScope::Project;
    pEntry.params["sigma_high"] = "2.0";
    reg.savePreset(pEntry);

    auto resolved = reg.findPreset("algorithm", "Stacking", "Fast Drizzle");
    assert(resolved.has_value());
    assert(resolved->scope == PresetScope::Project);
    assert(resolved->params.at("sigma_high") == "2.0");

    auto resolvedGlobal = reg.findPreset("algorithm", "Stacking", "Fast Drizzle", PresetScope::Global);
    assert(resolvedGlobal.has_value());
    assert(resolvedGlobal->params.at("sigma_high") == "2.5");

    QJsonArray projArr = reg.serializeProjectPresets();
    assert(projArr.size() == 1);
    reg.clearProjectPresets();
    assert(!reg.findPreset("algorithm", "Stacking", "Fast Drizzle", PresetScope::Project).has_value());
    reg.restoreProjectPresets(projArr);
    assert(reg.findPreset("algorithm", "Stacking", "Fast Drizzle", PresetScope::Project).has_value());

    assert(reg.loadGlobalPresets(globalPath));
    auto reloaded = reg.findPreset("algorithm", "Stacking", "Fast Drizzle", PresetScope::Global);
    assert(reloaded.has_value());
    assert(reloaded->params.at("rejection") == "winsorized_sigma");

    assert(reg.exportPresetsToFile(exportPath, PresetScope::Global));
    assert(reg.deletePreset("algorithm", "Stacking", "Fast Drizzle", PresetScope::Global));
    assert(!reg.findPreset("algorithm", "Stacking", "Fast Drizzle", PresetScope::Global).has_value());
    int imported = reg.importPresetsFromFile(exportPath, PresetScope::Global, true);
    assert(imported == 1);
    assert(reg.findPreset("algorithm", "Stacking", "Fast Drizzle", PresetScope::Global).has_value());

    assert(reg.renamePreset("algorithm", "Stacking", "Fast Drizzle", "Drizzle 2x", PresetScope::Global));
    assert(reg.findPreset("algorithm", "Stacking", "Drizzle 2x", PresetScope::Global).has_value());
    assert(reg.copyPresetToScope("algorithm", "Stacking", "Drizzle 2x", PresetScope::Global, PresetScope::Project));
    assert(reg.findPreset("algorithm", "Stacking", "Drizzle 2x", PresetScope::Project).has_value());

    reg.clearProjectPresets();
    QDir(QString::fromStdString(tmpDir)).removeRecursively();
    std::cout << "[+] PresetRegistry Persistence & Scoping Test PASSED." << std::endl << std::endl;
}


void testCloneImageMetadataPreservation() {
    std::cout << "=== Running Clone Image Metadata Preservation (Undo/Redo Foundation) Test ===" << std::endl;

    // 1. Grayscale image clone preserves pixels + WCS + FITS keywords
    auto gray = std::make_shared<GrayscaleImage>(8, 8);
    gray->buffer()->setPixel(3, 4, 0.42f);
    gray->metadata().wcsSolved = true;
    gray->metadata().wcsRaCenter = 123.456;
    gray->metadata().wcsDecCenter = -45.678;
    gray->metadata().exposureTime = 180.0;
    gray->metadata().fitsKeywords["OBJECT"] = "NGC7000";

    ImageVariant clonedGrayVar = ImageOperations::cloneImageVariant(ImageVariant{gray});
    assert(std::holds_alternative<GrayscaleImagePtr>(clonedGrayVar));
    auto clonedGray = std::get<GrayscaleImagePtr>(clonedGrayVar);
    assert(clonedGray.get() != gray.get());
    assert(approxEqual(clonedGray->buffer()->pixel(3, 4), 0.42f, 1e-6));
    assert(clonedGray->metadata().wcsSolved);
    assert(approxEqual(clonedGray->metadata().wcsRaCenter, 123.456, 1e-6));
    assert(clonedGray->metadata().fitsKeywords.at("OBJECT") == "NGC7000");

    // Mutating original must not affect clone
    gray->buffer()->setPixel(3, 4, 0.99f);
    gray->metadata().wcsSolved = false;
    assert(approxEqual(clonedGray->buffer()->pixel(3, 4), 0.42f, 1e-6));
    assert(clonedGray->metadata().wcsSolved);

    // 2. RGB image clone preserves all 3 channels + metadata
    auto r = std::make_shared<GrayscaleImage>(4, 4);
    auto g = std::make_shared<GrayscaleImage>(4, 4);
    auto b = std::make_shared<GrayscaleImage>(4, 4);
    r->buffer()->setPixel(1, 2, 0.1f);
    g->buffer()->setPixel(1, 2, 0.2f);
    b->buffer()->setPixel(1, 2, 0.3f);
    auto rgb = std::make_shared<RGBImage>(r, g, b);
    rgb->metadata().wcsSolved = true;
    rgb->metadata().filter = "OSC";
    rgb->metadata().fitsKeywords["INSTRUME"] = "ASI2600MC";

    ImageVariant clonedRgbVar = ImageOperations::cloneImageVariant(ImageVariant{rgb});
    assert(std::holds_alternative<RGBImagePtr>(clonedRgbVar));
    auto clonedRgb = std::get<RGBImagePtr>(clonedRgbVar);
    assert(approxEqual(clonedRgb->r()->buffer()->pixel(1, 2), 0.1f, 1e-6));
    assert(approxEqual(clonedRgb->g()->buffer()->pixel(1, 2), 0.2f, 1e-6));
    assert(approxEqual(clonedRgb->b()->buffer()->pixel(1, 2), 0.3f, 1e-6));
    assert(clonedRgb->metadata().wcsSolved);
    assert(clonedRgb->metadata().filter == "OSC");
    assert(clonedRgb->metadata().fitsKeywords.at("INSTRUME") == "ASI2600MC");

    std::cout << "[+] Clone Image Metadata Preservation Test PASSED." << std::endl << std::endl;
}

void testRcAstroClientSchemaAndArgs() {
    std::cout << "Running RC-Astro Client Schema & Args Test..." << std::endl;

    // 1. Boolean condition expression evaluator
    std::map<std::string, bool> bools = {{"ansp", true}, {"csep", false}, {"fsep", true}, {"stars", false}};
    std::map<std::string, double> nums = {{"ansp", 1.0}, {"csep", 0.0}, {"fsep", 1.0}, {"stars", 0.0}, {"ss", 0.5}};
    assert(RcAstroClient::evaluateCondition("ansp", bools, nums));
    assert(!RcAstroClient::evaluateCondition("!ansp", bools, nums));
    assert(RcAstroClient::evaluateCondition("!csep && fsep", bools, nums));
    assert(!RcAstroClient::evaluateCondition("csep && fsep", bools, nums));
    assert(RcAstroClient::evaluateCondition("(csep || fsep) && !stars", bools, nums));
    assert(RcAstroClient::evaluateCondition("ss", bools, nums));
    assert(!RcAstroClient::evaluateCondition("unknown_param", bools, nums));
    assert(RcAstroClient::evaluateCondition("!unknown_param", bools, nums));

    // 2. Product schema JSON parsing and CLI argument generation
    const char* sampleJson = R"({
        "schemaVersion": 6,
        "cliVersion": "2.7.0",
        "key": "bxt",
        "name": "RC-Astro BlurXTerminator",
        "displayName": "BlurXTerminator",
        "mlVersion": 4,
        "license": { "status": "permanent", "valid": true, "message": "Permanently licensed." },
        "activationUrl": "https://www.rc-astro.com/account",
        "devices": [
            { "id": "auto", "kind": "auto", "device": "gpu", "name": "Test GPU" },
            { "id": "gpu", "kind": "gpu", "name": "Test GPU" },
            { "id": "cpu", "kind": "cpu" }
        ],
        "parameters": [
            { "label": "Sharpen Stars", "name": "ss", "flag": "--ss", "type": "float", "precision": 2, "default": 0.5, "min": 0.0, "max": 0.7 },
            { "label": "Automatic PSF", "name": "ansp", "flag": "--ansp", "type": "bool", "default": true },
            { "label": "PSF Diameter", "name": "nsd", "flag": "--nsd", "type": "float", "precision": 1, "default": 0.0, "min": 0.0, "max": 8.0, "disabledIf": "ansp", "disabledValue": 0.0 },
            { "label": "UI Toggle", "name": "ui_only", "guiOnly": true, "type": "bool", "default": false }
        ],
        "modes": [
            { "flag": "--correct-only", "name": "correctOnlyMode", "label": "Correct Only", "pins": { "ss": 0.0, "ansp": true, "nsd": 0.0 } }
        ]
    })";

    RcAstroProductSchema schema;
    std::string err;
    assert(RcAstroClient::parseProductSchemaDocument(QByteArray(sampleJson), schema, &err));
    assert(schema.schemaVersion == 6);
    assert(schema.key == "bxt");
    assert(schema.displayName == "BlurXTerminator");
    assert(schema.parameters.size() == 4);
    assert(schema.modes.size() == 1);

    // Default config: should omit at-default flags, include --host for schemaVersion 6
    std::map<std::string, std::string> cfgDefault = {
        {"product", "bxt"},
        {"device", "auto"}
    };
    QStringList argsDef = RcAstroClient::buildRunArguments(schema, "/in.fits", "/out.fits", cfgDefault, 6);
    assert(argsDef.contains("bxt"));
    assert(argsDef.contains("--json"));
    assert(argsDef.contains("--host"));
    assert(!argsDef.contains("--ss"));
    assert(!argsDef.contains("--ansp"));
    assert(!argsDef.contains("--device"));

    // Custom values: disable ansp (emits --ansp=false), set nsd (now enabled!), set ss, set device=cpu, set guiOnly (must NOT emit)
    std::map<std::string, std::string> cfgCustom = {
        {"product", "bxt"},
        {"device", "cpu"},
        {"ml_version", "2"},
        {"param_ss", "0.35"},
        {"param_ansp", "false"},
        {"param_nsd", "2.5"},
        {"param_ui_only", "true"}
    };
    QStringList argsCustom = RcAstroClient::buildRunArguments(schema, "/in.fits", "/out.fits", cfgCustom, 6);
    assert(argsCustom.contains("--device"));
    assert(argsCustom.contains("cpu"));
    assert(argsCustom.contains("--ml-version"));
    assert(argsCustom.contains("2"));
    assert(argsCustom.contains("--ss"));
    assert(argsCustom.contains("0.35"));
    assert(argsCustom.contains("--ansp=false"));
    assert(argsCustom.contains("--nsd"));
    assert(argsCustom.contains("2.5"));
    assert(!argsCustom.contains("ui_only"));

    // Engaged mode: emits --correct-only and omits pinned params (--ss, --ansp, --nsd)
    std::map<std::string, std::string> cfgMode = {
        {"product", "bxt"},
        {"mode", "correctOnlyMode"},
        {"param_ss", "0.70"},
        {"param_ansp", "false"},
        {"param_nsd", "3.0"}
    };
    QStringList argsMode = RcAstroClient::buildRunArguments(schema, "/in.fits", "/out.fits", cfgMode, 5);
    assert(argsMode.contains("--correct-only"));
    assert(!argsMode.contains("--ss"));
    assert(!argsMode.contains("--ansp"));
    assert(!argsMode.contains("--ansp=false"));
    assert(!argsMode.contains("--nsd"));
    // schemaVersion 5 must NOT pass --host
    assert(!argsMode.contains("--host"));

    // 3. Live discovery test when rc-astro is installed on PATH
    std::string liveBin = RcAstroClient::resolveBinaryPath();
    if (!liveBin.empty()) {
        RcAstroProductsDoc prodDoc;
        assert(RcAstroClient::queryProducts(prodDoc, &err, liveBin));
        assert(prodDoc.schemaVersion >= 1);
        assert(!prodDoc.products.empty());
        RcAstroProductSchema liveSchema;
        assert(RcAstroClient::queryProductSchema(prodDoc.products.front().key, liveSchema, &err, liveBin, prodDoc.schemaVersion));
        assert(liveSchema.key == prodDoc.products.front().key);
        assert(!liveSchema.parameters.empty());
    }

    std::cout << "[+] RC-Astro Client Schema & Args Test PASSED." << std::endl << std::endl;
}

void testStretchingModesAndHsl() {
    std::cout << "Running Stretching Modes (HT, Curves, HSL, LUTs, AutoStretch) Test..." << std::endl;

    // 1. RGB <-> HSL round-trip across diverse colors
    for (const auto& c : std::vector<std::array<float, 3>>{
             {0.8f, 0.2f, 0.4f}, {0.1f, 0.9f, 0.3f}, {0.2f, 0.3f, 0.85f}, {0.5f, 0.5f, 0.5f}, {0.0f, 0.0f, 0.0f}}) {
        float h = 0, s = 0, l = 0, r = 0, g = 0, b = 0;
        StretchingAlgorithm::rgbToHsl(c[0], c[1], c[2], h, s, l);
        StretchingAlgorithm::hslToRgb(h, s, l, r, g, b);
        assert(approxEqual(r, c[0], 1e-4) && approxEqual(g, c[1], 1e-4) && approxEqual(b, c[2], 1e-4));
    }

    // 2. Histogram Transform (Grayscale, RGB color-preserving, HSL luminance & saturation) + LUT agreement
    auto gray = std::make_shared<GrayscaleImage>(16, 16);
    for (int i = 0; i < 256; ++i) gray->buffer()->data()[i] = i / 255.0f;
    auto htGray = StretchingAlgorithm::stretchHistogramGrayscale(gray, 0.1, 0.9, 0.25);
    auto htLut = StretchingAlgorithm::buildHistogramLUT(0.1, 0.9, 0.25);
    assert(htLut.size() == 65536);
    // Midpoint 0.25 brightens midtones relative to linear
    assert(htGray->buffer()->data()[128] > 0.5f);
    int lutIdx = static_cast<int>(gray->buffer()->data()[128] * 65535.0f);
    assert(approxEqual(htGray->buffer()->data()[128], htLut[lutIdx], 1e-3));

    auto rgb = std::make_shared<RGBImage>(16, 16);
    for (int i = 0; i < 256; ++i) {
        rgb->r()->buffer()->data()[i] = 0.4f;
        rgb->g()->buffer()->data()[i] = 0.2f;
        rgb->b()->buffer()->data()[i] = 0.1f;
    }
    auto htRgb = StretchingAlgorithm::stretchHistogramRGB(rgb, {0.0, 0.0, 0.0}, {1.0, 1.0, 1.0}, {0.25, 0.25, 0.25}, true);
    assert(htRgb->r()->buffer()->data()[0] > 0.4f && htRgb->r()->buffer()->data()[0] > htRgb->g()->buffer()->data()[0]);

    auto htHslL = StretchingAlgorithm::stretchHistogramHSL(rgb, 0.0, 1.0, 0.25, false);
    assert(htHslL->r()->buffer()->data()[0] > 0.4f);
    auto htHslS = StretchingAlgorithm::stretchHistogramHSL(rgb, 0.0, 1.0, 0.25, true);
    float h0, s0, l0, h1, s1, l1;
    StretchingAlgorithm::rgbToHsl(0.4f, 0.2f, 0.1f, h0, s0, l0);
    StretchingAlgorithm::rgbToHsl(htHslS->r()->buffer()->data()[0], htHslS->g()->buffer()->data()[0], htHslS->b()->buffer()->data()[0], h1, s1, l1);
    assert(s1 > s0 && approxEqual(l1, l0, 1e-3));

    // 3. Curves (Grayscale, RGB, HSL)
    auto curveLut = MathUtils::computeCurvesLUT({0.0, 0.5, 1.0}, {0.0, 0.75, 1.0});
    auto cGray = StretchingAlgorithm::stretchCurvesGrayscale(gray, curveLut);
    assert(approxEqual(cGray->buffer()->data()[128], 0.75, 0.02));
    auto cRgb = StretchingAlgorithm::stretchCurvesRGB(rgb, {curveLut, curveLut, curveLut}, true);
    assert(cRgb->r()->buffer()->data()[0] > 0.4f);
    auto cHsl = StretchingAlgorithm::stretchCurvesHSL(rgb, curveLut, false);
    assert(cHsl->r()->buffer()->data()[0] > 0.4f);

    // 4. GHS LUT & shadow/highlight protection + GHS HSL
    auto ghsLut = StretchingAlgorithm::buildGhsLUT(0.0, 1.0, 0.2, 4.0, 0.05, 0.95, 1);
    assert(ghsLut.size() == 65536 && ghsLut[0] == 0.0f && approxEqual(ghsLut[65535], 1.0, 1e-3));
    auto ghsHsl = StretchingAlgorithm::stretchGhsHSL(rgb, 0.0, 1.0, 0.2, 3.0, 0.0, 1.0, 1, false);
    assert(ghsHsl->r()->buffer()->data()[0] > 0.4f);

    // 5. RGB AutoStretch linked vs unlinked
    auto linRgb = std::make_shared<RGBImage>(32, 32);
    for (int i = 0; i < 32 * 32; ++i) {
        linRgb->r()->buffer()->data()[i] = 0.02f + 0.001f * (i % 5);
        linRgb->g()->buffer()->data()[i] = 0.05f + 0.001f * (i % 5);
        linRgb->b()->buffer()->data()[i] = 0.08f + 0.001f * (i % 5);
    }
    std::array<double, 3> bpL, wpL, mpL, bpU, wpU, mpU;
    StretchingAlgorithm::computeAutoStretchParamsRGB(linRgb, 1, true, bpL, wpL, mpL);
    StretchingAlgorithm::computeAutoStretchParamsRGB(linRgb, 1, false, bpU, wpU, mpU);
    assert(approxEqual(bpL[0], bpL[1], 1e-9) && approxEqual(bpL[1], bpL[2], 1e-9));
    assert(bpU[2] > bpU[0] && "Unlinked autostretch should assign higher blackpoint to brighter B channel");

    std::cout << "[+] Stretching Modes (HT, Curves, HSL, LUTs, AutoStretch) Test PASSED." << std::endl << std::endl;
}

void testBackgroundExtractionRgbAndEdgeCases() {
    std::cout << "Running RGB Background Extraction & Edge Cases Test..." << std::endl;

    const int W = 128, H = 128;
    auto rgb = std::make_shared<RGBImage>(W, H);
    float* rD = rgb->r()->buffer()->data();
    float* gD = rgb->g()->buffer()->data();
    float* bD = rgb->b()->buffer()->data();
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            float nx = static_cast<float>(x) / W;
            float ny = static_cast<float>(y) / H;
            // Distinct quadratic gradients per channel + NaN border on row 0
            if (y == 0) {
                rD[y * W + x] = gD[y * W + x] = bD[y * W + x] = std::numeric_limits<float>::quiet_NaN();
            } else {
                rD[y * W + x] = 0.10f + 0.20f * nx + 0.10f * nx * nx;
                gD[y * W + x] = 0.15f + 0.15f * ny;
                bD[y * W + x] = 0.20f - 0.10f * nx + 0.10f * ny;
            }
        }
    }

    WorkspaceRegistry ws;
    ws.registerElement("rgb_grad", rgb);
    BackgroundExtractionAlgorithm bge;

    // Poly order 2 on RGB with NaN border
    bge.execute(ws, {
        {"input_name", "rgb_grad"},
        {"output_name", "rgb_poly2"},
        {"method", "Polynomial"},
        {"order", "2"},
        {"equalize", "true"}
    });
    auto outPoly = std::get<RGBImagePtr>(ws.getElement("rgb_poly2"));
    assert(std::abs(outPoly->r()->buffer()->pixel(W - 5, H / 2) - outPoly->r()->buffer()->pixel(5, H / 2)) < 0.02f);
    assert(std::abs(outPoly->g()->buffer()->pixel(W / 2, H - 5) - outPoly->g()->buffer()->pixel(W / 2, 5)) < 0.02f);

    // RBF with non-zero smoothing & normalize=false
    bge.execute(ws, {
        {"input_name", "rgb_grad"},
        {"output_name", "rgb_rbf_smooth"},
        {"method", "RBF"},
        {"rbf_smoothing", "0.1"},
        {"equalize", "false"}
    });
    auto outRbf = std::get<RGBImagePtr>(ws.getElement("rgb_rbf_smooth"));
    assert(std::abs(outRbf->b()->buffer()->pixel(W - 5, H - 5) - outRbf->b()->buffer()->pixel(5, 5)) < 0.03f);

    // Verify generateGridPoints places edge samples ~1 sample width (31 px) from borders on full-size frames
    {
        const int LW = 1000, LH = 800;
        auto flatImg = std::make_shared<GrayscaleImage>(LW, LH);
        std::fill_n(flatImg->buffer()->data(), LW * LH, 0.25f);
        auto gridPts = BackgroundExtractor::generateGridPoints(flatImg, 5, 5, 9999.0, 9999.0);
        assert(gridPts.size() == 25);
        double minX = LW, maxX = 0.0, minY = LH, maxY = 0.0;
        for (const auto& pt : gridPts) {
            minX = std::min(minX, pt.first);
            maxX = std::max(maxX, pt.first);
            minY = std::min(minY, pt.second);
            maxY = std::max(maxY, pt.second);
        }
        assert(approxEqual(minX, 31.0, 1e-6));
        assert(approxEqual(maxX, LW - 31.0, 1e-6));
        assert(approxEqual(minY, 31.0, 1e-6));
        assert(approxEqual(maxY, LH - 31.0, 1e-6));
    }

    // Verify scale-normalized Huber IRLS downweights an outlier point and reports per-point weights
    // (including 0.0 for OOB/NaN points and < 1.0 for outlier points) while flattening bright corners
    // independently across R, G, and B (e.g. bright OIII corners in G/B with flat Red).
    {
        const int BW = 256, BH = 256;
        auto dualBand = std::make_shared<RGBImage>(BW, BH);
        float* dR = dualBand->r()->buffer()->data();
        float* dG = dualBand->g()->buffer()->data();
        float* dB = dualBand->b()->buffer()->data();
        for (int y = 0; y < BH; ++y) {
            double yn = (2.0 * y - BH) / BH;
            for (int x = 0; x < BW; ++x) {
                double xn = (2.0 * x - BW) / BW;
                double r2 = xn * xn + yn * yn;
                dR[y * BW + x] = 0.02f; // Flat Red (Ha)
                // Bright corners in G and B (OIII)
                float cornerGlow = static_cast<float>(0.01 + 0.04 * r2);
                dG[y * BW + x] = cornerGlow;
                dB[y * BW + x] = cornerGlow;
            }
        }
        // Plant a bright nebula/star patch at the center of G/B to verify IRLS downweighting
        for (int y = BH / 2 - 12; y <= BH / 2 + 12; ++y) {
            for (int x = BW / 2 - 12; x <= BW / 2 + 12; ++x) {
                dG[y * BW + x] += 0.25f;
                dB[y * BW + x] += 0.25f;
            }
        }

        // Build a 5x5 grid plus one OOB control point
        auto pts = BackgroundExtractor::generateGridPointsRGB(dualBand, 5, 5, 9999.0, 9999.0);
        assert(pts.size() == 25);
        pts.push_back({-50.0, -50.0}); // OOB -> must report weight 0.0

        std::vector<double> polyWeights;
        auto fixedPoly = BackgroundExtractor::extractRGB(
            dualBand, /*order=*/2, /*gridSize=*/5, /*huberDelta=*/3.0, /*normalize=*/true,
            nullptr, "Polynomial", 0.01, pts, 9999.0, 9999.0, "dualband_poly", "Subtraction", &polyWeights);
        assert(polyWeights.size() == pts.size());
        assert(polyWeights.back() == 0.0); // OOB point marked unused
        // Center point (index 12 in 5x5 grid) sits on the +0.25 patch and must be downweighted by Huber IRLS
        assert(polyWeights[12] < 0.2);
        // Bright corners in G and B must be flattened relative to an interior sky pixel
        assert(std::abs(fixedPoly->g()->buffer()->pixel(10, 10) - fixedPoly->g()->buffer()->pixel(BW / 4, BH / 4)) < 0.005f);
        assert(std::abs(fixedPoly->b()->buffer()->pixel(BW - 10, BH - 10) - fixedPoly->b()->buffer()->pixel(BW / 4, BH / 4)) < 0.005f);

        std::vector<double> rbfWeights;
        auto fixedRbf = BackgroundExtractor::extractRGB(
            dualBand, /*order=*/2, /*gridSize=*/5, /*huberDelta=*/3.0, /*normalize=*/true,
            nullptr, "RBF", 0.01, pts, 9999.0, 9999.0, "dualband_rbf", "Subtraction", &rbfWeights);
        assert(rbfWeights.size() == pts.size());
        assert(rbfWeights.back() == 0.0);
        assert(rbfWeights[12] < 0.5);
        assert(std::abs(fixedRbf->g()->buffer()->pixel(10, 10) - fixedRbf->g()->buffer()->pixel(BW / 4, BH / 4)) < 0.01f);
        assert(std::abs(fixedRbf->b()->buffer()->pixel(BW - 10, BH - 10) - fixedRbf->b()->buffer()->pixel(BW / 4, BH / 4)) < 0.01f);
    }

    std::cout << "[+] RGB Background Extraction & Edge Cases Test PASSED." << std::endl << std::endl;
}

void testPixelMathFunctionsAndAutoCC() {
    std::cout << "Running PixelMath Functions & Auto ColorCalibration Test..." << std::endl;

    // 1. PixelMath coordinate variables (x, y, w, h) & built-in math functions
    WorkspaceRegistry ws;
    auto img = std::make_shared<GrayscaleImage>(32, 16);
    std::fill_n(img->buffer()->data(), 32 * 16, 0.25f);
    ws.registerElement("base", img);

    PixelMathAlgorithm pm;
    pm.execute(ws, {
        {"color_space", "Grayscale"},
        {"expr_k", "clamp(sqrt(base) + (x / w) * 0.25 + (y / h) * 0.1, 0, 1)"},
        {"output_name", "pm_coords"}
    });
    auto pmOut = std::get<GrayscaleImagePtr>(ws.getElement("pm_coords"));
    // At (0, 0): sqrt(0.25) = 0.5
    assert(approxEqual(pmOut->buffer()->pixel(0, 0), 0.5, 1e-4));
    // At (16, 8): 0.5 + 0.5*0.25 + 0.5*0.1 = 0.675
    assert(approxEqual(pmOut->buffer()->pixel(16, 8), 0.675, 1e-4));

    // 2. ColorCalibrationAlgorithm::execute(mode="auto") on synthetic RGB star field with color cast
    const int W = 128, H = 128;
    auto starRgb = std::make_shared<RGBImage>(W, H);
    float* rD = starRgb->r()->buffer()->data();
    float* gD = starRgb->g()->buffer()->data();
    float* bD = starRgb->b()->buffer()->data();
    std::mt19937 rng(7);
    std::normal_distribution<float> noise(0.0f, 0.0005f);
    for (int i = 0; i < W * H; ++i) {
        rD[i] = 0.12f + noise(rng);
        gD[i] = 0.05f + noise(rng);
        bD[i] = 0.08f + noise(rng);
    }
    // Add 15 white stars scaled by (R=2.0, G=1.0, B=0.5)
    for (int s = 0; s < 15; ++s) {
        double sx = 16.0 + (s % 5) * 24.0;
        double sy = 20.0 + (s / 5) * 38.0;
        for (int py = -8; py <= 8; ++py) {
            for (int px = -8; px <= 8; ++px) {
                int ix = static_cast<int>(sx) + px;
                int iy = static_cast<int>(sy) + py;
                float gVal = static_cast<float>(0.30 * std::exp(-(px * px + py * py) / (2.0 * 1.6 * 1.6)));
                rD[iy * W + ix] += gVal * 2.0f;
                gD[iy * W + ix] += gVal * 1.0f;
                bD[iy * W + ix] += gVal * 0.5f;
            }
        }
    }
    ws.registerElement("cast_rgb", starRgb);
    ColorCalibrationAlgorithm cc;
    cc.execute(ws, {{"input_name", "cast_rgb"}, {"mode", "auto"}, {"preserve_bg", "false"}});
    auto cal = std::get<RGBImagePtr>(ws.getElement("cast_rgb"));
    // Background should now be neutralized near 0 across all channels
    assert(cal->r()->buffer()->pixel(2, 2) < 0.02f);
    assert(cal->g()->buffer()->pixel(2, 2) < 0.02f);
    assert(cal->b()->buffer()->pixel(2, 2) < 0.02f);
    // Star center (16, 20) should have R ~= G ~= B after gain equalization
    float sr = cal->r()->buffer()->pixel(16, 20);
    float sg = cal->g()->buffer()->pixel(16, 20);
    float sb = cal->b()->buffer()->pixel(16, 20);
    assert(sg > 0.15f && approxEqual(sr / sg, 1.0, 0.15) && approxEqual(sb / sg, 1.0, 0.15));

    std::cout << "[+] PixelMath Functions & Auto ColorCalibration Test PASSED." << std::endl << std::endl;
}

void testCliPluginMockEndToEnd() {
    std::cout << "Running Generalized CLI Plugin Mock End-to-End Test..." << std::endl;

    // 1. Enum string equality / inequality conditions
    std::map<std::string, bool> bools = {{"flag", true}};
    std::map<std::string, double> nums = {{"x", 0.5}};
    std::map<std::string, std::string> strs = {{"operation", "deconv-obj"}};
    assert(RcAstroClient::evaluateCondition("operation == 'deconv-obj'", bools, nums, strs));
    assert(!RcAstroClient::evaluateCondition("operation == 'denoising'", bools, nums, strs));
    assert(RcAstroClient::evaluateCondition("operation != 'background-extraction'", bools, nums, strs));
    assert(RcAstroClient::evaluateCondition("operation == 'deconv-obj' || operation == 'deconv-stellar'", bools, nums, strs));
    assert(RcAstroClient::evaluateCondition("flag && operation == 'deconv-obj'", bools, nums, strs));

    // 2. Executable mock third-party CLI plugin (no license, no devices)
    QTemporaryDir tmpDir;
    assert(tmpDir.isValid());
    QString scriptPath = tmpDir.filePath("mock_cli_plugin.sh");
    {
        QFile f(scriptPath);
        assert(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(R"(#!/usr/bin/env bash
set -e
if [ "$1" = "--json" ]; then
  echo '{"schemaVersion":6,"cliVersion":"1.2.3","products":[{"key":"mockop","name":"MockOp","displayName":"Mock Filter"}]}'
  exit 0
fi
if [ "$1" = "mockop" ] && [ "$2" = "--json" ]; then
  echo '{"schemaVersion":6,"cliVersion":"1.2.3","key":"mockop","name":"MockOp","displayName":"Mock Filter","parameters":[{"name":"strength","label":"Strength","flag":"--strength","type":"float","min":0,"max":1,"precision":2,"default":0.5}]}'
  exit 0
fi
IN_FILE="$2"
OUT_FILE=""
shift 2
while [ $# -gt 0 ]; do
  if [ "$1" = "-o" ]; then OUT_FILE="$2"; shift 2; else shift; fi
done
echo '{"event":"progress","done":50}'
cp "$IN_FILE" "$OUT_FILE"
EXTRA="${OUT_FILE%.fits}_extra.fits"
cp "$IN_FILE" "$EXTRA"
echo "{\"event\":\"status\",\"phase\":\"complete\",\"output\":\"$OUT_FILE\",\"message\":\"Primary done\"}"
echo "{\"event\":\"status\",\"phase\":\"complete\",\"output\":\"$EXTRA\",\"message\":\"Extra done\"}"
echo '{"event":"progress","done":100}'
)");
        f.close();
        assert(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }

    RcAstroProductsDoc doc;
    std::string err;
    assert(RcAstroClient::queryProducts(doc, &err, scriptPath.toStdString()));
    assert(doc.products.size() == 1);
    assert(doc.products[0].key == "mockop");
    assert(!doc.products[0].license.present);
    assert(doc.devices.empty());

    RcAstroProductSchema schema;
    assert(RcAstroClient::queryProductSchema("mockop", schema, &err, scriptPath.toStdString(), doc.schemaVersion));
    assert(schema.key == "mockop");
    assert(!schema.license.present);
    assert(schema.devices.empty());
    assert(schema.binaryPath == scriptPath.toStdString());

    // Execute via generalized "CliPlugin" algorithm alias
    WorkspaceRegistry ws;
    auto img = std::make_shared<GrayscaleImage>(16, 16);
    for (int i = 0; i < 256; ++i) img->buffer()->data()[i] = 0.25f;
    img->metadata().fitsKeywords["OBJECT"] = "M42";
    ws.registerElement("in_img", img);

    auto algo = Algorithm::createByName("CliPlugin");
    assert(algo != nullptr);
    int lastPct = 0;
    algo->execute(ws, {
        {"plugin_binary", scriptPath.toStdString()},
        {"product", "mockop"},
        {"input_name", "in_img"},
        {"output_name", "out_img"},
        {"param_strength", "0.75"}
    }, [&](int pct) { lastPct = pct; });

    assert(lastPct == 100);
    assert(ws.contains("out_img"));
    assert(ws.contains("out_img_extra"));
    auto outImg = std::get<GrayscaleImagePtr>(ws.getElement("out_img"));
    assert(outImg->metadata().fitsKeywords.at("OBJECT") == "M42");

    std::cout << "[+] Generalized CLI Plugin Mock End-to-End Test PASSED." << std::endl << std::endl;
}

void testStarNetAndGraXpertIntegrations() {
    std::cout << "Running StarNet & GraXpert Integration Tests..." << std::endl;

    // 1. Registered schemas
    assert(Algorithm::createByName("StarNet") != nullptr);
    assert(Algorithm::createByName("GraXpert") != nullptr);
    assert(!Algorithm::schemaForName("StarNet").parameters().empty());
    assert(!Algorithm::schemaForName("GraXpert").parameters().empty());

    // 2. StarNet client args & progress parsing
    QStringList snModArgs = StarNetClient::buildModernArgs(
        "/tmp/in.fits", "/tmp/out.fits", "/tmp/mask.fits", "/tmp/stars.fits",
        {{"param_stride", "128"}, {"param_upsample", "true"}, {"param_linear", "true"},
         {"param_shadows_clipping", "-2.50"}, {"param_target_background", "0.20"},
         {"param_disable_highlights_protection", "true"}});
    assert(snModArgs.contains("-i") && snModArgs.contains("/tmp/in.fits"));
    assert(snModArgs.contains("-o") && snModArgs.contains("/tmp/out.fits"));
    assert(snModArgs.contains("-m") && snModArgs.contains("/tmp/mask.fits"));
    assert(snModArgs.contains("-n") && snModArgs.contains("/tmp/stars.fits"));
    assert(snModArgs.contains("-s") && snModArgs.contains("128"));
    assert(snModArgs.contains("-u") && snModArgs.contains("--linear") && snModArgs.contains("-d"));
    assert(snModArgs.contains("--machine-progress"));

    QStringList snLegArgs = StarNetClient::buildLegacyArgs("/tmp/in.tif", "/tmp/out.tif", {{"stride", "64"}});
    assert(snLegArgs.size() == 3 && snLegArgs[2] == "64");

    int pct = 0;
    assert(StarNetClient::parseModernProgressLine(R"({"percent":62,"stage":"infer"})", pct) && pct == 62);
    assert(StarNetClient::parseModernProgressLine(R"({"progress":0.45})", pct) && pct == 45);
    assert(StarNetClient::parseLegacyProgressLine("Working: 78%", pct) && pct == 78);

    // 3. GraXpert client args for all 4 operations
    QStringList gxBg = GraXpertClient::buildArgs("/tmp/in.fits", "/tmp/out",
        {{"operation", "background-extraction"}, {"smoothing", "0.25"}, {"correction", "Division"}, {"save_background", "true"}, {"use_gpu", "false"}});
    assert(gxBg.contains("-cli") && gxBg.contains("-cmd") && gxBg.contains("background-extraction"));
    assert(gxBg.contains("-smoothing") && gxBg.contains("0.25"));
    assert(gxBg.contains("-correction") && gxBg.contains("Division"));
    assert(gxBg.contains("-bg"));
    assert(gxBg.contains("-gpu") && gxBg.contains("false"));

    QStringList gxDeconv = GraXpertClient::buildArgs("/tmp/in.fits", "/tmp/out",
        {{"operation", "deconv-stellar"}, {"strength", "0.60"}, {"psfsize", "3.20"}, {"batch_size", "8"}, {"use_gpu", "true"}});
    assert(gxDeconv.contains("deconv-stellar") && gxDeconv.contains("-psfsize") && gxDeconv.contains("3.20"));
    assert(gxDeconv.contains("-batch_size") && gxDeconv.contains("8"));

    // 4. Mock end-to-end StarNet2 & GraXpert executions
    QTemporaryDir tmpDir;
    assert(tmpDir.isValid());

    QString mockStarNet = tmpDir.filePath("mock_starnet2.sh");
    {
        QFile f(mockStarNet);
        assert(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(R"(#!/usr/bin/env bash
set -e
if [ "$1" = "--machine-info" ]; then
  echo '{"product":"StarNet2","version":"2.6.0"}'
  exit 0
fi
IN="" ; OUT="" ; MASK="" ; STARS=""
while [ $# -gt 0 ]; do
  case "$1" in
    -i) IN="$2"; shift 2 ;;
    -o) OUT="$2"; shift 2 ;;
    -m) MASK="$2"; shift 2 ;;
    -n) STARS="$2"; shift 2 ;;
    *) shift ;;
  esac
done
echo '{"percent":50,"message":"Running mock StarNet2"}' >&2
cp "$IN" "$OUT"
[ -n "$MASK" ] && cp "$IN" "$MASK"
[ -n "$STARS" ] && cp "$IN" "$STARS"
echo '{"percent":100}' >&2
)");
        f.close();
        assert(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }

    StarNetInfo snInfo = StarNetClient::probeBinary(mockStarNet.toStdString());
    assert(snInfo.mode == StarNetMode::ModernV2);
    assert(snInfo.version == "2.6.0");

    WorkspaceRegistry ws;
    auto img = std::make_shared<GrayscaleImage>(16, 16);
    for (int i = 0; i < 256; ++i) img->buffer()->data()[i] = 0.4f;
    img->metadata().fitsKeywords["OBJECT"] = "NGC7000";
    ws.registerElement("nebula", img);

    auto snAlgo = Algorithm::createByName("StarNet");
    snAlgo->execute(ws, {
        {"binary", mockStarNet.toStdString()},
        {"input_name", "nebula"},
        {"output_name", "nebula_starless"},
        {"param_generate_stars", "true"},
        {"param_generate_mask", "true"}
    });
    assert(ws.contains("nebula_starless"));
    assert(ws.contains("nebula_starless_stars"));
    assert(ws.contains("nebula_starless_mask"));

    QString mockGx = tmpDir.filePath("mock_graxpert.sh");
    {
        QFile f(mockGx);
        assert(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write(R"(#!/usr/bin/env bash
set -e
OUT_BASE="" ; SAVE_BG=0 ; IN=""
while [ $# -gt 0 ]; do
  case "$1" in
    -output) OUT_BASE="$2"; shift 2 ;;
    -bg) SAVE_BG=1; shift ;;
    -cmd|-smoothing|-correction|-strength|-psfsize|-batch_size|-gpu|-ai_version) shift 2 ;;
    -cli) shift ;;
    *) IN="$1"; shift ;;
  esac
done
echo "Processing 50%"
cp "$IN" "${OUT_BASE}.fits"
if [ "$SAVE_BG" = "1" ]; then
  cp "$IN" "${OUT_BASE}_background.fits"
fi
echo "Processing 100%"
)");
        f.close();
        assert(f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    }

    auto gxAlgo = Algorithm::createByName("GraXpert");
    gxAlgo->execute(ws, {
        {"binary", mockGx.toStdString()},
        {"input_name", "nebula"},
        {"output_name", "nebula_gx"},
        {"param_operation", "background-extraction"},
        {"param_save_background", "true"}
    });
    assert(ws.contains("nebula_gx"));
    assert(ws.contains("nebula_gx_bg"));
    auto gxOut = std::get<GrayscaleImagePtr>(ws.getElement("nebula_gx"));
    assert(gxOut->metadata().fitsKeywords.at("OBJECT") == "NGC7000");

    std::cout << "[+] StarNet & GraXpert Integration Tests PASSED." << std::endl << std::endl;
}

void testSCNRAlgorithm() {
    std::cout << "Running SCNR (Subtractive Chromatic Noise Reduction) Test..." << std::endl;

    const int W = 8, H = 8;
    auto r = std::make_shared<GrayscaleImage>(W, H);
    auto g = std::make_shared<GrayscaleImage>(W, H);
    auto b = std::make_shared<GrayscaleImage>(W, H);
    for (int i = 0; i < W * H; ++i) {
        r->buffer()->data()[i] = 0.2f;
        g->buffer()->data()[i] = 0.8f; // strong green cast
        b->buffer()->data()[i] = 0.4f;
    }
    // Insert a NaN pixel to verify NaN propagation
    g->buffer()->data()[0] = std::numeric_limits<float>::quiet_NaN();

    auto rgb = std::make_shared<RGBImage>(r, g, b);
    rgb->metadata().fitsKeywords["OBJECT"] = "M42";

    // 1. Average Neutral without lightness preservation: G clamped to 0.5*(0.2+0.4) = 0.3
    auto avgNoL = SCNRAlgorithm::applySCNR(rgb, "green", "average_neutral", 1.0, false);
    assert(std::isnan(avgNoL->g()->buffer()->data()[0]));
    assert(approxEqual(avgNoL->r()->buffer()->data()[1], 0.2, 1e-5));
    assert(approxEqual(avgNoL->g()->buffer()->data()[1], 0.3, 1e-5));
    assert(approxEqual(avgNoL->b()->buffer()->data()[1], 0.4, 1e-5));
    assert(avgNoL->metadata().fitsKeywords.at("OBJECT") == "M42");

    // 2. Maximum Neutral without lightness preservation: G clamped to max(0.2, 0.4) = 0.4
    auto maxNoL = SCNRAlgorithm::applySCNR(rgb, "green", "maximum_neutral", 1.0, false);
    assert(approxEqual(maxNoL->g()->buffer()->data()[1], 0.4, 1e-5));

    // 3. Partial amount = 0.5 with Average Neutral: G = 0.8 + 0.5*(0.3 - 0.8) = 0.55
    auto halfAmt = SCNRAlgorithm::applySCNR(rgb, "green", "average_neutral", 0.5, false);
    assert(approxEqual(halfAmt->g()->buffer()->data()[1], 0.55, 1e-5));

    // 4. Preserve Lightness keeps Rec.709 luminance equal to original
    auto avgKeepL = SCNRAlgorithm::applySCNR(rgb, "green", "average_neutral", 1.0, true);
    float yOrig = 0.2126f * 0.2f + 0.7152f * 0.8f + 0.0722f * 0.4f;
    float yNew  = 0.2126f * avgKeepL->r()->buffer()->data()[1]
                + 0.7152f * avgKeepL->g()->buffer()->data()[1]
                + 0.0722f * avgKeepL->b()->buffer()->data()[1];
    assert(approxEqual(yNew, yOrig, 1e-4));

    // 5. Workspace execution via Algorithm::createByName("SCNR")
    WorkspaceRegistry ws;
    ws.registerElement("img", rgb);
    auto algo = Algorithm::createByName("SCNR");
    assert(algo != nullptr);
    algo->execute(ws, {{"input_name", "img"}, {"output_name", "img_scnr"},
                       {"color", "green"}, {"protection", "average_neutral"},
                       {"amount", "1.0"}, {"preserve_lightness", "false"}});
    assert(ws.contains("img_scnr"));
    auto out = std::get<RGBImagePtr>(ws.getElement("img_scnr"));
    assert(approxEqual(out->g()->buffer()->data()[5], 0.3, 1e-5));

    std::cout << "[+] SCNR Test PASSED." << std::endl << std::endl;
}

void testBackgroundExtractionDivisionMode() {
    std::cout << "Running Background Extraction Division Mode Test..." << std::endl;

    const int W = 64, H = 64;
    auto img = std::make_shared<GrayscaleImage>(W, H);
    float* d = img->buffer()->data();
    // Synthetic flat image multiplied by radial vignetting (1.0 at center, ~0.5 at corners)
    for (int y = 0; y < H; ++y) {
        double yn = (2.0 * y - H) / H;
        for (int x = 0; x < W; ++x) {
            double xn = (2.0 * x - W) / W;
            double vig = 1.0 - 0.25 * (xn * xn + yn * yn);
            d[y * W + x] = static_cast<float>(0.4 * vig);
        }
    }

    auto divided = BackgroundExtractor::extractGrayscale(
        img, /*order=*/2, /*gridSize=*/8, /*huberDelta=*/5.0, /*normalize=*/true,
        nullptr, 0, 100, "Polynomial", 0.0, {}, 3.0, 1.5, "vignetted", "Division");

    float center = divided->buffer()->pixel(W / 2, H / 2);
    float corner = divided->buffer()->pixel(2, 2);
    // Vignetting should be flattened to nearly uniform intensity
    assert(std::abs(center - corner) < 0.01f);

    // Also test via WorkspaceRegistry + BackgroundExtractionAlgorithm
    WorkspaceRegistry ws;
    ws.registerElement("vig", img);
    auto bge = Algorithm::createByName("BackgroundExtraction");
    bge->execute(ws, {{"input_name", "vig"}, {"output_name", "vig_div"},
                      {"method", "Polynomial"}, {"correction_mode", "Division"},
                      {"order", "2"}, {"grid_size", "8"}, {"normalize", "true"}});
    assert(ws.contains("vig_div"));
    auto out = std::get<GrayscaleImagePtr>(ws.getElement("vig_div"));
    assert(std::abs(out->buffer()->pixel(W / 2, H / 2) - out->buffer()->pixel(2, 2)) < 0.01f);

    std::cout << "[+] Background Extraction Division Mode Test PASSED." << std::endl << std::endl;
}

void testBatchBackgroundExtractionSharedAndPerFrame() {
    std::cout << "Running Batch Background Extraction (Shared & Per-Frame Points) Test..." << std::endl;

    const int W = 64, H = 64;
    // Build 3 frames with distinct linear gradients so each frame MUST be refitted independently
    auto makeGradFrame = [&](float gx, float gy, float base) {
        auto img = std::make_shared<GrayscaleImage>(W, H);
        float* d = img->buffer()->data();
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                d[y * W + x] = base + gx * (static_cast<float>(x) / W) + gy * (static_cast<float>(y) / H);
            }
        }
        return img;
    };

    auto f0 = makeGradFrame(0.20f, 0.00f, 0.15f); // horizontal gradient
    auto f1 = makeGradFrame(0.00f, 0.25f, 0.20f); // vertical gradient
    auto f2 = makeGradFrame(-0.15f, 0.15f, 0.30f); // diagonal gradient

    std::vector<GrayscaleImagePtr> frames = {f0, f1, f2};
    auto batch = std::make_shared<ImageBatch>(
        3,
        [frames](int i) -> ImageVariant { return frames[i]; },
        std::vector<std::string>{"frame0", "frame1", "frame2"});

    // Mark frames 0 and 1 as registered with a small translation offset to test projection + OOB safety
    FrameMetadata m0;
    m0.registered = true;
    m0.transform = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    FrameMetadata m1;
    m1.registered = true;
    m1.dx = 4.0; m1.dy = -3.0;
    m1.transform = {1.0, 0.0, 4.0, 0.0, 1.0, -3.0};
    FrameMetadata m2;
    m2.registered = false;
    batch->setFrameMetadata(0, m0);
    batch->setFrameMetadata(1, m1);
    batch->setFrameMetadata(2, m2);

    // Place shared control points on frame 0 (including one point near the edge that shifts OOB on frame 1)
    std::vector<std::pair<double, double>> sharedPts = {
        {2.0, 2.0},   // shifts to (-2, 5) on frame 1 -> tests OOB bounds safety
        {10.0, 10.0}, {50.0, 10.0},
        {10.0, 50.0}, {50.0, 50.0},
        {32.0, 32.0}
    };
    batch->setBgeControlPoints(sharedPts, 0);
    assert(batch->bgeRefFrameIndex() == 0);
    assert(batch->bgeControlPoints().size() == sharedPts.size());

    // Verify registration projection on frame 1: inv(T1) * T0 shifts (x, y) by (-4, +3)
    auto projPts = batch->bgeControlPointsForFrame(1);
    assert(projPts.size() == sharedPts.size());
    assert(approxEqual(projPts[1].first, 6.0, 1e-6));
    assert(approxEqual(projPts[1].second, 13.0, 1e-6));

    // Unregistered frame 2 keeps exact shared coordinates
    auto unregPts = batch->bgeControlPointsForFrame(2);
    assert(unregPts.size() == sharedPts.size());
    assert(approxEqual(unregPts[1].first, 10.0, 1e-6));
    assert(approxEqual(unregPts[1].second, 10.0, 1e-6));

    // 1. Run batch BGE in-place with shared points (default)
    WorkspaceRegistry ws;
    ws.registerElement("batch_bge", batch);
    auto bge = Algorithm::createByName("BackgroundExtraction");
    assert(bge != nullptr);
    bge->execute(ws, {{"input_name", "batch_bge"}, {"output_name", "batch_bge"},
                      {"method", "Polynomial"}, {"correction_mode", "Subtraction"},
                      {"order", "1"}, {"normalize", "true"}, {"shared_points", "true"}});

    assert(ws.contains("batch_bge"));
    auto outElem = ws.getElement("batch_bge");
    assert(std::holds_alternative<ImageBatchPtr>(outElem));
    auto outBatch = std::get<ImageBatchPtr>(outElem);
    assert(outBatch->count() == 3);

    // Every frame should have its own gradient flattened cleanly
    for (int i = 0; i < 3; ++i) {
        auto outImg = std::get<GrayscaleImagePtr>(outBatch->getImage(i));
        float c00 = outImg->buffer()->pixel(8, 8);
        float c10 = outImg->buffer()->pixel(W - 9, 8);
        float c01 = outImg->buffer()->pixel(8, H - 9);
        float c11 = outImg->buffer()->pixel(W - 9, H - 9);
        assert(std::abs(c00 - c10) < 0.01f);
        assert(std::abs(c00 - c01) < 0.01f);
        assert(std::abs(c00 - c11) < 0.01f);
    }

    // 2. Run batch BGE with shared_points = false (per-frame points / per-frame auto-grid)
    auto pf0 = makeGradFrame(0.18f, -0.10f, 0.25f);
    auto pf1 = makeGradFrame(-0.12f, 0.22f, 0.25f);
    pf0->buffer()->setBgeControlPoints({{10.0, 10.0}, {52.0, 10.0}, {10.0, 52.0}, {52.0, 52.0}});
    // pf1 has no manual control points -> should auto-generate its own grid
    std::vector<GrayscaleImagePtr> pfFrames = {pf0, pf1};
    auto pfBatch = std::make_shared<ImageBatch>(
        2,
        [pfFrames](int i) -> ImageVariant { return pfFrames[i]; },
        std::vector<std::string>{"pf0", "pf1"});
    pfBatch->setShareBgeControlPoints(false);
    ws.registerElement("batch_pf", pfBatch);

    bge->execute(ws, {{"input_name", "batch_pf"}, {"output_name", "batch_pf_out"},
                      {"method", "Polynomial"}, {"correction_mode", "Subtraction"},
                      {"order", "1"}, {"grid_size", "6"}, {"normalize", "true"},
                      {"shared_points", "false"}});

    auto pfOut = std::get<ImageBatchPtr>(ws.getElement("batch_pf_out"));
    assert(pfOut->count() == 2);
    for (int i = 0; i < 2; ++i) {
        auto outImg = std::get<GrayscaleImagePtr>(pfOut->getImage(i));
        float c00 = outImg->buffer()->pixel(8, 8);
        float c11 = outImg->buffer()->pixel(W - 9, H - 9);
        assert(std::abs(c00 - c11) < 0.01f);
    }

    std::cout << "[+] Batch Background Extraction (Shared & Per-Frame Points) Test PASSED." << std::endl << std::endl;
}

void testChannelOperationsSplitCombineAndMixer() {
    std::cout << "Running Channel Operations (Split/LRGB/Narrowband Mixer) Test..." << std::endl;

    const int W = 16, H = 16;
    auto r = std::make_shared<GrayscaleImage>(W, H);
    auto g = std::make_shared<GrayscaleImage>(W, H);
    auto b = std::make_shared<GrayscaleImage>(W, H);
    auto l = std::make_shared<GrayscaleImage>(W, H);
    for (int i = 0; i < W * H; ++i) {
        r->buffer()->data()[i] = 0.2f;
        g->buffer()->data()[i] = 0.5f;
        b->buffer()->data()[i] = 0.8f;
        l->buffer()->data()[i] = 0.6f;
    }
    auto rgb = std::make_shared<RGBImage>(r, g, b);

    // 1. Split RGB (+ Luminance)
    WorkspaceRegistry ws;
    ws.registerElement("color", rgb);
    auto chAlgo = Algorithm::createByName("ChannelOperations");
    assert(chAlgo != nullptr);
    chAlgo->execute(ws, {{"mode", "split_rgb"}, {"input_name", "color"},
                         {"output_name", "color"}, {"extract_luminance", "true"}});
    assert(ws.contains("color_R") && ws.contains("color_G") && ws.contains("color_B") && ws.contains("color_L"));
    assert(approxEqual(std::get<GrayscaleImagePtr>(ws.getElement("color_R"))->buffer()->data()[0], 0.2, 1e-5));
    assert(approxEqual(std::get<GrayscaleImagePtr>(ws.getElement("color_L"))->buffer()->data()[0],
                       0.2126 * 0.2 + 0.7152 * 0.5 + 0.0722 * 0.8, 1e-4));

    // 2. Split CFA (RGGB)
    auto cfa = std::make_shared<GrayscaleImage>(8, 8);
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            float v = ((y % 2 == 0) && (x % 2 == 0)) ? 0.1f :
                      ((y % 2 == 0) && (x % 2 == 1)) ? 0.2f :
                      ((y % 2 == 1) && (x % 2 == 0)) ? 0.3f : 0.4f;
            cfa->buffer()->setPixel(x, y, v);
        }
    }
    auto cfaRes = ChannelOperationsAlgorithm::splitCFA(cfa, "RGGB");
    assert(cfaRes.r->width() == 4 && cfaRes.r->height() == 4);
    assert(approxEqual(cfaRes.r->buffer()->pixel(1, 1), 0.1, 1e-5));
    assert(approxEqual(cfaRes.g1->buffer()->pixel(1, 1), 0.2, 1e-5));
    assert(approxEqual(cfaRes.g2->buffer()->pixel(1, 1), 0.3, 1e-5));
    assert(approxEqual(cfaRes.b->buffer()->pixel(1, 1), 0.4, 1e-5));

    // 3. LRGB Combine with Luminance injection
    ws.registerElement("lum", l);
    chAlgo->execute(ws, {{"mode", "combine_lrgb"}, {"r_name", "color_R"}, {"g_name", "color_G"},
                         {"b_name", "color_B"}, {"l_name", "lum"}, {"l_weight", "1.0"},
                         {"saturation", "1.0"}, {"output_name", "lrgb_out"}});
    assert(ws.contains("lrgb_out"));
    auto lrgb = std::get<RGBImagePtr>(ws.getElement("lrgb_out"));
    float yOut = 0.2126f * lrgb->r()->buffer()->data()[0]
               + 0.7152f * lrgb->g()->buffer()->data()[0]
               + 0.0722f * lrgb->b()->buffer()->data()[0];
    assert(approxEqual(yOut, 0.6, 1e-4));

    // 4. Narrowband Mixer: HOO & Foraxx
    auto hoo = ChannelOperationsAlgorithm::mixNarrowband(nullptr, r, b, "hoo");
    assert(approxEqual(hoo->r()->buffer()->data()[0], 0.2, 1e-5));
    assert(approxEqual(hoo->g()->buffer()->data()[0], 0.8, 1e-5));
    assert(approxEqual(hoo->b()->buffer()->data()[0], 0.8, 1e-5));

    auto foraxx = ChannelOperationsAlgorithm::mixNarrowband(r, g, b, "foraxx");
    assert(std::isfinite(foraxx->r()->buffer()->data()[0]));
    assert(std::isfinite(foraxx->g()->buffer()->data()[0]));
    assert(approxEqual(foraxx->b()->buffer()->data()[0], 0.8, 1e-5));

    std::cout << "[+] Channel Operations Test PASSED." << std::endl << std::endl;
}

void testMaskingSubsystemAndRangeMask() {
    std::cout << "=== Running Masking Subsystem & RangeMask Test ===" << std::endl;

    WorkspaceRegistry ws;
    int maskCbCount = 0;
    std::string lastMaskCbTarget;
    ws.setMaskChangedCallback([&](const std::string& target) {
        maskCbCount++;
        lastMaskCbTarget = target;
    });

    // Build 8x4 RGB target image and 8x4 grayscale mask (left half = 0.0 protected, right half = 1.0 editable, middle col = 0.5)
    auto r = std::make_shared<GrayscaleImage>(8, 4);
    auto g = std::make_shared<GrayscaleImage>(8, 4);
    auto b = std::make_shared<GrayscaleImage>(8, 4);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 8; ++x) {
            r->buffer()->setPixel(x, y, 0.2f);
            g->buffer()->setPixel(x, y, 0.8f); // strong green for SCNR test
            b->buffer()->setPixel(x, y, 0.2f);
        }
    }
    auto rgb = std::make_shared<RGBImage>(r, g, b);
    ws.registerElement("target_rgb", rgb, false);

    auto mask = std::make_shared<GrayscaleImage>(8, 4);
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 8; ++x) {
            float m = (x < 3) ? 0.0f : (x == 3 ? 0.5f : 1.0f);
            mask->buffer()->setPixel(x, y, m);
        }
    }
    ws.registerElement("my_mask", mask, false);

    // Wrong-size mask & RGB-as-mask & self-mask must be rejected
    auto wrongSize = std::make_shared<GrayscaleImage>(4, 4);
    ws.registerElement("wrong_size", wrongSize, false);
    assert(!ws.setMask("target_rgb", "wrong_size"));
    assert(!ws.setMask("target_rgb", "target_rgb"));
    assert(!ws.setMask("my_mask", "target_rgb")); // RGB cannot be mask

    // Attach valid mask
    assert(ws.setMask("target_rgb", "my_mask", false, true, true));
    assert(ws.hasMask("target_rgb"));
    assert(maskCbCount == 1 && lastMaskCbTarget == "target_rgb");
    auto att = ws.getMaskAttachment("target_rgb");
    assert(att.has_value() && att->maskName == "my_mask" && !att->inverted && att->visible && att->enabled);
    assert(ws.getMaskImage("target_rgb") == mask);

    // Masked SCNR execution via executeWithMask
    auto scnr = Algorithm::createByName("SCNR");
    assert(scnr != nullptr && scnr->supportsMask());
    scnr->executeWithMask(ws, {
        {"input_name", "target_rgb"},
        {"color", "green"},
        {"protection", "average_neutral"},
        {"amount", "1.0"},
        {"preserve_lightness", "false"}
    });
    // Left (mask=0) must remain 0.8; Right (mask=1) must drop to 0.2; Middle (mask=0.5) must be 0.5!
    auto scnrRgb = std::get<RGBImagePtr>(ws.getElement("target_rgb"));
    assert(approxEqual(scnrRgb->g()->buffer()->pixel(0, 0), 0.8, 1e-5));
    assert(approxEqual(scnrRgb->g()->buffer()->pixel(3, 0), 0.5, 1e-5));
    assert(approxEqual(scnrRgb->g()->buffer()->pixel(6, 0), 0.2, 1e-5));

    // Invert mask and run PixelMath targeting target_rgb: now left is editable, right is protected!
    assert(ws.setMaskInverted("target_rgb", true));
    auto pm = Algorithm::createByName("PixelMath");
    assert(pm != nullptr && pm->supportsMask());
    pm->executeWithMask(ws, {
        {"output_name", "target_rgb"},
        {"color_space", "RGB"},
        {"expr_r", "target_rgb * 0 + 0.9"},
        {"expr_g", "target_rgb * 0 + 0.9"},
        {"expr_b", "target_rgb * 0 + 0.9"}
    });
    auto postRgb = std::get<RGBImagePtr>(ws.getElement("target_rgb"));
    // Left (raw mask=0 -> inverted eff=1.0) becomes 0.9; Right (raw mask=1 -> inverted eff=0.0) stays R=0.2, G=0.2, B=0.2
    assert(approxEqual(postRgb->r()->buffer()->pixel(0, 0), 0.9, 1e-5));
    assert(approxEqual(postRgb->r()->buffer()->pixel(6, 0), 0.2, 1e-5));

    // Rename propagation for mask and target
    assert(ws.renameElement("my_mask", "renamed_mask"));
    assert(ws.getMaskAttachment("target_rgb")->maskName == "renamed_mask");
    assert(ws.renameElement("target_rgb", "renamed_target"));
    assert(!ws.hasMask("target_rgb"));
    assert(ws.hasMask("renamed_target"));
    assert(ws.getMaskAttachment("renamed_target")->maskName == "renamed_mask");

    // Unregistering mask auto-detaches from target
    assert(ws.unregisterElement("renamed_mask"));
    assert(!ws.hasMask("renamed_target"));

    // RangeMaskAlgorithm tests (Luminance, Hue wrap-around, Fuzziness, Smoothness, Screening, Invert, apply_as_mask)
    auto colorImg = std::make_shared<RGBImage>(6, 2);
    // Col 0: pure red (Hue ~ 0.0, Sat=1, Lum=0.2126)
    // Col 1: pure green (Hue ~ 0.333, Sat=1, Lum=0.7152)
    // Col 2: pure blue (Hue ~ 0.667, Sat=1, Lum=0.0722)
    // Col 3: gray 0.5 (Sat=0, Chroma=0, Lum=0.5)
    // Col 4: white 1.0 (Sat=0, Lum=1.0)
    // Col 5: black 0.0 (Sat=0, Lum=0.0)
    float colsR[6] = {1.0f, 0.0f, 0.0f, 0.5f, 1.0f, 0.0f};
    float colsG[6] = {0.0f, 1.0f, 0.0f, 0.5f, 1.0f, 0.0f};
    float colsB[6] = {0.0f, 0.0f, 1.0f, 0.5f, 1.0f, 0.0f};
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 6; ++x) {
            colorImg->r()->buffer()->setPixel(x, y, colsR[x]);
            colorImg->g()->buffer()->setPixel(x, y, colsG[x]);
            colorImg->b()->buffer()->setPixel(x, y, colsB[x]);
        }
    }
    ws.registerElement("color_test", colorImg, false);

    // Luminance range [0.4, 0.8] -> selects Green (0.7152) and Gray (0.5), rejects Red/Blue/White/Black
    auto rm = Algorithm::createByName("RangeMask");
    assert(rm != nullptr && !rm->supportsMask());
    rm->executeWithMask(ws, {
        {"input_name", "color_test"},
        {"output_name", "lum_mask"},
        {"quantity", "luminance"},
        {"lower_limit", "0.4"},
        {"upper_limit", "0.8"},
        {"fuzziness", "0.0"},
        {"smoothness", "0.0"},
        {"apply_as_mask", "true"}
    });
    assert(ws.contains("lum_mask"));
    assert(ws.hasMask("color_test") && ws.getMaskAttachment("color_test")->maskName == "lum_mask");
    auto lumMask = std::get<GrayscaleImagePtr>(ws.getElement("lum_mask"));
    assert(approxEqual(lumMask->buffer()->pixel(0, 0), 0.0, 1e-5));
    assert(approxEqual(lumMask->buffer()->pixel(1, 0), 1.0, 1e-5));
    assert(approxEqual(lumMask->buffer()->pixel(2, 0), 0.0, 1e-5));
    assert(approxEqual(lumMask->buffer()->pixel(3, 0), 1.0, 1e-5));
    assert(approxEqual(lumMask->buffer()->pixel(4, 0), 0.0, 1e-5));
    assert(approxEqual(lumMask->buffer()->pixel(5, 0), 0.0, 1e-5));

    // Hue wrap-around [0.9, 0.1] selects pure red (col 0) and rejects green (col 1) and blue (col 2)
    auto hueBuf = RangeMaskAlgorithm::computeQuantityBuffer(ImageVariant(colorImg), RangeMaskAlgorithm::Quantity::Hue);
    RangeMaskAlgorithm::Params hp;
    hp.quantity = RangeMaskAlgorithm::Quantity::Hue;
    hp.lowerLimit = 0.9f;
    hp.upperLimit = 0.1f;
    auto hueMask = RangeMaskAlgorithm::evaluateRangeMask(hueBuf, hp);
    assert(approxEqual(hueMask->pixel(0, 0), 1.0, 1e-5));
    assert(approxEqual(hueMask->pixel(1, 0), 0.0, 1e-5));
    assert(approxEqual(hueMask->pixel(2, 0), 0.0, 1e-5));

    // Saturation > 0.5 selects RGB primaries (cols 0,1,2) and rejects gray/white/black (cols 3,4,5)
    auto satBuf = RangeMaskAlgorithm::computeQuantityBuffer(ImageVariant(colorImg), RangeMaskAlgorithm::Quantity::Saturation);
    RangeMaskAlgorithm::Params sp;
    sp.quantity = RangeMaskAlgorithm::Quantity::Saturation;
    sp.lowerLimit = 0.5f;
    sp.upperLimit = 1.0f;
    auto satMask = RangeMaskAlgorithm::evaluateRangeMask(satBuf, sp);
    assert(approxEqual(satMask->pixel(0, 0), 1.0, 1e-5));
    assert(approxEqual(satMask->pixel(1, 0), 1.0, 1e-5));
    assert(approxEqual(satMask->pixel(2, 0), 1.0, 1e-5));
    assert(approxEqual(satMask->pixel(3, 0), 0.0, 1e-5));
    assert(approxEqual(satMask->pixel(4, 0), 0.0, 1e-5));
    assert(approxEqual(satMask->pixel(5, 0), 0.0, 1e-5));

    // Smoothness (Gaussian blur) spreads 1.0 into neighbors
    sp.smoothness = 1.5f;
    auto smoothMask = RangeMaskAlgorithm::evaluateRangeMask(satBuf, sp);
    assert(smoothMask->pixel(3, 0) > 0.01f && smoothMask->pixel(3, 0) < 0.99f);

    std::cout << "[+] Masking Subsystem & RangeMask Test PASSED." << std::endl << std::endl;
}


void testPixelMathUnaryInvertAndRcAstroHistorySuffixes() {
    std::cout << "Running PixelMath Unary Invert & RC-Astro Suffix/History Test..." << std::endl;

    // 1. Companion suffix extraction normalizes '-' to '_' and strips 'output[-_]' prefix
    assert(RcAstroAlgorithm::extractCompanionSuffix("/tmp/output-stars.fits") == "stars");
    assert(RcAstroAlgorithm::extractCompanionSuffix("/tmp/output_stars.fits") == "stars");
    assert(RcAstroAlgorithm::extractCompanionSuffix("/tmp/-stars.fits") == "stars");
    assert(RcAstroAlgorithm::extractCompanionSuffix("/tmp/output-star-mask.fits") == "star_mask");
    assert(RcAstroAlgorithm::extractCompanionSuffix("/tmp/output.fits") == "extra");

    // 2. RC-Astro OperationRecord uses product display name when available, falling back to product key
    {
        OperationRecord recPretty = OperationRecord::makeAlgorithm(
            "RcAstro", {{"product", "sxt"}, {"product_name", "StarXTerminator"}});
        assert(recPretty.label == "StarXTerminator");
        assert(recPretty.fitsHistoryLine() == "BLastro: StarXTerminator");

        OperationRecord recFallback = OperationRecord::makeAlgorithm(
            "RcAstro", {{"product", "bxt"}});
        assert(recFallback.label == "bxt");
    }

    // 3. PixelMath unary '~' operator (~x == 1 - x) with highest unary precedence
    WorkspaceRegistry ws;
    auto imgA = std::make_shared<GrayscaleImage>(4, 4);
    auto imgB = std::make_shared<GrayscaleImage>(4, 4);
    auto imgDash = std::make_shared<GrayscaleImage>(4, 4);
    std::fill(imgA->buffer()->data(), imgA->buffer()->data() + 16, 0.2f);
    std::fill(imgB->buffer()->data(), imgB->buffer()->data() + 16, 0.5f);
    std::fill(imgDash->buffer()->data(), imgDash->buffer()->data() + 16, 0.3f);
    ws.registerElement("starless", imgA);
    ws.registerElement("stars", imgB);
    ws.registerElement("img-dash", imgDash);

    PixelMathAlgorithm pm;
    auto evalScalar = [&](const std::string& expr) -> float {
        pm.execute(ws, {{"color_space", "Grayscale"}, {"expr_k", expr}, {"output_name", "pm_out"}});
        auto out = std::get<GrayscaleImagePtr>(ws.getElement("pm_out"));
        return out->buffer()->data()[0];
    };

    // Basic invert: ~0.2 = 0.8
    assert(std::abs(evalScalar("~starless") - 0.8f) < 1e-5f);
    // Precedence over multiplication: (~0.2) * 0.5 = 0.4 (NOT 1 - 0.1 = 0.9)
    assert(std::abs(evalScalar("~starless * stars") - 0.4f) < 1e-5f);
    // Precedence over addition: (~0.2) + 0.5 = 1.3 (NOT 1 - 0.7 = 0.3)
    assert(std::abs(evalScalar("~starless + stars") - 1.3f) < 1e-5f);
    // Precedence over exponentiation: (~0.2)^2 = 0.64 (NOT 1 - 0.04 = 0.96)
    assert(std::abs(evalScalar("~starless^2") - 0.64f) < 1e-5f);
    // Classic screen blend: ~(~0.2 * ~0.5) = 1 - (0.8 * 0.5) = 0.6
    assert(std::abs(evalScalar("~(~starless * ~stars)") - 0.6f) < 1e-5f);
    // Double invert: ~~0.2 = 0.2
    assert(std::abs(evalScalar("~~starless") - 0.2f) < 1e-5f);
    // Function call & literals & unary minus interaction
    assert(std::abs(evalScalar("~sin(0)") - 1.0f) < 1e-5f);
    assert(std::abs(evalScalar("~0.25 + ~.75") - 1.0f) < 1e-5f);
    assert(std::abs(evalScalar("~-0.25") - 1.25f) < 1e-5f);
    assert(std::abs(evalScalar("-~0.25") - (-0.75f)) < 1e-5f);
    // Backticked workspace identifier
    assert(std::abs(evalScalar("~`img-dash`") - 0.7f) < 1e-5f);

    // Malformed '~' without operand throws
    bool threw = false;
    try {
        pm.execute(ws, {{"color_space", "Grayscale"}, {"expr_k", "starless + ~"}, {"output_name", "pm_err"}});
    } catch (const std::exception&) {
        threw = true;
    }
    assert(threw);

    std::cout << "[+] PixelMath Unary Invert & RC-Astro Suffix/History Test PASSED." << std::endl << std::endl;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    blastro_test::installSilentMessageHandler();

    std::cout << "========================================" << std::endl;
    std::cout << "Starting Processing Algorithm Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testGhsStretching);
    RUN_TEST(testBackgroundExtractionOnGradient);
    RUN_TEST(testRbfBackgroundExtraction);
    RUN_TEST(testMetadataPreservationAndStackingCoalescing);
    RUN_TEST(testPixelMathNamingAndExecution);
    RUN_TEST(testPixelMathRGBMode);
    RUN_TEST(testPixelMathDimensionMismatch);
    RUN_TEST(testPixelMathPrecedence);
    RUN_TEST(testColorCalibration);
    RUN_TEST(testSirilCatalogReader);
    RUN_TEST(testSirilSpccDatabase);
    RUN_TEST(testParameterSchemaAndAutoHelpers);
    RUN_TEST(testPresetRegistryPersistenceAndScoping);
    RUN_TEST(testCloneImageMetadataPreservation);
    RUN_TEST(testRcAstroClientSchemaAndArgs);
    RUN_TEST(testStretchingModesAndHsl);
    RUN_TEST(testBackgroundExtractionRgbAndEdgeCases);
    RUN_TEST(testPixelMathFunctionsAndAutoCC);
    RUN_TEST(testCliPluginMockEndToEnd);
    RUN_TEST(testStarNetAndGraXpertIntegrations);
    RUN_TEST(testSCNRAlgorithm);
    RUN_TEST(testBackgroundExtractionDivisionMode);
    RUN_TEST(testBatchBackgroundExtractionSharedAndPerFrame);
    RUN_TEST(testChannelOperationsSplitCombineAndMixer);
    RUN_TEST(testMaskingSubsystemAndRangeMask);
    RUN_TEST(testPixelMathUnaryInvertAndRcAstroHistorySuffixes);

    std::cout << "========================================" << std::endl;
    std::cout << "All Processing Algorithm Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
