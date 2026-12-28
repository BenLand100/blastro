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

#pragma once
#include "core/WorkspaceRegistry.h"
#include "algorithms/RcAstroClient.h"
#include "WorkspaceArea.h"
#include "ImageView.h"
#include "pcl/PCLBridge.h"
#include "ui/ProjectUISerializer.h"
#include <QMainWindow>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QLabel>
#include <QMdiSubWindow>
#include <QProgressBar>
#include <QThread>
#include <QCloseEvent>
#include <QObject>
#include <memory>
#include <unordered_map>
#include <unordered_set>

// Forward declarations for persistent algorithm dialogs
namespace blastro {
class StretchingDialog;
class BackgroundExtractionDialog;
class StackingDialog;
class RegisterDialog;
class AlignDialog;
class DebayerDialog;
class CalibrationDialog;
class PixelMathDialog;
class StarFindingDialog;
class PreprocessingWizardDialog;
class PlatesolveDialog;
class ColorCalibrationDialog;
class SCNRDialog;
class ChannelOperationsDialog;
class RangeMaskDialog;
class FrameAlignmentDialog;
class RcAstroDialog;
}

namespace blastro {

class AlgorithmWorker : public QObject {
    Q_OBJECT
public:
    AlgorithmWorker(const std::string& name,
                    const std::map<std::string, std::string>& config,
                    WorkspaceRegistry& workspace,
                    QObject* parent = nullptr)
        : QObject(parent), m_name(name), m_config(config), m_workspace(workspace) {}
    ~AlgorithmWorker() override = default;

public slots:
    void run();

signals:
    void progressUpdated(int percent);
    void finished(bool success, QString errorMsg);

private:
    std::string m_name;
    std::map<std::string, std::string> m_config;
    WorkspaceRegistry& m_workspace;
};

class PCLProcessWorker : public QObject {
    Q_OBJECT
public:
    PCLProcessWorker(const QString& processId,
                     void* hProcess,
                     const std::vector<ImageBufferPtr>& buffers,
                     PCLBridge* bridge,
                     QObject* parent = nullptr)
        : QObject(parent), m_processId(processId), m_hProcess(hProcess), m_buffers(buffers), m_bridge(bridge) {}
    ~PCLProcessWorker() override = default;

public slots:
    void run();

signals:
    void progressUpdated(int percent);
    void finished(bool success, QString errorMsg);

private:
    QString m_processId;
    void* m_hProcess;
    std::vector<ImageBufferPtr> m_buffers;
    PCLBridge* m_bridge;
};

class PreprocessingWizardDialog;
class HistoryDialog;
class WorkflowDialog;
class WorkflowRunner;
class PresetBar;
class ToolbarManager;
struct ToolbarCatalogEntry;

/// Options parsed from the command line and passed to MainWindow::applyStartupOptions().
struct StartupOptions {
    bool noRestore = false;
    QString projectPath;
    QString sessionPath;
    bool exitAfterLoad = false;
    bool fullscreen = false;
    QString runPclPath;
    QString runAlgoName;
    QString algoOptsStr;
    QString runWorkflowPath;
    QString testRegisterCube;
    int refIdx = 0;
    QString method = "centroid";
    QStringList imagesToLoad;
};

class MainWindow : public QMainWindow {
    Q_OBJECT
    friend class PreprocessingWizardDialog;
    friend class ProjectUISerializer;
    friend class ColorCalibrationDialog;
    friend class WorkflowRunner;
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override = default;

    /// Called before show() to restore window geometry/session without visual jump.
    void prepareStartupLayout(const StartupOptions& opts);

    /// Called (once, after show()) to apply command-line startup options.
    void applyStartupOptions(const StartupOptions& opts);

    /// Open a project by directory path. Sets CWD, loads workspace, restores state.
    bool openProject(const QString& projectDir);

    /// Save current project (requires m_projectPath to be set).
    bool saveProject();

    /// Save project to a new directory (Save As…).
    bool saveProjectAs(const QString& projectDir);

    void loadAndShowPlugin(const QString& path);
    QMdiSubWindow* createPluginSubWindow(QWidget* widget, const QString& title);
    QMdiSubWindow* createPCLPluginSubWindow(QWidget* widget, const QString& processId, const QString& title);
    bool executePCLProcessOnActiveImage(const QString& processId, void* hProcess);
    void testProcessOnImage(const QString& pluginPath, const QString& imagePath);
    void testRegisterOnCube(const QString& cubePath, int refFrameIdx = 0, const QString& detectionMethod = "centroid");
    Q_INVOKABLE bool loadImageDirectly(const QString& filepath, const QString& refName);

    /// Opens an algorithm/PPW/PCL/CLI tool and optionally applies a saved preset or resets to defaults.
    bool openToolWithPreset(const QString& kind,
                            const QString& targetId,
                            const QString& presetName = QString(),
                            const QString& presetScope = QString("auto"),
                            bool resetToDefault = false);

