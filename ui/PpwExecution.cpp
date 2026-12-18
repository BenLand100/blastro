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


#include "ui/PreprocessingWizardDialog.h"
#include "ui/MainWindow.h"
#include "ui/WorkspaceImageWindow.h"
#include "ui/BatchImageWidget.h"
#include "algorithms/PreprocessingPipeline.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include "core/TempDirectory.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QMdiSubWindow>
#include <QMainWindow>
#include <QMdiArea>
#include <QHeaderView>
#include <QLabel>
#include <QDirIterator>
#include <QFileInfo>
#include <QListView>
#include <QTreeView>
#include <QSplitter>
#include <QKeyEvent>
#include <QEvent>
#include <QCloseEvent>
#include <QResizeEvent>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <algorithm>
#include <cmath>

namespace blastro {

static QString getStageFromStepName(const std::string& stepName) {
    if (stepName.rfind("Autocrop", 0) == 0 ||
        stepName.rfind("Postprocess", 0) == 0 ||
        stepName.rfind("Platesolve", 0) == 0 ||
        stepName.rfind("Stack (Postprocess)", 0) == 0 ||
        stepName.rfind("Stack (Platesolve)", 0) == 0) {
        return "Stack (Postprocess)";
    } else if (stepName.rfind("Stack ", 0) == 0 &&
        (stepName.find("master_bias") != std::string::npos ||
         stepName.find("master_dark") != std::string::npos ||
         stepName.find("master_flat") != std::string::npos)) {
        return "Calibrate (Stack)";
    } else if (stepName.rfind("Calibrate Flats", 0) == 0 ||
               stepName.rfind("Calibrate Lights", 0) == 0 ||
               stepName.rfind("Debayer Lights", 0) == 0) {
        return "Calibrate";
    } else if (stepName.rfind("Star Finding", 0) == 0 ||
               stepName.rfind("Register Lights", 0) == 0) {
        return "Register";
    } else if (stepName.rfind("User Frame Selection", 0) == 0) {
        return "Frame Selection";
    } else if (stepName.rfind("Finalize Registration", 0) == 0) {
        return "Align (Register)";
    } else if (stepName.rfind("Background Normalization", 0) == 0) {
        return "Align (Normalize)";
    } else if (stepName.rfind("Align ", 0) == 0) {
        return "Align";
    } else if (stepName.rfind("Stack ", 0) == 0) {
        return "Stack";
    }
    return "";
}

void PreprocessingWizardDialog::startStage1() {
    onRunCalibrationRegister();
}

void PreprocessingWizardDialog::startStage2() {
    onResumeStacking();
}

void PreprocessingWizardDialog::onRunCalibrationRegister() {
    if (m_stagedFiles.empty()) {
        if (!m_automatedMode) {
            QMessageBox::warning(this, "PPW", "No files have been added to the pipeline.");
        } else {
            logMessage("[PPW] ERROR: No files have been added to the pipeline.");
            emit stage1Finished(false, "No files have been added to the pipeline.");
        }
        return;
    }

    int oldSelIndex = getTabIndex("Frame Selection");
    if (oldSelIndex != -1) {
        m_tabs->removeTab(oldSelIndex);
    }

    m_tabs->setCurrentIndex(getTabIndex("Execute"));
    m_progressBar->setValue(0);
    logMessage("[PPW] Starting calibration and registration pipeline...");

    std::vector<std::string> bias, dark, flat, light;
    for (const auto& f : m_stagedFiles) {
        if (f.imageType == "Bias") bias.push_back(f.filepath.toStdString());
        else if (f.imageType == "Dark") dark.push_back(f.filepath.toStdString());
        else if (f.imageType == "Flat") flat.push_back(f.filepath.toStdString());
        else if (f.imageType == "Light") light.push_back(f.filepath.toStdString());
    }

    auto groups = PreprocessingPipeline::groupFiles(bias, dark, flat, light, m_expToleranceSpin->value());
    std::string firstFilter = "None";
    for (const auto& g : groups) {
        if (g.type == "Light") {
            firstFilter = g.filter;
            break;
        }
    }

    // Build configuration
    std::map<std::string, std::string> config;
    config["stage"] = "calibrate_register";
    config["open_calib_stacks"] = m_openCalibStacksChk->isChecked() ? "true" : "false";
    config["open_light_masters"] = m_openLightMastersChk->isChecked() ? "true" : "false";
    config["strict_dark"] = m_strictDarkChk->isChecked() ? "true" : "false";
    config["exp_tolerance"] = QString::number(m_expToleranceSpin->value()).toStdString();
    config["cosmetic_correction"] = m_cosmeticCorrectionChk->isChecked() ? "true" : "false";
    config["hot_sigma"] = QString::number(m_cosmeticHotSigmaSpin->value(), 'f', 2).toStdString();
    config["cold_sigma"] = QString::number(m_cosmeticColdSigmaSpin->value(), 'f', 2).toStdString();
    config["debayer"] = m_debayerChk->isChecked() ? "true" : "false";
    config["bayer_pattern"] = m_bayerPatternCombo->currentText().toStdString();
    config["debayer_method"] = m_debayerMethodCombo->currentText().toStdString();
    bool cfaDrizzleActive = m_cfaDrizzleChk->isChecked() && (m_alignMethodCombo->currentData().toString() == "drizzle");
    config["cfa_drizzle"] = cfaDrizzleActive ? "true" : "false";
    config["out_dir"] = Preferences::instance().resolveProcessDir();
    config["use_cache"] = m_useCacheChk->isChecked() ? "true" : "false";
    config["keep_intermediate"] = m_keepIntermediateChk->isChecked() ? "true" : "false";
    config["star_min_snr"] = QString::number(m_starMinSnrSpin->value()).toStdString();
    config["star_min_fwhm"] = QString::number(m_starMinFwhmSpin->value()).toStdString();
    config["star_detection_method"] = m_starDetectionMethodCombo->currentData().toString().toStdString();
    config["star_max_stars"] = std::to_string(m_starMaxStarsSpin->value());
    config["star_max_refined_stars"] = std::to_string(m_starMaxRefinedSpin->value());
    config["star_max_eccentricity"] = std::to_string(m_starMaxEccentricitySpin->value());
    config["match_tolerance"] = std::to_string(m_starMatchToleranceSpin->value());
    config["transformation_model"] = m_transformationModelCombo->currentData().toString().toStdString();
    config["out_prefix"] = m_outPrefixEdit->text().toStdString();
    // Bias/Dark stacking settings
    config["bias_dark_stack_method"] = m_biasDarkStackMethodCombo->currentData().toString().toStdString();
    config["bias_dark_rejection"]    = m_biasDarkRejectionCombo->currentData().toString().toStdString();
    config["bias_dark_sigma_low"]    = QString::number(m_biasDarkSigmaLowSpin->value()).toStdString();
    config["bias_dark_sigma_high"]   = QString::number(m_biasDarkSigmaHighSpin->value()).toStdString();
    config["bias_dark_scale_additive"]       = m_biasDarkScaleAdditiveChk->isChecked() ? "true" : "false";
    config["bias_dark_scale_multiplicative"] = m_biasDarkScaleMultiplicativeChk->isChecked() ? "true" : "false";
    // Flat stacking settings
    config["flat_stack_method"]  = m_flatStackMethodCombo->currentData().toString().toStdString();
    config["flat_rejection"]     = m_flatRejectionCombo->currentData().toString().toStdString();
    config["flat_sigma_low"]     = QString::number(m_flatSigmaLowSpin->value()).toStdString();
    config["flat_sigma_high"]    = QString::number(m_flatSigmaHighSpin->value()).toStdString();
    config["flat_scale_additive"]            = m_flatScaleAdditiveChk->isChecked() ? "true" : "false";
    config["flat_scale_multiplicative"]      = m_flatScaleMultiplicativeChk->isChecked() ? "true" : "false";

    auto joinPaths = [](const std::vector<std::string>& paths) -> std::string {
        std::string res;
        for (size_t i = 0; i < paths.size(); ++i) {
            res += paths[i];
            if (i + 1 < paths.size()) res += ";";
        }
        return res;
    };

    config["bias_files"] = joinPaths(bias);
    config["dark_files"] = joinPaths(dark);
    config["flat_files"] = joinPaths(flat);
    config["light_files"] = joinPaths(light);
    config["overwrite_masters"] = m_overwriteMastersChk->isChecked() ? "true" : "false";

    m_runningStage = "calibrate_register";
    m_stage1Completed = false;

    m_progressBar->setRange(0, 0); // Pulse

    updateStepsPlan("calibrate_register");

    // Disable other tabs and main window controls to keep Process Console responsive
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (m_tabs->tabText(i) != "Execute") {
            m_tabs->setTabEnabled(i, false);
        }
    }
    m_runBtn->setEnabled(false);
    m_alignStackBtn->setEnabled(false);
    m_cancelBtn->setEnabled(true);
    m_cancelBtn->setStyleSheet("QPushButton { background-color: #c62828; color: #ffffff; font-weight: bold; border-color: #d32f2f; }"
                               "QPushButton:hover { background-color: #e53935; }"
                               "QPushButton:disabled { background-color: #1e1e1e; color: #555555; border-color: #2a2a2a; }");

