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

#include "algorithms/CalibrationAlgorithm.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "core/ImageBuffer.h"
#include "core/MathUtils.h"
#include "core/TempDirectory.h"
#include "io/FitsIO.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <vector>
#include <atomic>
#include <mutex>
#include "core/Logger.h"
#include <QElapsedTimer>
#include <omp.h>
#include "core/Preferences.h"
#include "algorithms/PreprocessingPipeline.h"

namespace blastro {

static inline void insertionSortFloats(float* arr, int n) {
    for (int i = 1; i < n; ++i) {
        float key = arr[i];
        int j = i - 1;
        while (j >= 0 && arr[j] > key) {
            arr[j + 1] = arr[j];
            --j;
        }
        arr[j + 1] = key;
    }
}

static inline float localNeighborMedian8(const float* data, int w, int h, int x, int y) {
    float nb[8];
    int n = 0;
    for (int dy = -1; dy <= 1; ++dy) {
        int ny = y + dy;
        if (ny < 0 || ny >= h) continue;
        int rowOff = ny * w;
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0) continue;
            int nx = x + dx;
            if (nx < 0 || nx >= w) continue;
            float v = data[rowOff + nx];
            if (!std::isnan(v)) {
                nb[n++] = v;
            }
        }
    }
    if (n == 0) return data[y * w + x];
    insertionSortFloats(nb, n);
    return (n % 2 == 1) ? nb[n / 2] : 0.5f * (nb[n / 2 - 1] + nb[n / 2]);
}