    ToolbarManager* toolbarManager() const { return m_toolbarManager; }
    WorkspaceArea* workspaceArea() const { return m_workspaceArea; }

signals:
    void algorithmRunFinished(const QString& algoName, bool success, const QString& errorMsg);

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void onOpenImage();
    void onOpenBatch();
    void onAddToBatch();
    void onSaveActiveBatch();
    void onSaveActiveImage();
    void onExportActiveImage();
    void onOpenPixelMath();
    void onOpenStacking();
    void onOpenCalibration();
    void onOpenDebayer();
    void onOpenStarFinding();
    void onOpenRegister();
    void onOpenAlign();
    void onOpenPlatesolve();
    void onOpenBackgroundExtraction();
    void onOpenColorCalibration();
    void onOpenSCNR();
    void onOpenChannelOperations();
    void onOpenRangeMask();
    void onOpenFrameAlignment();
    void onOpenPpw();
    void onOpenGhs();
    void onOpenHistory();
    void onOpenWorkflow();
    void onRunWorkflowFromFile();
    void runInteractiveWorkflow(const QJsonObject& workflowSpec);
    void onSubWindowActivated(QMdiSubWindow* window);
    void updateStatusReadout(int x, int y, bool isRGB, const std::vector<float>& values);
    
    void executeAlgorithmSlot(const std::string& name, const std::map<std::string, std::string>& config);

    // Project / session
    void onSetWorkFolder();
    void onOpenProject();
    void onSaveProject();
    void onSaveProjectAs();

    // Batch reload (invoked via QMetaObject by ProjectSerializer)
    Q_INVOKABLE void loadBatchPaths(const QStringList& paths, const QString& name);
    
    // Plugins & external tools
    void onLoadPCLModule();
    void onCheckForUpdates();
    void refreshRcAstroTools();
    void clearLoadedPclPlugins();

private slots:
    void updateWindowMenu();
    void restoreProcessConsole();
    void onRenameElement(const QString& oldName, const QString& newName);
    void onOpenPreferences();
    void onCLIActionFinished();

    void ensurePCLBridge();
    void setProcessingState(bool processing);

    // Image operations
    void onUndo();
    void onRedo();
    void onCloneImage();
    void onFlipVertical();
    void onMirrorHorizontal();
    void onRotate90CW();
    void onRotate90CCW();
    void onRotate180();
    void onCrop();
    void onToggleShowBgeControlPoints(bool checked);
    void onSelectMask();
    void onToggleShowMask(bool checked);
    void onToggleInvertMask(bool checked);
    void onToggleEnableMask(bool checked);
    void onRemoveMask();
    void syncMaskOverlayForTarget(const QString& targetName);
    void updateImageMenuState();

private:
    void createMenus();
    void setupToolbars();
    QAction* lookupToolbarAction(const QString& actionId) const;
    QList<ToolbarCatalogEntry> buildToolbarCatalog() const;
    void addImageToWorkspace(const QString& name, const WorkspaceElement& element);

    /// Build a UIDialogSet pointing to all persistent dialog members.
    UIDialogSet buildDialogSet() const;

    /// Returns the default session file path (in app config dir).
    static QString defaultSessionPath();

    void saveWorkspaceSingleImages(const QString& projectDir);

    WorkspaceRegistry m_workspace;
    WorkspaceArea* m_workspaceArea;
    int m_imageCounter;
    QString m_projectPath;  ///< Directory of the currently open project (empty = none)
    QLabel* m_statusReadout = nullptr;
    QLabel* m_statusLabel = nullptr;
    QLabel* m_targetLabel = nullptr;
    ImageView* m_connectedImageView = nullptr;
    WorkspaceImageWindow* m_connectedImageWindow = nullptr;
    QProgressBar* m_progressBar = nullptr;
    void showStatusMessage(const QString& message, int timeout = 0);
    bool m_algorithmRunning = false;
    std::unordered_set<std::string> m_inPlaceUndoSaved;
    bool m_exitAfterLoad = false;
    bool m_pendingCLIAction = false;

    std::unique_ptr<PCLBridge> m_pclBridge;
    std::unordered_map<QString, QMdiSubWindow*> m_openPCLInterfaces;
    std::vector<QAction*> m_pclActions;

    // Schema-driven CLI plugins (RC-Astro + third-party CLI plugins discovered via `<bin> --json`)
    std::map<std::string, RcAstroProductsDoc> m_cliPluginDocs;
    QAction* m_rcAstroSeparator = nullptr;
    std::vector<QAction*> m_rcAstroActions;
    std::unordered_map<std::string, RcAstroDialog*> m_rcAstroDialogs;
    std::unordered_map<std::string, QMdiSubWindow*> m_rcAstroSubWindows;

    void addPCLProcessToMenu(const QString& processId);
    void openPCLInterface(const QString& processId);
    void openRcAstroTool(const std::string& binaryPath, const std::string& productKey);
    void openStarNetTool();
    void openGraXpertTool();

