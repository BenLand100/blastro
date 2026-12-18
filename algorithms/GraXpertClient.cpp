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

#include "algorithms/GraXpertClient.h"
#include "core/Preferences.h"

#include <QDir>
#include <QFileInfo>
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

} // namespace

std::string GraXpertClient::resolveBinaryPath(const std::string& binaryOverride) {
    if (!binaryOverride.empty()) {
        QString qPath = QString::fromStdString(binaryOverride).trimmed();
        QFileInfo fi(qPath);
        if (fi.exists() && fi.isDir() && qPath.endsWith(".app", Qt::CaseInsensitive)) {
            QString inner = QDir(fi.absoluteFilePath()).filePath("Contents/MacOS/GraXpert");
            QFileInfo innerFi(inner);
            if (innerFi.exists() && innerFi.isFile() && innerFi.isExecutable()) {
                return innerFi.absoluteFilePath().toStdString();
            }
        }
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.absoluteFilePath().toStdString();
        }
        QString found = QStandardPaths::findExecutable(qPath);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
        return "";
    }
    return Preferences::instance().resolveGraXpertBinaryPath();
}

RcAstroProductSchema GraXpertClient::buildSchema() {
    RcAstroProductSchema schema;
    schema.schemaVersion = 6;
    schema.key = "graxpert";
    schema.name = "GraXpert";
    schema.displayName = "GraXpert AI";
    schema.license.present = false;

    // 1. Operation
    {
        RcAstroParameter p;
        p.name = "operation";
        p.label = "Operation";
        p.flag = "-cmd";
        p.type = "enum";
        p.defaultString = "background-extraction";
        p.description = "GraXpert AI operation to run (deconvolution requires GraXpert v3.1+).";
        p.options = {
            {"background-extraction", "Background Extraction"},
            {"denoising", "AI Denoising"},
            {"deconv-obj", "Deconvolution (Object)"},
            {"deconv-stellar", "Deconvolution (Stars)"}
        };
        schema.parameters.push_back(std::move(p));
    }

    // 2. Background Extraction: Smoothing
    {
        RcAstroParameter p;
        p.name = "smoothing";
        p.label = "Smoothing";
        p.flag = "-smoothing";
        p.type = "float";
        p.hasMin = true;
        p.hasMax = true;
        p.minValue = 0.0;
        p.maxValue = 1.0;
        p.precision = 2;
        p.defaultNumber = 0.0;
        p.visibleIf = "operation == 'background-extraction'";
        p.description = "Background model smoothing factor (0.0 = sharpest AI model, 1.0 = smoothest).";
        schema.parameters.push_back(std::move(p));
    }

    // 3. Background Extraction: Correction Mode
    {
        RcAstroParameter p;
        p.name = "correction";
        p.label = "Correction Mode";
        p.flag = "-correction";
        p.type = "enum";
        p.defaultString = "Subtraction";
        p.visibleIf = "operation == 'background-extraction'";
        p.description = "Subtraction removes additive light-pollution gradients; Division removes multiplicative vignetting.";
        p.options = {
            {"Subtraction", "Subtraction (Additive)"},
            {"Division", "Division (Multiplicative)"}
        };
        schema.parameters.push_back(std::move(p));
    }

    // 4. Background Extraction: Save Background Model
    {
        RcAstroParameter p;
        p.name = "save_background";
        p.label = "Save Background Model (_bg)";
        p.flag = "-bg";
        p.type = "bool";
        p.defaultBool = false;
        p.defaultNumber = 0.0;
        p.visibleIf = "operation == 'background-extraction'";
        p.description = "Also register GraXpert's extracted background model as <output>_bg.";
        schema.parameters.push_back(std::move(p));
    }

    // 5. Denoising / Deconvolution: Strength
    {
        RcAstroParameter p;
        p.name = "strength";
        p.label = "Strength";
        p.flag = "-strength";
        p.type = "float";
        p.hasMin = true;
        p.hasMax = true;
        p.minValue = 0.0;
        p.maxValue = 1.0;
        p.precision = 2;
        p.defaultNumber = 0.5;
        p.visibleIf = "operation != 'background-extraction'";
        p.description = "AI denoising or deconvolution strength (0.0 to 1.0).";
        schema.parameters.push_back(std::move(p));
    }

    // 6. Deconvolution: PSF Size
    {
        RcAstroParameter p;
        p.name = "psfsize";
        p.label = "PSF Size";
        p.flag = "-psfsize";
        p.type = "float";
        p.hasMin = true;
        p.hasMax = true;
        p.minValue = 0.5;
        p.maxValue = 10.0;
        p.precision = 2;
        p.defaultNumber = 2.0;
        p.unit = "px";
        p.visibleIf = "operation == 'deconv-obj' || operation == 'deconv-stellar'";
        p.description = "Estimated star FWHM / PSF size in pixels for AI deconvolution.";
        schema.parameters.push_back(std::move(p));
    }

    // 7. Denoising / Deconvolution: Batch Size
    {
        RcAstroParameter p;
        p.name = "batch_size";
        p.label = "Batch Size";
        p.flag = "-batch_size";
        p.type = "int";
        p.hasMin = true;
        p.hasMax = true;
        p.minValue = 1.0;
        p.maxValue = 32.0;
        p.defaultNumber = 4.0;
        p.visibleIf = "operation != 'background-extraction'";
        p.description = "Inference tile batch size (lower reduces GPU/RAM memory usage).";
        schema.parameters.push_back(std::move(p));
    }

    // 8. GPU Acceleration
    {
        RcAstroParameter p;
        p.name = "use_gpu";
        p.label = "Use GPU Acceleration";
        p.flag = "-gpu";
        p.type = "bool";
        bool defGpu = Preferences::instance().getGraXpertUseGpu();
        p.defaultBool = defGpu;
        p.defaultNumber = defGpu ? 1.0 : 0.0;
        p.description = "Use hardware GPU acceleration (CUDA on Linux, DirectML on Windows, CoreML on macOS).";
        schema.parameters.push_back(std::move(p));
    }

    // Groups
    {
        RcAstroGroup g;
        g.name = "gx_op";
        g.label = "GraXpert Mode";
        g.params = {"operation"};
        schema.groups.push_back(std::move(g));
    }
    {
        RcAstroGroup g;
        g.name = "gx_bg";
        g.label = "Background Extraction";
        g.visibleIf = "operation == 'background-extraction'";
        g.params = {"smoothing", "correction", "save_background"};
        schema.groups.push_back(std::move(g));
    }
    {
        RcAstroGroup g;
        g.name = "gx_denoise_deconv";
        g.label = "Denoising / Deconvolution";
        g.visibleIf = "operation != 'background-extraction'";
        g.params = {"strength", "psfsize", "batch_size"};
        schema.groups.push_back(std::move(g));
    }
    {
        RcAstroGroup g;
        g.name = "gx_hw";
        g.label = "Hardware";
        g.params = {"use_gpu"};
        schema.groups.push_back(std::move(g));
    }

    return schema;
}

