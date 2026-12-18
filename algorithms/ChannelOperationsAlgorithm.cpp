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

#include "algorithms/ChannelOperationsAlgorithm.h"
#include "core/ImageBuffer.h"
#include "core/MathUtils.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <omp.h>
#include <QElapsedTimer>

namespace blastro {

static GrayscaleImagePtr cloneGray(GrayscaleImagePtr src) {
    if (!src) return nullptr;
    const int w = src->width();
    const int h = src->height();
    auto out = std::make_shared<GrayscaleImage>(w, h);
    std::memcpy(out->buffer()->data(), src->buffer()->data(),
                static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(float));
    out->setMetadata(src->metadata());
    return out;
}

GrayscaleImagePtr ChannelOperationsAlgorithm::linearFitChannel(GrayscaleImagePtr src, GrayscaleImagePtr ref) {
    if (!src || !ref) return src;
    if (src.get() == ref.get()) return cloneGray(src);

    const int w = src->width();
    const int h = src->height();
    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);

    double medSrc = 0.0, snSrc = 1.0;
    double medRef = 0.0, snRef = 1.0;
    MathUtils::estimateImageStats(src->buffer()->data(), static_cast<int>(n), medSrc, snSrc, 4000);
    MathUtils::estimateImageStats(ref->buffer()->data(), static_cast<int>(ref->width()) * ref->height(), medRef, snRef, 4000);

    const double scale = (snSrc > 1e-7 && snRef > 1e-7) ? (snRef / snSrc) : 1.0;
    const double offset = medRef - medSrc * scale;

    auto out = std::make_shared<GrayscaleImage>(w, h);
    const float* inData = src->buffer()->data();
    float* outData = out->buffer()->data();

    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < n; ++i) {
        float v = inData[i];
        outData[i] = std::isnan(v) ? v : static_cast<float>(v * scale + offset);
    }

    out->setMetadata(src->metadata());
    return out;
}

SplitRGBResult ChannelOperationsAlgorithm::splitRGB(RGBImagePtr src, bool extractLuminance) {
    if (!src) {
        throw std::runtime_error("Split RGB requires a valid RGB image");
    }

    SplitRGBResult res;
    res.r = cloneGray(src->r());
    res.g = cloneGray(src->g());
    res.b = cloneGray(src->b());
    res.r->setMetadata(src->metadata());
    res.g->setMetadata(src->metadata());
    res.b->setMetadata(src->metadata());

    if (extractLuminance) {
        const int w = src->width();
        const int h = src->height();
        const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
        res.l = std::make_shared<GrayscaleImage>(w, h);
        const float* rD = src->r()->buffer()->data();
        const float* gD = src->g()->buffer()->data();
        const float* bD = src->b()->buffer()->data();
        float* lD = res.l->buffer()->data();

        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < n; ++i) {
            float r = rD[i], g = gD[i], b = bD[i];
            if (std::isnan(r) || std::isnan(g) || std::isnan(b)) {
                lD[i] = std::numeric_limits<float>::quiet_NaN();
            } else {
                lD[i] = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            }
        }
        res.l->setMetadata(src->metadata());
    }

    return res;
}

