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

#include "ui/ToolbarManager.h"
#include <QDialog>
#include <QList>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QSpinBox;
class QTreeWidget;

namespace blastro {

/// Interactive dialog for creating, deleting, reordering, and customizing dockable toolbars,
/// including preset binding and customizable icon/badge text & color.
class ToolbarEditorDialog : public QDialog {
    Q_OBJECT
public:
    ToolbarEditorDialog(ToolbarManager* manager,
                        const QString& selectToolbarId = QString(),
                        int selectItemIndex = -1,
                        QWidget* parent = nullptr);

    QList<ToolbarSpec> resultSpecs() const { return m_specs; }

private slots:
    void onToolbarSelectionChanged();
    void onNewToolbar();
    void onRenameToolbar();
    void onDuplicateToolbar();
    void onDeleteToolbar();
    void onToolbarPropsChanged();

    void onItemSelectionChanged();
    void onMoveItemUp();
    void onMoveItemDown();
    void onAddSeparator();
    void onRemoveItem();
    void onItemPropsChanged();
    void onBrowseIconFile();
    void onPickBadgeColor();

    void onAddFromPalette();
    void onPaletteFilterChanged(const QString& text);
    void onResetDefaults();

private:
    void refreshToolbarList(int selectRow = -1);
    void refreshItemList(int selectRow = -1);
    void refreshItemInspector();
    void populatePalette();
    void updateIconPreview();
    ToolbarSpec* currentToolbar();
    ToolbarItemSpec* currentItem();

    ToolbarManager* m_manager = nullptr;
    QList<ToolbarSpec> m_specs;
    bool m_updatingUi = false;

    // Left panel: toolbars
    QListWidget* m_toolbarList = nullptr;
    QCheckBox* m_tbVisibleCheck = nullptr;
    QComboBox* m_tbLabelStyleCombo = nullptr;
    QSpinBox* m_tbIconSizeSpin = nullptr;

    // Center panel: items + inspector
    QListWidget* m_itemList = nullptr;
    QWidget* m_inspectorBox = nullptr;
    QLabel* m_iconPreviewLabel = nullptr;
    QLineEdit* m_itemLabelEdit = nullptr;
    QComboBox* m_itemPresetCombo = nullptr;
    QComboBox* m_itemIconCombo = nullptr;
    QLineEdit* m_itemBadgeTextEdit = nullptr;
    QPushButton* m_badgeColorBtn = nullptr;
    QString m_currentBadgeColor;

    // Right panel: catalog palette
    QLineEdit* m_paletteSearch = nullptr;
    QTreeWidget* m_paletteTree = nullptr;
};

} // namespace blastro
