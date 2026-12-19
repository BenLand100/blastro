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
#include "core/PresetRegistry.h"
#include "core/OperationHistory.h"
#include "algorithms/Algorithm.h"
#include "algorithms/ImageOperations.h"
#include "pcl/PCLBridge.h"
#include "io/FitsIO.h"
#include "io/XisfIO.h"
#include "io/TiffIO.h"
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
    m_cancelRequested = false;
    m_baseDir = baseDir;
    m_mastersQueue.clear();
    m_currentMasterIdx = 0;
    m_waitingForColorCalib = false;
    m_masterReports = QJsonArray();
    m_stepsMode = false;
    m_stepQueue.clear();
    m_vars.clear();
    m_listVars.clear();
    m_pendingPpwOutputVar.clear();
    m_waitingForStepAlgo = false;
    m_stepReports = QJsonArray();

    m_workflowName = spec.value("name").toString("Automated Workflow");

    // Optional portable preset pack to load into Project scope before running
    if (spec.contains("presets_file") && spec["presets_file"].isString()) {
        QString pf = resolvePath(spec["presets_file"].toString());
        int n = PresetRegistry::instance().importPresetsFromFile(pf, PresetScope::Project, true, false);
        Logger::info("Workflow", QString("Loaded %1 preset(s) from %2").arg(n).arg(pf));
    }

    QString rawOutDir = spec.value("output_dir").toString();
    bool isStepsOnlyNoOutDir = (spec.contains("steps") && spec["steps"].isArray() && rawOutDir.isEmpty());
    QString baseOutDir;
    if (!isStepsOnlyNoOutDir) {
        if (rawOutDir.isEmpty()) {
            rawOutDir = QDir::current().filePath("workflow_output");
        }
        baseOutDir = resolvePath(rawOutDir);
        QDir().mkpath(baseOutDir);

        QDir::setCurrent(baseOutDir);
        if (spec.contains("process_dir") && spec["process_dir"].isString() && !spec["process_dir"].toString().trimmed().isEmpty()) {
            Preferences::instance().setProcessFolderName(spec["process_dir"].toString().trimmed().toStdString());
        }
        m_mainWindow->m_ppwDlg->updateProcessDirLabel();

        m_outputDir = QString::fromStdString(Preferences::instance().resolveProcessDir(baseOutDir.toStdString()));
        QDir().mkpath(m_outputDir);
    } else {
        m_outputDir.clear();
        baseOutDir = baseDir.isEmpty() ? QDir::currentPath() : baseDir;
    }

    // Connect completion signals (unique connections so re-runs don't duplicate)
    PreprocessingWizardDialog* ppw = m_mainWindow->m_ppwDlg;
    connect(ppw, &PreprocessingWizardDialog::stage1Finished,
            this, &WorkflowRunner::onPpwStage1Finished, Qt::UniqueConnection);
    connect(ppw, &PreprocessingWizardDialog::stage2Finished,
            this, &WorkflowRunner::onPpwStage2Finished, Qt::UniqueConnection);
    connect(m_mainWindow, &MainWindow::algorithmRunFinished,
            this, &WorkflowRunner::onAlgorithmRunFinished, Qt::UniqueConnection);

    // ─── Composable `steps` Pipeline Mode ────────────────────────────────────
    if (spec.contains("steps") && spec["steps"].isArray()) {
        m_stepsMode = true;
        m_mode = spec.value("mode").toString("steps").toLower().trimmed();
        m_outPrefix = spec.value("out_prefix").toString().trimmed();

        m_vars["output_dir"] = m_outputDir;
        m_vars["workdir"]    = baseOutDir;
        m_vars["base_dir"]   = m_baseDir;
        m_vars["mode"]       = m_mode;

        if (spec.contains("vars") && spec["vars"].isObject()) {
            QJsonObject vObj = spec["vars"].toObject();
            for (auto it = vObj.begin(); it != vObj.end(); ++it) {
                if (it.value().isArray()) {
                    QStringList lst;
                    for (const auto& elem : it.value().toArray()) lst << elem.toString();
                    m_listVars[it.key()] = lst;
                } else {
                    m_vars[it.key()] = it.value().toVariant().toString();
                }
            }
        }

        QJsonArray stepsArr = spec["steps"].toArray();
        for (const auto& s : stepsArr) {
            if (s.isObject()) {
                m_stepQueue.push_back(s.toObject());
            }
        }

        Logger::info("Workflow", QString("Starting composable pipeline '%1' (%2 top-level step(s), output_dir=%3)")
                     .arg(m_workflowName).arg(m_stepQueue.size()).arg(m_outputDir));
        QTimer::singleShot(0, this, &WorkflowRunner::executeNextStep);
        return true;
    }

    // ─── Legacy PPW + post_steps Mode ────────────────────────────────────────
    m_mode = spec.value("mode").toString("osc").toLower().trimmed();
    if (m_mode != "osc" && m_mode != "mono") {
        completeWorkflow(false, QString("Unsupported workflow mode '%1' (expected 'osc' or 'mono').").arg(m_mode));
        return false;
    }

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

    if (m_stepsMode) {
        QString outVar = m_pendingPpwOutputVar.isEmpty() ? "masters" : m_pendingPpwOutputVar;
        m_listVars[outVar] = lightMasterNames;
        if (!lightMasterNames.isEmpty()) {
            m_vars[outVar + "_first"] = lightMasterNames.first();
        }
        m_pendingPpwOutputVar.clear();
        QTimer::singleShot(50, this, &WorkflowRunner::executeNextStep);
        return;
    }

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
    if (!m_active) return;

    if (m_stepsMode && m_waitingForStepAlgo) {
        m_waitingForStepAlgo = false;
        QJsonObject rep;
        rep["type"] = "algorithm";
        rep["name"] = algoName;
        rep["status"] = success ? "success" : "failed";
        if (!errorMsg.isEmpty()) rep["error"] = errorMsg;
        m_stepReports.append(rep);

        if (!success) {
            completeWorkflow(false, QString("Pipeline algorithm step '%1' failed: %2").arg(algoName, errorMsg));
            return;
        }
        QTimer::singleShot(20, this, &WorkflowRunner::executeNextStep);
        return;
    }

    if (!m_waitingForColorCalib) return;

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
    if (m_stepsMode) {
        report["steps"] = m_stepReports;
    }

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

