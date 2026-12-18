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

#include "ui/HistoryDialog.h"
#include "ui/WorkspaceImageWindow.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QSplitter>
#include <QFileDialog>
#include <QFile>
#include <QJsonDocument>
#include <QMessageBox>
#include <QFont>
#include <QBrush>
#include <QColor>

namespace blastro {

HistoryDialog::HistoryDialog(QWidget* parent)
    : QWidget(parent) {
    setMinimumSize(360, 420);
    resize(420, 540);

    setStyleSheet(
        "QWidget { background-color: #252526; color: #dcdcdc; }"
        "QListWidget { background-color: #1e1e1e; border: 1px solid #3c3c3c; color: #dcdcdc; }"
        "QListWidget::item { padding: 4px 6px; }"
        "QListWidget::item:selected { background-color: #094771; color: #ffffff; }"
        "QPlainTextEdit { background-color: #1e1e1e; border: 1px solid #3c3c3c; color: #cccccc; font-family: monospace; font-size: 11px; }"
        "QPushButton { background-color: #3c3c3c; border: 1px solid #555555; padding: 5px 10px; color: #ffffff; border-radius: 3px; }"
        "QPushButton:hover { background-color: #4a4a4a; }"
        "QPushButton:disabled { background-color: #222222; color: #666666; border-color: #333333; }"
        "QPushButton#primaryButton { background-color: #007acc; border-color: #007acc; }"
        "QPushButton#primaryButton:hover { background-color: #008be5; }"
    );

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    mainLayout->setSpacing(6);

    m_headerLabel = new QLabel("No active image", this);
    QFont hf = m_headerLabel->font();
    hf.setBold(true);
    m_headerLabel->setFont(hf);
    mainLayout->addWidget(m_headerLabel);

    auto* hintLabel = new QLabel("Double-click an entry to jump to that state. Check steps to include in a workflow.", this);
    hintLabel->setStyleSheet("color: #999999; font-size: 11px;");
    hintLabel->setWordWrap(true);
    mainLayout->addWidget(hintLabel);

    auto* splitter = new QSplitter(Qt::Vertical, this);

    m_listWidget = new QListWidget(splitter);
    m_listWidget->setSelectionMode(QAbstractItemView::SingleSelection);
    splitter->addWidget(m_listWidget);

    m_detailsEdit = new QPlainTextEdit(splitter);
    m_detailsEdit->setReadOnly(true);
    m_detailsEdit->setPlaceholderText("Select an operation to inspect its parameters...");
    splitter->addWidget(m_detailsEdit);

    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    mainLayout->addWidget(splitter, 1);

    auto* undoRow = new QHBoxLayout();
    m_undoBtn = new QPushButton("Undo", this);
    m_redoBtn = new QPushButton("Redo", this);
    undoRow->addWidget(m_undoBtn);
    undoRow->addWidget(m_redoBtn);
    undoRow->addStretch(1);
    mainLayout->addLayout(undoRow);

    auto* wfRow = new QHBoxLayout();
    m_createWorkflowBtn = new QPushButton("Create Workflow...", this);
    m_createWorkflowBtn->setObjectName("primaryButton");
    m_exportBtn = new QPushButton("Export JSON...", this);
    wfRow->addWidget(m_createWorkflowBtn, 1);
    wfRow->addWidget(m_exportBtn);
    mainLayout->addLayout(wfRow);

    connect(m_listWidget, &QListWidget::itemSelectionChanged, this, &HistoryDialog::onItemSelectionChanged);
    connect(m_listWidget, &QListWidget::itemDoubleClicked, this, &HistoryDialog::onItemDoubleClicked);
    connect(m_undoBtn, &QPushButton::clicked, this, &HistoryDialog::undoRequested);
    connect(m_redoBtn, &QPushButton::clicked, this, &HistoryDialog::redoRequested);
    connect(m_createWorkflowBtn, &QPushButton::clicked, this, &HistoryDialog::onCreateWorkflowClicked);
    connect(m_exportBtn, &QPushButton::clicked, this, &HistoryDialog::onExportJsonClicked);

    refresh();
}

void HistoryDialog::setTargetWindow(WorkspaceImageWindow* win) {
    if (m_targetWindow == win) {
        refresh();
        return;
    }
    if (m_targetWindow) {
        disconnect(m_targetWindow, &WorkspaceImageWindow::undoRedoStateChanged, this, &HistoryDialog::refresh);
        disconnect(m_targetWindow, &QObject::destroyed, this, &HistoryDialog::refresh);
    }
    m_targetWindow = win;
    if (m_targetWindow) {
        connect(m_targetWindow, &WorkspaceImageWindow::undoRedoStateChanged, this, &HistoryDialog::refresh);
        connect(m_targetWindow, &QObject::destroyed, this, [this]() {
            m_targetWindow = nullptr;
            refresh();
        });
    }
    refresh();
}

void HistoryDialog::refresh() {
    m_listWidget->clear();
    m_detailsEdit->clear();

    if (!m_targetWindow) {
        m_headerLabel->setText("No active image");
        m_undoBtn->setEnabled(false);
        m_redoBtn->setEnabled(false);
        m_createWorkflowBtn->setEnabled(false);
        m_exportBtn->setEnabled(false);
        return;
    }

    const OperationHistory& hist = m_targetWindow->operationHistory();
    const size_t cursor = hist.cursor();
    const size_t floorCursor = m_targetWindow->snapshotFloorCursor();
    const size_t ceilingCursor = cursor + m_targetWindow->redoDepth();

    m_headerLabel->setText(QString("%1 — %2 applied op(s)")
                           .arg(m_targetWindow->name())
                           .arg(cursor));

    m_undoBtn->setEnabled(m_targetWindow->canUndo());
    m_redoBtn->setEnabled(m_targetWindow->canRedo());

    // Row 0: Initial state (cursor == 0)
    auto* initItem = new QListWidgetItem(
        cursor == 0 ? "[Initial State]  ◀ current" : "[Initial State]", m_listWidget);
    initItem->setData(Qt::UserRole, static_cast<qulonglong>(0));
    initItem->setData(Qt::UserRole + 1, false); // not an OperationRecord entry
    if (cursor == 0) {
        QFont f = initItem->font();
        f.setBold(true);
        initItem->setFont(f);
    }
    if (0 < floorCursor) {
        initItem->setForeground(QBrush(QColor("#808080")));
        initItem->setToolTip("Initial pixel snapshot is no longer in memory (loaded from disk or evicted).");
    }

    bool hasReplayableApplied = false;
    const auto& entries = hist.entries();
    for (size_t i = 0; i < entries.size(); ++i) {
        const OperationRecord& rec = entries[i];
        const size_t stateCursor = i + 1;
        const bool isApplied = (stateCursor <= cursor);
        const bool isCurrent = (stateCursor == cursor);
        const bool inSnapshotRange = (stateCursor >= floorCursor && stateCursor <= ceilingCursor);

        QString text = QString("%1. %2").arg(i + 1).arg(QString::fromStdString(rec.label));
        if (isCurrent) text += "  ◀ current";
        if (isApplied && !inSnapshotRange) text += "  (history only)";
        if (!rec.replayable) text += "  [not replayable]";

        auto* item = new QListWidgetItem(text, m_listWidget);
        item->setData(Qt::UserRole, static_cast<qulonglong>(stateCursor));
        item->setData(Qt::UserRole + 1, true);
        item->setData(Qt::UserRole + 2, static_cast<qulonglong>(i));

        if (rec.replayable) {
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(isApplied ? Qt::Checked : Qt::Unchecked);
            if (isApplied) hasReplayableApplied = true;
        }

        if (isCurrent) {
            QFont f = item->font();
            f.setBold(true);
            item->setFont(f);
            item->setForeground(QBrush(QColor("#4fc1ff")));
        } else if (!isApplied) {
            QFont f = item->font();
            f.setItalic(true);
            item->setFont(f);
            item->setForeground(QBrush(QColor("#777777")));
        } else if (!inSnapshotRange) {
            item->setForeground(QBrush(QColor("#a0a0a0")));
            item->setToolTip("History metadata preserved, but undo pixel snapshot is not in memory.");
        }
    }

    m_createWorkflowBtn->setEnabled(hasReplayableApplied);
    m_exportBtn->setEnabled(hasReplayableApplied);

    // Select the current cursor row
    int targetRow = static_cast<int>(cursor);
    if (targetRow >= 0 && targetRow < m_listWidget->count()) {
        m_listWidget->setCurrentRow(targetRow);
    }
}

void HistoryDialog::onItemSelectionChanged() {
    m_detailsEdit->clear();
    if (!m_targetWindow) return;

    auto* item = m_listWidget->currentItem();
    if (!item) return;

    bool isEntry = item->data(Qt::UserRole + 1).toBool();
    if (!isEntry) {
        m_detailsEdit->setPlainText("Initial image state before recorded operations.");
        return;
    }

    size_t idx = static_cast<size_t>(item->data(Qt::UserRole + 2).toULongLong());
    const auto& entries = m_targetWindow->operationHistory().entries();
    if (idx >= entries.size()) return;

    const OperationRecord& rec = entries[idx];
    QStringList lines;
    lines << QString("Operation: %1").arg(QString::fromStdString(rec.label));
    lines << QString("Type:      %1 (%2)").arg(QString::fromStdString(rec.kind), QString::fromStdString(rec.name));
    if (!rec.timestamp.empty()) {
        lines << QString("Timestamp: %1").arg(QString::fromStdString(rec.timestamp));
    }
    lines << QString("Replayable: %1").arg(rec.replayable ? "Yes" : "No");
    if (!rec.params.empty()) {
        lines << "";
        lines << "Parameters:";
        for (const auto& kv : rec.params) {
            lines << QString("  %1 = %2").arg(QString::fromStdString(kv.first), QString::fromStdString(kv.second));
        }
    }
    if (!rec.state.isEmpty()) {
        lines << "";
        lines << "Structured State: (attached JSON payload for exact replay)";
    }
    m_detailsEdit->setPlainText(lines.join("\n"));
}

void HistoryDialog::onItemDoubleClicked(QListWidgetItem* item) {
    if (!m_targetWindow || !item) return;
    size_t targetCursor = static_cast<size_t>(item->data(Qt::UserRole).toULongLong());
    size_t floorCursor = m_targetWindow->snapshotFloorCursor();
    size_t ceilingCursor = m_targetWindow->operationHistory().cursor() + m_targetWindow->redoDepth();
    if (targetCursor < floorCursor || targetCursor > ceilingCursor) {
        return;
    }
    emit jumpToCursorRequested(m_targetWindow.data(), targetCursor);
}

std::vector<size_t> HistoryDialog::checkedEntryIndices() const {
    std::vector<size_t> out;
    for (int r = 0; r < m_listWidget->count(); ++r) {
        QListWidgetItem* item = m_listWidget->item(r);
        if (!item || !item->data(Qt::UserRole + 1).toBool()) continue;
        if ((item->flags() & Qt::ItemIsUserCheckable) && item->checkState() == Qt::Checked) {
            out.push_back(static_cast<size_t>(item->data(Qt::UserRole + 2).toULongLong()));
        }
    }
    return out;
}

std::vector<OperationRecord> HistoryDialog::checkedRecords() const {
    std::vector<OperationRecord> out;
    if (!m_targetWindow) return out;
    const auto& entries = m_targetWindow->operationHistory().entries();
    for (size_t idx : checkedEntryIndices()) {
        if (idx < entries.size() && entries[idx].replayable) {
            out.push_back(entries[idx]);
        }
    }
    return out;
}

void HistoryDialog::onCreateWorkflowClicked() {
    if (!m_targetWindow) return;
    auto recs = checkedRecords();
    if (recs.empty()) {
        QMessageBox::information(this, "Create Workflow", "Check at least one replayable operation to include in the workflow.");
        return;
    }
    emit createWorkflowRequested(m_targetWindow->name(), recs);
}

void HistoryDialog::onExportJsonClicked() {
    if (!m_targetWindow) return;
    auto indices = checkedEntryIndices();
    if (indices.empty()) {
        QMessageBox::information(this, "Export Workflow", "Check at least one replayable operation to export.");
        return;
    }

    QString defaultName = m_targetWindow->name() + "_workflow.blworkflow.json";
    QString path = QFileDialog::getSaveFileName(this, "Export Workflow JSON", defaultName,
                                                "BLastro Workflows (*.blworkflow.json *.json);;All Files (*)");
    if (path.isEmpty()) return;

    WorkflowExportOptions opts;
    opts.workflowName = m_targetWindow->name() + " Workflow";
    opts.targetMode = WorkflowExportOptions::TargetMode::SingleWorkspace;
    opts.singleTarget = ""; // Emit "${item}" template so it's reusable
    QJsonObject wf = m_targetWindow->operationHistory().toWorkflowJson(opts, indices);

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, "Export Workflow", "Failed to write workflow file.");
        return;
    }
    f.write(QJsonDocument(wf).toJson(QJsonDocument::Indented));
    f.close();
}

} // namespace blastro