SplitCFAResult ChannelOperationsAlgorithm::splitCFA(GrayscaleImagePtr src, const std::string& bayerPattern) {
    if (!src) {
        throw std::runtime_error("Split CFA requires a valid Grayscale Bayer image");
    }

    const int w = src->width();
    const int h = src->height();
    const int subW = w / 2;
    const int subH = h / 2;
    if (subW <= 0 || subH <= 0) {
        throw std::runtime_error("Image dimensions are too small for CFA splitting");
    }

    // Offsets (dx, dy) for R, G1, G2, B within each 2x2 Bayer cell
    int rx = 0, ry = 0, g1x = 1, g1y = 0, g2x = 0, g2y = 1, bx = 1, by = 1;
    if (bayerPattern == "BGGR") {
        bx = 0; by = 0; g1x = 1; g1y = 0; g2x = 0; g2y = 1; rx = 1; ry = 1;
    } else if (bayerPattern == "GRBG") {
        g1x = 0; g1y = 0; rx = 1; ry = 0; bx = 0; by = 1; g2x = 1; g2y = 1;
    } else if (bayerPattern == "GBRG") {
        g1x = 0; g1y = 0; bx = 1; by = 0; rx = 0; ry = 1; g2x = 1; g2y = 1;
    }

    SplitCFAResult res;
    res.r  = std::make_shared<GrayscaleImage>(subW, subH);
    res.g1 = std::make_shared<GrayscaleImage>(subW, subH);
    res.g2 = std::make_shared<GrayscaleImage>(subW, subH);
    res.b  = std::make_shared<GrayscaleImage>(subW, subH);

    const float* inData = src->buffer()->data();
    float* rOut  = res.r->buffer()->data();
    float* g1Out = res.g1->buffer()->data();
    float* g2Out = res.g2->buffer()->data();
    float* bOut  = res.b->buffer()->data();

    #pragma omp parallel for schedule(static)
    for (int sy = 0; sy < subH; ++sy) {
        const size_t row0 = static_cast<size_t>(sy * 2) * w;
        const size_t row1 = static_cast<size_t>(sy * 2 + 1) * w;
        const size_t dstRow = static_cast<size_t>(sy) * subW;
        for (int sx = 0; sx < subW; ++sx) {
            const size_t x0 = static_cast<size_t>(sx * 2);
            const size_t x1 = x0 + 1;
            rOut[dstRow + sx]  = inData[(ry == 0 ? row0 : row1) + (rx == 0 ? x0 : x1)];
            g1Out[dstRow + sx] = inData[(g1y == 0 ? row0 : row1) + (g1x == 0 ? x0 : x1)];
            g2Out[dstRow + sx] = inData[(g2y == 0 ? row0 : row1) + (g2x == 0 ? x0 : x1)];
            bOut[dstRow + sx]  = inData[(by == 0 ? row0 : row1) + (bx == 0 ? x0 : x1)];
        }
    }

    ImageMetadata meta = src->metadata();
    meta.fitsKeywords.erase("BAYERPAT");
    res.r->setMetadata(meta);
    res.g1->setMetadata(meta);
    res.g2->setMetadata(meta);
    res.b->setMetadata(meta);
    return res;
}

static void applyLuminanceAndSaturation(float* rOut, float* gOut, float* bOut,
                                        const float* lIn, size_t n,
                                        float lWeight, float saturation) {
    const bool applyL = (lIn != nullptr && lWeight > 1e-6f);
    const bool applySat = (std::abs(saturation - 1.0f) > 1e-5f);
    if (!applyL && !applySat) return;

    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < n; ++i) {
        float r = rOut[i], g = gOut[i], b = bOut[i];
        if (std::isnan(r) || std::isnan(g) || std::isnan(b)) continue;

        float y = 0.2126f * r + 0.7152f * g + 0.0722f * b;

        if (applyL) {
            float lVal = lIn[i];
            if (!std::isnan(lVal)) {
                float yTarget = (1.0f - lWeight) * y + lWeight * lVal;
                if (y > 1e-7f) {
                    float scale = yTarget / y;
                    r *= scale;
                    g *= scale;
                    b *= scale;
                } else {
                    r = g = b = yTarget;
                }
                y = yTarget;
            }
        }

        if (applySat) {
            r = y + saturation * (r - y);
            g = y + saturation * (g - y);
            b = y + saturation * (b - y);
        }

        rOut[i] = r;
        gOut[i] = g;
        bOut[i] = b;
    }
}

