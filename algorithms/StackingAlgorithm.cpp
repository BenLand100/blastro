/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "algorithms/StackingAlgorithm.h"
#include "algorithms/PreprocessingPipeline.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "core/ImageBuffer.h"
#include "core/MathUtils.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include "io/FitsIO.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <unordered_set>
#include <vector>
#include <omp.h>
#include <QElapsedTimer>
#include <QFileInfo>

namespace blastro {

namespace {

enum class StackMethod {
    Average,
    Median,
    Max,
    Min,
    First
};

enum class RejectionMode {
    None,
    Quantile,
    Sigma,
    WinsorizedSigma
};

StackMethod parseStackMethod(const std::string& method) {
    if (method == "average") return StackMethod::Average;
    if (method == "median") return StackMethod::Median;
    if (method == "max") return StackMethod::Max;
    if (method == "min") return StackMethod::Min;
    return StackMethod::First;
}

RejectionMode parseRejectionMode(const std::string& rejection) {
    if (rejection == "quantile") return RejectionMode::Quantile;
    if (rejection == "sigma") return RejectionMode::Sigma;
    if (rejection == "winsorized_sigma") return RejectionMode::WinsorizedSigma;
    return RejectionMode::None;
}

void copyRowsToDst(const float* srcData, int srcW, int srcH,
                   float* dstData, int yStart, int stripH) {
    const int copyRows = std::min(stripH, std::max(0, srcH - yStart));
    if (copyRows <= 0 || srcW <= 0) return;
    std::memcpy(dstData,
                srcData + static_cast<size_t>(yStart) * static_cast<size_t>(srcW),
                static_cast<size_t>(copyRows) * static_cast<size_t>(srcW) * sizeof(float));
}

void stackChannelsInto(const std::vector<const float*>& rawDataPointers,
                       const std::vector<const float*>& rawWeightPointers,
                       int numPixels,
                       const std::vector<double>& frameWeights,
                       const std::vector<double>& coeffA,
                       const std::vector<double>& coeffB,
                       const std::string& methodStr,
                       const std::string& rejectionStr,
                       double sigmaLow, double sigmaHigh,
                       double quantileLow, double quantileHigh,
                       float* outData,
                       float* rejLowData,
                       float* rejHighData,
                       std::function<void(int)> progressSub = nullptr) {
    if (rawDataPointers.empty()) {
        throw std::runtime_error("No channels provided for stacking");
    }

    const int numFrames = static_cast<int>(rawDataPointers.size());
    const bool hasWeights = !rawWeightPointers.empty();
    const bool hasFrameWeights = (static_cast<int>(frameWeights.size()) == numFrames);
    const bool trackRejection = (rejLowData != nullptr || rejHighData != nullptr);
    const StackMethod method = parseStackMethod(methodStr);
    const RejectionMode rejection = parseRejectionMode(rejectionStr);

    std::vector<float> coeffAF(numFrames, 1.0f);
    std::vector<float> coeffBF(numFrames, 0.0f);
    std::vector<float> frameWeightsF(numFrames, 1.0f);
    for (int f = 0; f < numFrames; ++f) {
        coeffAF[f] = static_cast<float>(coeffA[f]);
        coeffBF[f] = static_cast<float>(coeffB[f]);
        if (hasFrameWeights) {
            frameWeightsF[f] = static_cast<float>(frameWeights[f]);
        }
    }

    const int progressStep = std::max(1, numPixels / 20);
    const bool hasProgressSub = static_cast<bool>(progressSub);

    bool cancelled = false;
    #pragma omp parallel shared(cancelled)
    {
        std::vector<float> threadActiveValues;
        std::vector<float> threadActiveWeights;
        std::vector<float> filteredValues;
        std::vector<float> filteredWeights;
        std::vector<float> winsorBuf;
        std::vector<std::pair<float, float>> threadPairs;
        threadActiveValues.reserve(numFrames);
        threadActiveWeights.reserve(numFrames);
        filteredValues.reserve(numFrames);
        filteredWeights.reserve(numFrames);
        winsorBuf.reserve(numFrames);
        threadPairs.reserve(numFrames);

        #pragma omp for schedule(static)
        for (int p = 0; p < numPixels; ++p) {
            if (cancelled) continue;

            if (hasProgressSub) {
                if (p % progressStep == 0) {
                    if (PreprocessingPipeline::isCancelled()) {
                        cancelled = true;
                        continue;
                    }
                    #pragma omp critical
                    {
                        progressSub(static_cast<int>(100.0 * p / numPixels));
                    }
                }
            } else if ((p & 4095) == 0) {
                if (PreprocessingPipeline::isCancelled()) {
                    cancelled = true;
                    continue;
                }
            }

            threadActiveValues.clear();
            threadActiveWeights.clear();
            for (int f = 0; f < numFrames; ++f) {
                const float val = rawDataPointers[f][p];
                const float pixWeight = hasWeights ? rawWeightPointers[f][p] : 1.0f;
                if (!std::isnan(val) && pixWeight > 0.0f) {
                    const float normalizedVal = hasWeights ? (val / pixWeight) : val;
                    threadActiveValues.push_back(normalizedVal * coeffAF[f] + coeffBF[f]);
                    threadActiveWeights.push_back(pixWeight * frameWeightsF[f]);
                }
            }

            const int n = static_cast<int>(threadActiveValues.size());
            int rejectedLow = 0;
            int rejectedHigh = 0;

            if (rejection == RejectionMode::Quantile && n > 1) {
                threadPairs.resize(n);
                for (int i = 0; i < n; ++i) {
                    threadPairs[i] = { threadActiveValues[i], threadActiveWeights[i] };
                }
                std::sort(threadPairs.begin(), threadPairs.end(),
                          [](const std::pair<float, float>& a, const std::pair<float, float>& b) {
                              return a.first < b.first;
                          });
                const int rejectLow = static_cast<int>(n * quantileLow);
                const int rejectHigh = static_cast<int>(n * quantileHigh);
                if (rejectLow + rejectHigh >= n) {
                    const int mid = n / 2;
                    rejectedLow = mid;
                    rejectedHigh = n - 1 - mid;
                    threadActiveValues.assign(1, threadPairs[mid].first);
                    threadActiveWeights.assign(1, threadPairs[mid].second);
                } else {
                    rejectedLow = rejectLow;
                    rejectedHigh = rejectHigh;
                    const int keepCount = n - rejectLow - rejectHigh;
                    threadActiveValues.resize(keepCount);
                    threadActiveWeights.resize(keepCount);
                    for (int i = 0; i < keepCount; ++i) {
                        threadActiveValues[i] = threadPairs[rejectLow + i].first;
                        threadActiveWeights[i] = threadPairs[rejectLow + i].second;
                    }
                }
            } else if ((rejection == RejectionMode::Sigma || rejection == RejectionMode::WinsorizedSigma) && n > 2) {
                for (int iter = 0; iter < 2; ++iter) {
                    const int currSize = static_cast<int>(threadActiveValues.size());
                    if (currSize <= 2) break;

                    double center = 0.0;
                    double stddev = 0.0;

                    if (rejection == RejectionMode::Sigma) {
                        double sum = 0.0;
                        for (float val : threadActiveValues) sum += val;
                        center = sum / currSize;

                        double sumSqDiff = 0.0;
                        for (float val : threadActiveValues) {
                            const double diff = val - center;
                            sumSqDiff += diff * diff;
                        }
                        stddev = std::sqrt(sumSqDiff / (currSize - 1));
                        if (stddev < 1e-8) break;
                    } else {
                        // Huber 1.5-sigma iterative Winsorization for robust center & scale,
                        // followed by outlier rejection on the original active samples.
                        // Sorting once per outer iteration lets clamping preserve sorted order,
                        // turning all 6 median evaluations into O(1) lookups.
                        winsorBuf.assign(threadActiveValues.begin(), threadActiveValues.end());
                        std::sort(winsorBuf.begin(), winsorBuf.end());
                        const size_t sz = winsorBuf.size();
                        const size_t mid = sz / 2;
                        const bool isOdd = (sz % 2 == 1);
                        const double invSz = 1.0 / static_cast<double>(sz);
                        const double invSzM1 = 1.0 / static_cast<double>(sz - 1);

                        auto sortedMedian = [&]() -> double {
                            return isOdd ? static_cast<double>(winsorBuf[mid])
                                         : 0.5 * (static_cast<double>(winsorBuf[mid - 1]) + static_cast<double>(winsorBuf[mid]));
                        };
                        auto computeStddevShifted = [&](double ref) -> double {
                            double sumD = 0.0;
                            double sumD2 = 0.0;
                            for (float v : winsorBuf) {
                                const double d = static_cast<double>(v) - ref;
                                sumD += d;
                                sumD2 += d * d;
                            }
                            const double varNum = std::max(0.0, sumD2 - (sumD * sumD) * invSz);
                            return std::sqrt(varNum * invSzM1);
                        };

                        center = sortedMedian();
                        stddev = computeStddevShifted(center);
                        if (stddev < 1e-8) break;

                        for (int wIter = 0; wIter < 5; ++wIter) {
                            const float wLow = static_cast<float>(center - 1.5 * stddev);
                            const float wHigh = static_cast<float>(center + 1.5 * stddev);
                            for (float& v : winsorBuf) {
                                if (v < wLow) v = wLow;
                                else if (v > wHigh) v = wHigh;
                            }
                            const double newCenter = sortedMedian();
                            const double newStddev = 1.134 * computeStddevShifted(newCenter);
                            const bool converged = (std::abs(newStddev - stddev) <= 1e-3 * std::max(stddev, 1e-8));
                            center = newCenter;
                            stddev = newStddev;
                            if (converged || stddev < 1e-8) break;
                        }
                    }

                    const double effSigma = std::max(stddev, 1e-7);
                    const double lowBound = center - sigmaLow * effSigma;
                    const double highBound = center + sigmaHigh * effSigma;

                    filteredValues.clear();
                    filteredWeights.clear();
                    int iterRejLow = 0;
                    int iterRejHigh = 0;
                    for (size_t i = 0; i < threadActiveValues.size(); ++i) {
                        const float val = threadActiveValues[i];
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
                const float invN = (n > 0) ? (1.0f / static_cast<float>(n)) : 0.0f;
                if (rejLowData) rejLowData[p] = static_cast<float>(rejectedLow) * invN;
                if (rejHighData) rejHighData[p] = static_cast<float>(rejectedHigh) * invN;
            }

            const int m = static_cast<int>(threadActiveValues.size());
            if (m == 0) {
                outData[p] = std::numeric_limits<float>::quiet_NaN();
                continue;
            }

            if (method == StackMethod::Average) {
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
            } else if (method == StackMethod::Median) {
                std::sort(threadActiveValues.begin(), threadActiveValues.end());
                if (m % 2 == 1) {
                    outData[p] = threadActiveValues[m / 2];
                } else {
                    outData[p] = (threadActiveValues[m / 2 - 1] + threadActiveValues[m / 2]) * 0.5f;
                }
            } else if (method == StackMethod::Max) {
                outData[p] = *std::max_element(threadActiveValues.begin(), threadActiveValues.end());
            } else if (method == StackMethod::Min) {
                outData[p] = *std::min_element(threadActiveValues.begin(), threadActiveValues.end());
            } else {
                outData[p] = threadActiveValues[0];
            }
        }
    }

    if (cancelled || PreprocessingPipeline::isCancelled()) {
        throw std::runtime_error("Preprocessing cancelled by user.");
    }
}

GrayscaleImagePtr stackChannels(const std::vector<GrayscaleImagePtr>& channels,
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

    const int numFrames = static_cast<int>(channels.size());
    const int width = channels[0]->width();
    const int height = channels[0]->height();
    const int numPixels = width * height;

    auto outBuffer = std::make_shared<ImageBuffer>(width, height);
    ImageBufferPtr rejLowBuffer, rejHighBuffer;
    float* rejLowData = nullptr;
    float* rejHighData = nullptr;
    if (rejLowOut || rejHighOut) {
        rejLowBuffer = std::make_shared<ImageBuffer>(width, height);
        rejHighBuffer = std::make_shared<ImageBuffer>(width, height);
        rejLowData = rejLowBuffer->data();
        rejHighData = rejHighBuffer->data();
    }

    std::vector<const float*> rawDataPointers(numFrames);
    std::vector<const float*> rawWeightPointers;
    if (!weightChannels.empty()) {
        rawWeightPointers.resize(numFrames);
    }
    for (int f = 0; f < numFrames; ++f) {
        rawDataPointers[f] = channels[f]->buffer()->data();
        if (!weightChannels.empty()) {
            rawWeightPointers[f] = weightChannels[f]->buffer()->data();
        }
    }

    stackChannelsInto(rawDataPointers, rawWeightPointers, numPixels,
                      frameWeights, coeffA, coeffB,
                      method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                      outBuffer->data(), rejLowData, rejHighData, progressSub);

    if (rejLowOut) *rejLowOut = std::make_shared<GrayscaleImage>(rejLowBuffer);
    if (rejHighOut) *rejHighOut = std::make_shared<GrayscaleImage>(rejHighBuffer);
    return std::make_shared<GrayscaleImage>(outBuffer);
}

bool estimateStatsFromRawFits(const FitsRawLayout& layout,
                              const std::string& filepath,
                              bool isRGB,
                              bool isDrizzled,
                              double& medR, double& snR,
                              double& medG, double& snG,
                              double& medB, double& snB) {
    constexpr int kSampleRows = 32;
    std::vector<std::vector<float>> planeSamples;
    if (!FitsIO::readRawSampledRows(layout, filepath, kSampleRows, planeSamples)) {
        return false;
    }

    auto normalizeDrizzlePlane = [](const std::vector<float>& data,
                                    const std::vector<float>& weight,
                                    std::vector<float>& out,
                                    int& finiteCount) {
        const size_t n = data.size();
        out.resize(n);
        finiteCount = 0;
        const float nanVal = std::numeric_limits<float>::quiet_NaN();
        for (size_t i = 0; i < n; ++i) {
            const float w = weight[i];
            const float v = data[i];
            if (w > 0.0f && !std::isnan(v)) {
                out[i] = v / w;
                finiteCount++;
            } else {
                out[i] = nanVal;
            }
        }
    };

    auto countFinite = [](const std::vector<float>& data) -> int {
        int c = 0;
        for (float v : data) {
            if (!std::isnan(v)) c++;
        }
        return c;
    };

    const int minValid = std::min(64, layout.width * layout.height);

    if (isRGB) {
        if (isDrizzled) {
            if (planeSamples.size() < 6) return false;
            std::vector<float> rNorm, gNorm, bNorm;
            int cntR = 0, cntG = 0, cntB = 0;
            normalizeDrizzlePlane(planeSamples[0], planeSamples[1], rNorm, cntR);
            normalizeDrizzlePlane(planeSamples[2], planeSamples[3], gNorm, cntG);
            normalizeDrizzlePlane(planeSamples[4], planeSamples[5], bNorm, cntB);
            if (cntR < minValid || cntG < minValid || cntB < minValid) return false;
            MathUtils::estimateImageStats(rNorm.data(), static_cast<int>(rNorm.size()), medR, snR, 2000);
            MathUtils::estimateImageStats(gNorm.data(), static_cast<int>(gNorm.size()), medG, snG, 2000);
            MathUtils::estimateImageStats(bNorm.data(), static_cast<int>(bNorm.size()), medB, snB, 2000);
            return true;
        } else {
            if (planeSamples.size() < 3) return false;
            if (countFinite(planeSamples[0]) < minValid ||
                countFinite(planeSamples[1]) < minValid ||
                countFinite(planeSamples[2]) < minValid) {
                return false;
            }
            MathUtils::estimateImageStats(planeSamples[0].data(), static_cast<int>(planeSamples[0].size()), medR, snR, 2000);
            MathUtils::estimateImageStats(planeSamples[1].data(), static_cast<int>(planeSamples[1].size()), medG, snG, 2000);
            MathUtils::estimateImageStats(planeSamples[2].data(), static_cast<int>(planeSamples[2].size()), medB, snB, 2000);
            return true;
        }
    } else {
        if (isDrizzled) {
            if (planeSamples.size() < 2) return false;
            std::vector<float> gNorm;
            int cntG = 0;
            normalizeDrizzlePlane(planeSamples[0], planeSamples[1], gNorm, cntG);
            if (cntG < minValid) return false;
            MathUtils::estimateImageStats(gNorm.data(), static_cast<int>(gNorm.size()), medG, snG, 2000);
            return true;
        } else {
            if (planeSamples.empty()) return false;
            if (countFinite(planeSamples[0]) < minValid) return false;
            MathUtils::estimateImageStats(planeSamples[0].data(), static_cast<int>(planeSamples[0].size()), medG, snG, 2000);
            return true;
        }
    }
}

ImageMetadata coalesceMetadata(ImageBatchPtr batch, const std::vector<int>& selectedIndices, bool hasDistinctFitsFiles) {
    ImageMetadata outMeta;
    if (selectedIndices.empty()) return outMeta;

    int refIdx = StackingAlgorithm::selectReferenceFrame(batch, selectedIndices);

    FrameMetadata refFM = batch->frameMetadata(refIdx);
    outMeta = refFM.baseMetadata;

    // Lazy-loaded disk batches often leave FrameMetadata::baseMetadata mostly empty
    // (or containing only internal markers like DRIZZLED) while the full FITS headers
    // live in the underlying frame image on disk. Pull metadata from the reference frame
    // header (without decoding full pixel data when possible) so optical/sky/filter headers survive.
    {
        ImageMetadata imgMeta;
        bool loadedHeaderOnly = false;
        if (hasDistinctFitsFiles) {
            std::string refPath = batch->frameFilepath(refIdx);
            if (!refPath.empty() && FitsIO::readMetadata(refPath, imgMeta)) {
                loadedHeaderOnly = true;
            }
        }
        if (!loadedHeaderOnly) {
            ImageVariant refImg = batch->getImage(refIdx);
            if (std::holds_alternative<RGBImagePtr>(refImg)) {
                imgMeta = std::get<RGBImagePtr>(refImg)->metadata();
            } else {
                imgMeta = std::get<GrayscaleImagePtr>(refImg)->metadata();
            }
            batch->clearCache(refIdx);
        }
        if (!imgMeta.fitsKeywords.empty() || imgMeta.exposureTime > 0.0 || !imgMeta.filter.empty()) {
            // Preserve any explicitly populated fields in refFM.baseMetadata on top of imgMeta
            for (const auto& kv : outMeta.fitsKeywords) {
                imgMeta.fitsKeywords[kv.first] = kv.second;
            }
            if (outMeta.exposureTime > 0.0) imgMeta.exposureTime = outMeta.exposureTime;
            if (!outMeta.filter.empty() && outMeta.filter != "None") imgMeta.filter = outMeta.filter;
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

} // namespace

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
                                                           bool isRGB,
                                                           const std::vector<double>* precomputedNoises) {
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
        if (precomputedNoises && static_cast<int>(precomputedNoises->size()) == n) {
            noises = *precomputedNoises;
        } else {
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
    if (patchSize <= 0) patchSize = 1024;

    std::string normalization = "none";
    if (config.count("normalization") && !config.at("normalization").empty()) {
        normalization = config.at("normalization");
    } else if (config.count("scale_additive") || config.count("scale_multiplicative")) {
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

    const int numSelected = static_cast<int>(selectedIndices.size());
    Logger::info("Stacking", QString("Total frames in batch: %1, selected frames for stacking: %2")
                 .arg(batch->count()).arg(numSelected));

    // -----------------------------------------------------------------------
    // Probe FITS layouts (header-only, zero pixel reads) to enable lock-free
    // parallel raw strip I/O and fast row-subsampled statistics.
    // -----------------------------------------------------------------------
    FitsIO fitsChecker;
    std::vector<std::string> selectedFilepaths(numSelected);
    std::unordered_set<std::string> seenPaths;
    bool hasDistinctFitsFiles = true;
    for (int i = 0; i < numSelected; ++i) {
        selectedFilepaths[i] = batch->frameFilepath(selectedIndices[i]);
        if (selectedFilepaths[i].empty()) {
            hasDistinctFitsFiles = false;
        } else {
            std::string ext = QFileInfo(QString::fromStdString(selectedFilepaths[i])).suffix().toLower().toStdString();
            if (!fitsChecker.supportsExtension(ext) || !QFileInfo::exists(QString::fromStdString(selectedFilepaths[i]))) {
                hasDistinctFitsFiles = false;
            } else if (!seenPaths.insert(selectedFilepaths[i]).second) {
                // Multiple frames share one file (e.g. a 3D FITS cube batch)
                hasDistinctFitsFiles = false;
            }
        }
    }

    std::vector<FitsRawLayout> rawLayouts(numSelected);
    if (hasDistinctFitsFiles) {
        #pragma omp parallel for schedule(dynamic)
        for (int i = 0; i < numSelected; ++i) {
            FitsIO::probeRawLayout(selectedFilepaths[i], rawLayouts[i]);
        }
    }

    bool isRGB = false;
    bool isDrizzled = false;
    int width = 0;
    int height = 0;

    if (hasDistinctFitsFiles && rawLayouts[0].width > 0 && rawLayouts[0].height > 0) {
        width = rawLayouts[0].width;
        height = rawLayouts[0].height;
        isDrizzled = rawLayouts[0].isDrizzled;
        if (isDrizzled) {
            isRGB = (rawLayouts[0].depth == 6);
        } else {
            isRGB = (rawLayouts[0].depth == 3);
        }
    } else {
        ImageVariant firstFrame = batch->getImage(selectedIndices[0]);
        isRGB = std::holds_alternative<RGBImagePtr>(firstFrame);
        if (isRGB) {
            auto rgb = std::get<RGBImagePtr>(firstFrame);
            width = rgb->width();
            height = rgb->height();
            isDrizzled = rgb->metadata().fitsKeywords.count("DRIZZLED") > 0;
        } else {
            auto gray = std::get<GrayscaleImagePtr>(firstFrame);
            width = gray->width();
            height = gray->height();
            isDrizzled = gray->metadata().fitsKeywords.count("DRIZZLED") > 0;
        }
        batch->clearCache(selectedIndices[0]);
    }

    ImageMetadata coalesced = coalesceMetadata(batch, selectedIndices, hasDistinctFitsFiles);
    if (!isDrizzled && coalesced.fitsKeywords.count("DRIZZLED") > 0) {
        isDrizzled = true;
    }
    // Stacked output master contains only final image planes (1 for Gray, 3 for RGB), not weight planes.
    coalesced.fitsKeywords.erase("DRIZZLED");

    // Validate per-frame raw layout compatibility with the detected geometry/type
    const int expectedPlanes = isDrizzled ? (isRGB ? 6 : 2) : (isRGB ? 3 : 1);
    int rawFastCount = 0;
    for (int i = 0; i < numSelected; ++i) {
        if (rawLayouts[i].valid) {
            if (rawLayouts[i].width != width || rawLayouts[i].height != height ||
                rawLayouts[i].depth != expectedPlanes || rawLayouts[i].isDrizzled != isDrizzled) {
                rawLayouts[i].valid = false;
            } else {
                rawFastCount++;
            }
        }
    }
    Logger::info("Stacking", QString("Detected %1x%2 %3%4; %5/%6 frames using direct raw FITS I/O.")
                 .arg(width).arg(height)
                 .arg(isRGB ? "RGB" : "Grayscale")
                 .arg(isDrizzled ? QString(" (drizzled, %1 planes)").arg(expectedPlanes) : QString())
                 .arg(rawFastCount).arg(numSelected));

    // -----------------------------------------------------------------------
    // Single-Pass Frame Statistics (Normalization + Subframe Quality Weighting)
    // -----------------------------------------------------------------------
    QElapsedTimer statsTimer;
    statsTimer.start();

    int refIdx = StackingAlgorithm::selectReferenceFrame(batch, selectedIndices);
    int refLocalIdx = 0;
    for (int i = 0; i < numSelected; ++i) {
        if (selectedIndices[i] == refIdx) {
            refLocalIdx = i;
            break;
        }
    }

    std::vector<double> coeffAR(numSelected, 1.0), coeffBR(numSelected, 0.0);
    std::vector<double> coeffAG(numSelected, 1.0), coeffBG(numSelected, 0.0);
    std::vector<double> coeffAB(numSelected, 1.0), coeffBB(numSelected, 0.0);

    bool hasSnrMeta = false;
    bool hasFwhmMeta = false;
    for (int i = 0; i < numSelected; ++i) {
        FrameMetadata fm = batch->frameMetadata(selectedIndices[i]);
        if (fm.snr > 0.0) hasSnrMeta = true;
        if (fm.fwhm > 0.0) hasFwhmMeta = true;
    }

    const bool needNorm = (normalization != "none");
    const bool needNoiseWeight = (numSelected > 1 && !weighting.empty() && weighting != "none" &&
                                  (weighting == "noise" || weighting == "psf_signal" ||
                                   (weighting == "snr" && !hasSnrMeta) ||
                                   (weighting == "fwhm" && !hasFwhmMeta)));

    std::vector<double> precomputedNoises;
    if (needNorm || needNoiseWeight) {
        if (needNorm) {
            Logger::info("Stacking", QString("Using frame %1 as the normalization reference (%2).")
                         .arg(refIdx).arg(QString::fromStdString(normalization)));
        }

        std::vector<double> medR(numSelected, 0.0), snR(numSelected, 1.0);
        std::vector<double> medG(numSelected, 0.0), snG(numSelected, 1.0);
        std::vector<double> medB(numSelected, 0.0), snB(numSelected, 1.0);
        if (needNoiseWeight) {
            precomputedNoises.assign(numSelected, 0.0);
        }

        int rawStatsCount = 0;
        #pragma omp parallel for schedule(dynamic) reduction(+:rawStatsCount)
        for (int i = 0; i < numSelected; ++i) {
            double mR = 0.0, sR = 1.0, mG = 0.0, sG = 1.0, mB = 0.0, sB = 1.0;
            bool ok = false;
            if (rawLayouts[i].valid) {
                ok = estimateStatsFromRawFits(rawLayouts[i], selectedFilepaths[i],
                                              isRGB, isDrizzled,
                                              mR, sR, mG, sG, mB, sB);
                if (ok) rawStatsCount++;
            }
            if (!ok) {
                int idx = selectedIndices[i];
                ImageVariant frame = batch->getImage(idx);
                if (isRGB && std::holds_alternative<RGBImagePtr>(frame)) {
                    auto rgb = std::get<RGBImagePtr>(frame);
                    int npix = rgb->width() * rgb->height();
                    MathUtils::estimateImageStats(rgb->r()->buffer()->data(), npix, mR, sR, 2000);
                    MathUtils::estimateImageStats(rgb->g()->buffer()->data(), npix, mG, sG, 2000);
                    MathUtils::estimateImageStats(rgb->b()->buffer()->data(), npix, mB, sB, 2000);
                } else if (std::holds_alternative<GrayscaleImagePtr>(frame)) {
                    auto gray = std::get<GrayscaleImagePtr>(frame);
                    MathUtils::estimateImageStats(gray->buffer()->data(), gray->width() * gray->height(), mG, sG, 2000);
                }
                batch->clearCache(idx);
            }
            medR[i] = mR; snR[i] = sR;
            medG[i] = mG; snG[i] = sG;
            medB[i] = mB; snB[i] = sB;
            if (needNoiseWeight) {
                precomputedNoises[i] = isRGB ? ((sR + sG + sB) / 3.0) : sG;
            }
        }

        Logger::info("Stacking", QString("Computed frame statistics for %1 frames in %2 ms (row-subsampled raw I/O: %3/%1).")
                     .arg(numSelected).arg(statsTimer.elapsed()).arg(rawStatsCount));

        if (needNorm) {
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

            const double refMedR = medR[refLocalIdx], refSnR = snR[refLocalIdx];
            const double refMedG = medG[refLocalIdx], refSnG = snG[refLocalIdx];
            const double refMedB = medB[refLocalIdx], refSnB = snB[refLocalIdx];
            for (int i = 0; i < numSelected; ++i) {
                if (isRGB) {
                    computeNormCoeffs(refMedR, refSnR, medR[i], snR[i], coeffAR[i], coeffBR[i]);
                    computeNormCoeffs(refMedG, refSnG, medG[i], snG[i], coeffAG[i], coeffBG[i]);
                    computeNormCoeffs(refMedB, refSnB, medB[i], snB[i], coeffAB[i], coeffBB[i]);
                } else {
                    computeNormCoeffs(refMedG, refSnG, medG[i], snG[i], coeffAG[i], coeffBG[i]);
                }
            }
        }
    }

    std::vector<double> frameWeights;
    if (weighting != "none" && !weighting.empty()) {
        frameWeights = computeFrameWeights(batch, selectedIndices, weighting, isRGB,
                                           needNoiseWeight ? &precomputedNoises : nullptr);
    }
    const qint64 statsMs = statsTimer.elapsed();

    const bool visible = config.count("visible") ? (config.at("visible") == "true") : true;

    // -----------------------------------------------------------------------
    // Chunked Mode: Horizontal Strip I/O (contiguous on disk, lock-free pread,
    // zero FD leaks, direct in-RAM master assembly).
    // -----------------------------------------------------------------------
    if (mode == "chunked") {
        const int64_t targetPixels = static_cast<int64_t>(patchSize) * static_cast<int64_t>(patchSize);
        const int stripH = std::clamp(static_cast<int>(targetPixels / std::max(1, width)), 1, height);
        const int numStrips = (height + stripH - 1) / stripH;

        Logger::info("Stacking", QString("Running in Horizontal Strip Chunked mode: %1 strips (%2x%3 px/strip, patch_size=%4)")
                     .arg(numStrips).arg(width).arg(stripH).arg(patchSize));

        GrayscaleImagePtr outGrayMaster, rejLowGrayFull, rejHighGrayFull;
        RGBImagePtr outRgbMaster, rejLowRgbFull, rejHighRgbFull;

        if (isRGB) {
            outRgbMaster = std::make_shared<RGBImage>(width, height);
            if (outputRejectionMaps) {
                rejLowRgbFull = std::make_shared<RGBImage>(width, height);
                rejHighRgbFull = std::make_shared<RGBImage>(width, height);
            }
        } else {
            outGrayMaster = std::make_shared<GrayscaleImage>(width, height);
            if (outputRejectionMaps) {
                rejLowGrayFull = std::make_shared<GrayscaleImage>(width, height);
                rejHighGrayFull = std::make_shared<GrayscaleImage>(width, height);
            }
        }

        // Pre-allocate reusable strip buffers once across all strips
        const size_t maxStripPixels = static_cast<size_t>(width) * static_cast<size_t>(stripH);
        std::vector<ImageBufferPtr> rStrips, gStrips, bStrips;
        std::vector<ImageBufferPtr> rWStrips, gWStrips, bWStrips;
        std::vector<const float*> rPtrs(numSelected), gPtrs(numSelected), bPtrs(numSelected);
        std::vector<const float*> rWPtrs, gWPtrs, bWPtrs;

        if (isRGB) {
            rStrips.resize(numSelected);
            gStrips.resize(numSelected);
            bStrips.resize(numSelected);
            if (isDrizzled) {
                rWStrips.resize(numSelected);
                gWStrips.resize(numSelected);
                bWStrips.resize(numSelected);
                rWPtrs.resize(numSelected);
                gWPtrs.resize(numSelected);
                bWPtrs.resize(numSelected);
            }
            for (int i = 0; i < numSelected; ++i) {
                rStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                gStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                bStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                rPtrs[i] = rStrips[i]->data();
                gPtrs[i] = gStrips[i]->data();
                bPtrs[i] = bStrips[i]->data();
                if (isDrizzled) {
                    rWStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                    gWStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                    bWStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                    rWPtrs[i] = rWStrips[i]->data();
                    gWPtrs[i] = gWStrips[i]->data();
                    bWPtrs[i] = bWStrips[i]->data();
                }
            }
        } else {
            gStrips.resize(numSelected);
            if (isDrizzled) {
                gWStrips.resize(numSelected);
                gWPtrs.resize(numSelected);
            }
            for (int i = 0; i < numSelected; ++i) {
                gStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                gPtrs[i] = gStrips[i]->data();
                if (isDrizzled) {
                    gWStrips[i] = std::make_shared<ImageBuffer>(width, stripH);
                    gWPtrs[i] = gWStrips[i]->data();
                }
            }
        }
        (void)maxStripPixels;

        const std::vector<int> rgbDrizzlePlanes = {0, 1, 2, 3, 4, 5};
        const std::vector<int> rgbPlanes = {0, 1, 2};
        const std::vector<int> grayDrizzlePlanes = {0, 1};
        const std::vector<int> grayPlanes = {0};

        qint64 totalIoMs = 0;
        qint64 totalStackMs = 0;

        for (int s = 0; s < numStrips; ++s) {
            if (PreprocessingPipeline::isCancelled()) {
                throw std::runtime_error("Preprocessing cancelled by user.");
            }
            if (progress) {
                progress(static_cast<int>(100.0 * s / numStrips));
            }

            const int yStart = s * stripH;
            const int curH = std::min(stripH, height - yStart);
            const int curPixels = width * curH;
            const size_t outOffset = static_cast<size_t>(yStart) * static_cast<size_t>(width);

            QElapsedTimer ioTimer;
            ioTimer.start();

            std::string errorMsg;
            #pragma omp parallel for schedule(dynamic)
            for (int i = 0; i < numSelected; ++i) {
                if (!errorMsg.empty()) continue;
                try {
                    const int idx = selectedIndices[i];
                    const std::string& filepath = selectedFilepaths[i];

                    if (isRGB) {
                        if (rawLayouts[i].valid) {
                            bool readOk = false;
                            if (isDrizzled) {
                                std::vector<float*> dsts = {
                                    rStrips[i]->data(), rWStrips[i]->data(),
                                    gStrips[i]->data(), gWStrips[i]->data(),
                                    bStrips[i]->data(), bWStrips[i]->data()
                                };
                                readOk = FitsIO::readRawStripPlanes(rawLayouts[i], filepath, yStart, curH, rgbDrizzlePlanes, dsts);
                            } else {
                                std::vector<float*> dsts = {
                                    rStrips[i]->data(), gStrips[i]->data(), bStrips[i]->data()
                                };
                                readOk = FitsIO::readRawStripPlanes(rawLayouts[i], filepath, yStart, curH, rgbPlanes, dsts);
                            }
                            if (readOk) continue;
                        }

                        // Fallback: raw CFITSIO patch read (if distinct FITS) or in-memory batch crop
                        if (hasDistinctFitsFiles) {
                            FitsIO fits;
                            if (isDrizzled) {
                                auto copyPlane = [&](int plane, float* dst) {
                                    auto pImg = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, yStart, width, curH, plane));
                                    std::memcpy(dst, pImg->buffer()->data(), static_cast<size_t>(curPixels) * sizeof(float));
                                };
                                copyPlane(0, rStrips[i]->data());
                                copyPlane(1, rWStrips[i]->data());
                                copyPlane(2, gStrips[i]->data());
                                copyPlane(3, gWStrips[i]->data());
                                copyPlane(4, bStrips[i]->data());
                                copyPlane(5, bWStrips[i]->data());
                            } else {
                                auto rgbPatch = std::get<RGBImagePtr>(fits.readImagePatch(filepath, 0, yStart, width, curH, 0));
                                std::memcpy(rStrips[i]->data(), rgbPatch->r()->buffer()->data(), static_cast<size_t>(curPixels) * sizeof(float));
                                std::memcpy(gStrips[i]->data(), rgbPatch->g()->buffer()->data(), static_cast<size_t>(curPixels) * sizeof(float));
                                std::memcpy(bStrips[i]->data(), rgbPatch->b()->buffer()->data(), static_cast<size_t>(curPixels) * sizeof(float));
                            }
                        } else {
                            if (isDrizzled) {
                                throw std::runtime_error("Cannot read drizzled weight planes from non-FITS batch frame " + std::to_string(idx));
                            }
                            ImageVariant fullImg = batch->getImage(idx);
                            if (!std::holds_alternative<RGBImagePtr>(fullImg)) {
                                throw std::runtime_error("Expected RGB frame in batch");
                            }
                            auto rgb = std::get<RGBImagePtr>(fullImg);
                            copyRowsToDst(rgb->r()->buffer()->data(), rgb->width(), rgb->height(), rStrips[i]->data(), yStart, curH);
                            copyRowsToDst(rgb->g()->buffer()->data(), rgb->width(), rgb->height(), gStrips[i]->data(), yStart, curH);
                            copyRowsToDst(rgb->b()->buffer()->data(), rgb->width(), rgb->height(), bStrips[i]->data(), yStart, curH);
                        }
                    } else {
                        if (rawLayouts[i].valid) {
                            bool readOk = false;
                            if (isDrizzled) {
                                std::vector<float*> dsts = { gStrips[i]->data(), gWStrips[i]->data() };
                                readOk = FitsIO::readRawStripPlanes(rawLayouts[i], filepath, yStart, curH, grayDrizzlePlanes, dsts);
                            } else {
                                std::vector<float*> dsts = { gStrips[i]->data() };
                                readOk = FitsIO::readRawStripPlanes(rawLayouts[i], filepath, yStart, curH, grayPlanes, dsts);
                            }
                            if (readOk) continue;
                        }

                        if (hasDistinctFitsFiles) {
                            FitsIO fits;
                            auto dImg = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, yStart, width, curH, 0));
                            std::memcpy(gStrips[i]->data(), dImg->buffer()->data(), static_cast<size_t>(curPixels) * sizeof(float));
                            if (isDrizzled) {
                                auto wImg = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, yStart, width, curH, 1));
                                std::memcpy(gWStrips[i]->data(), wImg->buffer()->data(), static_cast<size_t>(curPixels) * sizeof(float));
                            }
                        } else {
                            if (isDrizzled) {
                                throw std::runtime_error("Cannot read drizzled weight planes from non-FITS batch frame " + std::to_string(idx));
                            }
                            ImageVariant fullImg = batch->getImage(idx);
                            if (!std::holds_alternative<GrayscaleImagePtr>(fullImg)) {
                                throw std::runtime_error("Expected Grayscale frame in batch");
                            }
                            auto gray = std::get<GrayscaleImagePtr>(fullImg);
                            copyRowsToDst(gray->buffer()->data(), gray->width(), gray->height(), gStrips[i]->data(), yStart, curH);
                        }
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
            const qint64 stripIoMs = ioTimer.elapsed();
            totalIoMs += stripIoMs;

            if (!errorMsg.empty()) {
                throw std::runtime_error(errorMsg);
            }

            QElapsedTimer stackTimer;
            stackTimer.start();

            if (isRGB) {
                stackChannelsInto(rPtrs, rWPtrs, curPixels, frameWeights, coeffAR, coeffBR,
                                  method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                  outRgbMaster->r()->buffer()->data() + outOffset,
                                  outputRejectionMaps ? (rejLowRgbFull->r()->buffer()->data() + outOffset) : nullptr,
                                  outputRejectionMaps ? (rejHighRgbFull->r()->buffer()->data() + outOffset) : nullptr);
                stackChannelsInto(gPtrs, gWPtrs, curPixels, frameWeights, coeffAG, coeffBG,
                                  method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                  outRgbMaster->g()->buffer()->data() + outOffset,
                                  outputRejectionMaps ? (rejLowRgbFull->g()->buffer()->data() + outOffset) : nullptr,
                                  outputRejectionMaps ? (rejHighRgbFull->g()->buffer()->data() + outOffset) : nullptr);
                stackChannelsInto(bPtrs, bWPtrs, curPixels, frameWeights, coeffAB, coeffBB,
                                  method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                  outRgbMaster->b()->buffer()->data() + outOffset,
                                  outputRejectionMaps ? (rejLowRgbFull->b()->buffer()->data() + outOffset) : nullptr,
                                  outputRejectionMaps ? (rejHighRgbFull->b()->buffer()->data() + outOffset) : nullptr);
            } else {
                stackChannelsInto(gPtrs, gWPtrs, curPixels, frameWeights, coeffAG, coeffBG,
                                  method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                  outGrayMaster->buffer()->data() + outOffset,
                                  outputRejectionMaps ? (rejLowGrayFull->buffer()->data() + outOffset) : nullptr,
                                  outputRejectionMaps ? (rejHighGrayFull->buffer()->data() + outOffset) : nullptr);
            }
            const qint64 stripStackMs = stackTimer.elapsed();
            totalStackMs += stripStackMs;

            const int pct = static_cast<int>(100.0 * (s + 1) / numStrips);
            Logger::info("Stacking", QString("[%1/%2] Stacked strip rows [%3..%4] (%5%) in %6 ms (I/O: %7 ms, stack: %8 ms)")
                         .arg(s + 1).arg(numStrips)
                         .arg(yStart).arg(yStart + curH - 1)
                         .arg(pct).arg(stripIoMs + stripStackMs)
                         .arg(stripIoMs).arg(stripStackMs));
        }

        if (progress) {
            progress(100);
        }

        if (isRGB) {
            outRgbMaster->setMetadata(coalesced);
            workspace.registerElement(outputName, outRgbMaster, visible);
            if (outputRejectionMaps) {
                rejLowRgbFull->setMetadata(coalesced);
                rejHighRgbFull->setMetadata(coalesced);
                workspace.registerElement(outputName + "_rejection_low", rejLowRgbFull, visible);
                workspace.registerElement(outputName + "_rejection_high", rejHighRgbFull, visible);
            }
        } else {
            outGrayMaster->setMetadata(coalesced);
            workspace.registerElement(outputName, outGrayMaster, visible);
            if (outputRejectionMaps) {
                rejLowGrayFull->setMetadata(coalesced);
                rejHighGrayFull->setMetadata(coalesced);
                workspace.registerElement(outputName + "_rejection_low", rejLowGrayFull, visible);
                workspace.registerElement(outputName + "_rejection_high", rejHighGrayFull, visible);
            }
        }
        if (outputRejectionMaps) {
            Logger::info("Stacking", QString("Registered rejection maps: %1_rejection_low, %1_rejection_high")
                         .arg(QString::fromStdString(outputName)));
        }
        Logger::success("Stacking", QString("Finished chunked stacking of %1 frames in %2 ms (stats: %3 ms, I/O: %4 ms, stack: %5 ms). Registered output master: %6")
                        .arg(numSelected).arg(totalTimer.elapsed())
                        .arg(statsMs).arg(totalIoMs).arg(totalStackMs)
                        .arg(QString::fromStdString(outputName)));
    } else {
        // -------------------------------------------------------------------
        // RAM Mode: Parallel full-frame load + in-RAM stacking
        // -------------------------------------------------------------------
        QElapsedTimer ioTimer;
        ioTimer.start();

        const std::vector<int> rgbDrizzlePlanes = {0, 1, 2, 3, 4, 5};
        const std::vector<int> rgbPlanes = {0, 1, 2};
        const std::vector<int> grayDrizzlePlanes = {0, 1};
        const std::vector<int> grayPlanes = {0};

        if (isRGB) {
            std::vector<GrayscaleImagePtr> rChannels(numSelected), gChannels(numSelected), bChannels(numSelected);
            std::vector<GrayscaleImagePtr> rWeightChannels, gWeightChannels, bWeightChannels;
            if (isDrizzled) {
                rWeightChannels.resize(numSelected);
                gWeightChannels.resize(numSelected);
                bWeightChannels.resize(numSelected);
            }

            std::string errorMsg;
            #pragma omp parallel for schedule(dynamic)
            for (int i = 0; i < numSelected; ++i) {
                if (!errorMsg.empty()) continue;
                try {
                    const int idx = selectedIndices[i];
                    const std::string& filepath = selectedFilepaths[i];

                    if (rawLayouts[i].valid) {
                        auto rImg = std::make_shared<GrayscaleImage>(width, height);
                        auto gImg = std::make_shared<GrayscaleImage>(width, height);
                        auto bImg = std::make_shared<GrayscaleImage>(width, height);
                        if (isDrizzled) {
                            auto rW = std::make_shared<GrayscaleImage>(width, height);
                            auto gW = std::make_shared<GrayscaleImage>(width, height);
                            auto bW = std::make_shared<GrayscaleImage>(width, height);
                            std::vector<float*> dsts = {
                                rImg->buffer()->data(), rW->buffer()->data(),
                                gImg->buffer()->data(), gW->buffer()->data(),
                                bImg->buffer()->data(), bW->buffer()->data()
                            };
                            if (FitsIO::readRawStripPlanes(rawLayouts[i], filepath, 0, height, rgbDrizzlePlanes, dsts)) {
                                rChannels[i] = std::move(rImg); rWeightChannels[i] = std::move(rW);
                                gChannels[i] = std::move(gImg); gWeightChannels[i] = std::move(gW);
                                bChannels[i] = std::move(bImg); bWeightChannels[i] = std::move(bW);
                                continue;
                            }
                        } else {
                            std::vector<float*> dsts = {
                                rImg->buffer()->data(), gImg->buffer()->data(), bImg->buffer()->data()
                            };
                            if (FitsIO::readRawStripPlanes(rawLayouts[i], filepath, 0, height, rgbPlanes, dsts)) {
                                rChannels[i] = std::move(rImg);
                                gChannels[i] = std::move(gImg);
                                bChannels[i] = std::move(bImg);
                                continue;
                            }
                        }
                    }

                    if (!filepath.empty() && isDrizzled) {
                        FitsIO fits;
                        rChannels[i] = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 0));
                        rWeightChannels[i] = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 1));
                        gChannels[i] = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 2));
                        gWeightChannels[i] = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 3));
                        bChannels[i] = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 4));
                        bWeightChannels[i] = std::get<GrayscaleImagePtr>(fits.readImagePatch(filepath, 0, 0, width, height, 5));
                    } else {
                        ImageVariant frame = batch->getImage(idx);
                        if (!std::holds_alternative<RGBImagePtr>(frame)) {
                            throw std::runtime_error("Inconsistent batch: mixed RGB and Grayscale frames");
                        }
                        auto rgb = std::get<RGBImagePtr>(frame);
                        rChannels[i] = rgb->r();
                        gChannels[i] = rgb->g();
                        bChannels[i] = rgb->b();
                    }
                } catch (const std::exception& e) {
                    #pragma omp critical
                    {
                        if (errorMsg.empty()) errorMsg = e.what();
                    }
                }
            }
            const qint64 totalIoMs = ioTimer.elapsed();
            if (!errorMsg.empty()) throw std::runtime_error(errorMsg);
            Logger::info("Stacking", QString("Loaded %1 RGB frames into RAM in %2 ms.").arg(numSelected).arg(totalIoMs));

            QElapsedTimer stackTimer;
            stackTimer.start();
            QElapsedTimer chanTimer;
            GrayscaleImagePtr rejLowR, rejHighR, rejLowG, rejHighG, rejLowB, rejHighB;
            chanTimer.start();
            auto stackedR = stackChannels(rChannels, rWeightChannels, frameWeights, coeffAR, coeffBR, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                          [progress](int p) { if (progress) progress(p / 3); },
                                          outputRejectionMaps ? &rejLowR : nullptr, outputRejectionMaps ? &rejHighR : nullptr);
            Logger::info("Stacking", QString("[1/3] Stacked R channel in %1 ms").arg(chanTimer.restart()));
            auto stackedG = stackChannels(gChannels, gWeightChannels, frameWeights, coeffAG, coeffBG, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                          [progress](int p) { if (progress) progress(33 + p / 3); },
                                          outputRejectionMaps ? &rejLowG : nullptr, outputRejectionMaps ? &rejHighG : nullptr);
            Logger::info("Stacking", QString("[2/3] Stacked G channel in %1 ms").arg(chanTimer.restart()));
            auto stackedB = stackChannels(bChannels, bWeightChannels, frameWeights, coeffAB, coeffBB, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh,
                                          [progress](int p) { if (progress) progress(66 + p / 3); },
                                          outputRejectionMaps ? &rejLowB : nullptr, outputRejectionMaps ? &rejHighB : nullptr);
            Logger::info("Stacking", QString("[3/3] Stacked B channel in %1 ms").arg(chanTimer.elapsed()));
            const qint64 totalStackMs = stackTimer.elapsed();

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
            Logger::success("Stacking", QString("Finished RAM stacking of %1 frames in %2 ms (stats: %3 ms, I/O: %4 ms, stack: %5 ms). Registered output master: %6")
                            .arg(numSelected).arg(totalTimer.elapsed())
                            .arg(statsMs).arg(totalIoMs).arg(totalStackMs)
                            .arg(QString::fromStdString(outputName)));
        } else {
            std::vector<GrayscaleImagePtr> channels(numSelected);
            std::vector<GrayscaleImagePtr> weightChannels;
            if (isDrizzled) {
                weightChannels.resize(numSelected);
            }

            std::string errorMsg;
            #pragma omp parallel for schedule(dynamic)
            for (int i = 0; i < numSelected; ++i) {
                if (!errorMsg.empty()) continue;
                try {
                    const int idx = selectedIndices[i];
                    const std::string& filepath = selectedFilepaths[i];

                    if (rawLayouts[i].valid) {
                        auto gImg = std::make_shared<GrayscaleImage>(width, height);
                        if (isDrizzled) {
                            auto gW = std::make_shared<GrayscaleImage>(width, height);
                            std::vector<float*> dsts = { gImg->buffer()->data(), gW->buffer()->data() };
                            if (FitsIO::readRawStripPlanes(rawLayouts[i], filepath, 0, height, grayDrizzlePlanes, dsts)) {
                                channels[i] = std::move(gImg);
                                weightChannels[i] = std::move(gW);
                                continue;
                            }
                        } else {
                            std::vector<float*> dsts = { gImg->buffer()->data() };
                            if (FitsIO::readRawStripPlanes(rawLayouts[i], filepath, 0, height, grayPlanes, dsts)) {
                                channels[i] = std::move(gImg);
                                continue;
                            }
                        }
                    }

                    ImageVariant frame;
                    if (!filepath.empty() && isDrizzled) {
                        FitsIO fits;
                        frame = fits.readImagePatch(filepath, 0, 0, width, height, 0);
                        ImageVariant weightVar = fits.readImagePatch(filepath, 0, 0, width, height, 1);
                        weightChannels[i] = std::get<GrayscaleImagePtr>(weightVar);
                    } else {
                        frame = batch->getImage(idx);
                    }

                    if (!std::holds_alternative<GrayscaleImagePtr>(frame)) {
                        throw std::runtime_error("Inconsistent batch: mixed RGB and Grayscale frames");
                    }
                    channels[i] = std::get<GrayscaleImagePtr>(frame);
                } catch (const std::exception& e) {
                    #pragma omp critical
                    {
                        if (errorMsg.empty()) errorMsg = e.what();
                    }
                }
            }
            const qint64 totalIoMs = ioTimer.elapsed();
            if (!errorMsg.empty()) throw std::runtime_error(errorMsg);
            Logger::info("Stacking", QString("Loaded %1 Grayscale frames into RAM in %2 ms.").arg(numSelected).arg(totalIoMs));

            QElapsedTimer stackTimer;
            stackTimer.start();
            GrayscaleImagePtr rejLowGray, rejHighGray;
            auto stackedGray = stackChannels(channels, weightChannels, frameWeights, coeffAG, coeffBG, method, rejection, sigmaLow, sigmaHigh, quantileLow, quantileHigh, progress,
                                             outputRejectionMaps ? &rejLowGray : nullptr, outputRejectionMaps ? &rejHighGray : nullptr);
            const qint64 totalStackMs = stackTimer.elapsed();

            stackedGray->setMetadata(coalesced);
            workspace.registerElement(outputName, stackedGray, visible);
            if (outputRejectionMaps) {
                rejLowGray->setMetadata(coalesced);
                rejHighGray->setMetadata(coalesced);
                workspace.registerElement(outputName + "_rejection_low", rejLowGray, visible);
                workspace.registerElement(outputName + "_rejection_high", rejHighGray, visible);
            }
            Logger::success("Stacking", QString("Finished RAM stacking of %1 frames in %2 ms (stats: %3 ms, I/O: %4 ms, stack: %5 ms). Registered output master: %6")
                            .arg(numSelected).arg(totalTimer.elapsed())
                            .arg(statsMs).arg(totalIoMs).arg(totalStackMs)
                            .arg(QString::fromStdString(outputName)));
        }
    }
}

} // namespace blastro
