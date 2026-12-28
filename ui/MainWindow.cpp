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
#include "ui/SCNRDialog.h"
#include "ui/ChannelOperationsDialog.h"
#include "ui/RangeMaskDialog.h"
#include "ui/FrameAlignmentDialog.h"
#include "core/MaskUtils.h"
#include "ui/HistoryDialog.h"
#include "ui/WorkflowDialog.h"
#include "ui/RcAstroDialog.h"
#include "ui/PresetBar.h"
#include "ui/ToolbarManager.h"
#include "ui/ToolbarIconHelper.h"
#include "core/PresetRegistry.h"
#include <QBoxLayout>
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
#include <QJsonDocument>
#include <QJsonObject>

namespace blastro {

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent),
      m_workspaceArea(new WorkspaceArea(this)),
      m_imageCounter(1) {
      
    setCentralWidget(m_workspaceArea);
    m_workspaceArea->setWorkspaceRegistry(&m_workspace);
    setWindowTitle("BLastro - Astronomical Image Processing");
    resize(1024, 768);

    createMenus();

    // Dark theme for main window
    setStyleSheet(
        "QMainWindow { background-color: #121212; }"
        "QMenuBar { background-color: #202020; color: #ffffff; }"
        "QMenuBar::item:selected { background-color: #007acc; }"
        "QMenuBar::item:disabled { color: #555555; }"
        "QMenu { background-color: #202020; color: #ffffff; border: 1px solid #555; }"
        "QMenu::item:selected { background-color: #007acc; color: #ffffff; }"
        "QMenu::item:disabled { color: #555555; background-color: transparent; }"
    );

    // Initialize status bar
    // Right side: pixel coordinate readout (permanent = right-aligned)
    m_statusReadout = new QLabel(this);
    m_statusReadout->setStyleSheet("color: #aaa; font-family: monospace; font-size: 11px; margin-right: 10px;");

    // Add permanently: the readout goes to the right
    statusBar()->addPermanentWidget(m_statusReadout);
    statusBar()->setStyleSheet("QStatusBar { background-color: #202020; color: #aaa; border-top: 1px solid #333; font-size: 11px; }");

    // Left side: Target indicator label and status message side-by-side
    m_targetLabel = new QLabel("Target: [None]", this);
    m_targetLabel->setStyleSheet("color: #aaa; font-family: sans-serif; font-size: 11px; margin-left: 5px; margin-right: 15px;");
    statusBar()->addWidget(m_targetLabel);

    // Add status label for left status messages side-by-side with progress bar
    m_statusLabel = new QLabel("Ready", this);
    m_statusLabel->setStyleSheet("color: #aaa; font-family: sans-serif; font-size: 11px; margin-left: 5px; margin-right: 10px;");
    statusBar()->addWidget(m_statusLabel);

    // Add and style progress bar in status bar
    m_progressBar = new QProgressBar(this);
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->setTextVisible(true);
    m_progressBar->setFixedWidth(150);
    m_progressBar->setFixedHeight(14);
    m_progressBar->setStyleSheet(
        "QProgressBar {"
        "   border: 1px solid #555;"
        "   background-color: #222;"
        "   color: #fff;"
        "   border-radius: 3px;"
        "   text-align: center;"
        "   font-weight: bold;"
        "   max-height: 14px;"
        "   width: 150px;"
        "}"
        "QProgressBar::chunk {"
        "   background-color: #007acc;"
        "}"
    );
    m_progressBar->hide();
    statusBar()->addWidget(m_progressBar);

    // Create the persistent MDI Log window
    LogWindow* logWindow = new LogWindow(this);
    QMdiSubWindow* logSub = m_workspaceArea->addSubWindow(logWindow, MdiLayer::Informational);
    logSub->setWindowTitle("Process Console");
    logSub->resize(600, 200);
    logSub->show();

    // Print welcome ASCII art and message
    QString welcomeArt = 
        "  ____  _               _             \n"
        " | __ )| |    __ _  ___| |_ _ __ ___  \n"
        " |  _ \\| |   / _` |/ __| __| '__/ _ \\ \n"
        " | |_) | |__| (_| |\\__ \\ |_| | | (_) |\n"
        " |____/|_____\\__,_||___/\\__|_|  \\___/ \n";
    logWindow->appendRawText(welcomeArt, "#00bcd4");
    logWindow->appendRawText(
        QString(" Welcome to BLastro - Astronomical Image Processing Platform\n"
                " Version %1\n"
                "----------------------------------------------------------------\n")
            .arg(QCoreApplication::applicationVersion()),
        "#a0a0a0");

    // Position log window near the bottom right by default
    logSub->move(0, 500);

    // Connect to subwindow activation signal
    connect(m_workspaceArea, &QMdiArea::subWindowActivated, this, &MainWindow::onSubWindowActivated);
    connect(m_workspaceArea, &WorkspaceArea::elementRenameRequested, this, &MainWindow::onRenameElement);
    connect(m_workspaceArea, &WorkspaceArea::elementClosed, this, [this](const QString& name) {
        m_workspace.unregisterElement(name.toStdString());
    });
    connect(m_workspaceArea, &WorkspaceArea::maskVisibilityToggleRequested, this, [this](const QString& targetName) {
        const std::string stdName = targetName.toStdString();
        if (auto att = m_workspace.getMaskAttachment(stdName)) {
            m_workspace.setMaskVisible(stdName, !att->visible);
        }
    });

    m_workspace.setElementRegisteredCallback([this](const std::string& name, bool visible) {
        QString qName = QString::fromStdString(name);
        QMetaObject::invokeMethod(this, [this, qName, visible]() {
            std::string stdName = qName.toStdString();
            if (!m_workspace.contains(stdName)) return;
            WorkspaceElement element = m_workspace.getElement(stdName);
            WorkspaceImageWindow* win = m_workspaceArea->getImageWindow(qName);
            if (win) {
                auto sameElement = [](const WorkspaceElement& a, const WorkspaceElement& b) -> bool {
                    if (a.index() != b.index()) return false;
                    if (std::holds_alternative<GrayscaleImagePtr>(a)) {
                        return std::get<GrayscaleImagePtr>(a).get() == std::get<GrayscaleImagePtr>(b).get();
                    }
                    if (std::holds_alternative<RGBImagePtr>(a)) {
                        return std::get<RGBImagePtr>(a).get() == std::get<RGBImagePtr>(b).get();
                    }
                    if (std::holds_alternative<ImageBatchPtr>(a)) {
                        return std::get<ImageBatchPtr>(a).get() == std::get<ImageBatchPtr>(b).get();
                    }
                    return false;
                };

                bool alreadyPreSaved = (m_inPlaceUndoSaved.erase(stdName) > 0);
                if (!sameElement(win->element(), element)) {
                    if (!alreadyPreSaved) {
                        win->saveUndoState();
                    }
                    win->setElement(element, true);
                }
                if (visible) m_workspaceArea->showElementView(qName);
            } else {
                m_inPlaceUndoSaved.erase(stdName);
                m_workspaceArea->addElementView(qName, element, visible);
            }
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
            if (m_workflowDlg) m_workflowDlg->refreshWorkspaceElements();
            updateImageMenuState();
        }, Qt::QueuedConnection);
    });

    m_workspace.setElementUnregisteredCallback([this](const std::string& name) {
        QString qName = QString::fromStdString(name);
        QMetaObject::invokeMethod(this, [this, qName]() {
            if (m_workspaceArea->getImageWindow(qName)) {
                m_workspaceArea->removeElementView(qName);
            }
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
            if (m_workflowDlg) m_workflowDlg->refreshWorkspaceElements();
            updateImageMenuState();
        }, Qt::QueuedConnection);
    });

    m_workspace.setElementRenamedCallback([this](const std::string& oldName, const std::string& newName) {
        QString qOld = QString::fromStdString(oldName);
        QString qNew = QString::fromStdString(newName);
        QMetaObject::invokeMethod(this, [this, qOld, qNew]() {
            if (m_workspaceArea->getImageWindow(qOld)) {
                m_workspaceArea->renameElementView(qOld, qNew);
            }
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
            if (m_workflowDlg) m_workflowDlg->refreshWorkspaceElements();
            if (m_historyDlg) m_historyDlg->refresh();
            updateImageMenuState();
        }, Qt::QueuedConnection);
    });

    m_workspace.setMaskChangedCallback([this](const std::string& targetName) {
        QString qTarget = QString::fromStdString(targetName);
        QMetaObject::invokeMethod(this, [this, qTarget]() {
            syncMaskOverlayForTarget(qTarget);
            updateImageMenuState();
        }, Qt::QueuedConnection);
    });

    // Discover RC-Astro CLI tools on startup (auto-detected on PATH or configured in Preferences)
    QTimer::singleShot(100, this, [this]() {
        refreshRcAstroTools();
    });

    // Auto-load legacy PCL modules from the PCL module folder on startup
    QTimer::singleShot(200, this, [this]() {
        Preferences& prefs = Preferences::instance();
        if (prefs.getPclPreloadLibDir()) {
            PCLBridge::preloadLibraries(QString::fromStdString(prefs.getPclLibFolder()));
        }
        QString moduleFolder = QString::fromStdString(prefs.getPclModuleFolder());
        if (!moduleFolder.isEmpty() && QDir(moduleFolder).exists()) {
            QDirIterator it(moduleFolder, 
#if defined(__linux__)
                            QStringList() << "*.so",
#elif defined(__APPLE__)
                            QStringList() << "*.dylib",
#else
                            QStringList() << "*.dll",
#endif
                            QDir::Files, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                QString fullPath = it.next();
                loadAndShowPlugin(fullPath);
                qDebug() << "[MainWindow] Auto-loaded module:" << it.fileName();
            }
        }
    });

    // Initialise persistent algorithm dialogs (not shown yet, just allocated)
    m_stretchingDlg  = new StretchingDialog(m_workspace, this);
    m_bgeDlg         = new BackgroundExtractionDialog(m_workspace, this);
    m_stackingDlg    = new StackingDialog(m_workspace, this);
    m_registerDlg    = new RegisterDialog(m_workspace, this);
    m_starFindingDlg = new StarFindingDialog(m_workspace, this);
    m_alignDlg       = new AlignDialog(m_workspace, this);
    m_debayerDlg     = new DebayerDialog(m_workspace, this);
    m_calibrationDlg = new CalibrationDialog(m_workspace, this);
    m_pixelMathDlg   = new PixelMathDialog(m_workspace, this);
    m_ppwDlg         = new PreprocessingWizardDialog(m_workspace, this);
    m_platesolveDlg  = new PlatesolveDialog(m_workspace, this);
    m_colorCalibDlg  = new ColorCalibrationDialog(m_workspace, this);
    m_scnrDlg        = new SCNRDialog(m_workspace, this);
    m_channelOpsDlg  = new ChannelOperationsDialog(m_workspace, this);
    m_rangeMaskDlg   = new RangeMaskDialog(m_workspace, this);
    m_frameAlignDlg  = new FrameAlignmentDialog(m_workspace, this);
    m_historyDlg     = new HistoryDialog(this);
    m_workflowDlg    = new WorkflowDialog(m_workspace, this);

    m_historySub = m_workspaceArea->addSubWindow(m_historyDlg, MdiLayer::Informational);
    m_historySub->setWindowTitle("Operation History");
    m_historySub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_historySub->hide();

    m_workflowSub = m_workspaceArea->addSubWindow(m_workflowDlg);
    m_workflowSub->setWindowTitle("Workflow Builder & Runner");
    m_workflowSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_workflowSub->hide();

    connect(m_historyDlg, &HistoryDialog::undoRequested, this, [this]() {
        if (auto* win = m_historyDlg->targetWindow()) {
            if (win->canUndo()) {
                for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                    if (dlg->hasActivePreview()) dlg->clearPreview();
                }
                win->undo();
                m_workspace.registerElement(win->name().toStdString(), win->element());
                for (auto* dlg : findChildren<AlgorithmDialog*>()) dlg->refreshWorkspaceElements();
                updateImageMenuState();
            }
        }
    });
    connect(m_historyDlg, &HistoryDialog::redoRequested, this, [this]() {
        if (auto* win = m_historyDlg->targetWindow()) {
            if (win->canRedo()) {
                for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                    if (dlg->hasActivePreview()) dlg->clearPreview();
                }
                win->redo();
                m_workspace.registerElement(win->name().toStdString(), win->element());
                for (auto* dlg : findChildren<AlgorithmDialog*>()) dlg->refreshWorkspaceElements();
                updateImageMenuState();
            }
        }
    });
    connect(m_historyDlg, &HistoryDialog::jumpToCursorRequested, this, [this](WorkspaceImageWindow* win, size_t targetCursor) {
        if (!win) return;
        for (auto* dlg : findChildren<AlgorithmDialog*>()) {
            if (dlg->hasActivePreview()) dlg->clearPreview();
        }
        if (win->jumpToHistoryCursor(targetCursor)) {
            m_workspace.registerElement(win->name().toStdString(), win->element());
            for (auto* dlg : findChildren<AlgorithmDialog*>()) dlg->refreshWorkspaceElements();
            updateImageMenuState();
        }
    });
    connect(m_historyDlg, &HistoryDialog::createWorkflowRequested, this, [this](const QString& sourceName, const std::vector<OperationRecord>& records) {
        m_workflowDlg->setOperations(sourceName + " Workflow", records);
        onOpenWorkflow();
    });
    connect(m_workflowDlg, &WorkflowDialog::runWorkflowRequested, this, &MainWindow::runInteractiveWorkflow);
    connect(m_workflowDlg, &WorkflowDialog::cancelWorkflowRequested, this, [this]() {
        if (m_workflowRunner && m_workflowRunner->isRunning()) {
            m_workflowRunner->cancel();
        }
    });

    // Install compact PresetBar on all AlgorithmDialogs and PPW
    for (AlgorithmDialog* dlg : std::initializer_list<AlgorithmDialog*>{
             m_stretchingDlg, m_bgeDlg, m_stackingDlg, m_registerDlg,
             m_starFindingDlg, m_alignDlg, m_debayerDlg, m_calibrationDlg,
             m_pixelMathDlg, m_platesolveDlg, m_colorCalibDlg,
             m_scnrDlg, m_channelOpsDlg, m_rangeMaskDlg, m_frameAlignDlg}) {
        if (dlg) dlg->installPresetBar();
    }
    if (m_ppwDlg) {
        auto* ppwBar = new PresetBar(
            "ppw", "PPW",
            [this]() -> std::pair<std::map<std::string, std::string>, QJsonObject> {
                return {{}, m_ppwDlg->serializeControlState()};
            },
            [this](const std::map<std::string, std::string>&, const QJsonObject& state) {
                if (!state.isEmpty()) m_ppwDlg->restoreControlState(state);
            },
            nullptr, m_ppwDlg);
        ppwBar->captureDefaultSnapshot();
        m_ppwPresetBar = ppwBar;
        m_ppwDlg->attachPresetBar(ppwBar);
    }

    // Wire persistent dialog signals
    connect(m_stretchingDlg,  &StretchingDialog::algorithmExecuted,          this, &MainWindow::executeAlgorithmSlot);
    connect(m_bgeDlg,          &BackgroundExtractionDialog::algorithmExecuted, this, &MainWindow::executeAlgorithmSlot);
    connect(m_stackingDlg,     &StackingDialog::algorithmExecuted,            this, &MainWindow::executeAlgorithmSlot);
    connect(m_registerDlg,     &RegisterDialog::algorithmExecuted,            this, &MainWindow::executeAlgorithmSlot);
    connect(m_starFindingDlg,  &StarFindingDialog::algorithmExecuted,         this, &MainWindow::executeAlgorithmSlot);
    connect(m_alignDlg,        &AlignDialog::algorithmExecuted,               this, &MainWindow::executeAlgorithmSlot);
    connect(m_debayerDlg,      &DebayerDialog::algorithmExecuted,             this, &MainWindow::executeAlgorithmSlot);
    connect(m_calibrationDlg,  &CalibrationDialog::algorithmExecuted,        this, &MainWindow::executeAlgorithmSlot);
    connect(m_pixelMathDlg,    &PixelMathDialog::algorithmExecuted,           this, &MainWindow::executeAlgorithmSlot);
    connect(m_platesolveDlg,   &PlatesolveDialog::algorithmExecuted,          this, &MainWindow::executeAlgorithmSlot);
    connect(m_colorCalibDlg,   &ColorCalibrationDialog::algorithmExecuted,   this, &MainWindow::executeAlgorithmSlot);
    connect(m_scnrDlg,         &SCNRDialog::algorithmExecuted,                this, &MainWindow::executeAlgorithmSlot);
    connect(m_channelOpsDlg,   &ChannelOperationsDialog::algorithmExecuted,   this, &MainWindow::executeAlgorithmSlot);
    connect(m_rangeMaskDlg,    &RangeMaskDialog::algorithmExecuted,           this, &MainWindow::executeAlgorithmSlot);
    connect(m_frameAlignDlg,   &FrameAlignmentDialog::algorithmExecuted,      this, &MainWindow::executeAlgorithmSlot);

    // Add them to MDI area and hide them initially
    m_stretchingSub  = m_workspaceArea->addSubWindow(m_stretchingDlg);  m_stretchingSub->hide();
    m_bgeSub         = m_workspaceArea->addSubWindow(m_bgeDlg);         m_bgeSub->hide();
    m_stackingSub    = m_workspaceArea->addSubWindow(m_stackingDlg);    m_stackingSub->hide();
    m_registerSub    = m_workspaceArea->addSubWindow(m_registerDlg);    m_registerSub->hide();
    m_starFindingSub = m_workspaceArea->addSubWindow(m_starFindingDlg); m_starFindingSub->hide();
    m_alignSub       = m_workspaceArea->addSubWindow(m_alignDlg);       m_alignSub->hide();
    m_debayerSub     = m_workspaceArea->addSubWindow(m_debayerDlg);     m_debayerSub->hide();
    m_calibrationSub = m_workspaceArea->addSubWindow(m_calibrationDlg); m_calibrationSub->hide();
    m_pixelMathSub   = m_workspaceArea->addSubWindow(m_pixelMathDlg);   m_pixelMathSub->hide();
    m_ppwSub         = m_workspaceArea->addSubWindow(m_ppwDlg);         m_ppwSub->hide();
    m_platesolveSub  = m_workspaceArea->addSubWindow(m_platesolveDlg);  m_platesolveSub->hide();
    m_colorCalibSub  = m_workspaceArea->addSubWindow(m_colorCalibDlg);  m_colorCalibSub->hide();
    m_scnrSub        = m_workspaceArea->addSubWindow(m_scnrDlg);        m_scnrSub->hide();
    m_channelOpsSub  = m_workspaceArea->addSubWindow(m_channelOpsDlg);  m_channelOpsSub->hide();
    m_rangeMaskSub   = m_workspaceArea->addSubWindow(m_rangeMaskDlg);   m_rangeMaskSub->hide();
    m_frameAlignSub  = m_workspaceArea->addSubWindow(m_frameAlignDlg);  m_frameAlignSub->hide();

    // Disable WA_DeleteOnClose to keep dialog widgets alive on close
    m_stretchingSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_bgeSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_stackingSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_registerSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_starFindingSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_alignSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_debayerSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_calibrationSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_pixelMathSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_ppwSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_platesolveSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_colorCalibSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_scnrSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_channelOpsSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_rangeMaskSub->setAttribute(Qt::WA_DeleteOnClose, false);
    m_frameAlignSub->setAttribute(Qt::WA_DeleteOnClose, false);

    setupToolbars();
}

