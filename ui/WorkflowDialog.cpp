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

#include "ui/WorkflowDialog.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QSplitter>
#include <QHeaderView>
#include <QFileDialog>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QJsonArray>
#include <QMessageBox>
#include <algorithm>

namespace blastro {

WorkflowDialog::WorkflowDialog(WorkspaceRegistry& workspace, QWidget* parent)
    : QWidget(parent), m_workspace(workspace) {
    setMinimumSize(560, 560);
    resize(660, 680);

    setStyleSheet(
        "QWidget { background-color: #252526; color: #dcdcdc; }"
        "QLineEdit, QComboBox, QListWidget, QTableWidget { background-color: #1e1e1e; border: 1px solid #3c3c3c; color: #dcdcdc; padding: 3px; }"
        "QHeaderView::section { background-color: #2d2d30; color: #dcdcdc; border: 1px solid #3c3c3c; padding: 4px; }"
        "QTabWidget::pane { border: 1px solid #3c3c3c; background-color: #252526; }"
        "QTabBar::tab { background-color: #2d2d30; color: #cccccc; padding: 6px 12px; border: 1px solid #3c3c3c; }"
        "QTabBar::tab:selected { background-color: #1e1e1e; color: #ffffff; border-bottom-color: #1e1e1e; }"
        "QPushButton { background-color: #3c3c3c; border: 1px solid #555555; padding: 5px 10px; color: #ffffff; border-radius: 3px; }"
        "QPushButton:hover { background-color: #4a4a4a; }"
        "QPushButton:disabled { background-color: #222222; color: #666666; border-color: #333333; }"
        "QPushButton#primaryButton { background-color: #007acc; border-color: #007acc; }"
        "QPushButton#primaryButton:hover { background-color: #008be5; }"
    );

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(10, 10, 10, 10);
    mainLayout->setSpacing(8);

    // Header row: workflow name + load/save
    auto* topRow = new QHBoxLayout();
    topRow->addWidget(new QLabel("Workflow Name:", this));
    m_nameEdit = new QLineEdit("Recorded Workflow", this);
    topRow->addWidget(m_nameEdit, 1);
    m_loadBtn = new QPushButton("Load JSON...", this);
    m_saveBtn = new QPushButton("Save JSON...", this);
    topRow->addWidget(m_loadBtn);
    topRow->addWidget(m_saveBtn);
    mainLayout->addLayout(topRow);

    // Steps + Parameter editor splitter
    auto* stepsSplitter = new QSplitter(Qt::Horizontal, this);

    auto* leftPane = new QWidget(stepsSplitter);
    auto* leftLayout = new QVBoxLayout(leftPane);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addWidget(new QLabel("Operations:", leftPane));
    m_stepsList = new QListWidget(leftPane);
    leftLayout->addWidget(m_stepsList, 1);

    auto* stepBtns = new QHBoxLayout();
    m_upBtn = new QPushButton("Up", leftPane);
    m_downBtn = new QPushButton("Down", leftPane);
    m_removeBtn = new QPushButton("Remove", leftPane);
    m_clearBtn = new QPushButton("Clear", leftPane);
    stepBtns->addWidget(m_upBtn);
    stepBtns->addWidget(m_downBtn);
    stepBtns->addWidget(m_removeBtn);
    stepBtns->addWidget(m_clearBtn);
    leftLayout->addLayout(stepBtns);

    auto* rightPane = new QWidget(stepsSplitter);
    auto* rightLayout = new QVBoxLayout(rightPane);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(new QLabel("Selected Step Parameters:", rightPane));
    m_paramsTable = new QTableWidget(0, 2, rightPane);
    m_paramsTable->setHorizontalHeaderLabels({"Parameter", "Value"});
    m_paramsTable->horizontalHeader()->setStretchLastSection(true);
    m_paramsTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_paramsTable->verticalHeader()->setVisible(false);
    rightLayout->addWidget(m_paramsTable, 1);

    stepsSplitter->addWidget(leftPane);
    stepsSplitter->addWidget(rightPane);
    stepsSplitter->setStretchFactor(0, 1);
    stepsSplitter->setStretchFactor(1, 1);
    mainLayout->addWidget(stepsSplitter, 3);

    // Target Tabs
    m_targetTabs = new QTabWidget(this);

    // Tab 0: Single Workspace Image
    {
        auto* tab = new QWidget(m_targetTabs);
        auto* form = new QFormLayout(tab);
        m_singleTargetCombo = new QComboBox(tab);
        form->addRow("Target Image:", m_singleTargetCombo);
        m_singleInPlaceChk = new QCheckBox("Apply in-place (uncheck to clone with suffix)", tab);
        m_singleInPlaceChk->setChecked(true);
        form->addRow("", m_singleInPlaceChk);
        m_singleSuffixEdit = new QLineEdit("_proc", tab);
        m_singleSuffixEdit->setEnabled(false);
        connect(m_singleInPlaceChk, &QCheckBox::toggled, m_singleSuffixEdit, [this](bool checked) {
            m_singleSuffixEdit->setEnabled(!checked);
        });
        form->addRow("Output Suffix:", m_singleSuffixEdit);
        m_targetTabs->addTab(tab, "Single Image");
    }

    // Tab 1: Multiple Workspace Images
    {
        auto* tab = new QWidget(m_targetTabs);
        auto* lay = new QVBoxLayout(tab);
        m_multiTargetList = new QListWidget(tab);
        lay->addWidget(m_multiTargetList, 1);
        auto* selRow = new QHBoxLayout();
        auto* selAllBtn = new QPushButton("Select All", tab);
        auto* selNoneBtn = new QPushButton("Select None", tab);
        connect(selAllBtn, &QPushButton::clicked, this, [this]() {
            for (int i = 0; i < m_multiTargetList->count(); ++i)
                m_multiTargetList->item(i)->setCheckState(Qt::Checked);
        });
        connect(selNoneBtn, &QPushButton::clicked, this, [this]() {
            for (int i = 0; i < m_multiTargetList->count(); ++i)
                m_multiTargetList->item(i)->setCheckState(Qt::Unchecked);
        });
        selRow->addWidget(selAllBtn);
        selRow->addWidget(selNoneBtn);
        selRow->addStretch(1);
        lay->addLayout(selRow);

        auto* optRow = new QHBoxLayout();
        m_multiInPlaceChk = new QCheckBox("Apply in-place", tab);
        m_multiInPlaceChk->setChecked(false);
        m_multiSuffixEdit = new QLineEdit("_proc", tab);
        connect(m_multiInPlaceChk, &QCheckBox::toggled, m_multiSuffixEdit, [this](bool checked) {
            m_multiSuffixEdit->setEnabled(!checked);
        });
        optRow->addWidget(m_multiInPlaceChk);
        optRow->addWidget(new QLabel("Suffix:", tab));
        optRow->addWidget(m_multiSuffixEdit);
        lay->addLayout(optRow);
        m_targetTabs->addTab(tab, "Multiple Images");
    }

    // Tab 2: Workspace ImageBatch
    {
        auto* tab = new QWidget(m_targetTabs);
        auto* form = new QFormLayout(tab);
        m_batchCombo = new QComboBox(tab);
        form->addRow("Workspace Batch:", m_batchCombo);
        m_batchInPlaceChk = new QCheckBox("Update batch in-place (uncheck to create new batch)", tab);
        m_batchInPlaceChk->setChecked(false);
        form->addRow("", m_batchInPlaceChk);
        m_batchSuffixEdit = new QLineEdit("_proc", tab);
        form->addRow("Output Suffix:", m_batchSuffixEdit);

        auto* dirRow = new QHBoxLayout();
        m_batchOutDirEdit = new QLineEdit(tab);
        m_batchOutDirEdit->setPlaceholderText("(Optional) Also export processed frames to folder...");
        auto* browseBtn = new QPushButton("Browse...", tab);
        connect(browseBtn, &QPushButton::clicked, this, &WorkflowDialog::onBrowseBatchOutDir);
        dirRow->addWidget(m_batchOutDirEdit, 1);
        dirRow->addWidget(browseBtn);
        form->addRow("Export Folder:", dirRow);

        m_batchFormatCombo = new QComboBox(tab);
        m_batchFormatCombo->addItems({"fits", "tif", "png", "jpg", "xisf"});
        form->addRow("Export Format:", m_batchFormatCombo);
        m_targetTabs->addTab(tab, "Image Batch");
    }

    // Tab 3: Files on Disk
    {
        auto* tab = new QWidget(m_targetTabs);
        auto* lay = new QVBoxLayout(tab);
        m_diskFilesList = new QListWidget(tab);
        m_diskFilesList->setSelectionMode(QAbstractItemView::ExtendedSelection);
        lay->addWidget(m_diskFilesList, 1);

        auto* fileBtns = new QHBoxLayout();
        auto* addFilesBtn = new QPushButton("Add Files...", tab);
        auto* addFolderBtn = new QPushButton("Add Folder...", tab);
        auto* remFilesBtn = new QPushButton("Remove", tab);
        auto* clrFilesBtn = new QPushButton("Clear", tab);
        connect(addFilesBtn, &QPushButton::clicked, this, &WorkflowDialog::onAddDiskFiles);
        connect(addFolderBtn, &QPushButton::clicked, this, &WorkflowDialog::onAddDiskFolder);
        connect(remFilesBtn, &QPushButton::clicked, this, &WorkflowDialog::onRemoveDiskFiles);
        connect(clrFilesBtn, &QPushButton::clicked, m_diskFilesList, &QListWidget::clear);
        fileBtns->addWidget(addFilesBtn);
        fileBtns->addWidget(addFolderBtn);
        fileBtns->addWidget(remFilesBtn);
        fileBtns->addWidget(clrFilesBtn);
        fileBtns->addStretch(1);
        lay->addLayout(fileBtns);

        auto* outRow = new QHBoxLayout();
        outRow->addWidget(new QLabel("Output Dir:", tab));
        m_diskOutDirEdit = new QLineEdit(tab);
        m_diskOutDirEdit->setPlaceholderText("(Same folder as each input file)");
        auto* browseBtn = new QPushButton("Browse...", tab);
        connect(browseBtn, &QPushButton::clicked, this, &WorkflowDialog::onBrowseDiskOutDir);
        outRow->addWidget(m_diskOutDirEdit, 1);
        outRow->addWidget(browseBtn);
        lay->addLayout(outRow);

        auto* fmtRow = new QHBoxLayout();
        fmtRow->addWidget(new QLabel("Suffix:", tab));
        m_diskSuffixEdit = new QLineEdit("_proc", tab);
        fmtRow->addWidget(m_diskSuffixEdit);
        fmtRow->addWidget(new QLabel("Format:", tab));
        m_diskFormatCombo = new QComboBox(tab);
        m_diskFormatCombo->addItems({"fits", "xisf", "png"});
        fmtRow->addWidget(m_diskFormatCombo);
        lay->addLayout(fmtRow);
        m_targetTabs->addTab(tab, "Files on Disk");
    }

    mainLayout->addWidget(m_targetTabs, 2);

    // Bottom Run / Cancel bar
    auto* bottomRow = new QHBoxLayout();
    m_statusLabel = new QLabel("Ready", this);
    m_statusLabel->setStyleSheet("color: #aaaaaa;");
    m_runBtn = new QPushButton("Run Workflow", this);
    m_runBtn->setObjectName("primaryButton");
    m_cancelBtn = new QPushButton("Cancel", this);
    m_cancelBtn->setEnabled(false);
    bottomRow->addWidget(m_statusLabel, 1);
    bottomRow->addWidget(m_cancelBtn);
    bottomRow->addWidget(m_runBtn);
    mainLayout->addLayout(bottomRow);

    connect(m_stepsList, &QListWidget::itemSelectionChanged, this, &WorkflowDialog::onStepSelectionChanged);
    connect(m_paramsTable, &QTableWidget::cellChanged, this, &WorkflowDialog::onParamCellChanged);
    connect(m_upBtn, &QPushButton::clicked, this, &WorkflowDialog::onMoveUp);
    connect(m_downBtn, &QPushButton::clicked, this, &WorkflowDialog::onMoveDown);
    connect(m_removeBtn, &QPushButton::clicked, this, &WorkflowDialog::onRemoveStep);
    connect(m_clearBtn, &QPushButton::clicked, this, &WorkflowDialog::onClearSteps);
    connect(m_loadBtn, &QPushButton::clicked, this, &WorkflowDialog::onLoadJson);
    connect(m_saveBtn, &QPushButton::clicked, this, &WorkflowDialog::onSaveJson);
    connect(m_runBtn, &QPushButton::clicked, this, &WorkflowDialog::onRunClicked);
    connect(m_cancelBtn, &QPushButton::clicked, this, &WorkflowDialog::cancelWorkflowRequested);

    refreshWorkspaceElements();
}

void WorkflowDialog::setOperations(const QString& workflowName, const std::vector<OperationRecord>& records) {
    if (!workflowName.isEmpty()) {
        m_nameEdit->setText(workflowName);
    }
    m_records = records;
    rebuildStepsList(m_records.empty() ? -1 : 0);
    refreshWorkspaceElements();
}

void WorkflowDialog::refreshWorkspaceElements() {
    QString prevSingle = m_singleTargetCombo->currentText();
    QString prevBatch = m_batchCombo->currentText();

    QSet<QString> prevCheckedMulti;
    for (int i = 0; i < m_multiTargetList->count(); ++i) {
        if (m_multiTargetList->item(i)->checkState() == Qt::Checked) {
            prevCheckedMulti.insert(m_multiTargetList->item(i)->text());
        }
    }

    m_singleTargetCombo->clear();
    m_multiTargetList->clear();
    m_batchCombo->clear();

    for (const std::string& stdName : m_workspace.elementNames()) {
        QString qName = QString::fromStdString(stdName);
        if (qName.startsWith("__wf_")) continue;
        WorkspaceElement elem = m_workspace.getElement(stdName);
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            m_singleTargetCombo->addItem(qName);
            auto* item = new QListWidgetItem(qName, m_multiTargetList);
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(prevCheckedMulti.contains(qName) ? Qt::Checked : Qt::Unchecked);
        } else if (std::holds_alternative<ImageBatchPtr>(elem)) {
            m_batchCombo->addItem(qName);
        }
    }

