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

#include "algorithms/StarNetClient.h"
#include "core/Preferences.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <algorithm>
#include <cmath>

namespace blastro {

namespace {

std::string getCfgStr(const std::map<std::string, std::string>& cfg,
                      const std::string& name,
                      const std::string& fallback) {
    auto it = cfg.find("param_" + name);
    if (it == cfg.end()) it = cfg.find(name);
    return (it != cfg.end() && !it->second.empty()) ? it->second : fallback;
}

bool getCfgBool(const std::map<std::string, std::string>& cfg,
                const std::string& name,
                bool fallback) {
    std::string s = getCfgStr(cfg, name, "");
    if (s == "true" || s == "1" || s == "yes" || s == "on") return true;
    if (s == "false" || s == "0" || s == "no" || s == "off") return false;
    return fallback;
}

double getCfgDouble(const std::map<std::string, std::string>& cfg,
                    const std::string& name,
                    double fallback) {
    std::string s = getCfgStr(cfg, name, "");
    if (s.empty()) return fallback;
    try {
        return std::stod(s);
    } catch (...) {
        return fallback;
    }
}

int getCfgStride(const std::map<std::string, std::string>& cfg) {
    int s = static_cast<int>(std::llround(getCfgDouble(cfg, "stride", 256.0)));
    s = std::clamp(s, 2, 512);
    if (s % 2 != 0) s += 1;
    return s;
}

} // namespace

std::string StarNetClient::resolveBinaryPath(const std::string& binaryOverride) {
    if (!binaryOverride.empty()) {
        QString qPath = QString::fromStdString(binaryOverride).trimmed();
        QFileInfo fi(qPath);
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.absoluteFilePath().toStdString();
        }
        QString found = QStandardPaths::findExecutable(qPath);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
        return "";
    }
    return Preferences::instance().resolveStarNetBinaryPath();
}

StarNetInfo StarNetClient::probeBinary(const std::string& binaryOverride) {
    StarNetInfo info;
    info.binaryPath = resolveBinaryPath(binaryOverride);
    if (info.binaryPath.empty()) {
        return info;
    }

    QProcess proc;
    proc.start(QString::fromStdString(info.binaryPath), QStringList{"--machine-info"});
    if (proc.waitForStarted(3000) && proc.waitForFinished(5000)) {
        if (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0) {
            QByteArray out = proc.readAllStandardOutput().trimmed();
            QJsonParseError err;
            QJsonDocument doc = QJsonDocument::fromJson(out, &err);
            if (err.error == QJsonParseError::NoError && doc.isObject()) {
                QJsonObject obj = doc.object();
                info.mode = StarNetMode::ModernV2;
                info.version = obj.value("version").toString(
                                      obj.value("cliVersion").toString())
                                   .toStdString();
                info.productName = obj.value("product").toString(
                                          obj.value("name").toString("StarNet2"))
                                       .toStdString();
                return info;
            }
        }
    } else {
        proc.kill();
        proc.waitForFinished(1000);
    }

    // Executable exists but does not implement --machine-info -> treat as legacy StarNet++ CLI
    info.mode = StarNetMode::LegacyV2;
    info.productName = "StarNet++ (Legacy)";
    return info;
}

