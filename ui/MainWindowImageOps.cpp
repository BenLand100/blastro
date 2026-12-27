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
#include "io/TiffIO.h"
#include "io/FitsIO.h"
#include "ui/ExportImageDialog.h"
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
#include <QDialog>
#include <QDialogButtonBox>
#include <QComboBox>
#include <QCheckBox>
#include <QFormLayout>
#include <QVBoxLayout>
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

void MainWindow::onOpenImage() {
    QString filter = "All Images (*.fits *.fit *.fts *.fz *.xisf *.tif *.tiff *.png *.jpg *.jpeg *.bmp);;FITS Files (*.fits *.fit *.fts *.fz);;XISF Files (*.xisf);;TIFF Images (*.tif *.tiff);;Standard Images (*.png *.jpg *.jpeg *.bmp)";
    QStringList filepaths = QFileDialog::getOpenFileNames(this, "Open Images", "", filter);
    if (filepaths.isEmpty()) return;

    for (const QString& filepath : filepaths) {
        QFileInfo info(filepath);
        
        // Use filename as the image name by default, resolving duplicates
        QString baseName = info.completeBaseName();
        if (baseName.isEmpty()) {
            baseName = info.fileName();
        }
        QString name = baseName;
        int counter = 1;
        while (m_workspace.contains(name.toStdString())) {
            name = QString("%1_%2").arg(baseName).arg(counter++);
        }

        try {
            WorkspaceElement elem = std::visit([](auto&& arg) -> WorkspaceElement { return arg; },
                                               ImageReader::readImageAuto(filepath.toStdString()));

            addImageToWorkspace(name, elem);
        } catch (const std::exception& e) {
            QMessageBox::critical(this, "Error Opening Image", QString("Failed to load image %1:\n%2").arg(filepath).arg(e.what()));
        }
    }
}

void MainWindow::onOpenBatch() {
    QString filter = "Batch Formats (*.fits *.fit *.fts *.xisf *.lst);;FITS Files (*.fits *.fit *.fts);;XISF Files (*.xisf);;File Lists (*.lst);;All Files (*.*)";
    QStringList selectedFiles = QFileDialog::getOpenFileNames(this, "Open Batch or Images", "", filter);
    if (selectedFiles.isEmpty()) return;

    QStringList filepaths;

    // Check if the user selected a single file list file (.lst or .txt)
    if (selectedFiles.size() == 1) {
        QString filepath = selectedFiles.first();
        QFileInfo info(filepath);
        QString ext = info.suffix().toLower();
        if (ext == "lst" || ext == "txt") {
            QFile file(filepath);
            if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
                QTextStream in(&file);
                QDir baseDir = info.dir();
                while (!in.atEnd()) {
                    QString line = in.readLine().trimmed();
                    if (!line.isEmpty()) {
                        QFileInfo lineInfo(line);
                        // Resolve paths relative to the batch list file's directory
                        if (lineInfo.isRelative()) {
                            filepaths.append(baseDir.absoluteFilePath(line));
                        } else {
                            filepaths.append(line);
                        }
                    }
                }
                file.close();
            }
        } else {
            filepaths.append(filepath);
        }
    } else {
        filepaths = selectedFiles;
    }

    if (filepaths.isEmpty()) {
        QMessageBox::warning(this, "Open Batch", "No image files found in the selection.");
        return;
    }

    // Use filename as the batch name by default, resolving duplicates
    QString baseName;
    if (selectedFiles.size() == 1) {
        QFileInfo info(selectedFiles.first());
        baseName = info.completeBaseName();
        if (baseName.isEmpty()) baseName = info.fileName();
    } else {
        QFileInfo info(selectedFiles.first());
        baseName = info.completeBaseName() + "_batch";
    }
    QString name = baseName;
    int counter = 1;
    while (m_workspace.contains(name.toStdString())) {
        name = QString("%1_%2").arg(baseName).arg(counter++);
    }

    std::vector<std::string> stdPaths;
    for (const auto& path : filepaths) {
        stdPaths.push_back(path.toStdString());
    }

    try {
        ImageBatchPtr batch = ImageReader::readBatchAuto(stdPaths);

        if (batch) {
            addImageToWorkspace(name, batch);
        }
    } catch (const std::exception& e) {
        QMessageBox::critical(this, "Error Creating Batch", QString("Failed to load batch:\n%1").arg(e.what()));
    }
}