    int sIdx = m_singleTargetCombo->findText(prevSingle);
    if (sIdx >= 0) m_singleTargetCombo->setCurrentIndex(sIdx);
    int bIdx = m_batchCombo->findText(prevBatch);
    if (bIdx >= 0) m_batchCombo->setCurrentIndex(bIdx);
}

void WorkflowDialog::setRunningState(bool running, const QString& statusText) {
    m_runBtn->setEnabled(!running);
    m_cancelBtn->setEnabled(running);
    if (!statusText.isEmpty()) {
        m_statusLabel->setText(statusText);
    } else if (!running) {
        m_statusLabel->setText("Ready");
    }
}

void WorkflowDialog::rebuildStepsList(int selectRow) {
    m_stepsList->clear();
    for (size_t i = 0; i < m_records.size(); ++i) {
        const auto& rec = m_records[i];
        QString txt = QString("%1. %2  [%3]")
                          .arg(i + 1)
                          .arg(QString::fromStdString(rec.label))
                          .arg(QString::fromStdString(rec.kind));
        m_stepsList->addItem(txt);
    }
    if (selectRow >= 0 && selectRow < m_stepsList->count()) {
        m_stepsList->setCurrentRow(selectRow);
    } else {
        onStepSelectionChanged();
    }
}

void WorkflowDialog::onStepSelectionChanged() {
    m_updatingParamsTable = true;
    m_paramsTable->setRowCount(0);

    int row = m_stepsList->currentRow();
    bool valid = (row >= 0 && static_cast<size_t>(row) < m_records.size());
    m_upBtn->setEnabled(valid && row > 0);
    m_downBtn->setEnabled(valid && row + 1 < static_cast<int>(m_records.size()));
    m_removeBtn->setEnabled(valid);

    if (valid) {
        const auto& rec = m_records[static_cast<size_t>(row)];
        int r = 0;
        for (const auto& kv : rec.params) {
            m_paramsTable->insertRow(r);
            auto* kItem = new QTableWidgetItem(QString::fromStdString(kv.first));
            kItem->setFlags(kItem->flags() & ~Qt::ItemIsEditable);
            auto* vItem = new QTableWidgetItem(QString::fromStdString(kv.second));
            m_paramsTable->setItem(r, 0, kItem);
            m_paramsTable->setItem(r, 1, vItem);
            ++r;
        }
    }
    m_updatingParamsTable = false;
}

