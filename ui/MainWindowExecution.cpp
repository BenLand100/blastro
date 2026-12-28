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
#include "core/MaskUtils.h"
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
#include "ui/WorkflowDialog.h"
#include "ui/RcAstroDialog.h"
#include "algorithms/StarNetClient.h"
#include "algorithms/GraXpertClient.h"
#include <set>
#include "ui/PresetBar.h"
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

namespace blastro {

void AlgorithmWorker::run() {
    try {
        std::unique_ptr<Algorithm> alg = Algorithm::createByName(m_name);
        if (!alg) {
            throw std::runtime_error("Unknown algorithm: " + m_name);
        }

        alg->executeWithMask(m_workspace, m_config, [this](int percent) {
            emit progressUpdated(percent);
        });

        emit finished(true, "");
    } catch (const std::exception& e) {
        emit finished(false, QString::fromStdString(e.what()));
    }
}

void PCLProcessWorker::run() {
    try {
        bool ok = m_bridge->executeProcessInstance(m_processId, m_hProcess, m_buffers);
        emit finished(ok, ok ? "" : "PCL process execution returned failure status.");
    } catch (const std::exception& e) {
        emit finished(false, QString::fromStdString(e.what()));
    }
}


void MainWindow::executeAlgorithmSlot(const std::string& name, const std::map<std::string, std::string>& config) {
    if (m_algorithmRunning) {
        QMessageBox::warning(this, "Algorithm Execution", "Another process or algorithm is currently running. Please wait for it to complete.");
        return;
    }

    std::map<std::string, std::string> resolvedConfig = config;

    std::string targetName = resolvedConfig.count("target") ? resolvedConfig.at("target") : (resolvedConfig.count("input_name") ? resolvedConfig.at("input_name") : "");
    std::string outName = resolvedConfig.count("output_name") ? resolvedConfig.at("output_name") : "";

    bool isInPlace = (!targetName.empty() && (outName.empty() || outName == targetName));

    if (!isInPlace && resolvedConfig.count("output_name")) {
        std::string base = outName;
        if (m_workspace.contains(base)) {
            int suffix = 1;
            std::string candidate = base + "_" + std::to_string(suffix);
            while (m_workspace.contains(candidate)) {
                suffix++;
                candidate = base + "_" + std::to_string(suffix);
            }
            resolvedConfig["output_name"] = candidate;
        }
    }

    auto schema = Algorithm::schemaForName(name);
    auto presetParams = schema.filterPresettable(resolvedConfig);
    OperationRecord opRec = OperationRecord::makeAlgorithm(name, presetParams);

    if (isInPlace && !targetName.empty()) {
        WorkspaceImageWindow* win = m_workspaceArea->getImageWindow(QString::fromStdString(targetName));
        if (win) {
            win->saveUndoState(opRec);
            m_inPlaceUndoSaved.insert(targetName);
        }
    }

    // Disable menu bar and inner widgets of non-log MDI subwindows to prevent concurrent modifications,
    // while keeping the main window and LogWindow responsive and interactive.
    setProcessingState(true);
    m_algorithmRunning = true;

    // Reset and show progress bar with standard range
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->show();
    showStatusMessage(QString("Running %1...").arg(QString::fromStdString(opRec.label)));

    // Create background thread and worker
    QThread* thread = new QThread(this);
    AlgorithmWorker* worker = new AlgorithmWorker(name, resolvedConfig, m_workspace);
    worker->moveToThread(thread);

    // Wire up progress updates
    connect(worker, &AlgorithmWorker::progressUpdated, m_progressBar, &QProgressBar::setValue);

    // Wire up thread start and finish
    connect(thread, &QThread::started, worker, &AlgorithmWorker::run);
    connect(worker, &AlgorithmWorker::finished, this, [this, thread, worker, name, resolvedConfig, isInPlace, targetName, opRec](bool success, const QString& errorMsg) {
        // Stop thread event loop and wait for completion
        thread->quit();
        thread->wait();

        // Cleanup thread and worker
        worker->deleteLater();
        thread->deleteLater();

        // Reset UI state
        m_progressBar->hide();
        showStatusMessage("Ready");
        m_algorithmRunning = false;

        // Re-enable menu bar and inner widgets of all MDI subwindows
        setProcessingState(false);

        if (success) {
            try {
                if (isInPlace && !targetName.empty()) {
                    QString qTarget = QString::fromStdString(targetName);
                    if (m_workspace.contains(targetName)) {
                        WorkspaceElement updatedElem = m_workspace.getElement(targetName);
                        WorkspaceImageWindow* win = m_workspaceArea->getImageWindow(qTarget);
                        if (win) {
                            auto sameElement = [](const WorkspaceElement& a, const WorkspaceElement& b) -> bool {
                                if (a.index() != b.index()) return false;
                                if (std::holds_alternative<GrayscaleImagePtr>(a))
                                    return std::get<GrayscaleImagePtr>(a).get() == std::get<GrayscaleImagePtr>(b).get();
                                if (std::holds_alternative<RGBImagePtr>(a))
                                    return std::get<RGBImagePtr>(a).get() == std::get<RGBImagePtr>(b).get();
                                if (std::holds_alternative<ImageBatchPtr>(a))
                                    return std::get<ImageBatchPtr>(a).get() == std::get<ImageBatchPtr>(b).get();
                                return false;
                            };
                            if (!sameElement(win->element(), updatedElem)) {
                                win->setElement(updatedElem, true);
                            } else {
                                win->notifyImageUpdated();
                            }
                        }
                    }
                    updateImageMenuState();
                } else {
                    if (resolvedConfig.count("input_name")) {
                        QString qInputName = QString::fromStdString(resolvedConfig.at("input_name"));
                        WorkspaceImageWindow* win = m_workspaceArea->getImageWindow(qInputName);
                        if (win) {
                            win->notifyImageUpdated();
                        }
                    }
                }

                if (resolvedConfig.count("output_name")) {
                    std::string outName = resolvedConfig.at("output_name");
                    QString qOutName = QString::fromStdString(outName);

                    // Propagate lineage + append this operation record onto newly created output image windows
                    if (!isInPlace) {
                        if (auto* outWin = m_workspaceArea->getImageWindow(qOutName)) {
                            OperationHistory inherited;
                            if (!targetName.empty()) {
                                if (auto* inWin = m_workspaceArea->getImageWindow(QString::fromStdString(targetName))) {
                                    inherited = inWin->operationHistory().appliedClone();
                                }
                            }
                            inherited.push(opRec);
                            outWin->setOperationHistory(inherited);
                        }
                    }

                    if (name == "BackgroundExtraction") {
                        WorkspaceImageWindow* win = m_workspaceArea->getImageWindow(qOutName);
                        if (win) {
                            if (ImageView* iv = win->imageView()) {
                                iv->setShowBgeControlPoints(false);
                            }
                        }
                    }

                    showStatusMessage(QString("Successfully completed %1: %2").arg(QString::fromStdString(name)).arg(qOutName), 5000);
                } else {
                    showStatusMessage(QString("Successfully completed %1").arg(QString::fromStdString(name)), 5000);
                }
            } catch (const std::exception& e) {
                QMessageBox::critical(this, "Display Error",
                                     QString("Algorithm finished successfully, but failed to retrieve or display the output element:\n%1").arg(e.what()));
            }
        } else {
            if (isInPlace && !targetName.empty()) {
                m_inPlaceUndoSaved.erase(targetName);
                if (auto* win = m_workspaceArea->getImageWindow(QString::fromStdString(targetName))) {
                    win->rollbackUndoState(true);
                    if (!std::holds_alternative<ImageBatchPtr>(win->element())) {
                        m_workspace.registerElement(targetName, win->element());
                    }
                }
                updateImageMenuState();
            }
            if (!m_workflowRunning) {
                QMessageBox::critical(this, QString("%1 Error").arg(QString::fromStdString(name)),
                                     QString("Error during execution:\n%1").arg(errorMsg));
            } else {
                Logger::error("MainWindow", QString("%1 failed: %2").arg(QString::fromStdString(name), errorMsg));
            }
        }

        emit algorithmRunFinished(QString::fromStdString(name), success, errorMsg);

        if (!m_workflowRunning) {
            onCLIActionFinished();
        }
    });

    // Start execution!
    thread->start();
}


void MainWindow::ensurePCLBridge() {
    if (!m_pclBridge) {
        m_pclBridge = std::make_unique<PCLBridge>(this);
        PCLBridge::setSubWindowFactory([this](QWidget* widget, const QString& processId, const QString& title) {
            createPCLPluginSubWindow(widget, processId, title);
        });
        PCLBridge::setExecuteProcessHandler([this](const QString& processId, void* hProcess) {
            return executePCLProcessOnActiveImage(processId, hProcess);
        });
        connect(m_pclBridge.get(), &PCLBridge::progressUpdated, this, [this](int percent) {
            if (m_progressBar) {
                if (m_progressBar->isHidden()) {
                    m_progressBar->setRange(0, 100);
                    m_progressBar->show();
                }
                m_progressBar->setValue(percent);
                if (percent >= 100) {
                    m_progressBar->hide();
                }
            }
        });
    }
}

void MainWindow::setProcessingState(bool processing) {
    menuBar()->setDisabled(processing);
    for (auto* subWin : m_workspaceArea->subWindowList()) {
        auto* widget = subWin->widget();
        if (widget) {
            // Keep Process Console, Preprocessing Wizard, and Workflow Builder responsive (for Cancel)
            if (qobject_cast<LogWindow*>(widget) ||
                qobject_cast<PreprocessingWizardDialog*>(widget) ||
                qobject_cast<WorkflowDialog*>(widget)) {
                continue;
            }
            widget->setDisabled(processing);
            if (auto* imgWin = qobject_cast<WorkspaceImageWindow*>(widget)) {
                imgWin->setUpdatesSuspended(processing);
            }
            
            // Lock or restore subwindow resizing
            if (processing) {
                subWin->setFixedSize(subWin->size());
            } else {
                subWin->setMinimumSize(0, 0);
                subWin->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            }
        }
    }
}

void MainWindow::loadAndShowPlugin(const QString& path) {
    ensurePCLBridge();
    bool success = false;
    if (m_pclBridge->loadModule(path)) {
        success = true;
        auto processes = m_pclBridge->registeredProcesses();
        for (const auto& proc : processes) {
            addPCLProcessToMenu(proc);
        }
        if (processes.empty()) {
            qWarning() << "[MainWindow] No registered processes found in loaded module:" << path;
        }
    } else {
        qWarning() << "[MainWindow] Failed to load module from:" << path;
    }

    if (!success) {
        if (QCoreApplication::arguments().contains("--test-load") || 
            QCoreApplication::arguments().contains("--load-plugin")) {
            qCritical() << "[MainWindow] Plugin load failed. Exiting.";
            std::exit(1);
        }
    }
}

QMdiSubWindow* MainWindow::createPluginSubWindow(QWidget* widget, const QString& title) {
    QMdiSubWindow* subWindow = m_workspaceArea->addSubWindow(widget);
    subWindow->setWindowTitle(title);
    subWindow->setAttribute(Qt::WA_DeleteOnClose);
    subWindow->show();
    return subWindow;
}

QMdiSubWindow* MainWindow::createPCLPluginSubWindow(QWidget* widget, const QString& processId, const QString& title) {
    if (widget) {
        if (auto* box = qobject_cast<QBoxLayout*>(widget->layout())) {
            auto* pclBar = new PresetBar(
                "pcl", processId.toStdString(),
                [this, widget, processId]() -> std::pair<std::map<std::string, std::string>, QJsonObject> {
                    std::map<std::string, std::string> params;
                    if (m_pclBridge) {
                        params = m_pclBridge->captureProcessParameters(processId);
                    }
                    QJsonObject wState = PresetBar::captureWidgetState(widget);
                    return {std::move(params), std::move(wState)};
                },
                [this, widget, processId](const std::map<std::string, std::string>& params, const QJsonObject& state) {
                    if (m_pclBridge && !params.empty()) {
                        m_pclBridge->applyProcessParameters(processId, params);
                    }
                    if (!state.isEmpty()) {
                        PresetBar::restoreWidgetState(widget, state);
                    }
                },
                nullptr, widget);
            pclBar->captureDefaultSnapshot();
            pclBar->attachToLayout(box);
        }
    }
    QMdiSubWindow* subWindow = m_workspaceArea->addSubWindow(widget);
    if (subWindow) {
        subWindow->setWindowTitle(title);
        subWindow->setAttribute(Qt::WA_DeleteOnClose, false);
        subWindow->show();
        m_openPCLInterfaces[processId] = subWindow;
        connect(subWindow, &QObject::destroyed, this, [this, processId]() {
            m_openPCLInterfaces.erase(processId);
        });
    }
    return subWindow;
}

void MainWindow::addPCLProcessToMenu(const QString& processId) {
    if (!m_postprocMenu) return;

    // Prevent duplicates
    for (QAction* action : m_postprocMenu->actions()) {
        if (action->text() == processId) {
            return;
        }
    }

    // Append a separator before the first PCL process in the Postprocessing menu
    if (!m_pclSeparatorBelow) {
        m_pclSeparatorBelow = m_postprocMenu->addSeparator();
    }

    QAction* act = new QAction(processId, this);
    connect(act, &QAction::triggered, this, [this, processId]() {
        openPCLInterface(processId);
    });

    m_postprocMenu->addAction(act);
    m_pclActions.push_back(act);
}

void MainWindow::clearLoadedPclPlugins() {
    // Remove legacy PCL menu entries and separator
    if (m_postprocMenu) {
        for (QAction* act : m_pclActions) {
            m_postprocMenu->removeAction(act);
            delete act;
        }
        m_pclActions.clear();
        if (m_pclSeparatorBelow) {
            m_postprocMenu->removeAction(m_pclSeparatorBelow);
            delete m_pclSeparatorBelow;
            m_pclSeparatorBelow = nullptr;
        }
    }

    // Close and destroy any open PCL interface subwindows before unloading PCL bridge
    auto openPcl = m_openPCLInterfaces;
    m_openPCLInterfaces.clear();
    for (auto& kv : openPcl) {
        if (QMdiSubWindow* subWin = kv.second) {
            m_workspaceArea->removeSubWindow(subWin);
            delete subWin;
        }
    }
    m_pclBridge.reset();
    Logger::info("MainWindow", "Cleared legacy PCL plugins and menu entries.");
}

void MainWindow::refreshRcAstroTools() {
    if (!m_postprocMenu) return;

    // Remove existing CLI plugin menu entries
    for (QAction* act : m_rcAstroActions) {
        m_postprocMenu->removeAction(act);
        delete act;
    }
    m_rcAstroActions.clear();
    if (m_rcAstroSeparator) {
        m_postprocMenu->removeAction(m_rcAstroSeparator);
        delete m_rcAstroSeparator;
        m_rcAstroSeparator = nullptr;
    }

    std::vector<std::string> binaries = Preferences::instance().resolveAllCliPluginBinaries();
    std::set<std::string> activeBinaries(binaries.begin(), binaries.end());

    // Close and clean up cached dialogs whose plugin binary was removed
    std::string starNetBin = Preferences::instance().resolveStarNetBinaryPath();
    std::string graXpertBin = Preferences::instance().resolveGraXpertBinaryPath();
    if (!starNetBin.empty()) activeBinaries.insert("__builtin_starnet__::" + starNetBin);
    if (!graXpertBin.empty()) activeBinaries.insert("__builtin_graxpert__::" + graXpertBin);

    for (auto it = m_rcAstroSubWindows.begin(); it != m_rcAstroSubWindows.end(); ) {
        size_t sep = it->first.find("::");
        std::string binKey = (sep == std::string::npos) ? "" : it->first.substr(0, sep);
        bool keep = activeBinaries.count(binKey) > 0 || activeBinaries.count(it->first) > 0;
        if (!keep) {
            if (QMdiSubWindow* sub = it->second) {
                m_workspaceArea->removeSubWindow(sub);
                delete sub;
            }
            m_rcAstroDialogs.erase(it->first);
            it = m_rcAstroSubWindows.erase(it);
        } else {
            ++it;
        }
    }

    m_cliPluginDocs.clear();
    if (binaries.empty() && starNetBin.empty() && graXpertBin.empty()) {
        return;
    }

    QAction* insertBefore = m_pclSeparatorBelow;
    auto insertMenuAction = [&](QAction* act) {
        if (insertBefore) {
            m_postprocMenu->insertAction(insertBefore, act);
        } else {
            m_postprocMenu->addAction(act);
        }
        m_rcAstroActions.push_back(act);
    };

    int totalTools = 0;
    for (const std::string& binPath : binaries) {
        RcAstroProductsDoc doc;
        std::string err;
        if (!RcAstroClient::queryProducts(doc, &err, binPath)) {
            Logger::warning("CLI Plugin", QString("Failed to query CLI plugin at %1: %2")
                                              .arg(QString::fromStdString(binPath), QString::fromStdString(err)));
            continue;
        }
        if (doc.products.empty()) {
            continue;
        }

        if (!m_rcAstroSeparator) {
            if (insertBefore) {
                m_rcAstroSeparator = m_postprocMenu->insertSeparator(insertBefore);
            } else {
                m_rcAstroSeparator = m_postprocMenu->addSeparator();
            }
        }

        m_cliPluginDocs[binPath] = doc;
        for (const auto& prod : doc.products) {
            QAction* act = new QAction(QString::fromStdString(prod.displayName), this);
            QString iconPath = RcAstroClient::resolveProductIconPath(binPath, prod.key);
            if (!iconPath.isEmpty()) {
                act->setIcon(QIcon(iconPath));
            }
            std::string binCopy = binPath;
            std::string keyCopy = prod.key;
            connect(act, &QAction::triggered, this, [this, binCopy, keyCopy]() {
                openRcAstroTool(binCopy, keyCopy);
            });
            insertMenuAction(act);
            ++totalTools;
        }

        Logger::info("CLI Plugin",
                     QString("Discovered %1 tool(s) via %2%3")
                         .arg(doc.products.size())
                         .arg(QString::fromStdString(binPath),
                              doc.cliVersion.empty()
                                  ? QString()
                                  : QString(" (v%1)").arg(QString::fromStdString(doc.cliVersion))));
    }

    // Surface optional built-in external CLI integrations (StarNet & GraXpert) when detected
    auto ensureSep = [&]() {
        if (!m_rcAstroSeparator) {
            m_rcAstroSeparator = insertBefore ? m_postprocMenu->insertSeparator(insertBefore)
                                              : m_postprocMenu->addSeparator();
        }
    };
    if (!starNetBin.empty()) {
        ensureSep();
        QAction* act = new QAction("StarNet Star Removal", this);
        connect(act, &QAction::triggered, this, &MainWindow::openStarNetTool);
        insertMenuAction(act);
        Logger::info("StarNet", QString("Detected StarNet CLI at %1").arg(QString::fromStdString(starNetBin)));
    }
    if (!graXpertBin.empty()) {
        ensureSep();
        QAction* act = new QAction("GraXpert AI", this);
        connect(act, &QAction::triggered, this, &MainWindow::openGraXpertTool);
        insertMenuAction(act);
        Logger::info("GraXpert", QString("Detected GraXpert CLI at %1").arg(QString::fromStdString(graXpertBin)));
    }
    (void)totalTools;
}

void MainWindow::openRcAstroTool(const std::string& binaryPath, const std::string& productKey) {
    const std::string dialogKey = binaryPath + "::" + productKey;
    auto subIt = m_rcAstroSubWindows.find(dialogKey);
    if (subIt != m_rcAstroSubWindows.end() && subIt->second) {
        if (auto dlgIt = m_rcAstroDialogs.find(dialogKey); dlgIt != m_rcAstroDialogs.end() && dlgIt->second) {
            dlgIt->second->refreshWorkspaceElements();
            dlgIt->second->show();
        }
        subIt->second->show();
        subIt->second->raise();
        m_workspaceArea->setActiveSubWindow(subIt->second);
        return;
    }

    int knownSchemaVer = 0;
    auto docIt = m_cliPluginDocs.find(binaryPath);
    if (docIt != m_cliPluginDocs.end()) {
        knownSchemaVer = docIt->second.schemaVersion;
    }

    RcAstroProductSchema schema;
    std::string err;
    if (!RcAstroClient::queryProductSchema(productKey, schema, &err, binaryPath, knownSchemaVer)) {
        QMessageBox::critical(this, "CLI Plugin Error",
                              QString("Failed to query tool schema for '%1':\n%2")
                                  .arg(QString::fromStdString(productKey), QString::fromStdString(err)));
        return;
    }

    // Merge mlVersions and devices from the products discovery document when omitted in tool schema
    if (docIt != m_cliPluginDocs.end()) {
        if (schema.devices.empty()) {
            schema.devices = docIt->second.devices;
        }
        for (const auto& prod : docIt->second.products) {
            if (prod.key == productKey) {
                schema.mlVersions = prod.mlVersions;
                break;
            }
        }
    }

    RcAstroDialog* dlg = new RcAstroDialog(schema, m_workspace, this);
    dlg->installPresetBar();
    connect(dlg, &RcAstroDialog::algorithmExecuted, this, &MainWindow::executeAlgorithmSlot);
    connect(dlg, &RcAstroDialog::licenseStatusChanged, this, [this, binaryPath]() {
        RcAstroProductsDoc refreshed;
        if (RcAstroClient::queryProducts(refreshed, nullptr, binaryPath)) {
            m_cliPluginDocs[binaryPath] = refreshed;
            for (const auto& prod : refreshed.products) {
                auto it = m_rcAstroDialogs.find(binaryPath + "::" + prod.key);
                if (it != m_rcAstroDialogs.end() && it->second) {
                    it->second->updateLicenseStatus(prod.license);
                }
            }
        }
    });

    QMdiSubWindow* sub = m_workspaceArea->addSubWindow(dlg);
    sub->setWindowTitle(QString::fromStdString(schema.displayName));
    sub->setAttribute(Qt::WA_DeleteOnClose, false);
    if (!dlg->windowIcon().isNull()) {
        sub->setWindowIcon(dlg->windowIcon());
    }
    dlg->show();
    sub->show();
    sub->raise();
    m_workspaceArea->setActiveSubWindow(sub);

    m_rcAstroDialogs[dialogKey] = dlg;
    m_rcAstroSubWindows[dialogKey] = sub;
}

void MainWindow::openStarNetTool() {
    std::string starNetBin = Preferences::instance().resolveStarNetBinaryPath();
    if (starNetBin.empty()) {
        QMessageBox::warning(this, "StarNet", "StarNet CLI binary not found. Configure its path in Preferences.");
        return;
    }
    const std::string dialogKey = "__builtin_starnet__::" + starNetBin;
    auto subIt = m_rcAstroSubWindows.find(dialogKey);
    if (subIt != m_rcAstroSubWindows.end() && subIt->second) {
        if (auto dlgIt = m_rcAstroDialogs.find(dialogKey); dlgIt != m_rcAstroDialogs.end() && dlgIt->second) {
            dlgIt->second->refreshWorkspaceElements();
            dlgIt->second->show();
        }
        subIt->second->show();
        subIt->second->raise();
        m_workspaceArea->setActiveSubWindow(subIt->second);
        return;
    }

    StarNetInfo info = StarNetClient::probeBinary(starNetBin);
    RcAstroProductSchema schema = StarNetClient::buildSchema(info.mode, info.version);
    RcAstroDialog* dlg = new RcAstroDialog(schema, m_workspace, this, "StarNet");
    dlg->installPresetBar();
    connect(dlg, &RcAstroDialog::algorithmExecuted, this, &MainWindow::executeAlgorithmSlot);

    QMdiSubWindow* sub = m_workspaceArea->addSubWindow(dlg);
    sub->setWindowTitle(QString::fromStdString(schema.displayName));
    sub->setAttribute(Qt::WA_DeleteOnClose, false);
    dlg->show();
    sub->show();
    sub->raise();
    m_workspaceArea->setActiveSubWindow(sub);

    m_rcAstroDialogs[dialogKey] = dlg;
    m_rcAstroSubWindows[dialogKey] = sub;
}

void MainWindow::openGraXpertTool() {
    std::string gxBin = Preferences::instance().resolveGraXpertBinaryPath();
    if (gxBin.empty()) {
        QMessageBox::warning(this, "GraXpert", "GraXpert binary not found. Configure its path in Preferences.");
        return;
    }
    const std::string dialogKey = "__builtin_graxpert__::" + gxBin;
    auto subIt = m_rcAstroSubWindows.find(dialogKey);
    if (subIt != m_rcAstroSubWindows.end() && subIt->second) {
        if (auto dlgIt = m_rcAstroDialogs.find(dialogKey); dlgIt != m_rcAstroDialogs.end() && dlgIt->second) {
            dlgIt->second->refreshWorkspaceElements();
            dlgIt->second->show();
        }
        subIt->second->show();
        subIt->second->raise();
        m_workspaceArea->setActiveSubWindow(subIt->second);
        return;
    }

    RcAstroProductSchema schema = GraXpertClient::buildSchema();
    RcAstroDialog* dlg = new RcAstroDialog(schema, m_workspace, this, "GraXpert");
    dlg->installPresetBar();
    connect(dlg, &RcAstroDialog::algorithmExecuted, this, &MainWindow::executeAlgorithmSlot);

    QMdiSubWindow* sub = m_workspaceArea->addSubWindow(dlg);
    sub->setWindowTitle(QString::fromStdString(schema.displayName));
    sub->setAttribute(Qt::WA_DeleteOnClose, false);
    dlg->show();
    sub->show();
    sub->raise();
    m_workspaceArea->setActiveSubWindow(sub);

    m_rcAstroDialogs[dialogKey] = dlg;
    m_rcAstroSubWindows[dialogKey] = sub;
}

void MainWindow::openPCLInterface(const QString& processId) {
    auto it = m_openPCLInterfaces.find(processId);
    if (it != m_openPCLInterfaces.end() && it->second) {
        if (auto* innerWidget = it->second->widget()) {
            innerWidget->show();
        }
        it->second->show();
        m_workspaceArea->setActiveSubWindow(it->second);
        it->second->setFocus();
    } else {
        ensurePCLBridge();
        m_pclBridge->launchInterface(processId, this);
    }
}

void MainWindow::onLoadPCLModule() {
    QString filter = "PCL Modules (*.so);;All Files (*.*)";
    QString filepath = QFileDialog::getOpenFileName(this, "Load PCL Module", "/opt/PixInsight/bin", filter);
    if (filepath.isEmpty()) return;

    ensurePCLBridge();

    if (m_pclBridge->loadModule(filepath)) {
        const api_module_description* desc = m_pclBridge->moduleDescription();
        QString name = QString::fromUtf8(desc->name);
        QString version = QString::fromUtf8(desc->versionInfo);
        
        auto processes = m_pclBridge->registeredProcesses();
        QString procListStr = "";
        for (const auto& proc : processes) {
            if (!procListStr.isEmpty()) procListStr += ", ";
            procListStr += proc;
        }

        QMessageBox::information(this, "Load Plugin",
                                 QString("Successfully loaded PCL module:\n%1 (v%2)\n\nRegistered processes:\n%3")
                                 .arg(name, version, procListStr.isEmpty() ? "None" : procListStr));
        
        if (!processes.empty()) {
            for (const auto& proc : processes) {
                addPCLProcessToMenu(proc);
            }
        }
    } else {
        QMessageBox::critical(this, "Load Plugin Error", "Failed to load PCL module. Check console for details.");
    }
}

void MainWindow::onCheckForUpdates() {
    UpdateManagerDialog dlg(this);
    dlg.exec();
}

static void logImageBuffersStatistics(const QString& label, const std::vector<ImageBufferPtr>& bufs) {
    static const char* chanNames[] = {"R","G","B","A"};
    for (int c = 0; c < (int)bufs.size(); ++c) {
        float sum = 0, minV = 1e9f, maxV = -1e9f;
        const float* d = bufs[c]->data();
        int n = bufs[c]->width() * bufs[c]->height();
        for (int p = 0; p < n; ++p) { sum += d[p]; if(d[p]<minV)minV=d[p]; if(d[p]>maxV)maxV=d[p]; }
        qDebug().noquote() << QString("[MainWindow] %1 Ch%2 mean=%3 min=%4 max=%5")
            .arg(label).arg(bufs.size()>1 ? chanNames[c] : "Gray")
            .arg(sum/n, 0, 'f', 6).arg(minV, 0, 'f', 6).arg(maxV, 0, 'f', 6);
    }
}

bool MainWindow::executePCLProcessOnActiveImage(const QString& processId, void* hProcess) {
    if (!m_pclBridge) return false;
    if (m_algorithmRunning) {
        QMessageBox::warning(this, "Process Execution", "Another process or algorithm is currently running. Please wait for it to complete.");
        return false;
    }

    ImageVariant activeImg = m_workspaceArea->getActiveImage();
    QString activeName = m_workspaceArea->getActiveImageName();
    if (activeName.isEmpty()) {
        QMessageBox::warning(this, "Execute Process", "No active image window to process. Open/activate an image first.");
        return false;
    }

    std::vector<ImageBufferPtr> buffers;
    if (std::holds_alternative<GrayscaleImagePtr>(activeImg)) {
        auto img = std::get<GrayscaleImagePtr>(activeImg);
        buffers.push_back(img->buffer());
    } else if (std::holds_alternative<RGBImagePtr>(activeImg)) {
        auto img = std::get<RGBImagePtr>(activeImg);
        buffers.push_back(img->r()->buffer());
        buffers.push_back(img->g()->buffer());
        buffers.push_back(img->b()->buffer());
    }

    if (buffers.empty()) {
        QMessageBox::warning(this, "Execute Process", "No image buffers found in the active window.");
        return false;
    }

    logImageBuffersStatistics("Before", buffers);

    qDebug() << "[MainWindow] Executing PCL process" << processId << "on active image" << activeName;
    
    setProcessingState(true);
    m_algorithmRunning = true;

    // Save undo state & capture live PCL parameters before PCL process mutates the buffers in-place!
    std::map<std::string, std::string> pclParams = m_pclBridge->captureProcessParameters(processId);
    if (auto* win = m_workspaceArea->getImageWindow(activeName)) {
        win->saveUndoState(OperationRecord::makePcl(processId.toStdString(), pclParams));
    }

    // Reset and show progress bar with standard range
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->show();
    showStatusMessage(QString("Running %1...").arg(processId));

    // Snapshot pre-op buffers if active image has an enabled mask
    std::vector<ImageBufferPtr> preOpBuffers;
    GrayscaleImagePtr activeMaskImg;
    bool activeMaskInverted = false;
    {
        const std::string targetStd = activeName.toStdString();
        auto att = m_workspace.getMaskAttachment(targetStd);
        if (att && att->enabled) {
            activeMaskImg = m_workspace.getMaskImage(targetStd);
            if (activeMaskImg) {
                activeMaskInverted = att->inverted;
                preOpBuffers.reserve(buffers.size());
                for (const auto& b : buffers) {
                    preOpBuffers.push_back(ImageOperations::cloneBuffer(b));
                }
            }
        }
    }

    // Create background thread and worker
    QThread* thread = new QThread(this);
    PCLProcessWorker* worker = new PCLProcessWorker(processId, hProcess, buffers, m_pclBridge.get());
    worker->moveToThread(thread);

    // Connect progress updates
    connect(m_pclBridge.get(), &PCLBridge::progressUpdated, m_progressBar, &QProgressBar::setValue, Qt::UniqueConnection);

    // Wire up thread start and finish
    connect(thread, &QThread::started, worker, &PCLProcessWorker::run);
    connect(worker, &PCLProcessWorker::finished, this, [this, thread, worker, processId, activeName, buffers, preOpBuffers, activeMaskImg, activeMaskInverted](bool success, const QString& errorMsg) {
        // Stop thread event loop and wait for completion
        thread->quit();
        thread->wait();

        // Cleanup thread and worker
        worker->deleteLater();
        thread->deleteLater();

        // Reset UI state
        m_progressBar->hide();
        showStatusMessage("Ready");
        m_algorithmRunning = false;

        // Re-enable menu bar and inner widgets of all MDI subwindows
        setProcessingState(false);

        if (success) {
            if (activeMaskImg && preOpBuffers.size() == buffers.size()) {
                for (size_t i = 0; i < buffers.size(); ++i) {
                    ImageBufferPtr procBuf = buffers[i];
                    MaskUtils::blendBufferWithMask(preOpBuffers[i], procBuf, activeMaskImg->buffer(), activeMaskInverted);
                }
            }
            logImageBuffersStatistics("After", buffers);
            
            // Notify the UI that the image has been modified in-place, preserving stretch settings
            if (auto* win = m_workspaceArea->getImageWindow(activeName)) {
                win->notifyImageUpdated();
            }
            updateImageMenuState();
            
            showStatusMessage(QString("%1 completed successfully.").arg(processId), 5000);
        } else {
            // Roll back pre-saved undo state so failed PCL runs never corrupt buffers or pollute Undo
            if (auto* win = m_workspaceArea->getImageWindow(activeName)) {
                win->rollbackUndoState(true);
                m_workspace.registerElement(activeName.toStdString(), win->element());
            }
            updateImageMenuState();
            showStatusMessage(QString("%1 failed.").arg(processId), 5000);
            QMessageBox::critical(this, "Process Execution Error", QString("%1 execution failed. Check console for details. %2").arg(processId, errorMsg));
        }
    });

    thread->start();
    return true;
}



} // namespace blastro