void MainWindow::createMenus() {
    m_fileMenu = menuBar()->addMenu("&File");

    // Work Folder
    m_setWorkFolderAct = new QAction("Set Work Folder", this);
    connect(m_setWorkFolderAct, &QAction::triggered, this, &MainWindow::onSetWorkFolder);
    m_fileMenu->addAction(m_setWorkFolderAct);

    m_fileMenu->addSeparator();

    // Image Group
    m_openAct = new QAction("&Open Image", this);
    m_openAct->setShortcut(QKeySequence::Open);
    connect(m_openAct, &QAction::triggered, this, &MainWindow::onOpenImage);
    m_fileMenu->addAction(m_openAct);

    m_saveAct = new QAction("&Save Active Image", this);
    m_saveAct->setShortcut(QKeySequence::Save);
    m_saveAct->setToolTip("Save active image in BLastro's native lossless FITS format");
    connect(m_saveAct, &QAction::triggered, this, &MainWindow::onSaveActiveImage);
    m_saveAct->setEnabled(false); // Grayed out by default
    m_fileMenu->addAction(m_saveAct);

    m_exportAct = new QAction("&Export Active Image", this);
    m_exportAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    m_exportAct->setToolTip("Export active image to TIFF, PNG, JPEG, PixInsight XISF, or BMP");
    connect(m_exportAct, &QAction::triggered, this, &MainWindow::onExportActiveImage);
    m_exportAct->setEnabled(false); // Grayed out by default
    m_fileMenu->addAction(m_exportAct);

    m_fileMenu->addSeparator();

    // Batch Group
    m_openBatchAct = new QAction("Open &Batch", this);
    connect(m_openBatchAct, &QAction::triggered, this, &MainWindow::onOpenBatch);
    m_fileMenu->addAction(m_openBatchAct);

    m_addToBatchAct = new QAction("&Add to Batch", this);
    connect(m_addToBatchAct, &QAction::triggered, this, &MainWindow::onAddToBatch);
    m_addToBatchAct->setEnabled(false); // Grayed out by default
    m_fileMenu->addAction(m_addToBatchAct);

    m_saveBatchAct = new QAction("Save Active &Batch", this);
    connect(m_saveBatchAct, &QAction::triggered, this, &MainWindow::onSaveActiveBatch);
    m_saveBatchAct->setEnabled(false); // Grayed out by default
    m_fileMenu->addAction(m_saveBatchAct);

    m_fileMenu->addSeparator();

    // Project Group
    m_openProjectAct = new QAction("Open Project", this);
    connect(m_openProjectAct, &QAction::triggered, this, &MainWindow::onOpenProject);
    m_fileMenu->addAction(m_openProjectAct);

    m_saveProjectAct = new QAction("Save Project", this);
    m_saveProjectAct->setEnabled(false); // Enabled only after opening or saving a project
    connect(m_saveProjectAct, &QAction::triggered, this, &MainWindow::onSaveProject);
    m_fileMenu->addAction(m_saveProjectAct);

    m_saveProjectAsAct = new QAction("Save Project As", this);
    connect(m_saveProjectAsAct, &QAction::triggered, this, &MainWindow::onSaveProjectAs);
    m_fileMenu->addAction(m_saveProjectAsAct);

    m_fileMenu->addSeparator();

    m_loadPluginAct = new QAction("&Load PCL Module", this);
    connect(m_loadPluginAct, &QAction::triggered, this, &MainWindow::onLoadPCLModule);
    m_fileMenu->addAction(m_loadPluginAct);

    m_checkForUpdatesAct = new QAction("&PCL Repo Packages", this);
    connect(m_checkForUpdatesAct, &QAction::triggered, this, &MainWindow::onCheckForUpdates);
    m_fileMenu->addAction(m_checkForUpdatesAct);

    m_fileMenu->addSeparator();

    QAction* preferencesAct = new QAction("&Preferences", this);
    connect(preferencesAct, &QAction::triggered, this, &MainWindow::onOpenPreferences);
    m_fileMenu->addAction(preferencesAct);

    m_exitAct = new QAction("E&xit", this);
    connect(m_exitAct, &QAction::triggered, qApp, &QApplication::closeAllWindows);
    m_fileMenu->addAction(m_exitAct);

    m_imageMenu = menuBar()->addMenu("&Image");
    
    m_undoAct = new QAction("&Undo", this);
    m_undoAct->setShortcut(QKeySequence::Undo);
    connect(m_undoAct, &QAction::triggered, this, &MainWindow::onUndo);
    m_imageMenu->addAction(m_undoAct);

    m_redoAct = new QAction("&Redo", this);
    m_redoAct->setShortcut(QKeySequence::Redo);
    connect(m_redoAct, &QAction::triggered, this, &MainWindow::onRedo);
    m_imageMenu->addAction(m_redoAct);

    m_historyAct = new QAction("&History", this);
    m_historyAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_H));
    connect(m_historyAct, &QAction::triggered, this, &MainWindow::onOpenHistory);
    m_imageMenu->addAction(m_historyAct);

    m_minimizeAllTilesAct = new QAction("Minimize All Images", this);
    connect(m_minimizeAllTilesAct, &QAction::triggered, m_workspaceArea, &WorkspaceArea::minimizeAllImages);

    m_restoreAllTilesAct = new QAction("Restore All Images", this);
    connect(m_restoreAllTilesAct, &QAction::triggered, m_workspaceArea, &WorkspaceArea::restoreAllImages);

    m_cloneAct = new QAction("&Clone", this);
    connect(m_cloneAct, &QAction::triggered, this, &MainWindow::onCloneImage);
    m_imageMenu->addAction(m_cloneAct);

    m_imageMenu->addSeparator();

    m_flipVertAct = new QAction("Flip &Vertical", this);
    connect(m_flipVertAct, &QAction::triggered, this, &MainWindow::onFlipVertical);
    m_imageMenu->addAction(m_flipVertAct);

    m_mirrorHorizAct = new QAction("Mirror &Horizontal", this);
    connect(m_mirrorHorizAct, &QAction::triggered, this, &MainWindow::onMirrorHorizontal);
    m_imageMenu->addAction(m_mirrorHorizAct);

    m_imageMenu->addSeparator();

    m_rotate90CWAct = new QAction("Rotate 90° &CW", this);
    connect(m_rotate90CWAct, &QAction::triggered, this, &MainWindow::onRotate90CW);
    m_imageMenu->addAction(m_rotate90CWAct);

    m_rotate90CCWAct = new QAction("Rotate 90° C&CW", this);
    connect(m_rotate90CCWAct, &QAction::triggered, this, &MainWindow::onRotate90CCW);
    m_imageMenu->addAction(m_rotate90CCWAct);

    m_rotate180Act = new QAction("Rotate &180°", this);
    connect(m_rotate180Act, &QAction::triggered, this, &MainWindow::onRotate180);
    m_imageMenu->addAction(m_rotate180Act);

    m_imageMenu->addSeparator();

    m_cropAct = new QAction("&Crop", this);
    m_cropAct->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
    connect(m_cropAct, &QAction::triggered, this, &MainWindow::onCrop);
    m_imageMenu->addAction(m_cropAct);

    m_imageMenu->addSeparator();

    m_showBgeControlPointsAct = new QAction("Show Control Points", this);
    m_showBgeControlPointsAct->setCheckable(true);
    m_showBgeControlPointsAct->setChecked(false);
    connect(m_showBgeControlPointsAct, &QAction::toggled, this, &MainWindow::onToggleShowBgeControlPoints);
    m_imageMenu->addAction(m_showBgeControlPointsAct);

    m_imageMenu->addSeparator();

    m_maskMenu = m_imageMenu->addMenu("&Mask");

    m_selectMaskAct = new QAction("&Select Mask...", this);
    connect(m_selectMaskAct, &QAction::triggered, this, &MainWindow::onSelectMask);
    m_maskMenu->addAction(m_selectMaskAct);

    m_rangeMaskAct = new QAction("Create &Range Mask...", this);
    connect(m_rangeMaskAct, &QAction::triggered, this, &MainWindow::onOpenRangeMask);
    m_maskMenu->addAction(m_rangeMaskAct);

    m_maskMenu->addSeparator();

    m_showMaskAct = new QAction("Show &Mask", this);
    m_showMaskAct->setCheckable(true);
    m_showMaskAct->setChecked(false);
    m_showMaskAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_M));
    connect(m_showMaskAct, &QAction::toggled, this, &MainWindow::onToggleShowMask);
    m_maskMenu->addAction(m_showMaskAct);

    m_invertMaskAct = new QAction("&Invert Mask", this);
    m_invertMaskAct->setCheckable(true);
    m_invertMaskAct->setChecked(false);
    m_invertMaskAct->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_I));
    connect(m_invertMaskAct, &QAction::toggled, this, &MainWindow::onToggleInvertMask);
    m_maskMenu->addAction(m_invertMaskAct);

    m_enableMaskAct = new QAction("&Enable Mask", this);
    m_enableMaskAct->setCheckable(true);
    m_enableMaskAct->setChecked(false);
    connect(m_enableMaskAct, &QAction::toggled, this, &MainWindow::onToggleEnableMask);
    m_maskMenu->addAction(m_enableMaskAct);

    m_maskMenu->addSeparator();

    m_removeMaskAct = new QAction("&Remove Mask", this);
    connect(m_removeMaskAct, &QAction::triggered, this, &MainWindow::onRemoveMask);
    m_maskMenu->addAction(m_removeMaskAct);

    // Disable all by default
    m_undoAct->setEnabled(false);
    m_redoAct->setEnabled(false);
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

    m_preprocMenu = menuBar()->addMenu("P&reprocessing");

    m_calibrationAct = new QAction("&Calibration", this);
    connect(m_calibrationAct, &QAction::triggered, this, &MainWindow::onOpenCalibration);
    m_preprocMenu->addAction(m_calibrationAct);

    m_debayerAct = new QAction("&Debayering", this);
    connect(m_debayerAct, &QAction::triggered, this, &MainWindow::onOpenDebayer);
    m_preprocMenu->addAction(m_debayerAct);

    m_starFindingAct = new QAction("Star &Finding", this);
    connect(m_starFindingAct, &QAction::triggered, this, &MainWindow::onOpenStarFinding);
    m_preprocMenu->addAction(m_starFindingAct);

    m_registerAct = new QAction("Star &Registration", this);
    connect(m_registerAct, &QAction::triggered, this, &MainWindow::onOpenRegister);
    m_preprocMenu->addAction(m_registerAct);

    m_backgroundAct = new QAction("&Background Extraction", this);
    connect(m_backgroundAct, &QAction::triggered, this, &MainWindow::onOpenBackgroundExtraction);
    m_preprocMenu->addAction(m_backgroundAct);

    m_alignAct = new QAction("&Alignment", this);
    connect(m_alignAct, &QAction::triggered, this, &MainWindow::onOpenAlign);
    m_preprocMenu->addAction(m_alignAct);

    m_stackingAct = new QAction("&Stacking", this);
    connect(m_stackingAct, &QAction::triggered, this, &MainWindow::onOpenStacking);
    m_preprocMenu->addAction(m_stackingAct);

    m_postprocMenu = menuBar()->addMenu("P&ostprocessing");

    m_postprocMenu->addAction(m_backgroundAct);

    m_platesolveAct = new QAction("&Platesolving", this);
    connect(m_platesolveAct, &QAction::triggered, this, &MainWindow::onOpenPlatesolve);
    m_postprocMenu->addAction(m_platesolveAct);

    m_colorCalibAct = new QAction("&Color Calibration", this);
    connect(m_colorCalibAct, &QAction::triggered, this, &MainWindow::onOpenColorCalibration);
    m_postprocMenu->addAction(m_colorCalibAct);

    m_scnrAct = new QAction("Chromatic &Noise Reduction", this);
    connect(m_scnrAct, &QAction::triggered, this, &MainWindow::onOpenSCNR);
    m_postprocMenu->addAction(m_scnrAct);

    m_channelOpsAct = new QAction("Channel S&plit && Combine", this);
    connect(m_channelOpsAct, &QAction::triggered, this, &MainWindow::onOpenChannelOperations);
    m_postprocMenu->addAction(m_channelOpsAct);

    m_frameAlignAct = new QAction("&Frame Alignment", this);
    connect(m_frameAlignAct, &QAction::triggered, this, &MainWindow::onOpenFrameAlignment);
    m_postprocMenu->addAction(m_frameAlignAct);

    m_postprocMenu->addAction(m_rangeMaskAct);

    m_stretchAct = new QAction("&Stretching", this);
    connect(m_stretchAct, &QAction::triggered, this, &MainWindow::onOpenGhs);
    m_postprocMenu->addAction(m_stretchAct);

    m_pixelMathAct = new QAction("&Pixel Math", this);
    connect(m_pixelMathAct, &QAction::triggered, this, &MainWindow::onOpenPixelMath);
    m_postprocMenu->addAction(m_pixelMathAct);

    // Automation Menu
    QMenu* automationMenu = menuBar()->addMenu("&Automation");
    QAction* wbppAct = new QAction("&Preprocessing Wizard", this);
    connect(wbppAct, &QAction::triggered, this, &MainWindow::onOpenPpw);
    automationMenu->addAction(wbppAct);

    automationMenu->addSeparator();

    QAction* wfBuilderAct = new QAction("&Workflow Builder && Runner", this);
    connect(wfBuilderAct, &QAction::triggered, this, &MainWindow::onOpenWorkflow);
    automationMenu->addAction(wfBuilderAct);

    QAction* runWfFileAct = new QAction("&Run Workflow from File", this);
    connect(runWfFileAct, &QAction::triggered, this, &MainWindow::onRunWorkflowFromFile);
    automationMenu->addAction(runWfFileAct);

    // Window Menu
    m_presetsMenu = menuBar()->addMenu("&Presets");
    QAction* importPresetsAct = m_presetsMenu->addAction("&Import Presets");
    connect(importPresetsAct, &QAction::triggered, this, [this]() {
        QString path = QFileDialog::getOpenFileName(this, "Import Presets", QString(),
                                                    "BLastro Presets (*.blpresets.json *.json);;All Files (*)");
        if (path.isEmpty()) return;
        int n = PresetRegistry::instance().importPresetsFromFile(path, PresetScope::Global, true);
        if (n < 0) {
            QMessageBox::warning(this, "Import Presets", "Failed to read or parse preset file.");
        } else {
            showStatusMessage(QString("Imported %1 preset(s).").arg(n), 5000);
        }
    });
    QAction* exportPresetsAct = m_presetsMenu->addAction("&Export Presets");
    connect(exportPresetsAct, &QAction::triggered, this, [this]() {
        QString path = QFileDialog::getSaveFileName(this, "Export Presets", "blastro_presets.blpresets.json",
                                                    "BLastro Presets (*.blpresets.json *.json);;All Files (*)");
        if (path.isEmpty()) return;
        if (PresetRegistry::instance().exportPresetsToFile(path)) {
            showStatusMessage("Presets exported successfully.", 5000);
        } else {
            QMessageBox::warning(this, "Export Presets", "Failed to write preset file.");
        }
    });
    m_presetsMenu->addSeparator();
    QAction* managePresetsAct = m_presetsMenu->addAction("&Manage Presets");
    connect(managePresetsAct, &QAction::triggered, this, [this]() {
        PresetManagerDialog dlg(this);
        dlg.exec();
    });

    m_windowMenu = menuBar()->addMenu("&Window");
    connect(m_windowMenu, &QMenu::aboutToShow, this, &MainWindow::updateWindowMenu);

    // Help Menu
    QMenu* helpMenu = menuBar()->addMenu("&Help");
    QAction* aboutAct = helpMenu->addAction("&About BLastro");
    connect(aboutAct, &QAction::triggered, this, [this]() {
        QMessageBox::about(this, "About BLastro",
            QString("<h3>BLastro v%1</h3>"
            "<p>Astronomical Image Processing Software</p>"
            "<p>Copyright &copy; 2026 Benjamin Land</p>"
            "<p>Built with C++17, Qt6, cfitsio, and OpenMP.</p>"
            "<p>Licensed under GNU General Public License v3.0.</p>"
            "<hr/>"
            "<p><b>FOSS Dataset Acknowledgments:</b><br/>"
            "BLastro's local astrometry catalogs, Gaia DR3 XP spectrophotometric catalogs, "
            "and SPCC sensor/filter/white-reference curves use open-source datasets produced "
            "and maintained by the <b>Siril team</b> "
            "(<a href='https://siril.org'>siril.org</a>, GPLv3): "
            "<code>free-astro/siril-spcc-database</code> and the Siril Gaia DR3 HEALPix catalogs "
            "(derived from ESA Gaia DR3 open data).</p>").arg(QCoreApplication::applicationVersion()));
    });
}