void WorkflowDialog::onParamCellChanged(int row, int col) {
    if (m_updatingParamsTable || col != 1) return;
    int stepRow = m_stepsList->currentRow();
    if (stepRow < 0 || static_cast<size_t>(stepRow) >= m_records.size()) return;
    auto* kItem = m_paramsTable->item(row, 0);
    auto* vItem = m_paramsTable->item(row, 1);
    if (!kItem || !vItem) return;

    auto& rec = m_records[static_cast<size_t>(stepRow)];
    rec.params[kItem->text().toStdString()] = vItem->text().toStdString();
    rec.label = OperationRecord::buildDefaultLabel(rec.kind, rec.name, rec.params);
    if (auto* listItem = m_stepsList->item(stepRow)) {
        listItem->setText(QString("%1. %2  [%3]")
                          .arg(stepRow + 1)
                          .arg(QString::fromStdString(rec.label))
                          .arg(QString::fromStdString(rec.kind)));
    }
}

void WorkflowDialog::onMoveUp() {
    int row = m_stepsList->currentRow();
    if (row <= 0 || static_cast<size_t>(row) >= m_records.size()) return;
    std::swap(m_records[static_cast<size_t>(row)], m_records[static_cast<size_t>(row - 1)]);
    rebuildStepsList(row - 1);
}

