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

#include "algorithms/StarNetAlgorithm.h"
#include "algorithms/ExternalCliUtils.h"
#include "algorithms/StarNetClient.h"
#include "algorithms/StretchingAlgorithm.h"
#include "core/GrayscaleImage.h"
#include "core/Logger.h"
#include "core/RGBImage.h"
#include "io/FitsIO.h"
#include "io/TiffIO.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <algorithm>
#include <array>
#include <cmath>
#include <omp.h>
#include <stdexcept>

namespace blastro {

namespace {

bool readBoolCfg(const std::map<std::string, std::string>& cfg, const std::string& key, bool defVal) {
    auto it = cfg.find("param_" + key);
    if (it == cfg.end()) it = cfg.find(key);
    if (it == cfg.end()) return defVal;
    const std::string& s = it->second;
    if (s == "true" || s == "1" || s == "yes" || s == "on") return true;
    if (s == "false" || s == "0" || s == "no" || s == "off") return false;
    return defVal;
}

// Analytical inverse of MTF(x, m): inverse MTF is MTF(y, 1 - m)
inline float inverseMtfPixel(float y, double bp, double wp, double mp) {
    double mInv = std::clamp(1.0 - mp, 1e-6, 1.0 - 1e-6);
    double yc = std::clamp(static_cast<double>(y), 0.0, 1.0);
    double num = (mInv - 1.0) * yc;
    double den = (2.0 * mInv - 1.0) * yc - mInv;
    double xNorm = (std::abs(den) > 1e-12) ? std::clamp(num / den, 0.0, 1.0) : yc;
    return static_cast<float>(bp + xNorm * (wp - bp));
}

void applyInverseMtfInPlace(ImageVariant& img,
                            const std::array<double, 3>& bp,
                            const std::array<double, 3>& wp,
                            const std::array<double, 3>& mp) {
    if (std::holds_alternative<GrayscaleImagePtr>(img)) {
        auto g = std::get<GrayscaleImagePtr>(img);
        float* data = g->buffer()->data();
        const size_t n = static_cast<size_t>(g->width()) * g->height();
#pragma omp parallel for schedule(static)
        for (size_t i = 0; i < n; ++i) {
            data[i] = inverseMtfPixel(data[i], bp[0], wp[0], mp[0]);
        }
    } else {
        auto rgb = std::get<RGBImagePtr>(img);
        const size_t n = static_cast<size_t>(rgb->width()) * rgb->height();
        std::array<GrayscaleImagePtr, 3> chans = {rgb->r(), rgb->g(), rgb->b()};
        for (int c = 0; c < 3; ++c) {
            float* data = chans[c]->buffer()->data();
            const double b = bp[c], w = wp[c], m = mp[c];
#pragma omp parallel for schedule(static)
            for (size_t i = 0; i < n; ++i) {
                data[i] = inverseMtfPixel(data[i], b, w, m);
            }
        }
    }
}

ImageVariant synthesizeStarLayer(const ImageVariant& orig, const ImageVariant& starless, bool linear) {
    auto computePixel = [linear](float o, float s) -> float {
        if (linear) {
            return std::max(0.0f, o - s);
        }
        float denom = std::max(1e-5f, 1.0f - std::clamp(s, 0.0f, 1.0f));
        return std::clamp((o - s) / denom, 0.0f, 1.0f);
    };

    if (std::holds_alternative<GrayscaleImagePtr>(orig) && std::holds_alternative<GrayscaleImagePtr>(starless)) {
        auto oImg = std::get<GrayscaleImagePtr>(orig);
        auto sImg = std::get<GrayscaleImagePtr>(starless);
        auto out = std::make_shared<GrayscaleImage>(oImg->width(), oImg->height());
        const float* od = oImg->buffer()->data();
        const float* sd = sImg->buffer()->data();
        float* dd = out->buffer()->data();
        const size_t n = static_cast<size_t>(oImg->width()) * oImg->height();
#pragma omp parallel for schedule(static)
        for (size_t i = 0; i < n; ++i) {
            dd[i] = computePixel(od[i], sd[i]);
        }
        return out;
    }
    auto oImg = std::get<RGBImagePtr>(orig);
    auto sImg = std::get<RGBImagePtr>(starless);
    auto out = std::make_shared<RGBImage>(oImg->width(), oImg->height());
    const size_t n = static_cast<size_t>(oImg->width()) * oImg->height();
    std::array<GrayscaleImagePtr, 3> oCh = {oImg->r(), oImg->g(), oImg->b()};
    std::array<GrayscaleImagePtr, 3> sCh = {sImg->r(), sImg->g(), sImg->b()};
    std::array<GrayscaleImagePtr, 3> dCh = {out->r(), out->g(), out->b()};
    for (int c = 0; c < 3; ++c) {
        const float* od = oCh[c]->buffer()->data();
        const float* sd = sCh[c]->buffer()->data();
        float* dd = dCh[c]->buffer()->data();
#pragma omp parallel for schedule(static)
        for (size_t i = 0; i < n; ++i) {
            dd[i] = computePixel(od[i], sd[i]);
        }
    }
    return out;
}

} // namespace

void StarNetAlgorithm::execute(WorkspaceRegistry& workspace,
                               const std::map<std::string, std::string>& config,
                               ProgressCallback progress) {
    std::string inputName = config.count("input_name")
                                ? config.at("input_name")
                                : (config.count("target") ? config.at("target") : "");
    if (inputName.empty()) {
        throw std::runtime_error("StarNetAlgorithm requires 'input_name' (or 'target').");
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
        throw std::runtime_error("StarNet operates on single Grayscale or RGB images (not batches).");
    }

    std::string binOverride = config.count("binary") ? config.at("binary") : "";
    StarNetInfo info = StarNetClient::probeBinary(binOverride);
    if (info.binaryPath.empty() || info.mode == StarNetMode::Unknown) {
        throw std::runtime_error(
            "StarNet CLI binary not found. Install starnet2 or starnet++ on PATH or configure its path in Preferences.");
    }

    const bool linear = readBoolCfg(config, "linear", true);
    const bool genStars = readBoolCfg(config, "generate_stars", false);
    const bool genMask = readBoolCfg(config, "generate_mask", false);

    Logger::header("StarNet",
                   QString("Running %1 on '%2'")
                       .arg(QString::fromStdString(info.productName),
                            QString::fromStdString(inputName)));

    auto tempDir = external_cli::createExternalTempDir("blastro_starnet");
    const ImageMetadata origMeta = external_cli::metadataOf(inputImg);
    const std::string inputRowOrder = external_cli::normalizedRowOrder(origMeta);

    if (info.mode == StarNetMode::ModernV2) {
        std::string inputPath = QDir(tempDir->path()).filePath("input.fits").toStdString();
        std::string outputPath = QDir(tempDir->path()).filePath("output.fits").toStdString();
        std::string maskPath = genMask ? QDir(tempDir->path()).filePath("output_mask.fits").toStdString() : "";
        std::string unscreenPath = genStars ? QDir(tempDir->path()).filePath("output_stars.fits").toStdString() : "";

        FitsIO fitsIo;
        if (!fitsIo.writeImage(inputPath, inputImg)) {
            throw std::runtime_error("Failed to write temporary FITS input for StarNet2.");
        }

        QStringList args = StarNetClient::buildModernArgs(inputPath, outputPath, maskPath, unscreenPath, config);
        Logger::info("StarNet", QString("Executing: %1 %2")
                                    .arg(QString::fromStdString(info.binaryPath), args.join(' ')));

        QProcess proc;
        proc.start(QString::fromStdString(info.binaryPath), args);
        if (!proc.waitForStarted(10000)) {
            throw std::runtime_error("Failed to start StarNet2 process: " + proc.errorString().toStdString());
        }

        QByteArray stderrBuf;
        QByteArray allStderr;
        auto handleStderrLine = [&](const QByteArray& line) {
            QByteArray trimmed = line.trimmed();
            if (trimmed.isEmpty()) return;
            int pct = 0;
            std::string msg;
            if (StarNetClient::parseModernProgressLine(trimmed, pct, &msg)) {
                if (progress) progress(pct);
                if (!msg.empty()) Logger::info("StarNet", QString::fromStdString(msg));
            } else {
                Logger::info("StarNet", QString::fromUtf8(trimmed));
            }
        };

        while (proc.state() != QProcess::NotRunning) {
            proc.waitForReadyRead(200);
            QByteArray errChunk = proc.readAllStandardError();
            if (!errChunk.isEmpty()) {
                allStderr.append(errChunk);
                stderrBuf.append(errChunk);
                int nl = -1;
                while ((nl = stderrBuf.indexOf('\n')) >= 0) {
                    handleStderrLine(stderrBuf.left(nl));
                    stderrBuf.remove(0, nl + 1);
                }
            }
            QByteArray outChunk = proc.readAllStandardOutput().trimmed();
            if (!outChunk.isEmpty()) {
                Logger::info("StarNet", QString::fromUtf8(outChunk));
            }
        }
        QByteArray remErr = proc.readAllStandardError();
        if (!remErr.isEmpty()) {
            allStderr.append(remErr);
            stderrBuf.append(remErr);
        }
        for (const QByteArray& line : stderrBuf.split('\n')) {
            handleStderrLine(line);
        }

        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            throw std::runtime_error("StarNet2 failed (exit " + std::to_string(proc.exitCode()) + "): " +
                                     allStderr.trimmed().toStdString());
        }

        if (progress) progress(100);
        if (!QFileInfo::exists(QString::fromStdString(outputPath))) {
            throw std::runtime_error("StarNet2 completed without producing output FITS file.");
        }

        ImageVariant result = fitsIo.readImage(outputPath);
        external_cli::mergeResultMetadata(result, origMeta, inputRowOrder);
        if (std::holds_alternative<GrayscaleImagePtr>(result)) {
            workspace.registerElement(outputName, std::get<GrayscaleImagePtr>(result));
        } else {
            workspace.registerElement(outputName, std::get<RGBImagePtr>(result));
        }

        auto registerCompanion = [&](const std::string& path, const std::string& suffix) {
            if (path.empty() || !QFileInfo::exists(QString::fromStdString(path))) return;
            ImageVariant extra = fitsIo.readImage(path);
            external_cli::mergeResultMetadata(extra, origMeta, inputRowOrder);
            std::string wsName = external_cli::uniqueWorkspaceName(workspace, outputName + "_" + suffix);
            if (std::holds_alternative<GrayscaleImagePtr>(extra)) {
                workspace.registerElement(wsName, std::get<GrayscaleImagePtr>(extra));
            } else {
                workspace.registerElement(wsName, std::get<RGBImagePtr>(extra));
            }
            Logger::info("StarNet", QString("Registered companion image '%1'").arg(QString::fromStdString(wsName)));
        };
        registerCompanion(unscreenPath, "stars");
        registerCompanion(maskPath, "mask");
        return;
    }

