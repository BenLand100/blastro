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

#include "algorithms/RcAstroAlgorithm.h"
#include "algorithms/ImageOperations.h"
#include "algorithms/RcAstroClient.h"
#include "core/GrayscaleImage.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include "core/RGBImage.h"
#include "io/FitsIO.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace blastro {

namespace {

std::string normalizedRowOrder(const ImageMetadata& meta) {
    auto it = meta.fitsKeywords.find("ROWORDER");
    if (it != meta.fitsKeywords.end()) {
        std::string val = it->second;
        std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        if (val == "TOP-DOWN") return "TOP-DOWN";
    }
    return "BOTTOM-UP";
}

ImageMetadata& metadataOf(ImageVariant& img) {
    if (std::holds_alternative<GrayscaleImagePtr>(img)) {
        return std::get<GrayscaleImagePtr>(img)->metadata();
    }
    return std::get<RGBImagePtr>(img)->metadata();
}

void mergeResultMetadata(ImageVariant& result,
                         const ImageMetadata& origMeta,
                         const std::string& inputRowOrder) {
    ImageMetadata& resMeta = metadataOf(result);
    std::string outRowOrder = normalizedRowOrder(resMeta);
    if (outRowOrder != inputRowOrder) {
        ImageOperations::flipVertical(result);
    }

    // Preserve original BLastro metadata (WCS, operationHistory, keywords) while appending new FITS HISTORY cards
    std::vector<std::string> extraHistory = resMeta.fitsHistory;
    resMeta = origMeta;
    for (const auto& h : extraHistory) {
        if (std::find(resMeta.fitsHistory.begin(), resMeta.fitsHistory.end(), h) == resMeta.fitsHistory.end()) {
            resMeta.fitsHistory.push_back(h);
        }
    }
}

std::string uniqueWorkspaceName(const WorkspaceRegistry& ws, const std::string& base) {
    if (!ws.contains(base)) return base;
    int suffix = 1;
    std::string candidate = base + "_" + std::to_string(suffix);
    while (ws.contains(candidate)) {
        ++suffix;
        candidate = base + "_" + std::to_string(suffix);
    }
    return candidate;
}

} // namespace