void MainWindow::onSaveActiveImage() {
    ImageVariant activeImg = m_workspaceArea->getActiveImage();
    QString activeName = m_workspaceArea->getActiveImageName();
    if (activeName.isEmpty()) {
        QMessageBox::warning(this, "Save Image", "No active image window to save");
        return;
    }

    // Native lossless BLastro format is 32-bit float FITS (with full headers, WCS, and BLASTR0_HISTORY)
    QString filter = "FITS Files (*.fits *.fit *.fts);;All Files (*.*)";
    QString defaultPath = activeName;
    if (!defaultPath.endsWith(".fits", Qt::CaseInsensitive) &&
        !defaultPath.endsWith(".fit", Qt::CaseInsensitive) &&
        !defaultPath.endsWith(".fts", Qt::CaseInsensitive)) {
        defaultPath += ".fits";
    }
    QString selectedFilter;
    QString filepath = QFileDialog::getSaveFileName(this, "Save Image (Native FITS)", defaultPath, filter, &selectedFilter);
    if (filepath.isEmpty()) return;

    QFileInfo info(filepath);
    QString ext = info.suffix().toLower();
    if (ext.isEmpty()) {
        filepath += ".fits";
    } else if (ext != "fits" && ext != "fit" && ext != "fts") {
        QMessageBox::information(
            this,
            "Use Export for Non-FITS Formats",
            "Save Active Image writes BLastro's native lossless FITS format (.fits/.fit/.fts).\n"
            "Use File -> Export Active Image (Ctrl+Shift+E) to export to TIFF, PNG, JPEG, XISF, or BMP.");
        return;
    }

    try {
        FitsIO writer;
        if (writer.writeImage(filepath.toStdString(), activeImg)) {
            QMessageBox::information(this, "Save Image", "FITS image saved successfully.");
        } else {
            QMessageBox::critical(this, "Save Image", "Failed to save FITS image.");
        }
    } catch (const std::exception& e) {
        QMessageBox::critical(this, "Save Image Error", QString("Error saving image:\n%1").arg(e.what()));
    }
}

void MainWindow::onExportActiveImage() {
    ImageVariant activeImg = m_workspaceArea->getActiveImage();
    QString activeName = m_workspaceArea->getActiveImageName();
    if (activeName.isEmpty()) {
        QMessageBox::warning(this, "Export Image", "No active image window to export");
        return;
    }

    QString filter = "TIFF Image (*.tif *.tiff);;PNG Image (*.png);;JPEG Image (*.jpg *.jpeg);;PixInsight XISF (*.xisf);;BMP Image (*.bmp);;All Files (*.*)";
    QString defaultPath = QFileInfo(activeName).completeBaseName();
    if (defaultPath.isEmpty()) defaultPath = activeName;
    defaultPath += ".tif";

    QString selectedFilter;
    QString filepath = QFileDialog::getSaveFileName(this, "Export Image As", defaultPath, filter, &selectedFilter);
    if (filepath.isEmpty()) return;

    QFileInfo info(filepath);
    QString ext = info.suffix().toLower();
    if (ext.isEmpty()) {
        if (selectedFilter.contains("png", Qt::CaseInsensitive)) {
            filepath += ".png"; ext = "png";
        } else if (selectedFilter.contains("jpg", Qt::CaseInsensitive) || selectedFilter.contains("jpeg", Qt::CaseInsensitive)) {
            filepath += ".jpg"; ext = "jpg";
        } else if (selectedFilter.contains("xisf", Qt::CaseInsensitive)) {
            filepath += ".xisf"; ext = "xisf";
        } else if (selectedFilter.contains("bmp", Qt::CaseInsensitive)) {
            filepath += ".bmp"; ext = "bmp";
        } else {
            filepath += ".tif"; ext = "tif";
        }
    }

    if (ext == "fits" || ext == "fit" || ext == "fts") {
        // Gracefully allow if user explicitly typed a FITS extension
        try {
            FitsIO writer;
            if (writer.writeImage(filepath.toStdString(), activeImg)) {
                QMessageBox::information(this, "Export Image", "FITS image saved successfully.");
            } else {
                QMessageBox::critical(this, "Export Image", "Failed to save FITS image.");
            }
        } catch (const std::exception& e) {
            QMessageBox::critical(this, "Export Image Error", QString("Error exporting image:\n%1").arg(e.what()));
        }
        return;
    }

    WorkspaceImageWindow* activeWin = m_workspaceArea->getImageWindow(activeName);
    ImageView* activeView = activeWin ? activeWin->imageView() : nullptr;
    const bool hasStretch = activeView && activeView->hasActiveDisplayStretch();
    const QString stretchMode = activeView ? activeView->displayModeName() : QString("Linear (Normal)");

    ExportImageDialog dlg(ext, hasStretch, stretchMode, this);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    ImageExportOptions opts = dlg.options();

    ImageVariant exportImg = activeImg;
    if (opts.applyCurrentStretch && activeView) {
        exportImg = activeView->renderCurrentStretch();
    }

    bool success = false;
    try {
        if (ext == "xisf") {
            XisfIO writer;
            success = writer.writeImage(filepath.toStdString(), exportImg);
        } else if (ext == "tif" || ext == "tiff") {
            TiffIO writer;
            success = writer.writeImage(filepath.toStdString(), exportImg, opts);
        } else {
            QtImageIO writer;
            success = writer.writeImage(filepath.toStdString(), exportImg, opts);
        }

        if (success) {
            QMessageBox::information(this, "Export Image", "Image exported successfully.");
        } else {
            QMessageBox::critical(this, "Export Image", "Failed to export image.");
        }
    } catch (const std::exception& e) {
        QMessageBox::critical(this, "Export Image Error", QString("Error exporting image:\n%1").arg(e.what()));
    }
}