static bool detectCfaFromMetadata(const ImageMetadata& meta) {
    auto it = meta.fitsKeywords.find("BAYERPAT");
    if (it == meta.fitsKeywords.end()) return false;
    std::string pat = it->second;
    pat.erase(std::remove_if(pat.begin(), pat.end(), [](unsigned char c) {
        return c == '\'' || c == '"' || std::isspace(c);
    }), pat.end());
    std::transform(pat.begin(), pat.end(), pat.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return pat == "RGGB" || pat == "BGGR" || pat == "GRBG" || pat == "GBRG";
}

CalibrationAlgorithm::BadPixelMap CalibrationAlgorithm::buildBadPixelMap(
    const GrayscaleImagePtr& dark,
    double hotSigma,
    double coldSigma) {
    BadPixelMap map;
    if (!dark || (hotSigma <= 0.0 && coldSigma <= 0.0)) {
        return map;
    }

    int w = dark->width();
    int h = dark->height();
    if (w < 3 || h < 3) {
        return map;
    }

    int numPixels = w * h;
    const float* darkData = dark->buffer()->data();

    // Estimate dark pixel-to-pixel residual median and MAD on a dense odd-stride sample.
    // Using local 3x3 neighbor-median residuals makes detection immune to smooth amp glow.
    int step = std::max(1, numPixels / 200000);
    if (step > 1 && (step % 2 == 0)) ++step;

    std::vector<float> sampleResiduals;
    sampleResiduals.reserve(static_cast<size_t>(std::min(numPixels, 220000)));
    for (int i = 0; i < numPixels; i += step) {
        float v = darkData[i];
        if (std::isnan(v)) continue;
        int y = i / w;
        int x = i - y * w;
        sampleResiduals.push_back(v - localNeighborMedian8(darkData, w, h, x, y));
    }

    if (sampleResiduals.empty()) {
        return map;
    }

    float medR = MathUtils::computeMedian(sampleResiduals);
    std::vector<float> absDev(sampleResiduals.size());
    for (size_t i = 0; i < sampleResiduals.size(); ++i) {
        absDev[i] = std::abs(sampleResiduals[i] - medR);
    }
    float madR = MathUtils::computeMedian(absDev);

    double sigma = 1.4826 * static_cast<double>(madR);
    double effSigma = std::max(sigma, 1e-6);
    double hotThresh = static_cast<double>(medR) + hotSigma * effSigma;
    double coldThresh = static_cast<double>(medR) - coldSigma * effSigma;

    map.width = w;
    map.height = h;
    map.residualSigma = sigma;
    map.mask.assign(static_cast<size_t>(numPixels), 0);

    int hotCount = 0;
    int coldCount = 0;
    #pragma omp parallel for reduction(+:hotCount, coldCount)
    for (int y = 0; y < h; ++y) {
        int rowOff = y * w;
        for (int x = 0; x < w; ++x) {
            int idx = rowOff + x;
            float v = darkData[idx];
            if (std::isnan(v)) continue;
            double r = static_cast<double>(v) - static_cast<double>(localNeighborMedian8(darkData, w, h, x, y));
            if (hotSigma > 0.0 && r > hotThresh) {
                map.mask[static_cast<size_t>(idx)] = 1;
                ++hotCount;
            } else if (coldSigma > 0.0 && r < coldThresh) {
                map.mask[static_cast<size_t>(idx)] = 2;
                ++coldCount;
            }
        }
    }

    map.hotCount = hotCount;
    map.coldCount = coldCount;
    map.badIndices.reserve(static_cast<size_t>(hotCount + coldCount));
    for (int i = 0; i < numPixels; ++i) {
        if (map.mask[static_cast<size_t>(i)] != 0) {
            map.badIndices.push_back(i);
        }
    }

    return map;
}

void CalibrationAlgorithm::applyCosmeticCorrection(ImageBuffer& buffer,
                                                   const BadPixelMap& map,
                                                   bool cfaAware) {
    if (map.badIndices.empty()) return;
    int w = buffer.width();
    int h = buffer.height();
    if (w != map.width || h != map.height) return;

    float* data = buffer.data();
    const uint8_t* mask = map.mask.data();
    int stride = cfaAware ? 2 : 1;
    int numBad = static_cast<int>(map.badIndices.size());

    // Every read accesses mask[ni] == 0 and every write modifies mask[idx] != 0,
    // so the read and write sets are strictly disjoint and lock-free in OpenMP.
    #pragma omp parallel for if(numBad > 256)
    for (int k = 0; k < numBad; ++k) {
        int idx = map.badIndices[static_cast<size_t>(k)];
        int y = idx / w;
        int x = idx - y * w;

        float nb[16];
        int n = 0;
        for (int dy = -1; dy <= 1; ++dy) {
            int ny = y + dy * stride;
            if (ny < 0 || ny >= h) continue;
            int rowOff = ny * w;
            for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0) continue;
                int nx = x + dx * stride;
                if (nx < 0 || nx >= w) continue;
                int ni = rowOff + nx;
                if (mask[ni] == 0) {
                    float v = data[ni];
                    if (!std::isnan(v)) {
                        nb[n++] = v;
                    }
                }
            }
        }

        // Fallback ring at radius 2*stride for clustered bad pixels (still same CFA phase)
        if (n == 0) {
            for (int dy = -2; dy <= 2; ++dy) {
                int ny = y + dy * stride;
                if (ny < 0 || ny >= h) continue;
                int rowOff = ny * w;
                for (int dx = -2; dx <= 2; ++dx) {
                    if (std::abs(dx) < 2 && std::abs(dy) < 2) continue;
                    int nx = x + dx * stride;
                    if (nx < 0 || nx >= w) continue;
                    int ni = rowOff + nx;
                    if (mask[ni] == 0) {
                        float v = data[ni];
                        if (!std::isnan(v)) {
                            nb[n++] = v;
                        }
                    }
                }
            }
        }

        if (n > 0) {
            insertionSortFloats(nb, n);
            data[idx] = (n % 2 == 1) ? nb[n / 2] : 0.5f * (nb[n / 2 - 1] + nb[n / 2]);
        }
    }
}