RcAstroProductSchema StarNetClient::buildSchema(StarNetMode mode, const std::string& version) {
    RcAstroProductSchema schema;
    schema.schemaVersion = 6;
    schema.cliVersion = version;
    schema.key = "starnet";
    schema.name = "StarNet";
    schema.displayName = (mode == StarNetMode::LegacyV2) ? "StarNet++ (Legacy)" : "StarNet2 Star Removal";
    schema.license.present = false;

    const bool isModern = (mode != StarNetMode::LegacyV2);

    // 1. Linear Data
    {
        RcAstroParameter p;
        p.name = "linear";
        p.label = "Linear Data (Pre-Stretch & Inverse)";
        p.flag = "--linear";
        p.type = "bool";
        p.defaultBool = true;
        p.defaultNumber = 1.0;
        p.description = isModern
                            ? "Uses StarNet2's built-in reversible MTF stretch for linear images."
                            : "Applies BLastro reversible auto-MTF pre-stretch before legacy StarNet++ and inverts it afterwards.";
        schema.parameters.push_back(std::move(p));
    }

    // 2. Stride
    {
        RcAstroParameter p;
        p.name = "stride";
        p.label = "Tile Stride";
        p.flag = "-s";
        p.type = "enum";
        p.defaultString = "256";
        p.description = "Neural network tile stride. Smaller values reduce tile edge artifacts at higher runtime.";
        p.options = {
            {"256", "256 (Fastest)"},
            {"128", "128 (Balanced)"},
            {"64", "64 (High Quality)"},
            {"32", "32 (Very Slow)"},
            {"16", "16 (Ultra Slow)"}
        };
        schema.parameters.push_back(std::move(p));
    }

    // 3. Generate Star Layer (_stars)
    {
        RcAstroParameter p;
        p.name = "generate_stars";
        p.label = "Generate Star Layer (_stars)";
        p.flag = "-n";
        p.type = "bool";
        p.defaultBool = false;
        p.defaultNumber = 0.0;
        p.description = "Register the extracted star-only ('unscreen') image as <output>_stars.";
        schema.parameters.push_back(std::move(p));
    }

    std::vector<std::string> mainParams = {"linear", "stride", "generate_stars"};

    if (isModern) {
        // 4. Generate Star Mask (_mask)
        {
            RcAstroParameter p;
            p.name = "generate_mask";
            p.label = "Generate Star Mask (_mask)";
            p.flag = "-m";
            p.type = "bool";
            p.defaultBool = false;
            p.defaultNumber = 0.0;
            p.description = "Register StarNet2's generated star mask as <output>_mask.";
            schema.parameters.push_back(std::move(p));
            mainParams.push_back("generate_mask");
        }

        // 5. 2x Upsample
        {
            RcAstroParameter p;
            p.name = "upsample";
            p.label = "2x Upsampling";
            p.flag = "-u";
            p.type = "bool";
            p.defaultBool = false;
            p.defaultNumber = 0.0;
            p.description = "Perform intermediate 2x upsampling during neural inference (helps with undersampled stars).";
            schema.parameters.push_back(std::move(p));
            mainParams.push_back("upsample");
        }

        // 6. Disable Highlights Protection
        {
            RcAstroParameter p;
            p.name = "disable_highlights_protection";
            p.label = "Disable Highlights Protection";
            p.flag = "-d";
            p.type = "bool";
            p.defaultBool = false;
            p.defaultNumber = 0.0;
            p.description = "Disables StarNet2's starless highlight protection.";
            schema.parameters.push_back(std::move(p));
            mainParams.push_back("disable_highlights_protection");
        }

        // 7. Linear MTF Shadows Clipping
        {
            RcAstroParameter p;
            p.name = "shadows_clipping";
            p.label = "Shadows Clipping (MAD)";
            p.flag = "--shadows-clipping";
            p.type = "float";
            p.hasMin = true;
            p.hasMax = true;
            p.minValue = -5.0;
            p.maxValue = -0.5;
            p.precision = 2;
            p.defaultNumber = -2.8;
            p.visibleIf = "linear";
            p.description = "Linear MTF shadows-clipping factor in normalized MAD units (negative number).";
            schema.parameters.push_back(std::move(p));
        }

        // 8. Linear MTF Target Background
        {
            RcAstroParameter p;
            p.name = "target_background";
            p.label = "Target Background";
            p.flag = "--target-background";
            p.type = "float";
            p.hasMin = true;
            p.hasMax = true;
            p.minValue = 0.05;
            p.maxValue = 0.50;
            p.precision = 2;
            p.defaultNumber = 0.25;
            p.visibleIf = "linear";
            p.description = "Linear MTF target background median in (0, 1).";
            schema.parameters.push_back(std::move(p));
        }
    }

    RcAstroGroup mainGroup;
    mainGroup.name = "starnet_main";
    mainGroup.label = "Star Removal";
    mainGroup.params = std::move(mainParams);
    schema.groups.push_back(std::move(mainGroup));

    if (isModern) {
        RcAstroGroup linGroup;
        linGroup.name = "starnet_linear";
        linGroup.label = "Linear Stretch Options";
        linGroup.visibleIf = "linear";
        linGroup.params = {"shadows_clipping", "target_background"};
        schema.groups.push_back(std::move(linGroup));
    }

    return schema;
}

