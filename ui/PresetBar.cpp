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

#include "ui/PresetBar.h"
#include "core/Logger.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonDocument>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTableWidget>
#include <QToolButton>
#include <QVBoxLayout>

namespace blastro {

PresetBar::PresetBar(const std::string& targetType,
                     const std::string& targetId,
                     CaptureFn captureFn,
                     ApplyFn applyFn,
                     ResetFn resetFn,
                     QWidget* parent)
    : QWidget(parent)
    , m_targetType(targetType)
    , m_targetId(targetId)
    , m_captureFn(std::move(captureFn))
    , m_applyFn(std::move(applyFn))
    , m_resetFn(std::move(resetFn)) {

    setObjectName("PresetBar");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 4);
    outer->setSpacing(4);

    auto* row = new QHBoxLayout();
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(4);

    auto* lbl = new QLabel("Preset:", this);
    lbl->setStyleSheet("color: #aaaaaa; font-size: 11px;");
    row->addWidget(lbl);

    m_combo = new QComboBox(this);
    m_combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_combo->setMinimumWidth(140);
    m_combo->setToolTip("Select a saved preset for this tool");
    row->addWidget(m_combo, 1);

    m_saveBtn = new QPushButton("Save", this);
    m_saveBtn->setFixedHeight(24);
    m_saveBtn->setToolTip("Save current settings to the active preset (or create a new preset)");
    row->addWidget(m_saveBtn);

    m_moreBtn = new QToolButton(this);
    m_moreBtn->setText("...");
    m_moreBtn->setFixedSize(26, 24);
    m_moreBtn->setPopupMode(QToolButton::InstantPopup);
    m_moreBtn->setToolTip("Preset actions");

    auto* menu = new QMenu(m_moreBtn);
    menu->addAction("Save As New Preset...", this, &PresetBar::onSaveAsClicked);
    menu->addAction("Rename Preset...", this, &PresetBar::onRenameClicked);
    menu->addAction("Delete Preset", this, &PresetBar::onDeleteClicked);
    menu->addAction("Copy Between Project / Global", this, &PresetBar::onCopyScopeClicked);
    menu->addSeparator();
    menu->addAction("Reset to Defaults", this, &PresetBar::onResetDefaultsClicked);
    menu->addAction("Copy as Workflow Step JSON", this, &PresetBar::onCopyWorkflowStepJson);
    m_moreBtn->setMenu(menu);
    row->addWidget(m_moreBtn);

    outer->addLayout(row);

    auto* divider = new QFrame(this);
    divider->setFrameShape(QFrame::HLine);
    divider->setStyleSheet("color: #3a3a3a;");
    outer->addWidget(divider);

    connect(m_combo, QOverload<int>::of(&QComboBox::activated), this, &PresetBar::onComboActivated);
    connect(m_saveBtn, &QPushButton::clicked, this, &PresetBar::onSaveClicked);
    connect(&PresetRegistry::instance(), &PresetRegistry::presetsChanged,
            this, [this](const QString& tType, const QString& tId) {
                if (tType.isEmpty() ||
                    (tType.toStdString() == m_targetType && tId.toStdString() == m_targetId)) {
                    refreshPresets();
                }
            });

    refreshPresets();
}

void PresetBar::captureDefaultSnapshot() {
    if (!m_captureFn) return;
    auto snap = m_captureFn();
    m_defaultParams = std::move(snap.first);
    m_defaultState = std::move(snap.second);
    m_hasDefaultSnapshot = true;
}