    QMainWindow* mainWin = nullptr;
    QWidget* w = parentWidget();
    while (w) {
        if (auto* mw = qobject_cast<QMainWindow*>(w)) {
            mainWin = mw;
            break;
        }
        w = w->parentWidget();
    }
    if (auto* mw = qobject_cast<MainWindow*>(mainWin)) {
        mw->setProcessingState(true);
    }

    // Spin up thread
    m_activeThread = new QThread(this);
    PreprocessingWorker* worker = new PreprocessingWorker(m_workspace, config);
    m_activeWorker = worker;
    worker->moveToThread(m_activeThread);

    connect(worker, &PreprocessingWorker::progressUpdated, this, [this](int progressVal) {
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(progressVal);
    });

    connect(worker, &PreprocessingWorker::stepStarted, this, &PreprocessingWizardDialog::onStepStarted);
    connect(worker, &PreprocessingWorker::stepProgressUpdated, this, &PreprocessingWizardDialog::onStepProgressUpdated);
    connect(worker, &PreprocessingWorker::stepFinished, this, &PreprocessingWizardDialog::onStepFinished);

    connect(m_activeThread, &QThread::started, worker, &PreprocessingWorker::run);
    connect(worker, &PreprocessingWorker::finished, this, [this, worker, mainWin](bool success, const QString& errorMsg) {
        m_activeThread->quit();
        m_activeThread->wait();

        worker->deleteLater();
        m_activeThread->deleteLater();
        m_activeThread = nullptr;
        m_activeWorker = nullptr;

        // Restore UI state
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(success ? 100 : 0);
        m_runBtn->setEnabled(!success);
        m_alignStackBtn->setEnabled(success);
        m_resumeBtn->setEnabled(success);
        m_cancelBtn->setEnabled(success);
        m_cancelBtn->setStyleSheet("");

        for (int i = 0; i < m_tabs->count(); ++i) {
            if (m_tabs->tabText(i) != "Frame Selection") {
                m_tabs->setTabEnabled(i, true);
            }
        }

        if (auto* mw = qobject_cast<MainWindow*>(mainWin)) {
            mw->setProcessingState(false);
        }

        if (success) {
            m_stage1Completed = true;
            logMessage("[PPW] Calibration & Registration stage finished successfully.");

            int frameSelRow = m_stage1StepCount;
            if (frameSelRow >= 0 && frameSelRow < m_stepsTable->rowCount()) {
                m_stepsTable->setItem(frameSelRow, 2, new QTableWidgetItem("Running"));
                m_stepsTable->item(frameSelRow, 2)->setForeground(QColor("#569CD6"));
            }
            
            // Build the list of active filters
            m_activeFilters.clear();
            for (const auto& f : m_stagedFiles) {
                if (f.imageType == "Light" && std::find(m_activeFilters.begin(), m_activeFilters.end(), f.filter) == m_activeFilters.end()) {
                    m_activeFilters.push_back(f.filter);
                }
            }

            // Populate filter combobox
            m_filterSelectCombo->blockSignals(true);
            m_filterSelectCombo->clear();
            for (const auto& filter : m_activeFilters) {
                m_filterSelectCombo->addItem(filter, filter);
            }
            m_filterSelectCombo->blockSignals(false);

            // Open master calibration frames in workspace layout for inspection
            if (m_openCalibStacksChk->isChecked()) {
                if (auto* mw = qobject_cast<MainWindow*>(mainWin)) {
                    for (const auto& name : m_workspace.elementNames()) {
                        if (name.find("master_bias") != std::string::npos || name.find("master_dark") != std::string::npos || name.find("master_flat") != std::string::npos) {
                            QString qName = QString::fromStdString(name);
                            mw->m_workspaceArea->showElementView(qName);
                        }
                    }
                }
            }


            int selIndex = getTabIndex("Frame Selection");
            if (selIndex == -1) {
                m_tabs->addTab(m_selectTab, "Frame Selection");
                selIndex = m_tabs->count() - 1;
            }
            m_tabs->setTabEnabled(selIndex, true);

            if (!m_activeFilters.empty()) {
                m_filterSelectCombo->setCurrentIndex(0);
                onFilterSelectionChanged(0);
            }

            m_resumeBtn->setEnabled(true);
            m_tabs->setCurrentIndex(selIndex); // Switch to Frame Selection Tab
            if (!m_automatedMode) {
                QMessageBox::information(this, "PPW", "Calibration and registration finished! Please review the registered light frames in the Selection tab and configure range limits if needed.");
            }
            emit stage1Finished(true, QString());
        } else {
            // Mark pending/running steps as cancelled/failed
            for (int r = 0; r < m_stepsTable->rowCount(); ++r) {
                if (auto* item = m_stepsTable->item(r, 2)) {
                    QString status = item->text();
                    if (status == "Pending" || status == "Running") {
                        m_stepsTable->setItem(r, 2, new QTableWidgetItem(errorMsg.contains("cancelled") ? "Cancelled" : "Failed"));
                        m_stepsTable->item(r, 2)->setForeground(QColor("#F44336"));
                    }
                }
            }

            if (errorMsg.contains("cancelled")) {
                logMessage("[PPW] Pipeline cancelled by user.");
            } else {
                logMessage(QString("[PPW] ERROR: %1").arg(errorMsg));
                if (!m_automatedMode) {
                    QMessageBox::critical(this, "PPW Error", QString("Pipeline execution failed: %1").arg(errorMsg));
                }
            }
            emit stage1Finished(false, errorMsg);
        }
    });

