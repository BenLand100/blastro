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

#include "ui/WorkflowRunner.h"
#include "ui/MainWindow.h"
#include "ui/WorkspaceArea.h"
#include "ui/WorkspaceImageWindow.h"
#include "ui/PreprocessingWizardDialog.h"
#include "ui/ColorCalibrationDialog.h"
#include "ui/StretchingDialog.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include "io/FitsIO.h"
#include "io/QtImageIO.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QTimer>
#include <QMdiSubWindow>
#include <QPixmap>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace blastro {

namespace {

struct BufferStats {
    double minVal = 0.0;
    double maxVal = 0.0;
    double medianVal = 0.0;
    size_t nanCount = 0;
    size_t totalCount = 0;
};

BufferStats computeBufferStats(const ImageBufferPtr& buf) {
    BufferStats s;
    if (!buf) return s;
    const size_t n = static_cast<size_t>(buf->width()) * static_cast<size_t>(buf->height());
    s.totalCount = n;
    const float* data = buf->data();

    std::vector<float> valid;
    valid.reserve(n);
    double minV = std::numeric_limits<double>::infinity();
    double maxV = -std::numeric_limits<double>::infinity();

    for (size_t i = 0; i < n; ++i) {
        float v = data[i];
        if (std::isnan(v) || std::isinf(v)) {
            s.nanCount++;
        } else {
            if (v < minV) minV = v;
            if (v > maxV) maxV = v;
            valid.push_back(v);
        }
    }

    if (!valid.empty()) {
        s.minVal = minV;
        s.maxVal = maxV;
        size_t mid = valid.size() / 2;
        std::nth_element(valid.begin(), valid.begin() + mid, valid.end());
        s.medianVal = valid[mid];
    }
    return s;
}

QJsonObject statsToJson(const BufferStats& s) {
    QJsonObject obj;
    obj["min"] = s.minVal;
    obj["max"] = s.maxVal;
    obj["median"] = s.medianVal;
    obj["nan_count"] = static_cast<qint64>(s.nanCount);
    obj["nan_fraction"] = (s.totalCount > 0) ? (static_cast<double>(s.nanCount) / static_cast<double>(s.totalCount)) : 0.0;
    return obj;
}

} // namespace

WorkflowRunner::WorkflowRunner(MainWindow* mainWindow, QObject* parent)
    : QObject(parent), m_mainWindow(mainWindow) {}

QString WorkflowRunner::resolvePath(const QString& path) const {
    if (path.isEmpty()) return path;
    QFileInfo fi(path);
    if (fi.isAbsolute() || m_baseDir.isEmpty()) {
        return QDir::cleanPath(path);
    }
    return QDir::cleanPath(QDir(m_baseDir).filePath(path));
}

bool WorkflowRunner::startFromFile(const QString& jsonPath) {
    QFile f(jsonPath);
    if (!f.open(QIODevice::ReadOnly)) {
        Logger::error("Workflow", QString("Failed to open workflow file: %1").arg(jsonPath));
        completeWorkflow(false, QString("Failed to open workflow file: %1").arg(jsonPath));
        return false;
    }

    QJsonParseError parseErr;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseErr);
    f.close();

    if (doc.isNull() || !doc.isObject()) {
        QString err = QString("Invalid workflow JSON (%1): %2").arg(jsonPath, parseErr.errorString());
        Logger::error("Workflow", err);
        completeWorkflow(false, err);
        return false;
    }

    return startFromJson(doc.object(), QFileInfo(jsonPath).absolutePath());
}