void MainWindow::onOpenPixelMath() {
    m_pixelMathDlg->refreshWorkspaceElements();
    m_pixelMathDlg->show();
    m_pixelMathSub->show();
    m_pixelMathSub->raise();
    m_workspaceArea->setActiveSubWindow(m_pixelMathSub);
}

void MainWindow::onOpenStacking() {
    m_stackingDlg->refreshWorkspaceElements();
    m_stackingDlg->show();
    m_stackingSub->show();
    m_stackingSub->raise();
    m_workspaceArea->setActiveSubWindow(m_stackingSub);
}

void MainWindow::onOpenCalibration() {
    m_calibrationDlg->refreshWorkspaceElements();
    m_calibrationDlg->show();
    m_calibrationSub->show();
    m_calibrationSub->raise();
    m_workspaceArea->setActiveSubWindow(m_calibrationSub);
}

void MainWindow::onOpenPlatesolve() {
    m_platesolveDlg->refreshWorkspaceElements();
    m_platesolveDlg->show();
    m_platesolveSub->show();
    m_platesolveSub->raise();
    m_workspaceArea->setActiveSubWindow(m_platesolveSub);
}

void MainWindow::onOpenDebayer() {
    m_debayerDlg->refreshWorkspaceElements();
    m_debayerDlg->show();
    m_debayerSub->show();
    m_debayerSub->raise();
    m_workspaceArea->setActiveSubWindow(m_debayerSub);
}

