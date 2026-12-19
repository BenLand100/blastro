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

#include "algorithms/RangeMaskAlgorithm.h"
#include "core/Preferences.h"
#include "core/Logger.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>
#include <omp.h>

namespace blastro {

namespace {

inline float clamp01(float v) {
    if (!(v >= 0.0f)) return 0.0f;
    return v > 1.0f ? 1.0f : v;
}

inline float cieLightness01(float y) {
    const float yc = clamp01(y);
    constexpr float eps = 216.0f / 24389.0f;    // (6/29)^3
    constexpr float kappa = 24389.0f / 27.0f;   // (29/3)^3
    float lStar = (yc > eps) ? (116.0f * std::cbrt(yc) - 16.0f) : (kappa * yc);
    return clamp01(lStar * 0.01f);
}

void separableGaussianBlur(const ImageBufferPtr& src, ImageBufferPtr& dst, float sigma, int threads) {
    const int w = src->width();
    const int h = src->height();
    if (w <= 0 || h <= 0) return;

    const int radius = std::clamp(static_cast<int>(std::ceil(3.0f * sigma)), 1, 150);
    const int kSize = 2 * radius + 1;
    std::vector<float> kernel(kSize);
    const float inv2s2 = 1.0f / (2.0f * sigma * sigma);
    float sum = 0.0f;
    for (int k = -radius; k <= radius; ++k) {
        float val = std::exp(-(k * k) * inv2s2);
        kernel[k + radius] = val;
        sum += val;
    }
    const float invSum = 1.0f / sum;
    for (float& kv : kernel) kv *= invSum;

    auto temp = std::make_shared<ImageBuffer>(w, h);
    const float* inData = src->data();
    float* tmpData = temp->data();
    float* outData = dst->data();

    // Horizontal pass
    #pragma omp parallel for num_threads(threads) schedule(static)
    for (int y = 0; y < h; ++y) {
        const float* rowIn = inData + static_cast<size_t>(y) * w;
        float* rowTmp = tmpData + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            float acc = 0.0f;
            for (int k = -radius; k <= radius; ++k) {
                int sx = std::clamp(x + k, 0, w - 1);
                acc += rowIn[sx] * kernel[k + radius];
            }
            rowTmp[x] = acc;
        }
    }

    // Vertical pass
    #pragma omp parallel for num_threads(threads) schedule(static)
    for (int y = 0; y < h; ++y) {
        float* rowOut = outData + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            float acc = 0.0f;
            for (int k = -radius; k <= radius; ++k) {
                int sy = std::clamp(y + k, 0, h - 1);
                acc += tmpData[static_cast<size_t>(sy) * w + x] * kernel[k + radius];
            }
            rowOut[x] = clamp01(acc);
        }
    }
}

} // namespace

RangeMaskAlgorithm::Quantity RangeMaskAlgorithm::parseQuantity(const std::string& str) {
    if (str == "lightness")  return Quantity::Lightness;
    if (str == "saturation") return Quantity::Saturation;
    if (str == "chroma")     return Quantity::Chroma;
    if (str == "hue")        return Quantity::Hue;
    if (str == "red")        return Quantity::Red;
    if (str == "green")      return Quantity::Green;
    if (str == "blue")       return Quantity::Blue;
    if (str == "gradient")   return Quantity::Gradient;
    return Quantity::Luminance;
}

std::string RangeMaskAlgorithm::quantityToString(Quantity qty) {
    switch (qty) {
        case Quantity::Luminance:  return "luminance";
        case Quantity::Lightness:  return "lightness";
        case Quantity::Saturation: return "saturation";
        case Quantity::Chroma:     return "chroma";
        case Quantity::Hue:        return "hue";
        case Quantity::Red:        return "red";
        case Quantity::Green:      return "green";
        case Quantity::Blue:       return "blue";
        case Quantity::Gradient:   return "gradient";
    }
    return "luminance";
}

bool RangeMaskAlgorithm::isRgbOnlyQuantity(Quantity qty) {
    return qty == Quantity::Saturation || qty == Quantity::Chroma ||
           qty == Quantity::Hue || qty == Quantity::Red ||
           qty == Quantity::Green || qty == Quantity::Blue;
}