bool WorkflowRunner::startFromJson(const QJsonObject& spec, const QString& baseDir) {
    if (!m_mainWindow || !m_mainWindow->m_ppwDlg) {
        completeWorkflow(false, "MainWindow or PreprocessingWizardDialog is not initialized.");
        return false;
    }

    m_timer.start();
    m_active = true;
    m_baseDir = baseDir;
    m_mastersQueue.clear();
    m_currentMasterIdx = 0;
    m_waitingForColorCalib = false;
    m_masterReports = QJsonArray();

    m_workflowName = spec.value("name").toString("Automated Workflow");
    m_mode = spec.value("mode").toString("osc").toLower().trimmed();
    if (m_mode != "osc" && m_mode != "mono") {
        completeWorkflow(false, QString("Unsupported workflow mode '%1' (expected 'osc' or 'mono').").arg(m_mode));
        return false;
    }

    QString rawOutDir = spec.value("output_dir").toString();
    if (rawOutDir.isEmpty()) {
        rawOutDir = QDir::current().filePath("workflow_output");
    }
    QString baseOutDir = resolvePath(rawOutDir);
    QDir().mkpath(baseOutDir);

    // Direct PPW's working directory to baseOutDir ({workdir}), and resolve the process/cache
    // directory using the optional workflow "process_dir" template or Preferences (default "{workdir}/process").
    QDir::setCurrent(baseOutDir);
    if (spec.contains("process_dir") && spec["process_dir"].isString() && !spec["process_dir"].toString().trimmed().isEmpty()) {
        Preferences::instance().setProcessFolderName(spec["process_dir"].toString().trimmed().toStdString());
    }
    m_mainWindow->m_ppwDlg->updateProcessDirLabel();

    m_outputDir = QString::fromStdString(Preferences::instance().resolveProcessDir(baseOutDir.toStdString()));
    QDir().mkpath(m_outputDir);

    // Parse post_steps with mode-aware defaults
    QJsonObject post = spec.value("post_steps").toObject();
    QString defaultColorCalib = (m_mode == "osc") ? "auto" : "none";
    m_colorCalibMode = post.value("color_calibration").toString(defaultColorCalib).toLower().trimmed();
    m_autostretch = post.value("autostretch").toBool(true);
    m_autostretchLevel = post.value("autostretch_level").toInt(1);
    m_histogramStretch = post.value("histogram_stretch").toBool(false);
    m_histogramStretchLevel = post.value("histogram_stretch_level").toInt(1);
    m_saveFits = post.value("save_fits").toBool(true);
    m_savePng = post.value("save_png").toBool(true);
    m_saveScreenshot = post.value("save_screenshot").toBool(true);
    m_outPrefix = spec.value("ppw").toObject().value("out_prefix").toString().trimmed();

    Logger::info("Workflow", QString("Starting '%1' (mode=%2, output_dir=%3)")
                 .arg(m_workflowName, m_mode, m_outputDir));

    // Open the real PreprocessingWizardDialog in the MDI workspace
    m_mainWindow->onOpenPpw();
    PreprocessingWizardDialog* ppw = m_mainWindow->m_ppwDlg;
    ppw->setAutomatedMode(true);
    ppw->clearFiles();

    // Populate input directories and files through the real PPW UI FIRST so auto-sampled
    // FITS hints (RA/Dec, focal length, pixel size, blind flag) are populated before we
    // capture the baseline control state and apply explicit JSON overrides.
    QJsonArray inputDirs = spec.value("input_dirs").toArray();
    for (const QJsonValue& v : inputDirs) {
        QString dirPath = resolvePath(v.toString());
        Logger::info("Workflow", QString("Adding input directory: %1").arg(dirPath));
        ppw->addInputDirectory(dirPath);
    }

    QStringList inputFiles;
    QJsonArray filesArr = spec.value("input_files").toArray();
    for (const QJsonValue& v : filesArr) {
        inputFiles << resolvePath(v.toString());
    }
    if (!inputFiles.isEmpty()) {
        ppw->addInputFiles(inputFiles);
    }

    // Build PPW control state: start from post-scan state (preserving auto-sampled FITS hints),
    // apply mode defaults, then explicit user overrides from spec["ppw"].
    QJsonObject ppwState = ppw->serializeControlState();
    ppwState["debayer"] = (m_mode == "osc");
    ppwState["open_light_masters"] = true;
    ppwState["open_calib_stacks"] = false;
    ppwState["use_cache"] = true;
    ppwState["overwrite_masters"] = false;
    ppwState["platesolve_stacks"] = false;

    if (spec.contains("ppw") && spec["ppw"].isObject()) {
        QJsonObject overrides = spec["ppw"].toObject();
        for (auto it = overrides.begin(); it != overrides.end(); ++it) {
            ppwState[it.key()] = it.value();
        }
    }
    // Always ensure light masters are opened so post-PPW UI steps can target them
    ppwState["open_light_masters"] = true;
    ppw->restoreControlState(ppwState);

    // Connect PPW completion signals (unique connections so re-runs don't duplicate)
    connect(ppw, &PreprocessingWizardDialog::stage1Finished,
            this, &WorkflowRunner::onPpwStage1Finished, Qt::UniqueConnection);
    connect(ppw, &PreprocessingWizardDialog::stage2Finished,
            this, &WorkflowRunner::onPpwStage2Finished, Qt::UniqueConnection);
    connect(m_mainWindow, &MainWindow::algorithmRunFinished,
            this, &WorkflowRunner::onAlgorithmRunFinished, Qt::UniqueConnection);

    // Kick off Stage 1 (Calibration, Star Finding & Registration)
    Logger::info("Workflow", "Launching PPW Stage 1 (Calibration & Registration)...");
    QTimer::singleShot(0, ppw, &PreprocessingWizardDialog::startStage1);
    return true;
}