QStringList GraXpertClient::buildArgs(const std::string& inputPath,
                                      const std::string& outputBasePath,
                                      const std::map<std::string, std::string>& config) {
    std::string op = getCfgStr(config, "operation", "background-extraction");
    if (op != "background-extraction" && op != "denoising" &&
        op != "deconv-obj" && op != "deconv-stellar") {
        op = "background-extraction";
    }

    QStringList args;
    args << "-cli"
         << "-cmd" << QString::fromStdString(op);

    if (op == "background-extraction") {
        double smoothing = std::clamp(getCfgDouble(config, "smoothing", 0.0), 0.0, 1.0);
        std::string corr = getCfgStr(config, "correction", "Subtraction");
        args << "-smoothing" << QString::number(smoothing, 'f', 2)
             << "-correction" << QString::fromStdString(corr);
        if (getCfgBool(config, "save_background", false)) {
            args << "-bg";
        }
    } else {
        double strength = std::clamp(getCfgDouble(config, "strength", 0.5), 0.0, 1.0);
        int batch = std::clamp(static_cast<int>(std::llround(getCfgDouble(config, "batch_size", 4.0))), 1, 32);
        args << "-strength" << QString::number(strength, 'f', 2)
             << "-batch_size" << QString::number(batch);
        if (op == "deconv-obj" || op == "deconv-stellar") {
            double psf = std::clamp(getCfgDouble(config, "psfsize", 2.0), 0.5, 10.0);
            args << "-psfsize" << QString::number(psf, 'f', 2);
        }
    }

    bool useGpu = getCfgBool(config, "use_gpu", Preferences::instance().getGraXpertUseGpu());
    args << "-gpu" << (useGpu ? "true" : "false");

    std::string aiVersion = getCfgStr(config, "ai_version", "");
    if (!aiVersion.empty()) {
        args << "-ai_version" << QString::fromStdString(aiVersion);
    }

    args << "-output" << QString::fromStdString(outputBasePath)
         << QString::fromStdString(inputPath);

    return args;
}

GraXpertOutputs GraXpertClient::locateOutputs(const std::string& tempDirPath,
                                              const std::string& inputFileName,
                                              const std::string& outputBaseName) {
    GraXpertOutputs out;
    QDir dir(QString::fromStdString(tempDirPath));
    QString base = QString::fromStdString(outputBaseName);
    QString inputName = QString::fromStdString(inputFileName);

    // 1. Check direct expected primary output candidates
    const QStringList primaryCandidates = {
        base + ".fits",
        base + ".fit",
        base
    };
    for (const QString& cand : primaryCandidates) {
        QFileInfo fi(dir.filePath(cand));
        if (fi.exists() && fi.isFile()) {
            out.primaryPath = fi.absoluteFilePath().toStdString();
            break;
        }
    }

    // 2. Check expected background model candidates
    const QStringList bgCandidates = {
        base + "_background.fits",
        base + "_background.fit",
        base + "_bg.fits"
    };
    for (const QString& cand : bgCandidates) {
        QFileInfo fi(dir.filePath(cand));
        if (fi.exists() && fi.isFile()) {
            out.backgroundPath = fi.absoluteFilePath().toStdString();
            break;
        }
    }

    // 3. Fallback scan of tempDir for any FITS outputs other than inputFileName
    const QFileInfoList files = dir.entryInfoList(QStringList{"*.fits", "*.fit", "*.fts"}, QDir::Files, QDir::Name);
    for (const QFileInfo& fi : files) {
        if (fi.fileName() == inputName) continue;
        QString lower = fi.fileName().toLower();
        if (lower.contains("background") || lower.contains("_bg.")) {
            if (out.backgroundPath.empty()) {
                out.backgroundPath = fi.absoluteFilePath().toStdString();
            }
        } else if (out.primaryPath.empty()) {
            out.primaryPath = fi.absoluteFilePath().toStdString();
        }
    }

    return out;
}

bool GraXpertClient::parseProgressLine(const QByteArray& rawLine, int& outPercent) {
    static const QRegularExpression re(R"((\d{1,3})\s*%)");
    QRegularExpressionMatch m = re.match(QString::fromUtf8(rawLine));
    if (m.hasMatch()) {
        outPercent = std::clamp(m.captured(1).toInt(), 0, 100);
        return true;
    }
    return false;
}

} // namespace blastro