    m_activeThread->start();
}


void PreprocessingWizardDialog::onResumeStacking() {
    m_runningStage = "align_stack";
    saveCurrentSelectionStates();

    int execIndex = getTabIndex("Execute");
    if (execIndex != -1) {
        m_tabs->setCurrentIndex(execIndex);
    }

    int frameSelIndex = getTabIndex("Frame Selection");
    if (frameSelIndex != -1) {
        m_tabs->removeTab(frameSelIndex);
    }

    // Mark User Frame Selection as Completed
    int frameSelRow = m_stage1StepCount;
    if (frameSelRow >= 0 && frameSelRow < m_stepsTable->rowCount()) {
        m_stepsTable->setItem(frameSelRow, 2, new QTableWidgetItem("Completed"));
        m_stepsTable->item(frameSelRow, 2)->setForeground(QColor("#4EC9B0"));
        m_stepsTable->setItem(frameSelRow, 3, new QTableWidgetItem("100%"));
        m_stepsTable->item(frameSelRow, 3)->setForeground(QColor("#4EC9B0"));
    }

    m_progressBar->setValue(0);
    logMessage("[PPW] Resuming pipeline: Alignment and final Stacking...");

    std::string prefix = m_outPrefixEdit->text().toStdString();
    if (!prefix.empty() && prefix.back() != '_') {
        prefix += "_";
    }

    std::vector<std::string> activeBatchNames;
    for (const auto& filter : m_activeFilters) {
        activeBatchNames.push_back(prefix + "preprocessed_lights_" + filter.toStdString());
    }
    
    std::string joinedNames;
    for (size_t i = 0; i < activeBatchNames.size(); ++i) {
        joinedNames += activeBatchNames[i];
        if (i + 1 < activeBatchNames.size()) joinedNames += ";";
    }

    std::map<std::string, std::string> config;
    config["stage"] = "align_stack";
    config["open_calib_stacks"] = m_openCalibStacksChk->isChecked() ? "true" : "false";
    config["open_light_masters"] = m_openLightMastersChk->isChecked() ? "true" : "false";
    config["registered_light_batch_name"] = joinedNames;
    std::string alignMethod = m_alignMethodCombo->currentData().toString().toStdString();
    if (alignMethod == "drizzle") {
        config["interpolation_method"] = "drizzle";
        config["drizzle_scale"] = QString::number(m_drizzleScaleSpin->value()).toStdString();
        config["drop_shrink"] = QString::number(m_drizzleDropSizeSpin->value()).toStdString();
        config["cfa_drizzle"] = m_cfaDrizzleChk->isChecked() ? "true" : "false";
        config["bayer_pattern"] = m_bayerPatternCombo->currentText().toStdString();
    } else {
        config["interpolation_method"] = m_interpolationMethodCombo->currentData().toString().toStdString();
        config["drizzle_scale"] = QString::number(m_drizzleScaleSpin->value()).toStdString();
        config["drop_shrink"] = "1.0";
        config["cfa_drizzle"] = "false";
    }
    config["align_ref_mode"] = m_alignRefModeCombo->currentData().toString().toStdString();
    config["align_mutually"] = m_alignMutuallyChk->isChecked() ? "true" : "false";
    config["transformation_model"] = m_transformationModelCombo->currentData().toString().toStdString();
    config["keep_intermediate"] = m_keepIntermediateChk->isChecked() ? "true" : "false";
    config["use_cache"] = m_useCacheChk->isChecked() ? "true" : "false";
    config["out_dir"] = Preferences::instance().resolveProcessDir();
    config["star_min_snr"] = QString::number(m_starMinSnrSpin->value()).toStdString();
    config["star_min_fwhm"] = QString::number(m_starMinFwhmSpin->value()).toStdString();
    config["star_detection_method"] = m_starDetectionMethodCombo->currentData().toString().toStdString();
    config["star_max_stars"] = std::to_string(m_starMaxStarsSpin->value());
    config["star_max_refined_stars"] = std::to_string(m_starMaxRefinedSpin->value());
    config["star_max_eccentricity"] = std::to_string(m_starMaxEccentricitySpin->value());
    config["match_tolerance"] = std::to_string(m_starMatchToleranceSpin->value());
    config["out_prefix"] = m_outPrefixEdit->text().toStdString();
    
    // Background Normalization
    config["run_bge"] = m_runBgeChk->isChecked() ? "true" : "false";
    config["bge_model_method"] = m_bgeMethodCombo->currentData().toString().toStdString();
    config["bge_correction_mode"] = m_bgeCorrectionCombo->currentData().toString().toStdString();
    config["bge_poly_order"] = std::to_string(m_bgeOrderSpin->value());
    config["bge_grid_cols"] = std::to_string(m_bgeGridColsSpin->value());
    config["bge_grid_rows"] = std::to_string(m_bgeGridRowsSpin->value());
    config["bge_rbf_smoothing"] = QString::number(m_bgeRbfSmoothingSpin->value()).toStdString();
    config["bge_auto_exclude"] = m_bgeAutoExcludeChk->isChecked() ? "true" : "false";
    config["bge_max_deviation"] = QString::number(m_bgeMaxDeviationSpin->value()).toStdString();
    config["bge_max_structure"] = QString::number(m_bgeMaxStructureSpin->value()).toStdString();

    // Light stacking settings
    config["light_stack_method"] = m_lightStackMethodCombo->currentData().toString().toStdString();
    config["light_weight_method"] = m_lightWeightingCombo->currentData().toString().toStdString();
    config["light_rejection"]    = m_lightRejectionCombo->currentData().toString().toStdString();
    config["light_sigma_low"]    = QString::number(m_lightSigmaLowSpin->value()).toStdString();
    config["light_sigma_high"]   = QString::number(m_lightSigmaHighSpin->value()).toStdString();
    config["light_output_rejection_maps"] = m_lightOutputRejMapsChk->isChecked() ? "true" : "false";
    config["light_scale_additive"]       = m_lightScaleAdditiveChk->isChecked() ? "true" : "false";
    config["light_scale_multiplicative"] = m_lightScaleMultiplicativeChk->isChecked() ? "true" : "false";
    config["scale_additive"]             = m_lightScaleAdditiveChk->isChecked() ? "true" : "false";
    config["scale_multiplicative"]       = m_lightScaleMultiplicativeChk->isChecked() ? "true" : "false";

    // Postprocessing settings
    config["autocrop"] = m_autocropChk->isChecked() ? "true" : "false";
    config["correct_pedestal"] = m_correctPedestalChk->isChecked() ? "true" : "false";
    config["clamp_max"] = m_clampMaxChk->isChecked() ? "true" : "false";
    config["platesolve_stacks"] = m_platesolveStacksChk->isChecked() ? "true" : "false";
    config["platesolve_solver"] = m_platesolveSolverCombo->currentData().toString().toStdString();
    config["platesolve_blind"] = m_platesolveBlindChk->isChecked() ? "true" : "false";
    config["platesolve_ra_hint"] = QString::number(m_platesolveRaSpin->value()).toStdString();
    config["platesolve_dec_hint"] = QString::number(m_platesolveDecSpin->value()).toStdString();
    config["platesolve_focal_length"] = QString::number(m_platesolveFocalLengthSpin->value()).toStdString();
    config["platesolve_pixel_size"] = QString::number(m_platesolvePixelSizeSpin->value()).toStdString();

    m_progressBar->setRange(0, 0);

    // Disable other tabs and main window controls to keep Process Console responsive
    for (int i = 0; i < m_tabs->count(); ++i) {
        if (m_tabs->tabText(i) != "Execute") {
            m_tabs->setTabEnabled(i, false);
        }
    }
    m_runBtn->setEnabled(false);
    m_alignStackBtn->setEnabled(false);
    m_resumeBtn->setEnabled(false);
    m_cancelBtn->setEnabled(true);
    m_cancelBtn->setStyleSheet("QPushButton { background-color: #c62828; color: #ffffff; font-weight: bold; border-color: #d32f2f; }"
                               "QPushButton:hover { background-color: #e53935; }"
                               "QPushButton:disabled { background-color: #1e1e1e; color: #555555; border-color: #2a2a2a; }");

    QMainWindow* mainWin = nullptr;
    QWidget* w = parentWidget();
    while (w) {
        if (auto* mw = qobject_cast<QMainWindow*>(w)) {
            mainWin = mw;
            break;
        }
        w = w->parentWidget();
    }
    if (auto* mw = qobject_cast<MainWindow*>(mainWin)) {
        mw->setProcessingState(true);
    }

    // Spin up thread
    m_activeThread = new QThread(this);
    PreprocessingWorker* worker = new PreprocessingWorker(m_workspace, config);
    m_activeWorker = worker;
    worker->moveToThread(m_activeThread);

    connect(worker, &PreprocessingWorker::progressUpdated, this, [this](int progressVal) {
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(progressVal);
    });

    connect(worker, &PreprocessingWorker::stepStarted, this, &PreprocessingWizardDialog::onStepStarted);
    connect(worker, &PreprocessingWorker::stepProgressUpdated, this, &PreprocessingWizardDialog::onStepProgressUpdated);
    connect(worker, &PreprocessingWorker::stepFinished, this, &PreprocessingWizardDialog::onStepFinished);

    connect(m_activeThread, &QThread::started, worker, &PreprocessingWorker::run);
    connect(worker, &PreprocessingWorker::finished, this, [this, worker, mainWin](bool success, const QString& errorMsg) {
        m_activeThread->quit();
        m_activeThread->wait();

        worker->deleteLater();
        m_activeThread->deleteLater();
        m_activeThread = nullptr;
        m_activeWorker = nullptr;

        // Restore UI state
        m_progressBar->setRange(0, 100);
        m_progressBar->setValue(success ? 100 : 0);
        m_runBtn->setEnabled(false);
        m_alignStackBtn->setEnabled(success);
        m_resumeBtn->setEnabled(success);
        m_cancelBtn->setEnabled(true);
        m_cancelBtn->setStyleSheet("");

        for (int i = 0; i < m_tabs->count(); ++i) {
            m_tabs->setTabEnabled(i, true);
        }

        if (auto* mw = qobject_cast<MainWindow*>(mainWin)) {
            mw->setProcessingState(false);
        }

        if (success) {
            logMessage("[PPW] Stacking stage finished successfully!");
            
            QWidget* p = parentWidget();
            MainWindow* mw = nullptr;
            while (p) {
                if (auto* candidate = qobject_cast<MainWindow*>(p)) {
                    mw = candidate;
                    break;
                }
                p = p->parentWidget();
            }

            QStringList producedMasters;
            {
                std::string prefix = m_outPrefixEdit->text().toStdString();
                if (!prefix.empty() && prefix.back() != '_') {
                    prefix += "_";
                }
                for (const auto& filter : m_activeFilters) {
                    std::string baseName = prefix + "preprocessed_lights_" + filter.toStdString() + "_stacked";
                    std::string finalMasterName = baseName;
                    if (m_workspace.contains(baseName)) {
                        int suffix = 1;
                        std::string candidate = baseName + "_" + std::to_string(suffix);
                        while (m_workspace.contains(candidate)) {
                            finalMasterName = candidate;
                            suffix++;
                            candidate = baseName + "_" + std::to_string(suffix);
                        }
                    }
                    if (m_workspace.contains(finalMasterName)) {
                        QString qName = QString::fromStdString(finalMasterName);
                        producedMasters.append(qName);
                        if (mw && m_openLightMastersChk->isChecked()) {
                            mw->m_workspaceArea->showElementView(qName);
                        }
                    }
                }
            }
            if (!m_automatedMode) {
                QMessageBox::information(this, "PPW", "Preprocessing complete! Stacked master image(s) have been loaded into the workspace.");
            }
            emit stage2Finished(true, QString(), producedMasters);
        } else {
            // Mark pending/running steps as cancelled/failed
            for (int r = 0; r < m_stepsTable->rowCount(); ++r) {
                if (auto* item = m_stepsTable->item(r, 2)) {
                    QString status = item->text();
                    if (status == "Pending" || status == "Running") {
                        m_stepsTable->setItem(r, 2, new QTableWidgetItem(errorMsg.contains("cancelled") ? "Cancelled" : "Failed"));
                        m_stepsTable->item(r, 2)->setForeground(QColor("#F44336"));
                    }
                }
            }

            if (errorMsg.contains("cancelled")) {
                logMessage("[PPW] Pipeline cancelled by user.");
            } else {
                logMessage(QString("[PPW] ERROR: %1").arg(errorMsg));
                if (!m_automatedMode) {
                    QMessageBox::critical(this, "PPW Error", QString("Pipeline execution failed: %1").arg(errorMsg));
                }
            }
            emit stage2Finished(false, errorMsg, QStringList());
        }
    });

    m_activeThread->start();
}