void PresetBar::refreshPresets() {
    std::string prevName;
    PresetScope prevScope = PresetScope::Global;
    bool hadSel = currentSelection(prevName, prevScope);

    m_updatingCombo = true;
    m_combo->clear();
    m_combo->addItem("(Default)");
    m_combo->setItemData(0, "", Qt::UserRole);

    auto presets = PresetRegistry::instance().presetsForTarget(m_targetType, m_targetId);
    int restoreIdx = 0;
    for (const auto& p : presets) {
        QString label = (p.scope == PresetScope::Project)
                            ? QString("[Project] %1").arg(QString::fromStdString(p.name))
                            : QString::fromStdString(p.name);
        int idx = m_combo->count();
        m_combo->addItem(label);
        m_combo->setItemData(idx, QString::fromStdString(p.name), Qt::UserRole);
        m_combo->setItemData(idx, static_cast<int>(p.scope), Qt::UserRole + 1);
        if (hadSel && p.name == prevName && p.scope == prevScope) {
            restoreIdx = idx;
        }
    }
    m_combo->setCurrentIndex(restoreIdx);
    m_modified = false;
    m_updatingCombo = false;
    updateActionStates();
}

void PresetBar::markModified(bool modified) {
    if (m_updatingCombo || m_modified == modified) return;
    m_modified = modified;
    int idx = m_combo->currentIndex();
    if (idx > 0) {
        QString base = m_combo->itemText(idx);
        if (base.endsWith(" *")) base.chop(2);
        m_combo->setItemText(idx, m_modified ? (base + " *") : base);
    }
}

bool PresetBar::currentSelection(std::string& outName, PresetScope& outScope) const {
    if (!m_combo || m_combo->currentIndex() <= 0) return false;
    QString name = m_combo->currentData(Qt::UserRole).toString();
    if (name.isEmpty()) return false;
    outName = name.toStdString();
    outScope = static_cast<PresetScope>(m_combo->currentData(Qt::UserRole + 1).toInt());
    return true;
}

void PresetBar::updateActionStates() {
    std::string name;
    PresetScope scope;
    bool hasSel = currentSelection(name, scope);
    if (auto* menu = m_moreBtn->menu()) {
        auto acts = menu->actions();
        if (acts.size() >= 4) {
            acts[1]->setEnabled(hasSel); // Rename
            acts[2]->setEnabled(hasSel); // Delete
            acts[3]->setEnabled(hasSel); // Copy scope
            if (hasSel) {
                acts[3]->setText(scope == PresetScope::Project ? "Promote to Global" : "Copy to Project");
            }
        }
    }
}

void PresetBar::onComboActivated(int index) {
    if (m_updatingCombo) return;
    if (index <= 0) {
        onResetDefaultsClicked();
        updateActionStates();
        return;
    }

    std::string name;
    PresetScope scope;
    if (!currentSelection(name, scope)) return;

    auto entry = PresetRegistry::instance().findPreset(m_targetType, m_targetId, name, scope);
    if (entry && m_applyFn) {
        m_updatingCombo = true;
        m_applyFn(entry->params, entry->state);
        m_modified = false;
        QString txt = m_combo->itemText(index);
        if (txt.endsWith(" *")) {
            txt.chop(2);
            m_combo->setItemText(index, txt);
        }
        m_updatingCombo = false;
        Logger::info("Presets", QString("Applied %1 preset '%2' for %3")
                     .arg(scope == PresetScope::Project ? "Project" : "Global")
                     .arg(QString::fromStdString(name))
                     .arg(QString::fromStdString(m_targetId)));
    }
    updateActionStates();
}

void PresetBar::onSaveClicked() {
    std::string name;
    PresetScope scope;
    if (!currentSelection(name, scope)) {
        onSaveAsClicked();
        return;
    }
    if (!m_captureFn) return;
    auto snap = m_captureFn();

    PresetEntry entry;
    entry.targetType = m_targetType;
    entry.targetId   = m_targetId;
    entry.name       = name;
    entry.scope      = scope;
    entry.params     = std::move(snap.first);
    entry.state      = std::move(snap.second);
    PresetRegistry::instance().savePreset(entry);
    m_modified = false;
    Logger::info("Presets", QString("Saved preset '%1' for %2").arg(QString::fromStdString(name), QString::fromStdString(m_targetId)));
}