// ═════════════════════════════════════════════════════════════════════════════
// Composable `steps` Pipeline Engine
// ═════════════════════════════════════════════════════════════════════════════

QString WorkflowRunner::substituteVars(const QString& text) const {
    QString out = text;
    for (auto it = m_vars.begin(); it != m_vars.end(); ++it) {
        out.replace("${" + it.key() + "}", it.value());
    }
    return out;
}

QJsonObject WorkflowRunner::substituteVarsInObject(const QJsonObject& obj) const {
    QJsonObject res;
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        if (it.value().isString()) {
            res[it.key()] = substituteVars(it.value().toString());
        } else if (it.value().isObject()) {
            res[it.key()] = substituteVarsInObject(it.value().toObject());
        } else if (it.value().isArray()) {
            QJsonArray arr;
            for (const auto& v : it.value().toArray()) {
                if (v.isString()) arr.append(substituteVars(v.toString()));
                else if (v.isObject()) arr.append(substituteVarsInObject(v.toObject()));
                else arr.append(v);
            }
            res[it.key()] = arr;
        } else {
            res[it.key()] = it.value();
        }
    }
    return res;
}

bool WorkflowRunner::evaluateCondition(const QString& rawCond) const {
    QString cond = substituteVars(rawCond).trimmed();
    bool negate = false;
    if (cond.startsWith("!")) {
        negate = true;
        cond = cond.mid(1).trimmed();
    }

    bool result = false;
    if (cond.startsWith("is_rgb:")) {
        std::string target = cond.mid(7).trimmed().toStdString();
        if (m_mainWindow->m_workspace.contains(target)) {
            result = std::holds_alternative<RGBImagePtr>(m_mainWindow->m_workspace.getElement(target));
        }
    } else if (cond.startsWith("is_gray:")) {
        std::string target = cond.mid(8).trimmed().toStdString();
        if (m_mainWindow->m_workspace.contains(target)) {
            result = std::holds_alternative<GrayscaleImagePtr>(m_mainWindow->m_workspace.getElement(target));
        }
    } else if (cond.startsWith("exists:")) {
        std::string target = cond.mid(7).trimmed().toStdString();
        result = m_mainWindow->m_workspace.contains(target);
    } else if (cond.startsWith("has_wcs:")) {
        std::string target = cond.mid(8).trimmed().toStdString();
        if (m_mainWindow->m_workspace.contains(target)) {
            auto elem = m_mainWindow->m_workspace.getElement(target);
            if (std::holds_alternative<RGBImagePtr>(elem)) {
                result = std::get<RGBImagePtr>(elem)->metadata().wcsSolved;
            } else if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
                result = std::get<GrayscaleImagePtr>(elem)->metadata().wcsSolved;
            }
        }
    } else if (cond.contains("==")) {
        auto parts = cond.split("==");
        if (parts.size() == 2) {
            result = (parts[0].trimmed() == parts[1].trimmed());
        }
    } else if (cond.contains("!=")) {
        auto parts = cond.split("!=");
        if (parts.size() == 2) {
            result = (parts[0].trimmed() != parts[1].trimmed());
        }
    } else {
        result = (!cond.isEmpty() && cond != "false" && cond != "0");
    }

    return negate ? !result : result;
}

void WorkflowRunner::cancel() {
    if (!m_active) return;
    m_cancelRequested = true;
    Logger::warning("Workflow", "Cancellation requested by user.");
    if (!m_waitingForStepAlgo && !m_waitingForColorCalib) {
        completeWorkflow(false, "Workflow cancelled by user.");
    }
}