void WorkflowDialog::onMoveDown() {
    int row = m_stepsList->currentRow();
    if (row < 0 || static_cast<size_t>(row + 1) >= m_records.size()) return;
    std::swap(m_records[static_cast<size_t>(row)], m_records[static_cast<size_t>(row + 1)]);
    rebuildStepsList(row + 1);
}

void WorkflowDialog::onRemoveStep() {
    int row = m_stepsList->currentRow();
    if (row < 0 || static_cast<size_t>(row) >= m_records.size()) return;
    m_records.erase(m_records.begin() + row);
    int nextRow = std::min(row, static_cast<int>(m_records.size()) - 1);
    rebuildStepsList(nextRow);
}

void WorkflowDialog::onClearSteps() {
    m_records.clear();
    rebuildStepsList(-1);
}

std::vector<OperationRecord> WorkflowDialog::parseRecordsFromWorkflowJson(const QJsonObject& wf) {
    std::vector<OperationRecord> out;
    std::function<void(const QJsonArray&)> walk = [&](const QJsonArray& arr) {
        for (const QJsonValue& v : arr) {
            if (!v.isObject()) continue;
            QJsonObject s = v.toObject();
            QString type = s.value("type").toString().toLower().trimmed();
            if (type == "foreach" || type == "batch_apply") {
                walk(s.value("steps").toArray());
                continue;
            }
            if (type == "algorithm") {
                std::string name = s.value("name").toString().toStdString();
                std::map<std::string, std::string> params;
                QJsonObject state;
                QJsonObject pObj = s.value("params").toObject();
                for (auto it = pObj.begin(); it != pObj.end(); ++it) {
                    if (it.key() == "stretch_state" && it.value().isString()) {
                        QJsonDocument sd = QJsonDocument::fromJson(it.value().toString().toUtf8());
                        if (sd.isObject()) state = sd.object();
                    } else {
                        params[it.key().toStdString()] = it.value().toVariant().toString().toStdString();
                    }
                }
                out.push_back(OperationRecord::makeAlgorithm(name, params, state));
            } else if (type == "pcl") {
                std::string proc = s.value("process").toString().toStdString();
                std::map<std::string, std::string> params;
                QJsonObject pObj = s.value("params").toObject();
                for (auto it = pObj.begin(); it != pObj.end(); ++it) {
                    params[it.key().toStdString()] = it.value().toVariant().toString().toStdString();
                }
                out.push_back(OperationRecord::makePcl(proc, params));
            } else if (type == "image_op") {
                std::string op = s.value("op").toString().toStdString();
                if (op == "clone") continue;
                std::map<std::string, std::string> params;
                QJsonObject pObj = s.value("params").toObject();
                for (auto it = pObj.begin(); it != pObj.end(); ++it) {
                    params[it.key().toStdString()] = it.value().toVariant().toString().toStdString();
                }
                out.push_back(OperationRecord::makeImageOp(op, params));
            }
        }
    };
    walk(wf.value("steps").toArray());
    return out;
}