    // Persistent algorithm dialogs (owned by MainWindow)
    StretchingDialog*          m_stretchingDlg  = nullptr;
    BackgroundExtractionDialog* m_bgeDlg        = nullptr;
    StackingDialog*            m_stackingDlg    = nullptr;
    RegisterDialog*            m_registerDlg    = nullptr;
    StarFindingDialog*         m_starFindingDlg = nullptr;
    AlignDialog*               m_alignDlg       = nullptr;
    DebayerDialog*             m_debayerDlg     = nullptr;
    CalibrationDialog*         m_calibrationDlg = nullptr;
    PixelMathDialog*           m_pixelMathDlg   = nullptr;
    PreprocessingWizardDialog* m_ppwDlg         = nullptr;
    PlatesolveDialog*          m_platesolveDlg  = nullptr;
    ColorCalibrationDialog*    m_colorCalibDlg  = nullptr;
    SCNRDialog*                m_scnrDlg        = nullptr;
    ChannelOperationsDialog*   m_channelOpsDlg  = nullptr;
    RangeMaskDialog*           m_rangeMaskDlg   = nullptr;
    FrameAlignmentDialog*      m_frameAlignDlg  = nullptr;
    HistoryDialog*             m_historyDlg     = nullptr;
    WorkflowDialog*            m_workflowDlg    = nullptr;

    // Persistent algorithm dialog subwindows
    QMdiSubWindow*             m_stretchingSub  = nullptr;
    QMdiSubWindow*             m_bgeSub         = nullptr;
    QMdiSubWindow*             m_stackingSub    = nullptr;
    QMdiSubWindow*             m_registerSub    = nullptr;
    QMdiSubWindow*             m_starFindingSub = nullptr;
    QMdiSubWindow*             m_alignSub       = nullptr;
    QMdiSubWindow*             m_debayerSub     = nullptr;
    QMdiSubWindow*             m_calibrationSub = nullptr;
    QMdiSubWindow*             m_pixelMathSub   = nullptr;
    QMdiSubWindow*             m_ppwSub         = nullptr;
    QMdiSubWindow*             m_platesolveSub  = nullptr;
    QMdiSubWindow*             m_colorCalibSub  = nullptr;
    QMdiSubWindow*             m_scnrSub        = nullptr;
    QMdiSubWindow*             m_channelOpsSub  = nullptr;
    QMdiSubWindow*             m_rangeMaskSub   = nullptr;
    QMdiSubWindow*             m_frameAlignSub  = nullptr;
    QMdiSubWindow*             m_historySub     = nullptr;
    QMdiSubWindow*             m_workflowSub    = nullptr;

    // Menus
    QMenu* m_fileMenu;
    QMenu* m_imageMenu;
    QMenu* m_preprocMenu;
    QMenu* m_postprocMenu;
    QMenu* m_presetsMenu = nullptr;
    QMenu* m_windowMenu;

    // Actions
    QAction* m_undoAct;
    QAction* m_redoAct;
    QAction* m_historyAct = nullptr;
    QAction* m_cloneAct;
    QAction* m_minimizeAllTilesAct = nullptr;
    QAction* m_restoreAllTilesAct = nullptr;
    QAction* m_flipVertAct;
    QAction* m_mirrorHorizAct;
    QAction* m_rotate90CWAct;
    QAction* m_rotate90CCWAct;
    QAction* m_rotate180Act;
    QAction* m_cropAct;
    QAction* m_showBgeControlPointsAct;
    QMenu*   m_maskMenu = nullptr;
    QAction* m_selectMaskAct = nullptr;
    QAction* m_rangeMaskAct = nullptr;
    QAction* m_showMaskAct = nullptr;
    QAction* m_invertMaskAct = nullptr;
    QAction* m_enableMaskAct = nullptr;
    QAction* m_removeMaskAct = nullptr;
    QAction* m_openAct;
    QAction* m_openBatchAct;
    QAction* m_addToBatchAct;
    QAction* m_saveBatchAct;
    QAction* m_saveAct;
    QAction* m_exportAct;
    QAction* m_exitAct;
    QAction* m_pixelMathAct;
    QAction* m_stackingAct;
    QAction* m_calibrationAct;
    QAction* m_debayerAct;
    QAction* m_starFindingAct;
    QAction* m_registerAct;
    QAction* m_alignAct;
    QAction* m_backgroundAct;
    QAction* m_colorCalibAct;
    QAction* m_scnrAct;
    QAction* m_channelOpsAct;
    QAction* m_frameAlignAct = nullptr;
    QAction* m_platesolveAct;
    QAction* m_stretchAct;
    QAction* m_setWorkFolderAct = nullptr;
    QAction* m_openProjectAct   = nullptr;
    QAction* m_saveProjectAct   = nullptr;
    QAction* m_saveProjectAsAct = nullptr;
    QAction* m_loadPluginAct    = nullptr;
    QAction* m_checkForUpdatesAct = nullptr;
    QAction* m_pclSeparatorBelow  = nullptr;

    WorkflowRunner* m_workflowRunner = nullptr;
    bool m_workflowRunning = false;
    int m_cliExitCode = 0;

    PresetBar* m_ppwPresetBar = nullptr;
    ToolbarManager* m_toolbarManager = nullptr;
};

} // namespace blastro
