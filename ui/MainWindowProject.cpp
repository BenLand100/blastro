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


#include "ui/MainWindow.h"
#include "ui/WorkflowRunner.h"
#include "ui/LogWindow.h"
#include "pcl/PCLBridge.h"
#include "core/Logger.h"
#include "io/QtImageIO.h"
#include "io/FitsIO.h"
#include "io/XisfIO.h"
#include "algorithms/PixelMathAlgorithm.h"
#include "algorithms/StackingAlgorithm.h"
#include "algorithms/CalibrationAlgorithm.h"
#include "algorithms/DebayerAlgorithm.h"
#include "algorithms/RegisterAlgorithm.h"
#include "algorithms/StarFindingAlgorithm.h"
#include "algorithms/AlignAlgorithm.h"
#include "algorithms/BackgroundExtractionAlgorithm.h"
#include "algorithms/StretchingAlgorithmWrapper.h"
#include "algorithms/StarFinder.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/ImageOperations.h"
#include "ui/PixelMathDialog.h"
#include "ui/StackingDialog.h"
#include "ui/CalibrationDialog.h"
#include "ui/DebayerDialog.h"
#include "ui/RegisterDialog.h"
#include "ui/StarFindingDialog.h"
#include "ui/AlignDialog.h"
#include "ui/BackgroundExtractionDialog.h"
#include "ui/StretchingDialog.h"
#include "ui/AlgorithmDialog.h"
#include "ui/PlatesolveDialog.h"
#include "ui/ColorCalibrationDialog.h"
#include "ui/PreferencesWindow.h"
#include "ui/UpdateManagerDialog.h"
#include "ui/WorkspaceImageWindow.h"
#include "ui/PreprocessingWizardDialog.h"
#include "ui/BatchImageWidget.h"
#include "core/TempDirectory.h"
#include "core/Preferences.h"
#include "core/ProjectDataSerializer.h"
#include "ui/ProjectUISerializer.h"
#include <QFileDialog>
#include <QInputDialog>
#include <QMessageBox>
#include <QFileInfo>
#include <QApplication>
#include <QFile>
#include <QTextStream>
#include <QDir>
#include <QDirIterator>
#include <QStatusBar>
#include <QStandardPaths>
#include <QTimer>

namespace blastro {

void MainWindow::testProcessOnImage(const QString& pluginPath, const QString& imagePath) {
    qDebug() << "[MainWindow] Entering testProcessOnImage. Loading image:" << imagePath;

    QFileInfo info(imagePath);
    if (!info.exists()) {
        qCritical() << "[MainWindow] Image file does not exist:" << imagePath;
        if (m_exitAfterLoad) QCoreApplication::exit(1);
        return;
    }

    WorkspaceElement elem;
    try {
        elem = std::visit([](auto&& arg) -> WorkspaceElement { return arg; },
                          ImageReader::readImageAuto(imagePath.toStdString()));
        addImageToWorkspace("TestImage", elem);
    } catch (const std::exception& e) {
        qCritical() << "[MainWindow] Failed to load image:" << e.what();
        if (m_exitAfterLoad) QCoreApplication::exit(1);
        return;
    }

    qDebug() << "[MainWindow] Image loaded successfully. Loading PCL module:" << pluginPath;
    ensurePCLBridge();

    if (!m_pclBridge->loadModule(pluginPath)) {
        qCritical() << "[MainWindow] Failed to load PCL module:" << pluginPath;
        if (m_exitAfterLoad) QCoreApplication::exit(1);
        return;
    }

    auto processes = m_pclBridge->registeredProcesses();
    if (processes.empty()) {
        qCritical() << "[MainWindow] No registered processes found in loaded module.";
        if (m_exitAfterLoad) QCoreApplication::exit(1);
        return;
    }

    QString processId = processes[0];
    qDebug() << "[MainWindow] Loaded module successfully. Process found:" << processId;

    // Get the buffers of the loaded image
    std::vector<ImageBufferPtr> buffers;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        auto img = std::get<GrayscaleImagePtr>(elem);
        buffers.push_back(img->buffer());
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto img = std::get<RGBImagePtr>(elem);
        buffers.push_back(img->r()->buffer());
        buffers.push_back(img->g()->buffer());
        buffers.push_back(img->b()->buffer());
    }

    if (buffers.empty()) {
        qCritical() << "[MainWindow] No image buffers found in loaded image.";
        if (m_exitAfterLoad) QCoreApplication::exit(1);
        return;
    }