    // Legacy StarNet++ v2 CLI path: strict 16-bit uncompressed TIFF + CWD set to binary directory
    if (!TiffIO::isAvailable()) {
        throw std::runtime_error("Legacy StarNet++ requires 16-bit TIFF support, but libtiff is unavailable in this build.");
    }

    ImageVariant workImg = inputImg;
    std::array<double, 3> bp = {0.0, 0.0, 0.0};
    std::array<double, 3> wp = {1.0, 1.0, 1.0};
    std::array<double, 3> mp = {0.5, 0.5, 0.5};
    if (linear) {
        if (std::holds_alternative<GrayscaleImagePtr>(inputImg)) {
            auto g = std::get<GrayscaleImagePtr>(inputImg);
            StretchingAlgorithm::computeAutoStretchParams(g, 1, bp[0], wp[0], mp[0]);
            workImg = StretchingAlgorithm::stretchHistogramGrayscale(g, bp[0], wp[0], mp[0]);
        } else {
            auto rgb = std::get<RGBImagePtr>(inputImg);
            StretchingAlgorithm::computeAutoStretchParamsRGB(rgb, 1, false, bp, wp, mp);
            workImg = StretchingAlgorithm::stretchHistogramRGB(rgb, bp, wp, mp, false);
        }
    }

