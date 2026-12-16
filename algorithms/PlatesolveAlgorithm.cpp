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

#include "PlatesolveAlgorithm.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "core/TempDirectory.h"
#include "core/Preferences.h"
#include "core/Logger.h"
#include "io/FitsIO.h"
#include <QProcess>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QElapsedTimer>
#include <CCfits/CCfits>
#include <cmath>
#include <atomic>
#include <omp.h>
#include <stdexcept>
#include "PreprocessingPipeline.h"

namespace blastro {

static bool readWcsFile(const std::string& wcsPath, ImageMetadata& metadata) {
    try {
        std::unique_ptr<CCfits::FITS> pInfile(new CCfits::FITS(wcsPath, CCfits::Read, false));
        fitsfile* fptr = pInfile->fitsPointer();
        int nkeys = 0;
        int status = 0;
        fits_get_hdrspace(fptr, &nkeys, nullptr, &status);
        for (int i = 1; i <= nkeys; ++i) {
            char keyname[FLEN_KEYWORD] = {0};
            char value[FLEN_VALUE] = {0};
            char comment[FLEN_COMMENT] = {0};
            fits_read_keyn(fptr, i, keyname, value, comment, &status);
            if (status == 0) {
                std::string name = keyname;
                if (name == "SIMPLE" || name == "BITPIX" || name == "NAXIS" || name == "NAXIS1" || name == "NAXIS2" || 
                    name == "NAXIS3" || name == "EXTEND" || name == "BSCALE" || name == "BZERO" || name == "COMMENT" || name == "HISTORY") {
                    continue;
                }
                std::string valStr = value;
                if (valStr.size() >= 2 && valStr.front() == '\'' && valStr.back() == '\'') {
                    valStr = valStr.substr(1, valStr.size() - 2);
                    while (!valStr.empty() && valStr.back() == ' ') {
                        valStr.pop_back();
                    }
                }
                metadata.fitsKeywords[name] = valStr;
            } else {
                status = 0;
            }
        }

        auto getDouble = [&](const std::string& key, double& outVal) {
            auto it = metadata.fitsKeywords.find(key);
            if (it != metadata.fitsKeywords.end()) {
                try {
                    outVal = std::stod(it->second);
                    return true;
                } catch (...) {}
            }
            return false;
        };

        double crval1 = 0.0, crval2 = 0.0;
        if (getDouble("CRVAL1", crval1) && getDouble("CRVAL2", crval2)) {
            metadata.wcsSolved = true;
            metadata.wcsRaCenter = crval1;
            metadata.wcsDecCenter = crval2;

            double cd11 = 0.0, cd12 = 0.0, cd21 = 0.0, cd22 = 0.0;
            bool hasCD = getDouble("CD1_1", cd11) && getDouble("CD1_2", cd12) &&
                         getDouble("CD2_1", cd21) && getDouble("CD2_2", cd22);
            if (hasCD) {
                metadata.wcsPixelScale = std::sqrt(cd11 * cd11 + cd21 * cd21) * 3600.0;
                metadata.wcsRotation = std::atan2(cd12, cd11) * 180.0 / 3.14159265358979323846;
            } else {
                double cdelt1 = 0.0;
                if (getDouble("CDELT1", cdelt1)) {
                    metadata.wcsPixelScale = std::abs(cdelt1) * 3600.0;
                }
                getDouble("CROTA2", metadata.wcsRotation);
            }
            return true;
        }
    } catch (...) {}
    return false;
}

void PlatesolveAlgorithm::execute(WorkspaceRegistry& workspace, 
                                 const std::map<std::string, std::string>& config, 
                                 ProgressCallback progress) {
    std::string inputName = config.at("input_name");
    std::string solver = config.count("solver") ? config.at("solver") : "astap";
    
    double raHint = config.count("ra_hint") ? std::stod(config.at("ra_hint")) : -1.0;
    double decHint = config.count("dec_hint") ? std::stod(config.at("dec_hint")) : -99.0;
    double focalLength = config.count("focal_length") ? std::stod(config.at("focal_length")) : 0.0;
    double pixelSize = config.count("pixel_size") ? std::stod(config.at("pixel_size")) : 0.0;

    WorkspaceElement elem = workspace.getElement(inputName);

    std::string binaryPath;
    if (solver == "astap") {
        binaryPath = Preferences::instance().getAstapBinaryPath();
    } else {
        binaryPath = Preferences::instance().getSolveFieldBinaryPath();
    }

    if (binaryPath.empty() || !QFile::exists(QString::fromStdString(binaryPath))) {
        throw std::runtime_error("Platesolver binary not found at path: " + binaryPath);
    }

    // 1. Initial process logging
    Logger::header("Platesolve", QString("Starting platesolving execution for '%1' using %2 engine")
                    .arg(QString::fromStdString(inputName))
                    .arg(QString::fromStdString(solver)));

    Logger::info("Platesolve", QString("Solver executable binary: %1").arg(QString::fromStdString(binaryPath)));

    if (raHint >= 0.0 && decHint >= -90.0) {
        Logger::info("Platesolve", QString("Search mode: Hinted (RA = %1 deg, DEC = %2 deg)")
                     .arg(raHint, 0, 'f', 4).arg(decHint, 0, 'f', 4));
    } else {
        Logger::info("Platesolve", "Search mode: Blind solve (no sky coordinate hints specified)");
    }

    if (focalLength > 0.0 && pixelSize > 0.0) {
        double calcScale = (pixelSize / focalLength) * 206.265;
        Logger::info("Platesolve", QString("Optical setup: Focal length = %1 mm, Pixel size = %2 um (Scale ~ %3 arcsec/px)")
                     .arg(focalLength, 0, 'f', 1)
                     .arg(pixelSize, 0, 'f', 2)
                     .arg(calcScale, 0, 'f', 2));
    } else {
        Logger::info("Platesolve", "Optical setup: Auto scale (focal length or pixel size not provided)");
    }

    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        auto img = std::get<GrayscaleImagePtr>(elem);
        Logger::info("Platesolve", QString("Target element type: Grayscale Image (%1 x %2)")
                     .arg(img->width()).arg(img->height()));
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto img = std::get<RGBImagePtr>(elem);
        Logger::info("Platesolve", QString("Target element type: RGB Image (%1 x %2)")
                     .arg(img->width()).arg(img->height()));
    } else if (std::holds_alternative<ImageBatchPtr>(elem)) {
        auto batch = std::get<ImageBatchPtr>(elem);
        int threads = Preferences::instance().getThreadCount();
        if (threads <= 0) threads = 4;
        Logger::info("Platesolve", QString("Target element type: Image Batch (%1 frames, %2 parallel threads)")
                     .arg(batch->count()).arg(threads));
    }