QStringList StarNetClient::buildModernArgs(const std::string& inputPath,
                                           const std::string& outputPath,
                                           const std::string& maskPath,
                                           const std::string& unscreenPath,
                                           const std::map<std::string, std::string>& config) {
    QStringList args;
    args << "-i" << QString::fromStdString(inputPath)
         << "-o" << QString::fromStdString(outputPath)
         << "-s" << QString::number(getCfgStride(config))
         << "--machine-progress";

    if (!maskPath.empty()) {
        args << "-m" << QString::fromStdString(maskPath);
    }
    if (!unscreenPath.empty()) {
        args << "-n" << QString::fromStdString(unscreenPath);
    }
    if (getCfgBool(config, "upsample", false)) {
        args << "-u";
    }
    if (getCfgBool(config, "linear", true)) {
        args << "--linear";
        double sc = getCfgDouble(config, "shadows_clipping", -2.8);
        if (sc < 0.0 && std::abs(sc - (-2.8)) > 1e-4) {
            args << "--shadows-clipping" << QString::number(sc, 'f', 2);
        }
        double tb = getCfgDouble(config, "target_background", 0.25);
        if (tb > 0.0 && tb < 1.0 && std::abs(tb - 0.25) > 1e-4) {
            args << "--target-background" << QString::number(tb, 'f', 2);
        }
    }
    if (getCfgBool(config, "disable_highlights_protection", false)) {
        args << "-d";
    }
    std::string weights = getCfgStr(config, "weights", "");
    if (!weights.empty()) {
        args << "-w" << QString::fromStdString(weights);
    }
    return args;
}

QStringList StarNetClient::buildLegacyArgs(const std::string& inputPath,
                                           const std::string& outputPath,
                                           const std::map<std::string, std::string>& config) {
    return QStringList{
        QString::fromStdString(inputPath),
        QString::fromStdString(outputPath),
        QString::number(getCfgStride(config))
    };
}

bool StarNetClient::parseModernProgressLine(const QByteArray& rawLine, int& outPercent, std::string* outMessage) {
    QByteArray trimmed = rawLine.trimmed();
    if (trimmed.isEmpty() || !trimmed.startsWith('{')) return false;

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(trimmed, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;

    QJsonObject obj = doc.object();
    if (outMessage) {
        QString msg = obj.value("message").toString(obj.value("stage").toString(obj.value("phase").toString()));
        if (!msg.isEmpty()) *outMessage = msg.toStdString();
    }

    // Handle common progress field names: percent/progress/done (0..100 or 0..1)
    for (const char* key : {"percent", "progress", "done"}) {
        if (obj.contains(key) && obj.value(key).isDouble()) {
            double val = obj.value(key).toDouble();
            if (val > 0.0 && val <= 1.0 && std::string(key) == "progress") {
                val *= 100.0;
            }
            outPercent = std::clamp(static_cast<int>(std::llround(val)), 0, 100);
            return true;
        }
    }
    return false;
}

bool StarNetClient::parseLegacyProgressLine(const QByteArray& rawLine, int& outPercent) {
    static const QRegularExpression re(R"((\d{1,3})\s*%)");
    QRegularExpressionMatch m = re.match(QString::fromUtf8(rawLine));
    if (m.hasMatch()) {
        outPercent = std::clamp(m.captured(1).toInt(), 0, 100);
        return true;
    }
    return false;
}

} // namespace blastro
