/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "algorithms/BackgroundExtractionAlgorithm.h"
#include "algorithms/BackgroundExtractor.h"
#include "algorithms/Warping.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "core/TempDirectory.h"
#include "core/MathUtils.h"
#include "io/FitsIO.h"
#include <stdexcept>
#include <iostream>
#include <QDebug>
#include <omp.h>
#include <QElapsedTimer>
#include <atomic>
#include "core/Preferences.h"
#include "core/Logger.h"

namespace blastro {

static GrayscaleImagePtr getExtractionChannel(const ImageVariant& img, const std::string& bayerPattern = "") {
    if (std::holds_alternative<GrayscaleImagePtr>(img)) {
        auto gray = std::get<GrayscaleImagePtr>(img);
        if (!bayerPattern.empty() && gray) {
            return Warping::extractCFAGreenChannel(gray, bayerPattern);
        }
        return gray;
    } else if (std::holds_alternative<RGBImagePtr>(img)) {
        return std::get<RGBImagePtr>(img)->g();
    }
    return nullptr;
}

// Extracts sky background independently per 2x2 Bayer phase (R, G1, G2, B) on an un-debayered
// raw CFA image so each color channel's gradient is removed without demosaicing.
static GrayscaleImagePtr extractCFAGrayscale(
    GrayscaleImagePtr gray,
    int order,
    int gridSize,
    double huberDelta,
    bool normalize,
    const std::string& method,
    double rbfSmoothing,
    const std::vector<std::pair<double, double>>& fullResPts,
    double maxDev,
    double maxStruct,
    const std::string& frameName,
    const std::string& correctionMode) {
    const int w = gray->width();
    const int h = gray->height();
    const float* inData = gray->buffer()->data();

    auto outBuf = std::make_shared<ImageBuffer>(w, h);
    float* outData = outBuf->data();

    for (int dy = 0; dy < 2; ++dy) {
        const int subH = (h - dy + 1) / 2;
        if (subH <= 0) continue;
        for (int dx = 0; dx < 2; ++dx) {
            const int subW = (w - dx + 1) / 2;
            if (subW <= 0) continue;

            auto subImg = std::make_shared<GrayscaleImage>(subW, subH);
            float* subData = subImg->buffer()->data();
            for (int sy = 0; sy < subH; ++sy) {
                const long srcRow = static_cast<long>(sy * 2 + dy) * w;
                const long dstRow = static_cast<long>(sy) * subW;
                for (int sx = 0; sx < subW; ++sx) {
                    subData[dstRow + sx] = inData[srcRow + (sx * 2 + dx)];
                }
            }

            std::vector<std::pair<double, double>> subPts;
            subPts.reserve(fullResPts.size());
            for (const auto& pt : fullResPts) {
                double sx = (pt.first - dx) * 0.5;
                double sy = (pt.second - dy) * 0.5;
                if (sx >= 0.0 && sx < subW && sy >= 0.0 && sy < subH) {
                    subPts.emplace_back(sx, sy);
                }
            }

            auto subRes = BackgroundExtractor::extractGrayscale(
                subImg, order, gridSize, huberDelta, normalize,
                nullptr, 0, 100, method, rbfSmoothing, subPts, maxDev, maxStruct,
                frameName + "_cfa" + std::to_string(dy * 2 + dx), correctionMode);

            const float* resData = subRes->buffer()->data();
            for (int sy = 0; sy < subH; ++sy) {
                const long dstRow = static_cast<long>(sy * 2 + dy) * w;
                const long srcRow = static_cast<long>(sy) * subW;
                for (int sx = 0; sx < subW; ++sx) {
                    outData[dstRow + (sx * 2 + dx)] = resData[srcRow + sx];
                }
            }
        }
    }

    auto outImg = std::make_shared<GrayscaleImage>(outBuf);
    outImg->setMetadata(gray->metadata());
    return outImg;
}

void BackgroundExtractionAlgorithm::execute(WorkspaceRegistry& workspace,
                                            const std::map<std::string, std::string>& config,
                                            ProgressCallback progress) {
    std::string inputName  = config.count("input_name")  ? config.at("input_name")  : "";
    std::string outputName = config.count("output_name") ? config.at("output_name") : "";

    if (inputName.empty()) {
        auto names = workspace.elementNames();
        if (names.empty())
            throw std::runtime_error("No images in the workspace to extract background from");
        inputName = names[0];
    }
    if (outputName.empty())
        outputName = inputName + "_neutralized";

    int    order      = config.count("order")       ? std::stoi(config.at("order"))       : 3;
    bool   normalize  = config.count("normalize")   ? (config.at("normalize") == "true")  : true;
    int gridSize = config.count("grid_size") ? std::stoi(config.at("grid_size")) : 10;
    int gridCols = config.count("grid_cols") ? std::stoi(config.at("grid_cols")) : gridSize;
    int gridRows = config.count("grid_rows") ? std::stoi(config.at("grid_rows")) : gridSize;
    double huberDelta = config.count("huber_delta") ? std::stod(config.at("huber_delta")) : 5.0;
    std::string method = config.count("method") ? config.at("method") : "Polynomial";
    std::string correctionMode = config.count("correction_mode") ? config.at("correction_mode") : "Subtraction";
    double rbfSmoothing = config.count("rbf_smoothing") ? std::stod(config.at("rbf_smoothing")) : 0.01;
    bool autoExclude = config.count("auto_exclude") ? (config.at("auto_exclude") == "true") : true;
    double maxDeviation = config.count("max_deviation") ? std::stod(config.at("max_deviation")) : 3.0;
    double maxStructure = config.count("max_structure") ? std::stod(config.at("max_structure")) : 1.5;
    double effectiveMaxDeviation = autoExclude ? maxDeviation : 9999.0;
    double effectiveMaxStructure = autoExclude ? maxStructure : 9999.0;
    std::string bayerPattern = config.count("bayer_pattern") ? config.at("bayer_pattern") : "";

    int threads = config.count("threads") ? std::stoi(config.at("threads")) : -1;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    Logger::header("BackgroundExtraction", QString("Starting BGE on '%1' -> '%2' [%3, mode=%4, order=%5, rbf=%6, autoExclude=%7, threads=%8]")
                   .arg(QString::fromStdString(inputName))
                   .arg(QString::fromStdString(outputName))
                   .arg(QString::fromStdString(method))
                   .arg(QString::fromStdString(correctionMode))
                   .arg(order).arg(rbfSmoothing).arg(autoExclude).arg(threads));

    QElapsedTimer totalTimer;
    totalTimer.start();

    WorkspaceElement inputElem = workspace.getElement(inputName);
    if (progress) progress(5);

    if (std::holds_alternative<ImageBatchPtr>(inputElem)) {
        auto inputBatch = std::get<ImageBatchPtr>(inputElem);
        int count = inputBatch->count();

        bool sharedPoints = config.count("shared_points")
            ? (config.at("shared_points") == "true")
            : inputBatch->shareBgeControlPoints();

        std::vector<std::pair<double, double>> refPts;
        FrameMetadata refMeta;
        int refFrameIdx = -1;

        if (sharedPoints) {
            // 1. Identify Reference Frame
            if (inputBatch->bgeRefFrameIndex() >= 0 && inputBatch->bgeRefFrameIndex() < count &&
                !inputBatch->bgeControlPoints().empty()) {
                refFrameIdx = inputBatch->bgeRefFrameIndex();
            }
            if ((refFrameIdx < 0 || refFrameIdx >= count) &&
                config.count("ref_frame_index") && !config.at("ref_frame_index").empty()) {
                refFrameIdx = std::stoi(config.at("ref_frame_index"));
            }
            if (refFrameIdx < 0 || refFrameIdx >= count) {
                for (int i = 0; i < count; ++i) {
                    if (inputBatch->isFrameSelected(i)) {
                        auto meta = inputBatch->frameMetadata(i);
                        if (meta.registered && std::abs(meta.dx) < 1e-5 && std::abs(meta.dy) < 1e-5 && std::abs(meta.theta) < 1e-5) {
                            refFrameIdx = i;
                            break;
                        }
                    }
                }
            }
            if (refFrameIdx < 0 || refFrameIdx >= count) {
                for (int i = 0; i < count; ++i) {
                    if (inputBatch->isFrameSelected(i)) {
                        refFrameIdx = i;
                        break;
                    }
                }
            }
            if (refFrameIdx < 0 || refFrameIdx >= count) {
                throw std::runtime_error("No valid frames selected in the batch");
            }

            Logger::info("BackgroundExtraction", QString("Selected reference frame index %1 for shared sample points").arg(refFrameIdx));
            refMeta = inputBatch->frameMetadata(refFrameIdx);

            // 2. Establish shared sample points (batch-level first, then reference frame buffer, then auto-grid)
            refPts = inputBatch->bgeControlPoints();
            if (refPts.empty()) {
                ImageVariant refFrame = inputBatch->getImage(refFrameIdx);
                if (std::holds_alternative<GrayscaleImagePtr>(refFrame)) {
                    auto gray = std::get<GrayscaleImagePtr>(refFrame);
                    if (gray && gray->buffer()) refPts = gray->buffer()->bgeControlPoints();
                } else if (std::holds_alternative<RGBImagePtr>(refFrame)) {
                    auto rgb = std::get<RGBImagePtr>(refFrame);
                    if (rgb && rgb->g() && rgb->g()->buffer()) refPts = rgb->g()->buffer()->bgeControlPoints();
                    else if (rgb && rgb->r() && rgb->r()->buffer()) refPts = rgb->r()->buffer()->bgeControlPoints();
                }
                if (refPts.empty()) {
                    Logger::info("BackgroundExtraction", "No manual control points on batch/reference frame. Auto-generating shared sample grid...");
                    if (std::holds_alternative<RGBImagePtr>(refFrame)) {
                        refPts = BackgroundExtractor::generateGridPointsRGB(
                            std::get<RGBImagePtr>(refFrame), gridCols, gridRows, effectiveMaxDeviation, effectiveMaxStructure);
                    } else {
                        auto refChannel = getExtractionChannel(refFrame, bayerPattern);
                        if (!refChannel) {
                            throw std::runtime_error("Failed to extract reference channel from reference frame");
                        }
                        refPts = BackgroundExtractor::generateGridPoints(refChannel, gridCols, gridRows, effectiveMaxDeviation, effectiveMaxStructure);
                    }
                }
                inputBatch->clearCache(refFrameIdx);
            }

            Logger::info("BackgroundExtraction", QString("Established %1 shared sample points for batch").arg(refPts.size()));
        } else {
            bool anySelected = false;
            for (int i = 0; i < count; ++i) {
                if (inputBatch->isFrameSelected(i)) { anySelected = true; break; }
            }
            if (!anySelected) {
                throw std::runtime_error("No valid frames selected in the batch");
            }
            Logger::info("BackgroundExtraction", "Per-frame sample points mode enabled (each frame uses its own points or auto-grid)");
        }

        std::vector<int> selectedIndices;
        selectedIndices.reserve(count);
        for (int i = 0; i < count; ++i) {
            if (inputBatch->isFrameSelected(i)) {
                selectedIndices.push_back(i);
            }
        }
        if (selectedIndices.empty()) {
            throw std::runtime_error("No valid frames selected in the batch");
        }
        const int selectedCount = static_cast<int>(selectedIndices.size());
        if (selectedCount < count) {
            Logger::info("BackgroundExtraction", QString("Processing %1 of %2 frames (%3 unselected excluded from output batch).")
                         .arg(selectedCount).arg(count).arg(count - selectedCount));
        }

        std::string tempDir = (config.count("output_dir") && !config.at("output_dir").empty())
            ? TempDirectory::ensureDir(config.at("output_dir"))
            : TempDirectory::createTempDir("bge");
        if (tempDir.empty())
            throw std::runtime_error("Failed to create intermediate directory for background extraction");

        std::vector<std::string> names(selectedCount);
        std::vector<std::string> filepaths(selectedCount);

        std::atomic<int> completedFrames{0};
        std::string exceptionMsg;
        std::atomic<bool> hasFailed{false};

        #pragma omp parallel for schedule(dynamic)
        for (int outIdx = 0; outIdx < selectedCount; ++outIdx) {
            if (hasFailed) continue;

            try {
                int i = selectedIndices[outIdx];

                QElapsedTimer frameTimer;
                frameTimer.start();

                ImageVariant frame = inputBatch->getImage(i);
                auto meta = inputBatch->frameMetadata(i);

                // Determine sample points for this frame (shared vs per-frame)
                std::vector<std::pair<double, double>> targetPts;
                if (sharedPoints) {
                    if (meta.registered && refMeta.registered) {
                        auto invTrans = MathUtils::invertAffine(meta.transform);
                        auto tRefToTarget = MathUtils::multiplyAffine(invTrans, refMeta.transform);
                        targetPts.reserve(refPts.size());
                        for (const auto& pt : refPts) {
                            targetPts.push_back(MathUtils::transformPoint(tRefToTarget, pt.first, pt.second));
                        }
                    } else {
                        targetPts = refPts;
                    }
                } else {
                    if (std::holds_alternative<GrayscaleImagePtr>(frame)) {
                        auto gray = std::get<GrayscaleImagePtr>(frame);
                        if (gray && gray->buffer()) targetPts = gray->buffer()->bgeControlPoints();
                    } else if (std::holds_alternative<RGBImagePtr>(frame)) {
                        auto rgb = std::get<RGBImagePtr>(frame);
                        if (rgb && rgb->g() && rgb->g()->buffer()) targetPts = rgb->g()->buffer()->bgeControlPoints();
                        else if (rgb && rgb->r() && rgb->r()->buffer()) targetPts = rgb->r()->buffer()->bgeControlPoints();
                    }
                    // If targetPts is still empty, BackgroundExtractor will auto-generate a grid on this frame
                }

                ImageVariant extracted;
                std::string frameName = inputBatch->frameName(i);
                if (std::holds_alternative<GrayscaleImagePtr>(frame)) {
                    auto gray = std::get<GrayscaleImagePtr>(frame);
                    if (!bayerPattern.empty()) {
                        extracted = extractCFAGrayscale(
                            gray, order, gridSize, huberDelta, normalize,
                            method, rbfSmoothing, targetPts, effectiveMaxDeviation, effectiveMaxStructure, frameName, correctionMode);
                    } else {
                        auto res = BackgroundExtractor::extractGrayscale(
                            gray,
                            order, gridSize, huberDelta, normalize,
                            nullptr, 0, 100, method, rbfSmoothing, targetPts, effectiveMaxDeviation, effectiveMaxStructure, frameName, correctionMode);
                        res->setMetadata(gray->metadata());
                        extracted = res;
                    }
                } else if (std::holds_alternative<RGBImagePtr>(frame)) {
                    auto rgb = std::get<RGBImagePtr>(frame);
                    auto res = BackgroundExtractor::extractRGB(
                        rgb,
                        order, gridSize, huberDelta, normalize,
                        nullptr, method, rbfSmoothing, targetPts, effectiveMaxDeviation, effectiveMaxStructure, frameName, correctionMode);
                    res->setMetadata(rgb->metadata());
                    extracted = res;
                } else {
                    throw std::runtime_error("Unsupported frame type in batch background extraction");
                }

                std::string origPath    = inputBatch->frameFilepath(i);
                std::string outFilename = TempDirectory::getIntermediateFileName(origPath, "_bge", i);
                std::string fullOutPath = tempDir + "/" + outFilename;

                FitsIO writer;
                if (!writer.writeImage(fullOutPath, extracted))
                    throw std::runtime_error("Failed to write background-extracted frame to " + fullOutPath);

                names[outIdx]     = inputBatch->frameName(i) + "_bge";
                filepaths[outIdx] = fullOutPath;

                inputBatch->clearCache(i);

                int completed = ++completedFrames;
                Logger::info("BackgroundExtraction", QString("[%1/%2] BGE '%3': %4 sample pts in %5 ms")
                             .arg(completed).arg(selectedCount)
                             .arg(QString::fromStdString(frameName))
                             .arg(targetPts.size())
                             .arg(frameTimer.elapsed()));
                if (progress) {
                    #pragma omp critical
                    progress(static_cast<int>(5.0 + 90.0 * completed / selectedCount));
                }
            } catch (const std::exception& e) {
                hasFailed = true;
                #pragma omp critical
                exceptionMsg = e.what();
            } catch (...) {
                hasFailed = true;
                #pragma omp critical
                exceptionMsg = "Unknown error occurred during parallel background extraction";
            }
        }

        if (hasFailed) {
            throw std::runtime_error(exceptionMsg);
        }

        auto outBatch = std::make_shared<ImageBatch>(
            selectedCount,
            [filepaths](int index) -> ImageVariant {
                FitsIO reader;
                return reader.readImage(filepaths[index]);
            },
            names, filepaths);

        for (int outIdx = 0; outIdx < selectedCount; ++outIdx) {
            outBatch->setFrameSelected(outIdx, true);
            outBatch->setFrameMetadata(outIdx, inputBatch->frameMetadata(selectedIndices[outIdx]));
        }

        bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
        workspace.registerElement(outputName, outBatch, visible);

        Logger::success("BackgroundExtraction", QString("Finished batch BGE (%1/%2 frames) in %3 ms. Registered output: %4")
                        .arg(selectedCount).arg(count).arg(totalTimer.elapsed()).arg(QString::fromStdString(outputName)));
        return;
    }

    // Single-image mode
    Logger::info("BackgroundExtraction", QString("Extracting background from '%1'...").arg(QString::fromStdString(inputName)));
    WorkspaceElement outputElem;
    if (std::holds_alternative<GrayscaleImagePtr>(inputElem)) {
        auto gray = std::get<GrayscaleImagePtr>(inputElem);
        auto res = BackgroundExtractor::extractGrayscale(
            gray,
            order, gridSize, huberDelta, normalize,
            progress, 5, 95, method, rbfSmoothing, {}, effectiveMaxDeviation, effectiveMaxStructure, inputName, correctionMode);
        res->setMetadata(gray->metadata());
        outputElem = res;
    } else if (std::holds_alternative<RGBImagePtr>(inputElem)) {
        auto rgb = std::get<RGBImagePtr>(inputElem);
        auto res = BackgroundExtractor::extractRGB(
            rgb,
            order, gridSize, huberDelta, normalize,
            progress, method, rbfSmoothing, {}, effectiveMaxDeviation, effectiveMaxStructure, inputName, correctionMode);
        res->setMetadata(rgb->metadata());
        outputElem = res;
    } else {
        throw std::runtime_error("Background extraction is not supported on this element type");
    }

    bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
    workspace.registerElement(outputName, outputElem, visible);

    if (progress) progress(100);
    Logger::success("BackgroundExtraction", QString("Finished BGE on '%1' in %2 ms. Registered output: %3")
                    .arg(QString::fromStdString(inputName)).arg(totalTimer.elapsed()).arg(QString::fromStdString(outputName)));
}

} // namespace blastro
