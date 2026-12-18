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
#include <QWidget>
#include <QPointer>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <vector>

namespace blastro {

class WorkspaceImageWindow;

/// Persistent MDI subwindow displaying the active image's OperationHistory,
/// allowing multi-step Undo/Redo jumping, parameter inspection, and converting
/// selected operations into a reusable workflow.
class HistoryDialog : public QWidget {
    Q_OBJECT
public:
    explicit HistoryDialog(QWidget* parent = nullptr);
    ~HistoryDialog() override = default;

    void setTargetWindow(WorkspaceImageWindow* win);
    WorkspaceImageWindow* targetWindow() const { return m_targetWindow.data(); }

public slots:
    void refresh();

signals:
    void undoRequested();
    void redoRequested();
    void jumpToCursorRequested(WorkspaceImageWindow* win, size_t targetCursor);
    void createWorkflowRequested(const QString& sourceName, const std::vector<OperationRecord>& records);

private slots:
    void onItemSelectionChanged();
    void onItemDoubleClicked(QListWidgetItem* item);
    void onCreateWorkflowClicked();
    void onExportJsonClicked();

private:
    std::vector<size_t> checkedEntryIndices() const;
    std::vector<OperationRecord> checkedRecords() const;

    QPointer<WorkspaceImageWindow> m_targetWindow;
    QLabel* m_headerLabel = nullptr;
    QListWidget* m_listWidget = nullptr;
    QPlainTextEdit* m_detailsEdit = nullptr;
    QPushButton* m_undoBtn = nullptr;
    QPushButton* m_redoBtn = nullptr;
    QPushButton* m_createWorkflowBtn = nullptr;
    QPushButton* m_exportBtn = nullptr;
};

} // namespace blastro