void PresetBar::onSaveAsClicked() {
    if (!m_captureFn) return;

    QDialog dlg(this);
    dlg.setWindowTitle("Save Preset As");
    auto* form = new QFormLayout(&dlg);

    auto* nameEdit = new QLineEdit(&dlg);
    nameEdit->setPlaceholderText("e.g., Drizzle 2x Winsorized");
    form->addRow("Preset Name:", nameEdit);

    auto* scopeCombo = new QComboBox(&dlg);
    scopeCombo->addItem("Global (User Library)", static_cast<int>(PresetScope::Global));
    scopeCombo->addItem("Project (Saved with Project)", static_cast<int>(PresetScope::Project));
    form->addRow("Scope:", scopeCombo);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    form->addRow(buttons);

    if (dlg.exec() != QDialog::Accepted) return;
    QString presetName = nameEdit->text().trimmed();
    if (presetName.isEmpty()) return;

    PresetScope scope = static_cast<PresetScope>(scopeCombo->currentData().toInt());
    auto snap = m_captureFn();

    PresetEntry entry;
    entry.targetType = m_targetType;
    entry.targetId   = m_targetId;
    entry.name       = presetName.toStdString();
    entry.scope      = scope;
    entry.params     = std::move(snap.first);
    entry.state      = std::move(snap.second);
    PresetRegistry::instance().savePreset(entry);

    // Select the newly saved preset
    for (int i = 1; i < m_combo->count(); ++i) {
        if (m_combo->itemData(i, Qt::UserRole).toString() == presetName &&
            static_cast<PresetScope>(m_combo->itemData(i, Qt::UserRole + 1).toInt()) == scope) {
            m_combo->setCurrentIndex(i);
            break;
        }
    }
    updateActionStates();
}

void PresetBar::onRenameClicked() {
    std::string oldName;
    PresetScope scope;
    if (!currentSelection(oldName, scope)) return;

    bool ok = false;
    QString newName = QInputDialog::getText(this, "Rename Preset", "New preset name:",
                                            QLineEdit::Normal, QString::fromStdString(oldName), &ok).trimmed();
    if (!ok || newName.isEmpty() || newName.toStdString() == oldName) return;

    if (!PresetRegistry::instance().renamePreset(m_targetType, m_targetId, oldName, newName.toStdString(), scope)) {
        QMessageBox::warning(this, "Rename Preset", "A preset with that name already exists in this scope.");
    }
}

void PresetBar::onDeleteClicked() {
    std::string name;
    PresetScope scope;
    if (!currentSelection(name, scope)) return;

    auto reply = QMessageBox::question(this, "Delete Preset",
                                       QString("Delete preset '%1'?").arg(QString::fromStdString(name)));
    if (reply != QMessageBox::Yes) return;

    PresetRegistry::instance().deletePreset(m_targetType, m_targetId, name, scope);
}

void PresetBar::onCopyScopeClicked() {
    std::string name;
    PresetScope scope;
    if (!currentSelection(name, scope)) return;

    PresetScope targetScope = (scope == PresetScope::Project) ? PresetScope::Global : PresetScope::Project;
    PresetRegistry::instance().copyPresetToScope(m_targetType, m_targetId, name, scope, targetScope);
    Logger::info("Presets", QString("Copied preset '%1' to %2 scope")
                 .arg(QString::fromStdString(name))
                 .arg(targetScope == PresetScope::Project ? "Project" : "Global"));
}

void PresetBar::onResetDefaultsClicked() {
    if (m_resetFn) {
        m_resetFn();
    } else if (m_hasDefaultSnapshot && m_applyFn) {
        m_applyFn(m_defaultParams, m_defaultState);
    }
    m_updatingCombo = true;
    m_combo->setCurrentIndex(0);
    m_modified = false;
    m_updatingCombo = false;
    updateActionStates();
}

void PresetBar::onCopyWorkflowStepJson() {
    if (!m_captureFn) return;
    auto snap = m_captureFn();

    QJsonObject step;
    step["type"] = QString::fromStdString(m_targetType);
    if (m_targetType == "algorithm") {
        step["name"] = QString::fromStdString(m_targetId);
    } else if (m_targetType == "pcl") {
        step["process"] = QString::fromStdString(m_targetId);
    }

    std::string selName;
    PresetScope selScope;
    if (currentSelection(selName, selScope) && !m_modified) {
        step["preset"] = QString::fromStdString(selName);
    } else {
        QJsonObject paramsObj;
        for (const auto& kv : snap.first) {
            paramsObj[QString::fromStdString(kv.first)] = QString::fromStdString(kv.second);
        }
        step["params"] = paramsObj;
    }

    QString json = QString::fromUtf8(QJsonDocument(step).toJson(QJsonDocument::Indented));
    if (QClipboard* cb = QApplication::clipboard()) {
        cb->setText(json);
    }
    Logger::info("Presets", "Copied Workflow Step JSON to clipboard.");
}