static GrayscaleImagePtr calibrateChannel(GrayscaleImagePtr input,
                                         GrayscaleImagePtr bias,
                                         GrayscaleImagePtr dark,
                                         GrayscaleImagePtr flat,
                                         float flatMean = 0.0f,
                                         const CalibrationAlgorithm::BadPixelMap* badMap = nullptr,
                                         bool cfaAware = false,
                                         std::function<void(int)> progressSub = nullptr) {
    if (!input) {
        throw std::runtime_error("Input channel is null");
    }

    int w = input->width();
    int h = input->height();

    // Verify dimension consistency for any provided calibration frames
    if (bias && (bias->width() != w || bias->height() != h)) {
        throw std::runtime_error("Bias image dimensions do not match the input image");
    }
    if (dark && (dark->width() != w || dark->height() != h)) {
        throw std::runtime_error("Dark image dimensions do not match the input image");
    }
    if (flat && (flat->width() != w || flat->height() != h)) {
        throw std::runtime_error("Flat image dimensions do not match the input image");
    }

    auto outBuffer = std::make_shared<ImageBuffer>(w, h);
    float* outData = outBuffer->data();
    const float* inData = input->buffer()->data();

    const float* biasData = bias ? bias->buffer()->data() : nullptr;
    const float* darkData = dark ? dark->buffer()->data() : nullptr;
    const float* flatData = flat ? flat->buffer()->data() : nullptr;

    // Calculate flat mean for normalization if not pre-calculated
    if (flatData && flatMean <= 0.0f) {
        double sum = 0.0;
        int count = 0;
        int numPixels = w * h;
        #pragma omp parallel for reduction(+:sum, count)
        for (int i = 0; i < numPixels; ++i) {
            float val = flatData[i];
            if (!std::isnan(val)) {
                sum += val;
                count++;
            }
        }
        flatMean = (count > 0) ? static_cast<float>(sum / count) : 1.0f;
        if (std::abs(flatMean) < 1e-6f) {
            flatMean = 1.0f; // Prevent division-by-zero during normalization
        }
    }

    float invFlatMean = 1.0f;
    if (flatData) {
        invFlatMean = 1.0f / flatMean;
    }

    int numPixels = w * h;
    std::atomic<int> processed(0);
    int lastPercent = 0;
    std::mutex progressMutex;

    #pragma omp parallel for
    for (int i = 0; i < numPixels; ++i) {
        float val = inData[i];
        if (darkData) val -= darkData[i];
        if (biasData) val -= biasData[i];

        if (flatData) {
            // Apply normalized flat: Calibrated = (Input - Dark - Bias) / (Flat / FlatMean)
            float fVal = flatData[i] * invFlatMean;
            if (std::abs(fVal) < 1e-6f) {
                outData[i] = 0.0f; // Division-by-zero safety
            } else {
                outData[i] = val / fVal;
            }
        } else {
            outData[i] = val;
        }

        // Thread-safe, throttled progress updates in 2% steps (every 1/50th of total pixels)
        if (progressSub) {
            int localProcessed = ++processed;
            if (localProcessed % (numPixels / 50) == 0 || localProcessed == numPixels) {
                int percent = static_cast<int>(100.0 * localProcessed / numPixels);
                std::lock_guard<std::mutex> lock(progressMutex);
                if (percent > lastPercent) {
                    lastPercent = percent;
                    progressSub(percent);
                }
            }
        }
    }

    // Apply dark-based cosmetic correction after dark/bias subtraction and flat division
    if (badMap && !badMap->badIndices.empty()) {
        CalibrationAlgorithm::applyCosmeticCorrection(*outBuffer, *badMap, cfaAware);
    }

    // Ensure final 100% progress update is sent
    if (progressSub && lastPercent < 100) {
        progressSub(100);
    }

    return std::make_shared<GrayscaleImage>(outBuffer);
}