void WorkflowRunner::executeNextStep() {
    if (!m_active) return;

    if (m_cancelRequested) {
        completeWorkflow(false, "Workflow cancelled by user.");
        return;
    }

    if (m_stepQueue.empty()) {
        completeWorkflow(true, QString("Composable workflow '%1' completed successfully (%2 step(s)).")
                         .arg(m_workflowName).arg(m_stepReports.size()));
        return;
    }

    QJsonObject step = m_stepQueue.front();
    m_stepQueue.pop_front();

    QString type = step.value("type").toString().toLower().trimmed();
    if (!type.startsWith("__")) {
        Logger::info("Workflow", QString("Executing pipeline step: type='%1'").arg(type));
        emit stepProgress(m_stepReports.size(), static_cast<int>(m_stepQueue.size()), type);
    }

    // Internal synthetic step used by `foreach` to set loop variable before running body
    if (type == "__set_var__") {
        m_vars[step.value("var").toString()] = step.value("value").toString();
        QTimer::singleShot(0, this, &WorkflowRunner::executeNextStep);
        return;
    }
    if (type == "__batch_load_frame__") {
        int idx = step.value("frame_index").toInt(-1);
        QString wsName = step.value("temp_name").toString();
        if (!m_activeSourceBatch || idx < 0 || idx >= m_activeSourceBatch->count()) {
            completeWorkflow(false, "Internal batch_apply error: invalid frame index.");
            return;
        }
        ImageVariant frameImg = ImageOperations::cloneImageVariant(m_activeSourceBatch->getImage(idx));
        WorkspaceElement elem;
        if (std::holds_alternative<GrayscaleImagePtr>(frameImg)) {
            elem = std::get<GrayscaleImagePtr>(frameImg);
        } else {
            elem = std::get<RGBImagePtr>(frameImg);
        }
        m_mainWindow->m_workspace.registerElement(wsName.toStdString(), elem, /*visible=*/false);
        QTimer::singleShot(0, this, &WorkflowRunner::executeNextStep);
        return;
    }
    if (type == "__batch_store_frame__") {
        int idx = step.value("frame_index").toInt(-1);
        QString wsName = step.value("temp_name").toString();
        if (!m_mainWindow->m_workspace.contains(wsName.toStdString())) {
            completeWorkflow(false, QString("batch_apply frame '%1' missing after processing.").arg(wsName));
            return;
        }
        WorkspaceElement elem = m_mainWindow->m_workspace.getElement(wsName.toStdString());
        ImageVariant processed;
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            processed = std::get<GrayscaleImagePtr>(elem);
        } else if (std::holds_alternative<RGBImagePtr>(elem)) {
            processed = std::get<RGBImagePtr>(elem);
        } else {
            completeWorkflow(false, "batch_apply produced non-image element.");
            return;
        }
        std::string origName = m_activeSourceBatch->frameName(idx);
        FrameMetadata fMeta = m_activeSourceBatch->frameMetadata(idx);
        if (std::holds_alternative<GrayscaleImagePtr>(processed)) {
            fMeta.baseMetadata = std::get<GrayscaleImagePtr>(processed)->metadata();
        } else {
            fMeta.baseMetadata = std::get<RGBImagePtr>(processed)->metadata();
        }

        // Optional disk export per frame
        std::string savedPath;
        if (!m_activeBatchOutputDir.isEmpty()) {
            QDir().mkpath(m_activeBatchOutputDir);
            QString stem = QFileInfo(QString::fromStdString(origName)).completeBaseName();
            if (stem.isEmpty()) stem = QString("frame_%1").arg(idx);
            QString ext = m_activeBatchOutputFormat.isEmpty() ? "fits" : m_activeBatchOutputFormat;
            QString outPath = QDir(m_activeBatchOutputDir).filePath(
                QString("%1%2.%3").arg(stem, m_activeBatchOutputSuffix, ext));
            bool ok = false;
            if (ext == "fits" || ext == "fit" || ext == "fts") {
                FitsIO fits;
                ok = fits.writeImage(outPath.toStdString(), processed);
            } else if (ext == "xisf") {
                XisfIO xisf;
                ok = xisf.writeImage(outPath.toStdString(), processed);
            } else if (ext == "tif" || ext == "tiff") {
                TiffIO tiff;
                ok = tiff.writeImage(outPath.toStdString(), processed);
            } else {
                QtImageIO qtio;
                ok = qtio.writeImage(outPath.toStdString(), processed);
            }
            if (!ok) {
                completeWorkflow(false, QString("batch_apply failed to write '%1'.").arg(outPath));
                return;
            }
            savedPath = outPath.toStdString();
        }

        if (m_activeBatchInPlace) {
            m_activeSourceBatch->setFrameLoader(idx, [processed]() { return processed; });
            m_activeSourceBatch->clearCache(idx);
            m_activeSourceBatch->setFrameMetadata(idx, fMeta);
        } else if (m_activeOutputBatch) {
            std::string newName = origName + m_activeBatchOutputSuffix.toStdString();
            m_activeOutputBatch->addFrame(newName, savedPath, [processed]() { return processed; });
            m_activeOutputBatch->setFrameMetadata(m_activeOutputBatch->count() - 1, fMeta);
        }

        m_mainWindow->m_workspace.unregisterElement(wsName.toStdString());
        QTimer::singleShot(0, this, &WorkflowRunner::executeNextStep);
        return;
    }
    if (type == "__batch_finish__") {
        if (!m_activeBatchInPlace && m_activeOutputBatch && m_activeOutputBatch->count() > 0) {
            m_mainWindow->m_workspace.registerElement(m_activeBatchOutputName.toStdString(), m_activeOutputBatch, true);
        } else if (m_activeBatchInPlace && !m_activeBatchSourceName.isEmpty()) {
            if (auto* win = m_mainWindow->m_workspaceArea->getImageWindow(m_activeBatchSourceName)) {
                win->notifyImageUpdated();
            }
        }
        m_activeSourceBatch.reset();
        m_activeOutputBatch.reset();
        QJsonObject rep;
        rep["type"] = "batch_apply";
        rep["batch"] = m_activeBatchSourceName;
        rep["status"] = "success";
        m_stepReports.append(rep);
        QTimer::singleShot(0, this, &WorkflowRunner::executeNextStep);
        return;
    }

    bool asyncStarted = false;
    if (type == "load") {
        if (!executeLoadStep(step)) return;
    } else if (type == "save") {
        if (!executeSaveStep(step)) return;
    } else if (type == "unload") {
        if (!executeUnloadStep(step)) return;
    } else if (type == "ppw") {
        if (!executePpwStep(step)) return;
        asyncStarted = true;
    } else if (type == "algorithm") {
        if (!executeAlgorithmStep(step)) return;
        asyncStarted = true;
    } else if (type == "pcl") {
        if (!executePclStep(step)) return;
    } else if (type == "image_op") {
        if (!executeImageOpStep(step)) return;
    } else if (type == "batch_apply") {
        if (!executeBatchApplyStep(step)) return;
    } else if (type == "foreach") {
        if (!executeForeachStep(step)) return;
    } else if (type == "if") {
        if (!executeIfStep(step)) return;
    } else {
        completeWorkflow(false, QString("Unknown pipeline step type: '%1'").arg(type));
        return;
    }

    if (!asyncStarted && m_active) {
        QTimer::singleShot(0, this, &WorkflowRunner::executeNextStep);
    }
}