void MainWindow::onAddToBatch() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) {
        QMessageBox::warning(this, "Add to Batch", "No active window to add to.");
        return;
    }

    QString activeName = m_workspaceArea->getActiveImageName();
    if (activeName.isEmpty()) {
        QMessageBox::warning(this, "Add to Batch", "No active image window.");
        return;
    }

    WorkspaceImageWindow* win = qobject_cast<WorkspaceImageWindow*>(activeSub->widget());
    if (!win) {
        QMessageBox::warning(this, "Add to Batch", "Active window is not an image window.");
        return;
    }

    WorkspaceElement elem = win->element();
    bool wasSingleImage = std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem);
    ImageBatchPtr batch;
    BatchImageWidget* bw = nullptr;

    if (wasSingleImage) {
        // Convert single image to a batch of 1
        ImageVariant image;
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            image = std::get<GrayscaleImagePtr>(elem);
        } else {
            image = std::get<RGBImagePtr>(elem);
        }

        std::string stdName = activeName.toStdString();
        // Construct the batch
        batch = std::make_shared<ImageBatch>(
            1,
            [image](int) { return image; },
            std::vector<std::string>{ stdName },
            std::vector<std::string>{ "" }
        );

        // Capture geometry of the old window
        QRect geom = activeSub->geometry();

        // Update in the workspace registry and recreate the MDI subwindow
        if (m_workspace.contains(stdName)) {
            m_workspace.unregisterElement(stdName);
        }
        m_workspace.registerElement(stdName, batch);

        m_workspaceArea->removeElementView(activeName);
        QMdiSubWindow* newSub = m_workspaceArea->addElementView(activeName, batch);
        if (newSub) {
            newSub->setGeometry(geom);
            // Re-extract the new WorkspaceImageWindow and its BatchImageWidget
            win = qobject_cast<WorkspaceImageWindow*>(newSub->widget());
            if (win) {
                bw = qobject_cast<BatchImageWidget*>(win->viewportWidget());
            }
        }
        
        // Prompt the user: "Add more images?"
        QMessageBox::StandardButton reply = QMessageBox::question(
            this,
            "Add to Batch",
            "This image has been converted to a batch of one.\nDo you want to add more images to this batch?",
            QMessageBox::Yes | QMessageBox::No
        );
        
        if (reply == QMessageBox::No) {
            return; // Done! It stays a batch of one.
        }
    } else if (std::holds_alternative<ImageBatchPtr>(elem)) {
        batch = std::get<ImageBatchPtr>(elem);
        bw = qobject_cast<BatchImageWidget*>(win->viewportWidget());
    }

    if (bw) {
        QString filter = "All Images (*.fits *.fit *.fts *.xisf *.png *.jpg *.jpeg *.tiff *.bmp);;FITS Files (*.fits *.fit *.fts);;XISF Files (*.xisf);;Standard Images (*.png *.jpg *.jpeg *.tiff *.bmp)";
        QStringList selectedFiles = QFileDialog::getOpenFileNames(this, "Add Images to Batch", "", filter);
        if (selectedFiles.isEmpty()) return;

        for (const auto& filepath : selectedFiles) {
            QFileInfo info(filepath);
            std::string stdPath = filepath.toStdString();
            std::string name = info.fileName().toStdString();

            try {
                ImageVariant img = ImageReader::readImageAuto(stdPath);

                bw->addFrame(name, stdPath, img);
            } catch (const std::exception& e) {
                QMessageBox::critical(this, "Error Adding Frame",
                                     QString("Failed to load and add frame:\n%1\n\nError: %2").arg(filepath).arg(e.what()));
            }
        }
    } else {
        QMessageBox::warning(this, "Add to Batch", "Could not find batch controls widget.");
    }
}

