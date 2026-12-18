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

#include "StretchingAlgorithmWrapper.h"
#include "StretchingAlgorithm.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include <stdexcept>
#include <iostream>
#include "core/Logger.h"
#include <omp.h>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "core/Preferences.h"
#include "algorithms/ImageOperations.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace blastro {

namespace {

// Monotone cubic Hermite (Fritsch-Carlson) curve LUT builder matching CurvesWidget::getLut
std::vector<float> buildCurveLutFromPoints(const std::vector<std::pair<double, double>>& rawPts, int lutSize = 65536) {
    std::vector<float> lut(static_cast<size_t>(lutSize));
    if (rawPts.size() < 2) {
        for (int i = 0; i < lutSize; ++i) lut[static_cast<size_t>(i)] = static_cast<float>(i) / static_cast<float>(lutSize - 1);
        return lut;
    }
    auto pts = rawPts;
    std::sort(pts.begin(), pts.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

    const size_t n = pts.size();
    std::vector<double> dx(n - 1), dy(n - 1), m(n - 1), tangents(n, 0.0);
    for (size_t i = 0; i + 1 < n; ++i) {
        dx[i] = pts[i + 1].first - pts[i].first;
        dy[i] = pts[i + 1].second - pts[i].second;
        m[i] = (dx[i] > 1e-12) ? (dy[i] / dx[i]) : 0.0;
    }
    tangents[0] = m[0];
    tangents[n - 1] = m[n - 2];
    for (size_t i = 1; i + 1 < n; ++i) {
        if (m[i - 1] * m[i] <= 0.0) {
            tangents[i] = 0.0;
        } else {
            tangents[i] = 0.5 * (m[i - 1] + m[i]);
        }
    }
    for (size_t i = 0; i + 1 < n; ++i) {
        if (std::abs(m[i]) < 1e-12) {
            tangents[i] = 0.0;
            tangents[i + 1] = 0.0;
        } else {
            double a = tangents[i] / m[i];
            double b = tangents[i + 1] / m[i];
            double h = std::hypot(a, b);
            if (h > 3.0) {
                double t = 3.0 / h;
                tangents[i] = t * a * m[i];
                tangents[i + 1] = t * b * m[i];
            }
        }
    }

    size_t seg = 0;
    for (int i = 0; i < lutSize; ++i) {
        double x = static_cast<double>(i) / static_cast<double>(lutSize - 1);
        if (x <= pts.front().first) {
            lut[static_cast<size_t>(i)] = static_cast<float>(std::clamp(pts.front().second, 0.0, 1.0));
            continue;
        }
        if (x >= pts.back().first) {
            lut[static_cast<size_t>(i)] = static_cast<float>(std::clamp(pts.back().second, 0.0, 1.0));
            continue;
        }
        while (seg + 1 < n - 1 && x > pts[seg + 1].first) ++seg;
        double h = dx[seg];
        if (h <= 1e-12) {
            lut[static_cast<size_t>(i)] = static_cast<float>(std::clamp(pts[seg].second, 0.0, 1.0));
            continue;
        }
        double t = (x - pts[seg].first) / h;
        double t2 = t * t;
        double t3 = t2 * t;
        double y = (2.0 * t3 - 3.0 * t2 + 1.0) * pts[seg].second
                 + (t3 - 2.0 * t2 + t) * h * tangents[seg]
                 + (-2.0 * t3 + 3.0 * t2) * pts[seg + 1].second
                 + (t3 - t2) * h * tangents[seg + 1];
        lut[static_cast<size_t>(i)] = static_cast<float>(std::clamp(y, 0.0, 1.0));
    }
    return lut;
}

WorkspaceElement applyFullStretchState(const WorkspaceElement& inputElem, const QJsonObject& obj) {
    int mode = obj.value("mode").toInt(0); // 0=HT, 1=GHS, 2=Curves

    auto readArr6 = [&](const QString& key, double defVal) {
        std::array<double, 6> a;
        a.fill(defVal);
        QJsonArray jArr = obj.value(key).toArray();
        for (int i = 0; i < std::min<int>(6, jArr.size()); ++i) {
            a[static_cast<size_t>(i)] = jArr[i].toDouble(defVal);
        }
        return a;
    };

    auto bp = readArr6("blackpoint", 0.0);
    auto wp = readArr6("whitepoint", 1.0);
    auto mp = readArr6("midpoint", 0.5);
    auto sp = readArr6("sp_point", 0.5);
    auto sf = readArr6("stretch_factor", 0.0);
    auto sh = readArr6("shadow_protect", 0.0);
    auto hl = readArr6("highlight_protect", 1.0);

    std::array<std::vector<std::pair<double, double>>, 6> curvePts;
    QJsonArray curvesArr = obj.value("curves").toArray();
    for (int c = 0; c < 6; ++c) {
        if (c < curvesArr.size() && curvesArr[c].isArray()) {
            for (const QJsonValue& pv : curvesArr[c].toArray()) {
                QJsonObject po = pv.toObject();
                curvePts[static_cast<size_t>(c)].emplace_back(po.value("x").toDouble(), po.value("y").toDouble());
            }
        }
        if (curvePts[static_cast<size_t>(c)].size() < 2) {
            curvePts[static_cast<size_t>(c)] = {{0.0, 0.0}, {1.0, 1.0}};
        }
    }

    auto isDefaultCurve = [&](int ch) {
        const auto& pts = curvePts[static_cast<size_t>(ch)];
        return pts.size() == 2 &&
               std::abs(pts[0].first - 0.0) < 1e-6 && std::abs(pts[0].second - 0.0) < 1e-6 &&
               std::abs(pts[1].first - 1.0) < 1e-6 && std::abs(pts[1].second - 1.0) < 1e-6;
    };
    auto isDefaultGHS = [&](int ch) {
        return std::abs(sp[ch] - 0.5) < 1e-4 && std::abs(sh[ch] - 0.0) < 1e-4 &&
               std::abs(hl[ch] - 1.0) < 1e-4 && sf[ch] < 1e-4;
    };
    auto isDefaultHT = [&](int ch) {
        return std::abs(bp[ch] - 0.0) < 1e-4 && std::abs(wp[ch] - 1.0) < 1e-4 &&
               std::abs(mp[ch] - 0.5) < 1e-4;
    };

    if (std::holds_alternative<GrayscaleImagePtr>(inputElem)) {
        auto gray = ImageOperations::cloneImage(std::get<GrayscaleImagePtr>(inputElem));
        GrayscaleImagePtr out;
        if (mode == 2) {
            out = StretchingAlgorithm::stretchCurvesGrayscale(gray, buildCurveLutFromPoints(curvePts[0]));
        } else if (mode == 1) {
            out = StretchingAlgorithm::stretchGhsGrayscale(gray, 0.0, 1.0, sp[0], sf[0], sh[0], hl[0], 1);
        } else {
            out = StretchingAlgorithm::stretchHistogramGrayscale(gray, bp[0], wp[0], mp[0]);
        }
        out->setMetadata(gray->metadata());
        return out;
    } else if (std::holds_alternative<RGBImagePtr>(inputElem)) {
        auto cloned = ImageOperations::cloneImage(std::get<RGBImagePtr>(inputElem));
        auto meta = cloned->metadata();
        constexpr int chK = 0, chR = 1, chG = 2, chB = 3, chS = 4, chL = 5;

        if (mode == 2) {
            if (!isDefaultCurve(chK)) {
                auto lut = buildCurveLutFromPoints(curvePts[chK]);
                cloned = StretchingAlgorithm::stretchCurvesRGB(cloned, {lut, lut, lut}, false);
            }
            if (!isDefaultCurve(chR) || !isDefaultCurve(chG) || !isDefaultCurve(chB)) {
                cloned = StretchingAlgorithm::stretchCurvesRGB(
                    cloned,
                    {buildCurveLutFromPoints(curvePts[chR]),
                     buildCurveLutFromPoints(curvePts[chG]),
                     buildCurveLutFromPoints(curvePts[chB])},
                    false);
            }
            if (!isDefaultCurve(chL)) {
                cloned = StretchingAlgorithm::stretchCurvesHSL(cloned, buildCurveLutFromPoints(curvePts[chL]), false);
            }
            if (!isDefaultCurve(chS)) {
                cloned = StretchingAlgorithm::stretchCurvesHSL(cloned, buildCurveLutFromPoints(curvePts[chS]), true);
            }
        } else if (mode == 1) {
            std::array<double, 3> low = {0.0, 0.0, 0.0};
            std::array<double, 3> high = {1.0, 1.0, 1.0};
            if (!isDefaultGHS(chK)) {
                cloned = StretchingAlgorithm::stretchGhsRGB(cloned, low, high,
                    {sp[chK], sp[chK], sp[chK]}, {sf[chK], sf[chK], sf[chK]},
                    {sh[chK], sh[chK], sh[chK]}, {hl[chK], hl[chK], hl[chK]}, 1, false);
            }
            if (!isDefaultGHS(chR) || !isDefaultGHS(chG) || !isDefaultGHS(chB)) {
                cloned = StretchingAlgorithm::stretchGhsRGB(cloned, low, high,
                    {sp[chR], sp[chG], sp[chB]}, {sf[chR], sf[chG], sf[chB]},
                    {sh[chR], sh[chG], sh[chB]}, {hl[chR], hl[chG], hl[chB]}, 1, false);
            }
            if (!isDefaultGHS(chL)) {
                cloned = StretchingAlgorithm::stretchGhsRGB(cloned, low, high,
                    {sp[chL], sp[chL], sp[chL]}, {sf[chL], sf[chL], sf[chL]},
                    {sh[chL], sh[chL], sh[chL]}, {hl[chL], hl[chL], hl[chL]}, 1, true);
            }
            if (!isDefaultGHS(chS)) {
                cloned = StretchingAlgorithm::stretchGhsHSL(cloned, 0.0, 1.0, sp[chS], sf[chS], sh[chS], hl[chS], 1, true);
            }
        } else {
            if (!isDefaultHT(chK)) {
                cloned = StretchingAlgorithm::stretchHistogramRGB(cloned,
                    {bp[chK], bp[chK], bp[chK]}, {wp[chK], wp[chK], wp[chK]}, {mp[chK], mp[chK], mp[chK]}, false);
            }
            if (!isDefaultHT(chR) || !isDefaultHT(chG) || !isDefaultHT(chB)) {
                cloned = StretchingAlgorithm::stretchHistogramRGB(cloned,
                    {bp[chR], bp[chG], bp[chB]}, {wp[chR], wp[chG], wp[chB]}, {mp[chR], mp[chG], mp[chB]}, false);
            }
            if (!isDefaultHT(chL)) {
                cloned = StretchingAlgorithm::stretchHistogramRGB(cloned,
                    {bp[chL], bp[chL], bp[chL]}, {wp[chL], wp[chL], wp[chL]}, {mp[chL], mp[chL], mp[chL]}, true);
            }
            if (!isDefaultHT(chS)) {
                cloned = StretchingAlgorithm::stretchHistogramHSL(cloned, bp[chS], wp[chS], mp[chS], true);
            }
        }
        cloned->setMetadata(meta);
        return cloned;
    }
    throw std::runtime_error("Stretch is not supported on batches in this mode");
}

} // namespace

void StretchingAlgorithmWrapper::execute(WorkspaceRegistry& workspace, 
                                         const std::map<std::string, std::string>& config, 
                                         ProgressCallback progress) {
    std::string inputName = config.count("input_name") ? config.at("input_name") : "";
    std::string outputName = config.count("output_name") ? config.at("output_name") : "";

    if (inputName.empty()) {
        auto names = workspace.elementNames();
        if (names.empty()) {
            throw std::runtime_error("No images in the workspace to stretch");
        }
        inputName = names[0];
    }
    if (outputName.empty()) {
        outputName = inputName + "_stretched";
    }

    std::string mode = config.count("mode") ? config.at("mode") : "ghs";
    bool colorPreserving = config.count("color_preserving") ? (config.at("color_preserving") == "true") : true;

    int threads = config.count("threads") ? std::stoi(config.at("threads")) : -1;
    if (threads <= 0) {
        threads = Preferences::instance().getThreadCount();
    }
    if (threads > 0) {
        omp_set_num_threads(threads);
    }

    QElapsedTimer totalTimer;
    totalTimer.start();

    WorkspaceElement inputElem = workspace.getElement(inputName);
    WorkspaceElement outputElem;

    if (progress) progress(20);

    // If a full serialized StretchingDialog JSON state is provided, replay it verbatim
    if (config.count("stretch_state") && !config.at("stretch_state").empty()) {
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(QByteArray::fromStdString(config.at("stretch_state")), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            throw std::runtime_error("Invalid stretch_state JSON payload");
        }
        Logger::header("Stretching", QString("Applying full StretchingDialog state. Input: %1, output: %2")
                       .arg(QString::fromStdString(inputName), QString::fromStdString(outputName)));
        outputElem = applyFullStretchState(inputElem, doc.object());
    } else if (mode == "autostretch") {
        int level = config.count("level") ? std::stoi(config.at("level")) : 1;
        bool linked = config.count("linked") ? (config.at("linked") == "true" || config.at("linked") == "1") : true;

        Logger::header("Stretching", QString("Starting Autostretch. Input: %1, output: %2, level: %3, linked: %4, color preserving: %5, threads: %6")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(outputName))
                       .arg(level)
                       .arg(linked ? "true" : "false")
                       .arg(colorPreserving ? "true" : "false")
                       .arg(threads));

        if (std::holds_alternative<GrayscaleImagePtr>(inputElem)) {
            auto gray = std::get<GrayscaleImagePtr>(inputElem);
            double bp, wp, mp;
            StretchingAlgorithm::computeAutoStretchParams(gray, level, bp, wp, mp);
            outputElem = StretchingAlgorithm::stretchHistogramGrayscale(gray, bp, wp, mp);
        } else if (std::holds_alternative<RGBImagePtr>(inputElem)) {
            auto rgb = std::get<RGBImagePtr>(inputElem);
            std::array<double, 3> bp, wp, mp;
            StretchingAlgorithm::computeAutoStretchParamsRGB(rgb, level, linked, bp, wp, mp);
            outputElem = StretchingAlgorithm::stretchHistogramRGB(rgb, bp, wp, mp, colorPreserving);
        } else {
            throw std::runtime_error("Stretch is not supported on batches in this mode");
        }
    } else if (mode == "histogram") {
        double blackpoint = config.count("blackpoint") ? std::stod(config.at("blackpoint")) : 0.0;
        double whitepoint = config.count("whitepoint") ? std::stod(config.at("whitepoint")) : 1.0;
        double midpoint = config.count("midpoint") ? std::stod(config.at("midpoint")) : 0.5;

        Logger::header("Stretching", QString("Starting HT stretch. Input: %1, output: %2, B: %3, W: %4, M: %5, color preserving: %6, threads: %7")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(outputName))
                       .arg(blackpoint).arg(whitepoint).arg(midpoint)
                       .arg(colorPreserving ? "true" : "false")
                       .arg(threads));