void CalibrationAlgorithm::execute(WorkspaceRegistry& workspace, 
                                   const std::map<std::string, std::string>& config, 
                                   ProgressCallback progress) {
    QElapsedTimer totalTimer;
    totalTimer.start();

    std::string inputName = config.at("input_name");
    std::string outputName = config.at("output_name");
    
    std::string biasName = config.count("bias_name") ? config.at("bias_name") : "";
    std::string darkName = config.count("dark_name") ? config.at("dark_name") : "";
    std::string flatName = config.count("flat_name") ? config.at("flat_name") : "";

    bool cosmeticCorrection = config.count("cosmetic_correction")
        ? (config.at("cosmetic_correction") == "true" || config.at("cosmetic_correction") == "1")
        : true;
    double hotSigma = config.count("hot_sigma") ? std::stod(config.at("hot_sigma")) : 5.0;
    double coldSigma = config.count("cold_sigma") ? std::stod(config.at("cold_sigma")) : 5.0;
    std::string cosmeticCfaMode = config.count("cosmetic_cfa") ? config.at("cosmetic_cfa") : "auto";

    int threads = config.count("threads") ? std::stoi(config.at("threads")) : -1;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    Logger::header("Calibration", QString("Starting execution. Input: %1, output: %2, threads: %3")
                   .arg(QString::fromStdString(inputName))
                   .arg(QString::fromStdString(outputName))
                   .arg(threads));
    Logger::info("Calibration", QString("Calibration frames - Bias: %1, Dark: %2, Flat: %3")
                 .arg(biasName.empty() ? "<None>" : QString::fromStdString(biasName))
                 .arg(darkName.empty() ? "<None>" : QString::fromStdString(darkName))
                 .arg(flatName.empty() ? "<None>" : QString::fromStdString(flatName)));

    WorkspaceElement inputElem = workspace.getElement(inputName);

    // 1. Resolve optional Bias frame (can be Grayscale or RGB)
    GrayscaleImagePtr biasR = nullptr, biasG = nullptr, biasB = nullptr;
    if (!biasName.empty() && workspace.contains(biasName)) {
        WorkspaceElement elem = workspace.getElement(biasName);
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            auto img = std::get<GrayscaleImagePtr>(elem);
            biasR = biasG = biasB = img;
        } else if (std::holds_alternative<RGBImagePtr>(elem)) {
            auto img = std::get<RGBImagePtr>(elem);
            biasR = img->r();
            biasG = img->g();
            biasB = img->b();
        }
    }

    // 2. Resolve optional Dark frame
    GrayscaleImagePtr darkR = nullptr, darkG = nullptr, darkB = nullptr;
    if (!darkName.empty() && workspace.contains(darkName)) {
        WorkspaceElement elem = workspace.getElement(darkName);
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            auto img = std::get<GrayscaleImagePtr>(elem);
            darkR = darkG = darkB = img;
        } else if (std::holds_alternative<RGBImagePtr>(elem)) {
            auto img = std::get<RGBImagePtr>(elem);
            darkR = img->r();
            darkG = img->g();
            darkB = img->b();
        }
    }

    // 2b. Precompute dark-based bad pixel map(s) once if cosmetic correction is enabled
    BadPixelMap badMapR, badMapG, badMapB;
    const BadPixelMap* badMapRPtr = nullptr;
    const BadPixelMap* badMapGPtr = nullptr;
    const BadPixelMap* badMapBPtr = nullptr;
    if (cosmeticCorrection && darkR && (hotSigma > 0.0 || coldSigma > 0.0)) {
        QElapsedTimer bpmTimer;
        bpmTimer.start();
        badMapR = buildBadPixelMap(darkR, hotSigma, coldSigma);
        badMapRPtr = &badMapR;

        if (darkG == darkR) {
            badMapGPtr = badMapRPtr;
        } else if (darkG) {
            badMapG = buildBadPixelMap(darkG, hotSigma, coldSigma);
            badMapGPtr = &badMapG;
        }

        if (darkB == darkR) {
            badMapBPtr = badMapRPtr;
        } else if (darkB) {
            badMapB = buildBadPixelMap(darkB, hotSigma, coldSigma);
            badMapBPtr = &badMapB;
        }

        double totalPixels = static_cast<double>(darkR->width()) * static_cast<double>(darkR->height());
        double pct = (totalPixels > 0.0)
            ? (100.0 * static_cast<double>(badMapR.badIndices.size()) / totalPixels)
            : 0.0;
        Logger::info("Calibration", QString("Dark cosmetic correction map built in %1 ms: %2 hot, %3 cold pixels (%4% of frame, dark sigma=%5, thresholds=+%6/-%7 sigma, cfa=%8)")
                     .arg(bpmTimer.elapsed())
                     .arg(badMapR.hotCount)
                     .arg(badMapR.coldCount)
                     .arg(pct, 0, 'f', 4)
                     .arg(badMapR.residualSigma, 0, 'g', 4)
                     .arg(hotSigma, 0, 'f', 1)
                     .arg(coldSigma, 0, 'f', 1)
                     .arg(QString::fromStdString(cosmeticCfaMode)));
    }

    auto resolveCfaAware = [&](const ImageMetadata& meta) -> bool {
        if (cosmeticCfaMode == "true" || cosmeticCfaMode == "1") return true;
        if (cosmeticCfaMode == "false" || cosmeticCfaMode == "0") return false;
        return detectCfaFromMetadata(meta);
    };

    // 3. Resolve optional Flat frame and pre-calculate channel means once
    GrayscaleImagePtr flatR = nullptr, flatG = nullptr, flatB = nullptr;
    float flatMeanR = 0.0f, flatMeanG = 0.0f, flatMeanB = 0.0f;
    if (!flatName.empty() && workspace.contains(flatName)) {
        WorkspaceElement elem = workspace.getElement(flatName);
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            auto img = std::get<GrayscaleImagePtr>(elem);
            flatR = flatG = flatB = img;
        } else if (std::holds_alternative<RGBImagePtr>(elem)) {
            auto img = std::get<RGBImagePtr>(elem);
            flatR = img->r();
            flatG = img->g();
            flatB = img->b();
        }

        auto calcMean = [](GrayscaleImagePtr flatImg, const QString& channelLabel) -> float {
            if (!flatImg) return 1.0f;
            QElapsedTimer meanTimer;
            meanTimer.start();
            int w = flatImg->width();
            int h = flatImg->height();
            int numPixels = w * h;
            const float* flatData = flatImg->buffer()->data();
            double sum = 0.0;
            int count = 0;
            #pragma omp parallel for reduction(+:sum, count)
            for (int i = 0; i < numPixels; ++i) {
                float val = flatData[i];
                if (!std::isnan(val)) {
                    sum += val;
                    count++;
                }
            }
            float mean = (count > 0) ? static_cast<float>(sum / count) : 1.0f;
            mean = std::abs(mean) < 1e-6f ? 1.0f : mean;
            Logger::info("Calibration", QString("Calculated master flat %1 mean: %2 (took %3 ms)")
                         .arg(channelLabel).arg(mean).arg(meanTimer.elapsed()));
            return mean;
        };

        flatMeanR = calcMean(flatR, "Red");
        flatMeanG = calcMean(flatG, "Green");
        flatMeanB = calcMean(flatB, "Blue");
    }

    // 4. Perform Calibration based on input type
    if (std::holds_alternative<ImageBatchPtr>(inputElem)) {
        auto inputBatch = std::get<ImageBatchPtr>(inputElem);
        int count = inputBatch->count();

        std::vector<int> selectedIndices;
        selectedIndices.reserve(count);
        for (int i = 0; i < count; ++i) {
            if (inputBatch->isFrameSelected(i)) {
                selectedIndices.push_back(i);
            }
        }
        if (selectedIndices.empty()) {
            throw std::runtime_error("No selected frames in the batch to calibrate");
        }
        const int selectedCount = static_cast<int>(selectedIndices.size());
        Logger::info("Calibration", QString("Calibrating %1 of %2 frames...").arg(selectedCount).arg(count));
        
        std::string tempDir = (config.count("output_dir") && !config.at("output_dir").empty())
            ? TempDirectory::ensureDir(config.at("output_dir"))
            : TempDirectory::createTempDir("calibrated");
        if (tempDir.empty()) {
            throw std::runtime_error("Failed to create intermediate directory for calibration");
        }

        std::vector<std::string> names(selectedCount);
        std::vector<std::string> filepaths(selectedCount);
        
        // Dynamically estimate memory usage per frame
        int firstSelectedIdx = selectedIndices[0];
        ImageVariant firstFrame = inputBatch->getImage(firstSelectedIdx);
        int channels = std::holds_alternative<RGBImagePtr>(firstFrame) ? 3 : 1;
        int frameW = 0, frameH = 0;
        if (channels == 3) {
            auto rgb = std::get<RGBImagePtr>(firstFrame);
            frameW = rgb->width();
            frameH = rgb->height();
        } else {
            auto gray = std::get<GrayscaleImagePtr>(firstFrame);
            frameW = gray->width();
            frameH = gray->height();
        }
        inputBatch->clearCache(firstSelectedIdx); // Evict first frame immediately

        double memPerFrameBytes = 2.0 * channels * frameW * frameH * 4.0; // Input + Output
        double maxRamBytes = Preferences::instance().getMaxRamUsage() * 1024.0 * 1024.0 * 1024.0;
        int maxParallelFrames = static_cast<int>(maxRamBytes / memPerFrameBytes);
        if (maxParallelFrames < 1) maxParallelFrames = 1;
        int parallelFrames = std::min({maxParallelFrames, selectedCount, threads});

        Logger::info("Calibration", QString("Parallel frame calibration: using %1 threads based on RAM limit of %2 GB (requires %3 MB per frame)")
                     .arg(parallelFrames)
                     .arg(Preferences::instance().getMaxRamUsage())
                     .arg(static_cast<int>(memPerFrameBytes / (1024.0 * 1024.0))));

        std::atomic<int> completedFrames(0);
        std::mutex progressMutex;

        bool cancelled = false;
        #pragma omp parallel for num_threads(parallelFrames) schedule(dynamic) shared(cancelled)
        for (int outIdx = 0; outIdx < selectedCount; ++outIdx) {
            if (cancelled) continue;

            if (PreprocessingPipeline::isCancelled()) {
                cancelled = true;
                continue;
            }

            int i = selectedIndices[outIdx];
            QElapsedTimer frameTimer;
            frameTimer.start();
            
            ImageVariant frame = inputBatch->getImage(i);
            ImageVariant calibratedFrame;

            bool frameRGB = std::holds_alternative<RGBImagePtr>(frame);
            if (frameRGB) {
                auto rgb = std::get<RGBImagePtr>(frame);
                auto calR = calibrateChannel(rgb->r(), biasR, darkR, flatR, flatMeanR, badMapRPtr, false);
                auto calG = calibrateChannel(rgb->g(), biasG, darkG, flatG, flatMeanG, badMapGPtr, false);
                auto calB = calibrateChannel(rgb->b(), biasB, darkB, flatB, flatMeanB, badMapBPtr, false);
                auto calRgb = std::make_shared<RGBImage>(calR, calG, calB);
                calRgb->setMetadata(rgb->metadata());
                calibratedFrame = calRgb;
            } else {
                auto gray = std::get<GrayscaleImagePtr>(frame);
                bool cfaAware = resolveCfaAware(gray->metadata());
                auto calGray = calibrateChannel(gray, biasR, darkR, flatR, flatMeanR, badMapRPtr, cfaAware);
                calGray->setMetadata(gray->metadata());
                calibratedFrame = calGray;
            }

            // Generate intermediate filename: e.g. light_001_calibrated.fits
            std::string origPath = inputBatch->frameFilepath(i);
            std::string outFilename = TempDirectory::getIntermediateFileName(origPath, "_calibrated", i);
            std::string fullOutPath = tempDir + "/" + outFilename;

            FitsIO writer;
            if (!writer.writeImage(fullOutPath, calibratedFrame)) {
                Logger::error("Calibration", QString("Failed to write intermediate calibrated frame to %1").arg(QString::fromStdString(fullOutPath)));
            }

            names[outIdx] = inputBatch->frameName(i) + "_calibrated";
            filepaths[outIdx] = fullOutPath;

            // Evict frame from RAM to keep memory usage flat
            inputBatch->clearCache(i);

            int done = ++completedFrames;
            Logger::info("Calibration", QString("Frame %1/%2 (%3) calibrated and written to disk in %4 ms")
                         .arg(done).arg(selectedCount)
                         .arg(QString::fromStdString(inputBatch->frameName(i)))
                         .arg(frameTimer.elapsed()));

            if (progress) {
                std::lock_guard<std::mutex> lock(progressMutex);
                progress(static_cast<int>(100.0 * done / selectedCount));
            }
        }

        if (cancelled || PreprocessingPipeline::isCancelled()) {
            throw std::runtime_error("Preprocessing cancelled by user.");
        }

        // Return a disk-backed ImageBatch containing only the calibrated frames
        auto calibBatch = std::make_shared<ImageBatch>(
            selectedCount,
            [filepaths](int index) -> ImageVariant {
                FitsIO reader;
                return reader.readImage(filepaths[index]);
            },
            names,
            filepaths
        );

        for (int outIdx = 0; outIdx < selectedCount; ++outIdx) {
            calibBatch->setFrameSelected(outIdx, true);
            calibBatch->setFrameMetadata(outIdx, inputBatch->frameMetadata(selectedIndices[outIdx]));
        }

        bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
        if (progress) progress(100);
        workspace.registerElement(outputName, calibBatch, visible);
        Logger::success("Calibration", QString("Batch calibration of %1/%2 frames completed in %3 ms (avg %4 ms per frame)")
                        .arg(selectedCount).arg(count).arg(totalTimer.elapsed())
                        .arg(totalTimer.elapsed() / (selectedCount > 0 ? selectedCount : 1)));
    } else {
        // Single image calibration
        Logger::info("Calibration", "Calibrating single image...");
        bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
        bool isRGB = std::holds_alternative<RGBImagePtr>(inputElem);
        if (isRGB) {
            auto rgb = std::get<RGBImagePtr>(inputElem);
            auto calR = calibrateChannel(rgb->r(), biasR, darkR, flatR, flatMeanR, badMapRPtr, false, [progress](int p) { if (progress) progress(p / 3); });
            auto calG = calibrateChannel(rgb->g(), biasG, darkG, flatG, flatMeanG, badMapGPtr, false, [progress](int p) { if (progress) progress(33 + p / 3); });
            auto calB = calibrateChannel(rgb->b(), biasB, darkB, flatB, flatMeanB, badMapBPtr, false, [progress](int p) { if (progress) progress(66 + p / 3); });
            auto calRGB = std::make_shared<RGBImage>(calR, calG, calB);
            calRGB->setMetadata(rgb->metadata());
            workspace.registerElement(outputName, calRGB, visible);
        } else {
            auto gray = std::get<GrayscaleImagePtr>(inputElem);
            bool cfaAware = resolveCfaAware(gray->metadata());
            auto calGray = calibrateChannel(gray, biasR, darkR, flatR, flatMeanR, badMapRPtr, cfaAware, progress);
            calGray->setMetadata(gray->metadata());
            workspace.registerElement(outputName, calGray, visible);
        }
        Logger::success("Calibration", QString("Single image calibration completed in %1 ms").arg(totalTimer.elapsed()));
    }
    Logger::success("Calibration", QString("Finished calibration. Registered output: %1")
                    .arg(QString::fromStdString(outputName)));
}

} // namespace blastro