void MainWindow::onSaveActiveBatch() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) {
        QMessageBox::warning(this, "Save Active Batch", "No active window to save.");
        return;
    }

    WorkspaceImageWindow* win = qobject_cast<WorkspaceImageWindow*>(activeSub->widget());
    if (!win) {
        QMessageBox::warning(this, "Save Active Batch", "Active window is not an image window.");
        return;
    }

    WorkspaceElement elem = win->element();
    if (!std::holds_alternative<ImageBatchPtr>(elem)) {
        QMessageBox::warning(this, "Save Active Batch", "Active window does not contain an image batch.");
        return;
    }

    ImageBatchPtr batch = std::get<ImageBatchPtr>(elem);

    QString filter = "File List (*.lst);;FITS Cube (*.fits *.fit)";
    QString selectedFilter;
    QString filepath = QFileDialog::getSaveFileName(this, "Save Batch As", "", filter, &selectedFilter);
    if (filepath.isEmpty()) return;

    QFileInfo info(filepath);
    QString ext = info.suffix().toLower();

    try {
        bool success = false;
        if (ext == "lst") {
            QFile file(filepath);
            if (file.open(QIODevice::WriteOnly | QIODevice::Text)) {
                QTextStream out(&file);
                for (int i = 0; i < batch->count(); ++i) {
                    std::string path = batch->frameFilepath(i);
                    if (!path.empty()) {
                        out << QString::fromStdString(path) << "\n";
                    }
                }
                file.close();
                success = true;
            }
        } else if (ext == "fits" || ext == "fit") {
            FitsIO writer;
            success = writer.writeBatch(filepath.toStdString(), batch);
        }

        if (success) {
            QMessageBox::information(this, "Save Batch", "Batch saved successfully.");
        } else {
            QMessageBox::critical(this, "Save Batch", "Failed to save batch.");
        }
    } catch (const std::exception& e) {
        QMessageBox::critical(this, "Save Batch Error", QString("Error saving batch:\n%1").arg(e.what()));
    }
}


void MainWindow::addImageToWorkspace(const QString& name, const WorkspaceElement& element) {
    std::string stdName = name.toStdString();
    
    // Register in workspace core model. The callbacks on WorkspaceRegistry will
    // automatically handle creating/updating the MDI window and updating open dialogs.
    if (m_workspace.contains(stdName)) {
        m_workspace.unregisterElement(stdName);
    }
    m_workspace.registerElement(stdName, element);
}


bool MainWindow::loadImageDirectly(const QString& filepath, const QString& refName) {
    QFileInfo info(filepath);
    if (!info.exists()) {
        qCritical() << "[MainWindow] Image file does not exist:" << filepath;
        return false;
    }
    try {
        WorkspaceElement elem = std::visit([](auto&& arg) -> WorkspaceElement { return arg; },
                                           ImageReader::readImageAuto(filepath.toStdString()));
        addImageToWorkspace(refName, elem);
        qDebug() << "[MainWindow] Successfully loaded image" << filepath << "as" << refName;
        return true;
    } catch (const std::exception& e) {
        qCritical() << "[MainWindow] Failed to load image:" << e.what();
        return false;
    }
}


