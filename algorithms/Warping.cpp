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

#include "algorithms/Warping.h"
#include <cmath>
#include <cctype>
#include <limits>
#include <algorithm>
#include <omp.h>

namespace blastro {

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

inline double lanczosKernel(double x, double a) {
    if (x == 0.0) return 1.0;
    if (std::abs(x) >= a) return 0.0;
    double pix = M_PI * x;
    return a * std::sin(pix) * std::sin(pix / a) / (pix * pix);
}

inline double bicubicKernel(double x) {
    double absX = std::abs(x);
    if (absX < 1.0) {
        return 1.5 * absX * absX * absX - 2.5 * absX * absX + 1.0;
    } else if (absX < 2.0) {
        return -0.5 * absX * absX * absX + 2.5 * absX * absX - 4.0 * absX + 2.0;
    }
    return 0.0;
}

GrayscaleImagePtr Warping::warpGrayscale(GrayscaleImagePtr src,
                                        const std::array<double, 6>& transform,
                                        double drizzleScale,
                                        const std::string& interpolation) {
    if (!src) return nullptr;

    int w_in = src->width();
    int h_in = src->height();

    int w_out = std::round(w_in * drizzleScale);
    int h_out = std::round(h_in * drizzleScale);

    auto outBuffer = std::make_shared<ImageBuffer>(w_out, h_out);
    float* outData = outBuffer->data();
    const float* inData = src->buffer()->data();

    double a = transform[0];
    double b = transform[1];
    double tx = transform[2];
    double c = transform[3];
    double d = transform[4];
    double ty = transform[5];

    double det = a * d - b * c;
    double inv_a = 1.0, inv_b = 0.0, inv_tx = 0.0;
    double inv_c = 0.0, inv_d = 1.0, inv_ty = 0.0;

    if (std::abs(det) > 1e-9) {
        double inv_det = 1.0 / det;
        inv_a = d * inv_det;
        inv_b = -b * inv_det;
        inv_tx = (-d * tx + b * ty) * inv_det;
        inv_c = -c * inv_det;
        inv_d = a * inv_det;
        inv_ty = (c * tx - a * ty) * inv_det;
    }

    // Parallelize pixel warping with OpenMP
    #pragma omp parallel for
    for (int y_out = 0; y_out < h_out; ++y_out) {
        const double y_ref = (y_out + 0.5) / drizzleScale - 0.5;
        const long outRowOffset = static_cast<long>(y_out) * w_out;
        for (int x_out = 0; x_out < w_out; ++x_out) {
            const double x_ref = (x_out + 0.5) / drizzleScale - 0.5;

            // Backward mapping (resolving where the reference space lands in the input space)
            double x_img = inv_a * x_ref + inv_b * y_ref + inv_tx;
            double y_img = inv_c * x_ref + inv_d * y_ref + inv_ty;

            long idx_out = outRowOffset + x_out;

            if (interpolation == "lanczos3") {
                int x0 = std::floor(x_img);
                int y0 = std::floor(y_img);
                if (x0 - 2 < 0 || x0 + 3 >= w_in || y0 - 2 < 0 || y0 + 3 >= h_in) {
                    outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                } else {
                    double w_x[6], w_y[6];
                    for (int i = 0; i < 6; ++i) w_x[i] = lanczosKernel(x_img - (x0 - 2 + i), 3.0);
                    for (int j = 0; j < 6; ++j) w_y[j] = lanczosKernel(y_img - (y0 - 2 + j), 3.0);

                    double sum_val = 0.0;
                    double sum_weight = 0.0;
                    bool has_nan = false;

                    for (int j = 0; j < 6; ++j) {
                        const long pyOff = static_cast<long>(y0 - 2 + j) * w_in;
                        for (int i = 0; i < 6; ++i) {
                            int px = x0 - 2 + i;
                            float val = inData[pyOff + px];
                            if (std::isnan(val)) {
                                has_nan = true;
                                break;
                            }
                            double w = w_x[i] * w_y[j];
                            sum_val += val * w;
                            sum_weight += w;
                        }
                        if (has_nan) break;
                    }

                    if (has_nan || sum_weight <= 0.0) {
                        outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                    } else {
                        outData[idx_out] = static_cast<float>(sum_val / sum_weight);
                    }
                }
            } else if (interpolation == "lanczos4") {
                int x0 = std::floor(x_img);
                int y0 = std::floor(y_img);
                if (x0 - 3 < 0 || x0 + 4 >= w_in || y0 - 3 < 0 || y0 + 4 >= h_in) {
                    outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                } else {
                    double w_x[8], w_y[8];
                    for (int i = 0; i < 8; ++i) w_x[i] = lanczosKernel(x_img - (x0 - 3 + i), 4.0);
                    for (int j = 0; j < 8; ++j) w_y[j] = lanczosKernel(y_img - (y0 - 3 + j), 4.0);

                    double sum_val = 0.0;
                    double sum_weight = 0.0;
                    bool has_nan = false;

                    for (int j = 0; j < 8; ++j) {
                        const long pyOff = static_cast<long>(y0 - 3 + j) * w_in;
                        for (int i = 0; i < 8; ++i) {
                            int px = x0 - 3 + i;
                            float val = inData[pyOff + px];
                            if (std::isnan(val)) {
                                has_nan = true;
                                break;
                            }
                            double w = w_x[i] * w_y[j];
                            sum_val += val * w;
                            sum_weight += w;
                        }
                        if (has_nan) break;
                    }

                    if (has_nan || sum_weight <= 0.0) {
                        outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                    } else {
                        outData[idx_out] = static_cast<float>(sum_val / sum_weight);
                    }
                }
            } else if (interpolation == "bicubic") {
                int x0 = std::floor(x_img);
                int y0 = std::floor(y_img);
                if (x0 - 1 < 0 || x0 + 2 >= w_in || y0 - 1 < 0 || y0 + 2 >= h_in) {
                    outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                } else {
                    double w_x[4], w_y[4];
                    for (int i = 0; i < 4; ++i) w_x[i] = bicubicKernel(x_img - (x0 - 1 + i));
                    for (int j = 0; j < 4; ++j) w_y[j] = bicubicKernel(y_img - (y0 - 1 + j));

                    double sum_val = 0.0;
                    double sum_weight = 0.0;
                    bool has_nan = false;

                    for (int j = 0; j < 4; ++j) {
                        const long pyOff = static_cast<long>(y0 - 1 + j) * w_in;
                        for (int i = 0; i < 4; ++i) {
                            int px = x0 - 1 + i;
                            float val = inData[pyOff + px];
                            if (std::isnan(val)) {
                                has_nan = true;
                                break;
                            }
                            double w = w_x[i] * w_y[j];
                            sum_val += val * w;
                            sum_weight += w;
                        }
                        if (has_nan) break;
                    }

                    if (has_nan || sum_weight <= 0.0) {
                        outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                    } else {
                        outData[idx_out] = static_cast<float>(sum_val / sum_weight);
                    }
                }
            } else {
                // Default: Bilinear
                if (x_img < 0.0 || x_img >= w_in - 1 || y_img < 0.0 || y_img >= h_in - 1) {
                    outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                } else {
                    int x0 = std::floor(x_img);
                    int y0 = std::floor(y_img);
                    int x1 = x0 + 1;
                    int y1 = y0 + 1;

                    double u = x_img - x0;
                    double v = y_img - y0;

                    const long row0 = static_cast<long>(y0) * w_in;
                    const long row1 = static_cast<long>(y1) * w_in;
                    float p00 = inData[row0 + x0];
                    float p10 = inData[row0 + x1];
                    float p01 = inData[row1 + x0];
                    float p11 = inData[row1 + x1];

                    if (std::isnan(p00) || std::isnan(p10) || std::isnan(p01) || std::isnan(p11)) {
                        outData[idx_out] = std::numeric_limits<float>::quiet_NaN();
                    } else {
                        double val = (1.0 - u) * (1.0 - v) * p00 +
                                     u * (1.0 - v) * p10 +
                                     (1.0 - u) * v * p01 +
                                     u * v * p11;
                        outData[idx_out] = static_cast<float>(val);
                    }
                }
            }
        }
    }

    return std::make_shared<GrayscaleImage>(outBuffer);
}

std::pair<GrayscaleImagePtr, GrayscaleImagePtr> Warping::warpDrizzleGrayscale(
    GrayscaleImagePtr src,
    const std::array<double, 6>& transform,
    double drizzleScale,
    double dropShrink) {
    if (!src) return {nullptr, nullptr};

    const int w_in = src->width();
    const int h_in = src->height();

    const int w_out = static_cast<int>(std::round(w_in * drizzleScale));
    const int h_out = static_cast<int>(std::round(h_in * drizzleScale));
    const size_t outPixels = static_cast<size_t>(w_out) * static_cast<size_t>(h_out);

    auto dataBuffer = std::make_shared<ImageBuffer>(w_out, h_out);
    auto weightBuffer = std::make_shared<ImageBuffer>(w_out, h_out);
    float* outData = dataBuffer->data();
    float* outWeight = weightBuffer->data();
    const float* inData = src->buffer()->data();

    // Initialize with 0
    std::fill(outData, outData + outPixels, 0.0f);
    std::fill(outWeight, outWeight + outPixels, 0.0f);

    const double a = transform[0];
    const double b = transform[1];
    const double tx = transform[2];
    const double c = transform[3];
    const double d = transform[4];
    const double ty = transform[5];

    const double scaleX = std::sqrt(a * a + c * c) * drizzleScale;
    const double scaleY = std::sqrt(b * b + d * d) * drizzleScale;
    const double halfDropX = scaleX * dropShrink * 0.5;
    const double halfDropY = scaleY * dropShrink * 0.5;

    auto splatRow = [&](int y_in, auto&& accumulate) {
        const long rowOffset = static_cast<long>(y_in) * w_in;
        for (int x_in = 0; x_in < w_in; ++x_in) {
            const float val = inData[rowOffset + x_in];
            if (std::isnan(val)) continue;

            // Map pixel center (x_in, y_in) to reference center, shift by +0.5 into
            // pixel-edge space [0, W] so output pixel px covers [px, px + 1] with
            // zero half-pixel offset or blur on identity transforms.
            const double x_mapped = (a * x_in + b * y_in + tx + 0.5) * drizzleScale;
            const double y_mapped = (c * x_in + d * y_in + ty + 0.5) * drizzleScale;

            const double x_min = x_mapped - halfDropX;
            const double x_max = x_mapped + halfDropX;
            const double y_min = y_mapped - halfDropY;
            const double y_max = y_mapped + halfDropY;

            const int px_min = std::max(0, static_cast<int>(std::floor(x_min)));
            const int px_max = std::min(w_out - 1, static_cast<int>(std::floor(x_max)));
            const int py_min = std::max(0, static_cast<int>(std::floor(y_min)));
            const int py_max = std::min(h_out - 1, static_cast<int>(std::floor(y_max)));

            for (int py = py_min; py <= py_max; ++py) {
                const double overlapY = std::max(0.0, std::min(y_max, py + 1.0) - std::max(y_min, static_cast<double>(py)));
                if (overlapY <= 0.0) continue;

                const long outRowOffset = static_cast<long>(py) * w_out;
                for (int px = px_min; px <= px_max; ++px) {
                    const double overlapX = std::max(0.0, std::min(x_max, px + 1.0) - std::max(x_min, static_cast<double>(px)));
                    const double overlapArea = overlapX * overlapY;
                    if (overlapArea > 0.0) {
                        accumulate(outRowOffset + px, static_cast<float>(val * overlapArea), static_cast<float>(overlapArea));
                    }
                }
            }
        }
    };

    // Forward map each input pixel to the output grid.
    // When already inside an outer OpenMP parallel region (e.g. frame-level parallelism
    // in AlignAlgorithm), skip nested parallelism and hardware atomics entirely.
    if (omp_in_parallel()) {
        auto accSerial = [&](long idx_out, float weightedVal, float area) {
            outData[idx_out] += weightedVal;
            outWeight[idx_out] += area;
        };
        for (int y_in = 0; y_in < h_in; ++y_in) {
            splatRow(y_in, accSerial);
        }
    } else {
        auto accAtomic = [&](long idx_out, float weightedVal, float area) {
            #pragma omp atomic
            outData[idx_out] += weightedVal;
            #pragma omp atomic
            outWeight[idx_out] += area;
        };
        #pragma omp parallel for
        for (int y_in = 0; y_in < h_in; ++y_in) {
            splatRow(y_in, accAtomic);
        }
    }

    return {std::make_shared<GrayscaleImage>(dataBuffer), std::make_shared<GrayscaleImage>(weightBuffer)};
}

RGBImagePtr Warping::warpRGB(RGBImagePtr src,
                             const std::array<double, 6>& transform,
                             double drizzleScale,
                             const std::string& interpolation) {
    if (!src) return nullptr;

    auto warpedR = warpGrayscale(src->r(), transform, drizzleScale, interpolation);
    auto warpedG = warpGrayscale(src->g(), transform, drizzleScale, interpolation);
    auto warpedB = warpGrayscale(src->b(), transform, drizzleScale, interpolation);

    return std::make_shared<RGBImage>(warpedR, warpedG, warpedB);
}

std::string Warping::normalizeBayerPattern(const std::string& pattern) {
    std::string cleaned;
    cleaned.reserve(pattern.size());
    for (char ch : pattern) {
        if (!std::isspace(static_cast<unsigned char>(ch)) && ch != '\'' && ch != '"') {
            cleaned.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
        }
    }
    if (cleaned == "RGGB" || cleaned == "BGGR" || cleaned == "GBRG" || cleaned == "GRBG") {
        return cleaned;
    }
    return "RGGB";
}

GrayscaleImagePtr Warping::extractCFAGreenChannel(GrayscaleImagePtr src,
                                                  const std::string& bayerPattern) {
    if (!src) return nullptr;

    const int w = src->width();
    const int h = src->height();
    const float* inData = src->buffer()->data();

    auto outBuffer = std::make_shared<ImageBuffer>(w, h);
    float* outData = outBuffer->data();

    const std::string pat = normalizeBayerPattern(bayerPattern);
    // RGGB / BGGR have G at (x + y) % 2 == 1; GBRG / GRBG have G at (x + y) % 2 == 0
    const int greenParity = (pat == "GBRG" || pat == "GRBG") ? 0 : 1;

    #pragma omp parallel for
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const long idx = static_cast<long>(y) * w + x;
            if (((x + y) & 1) == greenParity) {
                outData[idx] = inData[idx];
            } else {
                float sum = 0.0f;
                int cnt = 0;
                if (x > 0) {
                    float v = inData[idx - 1];
                    if (!std::isnan(v)) { sum += v; ++cnt; }
                }
                if (x + 1 < w) {
                    float v = inData[idx + 1];
                    if (!std::isnan(v)) { sum += v; ++cnt; }
                }
                if (y > 0) {
                    float v = inData[idx - w];
                    if (!std::isnan(v)) { sum += v; ++cnt; }
                }
                if (y + 1 < h) {
                    float v = inData[idx + w];
                    if (!std::isnan(v)) { sum += v; ++cnt; }
                }
                outData[idx] = (cnt > 0) ? (sum / static_cast<float>(cnt))
                                         : std::numeric_limits<float>::quiet_NaN();
            }
        }
    }

    auto outImg = std::make_shared<GrayscaleImage>(outBuffer);
    outImg->setMetadata(src->metadata());
    return outImg;
}