bool WorkflowRunner::executeLoadStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    QString path = resolvePath(step.value("path").toString());
    QString name = step.value("name").toString().trimmed();
    if (path.isEmpty()) {
        completeWorkflow(false, "Load step missing 'path'.");
        return false;
    }
    if (name.isEmpty()) {
        name = QFileInfo(path).completeBaseName();
    }

    m_mainWindow->loadImageDirectly(path, name);
    if (!m_mainWindow->m_workspace.contains(name.toStdString())) {
        completeWorkflow(false, QString("Load step failed to load '%1' as '%2'.").arg(path, name));
        return false;
    }

    QJsonObject rep;
    rep["type"] = "load";
    rep["path"] = path;
    rep["name"] = name;
    rep["status"] = "success";
    m_stepReports.append(rep);
    return true;
}

bool WorkflowRunner::executeSaveStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    QString inputName = step.value("input").toString().trimmed();
    if (inputName.isEmpty()) inputName = step.value("target").toString().trimmed();
    QString path = resolvePath(step.value("path").toString());
    QString format = step.value("format").toString().toLower().trimmed();

    if (path.isEmpty()) {
        completeWorkflow(false, "Save step missing 'path'.");
        return false;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());

    QJsonObject rep;
    rep["type"] = "save";
    rep["input"] = inputName;
    rep["path"] = path;

    if (format == "screenshot") {
        QPixmap pix = m_mainWindow->grab();
        if (!pix.save(path, "PNG")) {
            completeWorkflow(false, QString("Save step failed to write screenshot: %1").arg(path));
            return false;
        }
        rep["status"] = "success";
        m_stepReports.append(rep);
        return true;
    }

    if (inputName.isEmpty() || !m_mainWindow->m_workspace.contains(inputName.toStdString())) {
        completeWorkflow(false, QString("Save step input '%1' not found in workspace.").arg(inputName));
        return false;
    }

    WorkspaceElement elem = m_mainWindow->m_workspace.getElement(inputName.toStdString());
    ImageVariant img;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        auto g = std::get<GrayscaleImagePtr>(elem);
        img = g;
        rep["stats"] = statsToJson(computeBufferStats(g->buffer()));
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto rgb = std::get<RGBImagePtr>(elem);
        img = rgb;
        QJsonObject ch;
        ch["R"] = statsToJson(computeBufferStats(rgb->r()->buffer()));
        ch["G"] = statsToJson(computeBufferStats(rgb->g()->buffer()));
        ch["B"] = statsToJson(computeBufferStats(rgb->b()->buffer()));
        rep["stats"] = ch;
    } else {
        completeWorkflow(false, QString("Save step cannot save non-image element '%1'.").arg(inputName));
        return false;
    }

    QString ext = QFileInfo(path).suffix().toLower();
    bool ok = false;
    if (format == "fits" || ext == "fits" || ext == "fit" || ext == "fts") {
        FitsIO fits;
        ok = fits.writeImage(path.toStdString(), img);
    } else if (format == "xisf" || ext == "xisf") {
        XisfIO xisf;
        ok = xisf.writeImage(path.toStdString(), img);
    } else if (format == "tif" || format == "tiff" || ext == "tif" || ext == "tiff") {
        TiffIO tiff;
        ok = tiff.writeImage(path.toStdString(), img);
    } else {
        QtImageIO qtio;
        ok = qtio.writeImage(path.toStdString(), img);
    }

    if (!ok) {
        completeWorkflow(false, QString("Save step failed to write '%1'.").arg(path));
        return false;
    }

    rep["status"] = "success";
    m_stepReports.append(rep);
    m_masterReports.append(rep);
    return true;
}

