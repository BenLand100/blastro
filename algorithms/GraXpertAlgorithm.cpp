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

#include "algorithms/GraXpertAlgorithm.h"
#include "algorithms/ExternalCliUtils.h"
#include "algorithms/GraXpertClient.h"
#include "core/GrayscaleImage.h"
#include "core/Logger.h"
#include "core/RGBImage.h"
#include "io/FitsIO.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <stdexcept>

namespace blastro {

void GraXpertAlgorithm::execute(WorkspaceRegistry& workspace,
                                const std::map<std::string, std::string>& config,
                                ProgressCallback progress) {
    std::string inputName = config.count("input_name")
                                ? config.at("input_name")
                                : (config.count("target") ? config.at("target") : "");
    if (inputName.empty()) {
        throw std::runtime_error("GraXpertAlgorithm requires 'input_name' (or 'target').");
    }
    std::string outputName = config.count("output_name") ? config.at("output_name") : "";
    if (outputName.empty()) outputName = inputName;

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
        throw std::runtime_error("GraXpert operates on single Grayscale or RGB images (not batches).");
    }

    std::string binOverride = config.count("binary") ? config.at("binary") : "";
    std::string binPath = GraXpertClient::resolveBinaryPath(binOverride);
    if (binPath.empty()) {
        throw std::runtime_error(
            "GraXpert binary not found. Install GraXpert on PATH or configure its path in Preferences.");
    }

    std::string op = config.count("param_operation")
                         ? config.at("param_operation")
                         : (config.count("operation") ? config.at("operation") : "background-extraction");

    Logger::header("GraXpert",
                   QString("Running GraXpert (%1) on '%2'")
                       .arg(QString::fromStdString(op), QString::fromStdString(inputName)));

    auto tempDir = external_cli::createExternalTempDir("blastro_graxpert");
    const std::string inputFileName = "input.fits";
    const std::string outputBaseName = "output";
    std::string inputPath = QDir(tempDir->path()).filePath(QString::fromStdString(inputFileName)).toStdString();
    std::string outputBasePath = QDir(tempDir->path()).filePath(QString::fromStdString(outputBaseName)).toStdString();

    const ImageMetadata origMeta = external_cli::metadataOf(inputImg);
    const std::string inputRowOrder = external_cli::normalizedRowOrder(origMeta);

    FitsIO fitsIo;
    if (!fitsIo.writeImage(inputPath, inputImg)) {
        throw std::runtime_error("Failed to write temporary FITS input for GraXpert.");
    }

    QStringList args = GraXpertClient::buildArgs(inputPath, outputBasePath, config);
    Logger::info("GraXpert", QString("Executing: %1 %2")
                                 .arg(QString::fromStdString(binPath), args.join(' ')));

    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.start(QString::fromStdString(binPath), args);
    if (!proc.waitForStarted(15000)) {
        throw std::runtime_error("Failed to start GraXpert process: " + proc.errorString().toStdString());
    }

    QByteArray outputBuf;
    QByteArray lastLines;
    auto handleLine = [&](const QByteArray& rawLine) {
        QByteArray trimmed = rawLine.trimmed();
        if (trimmed.isEmpty()) return;
        int pct = 0;
        if (GraXpertClient::parseProgressLine(trimmed, pct)) {
            if (progress) progress(pct);
        }
        Logger::info("GraXpert", QString::fromUtf8(trimmed));
        lastLines = trimmed;
    };

    while (proc.state() != QProcess::NotRunning) {
        proc.waitForReadyRead(250);
        outputBuf.append(proc.readAllStandardOutput());
        int nl = -1;
        while ((nl = outputBuf.indexOf('\n')) >= 0) {
            handleLine(outputBuf.left(nl));
            outputBuf.remove(0, nl + 1);
        }
    }
    outputBuf.append(proc.readAllStandardOutput());
    for (const QByteArray& line : outputBuf.split('\n')) {
        handleLine(line);
    }

    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        throw std::runtime_error("GraXpert failed (exit " + std::to_string(proc.exitCode()) + "): " +
                                 lastLines.toStdString());
    }

    if (progress) progress(100);

    GraXpertOutputs outputs = GraXpertClient::locateOutputs(tempDir->path().toStdString(), inputFileName, outputBaseName);
    if (outputs.primaryPath.empty()) {
        throw std::runtime_error("GraXpert completed without producing expected output FITS file.");
    }

    ImageVariant primaryResult = fitsIo.readImage(outputs.primaryPath);
    external_cli::mergeResultMetadata(primaryResult, origMeta, inputRowOrder);
    external_cli::metadataOf(primaryResult).fitsHistory.push_back("GraXpert (" + op + ")");

    if (std::holds_alternative<GrayscaleImagePtr>(primaryResult)) {
        workspace.registerElement(outputName, std::get<GrayscaleImagePtr>(primaryResult));
    } else {
        workspace.registerElement(outputName, std::get<RGBImagePtr>(primaryResult));
    }

    if (!outputs.backgroundPath.empty() && QFileInfo::exists(QString::fromStdString(outputs.backgroundPath))) {
        ImageVariant bgImg = fitsIo.readImage(outputs.backgroundPath);
        external_cli::mergeResultMetadata(bgImg, origMeta, inputRowOrder);
        external_cli::metadataOf(bgImg).fitsHistory.push_back("GraXpert background model");
        std::string bgName = external_cli::uniqueWorkspaceName(workspace, outputName + "_bg");
        if (std::holds_alternative<GrayscaleImagePtr>(bgImg)) {
            workspace.registerElement(bgName, std::get<GrayscaleImagePtr>(bgImg));
        } else {
            workspace.registerElement(bgName, std::get<RGBImagePtr>(bgImg));
        }
        Logger::info("GraXpert", QString("Registered background model '%1'").arg(QString::fromStdString(bgName)));
    }
}

} // namespace blastro