    setProcessingState(true);
    bool ok = m_pclBridge->executeProcess(processId, buffers);
    setProcessingState(false);
    if (ok) {
        qDebug() << "[MainWindow] Process execution completed successfully!";
        
        // Calculate and print statistics for each channel for validation
        if (std::holds_alternative<RGBImagePtr>(elem)) {
            auto rgb = std::get<RGBImagePtr>(elem);
            for (int c = 0; c < 3; ++c) {
                auto chan = (c == 0) ? rgb->r() : ((c == 1) ? rgb->g() : rgb->b());
                float sum = 0.0f;
                float minVal = 1e9f;
                float maxVal = -1e9f;
                const float* data = chan->buffer()->data();
                int numPixels = chan->buffer()->width() * chan->buffer()->height();
                for (int p = 0; p < numPixels; ++p) {
                    float v = data[p];
                    sum += v;
                    if (v < minVal) minVal = v;
                    if (v > maxVal) maxVal = v;
                }
                float mean = sum / numPixels;
                qDebug().noquote() << QString("[MainWindow] Channel %1 statistics: mean = %2, min = %3, max = %4")
                            .arg(c == 0 ? "R" : (c == 1 ? "G" : "B"))
                            .arg(mean).arg(minVal).arg(maxVal);
            }
        } else if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            auto gray = std::get<GrayscaleImagePtr>(elem);
            float sum = 0.0f;
            float minVal = 1e9f;
            float maxVal = -1e9f;
            const float* data = gray->buffer()->data();
            int numPixels = gray->buffer()->width() * gray->buffer()->height();
            for (int p = 0; p < numPixels; ++p) {
                float v = data[p];
                sum += v;
                if (v < minVal) minVal = v;
                if (v > maxVal) maxVal = v;
            }
            float mean = sum / numPixels;
            qDebug().noquote() << QString("[MainWindow] Grayscale statistics: mean = %1, min = %2, max = %3")
                        .arg(mean).arg(minVal).arg(maxVal);
        }
        
        // Save the resulting image to ./test_output.fit
        QString outPath = "./test_output.fit";
        qDebug() << "[MainWindow] Saving denoised image to:" << outPath;
        FitsIO writer;
        ImageVariant imgVar;
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            imgVar = std::get<GrayscaleImagePtr>(elem);
        } else if (std::holds_alternative<RGBImagePtr>(elem)) {
            imgVar = std::get<RGBImagePtr>(elem);
        }
        if (writer.writeImage(outPath.toStdString(), imgVar)) {
            qDebug() << "[MainWindow] Saved denoised image successfully.";
        } else {
            qWarning() << "[MainWindow] Failed to save denoised image.";
        }
        
        if (m_exitAfterLoad) QCoreApplication::exit(0);
    } else {
        qCritical() << "[MainWindow] Process execution failed!";
        if (m_exitAfterLoad) QCoreApplication::exit(1);
    }
}


