/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "StackingAlgorithm.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "core/ImageBuffer.h"
#include "core/TempDirectory.h"
#include "core/MathUtils.h"
#include "io/FitsIO.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <limits>
#include <vector>
#include <omp.h>
#include "core/Logger.h"
#include <QElapsedTimer>
#include <QFileInfo>
#include "core/Preferences.h"
#include "PreprocessingPipeline.h"

namespace blastro {

static void copyPatchBuffer(const ImageBufferPtr& srcBuf, ImageBufferPtr& dstBuf, int xStart, int yStart, int patchW, int patchH) {
    const int srcW = srcBuf->width();
    const int srcH = srcBuf->height();
    const float* srcData = srcBuf->data();
    float* dstData = dstBuf->data();

    const int copyX0 = std::max(0, -xStart);
    const int copyX1 = std::min(patchW, srcW - xStart);
    const int copyCols = std::max(0, copyX1 - copyX0);

    if (copyCols == 0) return;

    #pragma omp parallel for schedule(static) if(patchH * copyCols > 16384)
    for (int y = 0; y < patchH; ++y) {
        const int sy = yStart + y;
        if (sy < 0 || sy >= srcH) continue;
        std::memcpy(dstData + static_cast<size_t>(y) * patchW + copyX0,
                    srcData + static_cast<size_t>(sy) * srcW + (xStart + copyX0),
                    static_cast<size_t>(copyCols) * sizeof(float));
    }
}

static ImageVariant cropImagePatch(const ImageVariant& image, int xStart, int yStart, int patchW, int patchH) {
    if (std::holds_alternative<GrayscaleImagePtr>(image)) {
        auto img = std::get<GrayscaleImagePtr>(image);
        auto patch = std::make_shared<GrayscaleImage>(patchW, patchH);
        auto dstBuf = patch->buffer();
        copyPatchBuffer(img->buffer(), dstBuf, xStart, yStart, patchW, patchH);
        return patch;
    } else {
        auto img = std::get<RGBImagePtr>(image);
        auto patchR = std::make_shared<GrayscaleImage>(patchW, patchH);
        auto patchG = std::make_shared<GrayscaleImage>(patchW, patchH);
        auto patchB = std::make_shared<GrayscaleImage>(patchW, patchH);
        auto dstR = patchR->buffer();
        auto dstG = patchG->buffer();
        auto dstB = patchB->buffer();
        copyPatchBuffer(img->r()->buffer(), dstR, xStart, yStart, patchW, patchH);
        copyPatchBuffer(img->g()->buffer(), dstG, xStart, yStart, patchW, patchH);
        copyPatchBuffer(img->b()->buffer(), dstB, xStart, yStart, patchW, patchH);
        return std::make_shared<RGBImage>(patchR, patchG, patchB);
    }
}

static ImageVariant loadPatch(ImageBatchPtr batch, int idx, int xStart, int yStart, int patchW, int patchH, FitsIO& fits, int planeIndex = 0) {
    std::string filepath = batch->frameFilepath(idx);
    if (!filepath.empty()) {
        std::string ext = QFileInfo(QString::fromStdString(filepath)).suffix().toLower().toStdString();
        if (fits.supportsExtension(ext)) {
            try {
                return fits.readImagePatch(filepath, xStart, yStart, patchW, patchH, planeIndex);
            } catch (const std::exception& e) {
                Logger::warning("Stacking", QString("Failed to read patch from disk for %1: %2. Falling back to in-memory crop.")
                                .arg(QString::fromStdString(filepath)).arg(e.what()));
            }
        }
    }
    ImageVariant fullImg = batch->getImage(idx);
    return cropImagePatch(fullImg, xStart, yStart, patchW, patchH);
}

static void pastePatchBuffer(const ImageBufferPtr& srcPatch, ImageBufferPtr& dstFull, int xStart, int yStart) {
    const int patchW = srcPatch->width();
    const int patchH = srcPatch->height();
    const int dstW = dstFull->width();
    const int dstH = dstFull->height();
    const float* srcData = srcPatch->data();
    float* dstData = dstFull->data();

    const int copyCols = std::min(patchW, dstW - xStart);
    const int copyRows = std::min(patchH, dstH - yStart);
    if (copyCols <= 0 || copyRows <= 0) return;

    #pragma omp parallel for schedule(static) if(copyRows * copyCols > 16384)
    for (int y = 0; y < copyRows; ++y) {
        std::memcpy(dstData + static_cast<size_t>(yStart + y) * dstW + xStart,
                    srcData + static_cast<size_t>(y) * patchW,
                    static_cast<size_t>(copyCols) * sizeof(float));
    }
}

static GrayscaleImagePtr stackChannels(const std::vector<GrayscaleImagePtr>& channels,
                                       const std::vector<GrayscaleImagePtr>& weightChannels,
                                       const std::vector<double>& frameWeights,
                                       const std::vector<double>& coeffA,
                                       const std::vector<double>& coeffB,
                                       const std::string& method,
                                       const std::string& rejection,
                                       double sigmaLow, double sigmaHigh,
                                       double quantileLow, double quantileHigh,
                                       std::function<void(int)> progressSub = nullptr,
                                       GrayscaleImagePtr* rejLowOut = nullptr,
                                       GrayscaleImagePtr* rejHighOut = nullptr) {
    if (channels.empty()) {
        throw std::runtime_error("No channels provided for stacking");
    }

    int numFrames = channels.size();
    int width = channels[0]->width();
    int height = channels[0]->height();
    int numPixels = width * height;

    auto outBuffer = std::make_shared<ImageBuffer>(width, height);
    float* outData = outBuffer->data();

    ImageBufferPtr rejLowBuffer, rejHighBuffer;
    float* rejLowData = nullptr;
    float* rejHighData = nullptr;
    const bool trackRejection = (rejLowOut != nullptr || rejHighOut != nullptr);
    if (trackRejection) {
        rejLowBuffer = std::make_shared<ImageBuffer>(width, height);
        rejHighBuffer = std::make_shared<ImageBuffer>(width, height);
        rejLowData = rejLowBuffer->data();
        rejHighData = rejHighBuffer->data();
    }

    std::vector<const float*> rawDataPointers(numFrames);
    std::vector<const float*> rawWeightPointers(numFrames);
    bool hasWeights = !weightChannels.empty();
    bool hasFrameWeights = (static_cast<int>(frameWeights.size()) == numFrames);
    
    for (int f = 0; f < numFrames; ++f) {
        rawDataPointers[f] = channels[f]->buffer()->data();
        if (hasWeights) {
            rawWeightPointers[f] = weightChannels[f]->buffer()->data();
        }
    }

    int progressStep = std::max(1, numPixels / 20);

    bool cancelled = false;
    #pragma omp parallel shared(cancelled)
    {
        std::vector<float> threadPixelValues(numFrames);
        std::vector<float> threadPixelWeights(numFrames);
        std::vector<float> threadActiveValues(numFrames);
        std::vector<float> threadActiveWeights(numFrames);
        std::vector<float> filteredValues;
        std::vector<float> filteredWeights;
        std::vector<float> winsorBuf;
        std::vector<std::pair<float, float>> threadPairs;
        filteredValues.reserve(numFrames);
        filteredWeights.reserve(numFrames);
        winsorBuf.reserve(numFrames);
        threadPairs.reserve(numFrames);

        #pragma omp for schedule(static)
        for (int p = 0; p < numPixels; ++p) {
            if (cancelled) continue;

            if (p % progressStep == 0) {
                if (PreprocessingPipeline::isCancelled()) {
                    cancelled = true;
                    continue;
                }
                if (progressSub) {
                    #pragma omp critical
                    {
                        progressSub(static_cast<int>(100.0 * p / numPixels));
                    }
                }
            }

            int n = 0;
            for (int f = 0; f < numFrames; ++f) {
                float val = rawDataPointers[f][p];
                float pixWeight = hasWeights ? rawWeightPointers[f][p] : 1.0f;
                if (!std::isnan(val) && pixWeight > 0.0f) {
                    float normalizedVal = hasWeights ? (val / pixWeight) : val;
                    float fWeight = hasFrameWeights ? static_cast<float>(frameWeights[f]) : 1.0f;
                    threadPixelValues[n] = static_cast<float>(normalizedVal * coeffA[f] + coeffB[f]);
                    threadPixelWeights[n] = pixWeight * fWeight;
                    n++;
                }
            }

            threadActiveValues.resize(n);
            threadActiveWeights.resize(n);
            for (int i = 0; i < n; ++i) {
                threadActiveValues[i] = threadPixelValues[i];
                threadActiveWeights[i] = threadPixelWeights[i];
            }

            int rejectedLow = 0;
            int rejectedHigh = 0;

            if (rejection == "quantile" && n > 1) {
                threadPairs.resize(n);
                for (int i = 0; i < n; ++i) {
                    threadPairs[i] = { threadActiveValues[i], threadActiveWeights[i] };
                }
                std::sort(threadPairs.begin(), threadPairs.end(),
                          [](const std::pair<float, float>& a, const std::pair<float, float>& b) {
                              return a.first < b.first;
                          });
                int rejectLow = static_cast<int>(n * quantileLow);
                int rejectHigh = static_cast<int>(n * quantileHigh);
                if (rejectLow + rejectHigh >= n) {
                    int mid = n / 2;
                    rejectedLow = mid;
                    rejectedHigh = n - 1 - mid;
                    threadActiveValues.assign(1, threadPairs[mid].first);
                    threadActiveWeights.assign(1, threadPairs[mid].second);
                } else {
                    rejectedLow = rejectLow;
                    rejectedHigh = rejectHigh;
                    int keepCount = n - rejectLow - rejectHigh;
                    threadActiveValues.resize(keepCount);
                    threadActiveWeights.resize(keepCount);
                    for (int i = 0; i < keepCount; ++i) {
                        threadActiveValues[i] = threadPairs[rejectLow + i].first;
                        threadActiveWeights[i] = threadPairs[rejectLow + i].second;
                    }
                }
            } else if ((rejection == "sigma" || rejection == "winsorized_sigma") && n > 2) {
                for (int iter = 0; iter < 2; ++iter) {
                    int currSize = static_cast<int>(threadActiveValues.size());
                    if (currSize <= 2) break;

                    double center = 0.0;
                    double stddev = 0.0;

                    if (rejection == "sigma") {
                        double sum = 0.0;
                        for (float val : threadActiveValues) sum += val;
                        center = sum / currSize;

                        double sumSqDiff = 0.0;
                        for (float val : threadActiveValues) {
                            double diff = val - center;
                            sumSqDiff += diff * diff;
                        }
                        stddev = std::sqrt(sumSqDiff / (currSize - 1));
                        if (stddev < 1e-8) break;
                    } else {
                        // Huber 1.5-sigma iterative Winsorization for robust center & scale,
                        // followed by outlier rejection on the original active samples.
                        winsorBuf.assign(threadActiveValues.begin(), threadActiveValues.end());
                        auto computeMedian = [](std::vector<float>& buf) -> double {
                            size_t sz = buf.size();
                            size_t mid = sz / 2;
                            std::nth_element(buf.begin(), buf.begin() + mid, buf.end());
                            double m = buf[mid];
                            if (sz % 2 == 0) {
                                float maxLo = *std::max_element(buf.begin(), buf.begin() + mid);
                                m = 0.5 * (m + maxLo);
                            }
                            return m;
                        };
                        auto computeStddev = [](const std::vector<float>& buf) -> double {
                            size_t sz = buf.size();
                            double s = 0.0;
                            for (float v : buf) s += v;
                            double mean = s / static_cast<double>(sz);
                            double sq = 0.0;
                            for (float v : buf) {
                                double d = v - mean;
                                sq += d * d;
                            }
                            return std::sqrt(sq / static_cast<double>(sz - 1));
                        };

                        center = computeMedian(winsorBuf);
                        stddev = computeStddev(winsorBuf);
                        if (stddev < 1e-8) break;

                        for (int wIter = 0; wIter < 5; ++wIter) {
                            double wLow = center - 1.5 * stddev;
                            double wHigh = center + 1.5 * stddev;
                            for (float& v : winsorBuf) {
                                if (v < wLow) v = static_cast<float>(wLow);
                                else if (v > wHigh) v = static_cast<float>(wHigh);
                            }
                            double newCenter = computeMedian(winsorBuf);
                            double newStddev = 1.134 * computeStddev(winsorBuf);
                            bool converged = (std::abs(newStddev - stddev) <= 1e-3 * std::max(stddev, 1e-8));
                            center = newCenter;
                            stddev = newStddev;
                            if (converged || stddev < 1e-8) break;
                        }
                    }

                    double effSigma = std::max(stddev, 1e-7);
                    double lowBound = center - sigmaLow * effSigma;
                    double highBound = center + sigmaHigh * effSigma;

                    filteredValues.clear();
                    filteredWeights.clear();
                    int iterRejLow = 0;
                    int iterRejHigh = 0;
                    for (size_t i = 0; i < threadActiveValues.size(); ++i) {
                        float val = threadActiveValues[i];
                        if (val < lowBound) {
                            iterRejLow++;
                        } else if (val > highBound) {
                            iterRejHigh++;
                        } else {
                            filteredValues.push_back(val);
                            filteredWeights.push_back(threadActiveWeights[i]);
                        }
                    }
                    if (filteredValues.empty() || filteredValues.size() == threadActiveValues.size()) {
                        break;
                    }
                    rejectedLow += iterRejLow;
                    rejectedHigh += iterRejHigh;
                    threadActiveValues.swap(filteredValues);
                    threadActiveWeights.swap(filteredWeights);
                }
            }

            if (trackRejection) {
                float invN = (n > 0) ? (1.0f / static_cast<float>(n)) : 0.0f;
                rejLowData[p] = static_cast<float>(rejectedLow) * invN;
                rejHighData[p] = static_cast<float>(rejectedHigh) * invN;
            }

            int m = threadActiveValues.size();
            if (m == 0) {
                outData[p] = std::numeric_limits<float>::quiet_NaN();
                continue;
            }

            if (method == "average") {
                if (hasWeights || hasFrameWeights) {
                    double sumData = 0.0;
                    double sumWeight = 0.0;
                    for (size_t i = 0; i < threadActiveValues.size(); ++i) {
                        sumData += threadActiveValues[i] * threadActiveWeights[i];
                        sumWeight += threadActiveWeights[i];
                    }
                    outData[p] = static_cast<float>(sumWeight > 0.0 ? sumData / sumWeight : std::numeric_limits<float>::quiet_NaN());
                } else {
                    double sum = 0.0;
                    for (float val : threadActiveValues) sum += val;
                    outData[p] = static_cast<float>(sum / m);
                }
            } else if (method == "median") {
                std::sort(threadActiveValues.begin(), threadActiveValues.end());
                if (m % 2 == 1) {
                    outData[p] = threadActiveValues[m / 2];
                } else {
                    outData[p] = (threadActiveValues[m / 2 - 1] + threadActiveValues[m / 2]) * 0.5f;
                }
            } else if (method == "max") {
                outData[p] = *std::max_element(threadActiveValues.begin(), threadActiveValues.end());
            } else if (method == "min") {
                outData[p] = *std::min_element(threadActiveValues.begin(), threadActiveValues.end());
            } else {
                outData[p] = threadActiveValues[0];
            }
        }
    }

    if (cancelled || PreprocessingPipeline::isCancelled()) {
        throw std::runtime_error("Preprocessing cancelled by user.");
    }

    if (rejLowOut) *rejLowOut = std::make_shared<GrayscaleImage>(rejLowBuffer);
    if (rejHighOut) *rejHighOut = std::make_shared<GrayscaleImage>(rejHighBuffer);

    return std::make_shared<GrayscaleImage>(outBuffer);
}

int StackingAlgorithm::selectReferenceFrame(const ImageBatchPtr& batch, const std::vector<int>& selectedIndices) {
    if (!batch || selectedIndices.empty()) return 0;

    // 1. Prefer the selected frame with the highest star SNR (tie-break: lower skyBackground, then lower FWHM)
    int bestSnrIdx = -1;
    double bestSnr = 0.0;
    double bestBg = std::numeric_limits<double>::max();
    double bestFwhm = std::numeric_limits<double>::max();

    for (int idx : selectedIndices) {
        FrameMetadata fm = batch->frameMetadata(idx);
        if (fm.snr > 0.0) {
            bool better = false;
            if (bestSnrIdx < 0 || fm.snr > bestSnr + 1e-6) {
                better = true;
            } else if (std::abs(fm.snr - bestSnr) <= 1e-6) {
                double bg = (fm.skyBackground > 0.0) ? fm.skyBackground : std::numeric_limits<double>::max();
                double fwhm = (fm.fwhm > 0.0) ? fm.fwhm : std::numeric_limits<double>::max();
                if (bg < bestBg - 1e-9 || (std::abs(bg - bestBg) <= 1e-9 && fwhm < bestFwhm)) {
                    better = true;
                }
            }
            if (better) {
                bestSnrIdx = idx;
                bestSnr = fm.snr;
                bestBg = (fm.skyBackground > 0.0) ? fm.skyBackground : std::numeric_limits<double>::max();
                bestFwhm = (fm.fwhm > 0.0) ? fm.fwhm : std::numeric_limits<double>::max();
            }
        }
    }
    if (bestSnrIdx >= 0) {
        return bestSnrIdx;
    }

    // 2. Fallback: exact zero-offset registered reference frame
    for (int idx : selectedIndices) {
        FrameMetadata fm = batch->frameMetadata(idx);
        if (fm.registered && std::abs(fm.dx) < 1e-5 && std::abs(fm.dy) < 1e-5 && std::abs(fm.theta) < 1e-5) {
            return idx;
        }
    }

    // 3. Fallback: lowest positive sky background
    int lowestBgIdx = -1;
    double minBg = std::numeric_limits<double>::max();
    for (int idx : selectedIndices) {
        FrameMetadata fm = batch->frameMetadata(idx);
        if (fm.skyBackground > 0.0 && fm.skyBackground < minBg) {
            minBg = fm.skyBackground;
            lowestBgIdx = idx;
        }
    }
    if (lowestBgIdx >= 0) {
        return lowestBgIdx;
    }

    return selectedIndices[0];
}

std::vector<double> StackingAlgorithm::computeFrameWeights(const ImageBatchPtr& batch,
                                                           const std::vector<int>& selectedIndices,
                                                           const std::string& weighting,
                                                           bool isRGB) {
    const int n = static_cast<int>(selectedIndices.size());
    std::vector<double> weights(n, 1.0);
    if (!batch || n <= 1 || weighting.empty() || weighting == "none") {
        return weights;
    }

    auto medianPositive = [](const std::vector<double>& vals) -> double {
        std::vector<float> pos;
        pos.reserve(vals.size());
        for (double v : vals) {
            if (std::isfinite(v) && v > 0.0) pos.push_back(static_cast<float>(v));
        }
        return pos.empty() ? 0.0 : MathUtils::computeMedian(pos);
    };

    std::vector<double> snrs(n, 0.0);
    std::vector<double> fwhms(n, 0.0);
    std::vector<double> noises(n, 0.0);
    bool hasSnr = false;
    bool hasFwhm = false;

    for (int i = 0; i < n; ++i) {
        FrameMetadata fm = batch->frameMetadata(selectedIndices[i]);
        if (fm.snr > 0.0) { snrs[i] = fm.snr; hasSnr = true; }
        if (fm.fwhm > 0.0) { fwhms[i] = fm.fwhm; hasFwhm = true; }
    }

    bool needNoise = (weighting == "noise" || weighting == "psf_signal" ||
                      (weighting == "snr" && !hasSnr) ||
                      (weighting == "fwhm" && !hasFwhm));

    if (needNoise) {
        #pragma omp parallel for schedule(dynamic)
        for (int i = 0; i < n; ++i) {
            int idx = selectedIndices[i];
            ImageVariant frame = batch->getImage(idx);
            double med = 0.0, sn = 0.0;
            if (isRGB && std::holds_alternative<RGBImagePtr>(frame)) {
                auto rgb = std::get<RGBImagePtr>(frame);
                double medR = 0.0, snR = 0.0, medG = 0.0, snG = 0.0, medB = 0.0, snB = 0.0;
                int npix = rgb->width() * rgb->height();
                MathUtils::estimateImageStats(rgb->r()->buffer()->data(), npix, medR, snR, 2000);
                MathUtils::estimateImageStats(rgb->g()->buffer()->data(), npix, medG, snG, 2000);
                MathUtils::estimateImageStats(rgb->b()->buffer()->data(), npix, medB, snB, 2000);
                sn = (snR + snG + snB) / 3.0;
            } else if (std::holds_alternative<GrayscaleImagePtr>(frame)) {
                auto gray = std::get<GrayscaleImagePtr>(frame);
                MathUtils::estimateImageStats(gray->buffer()->data(), gray->width() * gray->height(), med, sn, 2000);
            }
            noises[i] = sn;
            batch->clearCache(idx);
        }
    }

    std::string effectiveMode = weighting;
    if (weighting == "snr" && !hasSnr) {
        Logger::info("Stacking", "Frame SNR metadata unavailable; falling back to inverse-variance noise weighting.");
        effectiveMode = "noise";
    } else if (weighting == "fwhm" && !hasFwhm) {
        Logger::info("Stacking", "Frame FWHM metadata unavailable; falling back to inverse-variance noise weighting.");
        effectiveMode = "noise";
    }

    const double medSnr = medianPositive(snrs);
    const double medFwhm = medianPositive(fwhms);
    const double medNoise = medianPositive(noises);

    for (int i = 0; i < n; ++i) {
        double w = 1.0;
        if (effectiveMode == "noise") {
            if (noises[i] > 1e-6 && medNoise > 1e-6) {
                double ratio = medNoise / noises[i];
                w = ratio * ratio;
            }
        } else if (effectiveMode == "snr") {
            if (snrs[i] > 0.0 && medSnr > 0.0) {
                double ratio = snrs[i] / medSnr;
                w = ratio * ratio;
            }
        } else if (effectiveMode == "fwhm") {
            if (fwhms[i] > 0.0 && medFwhm > 0.0) {
                double ratio = medFwhm / fwhms[i];
                w = ratio * ratio;
            }
        } else if (effectiveMode == "psf_signal") {
            double snrTerm = (snrs[i] > 0.0 && medSnr > 0.0) ? (snrs[i] / medSnr) : 1.0;
            double fwhmTerm = (fwhms[i] > 0.0 && medFwhm > 0.0) ? (medFwhm / fwhms[i]) : 1.0;
            double noiseTerm = (noises[i] > 1e-6 && medNoise > 1e-6) ? (medNoise / noises[i]) : 1.0;
            w = snrTerm * fwhmTerm * fwhmTerm * noiseTerm * noiseTerm;
        }
        weights[i] = std::clamp(w, 0.05, 20.0);
    }

    double sumW = 0.0;
    for (double w : weights) sumW += w;
    if (sumW > 0.0) {
        double scale = static_cast<double>(n) / sumW;
        for (double& w : weights) w *= scale;
    }

    double minW = *std::min_element(weights.begin(), weights.end());
    double maxW = *std::max_element(weights.begin(), weights.end());
    Logger::info("Stacking", QString("Subframe quality weighting (%1): %2 frames, weight range [%3, %4]")
                 .arg(QString::fromStdString(effectiveMode))
                 .arg(n).arg(minW, 0, 'f', 3).arg(maxW, 0, 'f', 3));

    return weights;
}

static ImageMetadata coalesceMetadata(ImageBatchPtr batch, const std::vector<int>& selectedIndices) {
    ImageMetadata outMeta;
    if (selectedIndices.empty()) return outMeta;

    int refIdx = StackingAlgorithm::selectReferenceFrame(batch, selectedIndices);

    FrameMetadata refFM = batch->frameMetadata(refIdx);
    outMeta = refFM.baseMetadata;

    // Lazy-loaded disk batches often leave FrameMetadata::baseMetadata mostly empty
    // (or containing only internal markers like DRIZZLED) while the full FITS headers
    // live in the underlying frame image on disk. Pull metadata from the reference frame
    // image so optical/sky/filter headers survive stacking.
    {
        ImageVariant refImg = batch->getImage(refIdx);
        ImageMetadata imgMeta;
        if (std::holds_alternative<RGBImagePtr>(refImg)) {
            imgMeta = std::get<RGBImagePtr>(refImg)->metadata();
        } else {
            imgMeta = std::get<GrayscaleImagePtr>(refImg)->metadata();
        }
        batch->clearCache(refIdx);
        if (!imgMeta.fitsKeywords.empty() || imgMeta.exposureTime > 0.0 || !imgMeta.filter.empty()) {
            // Preserve any explicitly populated fields in refFM.baseMetadata on top of imgMeta
            for (const auto& kv : outMeta.fitsKeywords) {
                imgMeta.fitsKeywords[kv.first] = kv.second;
            }
            if (outMeta.exposureTime > 0.0) imgMeta.exposureTime = outMeta.exposureTime;
            if (!outMeta.filter.empty()) imgMeta.filter = outMeta.filter;
            outMeta = std::move(imgMeta);
        }
    }

    double totalExp = 0.0;
    for (int idx : selectedIndices) {
        totalExp += batch->frameMetadata(idx).baseMetadata.exposureTime;
    }
    if (totalExp <= 0.0 && outMeta.exposureTime > 0.0) {
        totalExp = outMeta.exposureTime * static_cast<double>(selectedIndices.size());
    }
    outMeta.exposureTime = totalExp;
    if (totalExp > 0.0) {
        outMeta.fitsKeywords["EXPTIME"] = std::to_string(totalExp);
    }
    outMeta.fitsKeywords["STACKCNT"] = std::to_string(selectedIndices.size());

    return outMeta;
}

void StackingAlgorithm::execute(WorkspaceRegistry& workspace, 
                                 const std::map<std::string, std::string>& config, 
                                 ProgressCallback progress) {
    std::string inputName = config.at("input_name");
    std::string outputName = config.at("output_name");
    std::string method = config.at("method");
    std::string rejection = config.at("rejection");

    double sigmaLow = std::stod(config.at("sigma_low"));
    double sigmaHigh = std::stod(config.at("sigma_high"));
    double quantileLow = std::stod(config.at("quantile_low"));
    double quantileHigh = std::stod(config.at("quantile_high"));

    std::string mode = config.count("stacking_mode") ? config.at("stacking_mode") : "chunked";
    int patchSize = config.count("patch_size") ? std::stoi(config.at("patch_size")) : 1024;

    std::string normalization = "none";
    if (config.count("normalization") && !config.at("normalization").empty()) {
        normalization = config.at("normalization");
    } else if (config.count("scale_additive") || config.count("scale_multiplicative")) {
        // Legacy boolean fallback for older presets/scripts
        bool useAdditive = config.count("scale_additive") ? (config.at("scale_additive") == "true") : false;
        bool useMultiplicative = config.count("scale_multiplicative") ? (config.at("scale_multiplicative") == "true") : false;
        if (useAdditive && useMultiplicative) normalization = "additive_scaling";
        else if (useAdditive) normalization = "additive";
        else if (useMultiplicative) normalization = "multiplicative";
        else normalization = "none";
    }
    std::string weighting = config.count("weighting") ? config.at("weighting")
                          : (config.count("weight_method") ? config.at("weight_method") : "none");
    bool outputRejectionMaps = config.count("output_rejection_maps") ? (config.at("output_rejection_maps") == "true") : false;

    int threads = config.count("threads") ? std::stoi(config.at("threads")) : -1;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    Logger::header("Stacking", QString("Starting execution. Input batch: %1, output master: %2, method: %3, rejection: %4, weighting: %5, rejMaps: %6, mode: %7, normalization: %8, threads: %9")
                   .arg(QString::fromStdString(inputName))
                   .arg(QString::fromStdString(outputName))
                   .arg(QString::fromStdString(method))
                   .arg(QString::fromStdString(rejection))
                   .arg(QString::fromStdString(weighting))
                   .arg(outputRejectionMaps)
                   .arg(QString::fromStdString(mode))
                   .arg(QString::fromStdString(normalization)).arg(threads));

    QElapsedTimer totalTimer;
    totalTimer.start();

    WorkspaceElement inputElem = workspace.getElement(inputName);
    if (!std::holds_alternative<ImageBatchPtr>(inputElem)) {
        throw std::runtime_error("Input workspace element is not an image batch");
    }
    ImageBatchPtr batch = std::get<ImageBatchPtr>(inputElem);

    std::vector<int> selectedIndices;
    for (int i = 0; i < batch->count(); ++i) {
        if (batch->isFrameSelected(i)) {
            selectedIndices.push_back(i);
        }
    }
    if (selectedIndices.empty()) {
        throw std::runtime_error("No selected frames in the batch to stack");
    }

    int numSelected = selectedIndices.size();

    Logger::info("Stacking", QString("Total frames in batch: %1, selected frames for stacking: %2")
                 .arg(batch->count()).arg(numSelected));

    ImageVariant firstFrame = batch->getImage(selectedIndices[0]);
    bool isRGB = std::holds_alternative<RGBImagePtr>(firstFrame);
    
    int width = 0;
    int height = 0;
    if (isRGB) {
        auto rgb = std::get<RGBImagePtr>(firstFrame);
        width = rgb->width();
        height = rgb->height();
    } else {
        auto gray = std::get<GrayscaleImagePtr>(firstFrame);
        width = gray->width();
        height = gray->height();
    }

    ImageMetadata coalesced = coalesceMetadata(batch, selectedIndices);
    bool isDrizzled = coalesced.fitsKeywords.count("DRIZZLED") > 0;
    if (!isDrizzled) {
        if (isRGB) {
            isDrizzled = std::get<RGBImagePtr>(firstFrame)->metadata().fitsKeywords.count("DRIZZLED") > 0;
        } else {
            isDrizzled = std::get<GrayscaleImagePtr>(firstFrame)->metadata().fitsKeywords.count("DRIZZLED") > 0;
        }
    }
    // Stacked output master contains only final image planes (1 for Gray, 3 for RGB), not weight planes.
    coalesced.fitsKeywords.erase("DRIZZLED");
    batch->clearCache(selectedIndices[0]);

    // -----------------------------------------------------------------------
    // Precompute scale and offset coefficients for Stacking Normalization
    // -----------------------------------------------------------------------
    int refIdx = StackingAlgorithm::selectReferenceFrame(batch, selectedIndices);

    std::vector<double> coeffAR(numSelected, 1.0), coeffBR(numSelected, 0.0);
    std::vector<double> coeffAG(numSelected, 1.0), coeffBG(numSelected, 0.0);
    std::vector<double> coeffAB(numSelected, 1.0), coeffBB(numSelected, 0.0);

    if (normalization != "none") {
        Logger::info("Stacking", QString("Using frame %1 as the normalization reference (%2).")
                     .arg(refIdx).arg(QString::fromStdString(normalization)));

        auto computeNormCoeffs = [&](double refMed, double refSn, double med, double sn, double& outA, double& outB) {
            if (normalization == "additive") {
                outA = 1.0;
                outB = refMed - med;
            } else if (normalization == "additive_scaling") {
                double scale = (sn > 1e-9) ? (refSn / sn) : 1.0;
                outA = scale;
                outB = refMed - med * scale;
            } else if (normalization == "multiplicative") {
                double scale = (std::abs(med) > 1e-9) ? (refMed / med) : 1.0;
                outA = scale;
                outB = 0.0;
            } else {
                outA = 1.0;
                outB = 0.0;
            }
        };

        double refMedR = 0.0, refSnR = 1.0;
        double refMedG = 0.0, refSnG = 1.0;
        double refMedB = 0.0, refSnB = 1.0;

        {
            ImageVariant refFrame = batch->getImage(refIdx);
            if (isRGB) {
                auto rgb = std::get<RGBImagePtr>(refFrame);
                MathUtils::estimateImageStats(rgb->r()->buffer()->data(), rgb->width() * rgb->height(), refMedR, refSnR, 2000);
                MathUtils::estimateImageStats(rgb->g()->buffer()->data(), rgb->width() * rgb->height(), refMedG, refSnG, 2000);
                MathUtils::estimateImageStats(rgb->b()->buffer()->data(), rgb->width() * rgb->height(), refMedB, refSnB, 2000);
            } else {
                auto gray = std::get<GrayscaleImagePtr>(refFrame);
                MathUtils::estimateImageStats(gray->buffer()->data(), gray->width() * gray->height(), refMedG, refSnG, 2000);
            }
            batch->clearCache(refIdx);
        }

        #pragma omp parallel for schedule(dynamic)
        for (int i = 0; i < numSelected; ++i) {
            int idx = selectedIndices[i];
            ImageVariant frame = batch->getImage(idx);
            
            double medR = 0.0, snR = 1.0;
            double medG = 0.0, snG = 1.0;
            double medB = 0.0, snB = 1.0;

            if (isRGB) {
                auto rgb = std::get<RGBImagePtr>(frame);
                MathUtils::estimateImageStats(rgb->r()->buffer()->data(), rgb->width() * rgb->height(), medR, snR, 2000);
                MathUtils::estimateImageStats(rgb->g()->buffer()->data(), rgb->width() * rgb->height(), medG, snG, 2000);
                MathUtils::estimateImageStats(rgb->b()->buffer()->data(), rgb->width() * rgb->height(), medB, snB, 2000);

                computeNormCoeffs(refMedR, refSnR, medR, snR, coeffAR[i], coeffBR[i]);
                computeNormCoeffs(refMedG, refSnG, medG, snG, coeffAG[i], coeffBG[i]);
                computeNormCoeffs(refMedB, refSnB, medB, snB, coeffAB[i], coeffBB[i]);
            } else {
                auto gray = std::get<GrayscaleImagePtr>(frame);
                MathUtils::estimateImageStats(gray->buffer()->data(), gray->width() * gray->height(), medG, snG, 2000);

                computeNormCoeffs(refMedG, refSnG, medG, snG, coeffAG[i], coeffBG[i]);
            }
            batch->clearCache(idx);
        }
    }

    // -----------------------------------------------------------------------
    // Subframe Quality Weighting
    // -----------------------------------------------------------------------
    std::vector<double> frameWeights;
    if (weighting != "none" && !weighting.empty()) {
        frameWeights = computeFrameWeights(batch, selectedIndices, weighting, isRGB);
    }

    if (mode == "chunked") {
        std::string tempDir = TempDirectory::createTempDir("stacking");
        if (tempDir.empty()) {
            throw std::runtime_error("Failed to create temporary directory for stacking");
        }
        std::string tempOutPath = tempDir + "/" + outputName + ".fits";

        Logger::info("Stacking", QString("Running in 2D Chunked mode with patch size: %1").arg(patchSize));

        FitsIO fits;
        if (isRGB) {
            auto blankR = std::make_shared<GrayscaleImage>(width, height);
            auto blankG = std::make_shared<GrayscaleImage>(width, height);
            auto blankB = std::make_shared<GrayscaleImage>(width, height);
            auto blankRGB = std::make_shared<RGBImage>(blankR, blankG, blankB);
            blankRGB->setMetadata(coalesced);
            if (!fits.writeImage(tempOutPath, blankRGB)) {
                throw std::runtime_error("Failed to initialize blank RGB FITS file at " + tempOutPath);
            }
        } else {
            auto blankGray = std::make_shared<GrayscaleImage>(width, height);
            blankGray->setMetadata(coalesced);
            if (!fits.writeImage(tempOutPath, blankGray)) {
                throw std::runtime_error("Failed to initialize blank Grayscale FITS file at " + tempOutPath);
            }
        }

        int numXPatches = (width + patchSize - 1) / patchSize;
        int numYPatches = (height + patchSize - 1) / patchSize;
        int totalPatches = numXPatches * numYPatches;
        int patchCount = 0;

        std::vector<FitsIO> threadFitsArray(omp_get_max_threads());

        // Optional full-frame rejection map accumulators (chunked mode)
        GrayscaleImagePtr rejLowGrayFull, rejHighGrayFull;
        RGBImagePtr rejLowRgbFull, rejHighRgbFull;
        if (outputRejectionMaps) {
            if (isRGB) {
                rejLowRgbFull = std::make_shared<RGBImage>(
                    std::make_shared<GrayscaleImage>(width, height),
                    std::make_shared<GrayscaleImage>(width, height),
                    std::make_shared<GrayscaleImage>(width, height));
                rejHighRgbFull = std::make_shared<RGBImage>(
                    std::make_shared<GrayscaleImage>(width, height),
                    std::make_shared<GrayscaleImage>(width, height),
                    std::make_shared<GrayscaleImage>(width, height));
            } else {
                rejLowGrayFull = std::make_shared<GrayscaleImage>(width, height);
                rejHighGrayFull = std::make_shared<GrayscaleImage>(width, height);
            }
        }

        for (int py = 0; py < numYPatches; ++py) {
            int yStart = py * patchSize;
            int patchH = std::min(patchSize, height - yStart);

            for (int px = 0; px < numXPatches; ++px) {
                if (PreprocessingPipeline::isCancelled()) {
                    throw std::runtime_error("Preprocessing cancelled by user.");
                }

                int xStart = px * patchSize;
                int patchW = std::min(patchSize, width - xStart);

                if (progress) {
                    progress(static_cast<int>(100.0 * patchCount / totalPatches));
                }

                if (isRGB) {
                    std::vector<GrayscaleImagePtr> rPatches(numSelected);
                    std::vector<GrayscaleImagePtr> gPatches(numSelected);
                    std::vector<GrayscaleImagePtr> bPatches(numSelected);
                    
                    std::vector<GrayscaleImagePtr> rWeightPatches;
                    std::vector<GrayscaleImagePtr> gWeightPatches;
                    std::vector<GrayscaleImagePtr> bWeightPatches;
                    if (isDrizzled) {
                        rWeightPatches.resize(numSelected);
                        gWeightPatches.resize(numSelected);
                        bWeightPatches.resize(numSelected);
                    }

                    std::string errorMsg;
                    #pragma omp parallel
                    {
                        FitsIO& threadFits = threadFitsArray[omp_get_thread_num()];
                        #pragma omp for schedule(dynamic)
                        for (int i = 0; i < numSelected; ++i) {
                            if (!errorMsg.empty()) continue;
                            try {
                                int idx = selectedIndices[i];
                                
                                if (isDrizzled) {
                                    // Load 6 planes
                                    auto rData = std::get<GrayscaleImagePtr>(loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 0));
                                    auto rWeight = std::get<GrayscaleImagePtr>(loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 1));
                                    auto gData = std::get<GrayscaleImagePtr>(loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 2));
                                    auto gWeight = std::get<GrayscaleImagePtr>(loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 3));
                                    auto bData = std::get<GrayscaleImagePtr>(loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 4));
                                    auto bWeight = std::get<GrayscaleImagePtr>(loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 5));
                                    
                                    rPatches[i] = rData;
                                    rWeightPatches[i] = rWeight;
                                    gPatches[i] = gData;
                                    gWeightPatches[i] = gWeight;
                                    bPatches[i] = bData;
                                    bWeightPatches[i] = bWeight;
                                } else {
                                    ImageVariant patchVar = loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 0);
                                    if (!std::holds_alternative<RGBImagePtr>(patchVar)) {
                                        throw std::runtime_error("Expected RGB patch from frame");
                                    }
                                    auto rgbPatch = std::get<RGBImagePtr>(patchVar);
                                    rPatches[i] = rgbPatch->r();
                                    gPatches[i] = rgbPatch->g();
                                    bPatches[i] = rgbPatch->b();
                                }
                            } catch (const std::exception& e) {
                                #pragma omp critical
                                {
                                    if (errorMsg.empty()) {
                                        errorMsg = e.what();
                                    }
                                }
                            }
                        }
                    }

                    if (!errorMsg.empty()) {
                        throw std::runtime_error(errorMsg);
                    }

                    GrayscaleImagePtr rejLowR, rejHighR, rejLowG, rejHighG, rejLowB, rejHighB;
                    auto stackedR = stackChannels(rPatches, rWeightPatches, frameWeights, coeffAR, coeffBR, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh, nullptr,
                                                  outputRejectionMaps ? &rejLowR : nullptr, outputRejectionMaps ? &rejHighR : nullptr);
                    auto stackedG = stackChannels(gPatches, gWeightPatches, frameWeights, coeffAG, coeffBG, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh, nullptr,
                                                  outputRejectionMaps ? &rejLowG : nullptr, outputRejectionMaps ? &rejHighG : nullptr);
                    auto stackedB = stackChannels(bPatches, bWeightPatches, frameWeights, coeffAB, coeffBB, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh, nullptr,
                                                  outputRejectionMaps ? &rejLowB : nullptr, outputRejectionMaps ? &rejHighB : nullptr);

                    if (outputRejectionMaps) {
                        auto rLoBuf = rejLowRgbFull->r()->buffer();
                        auto gLoBuf = rejLowRgbFull->g()->buffer();
                        auto bLoBuf = rejLowRgbFull->b()->buffer();
                        auto rHiBuf = rejHighRgbFull->r()->buffer();
                        auto gHiBuf = rejHighRgbFull->g()->buffer();
                        auto bHiBuf = rejHighRgbFull->b()->buffer();
                        pastePatchBuffer(rejLowR->buffer(), rLoBuf, xStart, yStart);
                        pastePatchBuffer(rejLowG->buffer(), gLoBuf, xStart, yStart);
                        pastePatchBuffer(rejLowB->buffer(), bLoBuf, xStart, yStart);
                        pastePatchBuffer(rejHighR->buffer(), rHiBuf, xStart, yStart);
                        pastePatchBuffer(rejHighG->buffer(), gHiBuf, xStart, yStart);
                        pastePatchBuffer(rejHighB->buffer(), bHiBuf, xStart, yStart);
                    }

                    auto stackedRGBPatch = std::make_shared<RGBImage>(stackedR, stackedG, stackedB);
                    if (!fits.writeImagePatch(tempOutPath, stackedRGBPatch, xStart, yStart)) {
                        throw std::runtime_error("Failed to write stacked patch to " + tempOutPath);
                    }
                } else {
                    std::vector<GrayscaleImagePtr> patches(numSelected);
                    std::vector<GrayscaleImagePtr> weightPatches;
                    if (isDrizzled) {
                        weightPatches.resize(numSelected);
                    }

                    std::string errorMsg;
                    #pragma omp parallel
                    {
                        FitsIO& threadFits = threadFitsArray[omp_get_thread_num()];
                        #pragma omp for schedule(dynamic)
                        for (int i = 0; i < numSelected; ++i) {
                            if (!errorMsg.empty()) continue;
                            try {
                                int idx = selectedIndices[i];
                                ImageVariant patchVar = loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 0);
                                if (!std::holds_alternative<GrayscaleImagePtr>(patchVar)) {
                                    throw std::runtime_error("Expected Grayscale patch from frame");
                                }
                                patches[i] = std::get<GrayscaleImagePtr>(patchVar);
                                
                                if (isDrizzled) {
                                    ImageVariant weightVar = loadPatch(batch, idx, xStart, yStart, patchW, patchH, threadFits, 1);
                                    weightPatches[i] = std::get<GrayscaleImagePtr>(weightVar);
                                }
                            } catch (const std::exception& e) {
                                #pragma omp critical
                                {
                                    if (errorMsg.empty()) {
                                        errorMsg = e.what();
                                    }
                                }
                            }
                        }
                    }

                    if (!errorMsg.empty()) {
                        throw std::runtime_error(errorMsg);
                    }

                    GrayscaleImagePtr rejLowPatch, rejHighPatch;
                    auto stackedPatch = stackChannels(patches, weightPatches, frameWeights, coeffAG, coeffBG, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh, nullptr,
                                                      outputRejectionMaps ? &rejLowPatch : nullptr, outputRejectionMaps ? &rejHighPatch : nullptr);
                    if (outputRejectionMaps) {
                        auto loBuf = rejLowGrayFull->buffer();
                        auto hiBuf = rejHighGrayFull->buffer();
                        pastePatchBuffer(rejLowPatch->buffer(), loBuf, xStart, yStart);
                        pastePatchBuffer(rejHighPatch->buffer(), hiBuf, xStart, yStart);
                    }
                    if (!fits.writeImagePatch(tempOutPath, stackedPatch, xStart, yStart)) {
                        throw std::runtime_error("Failed to write stacked patch to " + tempOutPath);
                    }
                }

                patchCount++;
            }
        }

        if (progress) {
            progress(100);
        }

        bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
        ImageVariant finalMaster = fits.readImage(tempOutPath);
        WorkspaceElement elem = std::visit([](auto&& arg) -> WorkspaceElement {
            return arg;
        }, finalMaster);
        workspace.registerElement(outputName, elem, visible);
        if (outputRejectionMaps) {
            if (isRGB) {
                rejLowRgbFull->setMetadata(coalesced);
                rejHighRgbFull->setMetadata(coalesced);
                workspace.registerElement(outputName + "_rejection_low", rejLowRgbFull, visible);
                workspace.registerElement(outputName + "_rejection_high", rejHighRgbFull, visible);
            } else {
                rejLowGrayFull->setMetadata(coalesced);
                rejHighGrayFull->setMetadata(coalesced);
                workspace.registerElement(outputName + "_rejection_low", rejLowGrayFull, visible);
                workspace.registerElement(outputName + "_rejection_high", rejHighGrayFull, visible);
            }
            Logger::info("Stacking", QString("Registered rejection maps: %1_rejection_low, %1_rejection_high")
                         .arg(QString::fromStdString(outputName)));
        }
        Logger::success("Stacking", QString("Finished chunked stacking of %1 frames in %2 ms. Registered output master: %3")
                        .arg(numSelected).arg(totalTimer.elapsed())
                        .arg(QString::fromStdString(outputName)));
    } else {
        bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
        if (isRGB) {
                    std::vector<GrayscaleImagePtr> rChannels;
                    std::vector<GrayscaleImagePtr> gChannels;
                    std::vector<GrayscaleImagePtr> bChannels;
                    rChannels.reserve(numSelected);
                    gChannels.reserve(numSelected);
                    bChannels.reserve(numSelected);
                    
                    std::vector<GrayscaleImagePtr> rWeightChannels;
                    std::vector<GrayscaleImagePtr> gWeightChannels;
                    std::vector<GrayscaleImagePtr> bWeightChannels;
                    if (isDrizzled) {
                        rWeightChannels.reserve(numSelected);
                        gWeightChannels.reserve(numSelected);
                        bWeightChannels.reserve(numSelected);
                    }

                    for (int idx : selectedIndices) {
                        std::string filepath = batch->frameFilepath(idx);
                        FitsIO fits;
                        
                        if (!filepath.empty() && isDrizzled) {
                            rChannels.push_back(std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 0)));
                            rWeightChannels.push_back(std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 1)));
                            gChannels.push_back(std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 2)));
                            gWeightChannels.push_back(std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 3)));
                            bChannels.push_back(std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 4)));
                            bWeightChannels.push_back(std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 5)));
                        } else {
                            ImageVariant frame = batch->getImage(idx);
                            if (!std::holds_alternative<RGBImagePtr>(frame)) {
                                throw std::runtime_error("Inconsistent batch: mixed RGB and Grayscale frames");
                            }
                            auto rgb = std::get<RGBImagePtr>(frame);
                            rChannels.push_back(rgb->r());
                            gChannels.push_back(rgb->g());
                            bChannels.push_back(rgb->b());
                        }
                    }

                    GrayscaleImagePtr rejLowR, rejHighR, rejLowG, rejHighG, rejLowB, rejHighB;
                    auto stackedR = stackChannels(rChannels, rWeightChannels, frameWeights, coeffAR, coeffBR, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                                  [progress](int p) { if (progress) progress(p / 3); },
                                                  outputRejectionMaps ? &rejLowR : nullptr, outputRejectionMaps ? &rejHighR : nullptr);
                    auto stackedG = stackChannels(gChannels, gWeightChannels, frameWeights, coeffAG, coeffBG, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                                  [progress](int p) { if (progress) progress(33 + p / 3); },
                                                  outputRejectionMaps ? &rejLowG : nullptr, outputRejectionMaps ? &rejHighG : nullptr);
                    auto stackedB = stackChannels(bChannels, bWeightChannels, frameWeights, coeffAB, coeffBB, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                                  [progress](int p) { if (progress) progress(66 + p / 3); },
                                                  outputRejectionMaps ? &rejLowB : nullptr, outputRejectionMaps ? &rejHighB : nullptr);

                    auto stackedRGB = std::make_shared<RGBImage>(stackedR, stackedG, stackedB);
                    stackedRGB->setMetadata(coalesced);
                    workspace.registerElement(outputName, stackedRGB, visible);
                    if (outputRejectionMaps) {
                        auto rejLowRGB = std::make_shared<RGBImage>(rejLowR, rejLowG, rejLowB);
                        auto rejHighRGB = std::make_shared<RGBImage>(rejHighR, rejHighG, rejHighB);
                        rejLowRGB->setMetadata(coalesced);
                        rejHighRGB->setMetadata(coalesced);
                        workspace.registerElement(outputName + "_rejection_low", rejLowRGB, visible);
                        workspace.registerElement(outputName + "_rejection_high", rejHighRGB, visible);
                    }
        } else {
            std::vector<GrayscaleImagePtr> channels;
            channels.reserve(numSelected);
            std::vector<GrayscaleImagePtr> weightChannels;
            if (isDrizzled) {
                weightChannels.reserve(numSelected);
            }

            for (int idx : selectedIndices) {
                std::string filepath = batch->frameFilepath(idx);
                FitsIO fits;
                
                ImageVariant frame;
                if (!filepath.empty() && isDrizzled) {
                    frame = fits.readImagePatch(filepath, 0, 0, width, height, 0);
                    ImageVariant weightVar = fits.readImagePatch(filepath, 0, 0, width, height, 1);
                    weightChannels.push_back(std::get<GrayscaleImagePtr>(weightVar));
                } else {
                    frame = batch->getImage(idx);
                }
                
                if (!std::holds_alternative<GrayscaleImagePtr>(frame)) {
                    throw std::runtime_error("Inconsistent batch: mixed RGB and Grayscale frames");
                }
                channels.push_back(std::get<GrayscaleImagePtr>(frame));
            }

            GrayscaleImagePtr rejLowGray, rejHighGray;
            auto stackedGray = stackChannels(channels, weightChannels, frameWeights, coeffAG, coeffBG, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh, progress,
                                             outputRejectionMaps ? &rejLowGray : nullptr, outputRejectionMaps ? &rejHighGray : nullptr);
            stackedGray->setMetadata(coalesced);
            workspace.registerElement(outputName, stackedGray, visible);
            if (outputRejectionMaps) {
                rejLowGray->setMetadata(coalesced);
                rejHighGray->setMetadata(coalesced);
                workspace.registerElement(outputName + "_rejection_low", rejLowGray, visible);
                workspace.registerElement(outputName + "_rejection_high", rejHighGray, visible);
            }
        }
        Logger::success("Stacking", QString("Finished RAM stacking of %1 frames in %2 ms. Registered output master: %3")
                        .arg(numSelected).arg(totalTimer.elapsed())
                        .arg(QString::fromStdString(outputName)));
    }
}

} // namespace blastro