ImageBufferPtr RangeMaskAlgorithm::computeQuantityBuffer(const ImageVariant& src,
                                                         Quantity qty,
                                                         int threads) {
    int numThreads = threads > 0 ? threads : Preferences::instance().getThreadCount();
    numThreads = std::max(1, numThreads);

    if (std::holds_alternative<GrayscaleImagePtr>(src)) {
        auto img = std::get<GrayscaleImagePtr>(src);
        if (!img || !img->buffer()) return nullptr;
        const int w = img->width();
        const int h = img->height();
        const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
        auto out = std::make_shared<ImageBuffer>(w, h);
        const float* in = img->buffer()->data();
        float* dst = out->data();

        if (qty == Quantity::Gradient) {
            #pragma omp parallel for num_threads(numThreads) schedule(static)
            for (int y = 0; y < h; ++y) {
                int ym = std::max(0, y - 1);
                int yp = std::min(h - 1, y + 1);
                for (int x = 0; x < w; ++x) {
                    int xm = std::max(0, x - 1);
                    int xp = std::min(w - 1, x + 1);
                    float tl = clamp01(in[static_cast<size_t>(ym) * w + xm]);
                    float tc = clamp01(in[static_cast<size_t>(ym) * w + x]);
                    float tr = clamp01(in[static_cast<size_t>(ym) * w + xp]);
                    float ml = clamp01(in[static_cast<size_t>(y) * w + xm]);
                    float mr = clamp01(in[static_cast<size_t>(y) * w + xp]);
                    float bl = clamp01(in[static_cast<size_t>(yp) * w + xm]);
                    float bc = clamp01(in[static_cast<size_t>(yp) * w + x]);
                    float br = clamp01(in[static_cast<size_t>(yp) * w + xp]);
                    float gx = -tl + tr - 2.0f * ml + 2.0f * mr - bl + br;
                    float gy = -tl - 2.0f * tc - tr + bl + 2.0f * bc + br;
                    dst[static_cast<size_t>(y) * w + x] = std::sqrt(gx * gx + gy * gy);
                }
            }
            // Normalize gradient magnitude by 99.5th percentile for robust [0, 1] scaling
            std::vector<float> samples;
            const size_t step = std::max<size_t>(1, total / 50000);
            samples.reserve(total / step + 1);
            for (size_t i = 0; i < total; i += step) {
                if (std::isfinite(dst[i])) samples.push_back(dst[i]);
            }
            float norm = 1.0f;
            if (!samples.empty()) {
                size_t pIdx = static_cast<size_t>(samples.size() * 0.995);
                if (pIdx >= samples.size()) pIdx = samples.size() - 1;
                std::nth_element(samples.begin(), samples.begin() + pIdx, samples.end());
                norm = samples[pIdx];
                if (norm <= 1e-6f) {
                    norm = *std::max_element(samples.begin(), samples.end());
                }
            }
            if (norm > 1e-6f) {
                const float invNorm = 1.0f / norm;
                #pragma omp parallel for num_threads(numThreads) schedule(static)
                for (size_t i = 0; i < total; ++i) {
                    dst[i] = clamp01(dst[i] * invNorm);
                }
            }
        } else if (qty == Quantity::Lightness) {
            #pragma omp parallel for num_threads(numThreads) schedule(static)
            for (size_t i = 0; i < total; ++i) {
                dst[i] = cieLightness01(in[i]);
            }
        } else if (qty == Quantity::Saturation || qty == Quantity::Chroma || qty == Quantity::Hue) {
            // Grayscale images have zero chroma/saturation/hue
            std::fill(dst, dst + total, 0.0f);
        } else {
            #pragma omp parallel for num_threads(numThreads) schedule(static)
            for (size_t i = 0; i < total; ++i) {
                dst[i] = clamp01(in[i]);
            }
        }
        return out;
    }

    if (std::holds_alternative<RGBImagePtr>(src)) {
        auto img = std::get<RGBImagePtr>(src);
        if (!img || !img->r() || !img->g() || !img->b()) return nullptr;
        const int w = img->width();
        const int h = img->height();
        const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
        auto out = std::make_shared<ImageBuffer>(w, h);
        const float* rPtr = img->r()->buffer()->data();
        const float* gPtr = img->g()->buffer()->data();
        const float* bPtr = img->b()->buffer()->data();
        float* dst = out->data();

        if (qty == Quantity::Gradient) {
            // Compute luminance first, then delegate to grayscale gradient
            auto lumImg = std::make_shared<GrayscaleImage>(w, h);
            float* lPtr = lumImg->buffer()->data();
            #pragma omp parallel for num_threads(numThreads) schedule(static)
            for (size_t i = 0; i < total; ++i) {
                lPtr[i] = clamp01(0.2126f * clamp01(rPtr[i]) +
                                  0.7152f * clamp01(gPtr[i]) +
                                  0.0722f * clamp01(bPtr[i]));
            }
            return computeQuantityBuffer(ImageVariant(lumImg), Quantity::Gradient, numThreads);
        }

        #pragma omp parallel for num_threads(numThreads) schedule(static)
        for (size_t i = 0; i < total; ++i) {
            const float r = clamp01(rPtr[i]);
            const float g = clamp01(gPtr[i]);
            const float b = clamp01(bPtr[i]);
            switch (qty) {
                case Quantity::Luminance:
                    dst[i] = clamp01(0.2126f * r + 0.7152f * g + 0.0722f * b);
                    break;
                case Quantity::Lightness:
                    dst[i] = cieLightness01(0.2126f * r + 0.7152f * g + 0.0722f * b);
                    break;
                case Quantity::Saturation: {
                    float maxC = std::max({r, g, b});
                    float minC = std::min({r, g, b});
                    dst[i] = (maxC > 1e-6f) ? ((maxC - minC) / maxC) : 0.0f;
                    break;
                }
                case Quantity::Chroma: {
                    float maxC = std::max({r, g, b});
                    float minC = std::min({r, g, b});
                    dst[i] = clamp01(maxC - minC);
                    break;
                }
                case Quantity::Hue: {
                    float maxC = std::max({r, g, b});
                    float minC = std::min({r, g, b});
                    float delta = maxC - minC;
                    float hVal = 0.0f;
                    if (delta > 1e-6f) {
                        if (maxC == r) {
                            hVal = (g - b) / delta;
                            if (hVal < 0.0f) hVal += 6.0f;
                        } else if (maxC == g) {
                            hVal = 2.0f + (b - r) / delta;
                        } else {
                            hVal = 4.0f + (r - g) / delta;
                        }
                        hVal /= 6.0f;
                        if (hVal >= 1.0f) hVal -= 1.0f;
                        if (hVal < 0.0f) hVal += 1.0f;
                    }
                    dst[i] = hVal;
                    break;
                }
                case Quantity::Red:
                    dst[i] = r;
                    break;
                case Quantity::Green:
                    dst[i] = g;
                    break;
                case Quantity::Blue:
                    dst[i] = b;
                    break;
                case Quantity::Gradient:
                    dst[i] = 0.0f;
                    break;
            }
        }
        return out;
    }

    return nullptr;
}