void PreprocessingWizardDialog::onCancel() {
    if (m_activeWorker) {
        logMessage("[PPW] Cancellation requested by user...");
        if (auto* worker = qobject_cast<PreprocessingWorker*>(m_activeWorker)) {
            worker->cancel();
        }
        m_cancelBtn->setEnabled(false);
    } else {
        logMessage("[PPW] Resetting completion state...");
        m_stage1Completed = false;
        m_runningStage = "";

        int selIndex = getTabIndex("Frame Selection");
        if (selIndex != -1) {
            m_tabs->removeTab(selIndex);
        }

        m_runBtn->setEnabled(true);
        m_alignStackBtn->setEnabled(false);
        m_resumeBtn->setEnabled(false);
        m_cancelBtn->setEnabled(false);
        m_cancelBtn->setStyleSheet("");

        m_progressBar->setValue(0);
        updateStepsPlan("calibrate_register");
    }
}

// PreprocessingWorker Implementation
PreprocessingWorker::PreprocessingWorker(WorkspaceRegistry& workspace, const std::map<std::string, std::string>& config)
    : m_workspace(workspace), m_config(config), m_cancelRequested(false) {}

void PreprocessingWorker::run() {
    try {
        PreprocessingPipeline pipeline;
        
        pipeline.setCancelCallback([this]() {
            return m_cancelRequested.load();
        });

        pipeline.setStepCallback([this](int stepIndex, int percent, double elapsed, bool finished, bool success, bool cached) {
            if (finished) {
                emit stepFinished(stepIndex, success, elapsed, cached);
            } else if (percent == 0 && elapsed == 0.0) {
                emit stepStarted(stepIndex);
            } else {
                emit stepProgressUpdated(stepIndex, percent, elapsed);
            }
        });

        pipeline.execute(m_workspace, m_config, [this](int progress) {
            emit progressUpdated(progress);
        });
        emit finished(true, "");
    } catch (const std::exception& ex) {
        emit finished(false, QString::fromStdString(ex.what()));
    }
}