bool WorkflowRunner::executePpwStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    m_pendingPpwOutputVar = step.value("outputs").toString("masters").trimmed();

    m_mainWindow->onOpenPpw();
    PreprocessingWizardDialog* ppw = m_mainWindow->m_ppwDlg;
    ppw->setAutomatedMode(true);
    ppw->clearFiles();

    for (const QJsonValue& v : step.value("input_dirs").toArray()) {
        ppw->addInputDirectory(resolvePath(v.toString()));
    }
    QStringList files;
    for (const QJsonValue& v : step.value("input_files").toArray()) {
        files << resolvePath(v.toString());
    }
    if (!files.isEmpty()) {
        ppw->addInputFiles(files);
    }

    QJsonObject ppwState = ppw->serializeControlState();
    // Apply optional named PPW preset
    QString presetName = step.value("preset").toString().trimmed();
    if (!presetName.isEmpty()) {
        auto entry = PresetRegistry::instance().findPreset("ppw", "PPW", presetName.toStdString());
        if (entry && !entry->state.isEmpty()) {
            for (auto it = entry->state.begin(); it != entry->state.end(); ++it) {
                ppwState[it.key()] = it.value();
            }
        } else {
            Logger::warning("Workflow", QString("PPW preset '%1' not found; using defaults.").arg(presetName));
        }
    }

    // Apply inline options overrides
    QJsonObject opts = step.contains("options") ? step.value("options").toObject() : step.value("ppw").toObject();
    for (auto it = opts.begin(); it != opts.end(); ++it) {
        ppwState[it.key()] = it.value();
    }
    ppwState["open_light_masters"] = true;
    ppw->restoreControlState(ppwState);

    QTimer::singleShot(0, ppw, &PreprocessingWizardDialog::startStage1);
    return true;
}

bool WorkflowRunner::executeAlgorithmStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    QString algoName = step.value("name").toString().trimmed();
    if (algoName.isEmpty()) {
        completeWorkflow(false, "Algorithm step missing 'name'.");
        return false;
    }

    std::string algStr = algoName.toStdString();
    ParameterSchema schema = Algorithm::schemaForName(algStr);
    std::map<std::string, std::string> cfg = schema.defaultValues(false);

    // 1. Overlay named preset if specified
    QString presetName = step.value("preset").toString().trimmed();
    if (!presetName.isEmpty()) {
        auto entry = PresetRegistry::instance().findPreset("algorithm", algStr, presetName.toStdString());
        if (!entry) {
            completeWorkflow(false, QString("Algorithm '%1' preset '%2' not found.").arg(algoName, presetName));
            return false;
        }
        for (const auto& kv : entry->params) {
            cfg[kv.first] = kv.second;
        }
    }

    // 2. Overlay inline params
    QJsonObject paramsObj = step.value("params").toObject();
    for (auto it = paramsObj.begin(); it != paramsObj.end(); ++it) {
        if (it.value().isBool()) {
            cfg[it.key().toStdString()] = it.value().toBool() ? "true" : "false";
        } else if (it.value().isDouble()) {
            cfg[it.key().toStdString()] = QString::number(it.value().toDouble(), 'g', 12).toStdString();
        } else {
            cfg[it.key().toStdString()] = it.value().toString().toStdString();
        }
    }

    // Convenience top-level input/output shorthands
    if (step.contains("input") && !step["input"].toString().isEmpty()) {
        std::string inStr = step["input"].toString().toStdString();
        if (cfg.count("input_name") == 0) cfg["input_name"] = inStr;
        if (cfg.count("target") == 0) cfg["target"] = inStr;
    }
    if (step.contains("output") && !step["output"].toString().isEmpty()) {
        cfg["output_name"] = step["output"].toString().toStdString();
    }

    std::string valErr;
    if (!schema.validate(cfg, &valErr)) {
        completeWorkflow(false, QString("Algorithm '%1' parameter validation failed: %2")
                         .arg(algoName, QString::fromStdString(valErr)));
        return false;
    }

    m_waitingForStepAlgo = true;
    m_mainWindow->executeAlgorithmSlot(algStr, cfg);
    return true;
}