    std::string inputTiff = QDir(tempDir->path()).filePath("input.tif").toStdString();
    std::string outputTiff = QDir(tempDir->path()).filePath("output.tif").toStdString();

    TiffIO tiffIo;
    ImageExportOptions tiffOpts;
    tiffOpts.bitDepth = 16;
    tiffOpts.isFloat = false;
    tiffOpts.tiffCompression = ImageExportOptions::TiffCompression::None;
    if (!tiffIo.writeImage(inputTiff, workImg, tiffOpts)) {
        throw std::runtime_error("Failed to write temporary 16-bit uncompressed TIFF for legacy StarNet++.");
    }

    QStringList args = StarNetClient::buildLegacyArgs(inputTiff, outputTiff, config);
    QString binDir = QFileInfo(QString::fromStdString(info.binaryPath)).absolutePath();
    Logger::info("StarNet", QString("Executing (cwd=%1): %2 %3")
                                .arg(binDir, QString::fromStdString(info.binaryPath), args.join(' ')));

    QProcess proc;
    proc.setWorkingDirectory(binDir);
    proc.start(QString::fromStdString(info.binaryPath), args);
    if (!proc.waitForStarted(10000)) {
        throw std::runtime_error("Failed to start legacy StarNet++ process: " + proc.errorString().toStdString());
    }

