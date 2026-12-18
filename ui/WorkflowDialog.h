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

#include "core/OperationHistory.h"
#include "core/WorkspaceRegistry.h"
#include <QWidget>
#include <QLineEdit>
#include <QListWidget>
#include <QTableWidget>
#include <QTabWidget>
#include <QComboBox>
#include <QCheckBox>
#include <QPushButton>
#include <QLabel>
#include <QJsonObject>
#include <vector>

namespace blastro {

/// Persistent MDI subwindow for inspecting, editing, saving/loading, and running
/// OperationRecord-based workflows on a single workspace image, multiple workspace
/// images, a workspace ImageBatch, or a list/folder of files on disk.
class WorkflowDialog : public QWidget {
    Q_OBJECT
public:
    explicit WorkflowDialog(WorkspaceRegistry& workspace, QWidget* parent = nullptr);
    ~WorkflowDialog() override = default;

    void setOperations(const QString& workflowName, const std::vector<OperationRecord>& records);
    void refreshWorkspaceElements();
    void setRunningState(bool running, const QString& statusText = QString());

signals:
    void runWorkflowRequested(const QJsonObject& workflowSpec);
    void cancelWorkflowRequested();

private slots:
    void onStepSelectionChanged();
    void onParamCellChanged(int row, int col);
    void onMoveUp();
    void onMoveDown();
    void onRemoveStep();
    void onClearSteps();
    void onLoadJson();
    void onSaveJson();
    void onAddDiskFiles();
    void onAddDiskFolder();
    void onRemoveDiskFiles();
    void onBrowseDiskOutDir();
    void onBrowseBatchOutDir();
    void onRunClicked();

private:
    void rebuildStepsList(int selectRow = -1);
    QJsonObject buildWorkflowJson(QString* errorOut = nullptr) const;
    static std::vector<OperationRecord> parseRecordsFromWorkflowJson(const QJsonObject& wf);

    WorkspaceRegistry& m_workspace;
    std::vector<OperationRecord> m_records;
    bool m_updatingParamsTable = false;

    QLineEdit* m_nameEdit = nullptr;
    QListWidget* m_stepsList = nullptr;
    QTableWidget* m_paramsTable = nullptr;

    QPushButton* m_upBtn = nullptr;
    QPushButton* m_downBtn = nullptr;
    QPushButton* m_removeBtn = nullptr;
    QPushButton* m_clearBtn = nullptr;
    QPushButton* m_loadBtn = nullptr;
    QPushButton* m_saveBtn = nullptr;

    QTabWidget* m_targetTabs = nullptr;

    // Tab 0: Single Workspace Image
    QComboBox* m_singleTargetCombo = nullptr;
    QCheckBox* m_singleInPlaceChk = nullptr;
    QLineEdit* m_singleSuffixEdit = nullptr;

    // Tab 1: Multiple Workspace Images
    QListWidget* m_multiTargetList = nullptr;
    QCheckBox* m_multiInPlaceChk = nullptr;
    QLineEdit* m_multiSuffixEdit = nullptr;

    // Tab 2: Workspace ImageBatch
    QComboBox* m_batchCombo = nullptr;
    QCheckBox* m_batchInPlaceChk = nullptr;
    QLineEdit* m_batchSuffixEdit = nullptr;
    QLineEdit* m_batchOutDirEdit = nullptr;
    QComboBox* m_batchFormatCombo = nullptr;

    // Tab 3: Disk Files
    QListWidget* m_diskFilesList = nullptr;
    QLineEdit* m_diskOutDirEdit = nullptr;
    QLineEdit* m_diskSuffixEdit = nullptr;
    QComboBox* m_diskFormatCombo = nullptr;

    QLabel* m_statusLabel = nullptr;
    QPushButton* m_runBtn = nullptr;
    QPushButton* m_cancelBtn = nullptr;
};

} // namespace blastro