Warping::DrizzleRGBResult Warping::warpDrizzleCFA(
    GrayscaleImagePtr src,
    const std::array<double, 6>& transform,
    const std::string& bayerPattern,
    double drizzleScale,
    double dropShrink) {
    DrizzleRGBResult res;
    if (!src) return res;

    const int w_in = src->width();
    const int h_in = src->height();
    const int w_out = static_cast<int>(std::round(w_in * drizzleScale));
    const int h_out = static_cast<int>(std::round(h_in * drizzleScale));
    const size_t outPixels = static_cast<size_t>(w_out) * static_cast<size_t>(h_out);

    auto rDataBuf = std::make_shared<ImageBuffer>(w_out, h_out);
    auto rWeightBuf = std::make_shared<ImageBuffer>(w_out, h_out);
    auto gDataBuf = std::make_shared<ImageBuffer>(w_out, h_out);
    auto gWeightBuf = std::make_shared<ImageBuffer>(w_out, h_out);
    auto bDataBuf = std::make_shared<ImageBuffer>(w_out, h_out);
    auto bWeightBuf = std::make_shared<ImageBuffer>(w_out, h_out);

    float* outData[3] = { rDataBuf->data(), gDataBuf->data(), bDataBuf->data() };
    float* outWeight[3] = { rWeightBuf->data(), gWeightBuf->data(), bWeightBuf->data() };
    for (int c = 0; c < 3; ++c) {
        std::fill(outData[c], outData[c] + outPixels, 0.0f);
        std::fill(outWeight[c], outWeight[c] + outPixels, 0.0f);
    }

    // Channel map indexed by [y & 1][x & 1]: 0=R, 1=G, 2=B
    const std::string pat = normalizeBayerPattern(bayerPattern);
    int chanMap[2][2] = { {0, 1}, {1, 2} }; // RGGB default
    if (pat == "BGGR") {
        chanMap[0][0] = 2; chanMap[0][1] = 1;
        chanMap[1][0] = 1; chanMap[1][1] = 0;
    } else if (pat == "GBRG") {
        chanMap[0][0] = 1; chanMap[0][1] = 2;
        chanMap[1][0] = 0; chanMap[1][1] = 1;
    } else if (pat == "GRBG") {
        chanMap[0][0] = 1; chanMap[0][1] = 0;
        chanMap[1][0] = 2; chanMap[1][1] = 1;
    }

    const float* inData = src->buffer()->data();
    const double a = transform[0];
    const double b = transform[1];
    const double tx = transform[2];
    const double c = transform[3];
    const double d = transform[4];
    const double ty = transform[5];

    const double scaleX = std::sqrt(a * a + c * c) * drizzleScale;
    const double scaleY = std::sqrt(b * b + d * d) * drizzleScale;
    const double halfDropX = scaleX * dropShrink * 0.5;
    const double halfDropY = scaleY * dropShrink * 0.5;

    auto splatRow = [&](int y_in, auto&& accumulate) {
        const int yPhase = y_in & 1;
        const long rowOffset = static_cast<long>(y_in) * w_in;
        for (int x_in = 0; x_in < w_in; ++x_in) {
            const float val = inData[rowOffset + x_in];
            if (std::isnan(val)) continue;

            const int ch = chanMap[yPhase][x_in & 1];
            float* chData = outData[ch];
            float* chWeight = outWeight[ch];

            // Map pixel center (x_in, y_in) to reference center, shift by +0.5 into
            // pixel-edge space [0, W] so output pixel px covers [px, px + 1] with
            // zero half-pixel offset or blur on identity transforms.
            const double x_mapped = (a * x_in + b * y_in + tx + 0.5) * drizzleScale;
            const double y_mapped = (c * x_in + d * y_in + ty + 0.5) * drizzleScale;

            const double x_min = x_mapped - halfDropX;
            const double x_max = x_mapped + halfDropX;
            const double y_min = y_mapped - halfDropY;
            const double y_max = y_mapped + halfDropY;

            const int px_min = std::max(0, static_cast<int>(std::floor(x_min)));
            const int px_max = std::min(w_out - 1, static_cast<int>(std::floor(x_max)));
            const int py_min = std::max(0, static_cast<int>(std::floor(y_min)));
            const int py_max = std::min(h_out - 1, static_cast<int>(std::floor(y_max)));

            for (int py = py_min; py <= py_max; ++py) {
                const double overlapY = std::max(0.0, std::min(y_max, py + 1.0) - std::max(y_min, static_cast<double>(py)));
                if (overlapY <= 0.0) continue;

                const long outRowOffset = static_cast<long>(py) * w_out;
                for (int px = px_min; px <= px_max; ++px) {
                    const double overlapX = std::max(0.0, std::min(x_max, px + 1.0) - std::max(x_min, static_cast<double>(px)));
                    const double overlapArea = overlapX * overlapY;
                    if (overlapArea > 0.0) {
                        accumulate(chData, chWeight, outRowOffset + px,
                                   static_cast<float>(val * overlapArea), static_cast<float>(overlapArea));
                    }
                }
            }
        }
    };

    // When already inside an outer OpenMP parallel region (e.g. frame-level parallelism
    // in AlignAlgorithm), skip nested parallelism and hardware atomics entirely.
    if (omp_in_parallel()) {
        auto accSerial = [](float* chData, float* chWeight, long idx_out, float weightedVal, float area) {
            chData[idx_out] += weightedVal;
            chWeight[idx_out] += area;
        };
        for (int y_in = 0; y_in < h_in; ++y_in) {
            splatRow(y_in, accSerial);
        }
    } else {
        auto accAtomic = [](float* chData, float* chWeight, long idx_out, float weightedVal, float area) {
            #pragma omp atomic
            chData[idx_out] += weightedVal;
            #pragma omp atomic
            chWeight[idx_out] += area;
        };
        #pragma omp parallel for
        for (int y_in = 0; y_in < h_in; ++y_in) {
            splatRow(y_in, accAtomic);
        }
    }

    res.rData = std::make_shared<GrayscaleImage>(rDataBuf);
    res.rWeight = std::make_shared<GrayscaleImage>(rWeightBuf);
    res.gData = std::make_shared<GrayscaleImage>(gDataBuf);
    res.gWeight = std::make_shared<GrayscaleImage>(gWeightBuf);
    res.bData = std::make_shared<GrayscaleImage>(bDataBuf);
    res.bWeight = std::make_shared<GrayscaleImage>(bWeightBuf);
    return res;
}

} // namespace blastro