void MainWindow::onUndo() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        if (wsWindow->canUndo()) {
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                if (dlg->hasActivePreview()) dlg->clearPreview();
            }
            wsWindow->undo();
            QString activeName = wsWindow->name();
            m_workspace.registerElement(activeName.toStdString(), wsWindow->element());
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
            updateImageMenuState();
        }
    }
}

void MainWindow::onRedo() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        if (wsWindow->canRedo()) {
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                if (dlg->hasActivePreview()) dlg->clearPreview();
            }
            wsWindow->redo();
            QString activeName = wsWindow->name();
            m_workspace.registerElement(activeName.toStdString(), wsWindow->element());
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
            updateImageMenuState();
        }
    }
}

void MainWindow::onFlipVertical() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        WorkspaceElement elem = wsWindow->element();
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            wsWindow->saveUndoState(OperationRecord::makeImageOp("flip_vertical"));
            ImageVariant activeImg = wsWindow->currentImage();
            ImageOperations::flipVertical(activeImg);
            wsWindow->notifyImageUpdated();
            updateImageMenuState();
        }
    }
}

void MainWindow::onMirrorHorizontal() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        WorkspaceElement elem = wsWindow->element();
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            wsWindow->saveUndoState(OperationRecord::makeImageOp("mirror_horizontal"));
            ImageVariant activeImg = wsWindow->currentImage();
            ImageOperations::mirrorHorizontal(activeImg);
            wsWindow->notifyImageUpdated();
            updateImageMenuState();
        }
    }
}

void MainWindow::onRotate180() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        WorkspaceElement elem = wsWindow->element();
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            wsWindow->saveUndoState(OperationRecord::makeImageOp("rotate_180"));
            ImageVariant activeImg = wsWindow->currentImage();
            ImageOperations::rotate180(activeImg);
            wsWindow->notifyImageUpdated();
            updateImageMenuState();
        }
    }
}

void MainWindow::onRotate90CW() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        WorkspaceElement elem = wsWindow->element();
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            wsWindow->saveUndoState(OperationRecord::makeImageOp("rotate_90_cw"));
            ImageVariant activeImg = wsWindow->currentImage();
            ImageVariant rotated = ImageOperations::rotate90CW(activeImg);
            WorkspaceElement elemRotated;
            if (std::holds_alternative<GrayscaleImagePtr>(rotated)) {
                elemRotated = std::get<GrayscaleImagePtr>(rotated);
            } else {
                elemRotated = std::get<RGBImagePtr>(rotated);
            }
            wsWindow->setElement(elemRotated);
            QString activeName = wsWindow->name();
            m_workspace.registerElement(activeName.toStdString(), elemRotated);
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
            updateImageMenuState();
        }
    }
}

void MainWindow::onRotate90CCW() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        WorkspaceElement elem = wsWindow->element();
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            wsWindow->saveUndoState(OperationRecord::makeImageOp("rotate_90_ccw"));
            ImageVariant activeImg = wsWindow->currentImage();
            ImageVariant rotated = ImageOperations::rotate90CCW(activeImg);
            WorkspaceElement elemRotated;
            if (std::holds_alternative<GrayscaleImagePtr>(rotated)) {
                elemRotated = std::get<GrayscaleImagePtr>(rotated);
            } else {
                elemRotated = std::get<RGBImagePtr>(rotated);
            }
            wsWindow->setElement(elemRotated);
            QString activeName = wsWindow->name();
            m_workspace.registerElement(activeName.toStdString(), elemRotated);
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
            updateImageMenuState();
        }
    }
}