void MainWindow::onOpenStarFinding() {
    m_starFindingDlg->refreshWorkspaceElements();
    m_starFindingDlg->show();
    m_starFindingSub->show();
    m_starFindingSub->raise();
    m_workspaceArea->setActiveSubWindow(m_starFindingSub);
}

void MainWindow::onOpenRegister() {
    m_registerDlg->refreshWorkspaceElements();
    m_registerDlg->show();
    m_registerSub->show();
    m_registerSub->raise();
    m_workspaceArea->setActiveSubWindow(m_registerSub);
}

void MainWindow::onOpenAlign() {
    m_alignDlg->refreshWorkspaceElements();
    m_alignDlg->show();
    m_alignSub->show();
    m_alignSub->raise();
    m_workspaceArea->setActiveSubWindow(m_alignSub);
}

void MainWindow::onOpenBackgroundExtraction() {
    m_bgeDlg->refreshWorkspaceElements();
    m_bgeDlg->show();
    m_bgeSub->show();
    m_bgeSub->raise();
    m_workspaceArea->setActiveSubWindow(m_bgeSub);
}

void MainWindow::onOpenColorCalibration() {
    m_colorCalibDlg->refreshWorkspaceElements();
    m_colorCalibDlg->show();
    m_colorCalibSub->show();
    m_colorCalibSub->raise();
    m_workspaceArea->setActiveSubWindow(m_colorCalibSub);
}

