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

#include <QColor>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>
#include <QToolBar>
#include <functional>

class QAction;
class QMainWindow;
class QMenu;

namespace blastro {

/// Describes one button or separator on a customizable toolbar.
struct ToolbarItemSpec {
    QString kind;           // "action", "algorithm", "ppw", "pcl", "cli_plugin", "separator"
    QString targetId;       // e.g. "file.open_image", "Stretching", "PPW", "BlurXTerminator"
    QString presetName;     // Empty = open preserving current state (or reset if resetToDefault)
    QString presetScope;    // "auto", "global", "project"
    bool resetToDefault = false;
    QString label;          // Optional display label (defaults to target display name or preset name)
    QString iconId;         // Built-in icon ID, "monogram", or custom image path
    QString badgeText;      // Optional short badge/monogram text (customizable)
    QString badgeColor;     // Optional hex color e.g. "#007acc" (customizable)

    QJsonObject toJson() const;
    static ToolbarItemSpec fromJson(const QJsonObject& obj);
    static ToolbarItemSpec makeSeparator();
    static ToolbarItemSpec makeAction(const QString& actionId, const QString& label = QString());
    static ToolbarItemSpec makeTool(const QString& kind,
                                    const QString& targetId,
                                    const QString& label = QString(),
                                    const QString& presetName = QString(),
                                    const QString& badgeText = QString(),
                                    const QString& badgeColor = QString());
};

enum class ToolbarLabelStyle {
    FollowGlobal = 0,
    IconOnly = 1,
    TextUnderIcon = 2,
    TextBesideIcon = 3
};

/// Describes a dockable toolbar and its ordered list of items.
struct ToolbarSpec {
    QString id;
    QString name;
    bool visible = true;
    Qt::ToolBarArea defaultArea = Qt::TopToolBarArea;
    ToolbarLabelStyle labelStyle = ToolbarLabelStyle::FollowGlobal;
    int iconSize = 22;
    QList<ToolbarItemSpec> items;

    QJsonObject toJson() const;
    static ToolbarSpec fromJson(const QJsonObject& obj);
};

/// Catalog entry representing a launchable action, algorithm, or plugin for the editor palette.
struct ToolbarCatalogEntry {
    QString kind;       // "action", "algorithm", "ppw", "pcl", "cli_plugin"
    QString targetId;
    QString label;
    QString category;   // "File & Image", "Workspace", "Preprocessing", "Postprocessing", "Automation", "Plugins"
    QString defaultIconId;
};

/// Manages creation, docking, right-click preset menus, customization, and JSON persistence
/// of all user-configurable dockable toolbars on MainWindow.
class ToolbarManager : public QObject {
    Q_OBJECT
public:
    using ActionLookupFn = std::function<QAction*(const QString& actionId)>;
    using LaunchToolFn   = std::function<bool(const QString& kind,
                                              const QString& targetId,
                                              const QString& presetName,
                                              const QString& presetScope,
                                              bool resetToDefault)>;
    using CatalogProviderFn = std::function<QList<ToolbarCatalogEntry>()>;

    explicit ToolbarManager(QMainWindow* mainWindow, QObject* parent = nullptr);
    ~ToolbarManager() override = default;

    void setCallbacks(ActionLookupFn actionLookup,
                      LaunchToolFn launchTool,
                      CatalogProviderFn catalogProvider);

    static QString defaultConfigPath();

    /// Loads toolbar specs & dock state from disk (or creates starter toolbars if missing).
    void load(const QString& path = QString());

    /// Saves current toolbar specs & QMainWindow dock state to disk.
    void save(const QString& path = QString()) const;

    /// Resets to the 3 starter toolbars (File & Image, Preprocessing, Postprocessing).
    void resetToDefaults();

    /// Rebuilds all QToolBar widgets on MainWindow from m_specs.
    void rebuildToolbars();

    /// Populates a "Toolbars" menu (for Window -> Toolbars).
    void populateToolbarsMenu(QMenu* menu);

    /// Opens the ToolbarEditorDialog (optionally focusing a specific toolbar/item).
    void openEditor(const QString& selectToolbarId = QString(), int selectItemIndex = -1);

    /// Pins a tool/preset to an existing toolbar (or prompts to create a new toolbar if toolbarId is empty).
    void pinPresetToToolbar(const QString& targetType,
                            const QString& targetId,
                            const QString& presetName,
                            const QString& toolbarId);

    const QList<ToolbarSpec>& specs() const { return m_specs; }
    void setSpecs(const QList<ToolbarSpec>& specs);

    ToolbarLabelStyle globalLabelStyle() const { return m_globalLabelStyle; }
    void setGlobalLabelStyle(ToolbarLabelStyle style);

    QList<QPair<QString, QString>> toolbarIdAndNames() const;
    QList<ToolbarCatalogEntry> catalog() const;

    static QList<ToolbarSpec> createStarterToolbars();
    static Qt::ToolButtonStyle toQtToolButtonStyle(ToolbarLabelStyle style, ToolbarLabelStyle globalFallback);

signals:
    void toolbarsChanged();

private:
    QToolBar* buildSingleToolbar(const ToolbarSpec& spec);
    void showToolButtonContextMenu(const QString& toolbarId, int itemIndex, const QPoint& globalPos);
    void showToolbarContextMenu(const QString& toolbarId, const QPoint& globalPos);
    QString resolveItemDisplayLabel(const ToolbarItemSpec& item) const;
    QString generateUniqueToolbarId(const QString& baseName) const;

    QMainWindow* m_mainWindow = nullptr;
    ActionLookupFn m_actionLookup;
    LaunchToolFn m_launchTool;
    CatalogProviderFn m_catalogProvider;

    QString m_configPath;
    QList<ToolbarSpec> m_specs;
    QMap<QString, QToolBar*> m_toolbars;
    ToolbarLabelStyle m_globalLabelStyle = ToolbarLabelStyle::IconOnly;
    QByteArray m_savedDockState;
};

} // namespace blastro