void PreprocessingWorker::cancel() {
    m_cancelRequested.store(true);
}


void PreprocessingWizardDialog::updateStepsPlan(const std::string& dummyStage) {
    Q_UNUSED(dummyStage);
    m_stepsTable->setRowCount(0);
    
    std::map<std::string, std::string> config;
    config["strict_dark"] = m_strictDarkChk->isChecked() ? "true" : "false";
    config["exp_tolerance"] = QString::number(m_expToleranceSpin->value()).toStdString();
    config["cosmetic_correction"] = m_cosmeticCorrectionChk->isChecked() ? "true" : "false";
    config["hot_sigma"] = QString::number(m_cosmeticHotSigmaSpin->value(), 'f', 2).toStdString();
    config["cold_sigma"] = QString::number(m_cosmeticColdSigmaSpin->value(), 'f', 2).toStdString();
    config["debayer"] = m_debayerChk->isChecked() ? "true" : "false";
    
    std::vector<std::string> bias, dark, flat, light;
    for (const auto& f : m_stagedFiles) {
        if (f.imageType == "Bias") bias.push_back(f.filepath.toStdString());
        else if (f.imageType == "Dark") dark.push_back(f.filepath.toStdString());
        else if (f.imageType == "Flat") flat.push_back(f.filepath.toStdString());
        else if (f.imageType == "Light") light.push_back(f.filepath.toStdString());
    }
    
    auto joinPaths = [](const std::vector<std::string>& paths) -> std::string {
        std::string res;
        for (size_t i = 0; i < paths.size(); ++i) {
            res += paths[i];
            if (i + 1 < paths.size()) res += ";";
        }
        return res;
    };

    config["bias_files"] = joinPaths(bias);
    config["dark_files"] = joinPaths(dark);
    config["flat_files"] = joinPaths(flat);
    config["light_files"] = joinPaths(light);
    config["out_prefix"] = m_outPrefixEdit->text().toStdString();
    
    // Stage 1
    config["stage"] = "calibrate_register";
    config["cfa_drizzle"] = (m_cfaDrizzleChk->isChecked() && m_alignMethodCombo->currentData().toString() == "drizzle") ? "true" : "false";
    std::vector<std::string> stage1Steps = PreprocessingPipeline::getPlannedSteps(config);
    m_stage1StepCount = stage1Steps.size();

    config["stage"] = "align_stack";
    config["run_bge"] = m_runBgeChk->isChecked() ? "true" : "false";
    config["autocrop"] = m_autocropChk->isChecked() ? "true" : "false";
    config["correct_pedestal"] = m_correctPedestalChk->isChecked() ? "true" : "false";
    config["clamp_max"] = m_clampMaxChk->isChecked() ? "true" : "false";
    config["platesolve_stacks"] = m_platesolveStacksChk->isChecked() ? "true" : "false";
    config["platesolve_solver"] = m_platesolveSolverCombo->currentData().toString().toStdString();
    config["platesolve_blind"] = m_platesolveBlindChk->isChecked() ? "true" : "false";
    config["platesolve_ra_hint"] = QString::number(m_platesolveRaSpin->value()).toStdString();
    config["platesolve_dec_hint"] = QString::number(m_platesolveDecSpin->value()).toStdString();
    config["platesolve_focal_length"] = QString::number(m_platesolveFocalLengthSpin->value()).toStdString();
    config["platesolve_pixel_size"] = QString::number(m_platesolvePixelSizeSpin->value()).toStdString();

    std::string alignMethod = m_alignMethodCombo->currentData().toString().toStdString();
    if (alignMethod == "drizzle") {
        config["interpolation_method"] = "drizzle";
        config["drizzle_scale"] = QString::number(m_drizzleScaleSpin->value()).toStdString();
        config["drop_shrink"] = QString::number(m_drizzleDropSizeSpin->value()).toStdString();
        config["cfa_drizzle"] = m_cfaDrizzleChk->isChecked() ? "true" : "false";
        config["bayer_pattern"] = m_bayerPatternCombo->currentText().toStdString();
    } else {
        config["interpolation_method"] = m_interpolationMethodCombo->currentData().toString().toStdString();
        config["drizzle_scale"] = QString::number(m_drizzleScaleSpin->value()).toStdString();
        config["drop_shrink"] = "1.0";
        config["cfa_drizzle"] = "false";
    }
    config["align_ref_mode"] = m_alignRefModeCombo->currentData().toString().toStdString();
    config["align_mutually"] = m_alignMutuallyChk->isChecked() ? "true" : "false";
    std::string prefix = m_outPrefixEdit->text().toStdString();
    if (!prefix.empty() && prefix.back() != '_') {
        prefix += "_";
    }
    std::vector<QString> activeFilters;
    for (const auto& f : m_stagedFiles) {
        if (f.imageType == "Light" && std::find(activeFilters.begin(), activeFilters.end(), f.filter) == activeFilters.end()) {
            activeFilters.push_back(f.filter);
        }
    }
    std::string joinedNames;
    for (size_t i = 0; i < activeFilters.size(); ++i) {
        joinedNames += prefix + "preprocessed_lights_" + activeFilters[i].toStdString();
        if (i + 1 < activeFilters.size()) joinedNames += ";";
    }
    config["registered_light_batch_name"] = joinedNames;
    std::vector<std::string> stage2Steps = PreprocessingPipeline::getPlannedSteps(config);

    // Combine them
    std::vector<std::string> allSteps = stage1Steps;
    allSteps.push_back("User Frame Selection");
    allSteps.insert(allSteps.end(), stage2Steps.begin(), stage2Steps.end());

    m_stepsTable->setRowCount(allSteps.size());
    for (int i = 0; i < static_cast<int>(allSteps.size()); ++i) {
        QString stepName = QString::fromStdString(allSteps[i]);
        QString stageName = getStageFromStepName(allSteps[i]);

        m_stepsTable->setItem(i, 0, new QTableWidgetItem(stepName));
        m_stepsTable->setItem(i, 1, new QTableWidgetItem(stageName));
        m_stepsTable->setItem(i, 2, new QTableWidgetItem("Pending"));
        m_stepsTable->setItem(i, 3, new QTableWidgetItem("0%"));
        m_stepsTable->setItem(i, 4, new QTableWidgetItem("0.0s"));
        
        m_stepsTable->item(i, 0)->setForeground(QColor("#a9b7c6"));
        m_stepsTable->item(i, 1)->setForeground(QColor("#a9b7c6"));
        m_stepsTable->item(i, 2)->setForeground(QColor("#808080"));
        m_stepsTable->item(i, 3)->setForeground(QColor("#808080"));
        m_stepsTable->item(i, 4)->setForeground(QColor("#808080"));
    }
    m_stepsTable->resizeColumnsToContents();
}