void MainWindow::onOpenSCNR() {
    m_scnrDlg->refreshWorkspaceElements();
    m_scnrDlg->show();
    m_scnrSub->show();
    m_scnrSub->raise();
    m_workspaceArea->setActiveSubWindow(m_scnrSub);
}

void MainWindow::onOpenChannelOperations() {
    m_channelOpsDlg->refreshWorkspaceElements();
    m_channelOpsDlg->show();
    m_channelOpsSub->show();
    m_channelOpsSub->raise();
    m_workspaceArea->setActiveSubWindow(m_channelOpsSub);
}

void MainWindow::onOpenRangeMask() {
    m_rangeMaskDlg->refreshWorkspaceElements();
    m_rangeMaskDlg->show();
    m_rangeMaskSub->show();
    m_rangeMaskSub->raise();
    m_workspaceArea->setActiveSubWindow(m_rangeMaskSub);
}

void MainWindow::onOpenFrameAlignment() {
    m_frameAlignDlg->refreshWorkspaceElements();
    m_frameAlignDlg->show();
    m_frameAlignSub->show();
    m_frameAlignSub->raise();
    m_workspaceArea->setActiveSubWindow(m_frameAlignSub);
}

void MainWindow::onOpenPpw() {
    m_ppwDlg->show();
    m_ppwSub->show();
    m_ppwSub->raise();
    m_workspaceArea->setActiveSubWindow(m_ppwSub);
}

void MainWindow::onOpenGhs() {
    m_stretchingDlg->show();
    m_stretchingSub->show();
    m_stretchingSub->raise();
    m_workspaceArea->setActiveSubWindow(m_stretchingSub);
}


void MainWindow::closeEvent(QCloseEvent* event) {
    if (m_algorithmRunning) {
        QMessageBox::warning(this, "Algorithm Running",
                             "An algorithm is currently running in the background.\n"
                             "Please wait for it to complete before closing the application.");
        event->ignore();
        return;
    }

    // Check for active workspace items if not running in CLI automation/exit mode
    const QStringList args = QCoreApplication::arguments();
    bool isCliMode = m_exitAfterLoad ||
                     args.contains("--run-pcl") ||
                     args.contains("--run-algo") ||
                     args.contains("--run-workflow") ||
                     args.contains("--test-register") ||
                     args.contains("--exit") ||
                     args.contains("-e");
                     
    if (!isCliMode) {
        bool hasActiveItems = false;
        for (auto* subWindow : m_workspaceArea->subWindowList()) {
            if (subWindow && subWindow->widget()) {
                if (qobject_cast<WorkspaceImageWindow*>(subWindow->widget()) ||
                    qobject_cast<BatchImageWidget*>(subWindow->widget())) {
                    hasActiveItems = true;
                    break;
                }
            }
        }
        
        if (hasActiveItems) {
            auto result = QMessageBox::question(this, "Unsaved Modifications",
                                                 "There are active images in the workspace. Any unsaved modifications will be lost.\n"
                                                 "Are you sure you want to exit?",
                                                 QMessageBox::Yes | QMessageBox::No,
                                                 QMessageBox::No);
            if (result == QMessageBox::No) {
                event->ignore();
                return;
            }
        }
    }

    // Save session (dialog settings + tool window positions, no image data)
    if (m_toolbarManager) {
        m_toolbarManager->save();
    }
    ProjectUISerializer::saveSession(defaultSessionPath(),
                                   m_workspaceArea,
                                   buildDialogSet(),
                                   this);

    // Destroy persistent PCL subwindows BEFORE unloading PCL shared libraries
    // so Qt widgets and callbacks tied to loaded modules are torn down safely.
    {
        auto openPcl = m_openPCLInterfaces;
        m_openPCLInterfaces.clear();
        for (auto& kv : openPcl) {
            if (QMdiSubWindow* subWin = kv.second) {
                m_workspaceArea->removeSubWindow(subWin);
                delete subWin;
            }
        }
    }

    m_pclBridge.reset(); // Cleanly unload PCL modules after their widgets are destroyed
    // Intermediates and stage caches in the configured process directory are persisted
    // for reuse across runs and are only cleaned when explicitly requested.
    QMainWindow::closeEvent(event);
    QApplication::quit(); // Explicitly terminate the process
}