void MainWindow::onCrop() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        WorkspaceElement elem = wsWindow->element();
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            ImageView* iv = wsWindow->imageView();
            if (iv && iv->hasSelection()) {
                QRect rect = iv->selectionRect();
                wsWindow->saveUndoState(OperationRecord::makeImageOp("crop", {
                    {"x", std::to_string(rect.x())},
                    {"y", std::to_string(rect.y())},
                    {"width", std::to_string(rect.width())},
                    {"height", std::to_string(rect.height())}
                }));
                ImageVariant activeImg = wsWindow->currentImage();
                ImageVariant cropped = ImageOperations::crop(activeImg, rect);
                WorkspaceElement elemCropped;
                if (std::holds_alternative<GrayscaleImagePtr>(cropped)) {
                    elemCropped = std::get<GrayscaleImagePtr>(cropped);
                } else {
                    elemCropped = std::get<RGBImagePtr>(cropped);
                }
                wsWindow->setElement(elemCropped);
                QString activeName = wsWindow->name();
                m_workspace.registerElement(activeName.toStdString(), elemCropped);
                iv->clearSelection();
                for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                    dlg->refreshWorkspaceElements();
                }
                updateImageMenuState();
            }
        }
    }
}

void MainWindow::onCloneImage() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;

    WorkspaceImageWindow* win = qobject_cast<WorkspaceImageWindow*>(activeSub->widget());
    if (!win) return;

    ImageVariant current = win->currentImage();
    if (!std::holds_alternative<GrayscaleImagePtr>(current) && !std::holds_alternative<RGBImagePtr>(current)) {
        return;
    }

    ImageVariant cloned = ImageOperations::cloneImageVariant(current);

    QString baseName = win->name();
    if (!baseName.endsWith("_clone")) {
        baseName += "_clone";
    }

    QString name = baseName;
    int counter = 1;
    while (m_workspace.contains(name.toStdString())) {
        name = QString("%1_%2").arg(baseName).arg(counter++);
    }

    WorkspaceElement elem;
    if (std::holds_alternative<GrayscaleImagePtr>(cloned)) {
        elem = std::get<GrayscaleImagePtr>(cloned);
    } else {
        elem = std::get<RGBImagePtr>(cloned);
    }

    addImageToWorkspace(name, elem);
    showStatusMessage(QString("Cloned image '%1' as '%2'").arg(win->name()).arg(name), 3000);
}

void MainWindow::updateImageMenuState() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) {
        m_undoAct->setText("&Undo");
        m_redoAct->setText("&Redo");
        m_undoAct->setEnabled(false);
        m_redoAct->setEnabled(false);
        m_cloneAct->setEnabled(false);
        m_flipVertAct->setEnabled(false);
        m_mirrorHorizAct->setEnabled(false);
        m_rotate90CWAct->setEnabled(false);
        m_rotate90CCWAct->setEnabled(false);
        m_rotate180Act->setEnabled(false);
        m_cropAct->setEnabled(false);
        m_showBgeControlPointsAct->setEnabled(false);
        m_selectMaskAct->setEnabled(false);
        m_showMaskAct->setEnabled(false);
        m_invertMaskAct->setEnabled(false);
        m_enableMaskAct->setEnabled(false);
        m_removeMaskAct->setEnabled(false);
        return;
    }

    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        WorkspaceElement elem = wsWindow->element();
        bool isSingleImage = std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem);
        
        m_undoAct->setText(isSingleImage ? wsWindow->undoActionLabel() : "&Undo");
        m_redoAct->setText(isSingleImage ? wsWindow->redoActionLabel() : "&Redo");
        m_undoAct->setEnabled(isSingleImage && wsWindow->canUndo());
        m_redoAct->setEnabled(isSingleImage && wsWindow->canRedo());
        m_cloneAct->setEnabled(isSingleImage);
        
        m_flipVertAct->setEnabled(isSingleImage);
        m_mirrorHorizAct->setEnabled(isSingleImage);
        m_rotate90CWAct->setEnabled(isSingleImage);
        m_rotate90CCWAct->setEnabled(isSingleImage);
        m_rotate180Act->setEnabled(isSingleImage);
        
        ImageView* iv = wsWindow->imageView();
        m_cropAct->setEnabled(isSingleImage && iv && iv->hasSelection());
        m_showBgeControlPointsAct->setEnabled(iv != nullptr);
        if (iv) {
            m_showBgeControlPointsAct->blockSignals(true);
            m_showBgeControlPointsAct->setChecked(iv->showBgeControlPoints());
            m_showBgeControlPointsAct->blockSignals(false);
        }

        m_selectMaskAct->setEnabled(isSingleImage);
        auto maskAtt = isSingleImage ? m_workspace.getMaskAttachment(wsWindow->name().toStdString()) : std::nullopt;
        const bool hasMask = maskAtt.has_value();
        m_showMaskAct->setEnabled(hasMask);
        m_invertMaskAct->setEnabled(hasMask);
        m_enableMaskAct->setEnabled(hasMask);
        m_removeMaskAct->setEnabled(hasMask);

        m_showMaskAct->blockSignals(true);
        m_showMaskAct->setChecked(hasMask && maskAtt->visible);
        m_showMaskAct->blockSignals(false);

        m_invertMaskAct->blockSignals(true);
        m_invertMaskAct->setChecked(hasMask && maskAtt->inverted);
        m_invertMaskAct->blockSignals(false);

        m_enableMaskAct->blockSignals(true);
        m_enableMaskAct->setChecked(hasMask && maskAtt->enabled);
        m_enableMaskAct->blockSignals(false);
    } else {
        m_undoAct->setText("&Undo");
        m_redoAct->setText("&Redo");
        m_undoAct->setEnabled(false);
        m_redoAct->setEnabled(false);
        m_cloneAct->setEnabled(false);
        m_flipVertAct->setEnabled(false);
        m_mirrorHorizAct->setEnabled(false);
        m_rotate90CWAct->setEnabled(false);
        m_rotate90CCWAct->setEnabled(false);
        m_rotate180Act->setEnabled(false);
        m_cropAct->setEnabled(false);
        m_showBgeControlPointsAct->setEnabled(false);
        m_selectMaskAct->setEnabled(false);
        m_showMaskAct->setEnabled(false);
        m_invertMaskAct->setEnabled(false);
        m_enableMaskAct->setEnabled(false);
        m_removeMaskAct->setEnabled(false);
    }
}