void MainWindow::testRegisterOnCube(const QString& cubePath, int refFrameIdx, const QString& detectionMethod) {
    qDebug() << "[MainWindow] Entering testRegisterOnCube. Loading cube:" << cubePath;

    QFileInfo info(cubePath);
    if (!info.exists()) {
        qCritical() << "[MainWindow] FITS cube file does not exist:" << cubePath;
        if (m_exitAfterLoad) QCoreApplication::exit(1);
        return;
    }

    ImageBatchPtr batch;
    try {
        FitsIO reader;
        batch = reader.readBatch({cubePath.toStdString()});
    } catch (const std::exception& e) {
        qCritical() << "[MainWindow] Failed to load FITS cube as batch:" << e.what();
        if (m_exitAfterLoad) QCoreApplication::exit(1);
        return;
    }

    qDebug() << "[MainWindow] FITS cube loaded successfully as a batch of" << batch->count() << "frames.";
    
    // Analyze baseline star quality in reference frame
    ImageVariant refFrame = batch->getImage(refFrameIdx);
    if (std::holds_alternative<GrayscaleImagePtr>(refFrame)) {
        auto gray = std::get<GrayscaleImagePtr>(refFrame);
        std::vector<Star> refStars = StarFinder::findStars(gray, 100, 5.0, "adaptive", 10, 1.5, 0.90);
        qDebug() << "[MainWindow] Reference Frame baseline stars found:" << refStars.size();
        double sumFwhm = 0.0;
        double sumEcc = 0.0;
        int count = 0;
        for (const auto& s : refStars) {
            sumFwhm += s.fwhm;
            sumEcc += s.eccentricity;
            count++;
        }
        if (count > 0) {
            qDebug() << "[MainWindow] Reference Frame baseline Avg FWHM:" << (sumFwhm / count) << "pixels";
            qDebug() << "[MainWindow] Reference Frame baseline Avg Eccentricity:" << (sumEcc / count);
        }
    }

    // Register in the workspace
    addImageToWorkspace("LightBatch", batch);

    // Build configuration map for RegisterAlgorithm
    std::map<std::string, std::string> config = {
        {"input_name", "LightBatch"},
        {"ref_frame_index", std::to_string(refFrameIdx)},
        {"detection_method", detectionMethod.toStdString()},
        {"snr_min", "5.0"},          // standard SNR threshold
        {"min_fwhm", "1.5"},
        {"max_stars", "300"},        // plenty of stars for real images
        {"max_eccentricity", "0.90"},
        {"match_tolerance", "3.0"}
    };

    qDebug() << "[MainWindow] Running RegisterAlgorithm on LightBatch...";
    try {
        RegisterAlgorithm reg;
        reg.execute(m_workspace, config, [](int pct) {
            qDebug() << "[MainWindow] Registration progress:" << pct << "%";
        });
        
        qDebug() << "[MainWindow] Registration completed!";
        
        // Print a detailed summary of each frame's registration metadata
        int total = batch->count();
        int registeredCount = 0;
        for (int i = 0; i < total; ++i) {
            FrameMetadata meta = batch->frameMetadata(i);
            bool selected = batch->isFrameSelected(i);
            if (meta.registered) {
                registeredCount++;
                qDebug().noquote() << QString("[Frame %1] SUCCESS: Name=%2, dx=%3, dy=%4, theta=%5, stars=%6, selected=%7")
                    .arg(i)
                    .arg(QString::fromStdString(batch->frameName(i)))
                    .arg(meta.dx)
                    .arg(meta.dy)
                    .arg(meta.theta)
                    .arg(meta.starCount)
                    .arg(selected ? "YES" : "NO");
            } else {
                qDebug().noquote() << QString("[Frame %1] FAILED : Name=%2, selected=%3")
                    .arg(i)
                    .arg(QString::fromStdString(batch->frameName(i)))
                    .arg(selected ? "YES" : "NO");
            }
        }
        qDebug() << "[MainWindow] Summary:" << registeredCount << "/" << total << "frames successfully registered.";
        
        if (registeredCount == 0) {
            qCritical() << "[MainWindow] No frames registered successfully! Aborting alignment.";
            if (m_exitAfterLoad) QCoreApplication::exit(1);
            return;
        }

        // Align the registered frames
        qDebug() << "[MainWindow] Running AlignAlgorithm...";
        AlignAlgorithm align;
        align.execute(m_workspace, {
            {"input_name", "LightBatch"},
            {"output_name", "AlignedBatch"},
            {"drizzle_scale", "1.0"},
            {"threads", "-1"},
            {"evict_cache", "true"}
        });

        qDebug() << "[MainWindow] Running StackingAlgorithm...";
        StackingAlgorithm stack;
        stack.execute(m_workspace, {
            {"input_name", "AlignedBatch"},
            {"output_name", "StackedMaster"},
            {"method", "average"},
            {"rejection", "none"},
            {"sigma_low", "3.0"},
            {"sigma_high", "3.0"},
            {"quantile_low", "0.2"},
            {"quantile_high", "0.2"},
            {"stacking_mode", "ram"},
            {"threads", "-1"}
        });

        // Save the stacked result to ./stacked_real_output.fits
        WorkspaceElement stackedElem = m_workspace.getElement("StackedMaster");
        ImageVariant stackedImg;
        if (std::holds_alternative<GrayscaleImagePtr>(stackedElem)) {
            stackedImg = std::get<GrayscaleImagePtr>(stackedElem);
        } else if (std::holds_alternative<RGBImagePtr>(stackedElem)) {
            stackedImg = std::get<RGBImagePtr>(stackedElem);
        }
        
        QString outPath = "./stacked_real_output.fits";
        qDebug() << "[MainWindow] Saving stacked master to:" << outPath;
        FitsIO writer;
        if (writer.writeImage(outPath.toStdString(), stackedImg)) {
            qDebug() << "[MainWindow] Saved stacked master successfully to" << outPath;

            // Save the registered batch to test metadata saving and loading
            QString batchOutPath = "./registered_real_batch.fits";
            qDebug() << "[MainWindow] Saving registered batch to:" << batchOutPath;
            if (writer.writeBatch(batchOutPath.toStdString(), batch)) {
                qDebug() << "[MainWindow] Saved registered batch successfully to" << batchOutPath;
                
                // Read it back to verify persistence!
                try {
                    FitsIO reader;
                    ImageBatchPtr readBackBatch = reader.readBatch({batchOutPath.toStdString()});
                    qDebug() << "[MainWindow] Verified: Read back registered batch with" << readBackBatch->count() << "frames.";
                    int regCount = 0;
                    for (int i = 0; i < readBackBatch->count(); ++i) {
                        if (readBackBatch->frameMetadata(i).registered) regCount++;
                    }
                    qDebug() << "[MainWindow] Verified:" << regCount << "out of" << readBackBatch->count() << "frames have active registration metadata in file.";
                } catch (const std::exception& e) {
                    qCritical() << "[MainWindow] Failed to read back and verify registered batch:" << e.what();
                }
            } else {
                qWarning() << "[MainWindow] Failed to save registered batch.";
            }
            
            // Analyze the stars in the stacked master to evaluate quality
            qDebug() << "[MainWindow] Running StarFinder on stacked master...";
            if (std::holds_alternative<GrayscaleImagePtr>(stackedImg)) {
                auto gray = std::get<GrayscaleImagePtr>(stackedImg);
                std::vector<Star> stars = StarFinder::findStars(gray, 100, 5.0, "adaptive", 10, 1.5, 0.90);
                qDebug() << "[MainWindow] Found" << stars.size() << "stars in stacked master.";
                
                double sumFwhm = 0.0;
                double sumEcc = 0.0;
                int count = 0;
                for (size_t i = 0; i < stars.size(); ++i) {
                    if (i < 20) {
                        qDebug().noquote() << QString("  Star %1: x=%2, y=%3, peak=%4, fwhm=%5, eccentricity=%6")
                            .arg(i+1)
                            .arg(stars[i].x)
                            .arg(stars[i].y)
                            .arg(stars[i].peak)
                            .arg(stars[i].fwhm)
                            .arg(stars[i].eccentricity);
                    }
                    sumFwhm += stars[i].fwhm;
                    sumEcc += stars[i].eccentricity;
                    count++;
                }
                if (count > 0) {
                    qDebug() << "[MainWindow] Average FWHM:" << (sumFwhm / count) << "pixels";
                    qDebug() << "[MainWindow] Average Eccentricity:" << (sumEcc / count);
                }
            }
            
            if (m_exitAfterLoad) QCoreApplication::exit(0);
        } else {
            qCritical() << "[MainWindow] Failed to save stacked master.";
            if (m_exitAfterLoad) QCoreApplication::exit(1);
        }
    } catch (const std::exception& e) {
        qCritical() << "[MainWindow] Exception during pipeline execution:" << e.what();
        if (m_exitAfterLoad) QCoreApplication::exit(1);
    }
}