RGBImagePtr ChannelOperationsAlgorithm::combineLRGB(GrayscaleImagePtr r,
                                                    GrayscaleImagePtr g,
                                                    GrayscaleImagePtr b,
                                                    GrayscaleImagePtr l,
                                                    double wR,
                                                    double wG,
                                                    double wB,
                                                    double lWeight,
                                                    double saturation,
                                                    bool linearFit,
                                                    const std::string& linearFitRef) {
    if (!r || !g || !b) {
        throw std::runtime_error("LRGB Combine requires R, G, and B grayscale channels");
    }

    const int w = r->width();
    const int h = r->height();
    if (g->width() != w || g->height() != h || b->width() != w || b->height() != h) {
        throw std::runtime_error("R, G, and B channels must have identical dimensions");
    }
    if (l && (l->width() != w || l->height() != h)) {
        throw std::runtime_error("Luminance channel must match R, G, B dimensions");
    }

    GrayscaleImagePtr rUse = r;
    GrayscaleImagePtr gUse = g;
    GrayscaleImagePtr bUse = b;

    if (linearFit) {
        GrayscaleImagePtr ref = g;
        if (linearFitRef == "R") ref = r;
        else if (linearFitRef == "B") ref = b;
        else if (linearFitRef == "L" && l) ref = l;

        rUse = linearFitChannel(r, ref);
        gUse = linearFitChannel(g, ref);
        bUse = linearFitChannel(b, ref);
    }

    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    auto outR = std::make_shared<GrayscaleImage>(w, h);
    auto outG = std::make_shared<GrayscaleImage>(w, h);
    auto outB = std::make_shared<GrayscaleImage>(w, h);

    const float* rIn = rUse->buffer()->data();
    const float* gIn = gUse->buffer()->data();
    const float* bIn = bUse->buffer()->data();
    float* rOut = outR->buffer()->data();
    float* gOut = outG->buffer()->data();
    float* bOut = outB->buffer()->data();

    const float fwR = static_cast<float>(wR);
    const float fwG = static_cast<float>(wG);
    const float fwB = static_cast<float>(wB);

    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < n; ++i) {
        rOut[i] = rIn[i] * fwR;
        gOut[i] = gIn[i] * fwG;
        bOut[i] = bIn[i] * fwB;
    }

    applyLuminanceAndSaturation(rOut, gOut, bOut,
                                l ? l->buffer()->data() : nullptr,
                                n,
                                static_cast<float>(std::clamp(lWeight, 0.0, 1.0)),
                                static_cast<float>(std::clamp(saturation, 0.0, 3.0)));

    auto outRGB = std::make_shared<RGBImage>(outR, outG, outB);
    outRGB->setMetadata(l ? l->metadata() : g->metadata());
    return outRGB;
}

std::array<double, 9> ChannelOperationsAlgorithm::presetMatrix(const std::string& palette) {
    // [r_sii, r_ha, r_oiii,  g_sii, g_ha, g_oiii,  b_sii, b_ha, b_oiii]
    if (palette == "hoo") return {0.0, 1.0, 0.0,  0.0, 0.0, 1.0,  0.0, 0.0, 1.0};
    if (palette == "hos") return {0.0, 1.0, 0.0,  0.0, 0.0, 1.0,  1.0, 0.0, 0.0};
    if (palette == "ohs") return {0.0, 0.0, 1.0,  0.0, 1.0, 0.0,  1.0, 0.0, 0.0};
    // default "sho"
    return {1.0, 0.0, 0.0,  0.0, 1.0, 0.0,  0.0, 0.0, 1.0};
}