void MainWindow::onSubWindowActivated(QMdiSubWindow* window) {
    // Global preview management: turn off previews if another window is activated
    for (auto* sub : m_workspaceArea->subWindowList()) {
        if (auto* dlg = qobject_cast<AlgorithmDialog*>(sub->widget())) {
            if (dlg->hasActivePreview()) {
                if (window != sub && window != dlg->getTargetWindow() && !dlg->isAssociatedSubWindow(window)) {
                    dlg->clearPreview();
                }
            }
        }
    }

    // Disconnect previous image view mouse tracking if any
    if (m_connectedImageView) {
        disconnect(m_connectedImageView, &ImageView::mousePosChanged, this, &MainWindow::updateStatusReadout);
        disconnect(m_connectedImageView, &ImageView::bgeControlPointsVisibilityChanged, this, &MainWindow::updateImageMenuState);
        m_connectedImageView = nullptr;
    }
    if (m_connectedImageWindow) {
        disconnect(m_connectedImageWindow, &WorkspaceImageWindow::undoRedoStateChanged, this, &MainWindow::updateImageMenuState);
        m_connectedImageWindow = nullptr;
    }

    bool hasActiveImage = false;
    bool hasActiveBatch = false;

    if (!window) {
        if (m_statusReadout) {
            m_statusReadout->clear();
        }
        if (m_targetLabel) {
            m_targetLabel->setText("Target: [None]");
        }
    } else {
        // Get the widget inside the subwindow
        QWidget* widget = window->widget();
        if (auto* wsWindow = qobject_cast<WorkspaceImageWindow*>(widget)) {
            m_connectedImageWindow = wsWindow;
            connect(wsWindow, &WorkspaceImageWindow::undoRedoStateChanged, this, &MainWindow::updateImageMenuState);
            if (m_historyDlg) {
                WorkspaceElement e = wsWindow->element();
                if (std::holds_alternative<GrayscaleImagePtr>(e) || std::holds_alternative<RGBImagePtr>(e)) {
                    m_historyDlg->setTargetWindow(wsWindow);
                }
            }

            m_connectedImageView = wsWindow->imageView();
            if (m_connectedImageView) {
                connect(m_connectedImageView, &ImageView::mousePosChanged, this, &MainWindow::updateStatusReadout);
                connect(m_connectedImageView, &ImageView::bgeControlPointsVisibilityChanged, this, &MainWindow::updateImageMenuState);
            }

            if (m_targetLabel) {
                m_targetLabel->setText(QString("Target: %1").arg(wsWindow->name()));
            }
            
            WorkspaceElement elem = wsWindow->element();
            if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
                hasActiveImage = true;
            } else if (std::holds_alternative<ImageBatchPtr>(elem)) {
                hasActiveImage = true;
                hasActiveBatch = true;
            }

            // Refresh dialogs to update their target selection to the newly active image window
            for (auto* dlg : findChildren<AlgorithmDialog*>()) {
                dlg->refreshWorkspaceElements();
            }
        }
        // Note: when a non-image subwindow (dialog, log) gains focus,
        // we intentionally preserve the target label so users can see which
        // image they are targeting while using tool dialogs.
    }
    
    // update save menu enable, etc.
    m_saveAct->setEnabled(hasActiveImage && !hasActiveBatch);
    m_exportAct->setEnabled(hasActiveImage && !hasActiveBatch);
    m_addToBatchAct->setEnabled(hasActiveImage && !hasActiveBatch);
    m_saveBatchAct->setEnabled(hasActiveBatch);

    updateImageMenuState();
}

void MainWindow::updateStatusReadout(int x, int y, bool isRGB, const std::vector<float>& values) {
    if (!m_statusReadout) return;

    if (x < 0 || y < 0 || values.empty()) {
        m_statusReadout->clear();
        return;
    }

    QString text = QString("X: %1, Y: %2 | ").arg(x).arg(y);
    if (isRGB) {
        if (values.size() >= 3) {
            text += QString("R: %1, G: %2, B: %3")
                        .arg(values[0], 0, 'f', 4)
                        .arg(values[1], 0, 'f', 4)
                        .arg(values[2], 0, 'f', 4);
        }
    } else {
        text += QString("K: %1").arg(values[0], 0, 'f', 4);
    }
    if (m_connectedImageView && m_connectedImageView->hasMaskOverlay()) {
        auto maskImg = m_connectedImageView->maskOverlayImage();
        if (maskImg && maskImg->buffer() && x >= 0 && y >= 0 &&
            x < maskImg->width() && y < maskImg->height()) {
            const float rawM = maskImg->buffer()->data()[static_cast<size_t>(y) * maskImg->width() + x];
            const float effM = MaskUtils::effectiveWeight(rawM, m_connectedImageView->isMaskInverted());
            text += QString(" | Mask: %1").arg(effM, 0, 'f', 3);
        }
    }
    m_statusReadout->setText(text);
}


void MainWindow::updateWindowMenu() {
    m_windowMenu->clear();

    // 1. Process Console
    LogWindow* logWin = LogWindow::instance();
    QAction* consoleAct = new QAction("Process Console", this);
    if (logWin) {
        connect(consoleAct, &QAction::triggered, this, [logWin]() {
            if (auto* sub = qobject_cast<QMdiSubWindow*>(logWin->parentWidget())) {
                logWin->show();
                sub->show();
                sub->setFocus();
            }
        });
    } else {
        connect(consoleAct, &QAction::triggered, this, &MainWindow::restoreProcessConsole);
    }
    m_windowMenu->addAction(consoleAct);

    // 2. Preferences
    QAction* prefAct = new QAction("Preferences", this);
    connect(prefAct, &QAction::triggered, this, &MainWindow::onOpenPreferences);
    m_windowMenu->addAction(prefAct);

    m_windowMenu->addSeparator();

    // 3. Cascade/Tile Layouts
    QAction* cascadeAct = new QAction("Cascade", this);
    connect(cascadeAct, &QAction::triggered, m_workspaceArea, &QMdiArea::cascadeSubWindows);
    m_windowMenu->addAction(cascadeAct);

    QAction* tileAct = new QAction("Tile", this);
    connect(tileAct, &QAction::triggered, m_workspaceArea, &QMdiArea::tileSubWindows);
    m_windowMenu->addAction(tileAct);

    // 3b. Image Tiles submenu
    QMenu* tilesMenu = m_windowMenu->addMenu("Image Tiles");
    tilesMenu->addAction(m_minimizeAllTilesAct);
    tilesMenu->addAction(m_restoreAllTilesAct);
    tilesMenu->addSeparator();
    QMenu* arrangeTilesMenu = tilesMenu->addMenu("Arrange Tiles");
    connect(arrangeTilesMenu->addAction("By Hierarchy (Lineage)"), &QAction::triggered, m_workspaceArea, [this]() {
        m_workspaceArea->arrangeMinimizedTiles(TileArrangeMode::ByHierarchy);
    });
    connect(arrangeTilesMenu->addAction("By Name"), &QAction::triggered, m_workspaceArea, [this]() {
        m_workspaceArea->arrangeMinimizedTiles(TileArrangeMode::ByName);
    });
    connect(arrangeTilesMenu->addAction("By Type"), &QAction::triggered, m_workspaceArea, [this]() {
        m_workspaceArea->arrangeMinimizedTiles(TileArrangeMode::ByType);
    });
    connect(arrangeTilesMenu->addAction("By Creation Order"), &QAction::triggered, m_workspaceArea, [this]() {
        m_workspaceArea->arrangeMinimizedTiles(TileArrangeMode::ByOrder);
    });
    arrangeTilesMenu->addSeparator();
    connect(arrangeTilesMenu->addAction("Snap All to Grid"), &QAction::triggered, m_workspaceArea, [this]() {
        m_workspaceArea->arrangeMinimizedTiles(TileArrangeMode::SnapToGrid);
    });
    tilesMenu->addSeparator();
    QAction* snapTilesAct = tilesMenu->addAction("Snap Borders && Align");
    snapTilesAct->setCheckable(true);
    snapTilesAct->setChecked(m_workspaceArea->snapTilesEnabled());
    connect(snapTilesAct, &QAction::toggled, m_workspaceArea, &WorkspaceArea::setSnapTilesEnabled);

    // 3c. Toolbars submenu
    if (m_toolbarManager) {
        QMenu* toolbarsMenu = m_windowMenu->addMenu("Toolbars");
        m_toolbarManager->populateToolbarsMenu(toolbarsMenu);
    }

    // Categorize tool/dialog subwindows and workspace image/batch elements
    QList<QMdiSubWindow*> processes;

    for (auto* subWindow : m_workspaceArea->subWindowList()) {
        if (!subWindow || !subWindow->widget() || !subWindow->isVisible()) continue;
        
        // Skip LogWindow itself as it is handled first
        if (qobject_cast<LogWindow*>(subWindow->widget())) continue;

        if (!qobject_cast<WorkspaceImageWindow*>(subWindow->widget()) &&
            !qobject_cast<BatchImageWidget*>(subWindow->widget())) {
            processes.append(subWindow);
        }
    }

    // Add separator between builtins (Process Console) and algorithms if algorithms exist
    if (!processes.isEmpty()) {
        m_windowMenu->addSeparator();
        for (auto* sub : processes) {
            QAction* act = new QAction(sub->windowTitle(), this);
            connect(act, &QAction::triggered, this, [sub]() {
                sub->show();
                sub->setFocus();
            });
            m_windowMenu->addAction(act);
        }
    }

    // Add separator before images if registered workspace elements exist
    std::vector<std::string> allElementNames = m_workspace.elementNames();
    if (!allElementNames.empty()) {
        m_windowMenu->addSeparator();
        for (const auto& nameStd : allElementNames) {
            QString qName = QString::fromStdString(nameStd);
            QAction* act = new QAction(qName, this);
            act->setCheckable(true);
            act->setChecked(m_workspaceArea->isElementViewVisible(qName));
            connect(act, &QAction::triggered, this, [this, qName]() {
                m_workspaceArea->showElementView(qName);
            });
            m_windowMenu->addAction(act);
        }
    }
}

