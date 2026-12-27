/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 */

#include "BackgroundExtractor.h"
#include "core/MathUtils.h"
#include <cmath>
#include <random>
#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <iostream>
#include "core/Logger.h"

namespace blastro {

struct FitPoint {
    double x_norm;
    double y_norm;
    double z;
};

static std::vector<double> getPolynomialTerms(double x, double y, int order) {
    std::vector<double> terms;
    for (int i = 0; i <= order; ++i) {
        for (int j = 0; j <= order; ++j) {
            if (i + j <= order) {
                terms.push_back(std::pow(x, i) * std::pow(y, j));
            }
        }
    }
    return terms;
}

static bool getGlobalStats(GrayscaleImagePtr img, double& median, double& sn) {
    if (!img) return false;
    int w = img->width();
    int h = img->height();
    int numPixels = w * h;
    const float* data = img->buffer()->data();
    MathUtils::estimateImageStats(data, numPixels, median, sn, 2000);
    return true;
}

static constexpr int kDefaultLocalPatchRadius = 15;

static int effectivePatchRadius(int w, int h) {
    return std::min(kDefaultLocalPatchRadius, std::max(2, std::min(w, h) / 16));
}

static bool getLocalPatchMedian(GrayscaleImagePtr img, int cx, int cy, int patchRadius, double& median) {
    int w = img->width();
    int h = img->height();
    const float* data = img->buffer()->data();
    std::vector<float> patchValues;
    patchValues.reserve((2 * patchRadius + 1) * (2 * patchRadius + 1));
    for (int dy = -patchRadius; dy <= patchRadius; ++dy) {
        int py = cy + dy;
        if (py < 0 || py >= h) continue;
        const long rowOffset = static_cast<long>(py) * w;
        for (int dx = -patchRadius; dx <= patchRadius; ++dx) {
            int px = cx + dx;
            if (px >= 0 && px < w) {
                float val = data[rowOffset + px];
                if (!std::isnan(val)) {
                    patchValues.push_back(val);
                }
            }
        }
    }
    if (patchValues.empty()) return false;
    median = MathUtils::computeMedian(patchValues);
    return true;
}

static bool getLocalPatchStats(GrayscaleImagePtr img, int cx, int cy, int patchRadius, double& median, double& sn) {
    int w = img->width();
    int h = img->height();
    const float* data = img->buffer()->data();
    std::vector<float> patchValues;
    patchValues.reserve((2 * patchRadius + 1) * (2 * patchRadius + 1));
    for (int dy = -patchRadius; dy <= patchRadius; ++dy) {
        int py = cy + dy;
        if (py < 0 || py >= h) continue;
        const long rowOffset = static_cast<long>(py) * w;
        for (int dx = -patchRadius; dx <= patchRadius; ++dx) {
            int px = cx + dx;
            if (px >= 0 && px < w) {
                float val = data[rowOffset + px];
                if (!std::isnan(val)) {
                    patchValues.push_back(val);
                }
            }
        }
    }
    if (patchValues.empty()) return false;
    median = MathUtils::computeMedian(patchValues);
    sn = MathUtils::computeRousseeuwSn(patchValues);
    return true;
}

static void updateHuberWeights(const std::vector<double>& residuals,
                               double huberDelta,
                               std::vector<double>& weights) {
    const size_t n = residuals.size();
    if (n == 0) return;

    std::vector<float> absRes(n);
    for (size_t i = 0; i < n; ++i) {
        absRes[i] = static_cast<float>(std::abs(residuals[i]));
    }
    // Scale-normalized Huber threshold: huberDelta is in units of robust residual sigma (1.4826 * MAD).
    const double mad = MathUtils::computeMedian(absRes);
    const double resScale = std::max(1.4826 * mad, 1e-7);
    const double threshold = huberDelta * resScale;

    for (size_t i = 0; i < n; ++i) {
        const double r = std::abs(residuals[i]);
        if (r <= threshold) {
            weights[i] = 1.0;
        } else {
            weights[i] = threshold / r;
        }
    }
}

std::vector<std::pair<double, double>> BackgroundExtractor::generateGridPoints(
    GrayscaleImagePtr img,
    int cols,
    int rows,
    double maxDeviation,
    double maxStructure
) {
    std::vector<std::pair<double, double>> pts;
    if (!img || cols <= 0 || rows <= 0) return pts;
    int w = img->width();
    int h = img->height();
    if (w <= 0 || h <= 0) return pts;

    double globalMedian = 0.0, globalSn = 0.0;
    if (!getGlobalStats(img, globalMedian, globalSn)) {
        return pts;
    }

    const int patchRadius = effectivePatchRadius(w, h);
    constexpr double kSampleWidth = static_cast<double>(2 * kDefaultLocalPatchRadius + 1); // 31 px

    // Allow edge samples to reach ~1 sample width from each border (clamped on small images).
    double marginX = std::min(kSampleWidth, w * 0.08);
    double marginY = std::min(kSampleWidth, h * 0.08);
    double stepX = (cols > 1) ? ((w - 2.0 * marginX) / (cols - 1)) : 0.0;
    double stepY = (rows > 1) ? ((h - 2.0 * marginY) / (rows - 1)) : 0.0;

    for (int r = 0; r < rows; ++r) {
        for (int c = 0; c < cols; ++c) {
            double x = (cols > 1) ? (marginX + c * stepX) : (w * 0.5);
            double y = (rows > 1) ? (marginY + r * stepY) : (h * 0.5);

            double localMedian = 0.0, localSn = 0.0;
            if (getLocalPatchStats(img, static_cast<int>(std::round(x)), static_cast<int>(std::round(y)), patchRadius, localMedian, localSn)) {
                double thresholdVal = globalMedian + maxDeviation * globalSn;
                if (localMedian > thresholdVal) {
                    continue; // Exclude
                }
                if (localSn > maxStructure * globalSn) {
                    continue; // Exclude
                }
            } else {
                continue; // Exclude if patch has no valid data
            }

            pts.push_back({x, y});
        }
    }
    return pts;
}

std::vector<std::pair<double, double>> BackgroundExtractor::generateGridPointsRGB(
    RGBImagePtr img,
    int cols,
    int rows,
    double maxDeviation,
    double maxStructure
) {
    if (!img || !img->r() || !img->g() || !img->b()) return {};
    const int w = img->width();
    const int h = img->height();
    const long numPixels = static_cast<long>(w) * h;

    auto lum = std::make_shared<GrayscaleImage>(w, h);
    const float* rData = img->r()->buffer()->data();
    const float* gData = img->g()->buffer()->data();
    const float* bData = img->b()->buffer()->data();
    float* lData = lum->buffer()->data();

    #pragma omp parallel for
    for (long i = 0; i < numPixels; ++i) {
        float r = rData[i];
        float g = gData[i];
        float b = bData[i];
        float sum = 0.0f;
        int cnt = 0;
        if (!std::isnan(r)) { sum += r; ++cnt; }
        if (!std::isnan(g)) { sum += g; ++cnt; }
        if (!std::isnan(b)) { sum += b; ++cnt; }
        lData[i] = (cnt > 0) ? (sum / cnt) : std::numeric_limits<float>::quiet_NaN();
    }

    return generateGridPoints(lum, cols, rows, maxDeviation, maxStructure);
}

GrayscaleImagePtr BackgroundExtractor::extractGrayscale(GrayscaleImagePtr src,
                                                       int order,
                                                       int gridSize,
                                                       double huberDelta,
                                                       bool normalize,
                                                       ProgressCallback progress,
                                                       int progressStart,
                                                       int progressEnd,
                                                       const std::string& method,
                                                       double rbfSmoothing,
                                                       const std::vector<std::pair<double, double>>& customControlPoints,
                                                       double maxDeviation,
                                                       double maxStructure,
                                                       const std::string& imageName,
                                                       const std::string& correctionMode,
                                                       std::vector<double>* outSampleWeights) {
    if (!src) return nullptr;

    const bool isDivision = (correctionMode == "Division" || correctionMode == "division" ||
                             correctionMode == "Divide"   || correctionMode == "divide");
    std::string prefix = imageName.empty() ? "" : "[" + imageName + "] ";

    int w = src->width();
    int h = src->height();
    int numPixels = w * h;
    const float* data = src->buffer()->data();
    const int patchRadius = effectivePatchRadius(w, h);

    std::vector<std::pair<double, double>> sourcePts =
        !customControlPoints.empty() ? customControlPoints : src->buffer()->bgeControlPoints();
    if (!sourcePts.empty()) {
        if (progress) progress(progressStart + (progressEnd - progressStart) * 10 / 100);
        Logger::info("BackgroundExtraction", QString("%1Using %2 control points for background fitting...").arg(QString::fromStdString(prefix)).arg(sourcePts.size()));
    } else {
        if (progress) progress(progressStart + (progressEnd - progressStart) * 5 / 100);
        Logger::info("BackgroundExtraction", QString("%1Auto-generating sample grid of size %2x%2...").arg(QString::fromStdString(prefix)).arg(gridSize));
        sourcePts = generateGridPoints(src, gridSize, gridSize, maxDeviation, maxStructure);
    }

    std::vector<FitPoint> samples;
    std::vector<size_t> sampleToSourceIdx;
    samples.reserve(sourcePts.size());
    sampleToSourceIdx.reserve(sourcePts.size());

    for (size_t k = 0; k < sourcePts.size(); ++k) {
        const auto& pt = sourcePts[k];
        int cx = static_cast<int>(std::round(pt.first));
        int cy = static_cast<int>(std::round(pt.second));
        if (cx < 0 || cx >= w || cy < 0 || cy >= h) {
            continue; // Out of bounds -> unused (weight 0.0)
        }
        double zVal = std::numeric_limits<double>::quiet_NaN();
        if (getLocalPatchMedian(src, cx, cy, patchRadius, zVal) && !std::isnan(zVal)) {
            FitPoint fpt;
            fpt.x_norm = (2.0 * pt.first - w) / w;
            fpt.y_norm = (2.0 * pt.second - h) / h;
            fpt.z = zVal;
            samples.push_back(fpt);
            sampleToSourceIdx.push_back(k);
        }
    }

    if (samples.empty()) {
        if (outSampleWeights) {
            outSampleWeights->assign(sourcePts.size(), 0.0);
        }
        throw std::runtime_error("No valid background sample points found");
    }
    Logger::info("BackgroundExtraction", QString("%1Selected %2 sample points for robust fitting (grid_size = %3, patch_radius = %4).")
                 .arg(QString::fromStdString(prefix)).arg(samples.size()).arg(gridSize).arg(patchRadius));

    std::vector<double> finalWeights(samples.size(), 1.0);

    auto outBuffer = std::make_shared<ImageBuffer>(w, h);
    float* outData = outBuffer->data();

    double minSafeBkg = 1e-5;
    if (isDivision) {
        std::vector<float> posZ;
        posZ.reserve(samples.size());
        for (const auto& s : samples) {
            if (s.z > 0.0) posZ.push_back(static_cast<float>(s.z));
        }
        if (!posZ.empty()) {
            double medSample = MathUtils::computeMedian(posZ);
            minSafeBkg = std::max(1e-5, medSample * 0.01);
        }
    }

    if (method == "RBF") {
        Logger::info("BackgroundExtraction", QString("%1Solving robust Thin Plate Spline RBF fit (%2 centers, smoothing = %3)...")
                     .arg(QString::fromStdString(prefix)).arg(samples.size()).arg(rbfSmoothing));

        int n = samples.size();
        int m = n + 3;
        std::vector<double> weights(n, 1.0);
        std::vector<double> rbfCoeffs(m, 0.0);

        const int maxIRLSIterations = 8;
        for (int iter = 0; iter < maxIRLSIterations; ++iter) {
            if (progress) {
                int stepProgress = progressStart + (progressEnd - progressStart) * (20 + 5 * iter) / 100;
                progress(stepProgress);
            }

            std::vector<double> A(m * m, 0.0);
            std::vector<double> B(m, 0.0);

            for (int i = 0; i < n; ++i) {
                for (int j = 0; j < n; ++j) {
                    double dx = samples[i].x_norm - samples[j].x_norm;
                    double dy = samples[i].y_norm - samples[j].y_norm;
                    double r2 = dx*dx + dy*dy;
                    double val = 0.0;
                    if (r2 > 0.0) {
                        val = 0.5 * r2 * std::log(r2);
                    }
                    A[i * m + j] = val;
                }

                double reg = rbfSmoothing;
                if (weights[i] > 1e-6) {
                    reg /= weights[i];
                } else {
                    reg = 1e6;
                }
                A[i * m + i] += reg;
            }

            for (int i = 0; i < n; ++i) {
                double xi = samples[i].x_norm;
                double yi = samples[i].y_norm;

                A[i * m + n] = 1.0;
                A[i * m + n + 1] = xi;
                A[i * m + n + 2] = yi;

                A[n * m + i] = 1.0;
                A[(n + 1) * m + i] = xi;
                A[(n + 2) * m + i] = yi;
            }

            for (int i = 0; i < n; ++i) {
                B[i] = samples[i].z;
            }

            auto nextCoeffs = MathUtils::solveGaussianElimination(A, B, m);
            if (nextCoeffs.empty()) {
                Logger::warning("BackgroundExtraction", QString("%1RBF IRLS Iteration %2: Linear system solve failed, stopping early.").arg(QString::fromStdString(prefix)).arg(iter + 1));
                break;
            }
            rbfCoeffs = nextCoeffs;

            std::vector<double> residuals(n, 0.0);
            for (int i = 0; i < n; ++i) {
                double xi = samples[i].x_norm;
                double yi = samples[i].y_norm;

                double fitVal = rbfCoeffs[n] + rbfCoeffs[n + 1] * xi + rbfCoeffs[n + 2] * yi;
                for (int j = 0; j < n; ++j) {
                    double dx = xi - samples[j].x_norm;
                    double dy = yi - samples[j].y_norm;
                    double r2 = dx*dx + dy*dy;
                    if (r2 > 0.0) {
                        fitVal += rbfCoeffs[j] * 0.5 * r2 * std::log(r2);
                    }
                }
                residuals[i] = samples[i].z - fitVal;
            }
            updateHuberWeights(residuals, huberDelta, weights);
        }
        finalWeights = weights;

        if (progress) progress(progressStart + (progressEnd - progressStart) * 65 / 100);
        Logger::info("BackgroundExtraction", QString("%1Evaluating RBF background model and performing %2...")
                     .arg(QString::fromStdString(prefix))
                     .arg(isDivision ? "division" : "subtraction"));

        std::vector<double> x_norms(w);
        for (int x = 0; x < w; ++x) x_norms[x] = (2.0 * x - w) / w;

        double c0 = rbfCoeffs[n];
        double c1 = rbfCoeffs[n + 1];
        double c2 = rbfCoeffs[n + 2];

        std::vector<double> sx(n), sy(n), half_coeffs(n);
        for (int i = 0; i < n; ++i) {
            sx[i] = samples[i].x_norm;
            sy[i] = samples[i].y_norm;
            half_coeffs[i] = rbfCoeffs[i] * 0.5;
        }

        constexpr int LUT_SIZE = 1048576;
        constexpr double MAX_R2 = 8.0;
        constexpr double R2_LUT_MULT = (LUT_SIZE - 1) / MAX_R2;
        std::vector<double> r2_log_lut(LUT_SIZE);
        for (int i = 0; i < LUT_SIZE; ++i) {
            double r2 = i * MAX_R2 / (LUT_SIZE - 1);
            r2_log_lut[i] = (r2 > 0.0) ? r2 * std::log(r2) : 0.0;
        }

        #pragma omp parallel
        {
            std::vector<double> dy2(n);
            #pragma omp for
            for (int y = 0; y < h; ++y) {
                double y_norm = (2.0 * y - h) / h;
                for (int i = 0; i < n; ++i) {
                    double dy = y_norm - sy[i];
                    dy2[i] = dy * dy;
                }
                for (int x = 0; x < w; ++x) {
                    double x_norm = x_norms[x];
                    double bkgVal = c0 + c1 * x_norm + c2 * y_norm;
                    for (int i = 0; i < n; ++i) {
                        double dx = x_norm - sx[i];
                        double r2 = dx * dx + dy2[i];
                        int idx = static_cast<int>(r2 * R2_LUT_MULT);
                        if (idx >= 0 && idx < LUT_SIZE) {
                            bkgVal += half_coeffs[i] * r2_log_lut[idx];
                        } else if (r2 > 0.0) {
                            bkgVal += half_coeffs[i] * r2 * std::log(r2);
                        }
                    }
                    float srcVal = data[y * w + x];
                    if (std::isnan(srcVal)) {
                        outData[y * w + x] = srcVal;
                    } else if (isDivision) {
                        outData[y * w + x] = static_cast<float>(srcVal / std::max(bkgVal, minSafeBkg));
                    } else {
                        outData[y * w + x] = srcVal - static_cast<float>(bkgVal);
                    }
                }
            }
        }
    } else {
        int numTerms = 0;
        for (int i = 0; i <= order; ++i) {
            for (int j = 0; j <= order; ++j) {
                if (i + j <= order) numTerms++;
            }
        }

        Logger::info("BackgroundExtraction", QString("%1Solving robust 2D polynomial surface fit (order = %2, %3 terms)...").arg(QString::fromStdString(prefix)).arg(order).arg(numTerms));
        std::vector<double> coeffs(numTerms, 0.0);
        std::vector<double> weights(samples.size(), 1.0);

        const int maxIRLSIterations = 8;
        for (int iter = 0; iter < maxIRLSIterations; ++iter) {
            if (progress) {
                int stepProgress = progressStart + (progressEnd - progressStart) * (20 + 5 * iter) / 100;
                progress(stepProgress);
            }

            std::vector<double> A(numTerms * numTerms, 0.0);
            std::vector<double> B(numTerms, 0.0);

            for (int i = 0; i < numTerms; ++i) {
                A[i * numTerms + i] = 1e-6; 
            }

            for (size_t p = 0; p < samples.size(); ++p) {
                const auto& pt = samples[p];
                double wVal = weights[p];
                std::vector<double> terms = getPolynomialTerms(pt.x_norm, pt.y_norm, order);

                for (int i = 0; i < numTerms; ++i) {
                    for (int j = 0; j < numTerms; ++j) {
                        A[i * numTerms + j] += terms[i] * terms[j] * wVal;
                    }
                    B[i] += terms[i] * pt.z * wVal;
                }
            }

            auto nextCoeffs = MathUtils::solveCholesky(A, B, numTerms);
            if (nextCoeffs.empty()) {
                Logger::warning("BackgroundExtraction", QString("%1IRLS Iteration %2: Cholesky decomposition failed or became unstable, stopping early.").arg(QString::fromStdString(prefix)).arg(iter + 1));
                break; 
            }
            coeffs = nextCoeffs;

            std::vector<double> residuals(samples.size(), 0.0);
            for (size_t p = 0; p < samples.size(); ++p) {
                const auto& pt = samples[p];
                std::vector<double> terms = getPolynomialTerms(pt.x_norm, pt.y_norm, order);
                double fitVal = 0.0;
                for (int i = 0; i < numTerms; ++i) {
                    fitVal += terms[i] * coeffs[i];
                }
                residuals[p] = pt.z - fitVal;
            }
            updateHuberWeights(residuals, huberDelta, weights);
        }
        finalWeights = weights;

        if (progress) progress(progressStart + (progressEnd - progressStart) * 65 / 100);
        Logger::info("BackgroundExtraction", QString("%1Evaluating background model and performing %2...")
                     .arg(QString::fromStdString(prefix))
                     .arg(isDivision ? "division" : "subtraction"));

        std::vector<std::vector<double>> x_pows(w, std::vector<double>(order + 1, 1.0));
        for (int x = 0; x < w; ++x) {
            double x_norm = (2.0 * x - w) / w;
            for (int i = 1; i <= order; ++i) {
                x_pows[x][i] = x_pows[x][i - 1] * x_norm;
            }
        }

        #pragma omp parallel
        {
            std::vector<double> y_pow(order + 1, 1.0);
            #pragma omp for
            for (int y = 0; y < h; ++y) {
                double y_norm = (2.0 * y - h) / h;
                for (int j = 1; j <= order; ++j) {
                    y_pow[j] = y_pow[j - 1] * y_norm;
                }

                for (int x = 0; x < w; ++x) {
                    double bkgVal = 0.0;
                    int k = 0;
                    for (int i = 0; i <= order; ++i) {
                        double xp = x_pows[x][i];
                        for (int j = 0; j <= order - i; ++j) {
                            bkgVal += coeffs[k++] * xp * y_pow[j];
                        }
                    }
                    float srcVal = data[y * w + x];
                    if (std::isnan(srcVal)) {
                        outData[y * w + x] = srcVal;
                    } else if (isDivision) {
                        outData[y * w + x] = static_cast<float>(srcVal / std::max(bkgVal, minSafeBkg));
                    } else {
                        outData[y * w + x] = srcVal - static_cast<float>(bkgVal);
                    }
                }
            }
        }
    }

    if (normalize) {
        if (progress) progress(progressStart + (progressEnd - progressStart) * 85 / 100);
        
        std::vector<float> inSample;
        std::vector<float> outSample;
        inSample.reserve(100000);
        outSample.reserve(100000);
        int stride = std::max(1, numPixels / 100000);
        for (int i = 0; i < numPixels; i += stride) {
            if (!std::isnan(data[i])) {
                inSample.push_back(data[i]);
            }
            if (!std::isnan(outData[i])) {
                outSample.push_back(outData[i]);
            }
        }
        if (!inSample.empty() && !outSample.empty()) {
            double medianIn = MathUtils::computeMedian(inSample);
            double medianOut = MathUtils::computeMedian(outSample);
            if (isDivision) {
                if (std::abs(medianOut) > 1e-9) {
                    float restoreScale = static_cast<float>(medianIn / medianOut);
                    Logger::info("BackgroundExtraction", QString("%1Normalized (Division): median_in=%2, median_out=%3, scale=%4")
                                 .arg(QString::fromStdString(prefix)).arg(medianIn).arg(medianOut).arg(restoreScale));
                    #pragma omp parallel for
                    for (int i = 0; i < numPixels; ++i) {
                        outData[i] *= restoreScale;
                    }
                }
            } else {
                float restoreOffset = static_cast<float>(medianIn - medianOut);
                Logger::info("BackgroundExtraction", QString("%1Normalized: median_in=%2, median_out=%3, offset=%4")
                             .arg(QString::fromStdString(prefix)).arg(medianIn).arg(medianOut).arg(restoreOffset));
                #pragma omp parallel for
                for (int i = 0; i < numPixels; ++i) {
                    outData[i] += restoreOffset;
                }
            }
        }
    }

    if (outSampleWeights) {
        outSampleWeights->assign(sourcePts.size(), 0.0);
        for (size_t p = 0; p < sampleToSourceIdx.size(); ++p) {
            (*outSampleWeights)[sampleToSourceIdx[p]] = finalWeights[p];
        }
    }

    if (progress) progress(progressEnd);
    return std::make_shared<GrayscaleImage>(outBuffer);
}

RGBImagePtr BackgroundExtractor::extractRGB(RGBImagePtr src,
                                            int order,
                                            int gridSize,
                                            double huberDelta,
                                            bool normalize,
                                            ProgressCallback progress,
                                            const std::string& method,
                                            double rbfSmoothing,
                                            const std::vector<std::pair<double, double>>& customControlPoints,
                                            double maxDeviation,
                                            double maxStructure,
                                            const std::string& imageName,
                                            const std::string& correctionMode,
                                            std::vector<double>* outSampleWeights) {
    if (!src) return nullptr;

    GrayscaleImagePtr extR, extG, extB;
    std::vector<double> wR, wG, wB;
    std::vector<double>* pWR = outSampleWeights ? &wR : nullptr;
    std::vector<double>* pWG = outSampleWeights ? &wG : nullptr;
    std::vector<double>* pWB = outSampleWeights ? &wB : nullptr;

    #pragma omp parallel sections
    {
        #pragma omp section
        {
            extR = extractGrayscale(src->r(), order, gridSize, huberDelta, normalize, nullptr, 0, 100, method, rbfSmoothing, customControlPoints, maxDeviation, maxStructure, imageName.empty() ? "Red" : imageName + " [Red]", correctionMode, pWR);
        }
        #pragma omp section
        {
            extG = extractGrayscale(src->g(), order, gridSize, huberDelta, normalize, nullptr, 0, 100, method, rbfSmoothing, customControlPoints, maxDeviation, maxStructure, imageName.empty() ? "Green" : imageName + " [Green]", correctionMode, pWG);
        }
        #pragma omp section
        {
            extB = extractGrayscale(src->b(), order, gridSize, huberDelta, normalize, nullptr, 0, 100, method, rbfSmoothing, customControlPoints, maxDeviation, maxStructure, imageName.empty() ? "Blue" : imageName + " [Blue]", correctionMode, pWB);
        }
    }

    if (outSampleWeights) {
        const size_t n = std::min({wR.size(), wG.size(), wB.size()});
        outSampleWeights->resize(n);
        for (size_t i = 0; i < n; ++i) {
            // Surface the minimum weight across R, G, B so a point ignored or downweighted
            // in any single channel (e.g. OIII in G/B) is clearly highlighted.
            (*outSampleWeights)[i] = std::min({wR[i], wG[i], wB[i]});
        }
    }

    if (progress) progress(100);
    return std::make_shared<RGBImage>(extR, extG, extB);
}

} // namespace blastro