RGBImagePtr ChannelOperationsAlgorithm::mixNarrowband(GrayscaleImagePtr sii,
                                                      GrayscaleImagePtr ha,
                                                      GrayscaleImagePtr oiii,
                                                      const std::string& palette,
                                                      const std::array<double, 9>& customMatrix,
                                                      bool linearFit,
                                                      GrayscaleImagePtr l,
                                                      double lWeight,
                                                      double saturation) {
    GrayscaleImagePtr refShape = ha ? ha : (oiii ? oiii : sii);
    if (!refShape) {
        throw std::runtime_error("Narrowband Mixer requires at least one input channel");
    }

    const int w = refShape->width();
    const int h = refShape->height();
    auto checkDim = [&](GrayscaleImagePtr img, const char* label) {
        if (img && (img->width() != w || img->height() != h)) {
            throw std::runtime_error(std::string(label) + " channel dimensions do not match other channels");
        }
    };
    checkDim(sii, "SII");
    checkDim(ha, "Ha");
    checkDim(oiii, "OIII");
    checkDim(l, "Luminance");

    GrayscaleImagePtr siiUse = sii;
    GrayscaleImagePtr haUse = ha;
    GrayscaleImagePtr oiiiUse = oiii;

    if (linearFit) {
        GrayscaleImagePtr fitRef = ha ? ha : refShape;
        if (siiUse && siiUse.get() != fitRef.get()) siiUse = linearFitChannel(siiUse, fitRef);
        if (haUse && haUse.get() != fitRef.get()) haUse = linearFitChannel(haUse, fitRef);
        if (oiiiUse && oiiiUse.get() != fitRef.get()) oiiiUse = linearFitChannel(oiiiUse, fitRef);
    }

    const size_t n = static_cast<size_t>(w) * static_cast<size_t>(h);
    auto outR = std::make_shared<GrayscaleImage>(w, h);
    auto outG = std::make_shared<GrayscaleImage>(w, h);
    auto outB = std::make_shared<GrayscaleImage>(w, h);

    const float* sIn = siiUse ? siiUse->buffer()->data() : nullptr;
    const float* hIn = haUse ? haUse->buffer()->data() : nullptr;
    const float* oIn = oiiiUse ? oiiiUse->buffer()->data() : nullptr;
    float* rOut = outR->buffer()->data();
    float* gOut = outG->buffer()->data();
    float* bOut = outB->buffer()->data();

    if (palette == "foraxx") {
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < n; ++i) {
            float sVal = sIn ? sIn[i] : 0.0f;
            float hVal = hIn ? hIn[i] : 0.0f;
            float oVal = oIn ? oIn[i] : 0.0f;

            if ((sIn && std::isnan(sVal)) || (hIn && std::isnan(hVal)) || (oIn && std::isnan(oVal))) {
                rOut[i] = gOut[i] = bOut[i] = std::numeric_limits<float>::quiet_NaN();
                continue;
            }

            float oc = std::clamp(oVal, 0.0f, 1.0f);
            float hc = std::clamp(hVal, 0.0f, 1.0f);

            float r = hVal;
            if (sIn) {
                float tR = (oc > 0.0f) ? std::pow(oc, 1.0f - oc) : 0.0f;
                r = tR * sVal + (1.0f - tR) * hVal;
            }
            float oh = oc * hc;
            float tG = (oh > 0.0f) ? std::pow(oh, 1.0f - oh) : 0.0f;
            float g = tG * hVal + (1.0f - tG) * oVal;
            float b = oVal;

            rOut[i] = r;
            gOut[i] = g;
            bOut[i] = b;
        }
    } else {
        std::array<double, 9> m = (palette == "custom") ? customMatrix : presetMatrix(palette);
        // Normalize each output row by sum of active weights if > 1e-6 so intensities stay balanced
        auto normRow = [&](int row) -> std::array<float, 3> {
            double ws = sIn ? m[row * 3 + 0] : 0.0;
            double wh = hIn ? m[row * 3 + 1] : 0.0;
            double wo = oIn ? m[row * 3 + 2] : 0.0;
            double sum = ws + wh + wo;
            if (sum > 1e-6) {
                ws /= sum; wh /= sum; wo /= sum;
            }
            return {static_cast<float>(ws), static_cast<float>(wh), static_cast<float>(wo)};
        };
        auto rW = normRow(0);
        auto gW = normRow(1);
        auto bW = normRow(2);

        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < n; ++i) {
            float sVal = sIn ? sIn[i] : 0.0f;
            float hVal = hIn ? hIn[i] : 0.0f;
            float oVal = oIn ? oIn[i] : 0.0f;

            if ((sIn && std::isnan(sVal)) || (hIn && std::isnan(hVal)) || (oIn && std::isnan(oVal))) {
                rOut[i] = gOut[i] = bOut[i] = std::numeric_limits<float>::quiet_NaN();
                continue;
            }

            rOut[i] = rW[0] * sVal + rW[1] * hVal + rW[2] * oVal;
            gOut[i] = gW[0] * sVal + gW[1] * hVal + gW[2] * oVal;
            bOut[i] = bW[0] * sVal + bW[1] * hVal + bW[2] * oVal;
        }
    }

    applyLuminanceAndSaturation(rOut, gOut, bOut,
                                l ? l->buffer()->data() : nullptr,
                                n,
                                static_cast<float>(std::clamp(lWeight, 0.0, 1.0)),
                                static_cast<float>(std::clamp(saturation, 0.0, 3.0)));

    auto outRGB = std::make_shared<RGBImage>(outR, outG, outB);
    outRGB->setMetadata(l ? l->metadata() : refShape->metadata());
    return outRGB;
}

