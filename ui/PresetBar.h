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

#include "core/PresetRegistry.h"
#include <QDialog>
#include <QJsonObject>
#include <QWidget>
#include <functional>
#include <map>
#include <string>

class QBoxLayout;
class QMenu;
class QToolButton;
class QTableWidget;

namespace blastro {

/// Compact per-window preset menu button (down arrow) placed at the bottom-left
/// of AlgorithmDialogs, PCL Process Interfaces, and PreprocessingWizardDialog.
class PresetBar : public QWidget {
    Q_OBJECT
public:
    using CaptureFn = std::function<std::pair<std::map<std::string, std::string>, QJsonObject>()>;
    using ApplyFn   = std::function<void(const std::map<std::string, std::string>&, const QJsonObject&)>;
    using ResetFn   = std::function<void()>;

    PresetBar(const std::string& targetType,
              const std::string& targetId,
              CaptureFn captureFn,
              ApplyFn applyFn,
              ResetFn resetFn = nullptr,
              QWidget* parent = nullptr);

    /// Places this preset menu button at the bottom-left of a dialog's root layout.
    /// If the last item in rootLayout is an QHBoxLayout (standard bottom button bar),
    /// inserts at index 0; otherwise appends a new bottom-left QHBoxLayout.
    void attachToLayout(QBoxLayout* rootLayout);

    /// Captures the current dialog state as the clean default snapshot for "Reset to Defaults".
    void captureDefaultSnapshot();

    /// Refreshes the preset menu from PresetRegistry.
    void refreshPresets();

    /// Marks the currently selected preset as modified (shows "*" indicator).
    void markModified(bool modified = true);

    /// Programmatically applies a saved preset by name (Project-first unless scope specified).
    bool applyPresetByName(const std::string& name, std::optional<PresetScope> scope = std::nullopt);

    /// Resets the dialog back to its captured default snapshot.
    void resetToDefaults();

    /// Registers a global handler used by the "Pin to Toolbar ->" submenu in PresetBar.
    using ListToolbarsFn = std::function<QList<QPair<QString, QString>>()>; // (id, displayName)
    using PinToToolbarFn = std::function<void(const QString& targetType,
                                              const QString& targetId,
                                              const QString& presetName,
                                              const QString& toolbarId)>;
    static void setToolbarPinHandler(ListToolbarsFn listFn, PinToToolbarFn pinFn);

    /// Generic widget-tree state capture/restore helpers (used for PCL Process Interfaces).
    static QJsonObject captureWidgetState(QWidget* root);
    static void restoreWidgetState(QWidget* root, const QJsonObject& state);

private slots:
    void rebuildMenu();
    void onSaveClicked();
    void onSaveAsClicked();
    void onRenameClicked();
    void onDeleteClicked();
    void onCopyScopeClicked();
    void onResetDefaultsClicked();
    void onCopyWorkflowStepJson();

private:
    bool currentSelection(std::string& outName, PresetScope& outScope) const;
    void applyPreset(const std::string& name, PresetScope scope);
    void updateButtonTooltip();

    std::string m_targetType;
    std::string m_targetId;
    CaptureFn m_captureFn;
    ApplyFn m_applyFn;
    ResetFn m_resetFn;

    std::map<std::string, std::string> m_defaultParams;
    QJsonObject m_defaultState;
    bool m_hasDefaultSnapshot = false;
    bool m_hasSelection = false;
    std::string m_selectedName;
    PresetScope m_selectedScope = PresetScope::Global;
    bool m_modified = false;
    bool m_applying = false;

    QToolButton* m_menuBtn = nullptr;
    QMenu* m_menu = nullptr;
};

/// Lightweight manager dialog accessible via Presets -> Manage Presets
class PresetManagerDialog : public QDialog {
    Q_OBJECT
public:
    explicit PresetManagerDialog(QWidget* parent = nullptr);

private slots:
    void refreshTable();
    void onImportClicked();
    void onExportClicked();
    void onDeleteClicked();
    void onMoveScopeClicked();

private:
    QTableWidget* m_table = nullptr;
};

} // namespace blastro