    auto extractHintsFromMetadata = [](const ImageMetadata& metadata,
                                       double& effRa, double& effDec,
                                       double& effFocal, double& effPixel,
                                       double& effScale) {
        auto getDoubleKey = [&](const std::string& key, double& outVal) -> bool {
            auto it = metadata.fitsKeywords.find(key);
            if (it == metadata.fitsKeywords.end()) return false;
            try {
                outVal = std::stod(it->second);
                return std::isfinite(outVal);
            } catch (...) {
                return false;
            }
        };

        if (effRa < 0.0 || effDec < -90.0) {
            double ra = -1.0, dec = -99.0;
            if ((getDoubleKey("RA", ra) && getDoubleKey("DEC", dec)) ||
                (getDoubleKey("CRVAL1", ra) && getDoubleKey("CRVAL2", dec))) {
                if (ra >= 0.0 && ra <= 360.0 && dec >= -90.0 && dec <= 90.0) {
                    effRa = ra;
                    effDec = dec;
                }
            }
        }
        if (effFocal <= 0.0) {
            double fl = 0.0;
            if (getDoubleKey("FOCALLEN", fl) && fl > 0.0) {
                effFocal = fl;
            }
        }
        if (effPixel <= 0.0) {
            double px = 0.0;
            if ((getDoubleKey("XPIXSZ", px) && px > 0.0) ||
                (getDoubleKey("PIXSIZE1", px) && px > 0.0)) {
                effPixel = px;
            }
        }
        if (effFocal > 0.0 && effPixel > 0.0) {
            effScale = (effPixel / effFocal) * 206.265;
        } else if (effScale <= 0.0) {
            double sc = 0.0;
            if ((getDoubleKey("SCALE", sc) && sc > 0.0) ||
                (getDoubleKey("SECPIX1", sc) && sc > 0.0)) {
                effScale = sc;
            }
        }
    };