void WorkflowDialog::onLoadJson() {
    QString path = QFileDialog::getOpenFileName(this, "Load Workflow JSON", QString(),
                                                "BLastro Workflows (*.blworkflow.json *.json);;All Files (*)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, "Load Workflow", "Cannot open workflow file.");
        return;
    }
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        QMessageBox::warning(this, "Load Workflow", "Invalid JSON: " + err.errorString());
        return;
    }

    QJsonObject wf = doc.object();
    auto recs = parseRecordsFromWorkflowJson(wf);
    if (recs.empty()) {
        QMessageBox::information(this, "Load Workflow", "No editable algorithm/PCL/image_op steps found in this workflow.");
        return;
    }
    setOperations(wf.value("name").toString("Loaded Workflow"), recs);
}

void WorkflowDialog::onSaveJson() {
    QString err;
    QJsonObject wf = buildWorkflowJson(&err);
    if (wf.isEmpty()) {
        // Fallback: export template workflow even if no target is currently selected
        OperationHistory tmp;
        for (const auto& r : m_records) tmp.push(r);
        WorkflowExportOptions opts;
        opts.workflowName = m_nameEdit->text().trimmed();
        opts.targetMode = WorkflowExportOptions::TargetMode::SingleWorkspace;
        opts.singleTarget = "";
        wf = tmp.toWorkflowJson(opts);
    }

    QString path = QFileDialog::getSaveFileName(this, "Save Workflow JSON", "workflow.blworkflow.json",
                                                "BLastro Workflows (*.blworkflow.json *.json);;All Files (*)");
    if (path.isEmpty()) return;

    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::warning(this, "Save Workflow", "Failed to write workflow file.");
        return;
    }
    f.write(QJsonDocument(wf).toJson(QJsonDocument::Indented));
    f.close();
}

