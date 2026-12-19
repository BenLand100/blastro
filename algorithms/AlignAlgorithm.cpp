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

#include "AlignAlgorithm.h"
#include "Warping.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "core/TempDirectory.h"
#include "core/MathUtils.h"
#include "io/FitsIO.h"
#include <stdexcept>
#include <iostream>
#include <sstream>
#include <atomic>
#include <cmath>
#include <omp.h>
#include <QDebug>
#include <QElapsedTimer>
#include "core/Preferences.h"
#include "core/Logger.h"
#include "PreprocessingPipeline.h"

namespace blastro {

static bool parseAffineTransform(const std::string& str, std::array<double, 6>& out) {
    std::stringstream ss(str);
    std::string tok;
    std::array<double, 6> parsed{};
    int idx = 0;
    while (std::getline(ss, tok, ',')) {
        if (idx >= 6) return false;
        try {
            parsed[idx++] = std::stod(tok);
        } catch (...) {
            return false;
        }
    }
    if (idx != 6) return false;
    out = parsed;
    return true;
}

int AlignAlgorithm::findCentermostFrame(const ImageBatchPtr& batch) {
    if (!batch) return -1;
    const int count = batch->count();
    if (count <= 0) return -1;

    // Resolve default frame dimensions once without loading all frames into RAM.
    int defaultW = 0;
    int defaultH = 0;
    int firstValidIdx = -1;
    for (int i = 0; i < count; ++i) {
        if (!batch->isFrameSelected(i)) continue;
        FrameMetadata meta = batch->frameMetadata(i);
        if (!meta.registered) continue;
        if (firstValidIdx < 0) firstValidIdx = i;
        if (meta.sourceWidth > 0 && meta.sourceHeight > 0) {
            defaultW = meta.sourceWidth;
            defaultH = meta.sourceHeight;
            break;
        }
    }
    if (firstValidIdx < 0) return -1;

    if (defaultW <= 0 || defaultH <= 0) {
        std::string path = batch->frameFilepath(firstValidIdx);
        if (!path.empty()) {
            FitsIO reader;
            FitsHeaderInfo info;
            if (reader.readHeaderInfo(path, info) && info.width > 0 && info.height > 0) {
                defaultW = info.width;
                defaultH = info.height;
            }
        }
    }
    if (defaultW <= 0 || defaultH <= 0) {
        try {
            ImageVariant img = batch->getImage(firstValidIdx);
            if (std::holds_alternative<GrayscaleImagePtr>(img)) {
                auto g = std::get<GrayscaleImagePtr>(img);
                if (g) { defaultW = g->width(); defaultH = g->height(); }
            } else if (std::holds_alternative<RGBImagePtr>(img)) {
                auto rgb = std::get<RGBImagePtr>(img);
                if (rgb) { defaultW = rgb->width(); defaultH = rgb->height(); }
            }
        } catch (...) {
        }
    }

    // Project each frame's geometric center (cx, cy) through its affine transform
    // into the registration coordinate system so rotations and 180-deg meridian
    // flips (which shift the origin translation (tx, ty) by ~(W, H)) do not skew the mean.
    std::vector<std::pair<int, std::pair<double, double>>> centers;
    centers.reserve(count);
    double sumX = 0.0;
    double sumY = 0.0;

    for (int i = 0; i < count; ++i) {
        if (!batch->isFrameSelected(i)) continue;
        FrameMetadata meta = batch->frameMetadata(i);
        if (!meta.registered) continue;

        const int w = (meta.sourceWidth > 0) ? meta.sourceWidth : defaultW;
        const int h = (meta.sourceHeight > 0) ? meta.sourceHeight : defaultH;
        const double cx = (w > 0) ? (0.5 * (w - 1)) : 0.0;
        const double cy = (h > 0) ? (0.5 * (h - 1)) : 0.0;

        const auto& T = meta.transform;
        const double mappedX = T[0] * cx + T[1] * cy + T[2];
        const double mappedY = T[3] * cx + T[4] * cy + T[5];

        centers.push_back({i, {mappedX, mappedY}});
        sumX += mappedX;
        sumY += mappedY;
    }

    if (centers.empty()) return -1;

    const double avgX = sumX / static_cast<double>(centers.size());
    const double avgY = sumY / static_cast<double>(centers.size());

    int bestIdx = -1;
    double minDist2 = std::numeric_limits<double>::max();
    for (const auto& entry : centers) {
        const double dx = entry.second.first - avgX;
        const double dy = entry.second.second - avgY;
        const double dist2 = dx * dx + dy * dy;
        if (dist2 < minDist2) {
            minDist2 = dist2;
            bestIdx = entry.first;
        }
    }
    return bestIdx;
}

void AlignAlgorithm::execute(WorkspaceRegistry& workspace, 
                             const std::map<std::string, std::string>& config, 
                             ProgressCallback progress) {
    std::string inputName = config.at("input_name");
    std::string outputName = config.at("output_name");
    double drizzleScale = config.count("drizzle_scale") ? std::stod(config.at("drizzle_scale")) : 1.0;
    int threads = config.count("threads") ? std::stoi(config.at("threads")) : -1;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    bool evictCache = config.at("evict_cache") == "true";
    std::string interpolation = config.count("interpolation_method") ? config.at("interpolation_method") : "drizzle";
    bool cfaDrizzle = (config.count("cfa_drizzle") && config.at("cfa_drizzle") == "true") || (interpolation == "cfa_drizzle");
    if (interpolation == "cfa_drizzle") {
        interpolation = "drizzle";
    }
    std::string configBayerPattern = config.count("bayer_pattern") ? config.at("bayer_pattern") : "";

    if (interpolation == "drizzle") {
        double dropShrink = config.count("drop_shrink") ? std::stod(config.at("drop_shrink")) : 1.0;
        Logger::header("Align", QString("Starting execution. Input batch: %1, output batch: %2, drizzle scale: %3, drop size: %4, cfa_drizzle: %5%6, threads: %7")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(outputName))
                       .arg(drizzleScale).arg(dropShrink)
                       .arg(cfaDrizzle ? "true" : "false")
                       .arg(cfaDrizzle ? QString(" (%1)").arg(QString::fromStdString(configBayerPattern.empty() ? "auto" : Warping::normalizeBayerPattern(configBayerPattern))) : QString())
                       .arg(threads));
    } else {
        Logger::header("Align", QString("Starting execution. Input batch: %1, output batch: %2, interpolation: %3, upscale: %4x, threads: %5")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(outputName))
                       .arg(QString::fromStdString(interpolation))
                       .arg(drizzleScale).arg(threads));
    }

    QElapsedTimer totalTimer;
    totalTimer.start();

    // Set thread count for OpenMP parallel loops
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    WorkspaceElement inputElem = workspace.getElement(inputName);
    if (!std::holds_alternative<ImageBatchPtr>(inputElem)) {
        throw std::runtime_error("Image Alignment requires an Image Batch as input");
    }

    auto batch = std::get<ImageBatchPtr>(inputElem);
    int count = batch->count();

    // Determine alignment reference mode
    std::string refMode = "average_center";
    if (config.find("reference_mode") != config.end()) {
        refMode = config.at("reference_mode");
    }

    int centerFrameIdx = -1;
    double refDx = 0.0;
    double refDy = 0.0;
    double refTheta = 0.0;
    std::array<double, 6> T_ref = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    bool hasRef = false;

    if (config.count("ref_transform") && parseAffineTransform(config.at("ref_transform"), T_ref)) {
        refDx = T_ref[2];
        refDy = T_ref[5];
        refTheta = std::atan2(T_ref[3] - T_ref[1], T_ref[0] + T_ref[4]);
        hasRef = true;
        Logger::info("Align", QString("Using custom affine reference transform (theta=%1 deg)")
                     .arg(refTheta * 180.0 / M_PI, 0, 'f', 3));
    } else if (config.count("ref_dx") && config.count("ref_dy") && config.count("ref_theta")) {
        refDx = std::stod(config.at("ref_dx"));
        refDy = std::stod(config.at("ref_dy"));
        refTheta = std::stod(config.at("ref_theta"));
        double cosRef = std::cos(refTheta);
        double sinRef = std::sin(refTheta);
        T_ref = {cosRef, -sinRef, refDx, sinRef, cosRef, refDy};
        hasRef = true;
        Logger::info("Align", QString("Using custom reference offsets: dx=%1, dy=%2, theta=%3")
                     .arg(refDx).arg(refDy).arg(refTheta));
    } else if (refMode == "average_center") {
        centerFrameIdx = findCentermostFrame(batch);
        if (centerFrameIdx != -1) {
            FrameMetadata centerMeta = batch->frameMetadata(centerFrameIdx);
            refDx = centerMeta.dx;
            refDy = centerMeta.dy;
            refTheta = centerMeta.theta;
            T_ref = centerMeta.transform;
            hasRef = true;
            Logger::info("Align", QString("Average Center Mode: Selected frame %1 (%2) as center reference (offsets: dx=%3, dy=%4, theta=%5)")
                         .arg(centerFrameIdx)
                         .arg(QString::fromStdString(batch->frameName(centerFrameIdx)))
                         .arg(refDx).arg(refDy).arg(refTheta));
        } else {
            Logger::warning("Align", "Average Center Mode requested, but no registered/selected frames found. Falling back to registration reference.");
        }
    }

    // 0. Collect only selected, registered frames so unselected/unprocessed frames
    // are never inherited into the aligned output batch.
    std::vector<int> eligibleIndices;
    eligibleIndices.reserve(count);
    for (int i = 0; i < count; ++i) {
        if (!batch->isFrameSelected(i)) {
            continue;
        }
        FrameMetadata meta = batch->frameMetadata(i);
        if (!meta.registered) {
            Logger::warning("Align", QString("Frame %1/%2 (%3) is selected but not registered. Skipping.")
                            .arg(i + 1).arg(count).arg(QString::fromStdString(batch->frameName(i))));
            continue;
        }
        eligibleIndices.push_back(i);
    }
    if (eligibleIndices.empty()) {
        throw std::runtime_error("No selected registered frames in the batch to align");
    }
    const int eligibleCount = static_cast<int>(eligibleIndices.size());
    if (eligibleCount < count) {
        Logger::info("Align", QString("Aligning %1 of %2 frames (%3 unselected/unregistered excluded from output batch).")
                     .arg(eligibleCount).arg(count).arg(count - eligibleCount));
    }

    // 1. Use deterministic output_dir if provided, otherwise create a new intermediate directory
    std::string tempDir = (config.count("output_dir") && !config.at("output_dir").empty())
        ? TempDirectory::ensureDir(config.at("output_dir"))
        : TempDirectory::createTempDir("aligned");
    if (tempDir.empty()) {
        throw std::runtime_error("Failed to create temporary directory for aligned frames");
    }

    std::vector<std::string> names(eligibleCount);
    std::vector<std::string> filepaths(eligibleCount);
    std::vector<FrameMetadata> finalMetadata(eligibleCount);

    // 2. Warp each eligible frame in parallel and write to disk
    std::atomic<int> completedFrames(0);
    std::atomic<bool> warnedRgbCfa(false);
    bool cancelled = false;

    #pragma omp parallel for num_threads(threads) schedule(dynamic) shared(cancelled)
    for (int outIdx = 0; outIdx < eligibleCount; ++outIdx) {
        if (cancelled) continue;

        if (PreprocessingPipeline::isCancelled()) {
            cancelled = true;
            continue;
        }

        int i = eligibleIndices[outIdx];
        FrameMetadata meta = batch->frameMetadata(i);

        try {
            QElapsedTimer frameTimer;
            frameTimer.start();

            ImageVariant frame = batch->getImage(i);
            ImageVariant alignedFrame;
            int srcWidth = 0;
            int srcHeight = 0;
            if (std::holds_alternative<GrayscaleImagePtr>(frame)) {
                auto g = std::get<GrayscaleImagePtr>(frame);
                if (g) { srcWidth = g->width(); srcHeight = g->height(); }
            } else if (std::holds_alternative<RGBImagePtr>(frame)) {
                auto rgb = std::get<RGBImagePtr>(frame);
                if (rgb) { srcWidth = rgb->width(); srcHeight = rgb->height(); }
            }

            // Adjust offsets if a reference frame is selected
            std::array<double, 6> targetTransform = meta.transform;

            if (hasRef) {
                std::array<double, 6> invRef = MathUtils::invertAffine(T_ref);
                targetTransform = MathUtils::multiplyAffine(invRef, meta.transform);
            }

            auto [targetDx, targetDy] = MathUtils::centerShift(targetTransform, srcWidth, srcHeight);
            double targetTheta = std::atan2(targetTransform[3] - targetTransform[1], targetTransform[0] + targetTransform[4]);

            // Perform warping (backward-mapping interpolation, applying drizzle)
            if (std::holds_alternative<GrayscaleImagePtr>(frame)) {
                auto gray = std::get<GrayscaleImagePtr>(frame);
                if (interpolation == "drizzle" && cfaDrizzle) {
                    double dropShrink = config.count("drop_shrink") ? std::stod(config.at("drop_shrink")) : 1.0;
                    std::string pat = configBayerPattern;
                    if (pat.empty()) {
                        auto itPat = gray->metadata().fitsKeywords.find("BAYERPAT");
                        if (itPat != gray->metadata().fitsKeywords.end()) {
                            pat = itPat->second;
                        }
                    }
                    pat = Warping::normalizeBayerPattern(pat);

                    auto cfaResult = Warping::warpDrizzleCFA(gray, targetTransform, pat, drizzleScale, dropShrink);
                    if (cfaResult.rData && cfaResult.gData && cfaResult.bData) {
                        ImageMetadata outMeta = gray->metadata();
                        outMeta.fitsKeywords.erase("BAYERPAT");
                        cfaResult.rData->setMetadata(outMeta);

                        std::string origPath = batch->frameFilepath(i);
                        std::string outFilename = TempDirectory::getIntermediateFileName(origPath, "_aligned", i);
                        std::string fullOutPath = tempDir + "/" + outFilename;

                        FitsIO writer;
                        if (!writer.writeDrizzleRGBImage(fullOutPath,
                                cfaResult.rData, cfaResult.rWeight,
                                cfaResult.gData, cfaResult.gWeight,
                                cfaResult.bData, cfaResult.bWeight)) {
                            throw std::runtime_error("Failed to write temporary aligned CFA drizzle frame to " + fullOutPath);
                        }

                        names[outIdx] = batch->frameName(i) + "_aligned";
                        filepaths[outIdx] = fullOutPath;

                        FrameMetadata finalMeta = meta;
                        finalMeta.dx = targetDx;
                        finalMeta.dy = targetDy;
                        finalMeta.theta = targetTheta;
                        finalMeta.transform = targetTransform;
                        finalMeta.sourceWidth = srcWidth;
                        finalMeta.sourceHeight = srcHeight;
                        finalMeta.baseMetadata.fitsKeywords["DRIZZLED"] = "1";
                        finalMeta.baseMetadata.fitsKeywords.erase("BAYERPAT");
                        finalMetadata[outIdx] = finalMeta;

                        if (evictCache) {
                            batch->clearCache(i);
                        }

                        int localCompleted = ++completedFrames;
                        Logger::info("Align", QString("[%1/%2] Aligned frame '%3' (CFA sparse drizzle %4 %5x): dx=%6, dy=%7, theta=%8 deg in %9 ms")
                                     .arg(localCompleted).arg(eligibleCount)
                                     .arg(QString::fromStdString(batch->frameName(i)))
                                     .arg(QString::fromStdString(pat))
                                     .arg(drizzleScale)
                                     .arg(targetDx, 0, 'f', 2).arg(targetDy, 0, 'f', 2).arg(targetTheta * 180.0 / M_PI, 0, 'f', 3)
                                     .arg(frameTimer.elapsed()));

                        if (progress) {
                            progress(static_cast<int>(100.0 * localCompleted / eligibleCount));
                        }
                        continue;
                    }
                } else if (interpolation == "drizzle") {
                    double dropShrink = config.count("drop_shrink") ? std::stod(config.at("drop_shrink")) : 1.0;
                    auto drizzleResult = Warping::warpDrizzleGrayscale(gray, targetTransform, drizzleScale, dropShrink);
                    auto dataImg = drizzleResult.first;
                    auto weightImg = drizzleResult.second;
                    if (dataImg && weightImg) {
                        dataImg->setMetadata(gray->metadata());
                        weightImg->setMetadata(gray->metadata());
                        
                        std::string origPath = batch->frameFilepath(i);
                        std::string outFilename = TempDirectory::getIntermediateFileName(origPath, "_aligned", i);
                        std::string fullOutPath = tempDir + "/" + outFilename;

                        FitsIO writer;
                        if (!writer.writeDrizzleImage(fullOutPath, dataImg, weightImg)) {
                            throw std::runtime_error("Failed to write temporary aligned drizzle frame to " + fullOutPath);
                        }
                        
                        names[outIdx] = batch->frameName(i) + "_aligned";
                        filepaths[outIdx] = fullOutPath;
                        
                        FrameMetadata finalMeta = meta;
                        finalMeta.dx = targetDx;
                        finalMeta.dy = targetDy;
                        finalMeta.theta = targetTheta;
                        finalMeta.transform = targetTransform;
                        finalMeta.sourceWidth = srcWidth;
                        finalMeta.sourceHeight = srcHeight;
                        finalMeta.baseMetadata.fitsKeywords["DRIZZLED"] = "1";
                        finalMetadata[outIdx] = finalMeta;

                        if (evictCache) {
                            batch->clearCache(i);
                        }

                        int localCompleted = ++completedFrames;
                        Logger::info("Align", QString("[%1/%2] Aligned frame '%3' (drizzle %4x): dx=%5, dy=%6, theta=%7 deg in %8 ms")
                                     .arg(localCompleted).arg(eligibleCount)
                                     .arg(QString::fromStdString(batch->frameName(i)))
                                     .arg(drizzleScale)
                                     .arg(targetDx, 0, 'f', 2).arg(targetDy, 0, 'f', 2).arg(targetTheta * 180.0 / M_PI, 0, 'f', 3)
                                     .arg(frameTimer.elapsed()));

                        if (progress) {
                            progress(static_cast<int>(100.0 * localCompleted / eligibleCount));
                        }
                        continue;
                    }
                } else {
                    auto warped = Warping::warpGrayscale(gray, targetTransform, drizzleScale, interpolation);
                    warped->setMetadata(gray->metadata());
                    alignedFrame = warped;
                }
            } else if (std::holds_alternative<RGBImagePtr>(frame)) {
                auto rgb = std::get<RGBImagePtr>(frame);
                if (interpolation == "drizzle") {
                    if (cfaDrizzle && !warnedRgbCfa.exchange(true)) {
                        Logger::warning("Align", "CFA Sparse Drizzle was requested, but input frames are already RGB (debayered). Falling back to standard RGB drizzle.");
                    }
                    double dropShrink = config.count("drop_shrink") ? std::stod(config.at("drop_shrink")) : 1.0;
                    
                    auto rResult = Warping::warpDrizzleGrayscale(rgb->r(), targetTransform, drizzleScale, dropShrink);
                    auto gResult = Warping::warpDrizzleGrayscale(rgb->g(), targetTransform, drizzleScale, dropShrink);
                    auto bResult = Warping::warpDrizzleGrayscale(rgb->b(), targetTransform, drizzleScale, dropShrink);
                    
                    if (rResult.first && gResult.first && bResult.first) {
                        std::string origPath = batch->frameFilepath(i);
                        std::string outFilename = TempDirectory::getIntermediateFileName(origPath, "_aligned", i);
                        std::string fullOutPath = tempDir + "/" + outFilename;

                        rResult.first->setMetadata(rgb->metadata());
                        FitsIO writer;
                        if (!writer.writeDrizzleRGBImage(fullOutPath, 
                                rResult.first, rResult.second,
                                gResult.first, gResult.second,
                                bResult.first, bResult.second)) {
                            throw std::runtime_error("Failed to write temporary aligned RGB drizzle frame to " + fullOutPath);
                        }
                        
                        names[outIdx] = batch->frameName(i) + "_aligned";
                        filepaths[outIdx] = fullOutPath;
                        
                        FrameMetadata finalMeta = meta;
                        finalMeta.dx = targetDx;
                        finalMeta.dy = targetDy;
                        finalMeta.theta = targetTheta;
                        finalMeta.transform = targetTransform;
                        finalMeta.sourceWidth = srcWidth;
                        finalMeta.sourceHeight = srcHeight;
                        finalMeta.baseMetadata.fitsKeywords["DRIZZLED"] = "1";
                        finalMetadata[outIdx] = finalMeta;

                        if (evictCache) {
                            batch->clearCache(i);
                        }

                        int localCompleted = ++completedFrames;
                        Logger::info("Align", QString("[%1/%2] Aligned frame '%3' (RGB drizzle %4x): dx=%5, dy=%6, theta=%7 deg in %8 ms")
                                     .arg(localCompleted).arg(eligibleCount)
                                     .arg(QString::fromStdString(batch->frameName(i)))
                                     .arg(drizzleScale)
                                     .arg(targetDx, 0, 'f', 2).arg(targetDy, 0, 'f', 2).arg(targetTheta * 180.0 / M_PI, 0, 'f', 3)
                                     .arg(frameTimer.elapsed()));

                        if (progress) {
                            progress(static_cast<int>(100.0 * localCompleted / eligibleCount));
                        }
                        continue;
                    }
                } else {
                    auto warped = Warping::warpRGB(rgb, targetTransform, drizzleScale, interpolation);
                    warped->setMetadata(rgb->metadata());
                    alignedFrame = warped;
                }
            }

            // Save aligned frame to a temporary FITS file
            std::string origPath = batch->frameFilepath(i);
            std::string outFilename = TempDirectory::getIntermediateFileName(origPath, "_aligned", i);
            std::string fullOutPath = tempDir + "/" + outFilename;

            FitsIO writer;
            if (!writer.writeImage(fullOutPath, alignedFrame)) {
                throw std::runtime_error("Failed to write temporary aligned frame to " + fullOutPath);
            }

            names[outIdx] = batch->frameName(i) + "_aligned";
            filepaths[outIdx] = fullOutPath;
            
            FrameMetadata finalMeta = meta;
            finalMeta.dx = targetDx;
            finalMeta.dy = targetDy;
            finalMeta.theta = targetTheta;
            finalMeta.transform = targetTransform;
            finalMeta.sourceWidth = srcWidth;
            finalMeta.sourceHeight = srcHeight;
            finalMetadata[outIdx] = finalMeta;

            // Memory optimization: evict the loaded source frame from RAM
            if (evictCache) {
                batch->clearCache(i);
            }

            int localCompleted = ++completedFrames;
            Logger::info("Align", QString("[%1/%2] Aligned frame '%3': dx=%4, dy=%5, theta=%6 deg in %7 ms")
                         .arg(localCompleted).arg(eligibleCount)
                         .arg(QString::fromStdString(batch->frameName(i)))
                         .arg(targetDx, 0, 'f', 2).arg(targetDy, 0, 'f', 2).arg(targetTheta * 180.0 / M_PI, 0, 'f', 3)
                         .arg(frameTimer.elapsed()));

            if (progress) {
                progress(static_cast<int>(100.0 * localCompleted / eligibleCount));
            }
        } catch (const std::exception& e) {
            cancelled = true;
            Logger::error("Align", QString("Error aligning frame %1 (%2): %3")
                          .arg(i + 1).arg(QString::fromStdString(batch->frameName(i))).arg(e.what()));
        }
    }

    if (cancelled) {
        throw std::runtime_error("Image alignment failed or was cancelled by user.");
    }

    // 3. Create a new disk-backed ImageBatch containing only the aligned frames
    auto alignedBatch = std::make_shared<ImageBatch>(
        eligibleCount,
        [filepaths](int index) -> ImageVariant {
            FitsIO reader;
            return reader.readImage(filepaths[index]);
        },
        names,
        filepaths
    );

    // Copy over the metadata to the new aligned batch
    for (int outIdx = 0; outIdx < eligibleCount; ++outIdx) {
        alignedBatch->setFrameMetadata(outIdx, finalMetadata[outIdx]);
        alignedBatch->setFrameSelected(outIdx, true);
    }

    if (progress) progress(100);
    
    bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
    if (workspace.contains(outputName)) {
        workspace.unregisterElement(outputName);
    }
    workspace.registerElement(outputName, alignedBatch, visible);
    Logger::success("Align", QString("Finished alignment. Aligned %1/%2 frames in %3 ms (avg %4 ms per frame). Registered output batch: %5")
                    .arg(eligibleCount).arg(count).arg(totalTimer.elapsed())
                    .arg(totalTimer.elapsed() / (eligibleCount > 0 ? eligibleCount : 1))
                    .arg(QString::fromStdString(outputName)));
}

} // namespace blastro