    auto runSolverOnce = [&](const std::string& fitsPath,
                             ImageMetadata& metadata,
                             double effRa, double effDec,
                             double effFocal, double effPixel,
                             double effScale) -> bool {
        QFileInfo fi(QString::fromStdString(fitsPath));
        QString tempDir = fi.absolutePath();
        QString baseName = fi.completeBaseName();
        QString wcsPath = QDir(tempDir).filePath(baseName + ".wcs");

        QFile::remove(wcsPath);

        FitsHeaderInfo headerInfo;
        bool hasHeaderInfo = FitsIO::readHeaderInfo(fitsPath, headerInfo);

        QStringList args;
        if (solver == "astap") {
            args << "-f" << QString::fromStdString(fitsPath);
            if (effRa >= 0.0 && effDec >= -90.0) {
                args << "-r" << QString::number(effRa) << "-d" << QString::number(effDec);
            }
            if (effFocal > 0.0 && effPixel > 0.0 && hasHeaderInfo) {
                double fov = (headerInfo.width * effPixel / 1000.0) / effFocal * 57.2958;
                args << "-fov" << QString::number(fov);
            } else if (effScale > 0.0 && hasHeaderInfo) {
                double fov = (headerInfo.width * effScale) / 3600.0;
                args << "-fov" << QString::number(fov);
            }
            args << "-z" << "0";
        } else {
            args << QString::fromStdString(fitsPath)
                 << "--overwrite"
                 << "--no-plots"
                 << "--dir" << tempDir
                 << "--cpulimit" << "30"
                 << "--objs" << "100";
            if (hasHeaderInfo) {
                int maxDim = std::max(headerInfo.width, headerInfo.height);
                if (maxDim >= 3000) {
                    args << "--downsample" << "4";
                } else if (maxDim >= 1500) {
                    args << "--downsample" << "2";
                }
            }
            if (effRa >= 0.0 && effDec >= -90.0) {
                args << "--ra" << QString::number(effRa)
                     << "--dec" << QString::number(effDec)
                     << "--radius" << "10.0";
            }
            if (effScale > 0.0) {
                args << "--scale-units" << "arcsecperpix"
                     << "--scale-low" << QString::number(effScale * 0.85)
                     << "--scale-high" << QString::number(effScale * 1.15);
            }
        }

        Logger::info("Platesolve", QString("Invoking %1 solver on '%2'...").arg(QString::fromStdString(solver)).arg(fi.fileName()));
        Logger::info("Platesolve", QString("Command parameters: %1 %2").arg(QString::fromStdString(binaryPath)).arg(args.join(" ")));

        QProcess proc;
        proc.start(QString::fromStdString(binaryPath), args);
        if (!proc.waitForFinished(45000)) {
            proc.kill();
            proc.waitForFinished(3000);
            Logger::error("Platesolve", QString("Platesolver process timed out after 45s limit on '%1'").arg(fi.fileName()));
            return false;
        }

        QString stdoutOutput = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
        QString stderrOutput = QString::fromUtf8(proc.readAllStandardError()).trimmed();

        if (proc.exitCode() != 0 && solver != "astap") {
            Logger::error("Platesolve", QString("Platesolver exited with code %1 on '%2'").arg(proc.exitCode()).arg(fi.fileName()));
            if (!stderrOutput.isEmpty()) {
                Logger::error("Platesolve", QString("Solver stderr: %1").arg(stderrOutput));
            }
            if (!stdoutOutput.isEmpty()) {
                Logger::info("Platesolve", QString("Solver stdout: %1").arg(stdoutOutput));
            }
            return false;
        }

        if (QFile::exists(wcsPath)) {
            if (readWcsFile(wcsPath.toStdString(), metadata)) {
                QFile::remove(wcsPath);
                Logger::info("Platesolve", QString("Extracted WCS for '%1' (RA: %2 deg, DEC: %3 deg, Scale: %4 arcsec/px, Rot: %5 deg)")
                             .arg(fi.fileName())
                             .arg(metadata.wcsRaCenter, 0, 'f', 4)
                             .arg(metadata.wcsDecCenter, 0, 'f', 4)
                             .arg(metadata.wcsPixelScale, 0, 'f', 2)
                             .arg(metadata.wcsRotation, 0, 'f', 2));
                return true;
            } else {
                Logger::warning("Platesolve", QString("WCS output file '%1' was created but contained unparseable header keys.").arg(wcsPath));
            }
        } else {
            Logger::warning("Platesolve", QString("Solver finished but did not generate a .wcs solution file for '%1'").arg(fi.fileName()));
            if (!stdoutOutput.isEmpty()) {
                QStringList lines = stdoutOutput.split('\n');
                int maxLines = std::min<int>(lines.size(), 5);
                QString trimmedLog;
                for (int i = 0; i < maxLines; ++i) {
                    trimmedLog += lines[i].trimmed() + " ";
                }
                Logger::info("Platesolve", QString("Solver diagnostic stdout: %1").arg(trimmedLog.trimmed()));
            }
            if (!stderrOutput.isEmpty()) {
                Logger::warning("Platesolve", QString("Solver diagnostic stderr: %1").arg(stderrOutput));
            }
        }
        return false;
    };