        if (std::holds_alternative<GrayscaleImagePtr>(inputElem)) {
            auto gray = std::get<GrayscaleImagePtr>(inputElem);
            outputElem = StretchingAlgorithm::stretchHistogramGrayscale(gray, blackpoint, whitepoint, midpoint);
        } else if (std::holds_alternative<RGBImagePtr>(inputElem)) {
            auto rgb = std::get<RGBImagePtr>(inputElem);
            std::array<double, 3> bp = {blackpoint, blackpoint, blackpoint};
            std::array<double, 3> wp = {whitepoint, whitepoint, whitepoint};
            std::array<double, 3> mp = {midpoint, midpoint, midpoint};
            outputElem = StretchingAlgorithm::stretchHistogramRGB(rgb, bp, wp, mp, colorPreserving);
        } else {
            throw std::runtime_error("Stretch is not supported on batches in this mode");
        }
    } else { // ghs
        double lowPoint = config.count("low_point") ? std::stod(config.at("low_point")) : 0.0;
        double highPoint = config.count("high_point") ? std::stod(config.at("high_point")) : 1.0;
        double symmetryPoint = config.count("symmetry_point") ? std::stod(config.at("symmetry_point")) : 0.5;
        double stretchFactor = config.count("stretch_factor") ? std::stod(config.at("stretch_factor")) : 3.0;
        double shadowProtect = config.count("shadow_protect") ? std::stod(config.at("shadow_protect")) : 0.0;
        double highlightProtect = config.count("highlight_protect") ? std::stod(config.at("highlight_protect")) : 0.0;
        int form = config.count("form") ? std::stoi(config.at("form")) : 1;

        Logger::header("Stretching", QString("Starting GHS stretch. Input: %1, output: %2, SP: %3, D: %4, shadowProtect: %5, highlightProtect: %6, color preserving: %7, threads: %8")
                       .arg(QString::fromStdString(inputName))
                       .arg(QString::fromStdString(outputName))
                       .arg(symmetryPoint).arg(stretchFactor).arg(shadowProtect).arg(highlightProtect)
                       .arg(colorPreserving ? "true" : "false")
                       .arg(threads));

        if (std::holds_alternative<GrayscaleImagePtr>(inputElem)) {
            auto gray = std::get<GrayscaleImagePtr>(inputElem);
            outputElem = StretchingAlgorithm::stretchGhsGrayscale(gray, lowPoint, highPoint, symmetryPoint, stretchFactor, shadowProtect, highlightProtect, form);
        } else if (std::holds_alternative<RGBImagePtr>(inputElem)) {
            auto rgb = std::get<RGBImagePtr>(inputElem);
            std::array<double, 3> lp = {lowPoint, lowPoint, lowPoint};
            std::array<double, 3> hp = {highPoint, highPoint, highPoint};
            std::array<double, 3> sp = {symmetryPoint, symmetryPoint, symmetryPoint};
            std::array<double, 3> sf = {stretchFactor, stretchFactor, stretchFactor};
            std::array<double, 3> shp = {shadowProtect, shadowProtect, shadowProtect};
            std::array<double, 3> hlp = {highlightProtect, highlightProtect, highlightProtect};
            outputElem = StretchingAlgorithm::stretchGhsRGB(rgb, lp, hp, sp, sf, shp, hlp, form, colorPreserving);
        } else {
            throw std::runtime_error("Stretch is not supported on batches in this mode");
        }
    }

    if (progress) progress(80);

    if (workspace.contains(outputName)) {
        workspace.unregisterElement(outputName);
    }
    workspace.registerElement(outputName, outputElem);

    if (progress) progress(100);
    Logger::success("Stretching", QString("Finished stretch in %1 ms. Registered output: %2")
                    .arg(totalTimer.elapsed()).arg(QString::fromStdString(outputName)));
}

} // namespace blastro