void MainWindow::prepareStartupLayout(const StartupOptions& opts) {
    if (opts.projectPath.isEmpty()) {
        if (!opts.sessionPath.isEmpty()) {
            ProjectUISerializer::loadSession(opts.sessionPath, m_workspaceArea, buildDialogSet(), this);
        } else if (!opts.noRestore) {
            ProjectUISerializer::loadSession(defaultSessionPath(), m_workspaceArea, buildDialogSet(), this);
        }
    }
}

void MainWindow::applyStartupOptions(const StartupOptions& opts) {
    m_exitAfterLoad = opts.exitAfterLoad;

    if (!opts.projectPath.isEmpty()) {
        openProject(opts.projectPath);
    }

    int imageCounter = 1;
    for (const QString& imgPath : opts.imagesToLoad) {
        loadImageDirectly(imgPath, QString("Image%1").arg(imageCounter++));
    }

    if (!opts.runWorkflowPath.isEmpty()) {
        m_pendingCLIAction = true;
        m_workflowRunning = true;
        if (!m_workflowRunner) {
            m_workflowRunner = new WorkflowRunner(this, this);
            connect(m_workflowRunner, &WorkflowRunner::finished, this, [this](bool success, const QString&) {
                m_workflowRunning = false;
                m_cliExitCode = success ? 0 : 1;
                onCLIActionFinished();
            });
        }
        m_workflowRunner->startFromFile(opts.runWorkflowPath);
    } else if (!opts.runAlgoName.isEmpty()) {
        m_pendingCLIAction = true;
        std::map<std::string, std::string> configMap;
        if (!opts.algoOptsStr.isEmpty()) {
            QStringList pairs = opts.algoOptsStr.split(',', Qt::SkipEmptyParts);
            for (const QString& pair : pairs) {
                QStringList kv = pair.split('=', Qt::KeepEmptyParts);
                if (kv.size() >= 2) {
                    configMap[kv[0].toStdString()] = kv[1].toStdString();
                }
            }
        }
        executeAlgorithmSlot(opts.runAlgoName.toStdString(), configMap);
    } else if (!opts.runPclPath.isEmpty()) {
        m_pendingCLIAction = true;
        ensurePCLBridge();
        m_pclBridge->loadModule(opts.runPclPath);
        auto processes = m_pclBridge->registeredProcesses();
        if (!processes.empty()) {
            m_pclBridge->launchInterface(processes[0], this);
        }
        if (m_exitAfterLoad) {
            QTimer::singleShot(1000, this, [this]() {
                QCoreApplication::exit(0);
            });
        }
    } else if (!opts.testRegisterCube.isEmpty()) {
        m_pendingCLIAction = true;
        testRegisterOnCube(opts.testRegisterCube, opts.refIdx, opts.method);
        onCLIActionFinished();
    }

    if (m_exitAfterLoad && !m_pendingCLIAction) {
        QTimer::singleShot(0, qApp, &QApplication::quit);
    }
}