    auto solveFile = [&](const std::string& fitsPath, ImageMetadata& metadata) -> bool {
        double effRa = raHint;
        double effDec = decHint;
        double effFocal = focalLength;
        double effPixel = pixelSize;
        double effScale = (effFocal > 0.0 && effPixel > 0.0) ? ((effPixel / effFocal) * 206.265) : 0.0;
        extractHintsFromMetadata(metadata, effRa, effDec, effFocal, effPixel, effScale);

        if (runSolverOnce(fitsPath, metadata, effRa, effDec, effFocal, effPixel, effScale)) {
            return true;
        }
        // If a hinted solve failed (e.g. inaccurate mount RA/Dec), retry blind with scale hints
        if (effRa >= 0.0 && effDec >= -90.0) {
            Logger::warning("Platesolve", "Hinted solve failed; retrying blind solve (keeping scale hint if available)...");
            return runSolverOnce(fitsPath, metadata, -1.0, -99.0, effFocal, effPixel, effScale);
        }
        return false;
    };

    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        QElapsedTimer timer;
        timer.start();
        auto img = std::get<GrayscaleImagePtr>(elem);
        std::string tempDir = TempDirectory::createTempDir("platesolve");
        std::string tempFits = tempDir + "/target.fits";
        FitsIO writer;
        if (writer.writeImage(tempFits, img)) {
            ImageMetadata meta = img->metadata();
            if (solveFile(tempFits, meta)) {
                img->setMetadata(meta);
                Logger::success("Platesolve", QString("Successfully solved grayscale image '%1' (RA=%2 deg, DEC=%3 deg) in %4 ms")
                                .arg(QString::fromStdString(inputName))
                                .arg(meta.wcsRaCenter, 0, 'f', 4)
                                .arg(meta.wcsDecCenter, 0, 'f', 4)
                                .arg(timer.elapsed()));
            } else {
                throw std::runtime_error("Platesolver failed to solve grayscale image.");
            }
        }
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        QElapsedTimer timer;
        timer.start();
        auto img = std::get<RGBImagePtr>(elem);
        std::string tempDir = TempDirectory::createTempDir("platesolve");
        std::string tempFits = tempDir + "/target.fits";
        FitsIO writer;
        if (writer.writeImage(tempFits, img)) {
            ImageMetadata meta = img->metadata();
            if (solveFile(tempFits, meta)) {
                img->setMetadata(meta);
                Logger::success("Platesolve", QString("Successfully solved RGB image '%1' (RA=%2 deg, DEC=%3 deg) in %4 ms")
                                .arg(QString::fromStdString(inputName))
                                .arg(meta.wcsRaCenter, 0, 'f', 4)
                                .arg(meta.wcsDecCenter, 0, 'f', 4)
                                .arg(timer.elapsed()));
            } else {
                throw std::runtime_error("Platesolver failed to solve RGB image.");
            }
        }
    } else if (std::holds_alternative<ImageBatchPtr>(elem)) {
        auto batch = std::get<ImageBatchPtr>(elem);
        int count = batch->count();
        std::atomic<int> solvedCount(0);
        std::atomic<int> completedCount(0);
        bool cancelled = false;

        int threads = Preferences::instance().getThreadCount();
        if (threads <= 0) threads = 4;

        #pragma omp parallel for num_threads(threads) schedule(dynamic) shared(cancelled)
        for (int i = 0; i < count; ++i) {
            if (cancelled) continue;
            if (PreprocessingPipeline::isCancelled()) {
                cancelled = true;
                continue;
            }

            if (!batch->isFrameSelected(i)) {
                int c = ++completedCount;
                if (progress) progress(static_cast<int>(100.0 * c / count));
                continue;
            }

            QElapsedTimer frameTimer;
            frameTimer.start();

            std::string path = batch->frameFilepath(i);
            bool isTemp = false;
            if (path.empty()) {
                std::string tempDir = TempDirectory::createTempDir("platesolve");
                path = tempDir + "/target_frame_" + std::to_string(i) + ".fits";
                FitsIO writer;
                writer.writeImage(path, batch->getImage(i));
                isTemp = true;
            }

            FrameMetadata meta = batch->frameMetadata(i);
            bool success = solveFile(path, meta.baseMetadata);
            if (success) {
                batch->setFrameMetadata(i, meta);
                solvedCount++;
            }

            if (isTemp) {
                QFile::remove(QString::fromStdString(path));
            }

            int c = ++completedCount;
            if (success) {
                Logger::info("Platesolve", QString("[%1/%2] Solved frame '%3' (RA=%4 deg, DEC=%5 deg) in %6 ms")
                             .arg(c).arg(count)
                             .arg(QString::fromStdString(batch->frameName(i)))
                             .arg(meta.baseMetadata.wcsRaCenter, 0, 'f', 4)
                             .arg(meta.baseMetadata.wcsDecCenter, 0, 'f', 4)
                             .arg(frameTimer.elapsed()));
            } else {
                Logger::warning("Platesolve", QString("[%1/%2] Failed to solve frame '%3' after %4 ms")
                                .arg(c).arg(count)
                                .arg(QString::fromStdString(batch->frameName(i)))
                                .arg(frameTimer.elapsed()));
            }

            if (progress) {
                progress(static_cast<int>(100.0 * c / count));
            }
        }

        if (cancelled) {
            throw std::runtime_error("Platesolving was cancelled by user.");
        }

        Logger::success("Platesolve", QString("Finished platesolving batch. Solved %1 / %2 frames.").arg(solvedCount.load()).arg(count));
    }
}

} // namespace blastro