    QByteArray stdoutBuf;
    while (proc.state() != QProcess::NotRunning) {
        proc.waitForReadyRead(200);
        stdoutBuf.append(proc.readAllStandardOutput());
        int nl = -1;
        while ((nl = stdoutBuf.indexOf('\n')) >= 0) {
            QByteArray line = stdoutBuf.left(nl);
            stdoutBuf.remove(0, nl + 1);
            int pct = 0;
            if (StarNetClient::parseLegacyProgressLine(line, pct)) {
                if (progress) progress(pct);
            } else if (!line.trimmed().isEmpty()) {
                Logger::info("StarNet", QString::fromUtf8(line.trimmed()));
            }
        }
    }

    QByteArray stderrData = proc.readAllStandardError().trimmed();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        throw std::runtime_error("Legacy StarNet++ failed (exit " + std::to_string(proc.exitCode()) + "): " +
                                 stderrData.toStdString());
    }

    if (progress) progress(100);
    if (!QFileInfo::exists(QString::fromStdString(outputTiff))) {
        throw std::runtime_error("Legacy StarNet++ completed without producing output TIFF.");
    }

    ImageVariant result = tiffIo.readImage(outputTiff);
    if (linear) {
        applyInverseMtfInPlace(result, bp, wp, mp);
    }
    external_cli::metadataOf(result) = origMeta;
    external_cli::metadataOf(result).fitsHistory.push_back("StarNet++ star removal");

    if (std::holds_alternative<GrayscaleImagePtr>(result)) {
        workspace.registerElement(outputName, std::get<GrayscaleImagePtr>(result));
    } else {
        workspace.registerElement(outputName, std::get<RGBImagePtr>(result));
    }

    if (genStars) {
        ImageVariant stars = synthesizeStarLayer(inputImg, result, linear);
        external_cli::metadataOf(stars) = origMeta;
        external_cli::metadataOf(stars).fitsHistory.push_back("StarNet++ extracted star layer");
        std::string starsName = external_cli::uniqueWorkspaceName(workspace, outputName + "_stars");
        if (std::holds_alternative<GrayscaleImagePtr>(stars)) {
            workspace.registerElement(starsName, std::get<GrayscaleImagePtr>(stars));
        } else {
            workspace.registerElement(starsName, std::get<RGBImagePtr>(stars));
        }
        Logger::info("StarNet", QString("Registered synthesized star layer '%1'").arg(QString::fromStdString(starsName)));
    }
}

} // namespace blastro