void MainWindow::restoreProcessConsole() {
    LogWindow* logWindow = new LogWindow(this);
    QMdiSubWindow* logSub = m_workspaceArea->addSubWindow(logWindow, MdiLayer::Informational);
    logSub->setWindowTitle("Process Console");
    logSub->resize(600, 200);
    logSub->show();
    logSub->move(0, 500);
}

void MainWindow::onRenameElement(const QString& oldName, const QString& newName) {
    std::string stdOld = oldName.toStdString();
    std::string stdNew = newName.toStdString();
    
    if (m_workspace.contains(stdNew)) {
        QMessageBox::warning(this, "Rename Error",
                             QString("The name '%1' is already in use in the workspace.").arg(newName));
        return;
    }
    
    if (m_workspace.renameElement(stdOld, stdNew)) {
        showStatusMessage(QString("Renamed '%1' to '%2'").arg(oldName, newName), 3000);
    } else {
        QMessageBox::warning(this, "Rename Error", "Failed to rename workspace element.");
    }
}

void MainWindow::showStatusMessage(const QString& message, int timeout) {
    if (!m_statusLabel) return;
    m_statusLabel->setText(message);
    if (timeout > 0) {
        QTimer::singleShot(timeout, this, [this]() {
            if (m_statusLabel && m_statusLabel->text() != "Ready" && !m_algorithmRunning) {
                m_statusLabel->setText("Ready");
            }
        });
    }
}

void MainWindow::onOpenPreferences() {
    // Check if already open
    for (auto* subWindow : m_workspaceArea->subWindowList()) {
        if (subWindow && subWindow->widget()) {
            if (qobject_cast<PreferencesWindow*>(subWindow->widget())) {
                subWindow->show();
                subWindow->setFocus();
                return;
            }
        }
    }

    PreferencesWindow* dlg = new PreferencesWindow(this);
    connect(dlg, &PreferencesWindow::preferencesSaved, this, &MainWindow::refreshRcAstroTools);
    connect(dlg, &PreferencesWindow::preferencesSaved, this, [this]() {
        if (!m_workspaceArea) return;
        for (QMdiSubWindow* sub : m_workspaceArea->subWindowList()) {
            if (auto* imgWin = qobject_cast<WorkspaceImageWindow*>(sub->widget())) {
                if (auto* view = imgWin->imageView()) {
                    view->viewport()->update();
                }
            }
        }
    });
    connect(dlg, &PreferencesWindow::pclPluginsCleared, this, &MainWindow::clearLoadedPclPlugins);
    QMdiSubWindow* sub = m_workspaceArea->addSubWindow(dlg, MdiLayer::Informational);
    sub->setAttribute(Qt::WA_DeleteOnClose);
    sub->show();
}


UIDialogSet MainWindow::buildDialogSet() const {
    UIDialogSet ds;
    ds.stretching  = m_stretchingDlg;
    ds.bge         = m_bgeDlg;
    ds.stacking    = m_stackingDlg;
    ds.registerDlg = m_registerDlg;
    ds.starFinding = m_starFindingDlg;
    ds.align       = m_alignDlg;
    ds.debayer     = m_debayerDlg;
    ds.calibration = m_calibrationDlg;
    ds.pixelMath   = m_pixelMathDlg;
    ds.ppw         = m_ppwDlg;
    ds.platesolve  = m_platesolveDlg;
    ds.colorCalib  = m_colorCalibDlg;
    ds.scnr        = m_scnrDlg;
    ds.channelOps  = m_channelOpsDlg;
    ds.rangeMask   = m_rangeMaskDlg;
    ds.frameAlign  = m_frameAlignDlg;
    ds.logWindow   = LogWindow::instance();
    return ds;
}

QString MainWindow::defaultSessionPath() {
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) configDir = QDir::homePath() + "/.config/BLastro";
    return QDir(configDir).filePath("last_session.json");
}

void MainWindow::onOpenHistory() {
    if (!m_historyDlg || !m_historySub) return;
    if (m_connectedImageWindow) {
        m_historyDlg->setTargetWindow(m_connectedImageWindow);
    } else {
        m_historyDlg->refresh();
    }
    m_historyDlg->show();
    m_historySub->show();
    m_historySub->raise();
    m_workspaceArea->setActiveSubWindow(m_historySub);
}

void MainWindow::onOpenWorkflow() {
    if (!m_workflowDlg || !m_workflowSub) return;
    m_workflowDlg->refreshWorkspaceElements();
    m_workflowDlg->show();
    m_workflowSub->show();
    m_workflowSub->raise();
    m_workspaceArea->setActiveSubWindow(m_workflowSub);
}

void MainWindow::onRunWorkflowFromFile() {
    QString path = QFileDialog::getOpenFileName(this, "Run Workflow JSON", QString(),
                                                "BLastro Workflows (*.blworkflow.json *.json);;All Files (*)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, "Run Workflow", "Cannot open workflow file: " + path);
        return;
    }
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        QMessageBox::warning(this, "Run Workflow", "Invalid workflow JSON: " + err.errorString());
        return;
    }
    runInteractiveWorkflow(doc.object());
}

void MainWindow::runInteractiveWorkflow(const QJsonObject& workflowSpec) {
    if (m_algorithmRunning || m_workflowRunning) {
        QMessageBox::warning(this, "Run Workflow", "Another algorithm or workflow is currently running.");
        return;
    }

    if (!m_workflowRunner) {
        m_workflowRunner = new WorkflowRunner(this, this);
    }
    disconnect(m_workflowRunner, &WorkflowRunner::finished, this, nullptr);
    disconnect(m_workflowRunner, &WorkflowRunner::stepProgress, this, nullptr);

    m_workflowRunning = true;
    if (m_workflowDlg) {
        m_workflowDlg->setRunningState(true, "Running workflow...");
    }

    connect(m_workflowRunner, &WorkflowRunner::stepProgress, this, [this](int done, int remaining, const QString& desc) {
        QString msg = QString("Running workflow: %1 (completed %2, %3 remaining)").arg(desc).arg(done).arg(remaining);
        showStatusMessage(msg);
        if (m_workflowDlg) {
            m_workflowDlg->setRunningState(true, msg);
        }
    });

    connect(m_workflowRunner, &WorkflowRunner::finished, this, [this](bool success, const QString& message) {
        m_workflowRunning = false;
        if (m_workflowDlg) {
            m_workflowDlg->setRunningState(false, success ? "Completed" : "Failed / Cancelled");
            m_workflowDlg->refreshWorkspaceElements();
        }
        if (m_historyDlg) {
            m_historyDlg->refresh();
        }
        updateImageMenuState();
        showStatusMessage(message, 6000);
        if (!success && !message.contains("cancelled", Qt::CaseInsensitive)) {
            QMessageBox::warning(this, "Workflow Error", message);
        }
    });

    m_workflowRunner->startFromJson(workflowSpec);
}

void MainWindow::setupToolbars() {
    m_toolbarManager = new ToolbarManager(this, this);
    m_toolbarManager->setCallbacks(
        [this](const QString& actionId) -> QAction* {
            return lookupToolbarAction(actionId);
        },
        [this](const QString& kind, const QString& targetId, const QString& presetName,
               const QString& presetScope, bool resetToDefault) -> bool {
            return openToolWithPreset(kind, targetId, presetName, presetScope, resetToDefault);
        },
        [this]() -> QList<ToolbarCatalogEntry> {
            return buildToolbarCatalog();
        });

    PresetBar::setToolbarPinHandler(
        [this]() {
            return m_toolbarManager ? m_toolbarManager->toolbarIdAndNames()
                                    : QList<QPair<QString, QString>>{};
        },
        [this](const QString& targetType, const QString& targetId,
               const QString& presetName, const QString& toolbarId) {
            if (m_toolbarManager) {
                m_toolbarManager->pinPresetToToolbar(targetType, targetId, presetName, toolbarId);
            }
        });

    m_toolbarManager->load();
}

