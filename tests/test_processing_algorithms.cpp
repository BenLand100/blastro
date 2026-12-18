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
#include "algorithms/PreprocessingPipeline.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "algorithms/RcAstroClient.h"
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

    // 1. Verify all 12 built-in algorithms are creatable and expose valid schemas
    auto names = Algorithm::registeredNames();
    assert(names.size() == 12);
    auto schemas = Algorithm::allSchemas();
    assert(schemas.size() == 12);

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


int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    blastro_test::installSilentMessageHandler();

    std::cout << "========================================" << std::endl;
    std::cout << "Starting Processing Algorithm Tests..." << std::endl;
    std::cout << "========================================" << std::endl << std::endl;

    RUN_TEST(testGhsStretching);
    RUN_TEST(testBackgroundExtractionOnGradient);
    RUN_TEST(testRbfBackgroundExtraction);
    RUN_TEST(testPlatesolvingAndMetadataPreservation);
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

    std::cout << "========================================" << std::endl;
    std::cout << "All Processing Algorithm Tests PASSED!" << std::endl;
    std::cout << "========================================" << std::endl;
    return 0;
}