QJsonObject PresetBar::captureWidgetState(QWidget* root) {
    QJsonObject state;
    if (!root) return state;

    int idx = 0;
    for (QObject* obj : root->findChildren<QWidget*>()) {
        if (qobject_cast<PresetBar*>(obj) || (obj->parent() && qobject_cast<PresetBar*>(obj->parent()))) {
            continue;
        }
        QString key = obj->objectName().isEmpty()
                          ? QString("w_%1_%2").arg(obj->metaObject()->className()).arg(idx)
                          : obj->objectName();
        idx++;

        if (auto* cb = qobject_cast<QCheckBox*>(obj)) {
            state[key] = cb->isChecked();
        } else if (auto* sb = qobject_cast<QSpinBox*>(obj)) {
            state[key] = sb->value();
        } else if (auto* dsb = qobject_cast<QDoubleSpinBox*>(obj)) {
            state[key] = dsb->value();
        } else if (auto* sl = qobject_cast<QSlider*>(obj)) {
            state[key] = sl->value();
        } else if (auto* combo = qobject_cast<QComboBox*>(obj)) {
            state[key] = combo->currentIndex();
        } else if (auto* le = qobject_cast<QLineEdit*>(obj)) {
            state[key] = le->text();
        }
    }
    return state;
}

void PresetBar::restoreWidgetState(QWidget* root, const QJsonObject& state) {
    if (!root || state.isEmpty()) return;

    int idx = 0;
    for (QObject* obj : root->findChildren<QWidget*>()) {
        if (qobject_cast<PresetBar*>(obj) || (obj->parent() && qobject_cast<PresetBar*>(obj->parent()))) {
            continue;
        }
        QString key = obj->objectName().isEmpty()
                          ? QString("w_%1_%2").arg(obj->metaObject()->className()).arg(idx)
                          : obj->objectName();
        idx++;
        if (!state.contains(key)) continue;

        if (auto* cb = qobject_cast<QCheckBox*>(obj)) {
            cb->setChecked(state[key].toBool());
        } else if (auto* sb = qobject_cast<QSpinBox*>(obj)) {
            sb->setValue(state[key].toInt());
        } else if (auto* dsb = qobject_cast<QDoubleSpinBox*>(obj)) {
            dsb->setValue(state[key].toDouble());
        } else if (auto* sl = qobject_cast<QSlider*>(obj)) {
            sl->setValue(state[key].toInt());
        } else if (auto* combo = qobject_cast<QComboBox*>(obj)) {
            int cIdx = state[key].toInt();
            if (cIdx >= 0 && cIdx < combo->count()) combo->setCurrentIndex(cIdx);
        } else if (auto* le = qobject_cast<QLineEdit*>(obj)) {
            le->setText(state[key].toString());
        }
    }
}

// ─── PresetManagerDialog ─────────────────────────────────────────────────────