void PreprocessingWizardDialog::onStepStarted(int stepIndex) {
    int row = (m_runningStage == "align_stack") ? m_stage1StepCount + 1 + stepIndex : stepIndex;
    if (row < 0 || row >= m_stepsTable->rowCount()) return;
    m_stepsTable->setItem(row, 2, new QTableWidgetItem("Running"));
    m_stepsTable->item(row, 2)->setForeground(QColor("#569CD6"));
    m_stepsTable->setItem(row, 3, new QTableWidgetItem("0%"));
    m_stepsTable->item(row, 3)->setForeground(QColor("#569CD6"));
    m_stepsTable->scrollToItem(m_stepsTable->item(row, 0));
}

void PreprocessingWizardDialog::onStepProgressUpdated(int stepIndex, int percent, double elapsed) {
    int row = (m_runningStage == "align_stack") ? m_stage1StepCount + 1 + stepIndex : stepIndex;
    if (row < 0 || row >= m_stepsTable->rowCount()) return;
    m_stepsTable->setItem(row, 3, new QTableWidgetItem(QString("%1%").arg(percent)));
    m_stepsTable->item(row, 3)->setForeground(QColor("#569CD6"));
    m_stepsTable->setItem(row, 4, new QTableWidgetItem(QString("%1s").arg(elapsed, 0, 'f', 1)));
    m_stepsTable->item(row, 4)->setForeground(QColor("#a9b7c6"));
}