bool WorkflowRunner::executePclStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    QString procId = step.value("process").toString().trimmed();
    QString target = step.value("target").toString().trimmed();
    if (target.isEmpty()) target = step.value("input").toString().trimmed();

    if (procId.isEmpty() || target.isEmpty()) {
        completeWorkflow(false, "PCL step requires 'process' and 'target' (or 'input').");
        return false;
    }
    if (!m_mainWindow->m_pclBridge || !m_mainWindow->m_pclBridge->isProcessRegistered(procId)) {
        completeWorkflow(false, QString("PCL process '%1' is not loaded/registered.").arg(procId));
        return false;
    }
    if (!m_mainWindow->m_workspace.contains(target.toStdString())) {
        completeWorkflow(false, QString("PCL target '%1' not found in workspace.").arg(target));
        return false;
    }

    std::map<std::string, std::string> params;
    QString presetName = step.value("preset").toString().trimmed();
    if (!presetName.isEmpty()) {
        auto entry = PresetRegistry::instance().findPreset("pcl", procId.toStdString(), presetName.toStdString());
        if (entry) params = entry->params;
    }
    QJsonObject pObj = step.value("params").toObject();
    for (auto it = pObj.begin(); it != pObj.end(); ++it) {
        params[it.key().toStdString()] = it.value().toVariant().toString().toStdString();
    }

    WorkspaceElement elem = m_mainWindow->m_workspace.getElement(target.toStdString());
    std::vector<ImageBufferPtr> buffers;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        buffers.push_back(std::get<GrayscaleImagePtr>(elem)->buffer());
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto rgb = std::get<RGBImagePtr>(elem);
        buffers.push_back(rgb->r()->buffer());
        buffers.push_back(rgb->g()->buffer());
        buffers.push_back(rgb->b()->buffer());
    } else {
        completeWorkflow(false, QString("PCL target '%1' is not an image.").arg(target));
        return false;
    }

    if (auto* win = m_mainWindow->m_workspaceArea->getImageWindow(target)) {
        win->saveUndoState(OperationRecord::makePcl(procId.toStdString(), params));
    }

    bool ok = m_mainWindow->m_pclBridge->executeProcessWithParameters(procId, params, buffers);
    if (!ok) {
        if (auto* win = m_mainWindow->m_workspaceArea->getImageWindow(target)) {
            win->rollbackUndoState(true);
            m_mainWindow->m_workspace.registerElement(target.toStdString(), win->element());
        }
        completeWorkflow(false, QString("PCL process '%1' execution failed on '%2'.").arg(procId, target));
        return false;
    }
    if (auto* win = m_mainWindow->m_workspaceArea->getImageWindow(target)) {
        win->notifyImageUpdated();
    }

    QJsonObject rep;
    rep["type"] = "pcl";
    rep["process"] = procId;
    rep["target"] = target;
    rep["status"] = "success";
    m_stepReports.append(rep);
    return true;
}