void MainWindow::onToggleShowBgeControlPoints(bool checked) {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (activeSub) {
        if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
            if (ImageView* iv = wsWindow->imageView()) {
                iv->setShowBgeControlPoints(checked, true);
            }
        }
    }
}

void MainWindow::syncMaskOverlayForTarget(const QString& targetName) {
    WorkspaceImageWindow* win = m_workspaceArea->getImageWindow(targetName);
    if (!win) return;

    const std::string stdTarget = targetName.toStdString();
    auto att = m_workspace.getMaskAttachment(stdTarget);
    auto maskImg = m_workspace.getMaskImage(stdTarget);
    if (att && maskImg) {
        win->setMaskState(QString::fromStdString(att->maskName), maskImg,
                          att->enabled, att->inverted, att->visible);
    } else {
        win->clearMaskState();
    }
}

void MainWindow::onSelectMask() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget());
    if (!wsWindow) return;

    const std::string targetName = wsWindow->name().toStdString();
    WorkspaceElement targetElem = wsWindow->element();
    int targetW = 0, targetH = 0;
    if (std::holds_alternative<GrayscaleImagePtr>(targetElem)) {
        auto g = std::get<GrayscaleImagePtr>(targetElem);
        if (!g) return;
        targetW = g->width();
        targetH = g->height();
    } else if (std::holds_alternative<RGBImagePtr>(targetElem)) {
        auto rgb = std::get<RGBImagePtr>(targetElem);
        if (!rgb) return;
        targetW = rgb->width();
        targetH = rgb->height();
    } else {
        return;
    }

    QStringList candidates;
    for (const auto& name : m_workspace.elementNames()) {
        if (name == targetName) continue;
        WorkspaceElement elem = m_workspace.getElement(name);
        if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            auto g = std::get<GrayscaleImagePtr>(elem);
            if (g && g->width() == targetW && g->height() == targetH) {
                candidates.append(QString::fromStdString(name));
            }
        }
    }

    if (candidates.isEmpty()) {
        QMessageBox::information(
            this, "Select Mask",
            QString("No dimension-matching (%1×%2) grayscale images are currently open in the workspace.\n\n"
                    "Use Image → Mask → Create Range Mask… or open/extract a grayscale image of matching dimensions.")
                .arg(targetW).arg(targetH));
        return;
    }

    QDialog dlg(this);
    dlg.setWindowTitle(QString("Select Mask for '%1'").arg(wsWindow->name()));
    QVBoxLayout* layout = new QVBoxLayout(&dlg);
    QFormLayout* form = new QFormLayout();

    QComboBox* maskCombo = new QComboBox(&dlg);
    maskCombo->addItems(candidates);
    auto existingAtt = m_workspace.getMaskAttachment(targetName);
    if (existingAtt) {
        int idx = maskCombo->findText(QString::fromStdString(existingAtt->maskName));
        if (idx >= 0) maskCombo->setCurrentIndex(idx);
    }
    form->addRow("Grayscale Mask:", maskCombo);

    QCheckBox* invertChk = new QCheckBox("Invert mask", &dlg);
    invertChk->setChecked(existingAtt ? existingAtt->inverted : false);
    form->addRow("", invertChk);

    QCheckBox* showChk = new QCheckBox("Show mask overlay", &dlg);
    showChk->setChecked(existingAtt ? existingAtt->visible : true);
    form->addRow("", showChk);

    layout->addLayout(form);

    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    layout->addWidget(buttons);

    if (dlg.exec() == QDialog::Accepted) {
        const std::string maskName = maskCombo->currentText().toStdString();
        if (m_workspace.setMask(targetName, maskName, invertChk->isChecked(), showChk->isChecked(), true)) {
            showStatusMessage(QString("Set mask '%1' on '%2'").arg(maskCombo->currentText(), wsWindow->name()), 4000);
        }
    }
}