void RcAstroAlgorithm::execute(WorkspaceRegistry& workspace,
                               const std::map<std::string, std::string>& config,
                               ProgressCallback progress) {
    std::string productKey = config.count("product") ? config.at("product") : "";
    if (productKey.empty()) {
        throw std::runtime_error("RcAstroAlgorithm requires a 'product' key (e.g. bxt, sxt, nxt).");
    }

    std::string inputName = config.count("input_name")
                                ? config.at("input_name")
                                : (config.count("target") ? config.at("target") : "");
    if (inputName.empty()) {
        throw std::runtime_error("RcAstroAlgorithm requires 'input_name' (or 'target').");
    }

    std::string outputName = config.count("output_name") ? config.at("output_name") : "";
    if (outputName.empty()) {
        outputName = inputName;
    }

    if (!workspace.contains(inputName)) {
        throw std::runtime_error("Input image not found in workspace: " + inputName);
    }

    WorkspaceElement elem = workspace.getElement(inputName);
    ImageVariant inputImg;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        inputImg = std::get<GrayscaleImagePtr>(elem);
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        inputImg = std::get<RGBImagePtr>(elem);
    } else {
        throw std::runtime_error("RC-Astro CLI tools operate on single Grayscale or RGB images (not batches).");
    }

    std::string binaryPath = RcAstroClient::resolveBinaryPath();
    if (binaryPath.empty()) {
        throw std::runtime_error(
            "rc-astro CLI binary not found. Install rc-astro on PATH or configure its path in Preferences.");
    }

    RcAstroProductSchema schema;
    std::string schemaErr;
    if (!RcAstroClient::queryProductSchema(productKey, schema, &schemaErr, binaryPath)) {
        throw std::runtime_error("Failed to query RC-Astro product '" + productKey + "': " + schemaErr);
    }

    Logger::header("RC-Astro",
                   QString("Running %1 (%2) on '%3'")
                       .arg(QString::fromStdString(schema.displayName),
                            QString::fromStdString(schema.key),
                            QString::fromStdString(inputName)));

    // Create temporary working directory inside configured TemporaryFolder
    QString tempBase = QString::fromStdString(Preferences::instance().getTemporaryFolder());
    if (tempBase.isEmpty() || !QDir(tempBase).exists()) {
        tempBase = QDir::tempPath();
    }
    QTemporaryDir tempDir(QDir(tempBase).filePath("blastro_rcastro_XXXXXX"));
    if (!tempDir.isValid()) {
        throw std::runtime_error("Failed to create temporary directory for RC-Astro CLI.");
    }

    std::string inputPath = QDir(tempDir.path()).filePath("input.fits").toStdString();
    std::string outputPath = QDir(tempDir.path()).filePath("output.fits").toStdString();

    const ImageMetadata origMeta = metadataOf(inputImg);
    const std::string inputRowOrder = normalizedRowOrder(origMeta);

    FitsIO fitsIo;
    if (!fitsIo.writeImage(inputPath, inputImg)) {
        throw std::runtime_error("Failed to write temporary FITS input for RC-Astro CLI.");
    }

    QStringList args = RcAstroClient::buildRunArguments(
        schema, inputPath, outputPath, config, schema.schemaVersion);

    Logger::info("RC-Astro",
                 QString("Executing: %1 %2")
                     .arg(QString::fromStdString(binaryPath), args.join(' ')));

    QProcess proc;
    proc.start(QString::fromStdString(binaryPath), args);
    if (!proc.waitForStarted(10000)) {
        throw std::runtime_error("Failed to start rc-astro process: " + proc.errorString().toStdString());
    }

    QByteArray stdoutBuf;
    std::vector<std::string> completedOutputs;
    std::string lastError;

    auto processLine = [&](const QByteArray& rawLine) {
        QByteArray trimmed = rawLine.trimmed();
        if (trimmed.isEmpty()) return;

        QJsonParseError perr;
        QJsonDocument doc = QJsonDocument::fromJson(trimmed, &perr);
        if (perr.error != QJsonParseError::NoError || !doc.isObject()) {
            Logger::info("RC-Astro", QString::fromUtf8(trimmed));
            return;
        }

        QJsonObject obj = doc.object();
        QString event = obj.value("event").toString();

        if (event == "progress") {
            double done = obj.value("done").toDouble(0.0);
            int pct = std::clamp(static_cast<int>(std::llround(done)), 0, 100);
            if (progress) progress(pct);
        } else if (event == "status") {
            QString phase = obj.value("phase").toString();
            QString msg = obj.value("message").toString();
            QString outFile = obj.value("output").toString();
            if (phase == "complete") {
                if (!outFile.isEmpty()) {
                    completedOutputs.push_back(outFile.toStdString());
                }
                Logger::info("RC-Astro",
                             outFile.isEmpty() ? QString("Status: %1").arg(msg)
                                               : QString("Completed output: %1").arg(QFileInfo(outFile).fileName()));
            } else if (!msg.isEmpty()) {
                Logger::info("RC-Astro", msg);
            }
        } else if (event == "warning") {
            Logger::warning("RC-Astro", obj.value("message").toString());
        } else if (event == "error") {
            QString msg = obj.value("message").toString();
            lastError = msg.toStdString();
            Logger::error("RC-Astro", msg);
        } else if (event == "info") {
            QString topic = obj.value("topic").toString();
            if (topic == "version") {
                Logger::info("RC-Astro",
                             QString("CLI v%1 (schema v%2)")
                                 .arg(obj.value("cliVersion").toString())
                                 .arg(obj.value("schemaVersion").toInt()));
            } else if (topic == "device") {
                QString dev = obj.value("device").toString().toUpper();
                QString devName = obj.value("name").toString();
                QString provider = obj.value("provider").toString();
                QString desc = QString("Compute device: %1").arg(dev);
                if (!devName.isEmpty()) desc += QString(" (%1)").arg(devName);
                if (!provider.isEmpty()) desc += QString(" [%1]").arg(provider);
                Logger::info("RC-Astro", desc);
            } else if (topic == "modelDownload") {
                QString status = obj.value("status").toString();
                QString file = obj.value("file").toString();
                if (status == "downloading") {
                    Logger::info("RC-Astro", QString("Downloading ML model: %1...").arg(file));
                } else if (status == "downloaded") {
                    Logger::info("RC-Astro", QString("Downloaded ML model: %1").arg(file));
                }
            } else if (topic == "license") {
                QString msg = obj.value("message").toString();
                if (!msg.isEmpty()) Logger::info("RC-Astro", msg);
            } else if (topic == "update") {
                QString cur = obj.value("current").toString();
                QString newest = obj.value("new").toString();
                Logger::info("RC-Astro",
                             QString("RC-Astro CLI update available: %1 -> %2").arg(cur, newest));
            }
        }
    };

    while (proc.state() != QProcess::NotRunning) {
        proc.waitForReadyRead(200);
        stdoutBuf.append(proc.readAllStandardOutput());
        int nlIdx = -1;
        while ((nlIdx = stdoutBuf.indexOf('\n')) >= 0) {
            QByteArray line = stdoutBuf.left(nlIdx);
            stdoutBuf.remove(0, nlIdx + 1);
            processLine(line);
        }
    }
    stdoutBuf.append(proc.readAllStandardOutput());
    if (!stdoutBuf.isEmpty()) {
        for (const QByteArray& line : stdoutBuf.split('\n')) {
            processLine(line);
        }
    }

    QByteArray stderrData = proc.readAllStandardError().trimmed();
    int exitCode = proc.exitCode();
    if (proc.exitStatus() != QProcess::NormalExit || exitCode != 0) {
        if (exitCode == 77) {
            std::string msg = lastError.empty()
                                  ? ("Product '" + schema.displayName +
                                     "' is not licensed on this machine. Use the License button or run 'rc-astro license'.")
                                  : lastError;
            throw std::runtime_error("RC-Astro license required: " + msg);
        }
        std::string msg = !lastError.empty()
                              ? lastError
                              : (!stderrData.isEmpty()
                                     ? stderrData.toStdString()
                                     : ("rc-astro exited with code " + std::to_string(exitCode)));
        throw std::runtime_error("RC-Astro CLI failed: " + msg);
    }

    if (progress) progress(100);

    // Load primary output
    std::string primaryFile = outputPath;
    if (!QFileInfo::exists(QString::fromStdString(primaryFile)) && !completedOutputs.empty()) {
        primaryFile = completedOutputs.front();
    }
    if (!QFileInfo::exists(QString::fromStdString(primaryFile))) {
        throw std::runtime_error("RC-Astro CLI completed without producing expected output file.");
    }

    ImageVariant primaryResult = fitsIo.readImage(primaryFile);
    mergeResultMetadata(primaryResult, origMeta, inputRowOrder);

    if (std::holds_alternative<GrayscaleImagePtr>(primaryResult)) {
        workspace.registerElement(outputName, std::get<GrayscaleImagePtr>(primaryResult));
    } else {
        workspace.registerElement(outputName, std::get<RGBImagePtr>(primaryResult));
    }

    // Load any additional outputs (e.g. StarXTerminator --stars companion file)
    QString primaryCanon = QFileInfo(QString::fromStdString(primaryFile)).canonicalFilePath();
    for (const std::string& extraPath : completedOutputs) {
        QFileInfo extraInfo(QString::fromStdString(extraPath));
        if (!extraInfo.exists()) continue;
        if (!primaryCanon.isEmpty() && extraInfo.canonicalFilePath() == primaryCanon) continue;
        if (extraPath == primaryFile) continue;

        ImageVariant extraImg = fitsIo.readImage(extraPath);
        mergeResultMetadata(extraImg, origMeta, inputRowOrder);

        QString baseName = extraInfo.completeBaseName();
        QString suffix = "extra";
        if (baseName.startsWith("output_") && baseName.size() > 7) {
            suffix = baseName.mid(7);
        } else if (!baseName.isEmpty() && baseName != "output") {
            suffix = baseName;
        }
        std::string extraWsName = uniqueWorkspaceName(workspace, outputName + "_" + suffix.toStdString());
        if (std::holds_alternative<GrayscaleImagePtr>(extraImg)) {
            workspace.registerElement(extraWsName, std::get<GrayscaleImagePtr>(extraImg));
        } else {
            workspace.registerElement(extraWsName, std::get<RGBImagePtr>(extraImg));
        }
        Logger::info("RC-Astro",
                     QString("Registered companion output image '%1'").arg(QString::fromStdString(extraWsName)));
    }
}

} // namespace blastro
