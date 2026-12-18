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

#include "algorithms/SCNRAlgorithm.h"
#include "core/ImageBuffer.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <omp.h>
#include <QElapsedTimer>

namespace blastro {

enum class ScnrProtection {
    AverageNeutral,
    MaximumNeutral,
    MinimumNeutral,
    MaximumMask,
    AdditiveMask
};

static ScnrProtection parseProtection(const std::string& s) {
    if (s == "maximum_neutral") return ScnrProtection::MaximumNeutral;
    if (s == "minimum_neutral") return ScnrProtection::MinimumNeutral;
    if (s == "maximum_mask")    return ScnrProtection::MaximumMask;
    if (s == "additive_mask")   return ScnrProtection::AdditiveMask;
    return ScnrProtection::AverageNeutral;
}

RGBImagePtr SCNRAlgorithm::applySCNR(RGBImagePtr src,
                                     const std::string& color,
                                     const std::string& protection,
                                     double amount,
                                     bool preserveLightness,
                                     ProgressCallback progress) {
    if (!src) {
        throw std::runtime_error("SCNR requires a valid RGB image");
    }

    const int w = src->width();
    const int h = src->height();
    const size_t numPixels = static_cast<size_t>(w) * static_cast<size_t>(h);

    const float* inR = src->r()->buffer()->data();
    const float* inG = src->g()->buffer()->data();
    const float* inB = src->b()->buffer()->data();

    auto outRImg = std::make_shared<GrayscaleImage>(w, h);
    auto outGImg = std::make_shared<GrayscaleImage>(w, h);
    auto outBImg = std::make_shared<GrayscaleImage>(w, h);
    float* outR = outRImg->buffer()->data();
    float* outG = outGImg->buffer()->data();
    float* outB = outBImg->buffer()->data();

    const int targetChannel = (color == "red") ? 0 : (color == "blue" ? 2 : 1);
    const ScnrProtection prot = parseProtection(protection);
    const float amt = static_cast<float>(std::clamp(amount, 0.0, 1.0));

    if (progress) progress(10);

    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < numPixels; ++i) {
        float r = inR[i];
        float g = inG[i];
        float b = inB[i];

        if (std::isnan(r) || std::isnan(g) || std::isnan(b)) {
            outR[i] = r;
            outG[i] = g;
            outB[i] = b;
            continue;
        }

        float c = (targetChannel == 0) ? r : (targetChannel == 1 ? g : b);
        float a = (targetChannel == 0) ? g : r;
        float d = (targetChannel == 2) ? g : b;

        float cNew = c;
        switch (prot) {
            case ScnrProtection::AverageNeutral: {
                float m = 0.5f * (a + d);
                float clamped = std::min(c, m);
                cNew = c + amt * (clamped - c);
                break;
            }
            case ScnrProtection::MaximumNeutral: {
                float m = std::max(a, d);
                float clamped = std::min(c, m);
                cNew = c + amt * (clamped - c);
                break;
            }
            case ScnrProtection::MinimumNeutral: {
                float m = std::min(a, d);
                float clamped = std::min(c, m);
                cNew = c + amt * (clamped - c);
                break;
            }
            case ScnrProtection::MaximumMask: {
                float m = std::clamp(std::max(a, d), 0.0f, 1.0f);
                cNew = c * (1.0f - amt * (1.0f - m));
                break;
            }
            case ScnrProtection::AdditiveMask: {
                float m = std::clamp(a + d, 0.0f, 1.0f);
                cNew = c * (1.0f - amt * (1.0f - m));
                break;
            }
        }

        float rOut = (targetChannel == 0) ? cNew : r;
        float gOut = (targetChannel == 1) ? cNew : g;
        float bOut = (targetChannel == 2) ? cNew : b;

        if (preserveLightness) {
            const float yOrig = 0.2126f * r + 0.7152f * g + 0.0722f * b;
            const float yNew  = 0.2126f * rOut + 0.7152f * gOut + 0.0722f * bOut;
            if (yOrig > 0.0f && yNew > 1e-7f) {
                const float scale = yOrig / yNew;
                rOut *= scale;
                gOut *= scale;
                bOut *= scale;
            }
        }

        outR[i] = rOut;
        outG[i] = gOut;
        outB[i] = bOut;
    }

    if (progress) progress(100);

    auto outRGB = std::make_shared<RGBImage>(outRImg, outGImg, outBImg);
    outRGB->setMetadata(src->metadata());
    return outRGB;
}

void SCNRAlgorithm::execute(WorkspaceRegistry& workspace,
                            const std::map<std::string, std::string>& config,
                            ProgressCallback progress) {
    std::string inputName = config.count("input_name") ? config.at("input_name") : "";
    std::string outputName = config.count("output_name") ? config.at("output_name") : "";

    if (inputName.empty()) {
        auto names = workspace.elementNames();
        if (names.empty()) {
            throw std::runtime_error("No images in the workspace for SCNR");
        }
        inputName = names[0];
    }
    if (outputName.empty()) {
        outputName = inputName;
    }

    std::string color = config.count("color") ? config.at("color") : "green";
    std::string protection = config.count("protection") ? config.at("protection") : "average_neutral";
    double amount = config.count("amount") ? std::stod(config.at("amount")) : 1.0;
    bool preserveLightness = config.count("preserve_lightness") ? (config.at("preserve_lightness") == "true") : true;

    int threads = config.count("threads") ? std::stoi(config.at("threads")) : -1;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    WorkspaceElement elem = workspace.getElement(inputName);
    if (!std::holds_alternative<RGBImagePtr>(elem)) {
        throw std::runtime_error("SCNR requires an RGB color image");
    }

    QElapsedTimer timer;
    timer.start();

    Logger::header("SCNR", QString("Running SCNR on '%1' -> '%2' [color=%3, protection=%4, amount=%5, preserveLightness=%6]")
                   .arg(QString::fromStdString(inputName))
                   .arg(QString::fromStdString(outputName))
                   .arg(QString::fromStdString(color))
                   .arg(QString::fromStdString(protection))
                   .arg(amount, 0, 'f', 2)
                   .arg(preserveLightness));

    auto rgb = std::get<RGBImagePtr>(elem);
    auto outRGB = applySCNR(rgb, color, protection, amount, preserveLightness, progress);

    bool visible = config.count("visible") ? (config.at("visible") == "true") : true;
    workspace.registerElement(outputName, outRGB, visible);

    Logger::success("SCNR", QString("Finished SCNR on '%1' in %2 ms.")
                    .arg(QString::fromStdString(outputName))
                    .arg(timer.elapsed()));
}

} // namespace blastro