static GrayscaleImagePtr fetchOptionalGray(WorkspaceRegistry& workspace, const std::map<std::string, std::string>& config, const std::string& key) {
    if (!config.count(key) || config.at(key).empty()) return nullptr;
    const std::string& name = config.at(key);
    WorkspaceElement elem = workspace.getElement(name);
    if (!std::holds_alternative<GrayscaleImagePtr>(elem)) {
        throw std::runtime_error("Channel '" + name + "' must be a Grayscale image");
    }
    return std::get<GrayscaleImagePtr>(elem);
}

void ChannelOperationsAlgorithm::execute(WorkspaceRegistry& workspace,
                                         const std::map<std::string, std::string>& config,
                                         ProgressCallback progress) {
    std::string mode = config.count("mode") ? config.at("mode") : "split_rgb";
    bool visible = config.count("visible") ? (config.at("visible") == "true") : true;

    int threads = config.count("threads") ? std::stoi(config.at("threads")) : -1;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    QElapsedTimer timer;
    timer.start();
    if (progress) progress(10);

    if (mode == "split_rgb") {
        std::string inputName = config.count("input_name") ? config.at("input_name") : "";
        if (inputName.empty()) {
            throw std::runtime_error("Split RGB requires an input RGB image");
        }
        std::string prefix = (config.count("output_name") && !config.at("output_name").empty())
                                 ? config.at("output_name") : inputName;
        bool extractL = config.count("extract_luminance") ? (config.at("extract_luminance") == "true") : false;

        WorkspaceElement elem = workspace.getElement(inputName);
        if (!std::holds_alternative<RGBImagePtr>(elem)) {
            throw std::runtime_error("Split RGB requires an RGB color image");
        }
        Logger::header("ChannelOperations", QString("Splitting RGB '%1' -> '%2_{R,G,B%3}'")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(prefix))
                       .arg(extractL ? ",L" : ""));

        auto res = splitRGB(std::get<RGBImagePtr>(elem), extractL);
        workspace.registerElement(prefix + "_R", res.r, visible);
        workspace.registerElement(prefix + "_G", res.g, visible);
        workspace.registerElement(prefix + "_B", res.b, visible);
        if (extractL && res.l) {
            workspace.registerElement(prefix + "_L", res.l, visible);
        }
    } else if (mode == "split_cfa") {
        std::string inputName = config.count("input_name") ? config.at("input_name") : "";
        if (inputName.empty()) {
            throw std::runtime_error("Split CFA requires an input Grayscale Bayer image");
        }
        std::string prefix = (config.count("output_name") && !config.at("output_name").empty())
                                 ? config.at("output_name") : inputName;
        std::string pattern = config.count("bayer_pattern") ? config.at("bayer_pattern") : "RGGB";

        WorkspaceElement elem = workspace.getElement(inputName);
        if (!std::holds_alternative<GrayscaleImagePtr>(elem)) {
            throw std::runtime_error("Split CFA requires a raw Grayscale Bayer image");
        }
        Logger::header("ChannelOperations", QString("Splitting CFA '%1' (%2) -> '%3_{R,G1,G2,B}'")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(pattern))
                       .arg(QString::fromStdString(prefix)));

        auto res = splitCFA(std::get<GrayscaleImagePtr>(elem), pattern);
        workspace.registerElement(prefix + "_R",  res.r,  visible);
        workspace.registerElement(prefix + "_G1", res.g1, visible);
        workspace.registerElement(prefix + "_G2", res.g2, visible);
        workspace.registerElement(prefix + "_B",  res.b,  visible);
    } else if (mode == "combine_lrgb") {
        auto r = fetchOptionalGray(workspace, config, "r_name");
        auto g = fetchOptionalGray(workspace, config, "g_name");
        auto b = fetchOptionalGray(workspace, config, "b_name");
        auto l = fetchOptionalGray(workspace, config, "l_name");
        double wR = config.count("w_r") ? std::stod(config.at("w_r")) : 1.0;
        double wG = config.count("w_g") ? std::stod(config.at("w_g")) : 1.0;
        double wB = config.count("w_b") ? std::stod(config.at("w_b")) : 1.0;
        double lWeight = config.count("l_weight") ? std::stod(config.at("l_weight")) : 1.0;
        double saturation = config.count("saturation") ? std::stod(config.at("saturation")) : 1.0;
        bool linearFit = config.count("linear_fit") ? (config.at("linear_fit") == "true") : false;
        std::string fitRef = config.count("linear_fit_ref") ? config.at("linear_fit_ref") : "G";
        std::string outputName = (config.count("output_name") && !config.at("output_name").empty())
                                     ? config.at("output_name") : "LRGB_combined";

        Logger::header("ChannelOperations", QString("Combining LRGB -> '%1' (linearFit=%2, sat=%3)")
                       .arg(QString::fromStdString(outputName))
                       .arg(linearFit).arg(saturation, 0, 'f', 2));

        auto outRGB = combineLRGB(r, g, b, l, wR, wG, wB, lWeight, saturation, linearFit, fitRef);
        workspace.registerElement(outputName, outRGB, visible);
    } else if (mode == "palette_mix") {
        auto sii  = fetchOptionalGray(workspace, config, "sii_name");
        auto ha   = fetchOptionalGray(workspace, config, "ha_name");
        auto oiii = fetchOptionalGray(workspace, config, "oiii_name");
        auto l    = fetchOptionalGray(workspace, config, "l_name");
        std::string palette = config.count("palette") ? config.at("palette") : "sho";
        bool linearFit = config.count("linear_fit") ? (config.at("linear_fit") == "true") : false;
        double lWeight = config.count("l_weight") ? std::stod(config.at("l_weight")) : 1.0;
        double saturation = config.count("saturation") ? std::stod(config.at("saturation")) : 1.0;
        std::string outputName = (config.count("output_name") && !config.at("output_name").empty())
                                     ? config.at("output_name") : (palette + "_mixed");

        auto getD = [&](const std::string& k, double def) {
            return config.count(k) ? std::stod(config.at(k)) : def;
        };
        std::array<double, 9> mat = {
            getD("r_sii", 1.0), getD("r_ha", 0.0), getD("r_oiii", 0.0),
            getD("g_sii", 0.0), getD("g_ha", 1.0), getD("g_oiii", 0.0),
            getD("b_sii", 0.0), getD("b_ha", 0.0), getD("b_oiii", 1.0)
        };

        Logger::header("ChannelOperations", QString("Mixing narrowband palette '%1' -> '%2' (linearFit=%3)")
                       .arg(QString::fromStdString(palette))
                       .arg(QString::fromStdString(outputName))
                       .arg(linearFit));

        auto outRGB = mixNarrowband(sii, ha, oiii, palette, mat, linearFit, l, lWeight, saturation);
        workspace.registerElement(outputName, outRGB, visible);
    } else {
        throw std::runtime_error("Unknown ChannelOperations mode: " + mode);
    }

    if (progress) progress(100);
    Logger::success("ChannelOperations", QString("Completed channel operation (%1) in %2 ms.")
                    .arg(QString::fromStdString(mode)).arg(timer.elapsed()));
}

} // namespace blastro