void MainWindow::onCLIActionFinished() {
    m_pendingCLIAction = false;
    if (m_exitAfterLoad) {
        int code = m_cliExitCode;
        QTimer::singleShot(0, qApp, [code]() {
            QCoreApplication::exit(code);
        });
    }
}

bool MainWindow::openProject(const QString& projectDir) {
    // Change CWD to the project directory
    if (!QDir::setCurrent(projectDir)) {
        QMessageBox::critical(this, "Open Project", "Cannot change working directory to:\n" + projectDir);
        return false;
    }

    bool ok = ProjectUISerializer::loadProject(projectDir,
                                              m_workspace,
                                              m_workspaceArea,
                                              this,
                                              buildDialogSet());
    if (ok) {
        m_projectPath = projectDir;
        if (m_saveProjectAct) m_saveProjectAct->setEnabled(true);
        setWindowTitle(QString("BLastro — %1").arg(QDir(projectDir).dirName()));
    }
    // Update PPW process folder label
    if (m_ppwDlg) m_ppwDlg->updateProcessDirLabel();
    return ok;
}

bool MainWindow::saveProject() {
    if (m_projectPath.isEmpty()) return saveProjectAs("");
    saveWorkspaceSingleImages(m_projectPath);
    return ProjectUISerializer::saveProject(m_projectPath,
                                          m_workspace,
                                          m_workspaceArea,
                                          buildDialogSet(),
                                          this);
}

bool MainWindow::saveProjectAs(const QString& dir) {
    QString projectDir = dir;
    if (projectDir.isEmpty()) {
        projectDir = QFileDialog::getExistingDirectory(this,
            "Select Project Folder", QDir::currentPath());
    }
    if (projectDir.isEmpty()) return false;

    // Ask about external references
    QStringList external = ProjectDataSerializer::externalReferences(projectDir, m_workspace);
    if (!external.isEmpty()) {
        auto result = QMessageBox::question(this, "External References",
            QString("The project contains %1 file(s) located outside the project folder.\n"
                    "Would you like to copy them into the project now?\n\n"
                    "(If you choose No, the project will reference them by absolute path.)").
                    arg(external.size()),
            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel);
        if (result == QMessageBox::Cancel) return false;
        if (result == QMessageBox::Yes) {
            ProjectDataSerializer::copyReferencesIntoProject(projectDir, m_workspace);
        }
    }

    QDir::setCurrent(projectDir);
    if (m_ppwDlg) m_ppwDlg->updateProcessDirLabel();
    saveWorkspaceSingleImages(projectDir);
    bool ok = ProjectUISerializer::saveProject(projectDir,
                                              m_workspace,
                                              m_workspaceArea,
                                              buildDialogSet(),
                                              this);
    if (ok) {
        m_projectPath = projectDir;
        if (m_saveProjectAct) m_saveProjectAct->setEnabled(true);
        setWindowTitle(QString("BLastro — %1").arg(QDir(projectDir).dirName()));
    }
    return ok;
}