PresetManagerDialog::PresetManagerDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle("Manage Presets");
    resize(640, 400);

    auto* layout = new QVBoxLayout(this);

    m_table = new QTableWidget(0, 4, this);
    m_table->setHorizontalHeaderLabels({"Scope", "Type", "Target", "Preset Name"});
    m_table->horizontalHeader()->setStretchLastSection(true);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(m_table);

    auto* btnRow = new QHBoxLayout();
    auto* importBtn = new QPushButton("Import...", this);
    auto* exportBtn = new QPushButton("Export All...", this);
    auto* moveBtn   = new QPushButton("Move Scope", this);
    auto* deleteBtn = new QPushButton("Delete", this);
    auto* closeBtn  = new QPushButton("Close", this);

    btnRow->addWidget(importBtn);
    btnRow->addWidget(exportBtn);
    btnRow->addStretch();
    btnRow->addWidget(moveBtn);
    btnRow->addWidget(deleteBtn);
    btnRow->addWidget(closeBtn);
    layout->addLayout(btnRow);

    connect(importBtn, &QPushButton::clicked, this, &PresetManagerDialog::onImportClicked);
    connect(exportBtn, &QPushButton::clicked, this, &PresetManagerDialog::onExportClicked);
    connect(moveBtn, &QPushButton::clicked, this, &PresetManagerDialog::onMoveScopeClicked);
    connect(deleteBtn, &QPushButton::clicked, this, &PresetManagerDialog::onDeleteClicked);
    connect(closeBtn, &QPushButton::clicked, this, &QDialog::accept);

    connect(&PresetRegistry::instance(), &PresetRegistry::presetsChanged,
            this, &PresetManagerDialog::refreshTable);

    refreshTable();
}

void PresetManagerDialog::refreshTable() {
    auto list = PresetRegistry::instance().allPresets();
    m_table->setRowCount(static_cast<int>(list.size()));
    for (int r = 0; r < static_cast<int>(list.size()); ++r) {
        const auto& p = list[r];
        m_table->setItem(r, 0, new QTableWidgetItem(p.scope == PresetScope::Project ? "Project" : "Global"));
        m_table->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(p.targetType)));
        m_table->setItem(r, 2, new QTableWidgetItem(QString::fromStdString(p.targetId)));
        m_table->setItem(r, 3, new QTableWidgetItem(QString::fromStdString(p.name)));
    }
}

void PresetManagerDialog::onImportClicked() {
    QString path = QFileDialog::getOpenFileName(this, "Import Presets", QString(),
                                                "BLastro Presets (*.blpresets.json *.json);;All Files (*)");
    if (path.isEmpty()) return;
    int count = PresetRegistry::instance().importPresetsFromFile(path, PresetScope::Global, true);
    if (count < 0) {
        QMessageBox::warning(this, "Import Presets", "Failed to read or parse preset file.");
    } else {
        QMessageBox::information(this, "Import Presets", QString("Imported %1 preset(s) into Global library.").arg(count));
    }
}

void PresetManagerDialog::onExportClicked() {
    QString path = QFileDialog::getSaveFileName(this, "Export Presets", "blastro_presets.blpresets.json",
                                                "BLastro Presets (*.blpresets.json *.json);;All Files (*)");
    if (path.isEmpty()) return;
    if (PresetRegistry::instance().exportPresetsToFile(path)) {
        QMessageBox::information(this, "Export Presets", "Presets exported successfully.");
    } else {
        QMessageBox::warning(this, "Export Presets", "Failed to write preset file.");
    }
}

void PresetManagerDialog::onDeleteClicked() {
    int row = m_table->currentRow();
    if (row < 0) return;
    PresetScope scope = (m_table->item(row, 0)->text() == "Project") ? PresetScope::Project : PresetScope::Global;
    std::string tType = m_table->item(row, 1)->text().toStdString();
    std::string tId   = m_table->item(row, 2)->text().toStdString();
    std::string name  = m_table->item(row, 3)->text().toStdString();
    PresetRegistry::instance().deletePreset(tType, tId, name, scope);
}

void PresetManagerDialog::onMoveScopeClicked() {
    int row = m_table->currentRow();
    if (row < 0) return;
    PresetScope fromScope = (m_table->item(row, 0)->text() == "Project") ? PresetScope::Project : PresetScope::Global;
    PresetScope toScope = (fromScope == PresetScope::Project) ? PresetScope::Global : PresetScope::Project;
    std::string tType = m_table->item(row, 1)->text().toStdString();
    std::string tId   = m_table->item(row, 2)->text().toStdString();
    std::string name  = m_table->item(row, 3)->text().toStdString();
    PresetRegistry::instance().copyPresetToScope(tType, tId, name, fromScope, toScope);
}

} // namespace blastro
