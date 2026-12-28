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

#include <QActionGroup>
#include <QApplication>
#include <QBoxLayout>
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

namespace {
PresetBar::ListToolbarsFn g_listToolbarsFn;
PresetBar::PinToToolbarFn g_pinToToolbarFn;
}

void PresetBar::setToolbarPinHandler(ListToolbarsFn listFn, PinToToolbarFn pinFn) {
    g_listToolbarsFn = std::move(listFn);
    g_pinToToolbarFn = std::move(pinFn);
}

bool PresetBar::applyPresetByName(const std::string& name, std::optional<PresetScope> scope) {
    auto entry = PresetRegistry::instance().findPreset(m_targetType, m_targetId, name, scope);
    if (!entry) return false;
    applyPreset(entry->name, entry->scope);
    return true;
}

void PresetBar::resetToDefaults() {
    onResetDefaultsClicked();
}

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
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(0);

    m_menuBtn = new QToolButton(this);
    m_menuBtn->setArrowType(Qt::DownArrow);
    m_menuBtn->setFixedSize(26, 26);
    m_menuBtn->setPopupMode(QToolButton::InstantPopup);
    m_menuBtn->setStyleSheet(
        "QToolButton {"
        "  background-color: #3a3a3a;"
        "  color: #ffffff;"
        "  border: 1px solid #555555;"
        "  border-radius: 3px;"
        "  padding: 0px;"
        "}"
        "QToolButton:hover { background-color: #4a4a4a; }"
        "QToolButton:pressed, QToolButton:open { background-color: #007acc; border-color: #007acc; }"
        "QToolButton:disabled { background-color: #161616; color: #4a4a4a; border-color: #2c2c2c; }"
        "QToolButton::menu-indicator { image: none; }"
    );

    m_menu = new QMenu(m_menuBtn);
    m_menu->setStyleSheet(
        "QMenu { background-color: #202020; color: #ffffff; border: 1px solid #555555; }"
        "QMenu::item { padding: 4px 22px 4px 20px; }"
        "QMenu::item:selected { background-color: #007acc; color: #ffffff; }"
        "QMenu::item:disabled { color: #555555; background-color: transparent; }"
        "QMenu::separator { height: 1px; background: #3a3a3a; margin: 4px 6px; }"
    );
    connect(m_menu, &QMenu::aboutToShow, this, &PresetBar::rebuildMenu);
    m_menuBtn->setMenu(m_menu);
    row->addWidget(m_menuBtn);

    connect(&PresetRegistry::instance(), &PresetRegistry::presetsChanged,
            this, [this](const QString& tType, const QString& tId) {
                if (tType.isEmpty() ||
                    (tType.toStdString() == m_targetType && tId.toStdString() == m_targetId)) {
                    refreshPresets();
                }
            });

    refreshPresets();
}

void PresetBar::attachToLayout(QBoxLayout* rootLayout) {
    if (!rootLayout) return;
    if (rootLayout->count() > 0) {
        if (auto* lastItem = rootLayout->itemAt(rootLayout->count() - 1)) {
            if (auto* bottomRow = qobject_cast<QHBoxLayout*>(lastItem->layout())) {
                bottomRow->insertWidget(0, this, 0, Qt::AlignVCenter);
                return;
            }
        }
    }
    auto* bottomRow = new QHBoxLayout();
    bottomRow->setContentsMargins(0, 0, 0, 0);
    bottomRow->setSpacing(6);
    bottomRow->addWidget(this, 0, Qt::AlignVCenter);
    bottomRow->addStretch(1);
    rootLayout->addLayout(bottomRow);
}

void PresetBar::captureDefaultSnapshot() {
    if (!m_captureFn) return;
    auto snap = m_captureFn();
    m_defaultParams = std::move(snap.first);
    m_defaultState = std::move(snap.second);
    m_hasDefaultSnapshot = true;
}

void PresetBar::refreshPresets() {
    if (m_hasSelection) {
        auto existing = PresetRegistry::instance().findPreset(
            m_targetType, m_targetId, m_selectedName, m_selectedScope);
        if (!existing) {
            m_hasSelection = false;
            m_selectedName.clear();
            m_modified = false;
        }
    }
    updateButtonTooltip();
    rebuildMenu();
}

void PresetBar::markModified(bool modified) {
    if (m_applying || m_modified == modified) return;
    m_modified = modified;
    updateButtonTooltip();
}

bool PresetBar::currentSelection(std::string& outName, PresetScope& outScope) const {
    if (!m_hasSelection || m_selectedName.empty()) return false;
    outName = m_selectedName;
    outScope = m_selectedScope;
    return true;
}

void PresetBar::updateButtonTooltip() {
    if (!m_menuBtn) return;
    if (!m_hasSelection) {
        m_menuBtn->setToolTip("Presets: (Default)");
        return;
    }
    QString label = (m_selectedScope == PresetScope::Project)
                        ? QString("[Project] %1").arg(QString::fromStdString(m_selectedName))
                        : QString::fromStdString(m_selectedName);
    if (m_modified) label += " *";
    m_menuBtn->setToolTip(QString("Presets: %1").arg(label));
}