bool WorkflowRunner::executeImageOpStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    QString op = step.value("op").toString().toLower().trimmed();
    QString target = step.value("target").toString().trimmed();
    if (target.isEmpty()) target = step.value("input").toString().trimmed();

    if (op.isEmpty() || target.isEmpty()) {
        completeWorkflow(false, "image_op step requires 'op' and 'target' (or 'input').");
        return false;
    }
    if (!m_mainWindow->m_workspace.contains(target.toStdString())) {
        completeWorkflow(false, QString("image_op target '%1' not found in workspace.").arg(target));
        return false;
    }

    WorkspaceElement elem = m_mainWindow->m_workspace.getElement(target.toStdString());
    ImageVariant img;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        img = std::get<GrayscaleImagePtr>(elem);
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        img = std::get<RGBImagePtr>(elem);
    } else {
        completeWorkflow(false, QString("image_op target '%1' is not a single image.").arg(target));
        return false;
    }

    std::map<std::string, std::string> params;
    QJsonObject pObj = step.value("params").toObject();
    for (auto it = pObj.begin(); it != pObj.end(); ++it) {
        params[it.key().toStdString()] = it.value().toVariant().toString().toStdString();
    }

    if (op == "set_mask") {
        QString maskName = params.count("mask") ? QString::fromStdString(params["mask"])
                         : (params.count("mask_name") ? QString::fromStdString(params["mask_name"])
                         : step.value("mask").toString().trimmed());
        bool inv = (params.count("inverted") && (params["inverted"] == "true" || params["inverted"] == "1"));
        bool vis = !(params.count("visible") && (params["visible"] == "false" || params["visible"] == "0"));
        bool en  = !(params.count("enabled") && (params["enabled"] == "false" || params["enabled"] == "0"));
        if (maskName.isEmpty() || !m_mainWindow->m_workspace.setMask(target.toStdString(), maskName.toStdString(), inv, vis, en)) {
            completeWorkflow(false, QString("set_mask failed for target '%1' and mask '%2'.").arg(target, maskName));
            return false;
        }
        QJsonObject rep;
        rep["type"] = "image_op";
        rep["op"] = op;
        rep["target"] = target;
        rep["mask"] = maskName;
        rep["status"] = "success";
        m_stepReports.append(rep);
        return true;
    }
    if (op == "remove_mask") {
        m_mainWindow->m_workspace.removeMask(target.toStdString());
        QJsonObject rep;
        rep["type"] = "image_op";
        rep["op"] = op;
        rep["target"] = target;
        rep["status"] = "success";
        m_stepReports.append(rep);
        return true;
    }
    if (op == "invert_mask") {
        auto att = m_mainWindow->m_workspace.getMaskAttachment(target.toStdString());
        if (att) {
            bool inv = params.count("inverted") ? (params["inverted"] == "true" || params["inverted"] == "1") : !att->inverted;
            m_mainWindow->m_workspace.setMaskInverted(target.toStdString(), inv);
        }
        QJsonObject rep;
        rep["type"] = "image_op";
        rep["op"] = op;
        rep["target"] = target;
        rep["status"] = "success";
        m_stepReports.append(rep);
        return true;
    }
    if (op == "enable_mask") {
        bool en = !(params.count("enabled") && (params["enabled"] == "false" || params["enabled"] == "0"));
        m_mainWindow->m_workspace.setMaskEnabled(target.toStdString(), en);
        QJsonObject rep;
        rep["type"] = "image_op";
        rep["op"] = op;
        rep["target"] = target;
        rep["status"] = "success";
        m_stepReports.append(rep);
        return true;
    }

    if (op == "clone") {
        QString outputName = step.value("output").toString().trimmed();
        if (outputName.isEmpty()) outputName = target + "_clone";
        ImageVariant cloned = ImageOperations::cloneImageVariant(img);
        WorkspaceElement outElem;
        if (std::holds_alternative<GrayscaleImagePtr>(cloned)) outElem = std::get<GrayscaleImagePtr>(cloned);
        else outElem = std::get<RGBImagePtr>(cloned);
        m_mainWindow->m_workspace.registerElement(outputName.toStdString(), outElem, true);
        QJsonObject rep;
        rep["type"] = "image_op";
        rep["op"] = op;
        rep["target"] = target;
        rep["output"] = outputName;
        rep["status"] = "success";
        m_stepReports.append(rep);
        return true;
    }

    WorkspaceImageWindow* win = m_mainWindow->m_workspaceArea->getImageWindow(target);
    OperationRecord rec = OperationRecord::makeImageOp(op.toStdString(), params);
    if (win) {
        win->saveUndoState(rec);
    }

    auto replaceTarget = [&](const ImageVariant& outImg) {
        WorkspaceElement outElem;
        if (std::holds_alternative<GrayscaleImagePtr>(outImg)) {
            auto g = std::get<GrayscaleImagePtr>(outImg);
            if (!win) g->metadata().operationHistory.push(rec);
            outElem = g;
        } else {
            auto rgb = std::get<RGBImagePtr>(outImg);
            if (!win) rgb->metadata().operationHistory.push(rec);
            outElem = rgb;
        }
        if (win) {
            win->setElement(outElem);
            m_mainWindow->m_inPlaceUndoSaved.insert(target.toStdString());
        }
        m_mainWindow->m_workspace.registerElement(target.toStdString(), outElem, win != nullptr);
    };

    if (op == "flip_vertical") {
        ImageOperations::flipVertical(img);
        if (win) win->notifyImageUpdated();
        else if (std::holds_alternative<GrayscaleImagePtr>(img)) std::get<GrayscaleImagePtr>(img)->metadata().operationHistory.push(rec);
        else std::get<RGBImagePtr>(img)->metadata().operationHistory.push(rec);
    } else if (op == "mirror_horizontal") {
        ImageOperations::mirrorHorizontal(img);
        if (win) win->notifyImageUpdated();
        else if (std::holds_alternative<GrayscaleImagePtr>(img)) std::get<GrayscaleImagePtr>(img)->metadata().operationHistory.push(rec);
        else std::get<RGBImagePtr>(img)->metadata().operationHistory.push(rec);
    } else if (op == "rotate_180") {
        ImageOperations::rotate180(img);
        if (win) win->notifyImageUpdated();
        else if (std::holds_alternative<GrayscaleImagePtr>(img)) std::get<GrayscaleImagePtr>(img)->metadata().operationHistory.push(rec);
        else std::get<RGBImagePtr>(img)->metadata().operationHistory.push(rec);
    } else if (op == "rotate_90_cw") {
        replaceTarget(ImageOperations::rotate90CW(img));
    } else if (op == "rotate_90_ccw") {
        replaceTarget(ImageOperations::rotate90CCW(img));
    } else if (op == "crop") {
        int imgW = std::holds_alternative<GrayscaleImagePtr>(img)
                       ? std::get<GrayscaleImagePtr>(img)->width()
                       : std::get<RGBImagePtr>(img)->width();
        int imgH = std::holds_alternative<GrayscaleImagePtr>(img)
                       ? std::get<GrayscaleImagePtr>(img)->height()
                       : std::get<RGBImagePtr>(img)->height();
        int x = params.count("x") ? std::stoi(params["x"]) : 0;
        int y = params.count("y") ? std::stoi(params["y"]) : 0;
        int w = params.count("width") ? std::stoi(params["width"]) : imgW;
        int h = params.count("height") ? std::stoi(params["height"]) : imgH;
        x = std::clamp(x, 0, std::max(0, imgW - 1));
        y = std::clamp(y, 0, std::max(0, imgH - 1));
        w = std::clamp(w, 1, std::max(1, imgW - x));
        h = std::clamp(h, 1, std::max(1, imgH - y));
        replaceTarget(ImageOperations::crop(img, QRect(x, y, w, h)));
    } else {
        if (win) win->rollbackUndoState(false);
        completeWorkflow(false, QString("Unknown image_op: '%1'").arg(op));
        return false;
    }

    m_mainWindow->updateImageMenuState();
    QJsonObject rep;
    rep["type"] = "image_op";
    rep["op"] = op;
    rep["target"] = target;
    rep["status"] = "success";
    m_stepReports.append(rep);
    return true;
}