void MainWindow::saveWorkspaceSingleImages(const QString& projectDir) {
    QDir dir(projectDir);
    if (!dir.exists("images")) {
        dir.mkdir("images");
    }
    QDir imgDir(dir.filePath("images"));

    // Collect names of all active single image elements currently in workspace
    QSet<QString> activeImageFiles;
    for (const auto& name : m_workspace.elementNames()) {
        WorkspaceElement elem = m_workspace.getElement(name);
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            activeImageFiles.insert(QString::fromStdString(name) + ".fits");
        }
    }

    // Identify any existing FITS files in images/ that are no longer active single images in m_workspace
    QFileInfoList existingFiles = imgDir.entryInfoList({"*.fits"}, QDir::Files);
    QStringList orphanedFiles;
    QList<QFileInfo> filesToPurge;
    for (const auto& fi : existingFiles) {
        if (!activeImageFiles.contains(fi.fileName())) {
            orphanedFiles << fi.fileName();
            filesToPurge << fi;
        }
    }

    // Prompt user with a single confirmation dialog before purging
    if (!orphanedFiles.isEmpty()) {
        QString msg = QString("The following %1 project image file(s) are no longer in the workspace:\n\n").arg(orphanedFiles.size());
        int showCount = std::min(static_cast<int>(orphanedFiles.size()), 10);
        for (int i = 0; i < showCount; ++i) {
            msg += QString(" • %1\n").arg(orphanedFiles[i]);
        }
        if (orphanedFiles.size() > 10) {
            msg += QString(" ... and %1 more.\n").arg(orphanedFiles.size() - 10);
        }
        msg += "\nWould you like to purge these orphaned image files from the project images folder?";

        auto reply = QMessageBox::question(this, "Purge Orphaned Project Images", msg,
                                          QMessageBox::Yes | QMessageBox::No,
                                          QMessageBox::Yes);
        if (reply == QMessageBox::Yes) {
            for (const auto& fi : filesToPurge) {
                QFile::remove(fi.absoluteFilePath());
                qDebug() << "[MainWindow::saveWorkspaceSingleImages] Purged orphaned project image:" << fi.fileName();
            }
        }
    }

    FitsIO writer;
    for (const auto& name : m_workspace.elementNames()) {
        WorkspaceElement elem = m_workspace.getElement(name);
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            auto img = std::get<GrayscaleImagePtr>(elem);
            if (img) {
                QString absPath = imgDir.absoluteFilePath(QString::fromStdString(name) + ".fits");
                try {
                    writer.writeImage(absPath.toStdString(), img);
                } catch (const std::exception& e) {
                    qWarning() << "[MainWindow::saveWorkspaceSingleImages] Error saving grayscale image:" << e.what();
                }
            }
        } else if (std::holds_alternative<RGBImagePtr>(elem)) {
            auto img = std::get<RGBImagePtr>(elem);
            if (img) {
                QString absPath = imgDir.absoluteFilePath(QString::fromStdString(name) + ".fits");
                try {
                    writer.writeImage(absPath.toStdString(), img);
                } catch (const std::exception& e) {
                    qWarning() << "[MainWindow::saveWorkspaceSingleImages] Error saving RGB image:" << e.what();
                }
            }
        }
    }
}

void MainWindow::onSetWorkFolder() {
    QString workDir = QFileDialog::getExistingDirectory(this,
        "Select Work Folder", QDir::currentPath());
    if (workDir.isEmpty()) return;
    if (!QDir::setCurrent(workDir)) {
        QMessageBox::critical(this, "Set Work Folder", "Cannot change working directory to:\n" + workDir);
        return;
    }
    if (m_projectPath.isEmpty()) {
        setWindowTitle(QString("BLastro — %1").arg(QDir(workDir).dirName()));
    }
    if (m_ppwDlg) m_ppwDlg->updateProcessDirLabel();
    showStatusMessage("Work folder set to " + workDir, 4000);
}

void MainWindow::onOpenProject() {
    QString projectDir = QFileDialog::getExistingDirectory(this,
        "Open Project Folder", QDir::currentPath());
    if (projectDir.isEmpty()) return;
    openProject(projectDir);
}

void MainWindow::onSaveProject() {
    saveProject();
}

void MainWindow::onSaveProjectAs() {
    saveProjectAs("");
}


} // namespace blastro