void WorkflowDialog::onAddDiskFiles() {
    QStringList files = QFileDialog::getOpenFileNames(
        this, "Select Input Images", QString(),
        "Astro Images (*.fits *.fit *.fts *.xisf *.tif *.tiff *.png *.jpg);;All Files (*)");
    for (const QString& f : files) {
        if (m_diskFilesList->findItems(f, Qt::MatchExactly).isEmpty()) {
            m_diskFilesList->addItem(f);
        }
    }
}

void WorkflowDialog::onAddDiskFolder() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Folder of Images");
    if (dir.isEmpty()) return;
    QStringList filters = {"*.fits", "*.fit", "*.fts", "*.xisf", "*.tif", "*.tiff", "*.png"};
    QDirIterator it(dir, filters, QDir::Files);
    while (it.hasNext()) {
        QString f = it.next();
        if (m_diskFilesList->findItems(f, Qt::MatchExactly).isEmpty()) {
            m_diskFilesList->addItem(f);
        }
    }
}

void WorkflowDialog::onRemoveDiskFiles() {
    for (QListWidgetItem* item : m_diskFilesList->selectedItems()) {
        delete item;
    }
}

void WorkflowDialog::onBrowseDiskOutDir() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Output Directory");
    if (!dir.isEmpty()) m_diskOutDirEdit->setText(dir);
}