void WorkflowRunner::onPpwStage1Finished(bool success, const QString& errorMsg) {
    if (!m_active) return;

    if (!success) {
        completeWorkflow(false, QString("PPW Stage 1 failed: %1").arg(errorMsg));
        return;
    }

    Logger::info("Workflow", "PPW Stage 1 succeeded. Launching PPW Stage 2 (Alignment & Stacking)...");
    QTimer::singleShot(0, m_mainWindow->m_ppwDlg, &PreprocessingWizardDialog::startStage2);
}

void WorkflowRunner::onPpwStage2Finished(bool success, const QString& errorMsg, const QStringList& lightMasterNames) {
    if (!m_active) return;

    if (!success) {
        completeWorkflow(false, QString("PPW Stage 2 failed: %1").arg(errorMsg));
        return;
    }

    if (lightMasterNames.isEmpty()) {
        completeWorkflow(false, "PPW Stage 2 succeeded, but no stacked light masters were produced.");
        return;
    }

    Logger::info("Workflow", QString("PPW Stage 2 succeeded. Produced %1 light master(s): %2")
                 .arg(lightMasterNames.size())
                 .arg(lightMasterNames.join(", ")));

    m_mastersQueue = lightMasterNames;
    m_currentMasterIdx = 0;

    // Defer one event-loop tick so queued WorkspaceRegistry UI callbacks finish creating subwindows
    QTimer::singleShot(50, this, &WorkflowRunner::processNextMaster);
}

void WorkflowRunner::processNextMaster() {
    if (!m_active) return;

    if (m_currentMasterIdx >= m_mastersQueue.size()) {
        completeWorkflow(true, QString("Workflow '%1' completed successfully (%2 master(s) processed).")
                         .arg(m_workflowName).arg(m_mastersQueue.size()));
        return;
    }

    const QString masterName = m_mastersQueue[m_currentMasterIdx];
    Logger::info("Workflow", QString("Processing master [%1/%2]: %3")
                 .arg(m_currentMasterIdx + 1)
                 .arg(m_mastersQueue.size())
                 .arg(masterName));

    // Ensure the master's WorkspaceImageWindow is visible and active in the MDI area
    m_mainWindow->m_workspaceArea->showElementView(masterName);
    WorkspaceImageWindow* win = m_mainWindow->m_workspaceArea->getImageWindow(masterName);
    if (!win) {
        completeWorkflow(false, QString("Failed to find WorkspaceImageWindow for master '%1'.").arg(masterName));
        return;
    }

    // Activate the subwindow so AlgorithmDialog::getActiveImageWindow() targets it
    for (QMdiSubWindow* sub : m_mainWindow->m_workspaceArea->subWindowList()) {
        if (sub && sub->widget() == win) {
            m_mainWindow->m_workspaceArea->setActiveSubWindow(sub);
            break;
        }
    }

    // Optional Color Calibration via real ColorCalibrationDialog (only for RGB images)
    bool isRgb = false;
    if (m_mainWindow->m_workspace.contains(masterName.toStdString())) {
        auto elem = m_mainWindow->m_workspace.getElement(masterName.toStdString());
        isRgb = std::holds_alternative<RGBImagePtr>(elem);
    }

    if (isRgb && m_colorCalibMode != "none" && !m_colorCalibMode.isEmpty() && m_mainWindow->m_colorCalibDlg) {
        Logger::info("Workflow", QString("Running Color Calibration (%1) on '%2'...").arg(m_colorCalibMode, masterName));
        m_mainWindow->onOpenColorCalibration();
        // Re-activate image window so ColorCalibrationDialog targets it
        for (QMdiSubWindow* sub : m_mainWindow->m_workspaceArea->subWindowList()) {
            if (sub && sub->widget() == win) {
                m_mainWindow->m_workspaceArea->setActiveSubWindow(sub);
                break;
            }
        }
        m_waitingForColorCalib = true;
        if (m_mainWindow->m_colorCalibDlg->runAutomatedCalibration(m_colorCalibMode)) {
            return; // Will resume in onAlgorithmRunFinished
        }
        m_waitingForColorCalib = false;
        Logger::warning("Workflow", QString("Color Calibration (%1) did not produce a valid fit for '%2'; continuing without it.")
                        .arg(m_colorCalibMode, masterName));
    }

    finishCurrentMasterAfterColorCalib();
}