QAction* MainWindow::lookupToolbarAction(const QString& actionId) const {
    if (actionId == "file.open_image")          return m_openAct;
    if (actionId == "file.open_batch")          return m_openBatchAct;
    if (actionId == "file.save_image")          return m_saveAct;
    if (actionId == "file.export_image")        return m_exportAct;
    if (actionId == "file.open_project")        return m_openProjectAct;
    if (actionId == "file.save_project")        return m_saveProjectAct;
    if (actionId == "file.save_project_as")     return m_saveProjectAsAct;
    if (actionId == "image.undo")               return m_undoAct;
    if (actionId == "image.redo")               return m_redoAct;
    if (actionId == "image.history")            return m_historyAct;
    if (actionId == "image.clone")              return m_cloneAct;
    if (actionId == "image.crop")               return m_cropAct;
    if (actionId == "image.flip_vertical")      return m_flipVertAct;
    if (actionId == "image.mirror_horizontal")  return m_mirrorHorizAct;
    if (actionId == "image.rotate_90_cw")       return m_rotate90CWAct;
    if (actionId == "image.rotate_90_ccw")      return m_rotate90CCWAct;
    if (actionId == "image.rotate_180")         return m_rotate180Act;
    if (actionId == "image.show_mask")          return m_showMaskAct;
    if (actionId == "image.invert_mask")        return m_invertMaskAct;
    if (actionId == "image.enable_mask")        return m_enableMaskAct;
    if (actionId == "image.select_mask")        return m_selectMaskAct;
    if (actionId == "image.remove_mask")        return m_removeMaskAct;
    if (actionId == "workspace.minimize_all")   return m_minimizeAllTilesAct;
    if (actionId == "workspace.restore_all")    return m_restoreAllTilesAct;
    return nullptr;
}

QList<ToolbarCatalogEntry> MainWindow::buildToolbarCatalog() const {
    QList<ToolbarCatalogEntry> list;
    auto add = [&](const QString& kind, const QString& id, const QString& label, const QString& cat) {
        list.append({kind, id, label, cat, ToolbarIconHelper::defaultIconIdForTarget(id)});
    };

    // File & Image actions
    add("action", "file.open_image",      "Open Image",          "File & Image");
    add("action", "file.open_batch",      "Open Batch",          "File & Image");
    add("action", "file.save_image",      "Save Active Image",   "File & Image");
    add("action", "file.export_image",    "Export Active Image", "File & Image");
    add("action", "file.open_project",    "Open Project",        "File & Image");
    add("action", "file.save_project",    "Save Project",        "File & Image");
    add("action", "image.undo",           "Undo",                "File & Image");
    add("action", "image.redo",           "Redo",                "File & Image");
    add("action", "image.history",        "Operation History",   "File & Image");
    add("action", "image.clone",          "Clone Image",         "File & Image");
    add("action", "image.crop",           "Crop",                "File & Image");
    add("action", "image.show_mask",      "Toggle Show Mask",    "File & Image");
    add("action", "image.invert_mask",    "Toggle Invert Mask",  "File & Image");
    add("action", "image.enable_mask",    "Toggle Enable Mask",  "File & Image");
    add("action", "image.select_mask",    "Select Mask",         "File & Image");

    // Workspace / Tile actions
    add("action", "workspace.minimize_all", "Minimize All Images", "Workspace");
    add("action", "workspace.restore_all",  "Restore All Images",  "Workspace");

    // Preprocessing
    add("ppw",       "PPW",         "Preprocessing Wizard", "Preprocessing");
    add("algorithm", "Calibration", "Calibration",          "Preprocessing");
    add("algorithm", "Debayer",     "Debayering",           "Preprocessing");
    add("algorithm", "StarFinding", "Star Finding",         "Preprocessing");
    add("algorithm", "Register",    "Star Registration",    "Preprocessing");
    add("algorithm", "Align",       "Alignment",            "Preprocessing");
    add("algorithm", "Stacking",    "Stacking",             "Preprocessing");

    // Postprocessing
    add("algorithm", "BackgroundExtraction", "Background Extraction",     "Postprocessing");
    add("algorithm", "Platesolve",           "Platesolving",              "Postprocessing");
    add("algorithm", "ColorCalibration",     "Color Calibration",         "Postprocessing");
    add("algorithm", "SCNR",                 "Chromatic Noise Reduction", "Postprocessing");
    add("algorithm", "ChannelOperations",    "Channel Split & Combine",   "Postprocessing");
    add("algorithm", "FrameAlignment",       "Frame Alignment",           "Postprocessing");
    add("algorithm", "RangeMask",            "Range Mask",                "Postprocessing");
    add("algorithm", "Stretching",           "Stretching",                "Postprocessing");
    add("algorithm", "PixelMath",            "Pixel Math",                "Postprocessing");

    // Automation
    add("algorithm", "Workflow", "Workflow Builder & Runner", "Automation");

    // Loaded PCL modules
    for (QAction* act : m_pclActions) {
        if (!act) continue;
        QString pid = act->text().remove('&');
        add("pcl", pid, pid, "Plugins (PCL)");
    }

    // Discovered CLI plugins
    for (const auto& kv : m_cliPluginDocs) {
        for (const auto& prod : kv.second.products) {
            QString key = QString::fromStdString(kv.first + "|" + prod.key);
            std::string nm = !prod.displayName.empty() ? prod.displayName
                           : (!prod.name.empty() ? prod.name : prod.key);
            QString label = QString::fromStdString(nm);
            add("cli_plugin", key, label, "Plugins (CLI)");
        }
    }

    return list;
}

bool MainWindow::openToolWithPreset(const QString& kind,
                                    const QString& targetId,
                                    const QString& presetName,
                                    const QString& presetScope,
                                    bool resetToDefault) {
    auto applyPresetIfRequested = [&](PresetBar* bar) {
        if (!bar) return;
        if (!presetName.isEmpty()) {
            std::optional<PresetScope> scopeOpt;
            if (presetScope == "project") scopeOpt = PresetScope::Project;
            else if (presetScope == "global") scopeOpt = PresetScope::Global;
            if (!bar->applyPresetByName(presetName.toStdString(), scopeOpt)) {
                showStatusMessage(QString("Preset '%1' not found for %2").arg(presetName, targetId), 4000);
            }
        } else if (resetToDefault) {
            bar->resetToDefaults();
        }
    };

    if (kind == "ppw" || targetId == "PPW") {
        onOpenPpw();
        applyPresetIfRequested(m_ppwPresetBar);
        return true;
    }

    if (kind == "pcl") {
        openPCLInterface(targetId);
        if (auto it = m_openPCLInterfaces.find(targetId); it != m_openPCLInterfaces.end() && it->second) {
            if (auto* bar = it->second->findChild<PresetBar*>()) {
                applyPresetIfRequested(bar);
            }
        }
        return true;
    }

    if (kind == "cli_plugin") {
        int sep = targetId.indexOf('|');
        if (sep > 0) {
            openRcAstroTool(targetId.left(sep).toStdString(), targetId.mid(sep + 1).toStdString());
            return true;
        }
        return false;
    }

    if (targetId == "Workflow") {
        onOpenWorkflow();
        return true;
    }

    AlgorithmDialog* dlg = nullptr;
    if (targetId == "Calibration")               { onOpenCalibration();          dlg = m_calibrationDlg; }
    else if (targetId == "Debayer")              { onOpenDebayer();              dlg = m_debayerDlg; }
    else if (targetId == "StarFinding")          { onOpenStarFinding();          dlg = m_starFindingDlg; }
    else if (targetId == "Register")             { onOpenRegister();             dlg = m_registerDlg; }
    else if (targetId == "Align")                { onOpenAlign();                dlg = m_alignDlg; }
    else if (targetId == "Stacking")             { onOpenStacking();             dlg = m_stackingDlg; }
    else if (targetId == "BackgroundExtraction") { onOpenBackgroundExtraction(); dlg = m_bgeDlg; }
    else if (targetId == "Platesolve")           { onOpenPlatesolve();           dlg = m_platesolveDlg; }
    else if (targetId == "ColorCalibration")     { onOpenColorCalibration();     dlg = m_colorCalibDlg; }
    else if (targetId == "SCNR")                 { onOpenSCNR();                 dlg = m_scnrDlg; }
    else if (targetId == "ChannelOperations")    { onOpenChannelOperations();    dlg = m_channelOpsDlg; }
    else if (targetId == "FrameAlignment")       { onOpenFrameAlignment();       dlg = m_frameAlignDlg; }
    else if (targetId == "RangeMask")            { onOpenRangeMask();            dlg = m_rangeMaskDlg; }
    else if (targetId == "Stretching")           { onOpenGhs();                  dlg = m_stretchingDlg; }
    else if (targetId == "PixelMath")            { onOpenPixelMath();            dlg = m_pixelMathDlg; }

    if (dlg) {
        applyPresetIfRequested(dlg->presetBar());
        return true;
    }
    return false;
}

} // namespace blastro