ImageBufferPtr RangeMaskAlgorithm::evaluateRangeMask(const ImageBufferPtr& quantityBuf,
                                                     const Params& params,
                                                     int threads) {
    if (!quantityBuf) return nullptr;
    int numThreads = threads > 0 ? threads : Preferences::instance().getThreadCount();
    numThreads = std::max(1, numThreads);

    const int w = quantityBuf->width();
    const int h = quantityBuf->height();
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
    auto out = std::make_shared<ImageBuffer>(w, h);

    const float* qData = quantityBuf->data();
    float* mData = out->data();

    const bool isHue = (params.quantity == Quantity::Hue);
    float lo = clamp01(params.lowerLimit);
    float hi = clamp01(params.upperLimit);
    if (!isHue && lo > hi) {
        std::swap(lo, hi);
    }
    const float fuzz = clamp01(params.fuzziness);
    const bool screening = params.screening;
    const bool invert = params.invert;

    #pragma omp parallel for num_threads(numThreads) schedule(static)
    for (size_t i = 0; i < total; ++i) {
        const float q = clamp01(qData[i]);
        float dist = 0.0f;
        if (!isHue) {
            if (q < lo) dist = lo - q;
            else if (q > hi) dist = q - hi;
        } else {
            // Circular distance on [0, 1) supporting wrap-around when lo > hi
            bool inside = (lo <= hi) ? (q >= lo && q <= hi) : (q >= lo || q <= hi);
            if (!inside) {
                float dLo = std::abs(q - lo);
                dLo = std::min(dLo, 1.0f - dLo);
                float dHi = std::abs(q - hi);
                dHi = std::min(dHi, 1.0f - dHi);
                dist = std::min(dLo, dHi);
            }
        }

        float m = 0.0f;
        if (dist <= 0.0f) {
            m = 1.0f;
        } else if (fuzz > 1e-6f && dist < fuzz) {
            float t = 1.0f - (dist / fuzz);
            m = t * t * (3.0f - 2.0f * t); // C1 smoothstep
        }

        if (screening) {
            m *= q;
        }
        if (invert) {
            m = 1.0f - m;
        }
        mData[i] = clamp01(m);
    }

    if (params.smoothness > 1e-4f) {
        auto blurred = std::make_shared<ImageBuffer>(w, h);
        separableGaussianBlur(out, blurred, params.smoothness, numThreads);
        return blurred;
    }

    return out;
}