void WorkflowRunner::onAlgorithmRunFinished(const QString& algoName, bool success, const QString& errorMsg) {
    if (!m_active || !m_waitingForColorCalib) return;

    m_waitingForColorCalib = false;
    if (!success) {
        Logger::warning("Workflow", QString("Algorithm '%1' reported failure during workflow: %2 (continuing).")
                        .arg(algoName, errorMsg));
    } else {
        Logger::info("Workflow", QString("Algorithm '%1' completed.").arg(algoName));
    }

    QTimer::singleShot(0, this, &WorkflowRunner::finishCurrentMasterAfterColorCalib);
}

void WorkflowRunner::finishCurrentMasterAfterColorCalib() {
    if (!m_active) return;

    const QString masterName = m_mastersQueue[m_currentMasterIdx];
    WorkspaceImageWindow* win = m_mainWindow->m_workspaceArea->getImageWindow(masterName);
    if (!win) {
        completeWorkflow(false, QString("WorkspaceImageWindow disappeared for master '%1'.").arg(masterName));
        return;
    }

    // Re-activate target image window before stretching
    for (QMdiSubWindow* sub : m_mainWindow->m_workspaceArea->subWindowList()) {
        if (sub && sub->widget() == win) {
            m_mainWindow->m_workspaceArea->setActiveSubWindow(sub);
            break;
        }
    }

    // Optional Histogram Stretch (CLAHE) rendered from the pre-stretch (color-calibrated linear) master
    ImageVariant histImg;
    bool hasHistImg = false;
    if (m_histogramStretch && win->imageView()) {
        Logger::info("Workflow", QString("Rendering Histogram Stretch (level=%1) on '%2'...")
                     .arg(m_histogramStretchLevel).arg(masterName));
        histImg = win->imageView()->renderLocalHistImage(m_histogramStretchLevel);
        hasHistImg = true;
    }

    // Optional Auto-Stretch via real StretchingDialog
    if (m_autostretch && m_mainWindow->m_stretchingDlg) {
        Logger::info("Workflow", QString("Applying Auto-Stretch (level=%1) via StretchingDialog on '%2'...")
                     .arg(m_autostretchLevel).arg(masterName));
        if (m_mainWindow->m_stretchAct) {
            m_mainWindow->m_stretchAct->trigger();
        }
        // Ensure target image window is active
        for (QMdiSubWindow* sub : m_mainWindow->m_workspaceArea->subWindowList()) {
            if (sub && sub->widget() == win) {
                m_mainWindow->m_workspaceArea->setActiveSubWindow(sub);
                break;
            }
        }
        if (!m_mainWindow->m_stretchingDlg->runAutomatedAutostretch(m_autostretchLevel)) {
            completeWorkflow(false, QString("StretchingDialog::runAutomatedAutostretch failed for '%1'.").arg(masterName));
            return;
        }
    }

    // Fetch final image variant from the WorkspaceImageWindow (includes permanent stretch)
    ImageVariant finalImg = win->originalImage();
    QJsonObject masterRep;
    masterRep["name"] = masterName;

    if (std::holds_alternative<RGBImagePtr>(finalImg)) {
        auto rgb = std::get<RGBImagePtr>(finalImg);
        masterRep["type"] = "RGB";
        masterRep["width"] = rgb ? rgb->width() : 0;
        masterRep["height"] = rgb ? rgb->height() : 0;
        if (rgb) {
            QJsonObject chStats;
            chStats["R"] = statsToJson(computeBufferStats(rgb->r()->buffer()));
            chStats["G"] = statsToJson(computeBufferStats(rgb->g()->buffer()));
            chStats["B"] = statsToJson(computeBufferStats(rgb->b()->buffer()));
            masterRep["stats"] = chStats;
        }
    } else if (std::holds_alternative<GrayscaleImagePtr>(finalImg)) {
        auto gray = std::get<GrayscaleImagePtr>(finalImg);
        masterRep["type"] = "Grayscale";
        masterRep["width"] = gray ? gray->width() : 0;
        masterRep["height"] = gray ? gray->height() : 0;
        if (gray) {
            masterRep["stats"] = statsToJson(computeBufferStats(gray->buffer()));
        }
    }

    const QString suffix = m_autostretch ? "_autostretched" : "_linear";

    if (m_saveFits) {
        QString fitsPath = QDir(m_outputDir).filePath(masterName + suffix + ".fits");
        FitsIO fits;
        if (!fits.writeImage(fitsPath.toStdString(), finalImg)) {
            completeWorkflow(false, QString("Failed to write output FITS: %1").arg(fitsPath));
            return;
        }
        masterRep["fits_path"] = fitsPath;
        Logger::info("Workflow", QString("Saved FITS: %1").arg(fitsPath));
    }

    if (m_savePng) {
        QString pngPath = QDir(m_outputDir).filePath(masterName + suffix + ".png");
        QtImageIO qtio;
        if (!qtio.writeImage(pngPath.toStdString(), finalImg)) {
            completeWorkflow(false, QString("Failed to write output PNG: %1").arg(pngPath));
            return;
        }
        masterRep["png_path"] = pngPath;
        Logger::info("Workflow", QString("Saved PNG: %1").arg(pngPath));
    }

    if (hasHistImg) {
        if (m_saveFits) {
            QString histFitsPath = QDir(m_outputDir).filePath(masterName + "_hist.fits");
            FitsIO fits;
            if (fits.writeImage(histFitsPath.toStdString(), histImg)) {
                masterRep["hist_fits_path"] = histFitsPath;
                Logger::info("Workflow", QString("Saved Histogram Stretch FITS: %1").arg(histFitsPath));
            }
        }
        if (m_savePng) {
            QString histPngPath = QDir(m_outputDir).filePath(masterName + "_hist.png");
            QtImageIO qtio;
            if (qtio.writeImage(histPngPath.toStdString(), histImg)) {
                masterRep["hist_png_path"] = histPngPath;
                Logger::info("Workflow", QString("Saved Histogram Stretch PNG: %1").arg(histPngPath));
            }
        }
    }

    if (m_saveScreenshot) {
        // Bring master window to front and grab a screenshot of MainWindow
        for (QMdiSubWindow* sub : m_mainWindow->m_workspaceArea->subWindowList()) {
            if (sub && sub->widget() == win) {
                m_mainWindow->m_workspaceArea->setActiveSubWindow(sub);
                break;
            }
        }
        QString shotPath = QDir(m_outputDir).filePath(masterName + "_ui.png");
        QPixmap pix = m_mainWindow->grab();
        if (pix.save(shotPath, "PNG")) {
            masterRep["screenshot_path"] = shotPath;
            Logger::info("Workflow", QString("Saved UI screenshot: %1").arg(shotPath));
        }
    }

    m_masterReports.append(masterRep);
    m_currentMasterIdx++;
    QTimer::singleShot(0, this, &WorkflowRunner::processNextMaster);
}

