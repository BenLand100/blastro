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

#include "ui/ToolbarEditorDialog.h"
#include "ui/ToolbarIconHelper.h"
#include "core/PresetRegistry.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace blastro {

namespace {

QString presetTypeForKind(const QString& kind) {
    if (kind == "ppw") return "ppw";
    if (kind == "pcl") return "pcl";
    return "algorithm";
}

} // namespace

ToolbarEditorDialog::ToolbarEditorDialog(ToolbarManager* manager,
                                         const QString& selectToolbarId,
                                         int selectItemIndex,
                                         QWidget* parent)
    : QDialog(parent),
      m_manager(manager),
      m_specs(manager ? manager->specs() : ToolbarManager::createStarterToolbars()) {
    setWindowTitle("Customize Toolbars");
    resize(980, 620);

    setStyleSheet(
        "QDialog { background-color: #1c1c1e; color: #e2e2e6; }"
        "QGroupBox { border: 1px solid #3a3a40; border-radius: 4px; margin-top: 8px; padding-top: 8px; font-weight: bold; color: #dcdce0; }"
        "QGroupBox::title { subcontrol-origin: margin; left: 8px; padding: 0 4px; }"
        "QListWidget, QTreeWidget { background-color: #141416; color: #e2e2e6; border: 1px solid #3a3a40; }"
        "QListWidget::item:selected, QTreeWidget::item:selected { background-color: #007acc; color: #ffffff; }"
        "QLineEdit, QComboBox, QSpinBox { background-color: #26262a; color: #ffffff; border: 1px solid #44444a; border-radius: 3px; padding: 3px 6px; }"
        "QPushButton { background-color: #2e2e34; color: #e8e8ec; border: 1px solid #484852; border-radius: 3px; padding: 4px 10px; }"
        "QPushButton:hover { background-color: #3c3c44; }"
        "QPushButton:pressed { background-color: #007acc; border-color: #0098ff; }"
    );

    auto* root = new QVBoxLayout(this);
    auto* columns = new QHBoxLayout();
    columns->setSpacing(10);

    // ─── Left Column: Toolbars ───────────────────────────────────────────────
    auto* leftBox = new QGroupBox("Toolbars", this);
    auto* leftLayout = new QVBoxLayout(leftBox);
    m_toolbarList = new QListWidget(leftBox);
    leftLayout->addWidget(m_toolbarList, 1);

    auto* tbBtnRow1 = new QHBoxLayout();
    auto* newTbBtn = new QPushButton("+ New", leftBox);
    auto* renTbBtn = new QPushButton("Rename", leftBox);
    tbBtnRow1->addWidget(newTbBtn);
    tbBtnRow1->addWidget(renTbBtn);
    leftLayout->addLayout(tbBtnRow1);

    auto* tbBtnRow2 = new QHBoxLayout();
    auto* dupTbBtn = new QPushButton("Duplicate", leftBox);
    auto* delTbBtn = new QPushButton("Delete", leftBox);
    tbBtnRow2->addWidget(dupTbBtn);
    tbBtnRow2->addWidget(delTbBtn);
    leftLayout->addLayout(tbBtnRow2);

    auto* tbForm = new QFormLayout();
    m_tbVisibleCheck = new QCheckBox("Visible", leftBox);
    tbForm->addRow(m_tbVisibleCheck);

    m_tbLabelStyleCombo = new QComboBox(leftBox);
    m_tbLabelStyleCombo->addItem("Follow Global", static_cast<int>(ToolbarLabelStyle::FollowGlobal));
    m_tbLabelStyleCombo->addItem("Icons Only", static_cast<int>(ToolbarLabelStyle::IconOnly));
    m_tbLabelStyleCombo->addItem("Text Under Icon", static_cast<int>(ToolbarLabelStyle::TextUnderIcon));
    m_tbLabelStyleCombo->addItem("Text Beside Icon", static_cast<int>(ToolbarLabelStyle::TextBesideIcon));
    tbForm->addRow("Labels:", m_tbLabelStyleCombo);

    m_tbIconSizeSpin = new QSpinBox(leftBox);
    m_tbIconSizeSpin->setRange(16, 40);
    m_tbIconSizeSpin->setSuffix(" px");
    tbForm->addRow("Icon Size:", m_tbIconSizeSpin);
    leftLayout->addLayout(tbForm);

    columns->addWidget(leftBox, 2);

    // ─── Center Column: Toolbar Items & Inspector ────────────────────────────
    auto* centerBox = new QGroupBox("Toolbar Buttons", this);
    auto* centerLayout = new QVBoxLayout(centerBox);

    m_itemList = new QListWidget(centerBox);
    m_itemList->setIconSize(QSize(20, 20));
    centerLayout->addWidget(m_itemList, 1);

    auto* itemBtnRow = new QHBoxLayout();
    auto* upBtn = new QPushButton("Up", centerBox);
    auto* downBtn = new QPushButton("Down", centerBox);
    auto* sepBtn = new QPushButton("+ Separator", centerBox);
    auto* remBtn = new QPushButton("Remove", centerBox);
    itemBtnRow->addWidget(upBtn);
    itemBtnRow->addWidget(downBtn);
    itemBtnRow->addWidget(sepBtn);
    itemBtnRow->addWidget(remBtn);
    centerLayout->addLayout(itemBtnRow);

    m_inspectorBox = new QGroupBox("Selected Button Properties", centerBox);
    auto* inspForm = new QFormLayout(m_inspectorBox);

    auto* labelRow = new QHBoxLayout();
    m_iconPreviewLabel = new QLabel(m_inspectorBox);
    m_iconPreviewLabel->setFixedSize(32, 32);
    m_iconPreviewLabel->setAlignment(Qt::AlignCenter);
    m_iconPreviewLabel->setStyleSheet("background-color: #141416; border: 1px solid #3a3a40; border-radius: 4px;");
    m_itemLabelEdit = new QLineEdit(m_inspectorBox);
    m_itemLabelEdit->setPlaceholderText("Button display name");
    labelRow->addWidget(m_iconPreviewLabel);
    labelRow->addWidget(m_itemLabelEdit, 1);
    inspForm->addRow("Label:", labelRow);

    m_itemPresetCombo = new QComboBox(m_inspectorBox);
    inspForm->addRow("Preset:", m_itemPresetCombo);

    auto* iconRow = new QHBoxLayout();
    m_itemIconCombo = new QComboBox(m_inspectorBox);
    for (const auto& entry : ToolbarIconHelper::builtinIcons()) {
        QIcon ic = ToolbarIconHelper::buildIcon(entry.id, QString(), QColor(), "ABC");
        m_itemIconCombo->addItem(ic, entry.label, entry.id);
    }
    auto* browseIconBtn = new QPushButton("File...", m_inspectorBox);
    browseIconBtn->setFixedWidth(56);
    iconRow->addWidget(m_itemIconCombo, 1);
    iconRow->addWidget(browseIconBtn);
    inspForm->addRow("Icon:", iconRow);

    m_itemBadgeTextEdit = new QLineEdit(m_inspectorBox);
    m_itemBadgeTextEdit->setPlaceholderText("Optional short text (e.g. GHS, HOO, LHE)");
    m_itemBadgeTextEdit->setMaxLength(6);
    inspForm->addRow("Badge Text:", m_itemBadgeTextEdit);

    auto* colorRow = new QHBoxLayout();
    colorRow->setSpacing(4);
    for (const QColor& swatch : ToolbarIconHelper::presetBadgeColors()) {
        auto* swBtn = new QPushButton(m_inspectorBox);
        swBtn->setFixedSize(18, 18);
        swBtn->setToolTip(swatch.name());
        swBtn->setStyleSheet(QString("QPushButton { background-color: %1; border: 1px solid #555; border-radius: 3px; padding: 0; }")
                             .arg(swatch.name()));
        connect(swBtn, &QPushButton::clicked, this, [this, hex = swatch.name()]() {
            m_currentBadgeColor = hex;
            onItemPropsChanged();
        });
        colorRow->addWidget(swBtn);
    }
    m_badgeColorBtn = new QPushButton("Custom...", m_inspectorBox);
    colorRow->addWidget(m_badgeColorBtn);
    colorRow->addStretch(1);
    inspForm->addRow("Badge Color:", colorRow);

    centerLayout->addWidget(m_inspectorBox);
    columns->addWidget(centerBox, 3);

    // ─── Right Column: Available Tools & Presets Palette ─────────────────────
    auto* rightBox = new QGroupBox("Available Actions, Algorithms && Presets", this);
    auto* rightLayout = new QVBoxLayout(rightBox);

    m_paletteSearch = new QLineEdit(rightBox);
    m_paletteSearch->setPlaceholderText("Filter tools or presets...");
    rightLayout->addWidget(m_paletteSearch);

    m_paletteTree = new QTreeWidget(rightBox);
    m_paletteTree->setHeaderHidden(true);
    m_paletteTree->setIconSize(QSize(18, 18));
    rightLayout->addWidget(m_paletteTree, 1);

    auto* addFromPaletteBtn = new QPushButton("← Add Selected to Toolbar", rightBox);
    rightLayout->addWidget(addFromPaletteBtn);

    columns->addWidget(rightBox, 3);
    root->addLayout(columns, 1);

    // ─── Footer Buttons ──────────────────────────────────────────────────────
    auto* footer = new QHBoxLayout();
    auto* resetDefBtn = new QPushButton("Reset Default Toolbars", this);
    footer->addWidget(resetDefBtn);
    footer->addStretch(1);

    auto* btnBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(btnBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(btnBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    footer->addWidget(btnBox);
    root->addLayout(footer);

    // ─── Signals ─────────────────────────────────────────────────────────────
    connect(m_toolbarList, &QListWidget::currentRowChanged, this, &ToolbarEditorDialog::onToolbarSelectionChanged);
    connect(newTbBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onNewToolbar);
    connect(renTbBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onRenameToolbar);
    connect(dupTbBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onDuplicateToolbar);
    connect(delTbBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onDeleteToolbar);
    connect(m_tbVisibleCheck, &QCheckBox::toggled, this, &ToolbarEditorDialog::onToolbarPropsChanged);
    connect(m_tbLabelStyleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &ToolbarEditorDialog::onToolbarPropsChanged);
    connect(m_tbIconSizeSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &ToolbarEditorDialog::onToolbarPropsChanged);

    connect(m_itemList, &QListWidget::currentRowChanged, this, &ToolbarEditorDialog::onItemSelectionChanged);
    connect(upBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onMoveItemUp);
    connect(downBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onMoveItemDown);
    connect(sepBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onAddSeparator);
    connect(remBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onRemoveItem);

    connect(m_itemLabelEdit, &QLineEdit::textEdited, this, &ToolbarEditorDialog::onItemPropsChanged);
    connect(m_itemPresetCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &ToolbarEditorDialog::onItemPropsChanged);
    connect(m_itemIconCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &ToolbarEditorDialog::onItemPropsChanged);
    connect(m_itemBadgeTextEdit, &QLineEdit::textEdited, this, &ToolbarEditorDialog::onItemPropsChanged);
    connect(browseIconBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onBrowseIconFile);
    connect(m_badgeColorBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onPickBadgeColor);

    connect(m_paletteSearch, &QLineEdit::textChanged, this, &ToolbarEditorDialog::onPaletteFilterChanged);
    connect(addFromPaletteBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onAddFromPalette);
    connect(m_paletteTree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem*, int) {
        onAddFromPalette();
    });
    connect(resetDefBtn, &QPushButton::clicked, this, &ToolbarEditorDialog::onResetDefaults);

    // Populate initial state
    populatePalette();
    int initialTbRow = 0;
    if (!selectToolbarId.isEmpty()) {
        for (int i = 0; i < m_specs.size(); ++i) {
            if (m_specs[i].id == selectToolbarId) { initialTbRow = i; break; }
        }
    }
    refreshToolbarList(initialTbRow);
    if (selectItemIndex >= 0 && selectItemIndex < m_itemList->count()) {
        m_itemList->setCurrentRow(selectItemIndex);
    }
}

ToolbarSpec* ToolbarEditorDialog::currentToolbar() {
    int row = m_toolbarList->currentRow();
    if (row < 0 || row >= m_specs.size()) return nullptr;
    return &m_specs[row];
}

ToolbarItemSpec* ToolbarEditorDialog::currentItem() {
    ToolbarSpec* tb = currentToolbar();
    if (!tb) return nullptr;
    int row = m_itemList->currentRow();
    if (row < 0 || row >= tb->items.size()) return nullptr;
    return &tb->items[row];
}

void ToolbarEditorDialog::refreshToolbarList(int selectRow) {
    m_updatingUi = true;
    m_toolbarList->clear();
    for (const auto& s : m_specs) {
        QString label = s.name + (s.visible ? "" : " (hidden)");
        m_toolbarList->addItem(label);
    }
    m_updatingUi = false;

    if (!m_specs.isEmpty()) {
        int r = std::clamp(selectRow < 0 ? 0 : selectRow, 0, static_cast<int>(m_specs.size()) - 1);
        m_toolbarList->setCurrentRow(r);
        onToolbarSelectionChanged();
    } else {
        refreshItemList(-1);
    }
}

void ToolbarEditorDialog::onToolbarSelectionChanged() {
    if (m_updatingUi) return;
    ToolbarSpec* tb = currentToolbar();
    m_updatingUi = true;
    if (tb) {
        m_tbVisibleCheck->setEnabled(true);
        m_tbLabelStyleCombo->setEnabled(true);
        m_tbIconSizeSpin->setEnabled(true);
        m_tbVisibleCheck->setChecked(tb->visible);
        int idx = m_tbLabelStyleCombo->findData(static_cast<int>(tb->labelStyle));
        m_tbLabelStyleCombo->setCurrentIndex(idx >= 0 ? idx : 0);
        m_tbIconSizeSpin->setValue(tb->iconSize);
    } else {
        m_tbVisibleCheck->setEnabled(false);
        m_tbLabelStyleCombo->setEnabled(false);
        m_tbIconSizeSpin->setEnabled(false);
    }
    m_updatingUi = false;
    refreshItemList(0);
}

void ToolbarEditorDialog::onNewToolbar() {
    bool ok = false;
    QString name = QInputDialog::getText(this, "New Toolbar", "Toolbar name:", QLineEdit::Normal, "Custom Toolbar", &ok);
    if (!ok || name.trimmed().isEmpty()) return;

    ToolbarSpec spec;
    QString slug = name.trimmed().toLower().replace(QRegularExpression("[^a-z0-9]+"), "_");
    if (slug.isEmpty()) slug = "toolbar";
    QString id = slug;
    int n = 2;
    auto exists = [this](const QString& cand) {
        for (const auto& s : m_specs) if (s.id == cand) return true;
        return false;
    };
    while (exists(id)) id = QString("%1_%2").arg(slug).arg(n++);

    spec.id = id;
    spec.name = name.trimmed();
    spec.defaultArea = Qt::TopToolBarArea;
    m_specs.append(spec);
    refreshToolbarList(m_specs.size() - 1);
}

void ToolbarEditorDialog::onRenameToolbar() {
    ToolbarSpec* tb = currentToolbar();
    if (!tb) return;
    bool ok = false;
    QString name = QInputDialog::getText(this, "Rename Toolbar", "New name:", QLineEdit::Normal, tb->name, &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    tb->name = name.trimmed();
    refreshToolbarList(m_toolbarList->currentRow());
}

void ToolbarEditorDialog::onDuplicateToolbar() {
    ToolbarSpec* tb = currentToolbar();
    if (!tb) return;
    ToolbarSpec copy = *tb;
    copy.name = tb->name + " Copy";
    copy.id = tb->id + "_copy";
    int n = 2;
    auto exists = [this](const QString& cand) {
        for (const auto& s : m_specs) if (s.id == cand) return true;
        return false;
    };
    while (exists(copy.id)) copy.id = QString("%1_copy_%2").arg(tb->id).arg(n++);
    m_specs.append(copy);
    refreshToolbarList(m_specs.size() - 1);
}

void ToolbarEditorDialog::onDeleteToolbar() {
    int row = m_toolbarList->currentRow();
    if (row < 0 || row >= m_specs.size()) return;
    m_specs.removeAt(row);
    refreshToolbarList(std::max(0, row - 1));
}

void ToolbarEditorDialog::onToolbarPropsChanged() {
    if (m_updatingUi) return;
    ToolbarSpec* tb = currentToolbar();
    if (!tb) return;
    tb->visible = m_tbVisibleCheck->isChecked();
    tb->labelStyle = static_cast<ToolbarLabelStyle>(m_tbLabelStyleCombo->currentData().toInt());
    tb->iconSize = m_tbIconSizeSpin->value();
    if (auto* item = m_toolbarList->currentItem()) {
        item->setText(tb->name + (tb->visible ? "" : " (hidden)"));
    }
}

void ToolbarEditorDialog::refreshItemList(int selectRow) {
    m_updatingUi = true;
    m_itemList->clear();
    ToolbarSpec* tb = currentToolbar();
    if (tb) {
        for (const auto& it : tb->items) {
            if (it.kind == "separator") {
                auto* lw = new QListWidgetItem("────── Separator ──────");
                lw->setForeground(QColor(120, 120, 130));
                m_itemList->addItem(lw);
            } else {
                QString text = it.label.isEmpty() ? it.targetId : it.label;
                if (!it.presetName.isEmpty()) {
                    text += QString("  [%1]").arg(it.presetName);
                } else if (it.resetToDefault) {
                    text += "  [Default]";
                }
                QString iconId = it.iconId.isEmpty() ? ToolbarIconHelper::defaultIconIdForTarget(it.targetId) : it.iconId;
                QColor col = it.badgeColor.isEmpty() ? QColor() : QColor(it.badgeColor);
                QIcon ic = ToolbarIconHelper::buildIcon(iconId, it.badgeText, col, text.left(3).toUpper());
                m_itemList->addItem(new QListWidgetItem(ic, text));
            }
        }
    }
    m_updatingUi = false;

    if (m_itemList->count() > 0 && selectRow >= 0) {
        m_itemList->setCurrentRow(std::clamp(selectRow, 0, m_itemList->count() - 1));
    }
    refreshItemInspector();
}

void ToolbarEditorDialog::onItemSelectionChanged() {
    if (m_updatingUi) return;
    refreshItemInspector();
}

void ToolbarEditorDialog::refreshItemInspector() {
    m_updatingUi = true;
    ToolbarItemSpec* it = currentItem();
    const bool editable = (it != nullptr && it->kind != "separator");
    m_inspectorBox->setEnabled(editable);

    if (!editable) {
        m_itemLabelEdit->clear();
        m_itemPresetCombo->clear();
        m_itemBadgeTextEdit->clear();
        m_currentBadgeColor.clear();
        m_iconPreviewLabel->clear();
        m_updatingUi = false;
        return;
    }

    m_itemLabelEdit->setText(it->label);
    m_itemBadgeTextEdit->setText(it->badgeText);
    m_currentBadgeColor = it->badgeColor;

    // Populate preset combo for algorithm/ppw/pcl items
    m_itemPresetCombo->clear();
    const bool supportsPresets = (it->kind == "algorithm" || it->kind == "ppw" || it->kind == "pcl");
    m_itemPresetCombo->setEnabled(supportsPresets);
    if (supportsPresets) {
        m_itemPresetCombo->addItem("(Open Current Settings)", QVariantList{"", false, "auto"});
        m_itemPresetCombo->addItem("(Reset to Default)", QVariantList{"", true, "auto"});
        auto presets = PresetRegistry::instance().presetsForTarget(
            presetTypeForKind(it->kind).toStdString(),
            it->targetId.toStdString());
        int selIdx = it->resetToDefault ? 1 : 0;
        for (const auto& p : presets) {
            QString pName = QString::fromStdString(p.name);
            QString pScope = (p.scope == PresetScope::Project) ? "project" : "global";
            QString disp = (p.scope == PresetScope::Project) ? QString("[Project] %1").arg(pName) : pName;
            m_itemPresetCombo->addItem(disp, QVariantList{pName, false, pScope});
            if (!it->presetName.isEmpty() && it->presetName == pName &&
                (it->presetScope.isEmpty() || it->presetScope == "auto" || it->presetScope == pScope)) {
                selIdx = m_itemPresetCombo->count() - 1;
            }
        }
        if (!it->presetName.isEmpty() && selIdx <= 1) {
            m_itemPresetCombo->addItem(it->presetName + " (not found)", QVariantList{it->presetName, false, it->presetScope});
            selIdx = m_itemPresetCombo->count() - 1;
        }
        m_itemPresetCombo->setCurrentIndex(selIdx);
    }

    // Select icon in combo (or add custom path entry)
    QString iconId = it->iconId.isEmpty() ? ToolbarIconHelper::defaultIconIdForTarget(it->targetId) : it->iconId;
    int iconIdx = m_itemIconCombo->findData(iconId);
    if (iconIdx < 0) {
        m_itemIconCombo->addItem(QIcon(iconId), iconId, iconId);
        iconIdx = m_itemIconCombo->count() - 1;
    }
    m_itemIconCombo->setCurrentIndex(iconIdx);

    m_updatingUi = false;
    updateIconPreview();
}

void ToolbarEditorDialog::updateIconPreview() {
    ToolbarItemSpec* it = currentItem();
    if (!it || it->kind == "separator") {
        m_iconPreviewLabel->clear();
        return;
    }
    QString iconId = it->iconId.isEmpty() ? ToolbarIconHelper::defaultIconIdForTarget(it->targetId) : it->iconId;
    QColor col = it->badgeColor.isEmpty() ? QColor() : QColor(it->badgeColor);
    QString fallback = (it->label.isEmpty() ? it->targetId : it->label).left(3).toUpper();
    QIcon ic = ToolbarIconHelper::buildIcon(iconId, it->badgeText, col, fallback);
    m_iconPreviewLabel->setPixmap(ic.pixmap(26, 26));
}

void ToolbarEditorDialog::onItemPropsChanged() {
    if (m_updatingUi) return;
    ToolbarItemSpec* it = currentItem();
    if (!it || it->kind == "separator") return;

    it->label = m_itemLabelEdit->text();
    it->iconId = m_itemIconCombo->currentData().toString();
    it->badgeText = m_itemBadgeTextEdit->text();
    it->badgeColor = m_currentBadgeColor;

    if (m_itemPresetCombo->isEnabled() && m_itemPresetCombo->currentIndex() >= 0) {
        QVariantList data = m_itemPresetCombo->currentData().toList();
        if (data.size() == 3) {
            it->presetName = data[0].toString();
            it->resetToDefault = data[1].toBool();
            it->presetScope = data[2].toString();
        }
    }

    updateIconPreview();
    if (auto* lw = m_itemList->currentItem()) {
        QString text = it->label.isEmpty() ? it->targetId : it->label;
        if (!it->presetName.isEmpty()) text += QString("  [%1]").arg(it->presetName);
        else if (it->resetToDefault) text += "  [Default]";
        QString iconId = it->iconId.isEmpty() ? ToolbarIconHelper::defaultIconIdForTarget(it->targetId) : it->iconId;
        QColor col = it->badgeColor.isEmpty() ? QColor() : QColor(it->badgeColor);
        lw->setText(text);
        lw->setIcon(ToolbarIconHelper::buildIcon(iconId, it->badgeText, col, text.left(3).toUpper()));
    }
}

void ToolbarEditorDialog::onBrowseIconFile() {
    QString path = QFileDialog::getOpenFileName(this, "Choose Custom Icon", QString(),
                                                "Images (*.png *.svg *.jpg *.ico);;All Files (*)");
    if (path.isEmpty()) return;
    int idx = m_itemIconCombo->findData(path);
    if (idx < 0) {
        m_itemIconCombo->addItem(QIcon(path), path, path);
        idx = m_itemIconCombo->count() - 1;
    }
    m_itemIconCombo->setCurrentIndex(idx);
    onItemPropsChanged();
}

void ToolbarEditorDialog::onPickBadgeColor() {
    QColor init = m_currentBadgeColor.isEmpty() ? QColor("#007acc") : QColor(m_currentBadgeColor);
    QColor chosen = QColorDialog::getColor(init, this, "Choose Badge Color");
    if (!chosen.isValid()) return;
    m_currentBadgeColor = chosen.name();
    onItemPropsChanged();
}

void ToolbarEditorDialog::onMoveItemUp() {
    ToolbarSpec* tb = currentToolbar();
    int row = m_itemList->currentRow();
    if (!tb || row <= 0 || row >= tb->items.size()) return;
    tb->items.swapItemsAt(row, row - 1);
    refreshItemList(row - 1);
}

void ToolbarEditorDialog::onMoveItemDown() {
    ToolbarSpec* tb = currentToolbar();
    int row = m_itemList->currentRow();
    if (!tb || row < 0 || row + 1 >= tb->items.size()) return;
    tb->items.swapItemsAt(row, row + 1);
    refreshItemList(row + 1);
}

void ToolbarEditorDialog::onAddSeparator() {
    ToolbarSpec* tb = currentToolbar();
    if (!tb) return;
    int row = m_itemList->currentRow();
    int insertAt = (row >= 0 && row < tb->items.size()) ? (row + 1) : tb->items.size();
    tb->items.insert(insertAt, ToolbarItemSpec::makeSeparator());
    refreshItemList(insertAt);
}

void ToolbarEditorDialog::onRemoveItem() {
    ToolbarSpec* tb = currentToolbar();
    int row = m_itemList->currentRow();
    if (!tb || row < 0 || row >= tb->items.size()) return;
    tb->items.removeAt(row);
    refreshItemList(std::min(row, static_cast<int>(tb->items.size()) - 1));
}

void ToolbarEditorDialog::populatePalette() {
    m_paletteTree->clear();
    QMap<QString, QTreeWidgetItem*> catItems;

    auto getCat = [&](const QString& name) -> QTreeWidgetItem* {
        if (!catItems.contains(name)) {
            auto* c = new QTreeWidgetItem(m_paletteTree, QStringList{name});
            QFont f = c->font(0);
            f.setBold(true);
            c->setFont(0, f);
            c->setFlags(c->flags() & ~Qt::ItemIsSelectable);
            catItems[name] = c;
        }
        return catItems[name];
    };

    if (m_manager) {
        for (const auto& entry : m_manager->catalog()) {
            QTreeWidgetItem* cat = getCat(entry.category);
            auto* item = new QTreeWidgetItem(cat, QStringList{entry.label});
            item->setIcon(0, ToolbarIconHelper::buildIcon(entry.defaultIconId, QString(), QColor(), entry.label.left(3).toUpper()));
            item->setData(0, Qt::UserRole, entry.kind);
            item->setData(0, Qt::UserRole + 1, entry.targetId);
            item->setData(0, Qt::UserRole + 2, entry.label);
            item->setData(0, Qt::UserRole + 3, QString()); // presetName
            item->setData(0, Qt::UserRole + 4, entry.defaultIconId);
        }
    }

    // Add Saved Presets branch so users can add any preset directly in one double-click
    auto allPresets = PresetRegistry::instance().allPresets();
    if (!allPresets.empty()) {
        QTreeWidgetItem* presetCat = getCat("Saved Presets");
        for (const auto& p : allPresets) {
            QString kind = (p.targetType == "ppw") ? "ppw"
                         : (p.targetType == "pcl") ? "pcl" : "algorithm";
            QString targetId = QString::fromStdString(p.targetId);
            QString presetName = QString::fromStdString(p.name);
            QString disp = QString("%1: %2%3")
                               .arg(targetId, presetName,
                                    p.scope == PresetScope::Project ? " [Project]" : "");
            QString iconId = ToolbarIconHelper::defaultIconIdForTarget(targetId);
            auto* item = new QTreeWidgetItem(presetCat, QStringList{disp});
            item->setIcon(0, ToolbarIconHelper::buildIcon(iconId, presetName.left(3).toUpper(), QColor("#007acc")));
            item->setData(0, Qt::UserRole, kind);
            item->setData(0, Qt::UserRole + 1, targetId);
            item->setData(0, Qt::UserRole + 2, presetName);
            item->setData(0, Qt::UserRole + 3, presetName);
            item->setData(0, Qt::UserRole + 4, iconId);
        }
    }

    m_paletteTree->expandAll();
}

void ToolbarEditorDialog::onPaletteFilterChanged(const QString& text) {
    const QString needle = text.trimmed().toLower();
    for (int i = 0; i < m_paletteTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem* cat = m_paletteTree->topLevelItem(i);
        bool anyVisible = false;
        for (int j = 0; j < cat->childCount(); ++j) {
            QTreeWidgetItem* ch = cat->child(j);
            bool match = needle.isEmpty() || ch->text(0).toLower().contains(needle) ||
                         ch->data(0, Qt::UserRole + 1).toString().toLower().contains(needle);
            ch->setHidden(!match);
            if (match) anyVisible = true;
        }
        cat->setHidden(!anyVisible);
    }
}

void ToolbarEditorDialog::onAddFromPalette() {
    ToolbarSpec* tb = currentToolbar();
    QTreeWidgetItem* sel = m_paletteTree->currentItem();
    if (!tb || !sel || !sel->parent()) return;

    ToolbarItemSpec item;
    item.kind       = sel->data(0, Qt::UserRole).toString();
    item.targetId   = sel->data(0, Qt::UserRole + 1).toString();
    item.label      = sel->data(0, Qt::UserRole + 2).toString();
    item.presetName = sel->data(0, Qt::UserRole + 3).toString();
    item.presetScope = "auto";
    item.iconId     = sel->data(0, Qt::UserRole + 4).toString();
    if (!item.presetName.isEmpty()) {
        item.badgeText = item.presetName.left(4).toUpper();
        item.badgeColor = "#007acc";
    }

    int row = m_itemList->currentRow();
    int insertAt = (row >= 0 && row < tb->items.size()) ? (row + 1) : tb->items.size();
    tb->items.insert(insertAt, item);
    refreshItemList(insertAt);
}

void ToolbarEditorDialog::onResetDefaults() {
    if (QMessageBox::question(this, "Reset Toolbars",
                              "Reset all toolbars back to the default File & Image, Preprocessing, and Postprocessing toolbars?")
        != QMessageBox::Yes) {
        return;
    }
    m_specs = ToolbarManager::createStarterToolbars();
    refreshToolbarList(0);
}

} // namespace blastro