bool WorkflowRunner::executeUnloadStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    QString target = step.value("target").toString().trimmed();
    if (target.isEmpty()) target = step.value("name").toString().trimmed();
    if (!target.isEmpty() && m_mainWindow->m_workspace.contains(target.toStdString())) {
        m_mainWindow->m_workspace.unregisterElement(target.toStdString());
    }
    return true;
}

bool WorkflowRunner::executeBatchApplyStep(const QJsonObject& rawStep) {
    QJsonObject step = substituteVarsInObject(rawStep);
    QString batchName = step.value("batch").toString().trimmed();
    QJsonArray body = step.value("steps").toArray();
    if (batchName.isEmpty() || !m_mainWindow->m_workspace.contains(batchName.toStdString())) {
        completeWorkflow(false, QString("batch_apply batch '%1' not found in workspace.").arg(batchName));
        return false;
    }
    WorkspaceElement elem = m_mainWindow->m_workspace.getElement(batchName.toStdString());
    if (!std::holds_alternative<ImageBatchPtr>(elem)) {
        completeWorkflow(false, QString("batch_apply target '%1' is not an ImageBatch.").arg(batchName));
        return false;
    }
    if (body.isEmpty()) return true;

    m_activeSourceBatch = std::get<ImageBatchPtr>(elem);
    m_activeBatchSourceName = batchName;
    m_activeBatchInPlace = step.value("in_place").toBool(false);
    m_activeBatchOutputSuffix = step.value("output_suffix").toString("_proc");
    m_activeBatchOutputDir = step.contains("output_dir") ? resolvePath(step.value("output_dir").toString()) : QString();
    m_activeBatchOutputFormat = step.value("format").toString("fits").toLower();
    m_activeBatchOutputName = batchName + m_activeBatchOutputSuffix;

    if (!m_activeBatchInPlace) {
        m_activeOutputBatch = std::make_shared<ImageBatch>(0, nullptr);
    } else {
        m_activeOutputBatch.reset();
    }

    QString tempName = "__wf_batch_frame";

    // Push finish step first (will execute last)
    QJsonObject finStep;
    finStep["type"] = "__batch_finish__";
    m_stepQueue.push_front(finStep);

    // Push frame iterations in reverse order onto front of m_stepQueue
    for (int i = m_activeSourceBatch->count() - 1; i >= 0; --i) {
        if (!m_activeSourceBatch->isFrameSelected(i)) continue;

        QJsonObject storeStep;
        storeStep["type"] = "__batch_store_frame__";
        storeStep["frame_index"] = i;
        storeStep["temp_name"] = tempName;
        m_stepQueue.push_front(storeStep);

        for (int s = body.size() - 1; s >= 0; --s) {
            if (body[s].isObject()) {
                m_stepQueue.push_front(body[s].toObject());
            }
        }

        QJsonObject setVar;
        setVar["type"] = "__set_var__";
        setVar["var"] = "item";
        setVar["value"] = tempName;
        m_stepQueue.push_front(setVar);

        QJsonObject loadStep;
        loadStep["type"] = "__batch_load_frame__";
        loadStep["frame_index"] = i;
        loadStep["temp_name"] = tempName;
        m_stepQueue.push_front(loadStep);
    }
    return true;
}

bool WorkflowRunner::executeForeachStep(const QJsonObject& step) {
    QString varName = step.value("var").toString("item").trimmed();
    QJsonArray body = step.value("steps").toArray();
    if (body.isEmpty()) return true;

    QStringList items;
    if (step.value("items").isArray()) {
        for (const auto& v : step.value("items").toArray()) {
            items << substituteVars(v.toString());
        }
    } else if (step.value("items").isString()) {
        QString src = step.value("items").toString().trimmed();
        if (src == "workspace") {
            for (const auto& n : m_mainWindow->m_workspace.elementNames()) {
                items << QString::fromStdString(n);
            }
        } else if (src.startsWith("${") && src.endsWith("}")) {
            QString key = src.mid(2, src.size() - 3);
            items = m_listVars.value(key);
        } else if (m_listVars.contains(src)) {
            items = m_listVars.value(src);
        }
    }

    // Push expanded iterations in reverse order onto the front of m_stepQueue
    for (int i = items.size() - 1; i >= 0; --i) {
        for (int s = body.size() - 1; s >= 0; --s) {
            if (body[s].isObject()) {
                m_stepQueue.push_front(body[s].toObject());
            }
        }
        QJsonObject setVar;
        setVar["type"] = "__set_var__";
        setVar["var"] = varName;
        setVar["value"] = items[i];
        m_stepQueue.push_front(setVar);
    }
    return true;
}

bool WorkflowRunner::executeIfStep(const QJsonObject& step) {
    QString cond = step.value("condition").toString();
    bool pass = evaluateCondition(cond);
    QJsonArray branch = pass ? step.value("then").toArray() : step.value("else").toArray();
    for (int i = branch.size() - 1; i >= 0; --i) {
        if (branch[i].isObject()) {
            m_stepQueue.push_front(branch[i].toObject());
        }
    }
    return true;
}

} // namespace blastro