void WorkflowRunner::writeReport(bool success, const QString& message) {
    if (m_outputDir.isEmpty()) return;
    QDir().mkpath(m_outputDir);

    QJsonObject report;
    report["name"] = m_workflowName;
    report["mode"] = m_mode;
    report["status"] = success ? "success" : "failed";
    report["message"] = message;
    report["elapsed_seconds"] = m_timer.isValid() ? (m_timer.elapsed() / 1000.0) : 0.0;
    report["masters"] = m_masterReports;

    QString reportPath = QDir(m_outputDir).filePath("workflow_report.json");
    QFile f(reportPath);
    if (f.open(QIODevice::WriteOnly)) {
        QByteArray jsonBytes = QJsonDocument(report).toJson(QJsonDocument::Indented);
        f.write(jsonBytes);
        f.close();
        Logger::info("Workflow", QString("Wrote workflow report: %1").arg(reportPath));

        if (!m_outPrefix.isEmpty()) {
            QString prefixedReport = QDir(m_outputDir).filePath(m_outPrefix + "_workflow_report.json");
            QFile pf(prefixedReport);
            if (pf.open(QIODevice::WriteOnly)) {
                pf.write(jsonBytes);
                pf.close();
            }
        }
    }
}

void WorkflowRunner::completeWorkflow(bool success, const QString& message) {
    m_active = false;
    m_waitingForColorCalib = false;
    if (m_mainWindow && m_mainWindow->m_ppwDlg) {
        m_mainWindow->m_ppwDlg->setAutomatedMode(false);
    }

    writeReport(success, message);

    if (success) {
        Logger::info("Workflow", message);
    } else {
        Logger::error("Workflow", message);
    }

    emit finished(success, message);
}

} // namespace blastro