void RangeMaskAlgorithm::execute(WorkspaceRegistry& workspace,
                                 const std::map<std::string, std::string>& config,
                                 ProgressCallback progress) {
    std::string inputName = config.count("input_name") ? config.at("input_name") : "";
    std::string outputName = config.count("output_name") ? config.at("output_name") : "";
    if (inputName.empty()) {
        throw std::runtime_error("RangeMask: missing 'input_name'.");
    }
    if (!workspace.contains(inputName)) {
        throw std::runtime_error("RangeMask: input image '" + inputName + "' not found.");
    }
    if (outputName.empty()) {
        outputName = inputName + "_mask";
    }

    WorkspaceElement elem = workspace.getElement(inputName);
    ImageVariant srcVar;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        srcVar = std::get<GrayscaleImagePtr>(elem);
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        srcVar = std::get<RGBImagePtr>(elem);
    } else {
        throw std::runtime_error("RangeMask: input '" + inputName + "' must be a single Grayscale or RGB image.");
    }

    Params p;
    if (config.count("quantity"))    p.quantity   = parseQuantity(config.at("quantity"));
    if (config.count("lower_limit")) p.lowerLimit = std::stof(config.at("lower_limit"));
    if (config.count("upper_limit")) p.upperLimit = std::stof(config.at("upper_limit"));
    if (config.count("fuzziness"))   p.fuzziness  = std::stof(config.at("fuzziness"));
    if (config.count("smoothness"))  p.smoothness = std::stof(config.at("smoothness"));
    if (config.count("screening"))   p.screening  = (config.at("screening") == "true" || config.at("screening") == "1");
    if (config.count("invert"))      p.invert     = (config.at("invert") == "true" || config.at("invert") == "1");
    int threads = -1;
    if (config.count("threads"))     threads      = std::stoi(config.at("threads"));
    bool applyAsMask = false;
    if (config.count("apply_as_mask")) {
        const auto& v = config.at("apply_as_mask");
        applyAsMask = (v == "true" || v == "1");
    }

    if (progress) progress(10);
    ImageBufferPtr qBuf = computeQuantityBuffer(srcVar, p.quantity, threads);
    if (!qBuf) {
        throw std::runtime_error("RangeMask: failed to compute quantity buffer.");
    }

    if (progress) progress(50);
    ImageBufferPtr maskBuf = evaluateRangeMask(qBuf, p, threads);
    if (!maskBuf) {
        throw std::runtime_error("RangeMask: failed to evaluate range mask.");
    }

    auto maskImg = std::make_shared<GrayscaleImage>(maskBuf);
    workspace.registerElement(outputName, maskImg, true);

    if (applyAsMask && outputName != inputName) {
        workspace.setMask(inputName, outputName, false, true, true);
    }

    if (progress) progress(100);
    Logger::info("RangeMask", QString("Created range mask '%1' from '%2' (quantity=%3, range=[%4, %5], fuzz=%6, smooth=%7)")
                 .arg(QString::fromStdString(outputName))
                 .arg(QString::fromStdString(inputName))
                 .arg(QString::fromStdString(quantityToString(p.quantity)))
                 .arg(p.lowerLimit, 0, 'f', 3)
                 .arg(p.upperLimit, 0, 'f', 3)
                 .arg(p.fuzziness, 0, 'f', 3)
                 .arg(p.smoothness, 0, 'f', 2));
}

} // namespace blastro