void MainWindow::onToggleShowMask(bool checked) {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        m_workspace.setMaskVisible(wsWindow->name().toStdString(), checked);
    }
}

void MainWindow::onToggleInvertMask(bool checked) {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        m_workspace.setMaskInverted(wsWindow->name().toStdString(), checked);
    }
}

void MainWindow::onToggleEnableMask(bool checked) {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        m_workspace.setMaskEnabled(wsWindow->name().toStdString(), checked);
    }
}

void MainWindow::onRemoveMask() {
    QMdiSubWindow* activeSub = m_workspaceArea->activeSubWindow();
    if (!activeSub) return;
    if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
        if (m_workspace.removeMask(wsWindow->name().toStdString())) {
            showStatusMessage(QString("Removed mask from '%1'").arg(wsWindow->name()), 3000);
        }
    }
}

// ── Project / session helpers ─────────────────────────────────────────────────


void MainWindow::loadBatchPaths(const QStringList& paths, const QString& name) {
    if (paths.isEmpty()) return;

    QStringList existingPaths;
    QStringList missingPaths;
    for (const auto& p : paths) {
        if (QFile::exists(p)) {
            existingPaths << p;
        } else {
            missingPaths << p;
        }
    }

    if (!missingPaths.isEmpty()) {
        QMessageBox::warning(this, "Missing Files",
                             QString("The following files in batch '%1' could not be found and will be skipped:\n\n%2")
                             .arg(name)
                             .arg(missingPaths.join("\n")));
    }

    if (existingPaths.isEmpty()) {
        qWarning() << "[MainWindow::loadBatchPaths] Warning: All files in batch '" << name << "' are missing. Skipping batch loading.";
        return;
    }

    try {
        std::vector<std::string> names, filepaths;
        ImageBatch::LoaderFunc loader = [existingPaths](int i) -> ImageVariant {
            return ImageReader::readImageAuto(existingPaths[i].toStdString());
        };
        for (const auto& p : existingPaths) {
            QFileInfo fi(p);
            names.push_back(fi.completeBaseName().toStdString());
            filepaths.push_back(p.toStdString());
        }
        auto batch = std::make_shared<ImageBatch>(existingPaths.size(), loader, names, filepaths);
        QString wsName = name.isEmpty() ? QFileInfo(existingPaths.first()).completeBaseName() : name;
        addImageToWorkspace(wsName, batch);
    } catch (const std::exception& e) {
        qWarning() << "[MainWindow::loadBatchPaths] Error:" << e.what();
    }
}


} // namespace blastro