void WorkflowDialog::onBrowseBatchOutDir() {
    QString dir = QFileDialog::getExistingDirectory(this, "Select Batch Export Directory");
    if (!dir.isEmpty()) m_batchOutDirEdit->setText(dir);
}

QJsonObject WorkflowDialog::buildWorkflowJson(QString* errorOut) const {
    if (m_records.empty()) {
        if (errorOut) *errorOut = "Workflow has no operations.";
        return QJsonObject();
    }

    OperationHistory tmp;
    for (const auto& r : m_records) tmp.push(r);

    WorkflowExportOptions opts;
    opts.workflowName = m_nameEdit->text().trimmed().isEmpty() ? "Workflow" : m_nameEdit->text().trimmed();

    int tab = m_targetTabs->currentIndex();
    if (tab == 0) {
        QString target = m_singleTargetCombo->currentText().trimmed();
        if (target.isEmpty()) {
            if (errorOut) *errorOut = "Select a target workspace image.";
            return QJsonObject();
        }
        opts.targetMode = WorkflowExportOptions::TargetMode::SingleWorkspace;
        opts.singleTarget = target;
        opts.inPlace = m_singleInPlaceChk->isChecked();
        opts.outputSuffix = m_singleSuffixEdit->text().trimmed();
    } else if (tab == 1) {
        QStringList targets;
        for (int i = 0; i < m_multiTargetList->count(); ++i) {
            if (m_multiTargetList->item(i)->checkState() == Qt::Checked) {
                targets << m_multiTargetList->item(i)->text();
            }
        }
        if (targets.isEmpty()) {
            if (errorOut) *errorOut = "Check at least one workspace image.";
            return QJsonObject();
        }
        opts.targetMode = WorkflowExportOptions::TargetMode::MultiWorkspace;
        opts.workspaceTargets = targets;
        opts.inPlace = m_multiInPlaceChk->isChecked();
        opts.outputSuffix = m_multiSuffixEdit->text().trimmed();
    } else if (tab == 2) {
        QString batch = m_batchCombo->currentText().trimmed();
        if (batch.isEmpty()) {
            if (errorOut) *errorOut = "Select a workspace ImageBatch.";
            return QJsonObject();
        }
        opts.targetMode = WorkflowExportOptions::TargetMode::WorkspaceBatch;
        opts.batchName = batch;
        opts.inPlace = m_batchInPlaceChk->isChecked();
        opts.outputSuffix = m_batchSuffixEdit->text().trimmed();
        opts.outputDir = m_batchOutDirEdit->text().trimmed();
        opts.outputFormat = m_batchFormatCombo->currentText();
    } else {
        QStringList files;
        for (int i = 0; i < m_diskFilesList->count(); ++i) {
            files << m_diskFilesList->item(i)->text();
        }
        if (files.isEmpty()) {
            if (errorOut) *errorOut = "Add at least one input file on disk.";
            return QJsonObject();
        }
        opts.targetMode = WorkflowExportOptions::TargetMode::DiskFiles;
        opts.diskInputFiles = files;
        opts.outputDir = m_diskOutDirEdit->text().trimmed();
        opts.outputSuffix = m_diskSuffixEdit->text().trimmed();
        opts.outputFormat = m_diskFormatCombo->currentText();
    }

    return tmp.toWorkflowJson(opts);
}

void WorkflowDialog::onRunClicked() {
    QString err;
    QJsonObject wf = buildWorkflowJson(&err);
    if (wf.isEmpty()) {
        QMessageBox::warning(this, "Run Workflow", err);
        return;
    }
    emit runWorkflowRequested(wf);
}

} // namespace blastro