void PreprocessingWizardDialog::onStepFinished(int stepIndex, bool success, double elapsed, bool cached) {
    int row = (m_runningStage == "align_stack") ? m_stage1StepCount + 1 + stepIndex : stepIndex;
    if (row < 0 || row >= m_stepsTable->rowCount()) return;
    if (success) {
        if (cached) {
            m_stepsTable->setItem(row, 2, new QTableWidgetItem("Cached"));
            m_stepsTable->item(row, 2)->setForeground(QColor("#9CDCFE"));
            m_stepsTable->setItem(row, 3, new QTableWidgetItem("100%"));
            m_stepsTable->item(row, 3)->setForeground(QColor("#9CDCFE"));
            m_stepsTable->setItem(row, 4, new QTableWidgetItem("0.0s (Cached)"));
            m_stepsTable->item(row, 4)->setForeground(QColor("#808080"));
        } else {
            m_stepsTable->setItem(row, 2, new QTableWidgetItem("Completed"));
            m_stepsTable->item(row, 2)->setForeground(QColor("#4EC9B0"));
            m_stepsTable->setItem(row, 3, new QTableWidgetItem("100%"));
            m_stepsTable->item(row, 3)->setForeground(QColor("#4EC9B0"));
            m_stepsTable->setItem(row, 4, new QTableWidgetItem(QString("%1s").arg(elapsed, 0, 'f', 1)));
            m_stepsTable->item(row, 4)->setForeground(QColor("#a9b7c6"));
        }
    } else {
        m_stepsTable->setItem(row, 2, new QTableWidgetItem("Error"));
        m_stepsTable->item(row, 2)->setForeground(QColor("#F44336"));
        m_stepsTable->setItem(row, 3, new QTableWidgetItem("-"));
        m_stepsTable->item(row, 3)->setForeground(QColor("#F44336"));
        m_stepsTable->setItem(row, 4, new QTableWidgetItem(QString("%1s").arg(elapsed, 0, 'f', 1)));
        m_stepsTable->item(row, 4)->setForeground(QColor("#a9b7c6"));
    }
}


} // namespace blastro