void PresetBar::rebuildMenu() {
    if (!m_menu) return;
    m_menu->clear();

    auto* group = new QActionGroup(m_menu);
    group->setExclusive(true);

    QAction* defaultAct = m_menu->addAction("(Default)");
    defaultAct->setCheckable(true);
    defaultAct->setChecked(!m_hasSelection);
    group->addAction(defaultAct);
    connect(defaultAct, &QAction::triggered, this, &PresetBar::onResetDefaultsClicked);

    auto presets = PresetRegistry::instance().presetsForTarget(m_targetType, m_targetId);
    for (const auto& p : presets) {
        bool isSelected = m_hasSelection && p.name == m_selectedName && p.scope == m_selectedScope;
        QString label = (p.scope == PresetScope::Project)
                            ? QString("[Project] %1").arg(QString::fromStdString(p.name))
                            : QString::fromStdString(p.name);
        if (isSelected && m_modified) label += " *";

        QAction* act = m_menu->addAction(label);
        act->setCheckable(true);
        act->setChecked(isSelected);
        group->addAction(act);
        std::string pName = p.name;
        PresetScope pScope = p.scope;
        connect(act, &QAction::triggered, this, [this, pName, pScope]() {
            applyPreset(pName, pScope);
        });
    }

    m_menu->addSeparator();

    QString saveLabel = m_hasSelection
                            ? QString("Save '%1'").arg(QString::fromStdString(m_selectedName))
                            : QString("Save Preset");
    m_menu->addAction(saveLabel, this, &PresetBar::onSaveClicked);
    m_menu->addAction("Save As New Preset", this, &PresetBar::onSaveAsClicked);

    QAction* renameAct = m_menu->addAction("Rename Preset", this, &PresetBar::onRenameClicked);
    renameAct->setEnabled(m_hasSelection);

    QAction* deleteAct = m_menu->addAction("Delete Preset", this, &PresetBar::onDeleteClicked);
    deleteAct->setEnabled(m_hasSelection);

    QString copyLabel = "Copy Between Project / Global";
    if (m_hasSelection) {
        copyLabel = (m_selectedScope == PresetScope::Project) ? "Promote to Global" : "Copy to Project";
    }
    QAction* copyScopeAct = m_menu->addAction(copyLabel, this, &PresetBar::onCopyScopeClicked);
    copyScopeAct->setEnabled(m_hasSelection);

    m_menu->addSeparator();

    if (g_listToolbarsFn && g_pinToToolbarFn) {
        QMenu* pinMenu = m_menu->addMenu("Pin to Toolbar");
        pinMenu->setStyleSheet(m_menu->styleSheet());
        const QString presetToPin = m_hasSelection ? QString::fromStdString(m_selectedName) : QString();
        const QString tType = QString::fromStdString(m_targetType);
        const QString tId   = QString::fromStdString(m_targetId);

        auto toolbars = g_listToolbarsFn();
        for (const auto& tb : toolbars) {
            QAction* tbAct = pinMenu->addAction(tb.second);
            QString tbId = tb.first;
            connect(tbAct, &QAction::triggered, this, [tType, tId, presetToPin, tbId]() {
                if (g_pinToToolbarFn) {
                    g_pinToToolbarFn(tType, tId, presetToPin, tbId);
                }
            });
        }
        if (!toolbars.isEmpty()) pinMenu->addSeparator();
        QAction* newTbAct = pinMenu->addAction("New Toolbar...");
        connect(newTbAct, &QAction::triggered, this, [tType, tId, presetToPin]() {
            if (g_pinToToolbarFn) {
                g_pinToToolbarFn(tType, tId, presetToPin, QString());
            }
        });
    }

    m_menu->addAction("Reset to Defaults", this, &PresetBar::onResetDefaultsClicked);
    m_menu->addAction("Copy as Workflow Step JSON", this, &PresetBar::onCopyWorkflowStepJson);
}

void PresetBar::applyPreset(const std::string& name, PresetScope scope) {
    if (m_applying) return;

    auto entry = PresetRegistry::instance().findPreset(m_targetType, m_targetId, name, scope);
    if (entry && m_applyFn) {
        m_applying = true;
        m_applyFn(entry->params, entry->state);
        m_hasSelection = true;
        m_selectedName = name;
        m_selectedScope = scope;
        m_modified = false;
        m_applying = false;
        updateButtonTooltip();
        Logger::info("Presets", QString("Applied %1 preset '%2' for %3")
                     .arg(scope == PresetScope::Project ? "Project" : "Global")
                     .arg(QString::fromStdString(name))
                     .arg(QString::fromStdString(m_targetId)));
    }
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
    m_modified = false;
    PresetRegistry::instance().savePreset(entry);
    updateButtonTooltip();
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

    m_hasSelection = true;
    m_selectedName = entry.name;
    m_selectedScope = scope;
    m_modified = false;
    PresetRegistry::instance().savePreset(entry);
    updateButtonTooltip();
}

void PresetBar::onRenameClicked() {
    std::string oldName;
    PresetScope scope;
    if (!currentSelection(oldName, scope)) return;

    bool ok = false;
    QString newName = QInputDialog::getText(this, "Rename Preset", "New preset name:",
                                            QLineEdit::Normal, QString::fromStdString(oldName), &ok).trimmed();
    if (!ok || newName.isEmpty() || newName.toStdString() == oldName) return;

    std::string newNameStr = newName.toStdString();
    m_selectedName = newNameStr;
    if (!PresetRegistry::instance().renamePreset(m_targetType, m_targetId, oldName, newNameStr, scope)) {
        m_selectedName = oldName;
        QMessageBox::warning(this, "Rename Preset", "A preset with that name already exists in this scope.");
    } else {
        updateButtonTooltip();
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
    m_applying = true;
    if (m_resetFn) {
        m_resetFn();
    } else if (m_hasDefaultSnapshot && m_applyFn) {
        m_applyFn(m_defaultParams, m_defaultState);
    }
    m_hasSelection = false;
    m_selectedName.clear();
    m_modified = false;
    m_applying = false;
    updateButtonTooltip();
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
