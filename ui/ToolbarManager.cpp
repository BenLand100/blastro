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

#include "ui/ToolbarManager.h"
#include "ui/ToolbarIconHelper.h"
#include "ui/ToolbarEditorDialog.h"
#include "core/PresetRegistry.h"

#include <QAction>
#include <QActionGroup>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonDocument>
#include <QMainWindow>
#include <QMenu>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QToolBar>
#include <QToolButton>
#include <QUuid>

namespace blastro {

namespace {

QString labelStyleToString(ToolbarLabelStyle s) {
    switch (s) {
        case ToolbarLabelStyle::IconOnly:       return "icon_only";
        case ToolbarLabelStyle::TextUnderIcon:  return "text_under";
        case ToolbarLabelStyle::TextBesideIcon: return "text_beside";
        case ToolbarLabelStyle::FollowGlobal:
        default:                                return "follow_global";
    }
}

ToolbarLabelStyle labelStyleFromString(const QString& s) {
    if (s == "icon_only")   return ToolbarLabelStyle::IconOnly;
    if (s == "text_under")  return ToolbarLabelStyle::TextUnderIcon;
    if (s == "text_beside") return ToolbarLabelStyle::TextBesideIcon;
    return ToolbarLabelStyle::FollowGlobal;
}

QString areaToString(Qt::ToolBarArea a) {
    switch (a) {
        case Qt::LeftToolBarArea:   return "left";
        case Qt::RightToolBarArea:  return "right";
        case Qt::BottomToolBarArea: return "bottom";
        case Qt::TopToolBarArea:
        default:                    return "top";
    }
}

Qt::ToolBarArea areaFromString(const QString& s) {
    if (s == "left")   return Qt::LeftToolBarArea;
    if (s == "right")  return Qt::RightToolBarArea;
    if (s == "bottom") return Qt::BottomToolBarArea;
    return Qt::TopToolBarArea;
}

QString presetTargetTypeForKind(const QString& kind) {
    if (kind == "ppw") return "ppw";
    if (kind == "pcl") return "pcl";
    return "algorithm";
}

QString toolbarStylesheet() {
    return
        "QToolBar {"
        "  background-color: #1c1c1e;"
        "  border-bottom: 1px solid #2e2e32;"
        "  border-right: 1px solid #2e2e32;"
        "  spacing: 2px;"
        "  padding: 2px 4px;"
        "}"
        "QToolBar::separator {"
        "  background-color: #3a3a40;"
        "  width: 1px;"
        "  height: 1px;"
        "  margin: 4px 5px;"
        "}"
        "QToolBar::handle:horizontal {"
        "  width: 8px;"
        "  background-color: transparent;"
        "  border-left: 2px dotted #4a4a52;"
        "  margin: 4px 2px;"
        "}"
        "QToolBar::handle:vertical {"
        "  height: 8px;"
        "  background-color: transparent;"
        "  border-top: 2px dotted #4a4a52;"
        "  margin: 2px 4px;"
        "}"
        "QToolButton {"
        "  background-color: transparent;"
        "  color: #dcdce0;"
        "  border: 1px solid transparent;"
        "  border-radius: 4px;"
        "  padding: 3px 5px;"
        "  font-size: 10px;"
        "}"
        "QToolButton:hover {"
        "  background-color: #2d2d32;"
        "  border: 1px solid #484852;"
        "}"
        "QToolButton:pressed {"
        "  background-color: #007acc;"
        "  border: 1px solid #0098ff;"
        "  color: #ffffff;"
        "}"
        "QToolButton:checked {"
        "  background-color: #005a99;"
        "  border: 1px solid #007acc;"
        "  color: #ffffff;"
        "}"
        "QToolButton:disabled {"
        "  color: #55555a;"
        "}";
}

} // namespace

// ─── ToolbarItemSpec ─────────────────────────────────────────────────────────

QJsonObject ToolbarItemSpec::toJson() const {
    QJsonObject o;
    o["kind"] = kind;
    if (!targetId.isEmpty())    o["target_id"] = targetId;
    if (!presetName.isEmpty())  o["preset_name"] = presetName;
    if (!presetScope.isEmpty()) o["preset_scope"] = presetScope;
    if (resetToDefault)         o["reset_to_default"] = true;
    if (!label.isEmpty())       o["label"] = label;
    if (!iconId.isEmpty())      o["icon_id"] = iconId;
    if (!badgeText.isEmpty())   o["badge_text"] = badgeText;
    if (!badgeColor.isEmpty())  o["badge_color"] = badgeColor;
    return o;
}

ToolbarItemSpec ToolbarItemSpec::fromJson(const QJsonObject& obj) {
    ToolbarItemSpec item;
    item.kind           = obj["kind"].toString("separator");
    item.targetId       = obj["target_id"].toString();
    item.presetName     = obj["preset_name"].toString();
    item.presetScope    = obj["preset_scope"].toString("auto");
    item.resetToDefault = obj["reset_to_default"].toBool(false);
    item.label          = obj["label"].toString();
    item.iconId         = obj["icon_id"].toString();
    item.badgeText      = obj["badge_text"].toString();
    item.badgeColor     = obj["badge_color"].toString();
    return item;
}

ToolbarItemSpec ToolbarItemSpec::makeSeparator() {
    ToolbarItemSpec s;
    s.kind = "separator";
    return s;
}

ToolbarItemSpec ToolbarItemSpec::makeAction(const QString& actionId, const QString& label) {
    ToolbarItemSpec s;
    s.kind = "action";
    s.targetId = actionId;
    s.label = label;
    s.iconId = ToolbarIconHelper::defaultIconIdForTarget(actionId);
    return s;
}

ToolbarItemSpec ToolbarItemSpec::makeTool(const QString& kind,
                                          const QString& targetId,
                                          const QString& label,
                                          const QString& presetName,
                                          const QString& badgeText,
                                          const QString& badgeColor) {
    ToolbarItemSpec s;
    s.kind = kind;
    s.targetId = targetId;
    s.label = label;
    s.presetName = presetName;
    s.presetScope = "auto";
    s.iconId = ToolbarIconHelper::defaultIconIdForTarget(targetId);
    s.badgeText = badgeText;
    s.badgeColor = badgeColor;
    return s;
}

// ─── ToolbarSpec ─────────────────────────────────────────────────────────────

QJsonObject ToolbarSpec::toJson() const {
    QJsonObject o;
    o["id"] = id;
    o["name"] = name;
    o["visible"] = visible;
    o["default_area"] = areaToString(defaultArea);
    o["label_style"] = labelStyleToString(labelStyle);
    o["icon_size"] = iconSize;
    QJsonArray arr;
    for (const auto& item : items) {
        arr.append(item.toJson());
    }
    o["items"] = arr;
    return o;
}

ToolbarSpec ToolbarSpec::fromJson(const QJsonObject& obj) {
    ToolbarSpec spec;
    spec.id          = obj["id"].toString();
    spec.name        = obj["name"].toString("Toolbar");
    spec.visible     = obj["visible"].toBool(true);
    spec.defaultArea = areaFromString(obj["default_area"].toString("top"));
    spec.labelStyle  = labelStyleFromString(obj["label_style"].toString("follow_global"));
    spec.iconSize    = std::clamp(obj["icon_size"].toInt(22), 16, 40);
    for (const auto& val : obj["items"].toArray()) {
        spec.items.append(ToolbarItemSpec::fromJson(val.toObject()));
    }
    return spec;
}

// ─── ToolbarManager ──────────────────────────────────────────────────────────

ToolbarManager::ToolbarManager(QMainWindow* mainWindow, QObject* parent)
    : QObject(parent),
      m_mainWindow(mainWindow),
      m_configPath(defaultConfigPath()) {
    connect(&PresetRegistry::instance(), &PresetRegistry::presetsChanged,
            this, [this](const QString&, const QString&) {
                rebuildToolbars();
            });
}

void ToolbarManager::setCallbacks(ActionLookupFn actionLookup,
                                  LaunchToolFn launchTool,
                                  CatalogProviderFn catalogProvider) {
    m_actionLookup = std::move(actionLookup);
    m_launchTool = std::move(launchTool);
    m_catalogProvider = std::move(catalogProvider);
}

QString ToolbarManager::defaultConfigPath() {
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + "/.config/BLastro";
    }
    return QDir(configDir).filePath("toolbars.json");
}

QList<ToolbarSpec> ToolbarManager::createStarterToolbars() {
    ToolbarSpec fileImg;
    fileImg.id = "file_image";
    fileImg.name = "File & Image";
    fileImg.defaultArea = Qt::TopToolBarArea;
    fileImg.items = {
        ToolbarItemSpec::makeAction("file.open_image",    "Open"),
        ToolbarItemSpec::makeAction("file.open_batch",    "Batch"),
        ToolbarItemSpec::makeAction("file.save_image",    "Save"),
        ToolbarItemSpec::makeAction("file.export_image",  "Export"),
        ToolbarItemSpec::makeSeparator(),
        ToolbarItemSpec::makeAction("file.open_project",  "Open Proj"),
        ToolbarItemSpec::makeAction("file.save_project",  "Save Proj"),
        ToolbarItemSpec::makeSeparator(),
        ToolbarItemSpec::makeAction("image.undo",         "Undo"),
        ToolbarItemSpec::makeAction("image.redo",         "Redo"),
        ToolbarItemSpec::makeAction("image.history",      "History"),
        ToolbarItemSpec::makeSeparator(),
        ToolbarItemSpec::makeAction("image.clone",        "Clone"),
        ToolbarItemSpec::makeAction("image.crop",         "Crop"),
        ToolbarItemSpec::makeAction("image.show_mask",    "Mask"),
        ToolbarItemSpec::makeSeparator(),
        ToolbarItemSpec::makeAction("workspace.minimize_all", "Min Tiles"),
        ToolbarItemSpec::makeAction("workspace.restore_all",  "Restore")
    };

    ToolbarSpec preproc;
    preproc.id = "preprocessing";
    preproc.name = "Preprocessing";
    preproc.defaultArea = Qt::TopToolBarArea;
    preproc.items = {
        ToolbarItemSpec::makeTool("ppw",       "PPW",         "PPW"),
        ToolbarItemSpec::makeSeparator(),
        ToolbarItemSpec::makeTool("algorithm", "Calibration", "Calibrate"),
        ToolbarItemSpec::makeTool("algorithm", "Debayer",     "Debayer"),
        ToolbarItemSpec::makeTool("algorithm", "StarFinding", "Stars"),
        ToolbarItemSpec::makeTool("algorithm", "Register",    "Register"),
        ToolbarItemSpec::makeTool("algorithm", "Align",       "Align"),
        ToolbarItemSpec::makeTool("algorithm", "Stacking",    "Stack")
    };

    ToolbarSpec postproc;
    postproc.id = "postprocessing";
    postproc.name = "Postprocessing";
    postproc.defaultArea = Qt::TopToolBarArea;
    postproc.items = {
        ToolbarItemSpec::makeTool("algorithm", "BackgroundExtraction", "BGE"),
        ToolbarItemSpec::makeTool("algorithm", "Platesolve",           "Platesolve"),
        ToolbarItemSpec::makeTool("algorithm", "ColorCalibration",     "Color"),
        ToolbarItemSpec::makeTool("algorithm", "SCNR",                 "SCNR"),
        ToolbarItemSpec::makeTool("algorithm", "ChannelOperations",    "Channels"),
        ToolbarItemSpec::makeTool("algorithm", "FrameAlignment",       "Frame Align"),
        ToolbarItemSpec::makeTool("algorithm", "RangeMask",            "Range Mask"),
        ToolbarItemSpec::makeTool("algorithm", "Stretching",           "Stretch"),
        ToolbarItemSpec::makeTool("algorithm", "PixelMath",            "PixelMath")
    };

    return { fileImg, preproc, postproc };
}

Qt::ToolButtonStyle ToolbarManager::toQtToolButtonStyle(ToolbarLabelStyle style, ToolbarLabelStyle globalFallback) {
    ToolbarLabelStyle eff = (style == ToolbarLabelStyle::FollowGlobal) ? globalFallback : style;
    switch (eff) {
        case ToolbarLabelStyle::TextUnderIcon:  return Qt::ToolButtonTextUnderIcon;
        case ToolbarLabelStyle::TextBesideIcon: return Qt::ToolButtonTextBesideIcon;
        case ToolbarLabelStyle::IconOnly:
        default:                                return Qt::ToolButtonIconOnly;
    }
}

void ToolbarManager::load(const QString& path) {
    if (!path.isEmpty()) m_configPath = path;

    QFile f(m_configPath);
    if (f.exists() && f.open(QIODevice::ReadOnly)) {
        QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
        f.close();
        if (doc.isObject()) {
            QJsonObject root = doc.object();
            m_globalLabelStyle = labelStyleFromString(root["global_label_style"].toString("icon_only"));
            if (m_globalLabelStyle == ToolbarLabelStyle::FollowGlobal) {
                m_globalLabelStyle = ToolbarLabelStyle::IconOnly;
            }
            m_savedDockState = QByteArray::fromBase64(root["dock_state_b64"].toString().toLatin1());

            QList<ToolbarSpec> loaded;
            for (const auto& val : root["toolbars"].toArray()) {
                ToolbarSpec sp = ToolbarSpec::fromJson(val.toObject());
                if (!sp.id.isEmpty()) loaded.append(sp);
            }
            if (!loaded.isEmpty()) {
                m_specs = loaded;
                rebuildToolbars();
                if (m_mainWindow && !m_savedDockState.isEmpty()) {
                    m_mainWindow->restoreState(m_savedDockState);
                }
                return;
            }
        }
    }

    // First run or invalid file: populate starter toolbars
    m_globalLabelStyle = ToolbarLabelStyle::IconOnly;
    m_savedDockState.clear();
    m_specs = createStarterToolbars();
    rebuildToolbars();
}

void ToolbarManager::save(const QString& path) const {
    const QString targetPath = path.isEmpty() ? m_configPath : path;
    if (targetPath.isEmpty()) return;

    QJsonObject root;
    root["version"] = 1;
    root["global_label_style"] = labelStyleToString(m_globalLabelStyle);

    QJsonArray arr;
    for (const auto& spec : m_specs) {
        ToolbarSpec copy = spec;
        if (auto* tb = m_toolbars.value(spec.id, nullptr)) {
            copy.visible = !tb->isHidden();
            if (m_mainWindow) {
                Qt::ToolBarArea area = m_mainWindow->toolBarArea(tb);
                if (area != Qt::NoToolBarArea) copy.defaultArea = area;
            }
        }
        arr.append(copy.toJson());
    }
    root["toolbars"] = arr;

    if (m_mainWindow) {
        root["dock_state_b64"] = QString::fromLatin1(m_mainWindow->saveState().toBase64());
    } else if (!m_savedDockState.isEmpty()) {
        root["dock_state_b64"] = QString::fromLatin1(m_savedDockState.toBase64());
    }

    QFileInfo fi(targetPath);
    fi.dir().mkpath(".");
    QFile f(targetPath);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
        f.close();
    }
}

void ToolbarManager::resetToDefaults() {
    m_savedDockState.clear();
    m_specs = createStarterToolbars();
    rebuildToolbars();
    save();
    emit toolbarsChanged();
}

void ToolbarManager::setSpecs(const QList<ToolbarSpec>& specs) {
    if (m_mainWindow && !m_toolbars.isEmpty()) {
        m_savedDockState = m_mainWindow->saveState();
    }
    m_specs = specs;
    rebuildToolbars();
    if (m_mainWindow && !m_savedDockState.isEmpty()) {
        m_mainWindow->restoreState(m_savedDockState);
    }
    save();
    emit toolbarsChanged();
}

void ToolbarManager::setGlobalLabelStyle(ToolbarLabelStyle style) {
    if (style == ToolbarLabelStyle::FollowGlobal) {
        style = ToolbarLabelStyle::IconOnly;
    }
    m_globalLabelStyle = style;
    for (const auto& spec : m_specs) {
        if (auto* tb = m_toolbars.value(spec.id, nullptr)) {
            tb->setToolButtonStyle(toQtToolButtonStyle(spec.labelStyle, m_globalLabelStyle));
        }
    }
    save();
    emit toolbarsChanged();
}

QList<QPair<QString, QString>> ToolbarManager::toolbarIdAndNames() const {
    QList<QPair<QString, QString>> out;
    for (const auto& s : m_specs) {
        out.append({s.id, s.name});
    }
    return out;
}

QList<ToolbarCatalogEntry> ToolbarManager::catalog() const {
    if (m_catalogProvider) return m_catalogProvider();
    return {};
}

QString ToolbarManager::resolveItemDisplayLabel(const ToolbarItemSpec& item) const {
    if (!item.label.trimmed().isEmpty()) return item.label.trimmed();
    if (!item.presetName.isEmpty()) return item.presetName;
    if (m_catalogProvider) {
        for (const auto& entry : m_catalogProvider()) {
            if (entry.kind == item.kind && entry.targetId == item.targetId) {
                return entry.label;
            }
        }
    }
    return item.targetId;
}

QString ToolbarManager::generateUniqueToolbarId(const QString& baseName) const {
    QString slug = baseName.toLower();
    slug.replace(QRegularExpression("[^a-z0-9]+"), "_");
    slug.remove(QRegularExpression("^_+|_+$"));
    if (slug.isEmpty()) slug = "toolbar";

    QString cand = slug;
    int idx = 2;
    auto exists = [this](const QString& id) {
        for (const auto& s : m_specs) {
            if (s.id == id) return true;
        }
        return false;
    };
    while (exists(cand)) {
        cand = QString("%1_%2").arg(slug).arg(idx++);
    }
    return cand;
}

void ToolbarManager::rebuildToolbars() {
    if (!m_mainWindow) return;

    // Remember existing dock areas and visibility of existing toolbars before recreating
    QMap<QString, Qt::ToolBarArea> existingAreas;
    QMap<QString, bool> existingVisible;
    for (auto it = m_toolbars.begin(); it != m_toolbars.end(); ++it) {
        if (QToolBar* tb = it.value()) {
            Qt::ToolBarArea a = m_mainWindow->toolBarArea(tb);
            if (a != Qt::NoToolBarArea) existingAreas[it.key()] = a;
            existingVisible[it.key()] = !tb->isHidden();
            m_mainWindow->removeToolBar(tb);
            tb->deleteLater();
        }
    }
    m_toolbars.clear();

    for (const auto& spec : m_specs) {
        QToolBar* tb = buildSingleToolbar(spec);
        Qt::ToolBarArea area = existingAreas.value(spec.id, spec.defaultArea);
        m_mainWindow->addToolBar(area, tb);
        bool vis = existingVisible.contains(spec.id) ? existingVisible[spec.id] : spec.visible;
        tb->setVisible(vis);
        m_toolbars[spec.id] = tb;
    }
}

QToolBar* ToolbarManager::buildSingleToolbar(const ToolbarSpec& spec) {
    auto* tb = new QToolBar(spec.name, m_mainWindow);
    tb->setObjectName("BLastroToolBar_" + spec.id);
    tb->setAllowedAreas(Qt::TopToolBarArea | Qt::BottomToolBarArea |
                        Qt::LeftToolBarArea | Qt::RightToolBarArea);
    tb->setMovable(true);
    tb->setFloatable(true);
    tb->setIconSize(QSize(spec.iconSize, spec.iconSize));
    tb->setToolButtonStyle(toQtToolButtonStyle(spec.labelStyle, m_globalLabelStyle));
    tb->setStyleSheet(toolbarStylesheet());
    tb->setContextMenuPolicy(Qt::CustomContextMenu);

    const QString tbId = spec.id;
    connect(tb, &QWidget::customContextMenuRequested, this, [this, tb, tbId](const QPoint& pos) {
        showToolbarContextMenu(tbId, tb->mapToGlobal(pos));
    });

    for (int idx = 0; idx < spec.items.size(); ++idx) {
        const ToolbarItemSpec& item = spec.items[idx];
        if (item.kind == "separator") {
            tb->addSeparator();
            continue;
        }

        const QString displayLabel = resolveItemDisplayLabel(item);
        const QString iconId = item.iconId.isEmpty()
                                   ? ToolbarIconHelper::defaultIconIdForTarget(item.targetId)
                                   : item.iconId;
        const QColor badgeCol = item.badgeColor.isEmpty() ? QColor() : QColor(item.badgeColor);
        const QString fallbackMono = displayLabel.left(3).toUpper();
        QIcon icon = ToolbarIconHelper::buildIcon(iconId, item.badgeText, badgeCol, fallbackMono);

        if (item.kind == "action" && m_actionLookup) {
            if (QAction* baseAct = m_actionLookup(item.targetId)) {
                // Mirror enabled/checkable state of the underlying MainWindow QAction
                auto* tbAct = new QAction(icon, displayLabel, tb);
                tbAct->setCheckable(baseAct->isCheckable());
                tbAct->setChecked(baseAct->isChecked());
                tbAct->setEnabled(baseAct->isEnabled());
                QString tip = baseAct->toolTip().isEmpty() ? baseAct->text().remove('&') : baseAct->toolTip();
                if (!baseAct->shortcut().isEmpty()) {
                    tip += QString(" (%1)").arg(baseAct->shortcut().toString(QKeySequence::NativeText));
                }
                tbAct->setToolTip(tip);

                connect(tbAct, &QAction::triggered, baseAct, &QAction::trigger);
                connect(baseAct, &QAction::changed, tbAct, [baseAct, tbAct]() {
                    tbAct->setEnabled(baseAct->isEnabled());
                    tbAct->setCheckable(baseAct->isCheckable());
                    tbAct->setChecked(baseAct->isChecked());
                });
                tb->addAction(tbAct);
                if (auto* btn = qobject_cast<QToolButton*>(tb->widgetForAction(tbAct))) {
                    btn->setContextMenuPolicy(Qt::CustomContextMenu);
                    connect(btn, &QWidget::customContextMenuRequested, this, [this, btn, tbId, idx](const QPoint& pos) {
                        showToolButtonContextMenu(tbId, idx, btn->mapToGlobal(pos));
                    });
                }
            }
            continue;
        }

        // Algorithm / PPW / PCL / CLI plugin button
        auto* act = new QAction(icon, displayLabel, tb);
        QString tip = displayLabel;
        if (!item.presetName.isEmpty()) {
            bool exists = PresetRegistry::instance().findPreset(
                presetTargetTypeForKind(item.kind).toStdString(),
                item.targetId.toStdString(),
                item.presetName.toStdString()).has_value();
            tip += QString("\nPreset: %1%2").arg(item.presetName, exists ? "" : " (missing)");
        } else if (item.resetToDefault) {
            tip += "\nOpens with default parameters";
        } else {
            tip += "\nClick to open • Right-click for presets & reset";
        }
        act->setToolTip(tip);

        const ToolbarItemSpec itemCopy = item;
        connect(act, &QAction::triggered, this, [this, itemCopy]() {
            if (m_launchTool) {
                m_launchTool(itemCopy.kind, itemCopy.targetId, itemCopy.presetName,
                             itemCopy.presetScope, itemCopy.resetToDefault);
            }
        });
        tb->addAction(act);

        if (auto* btn = qobject_cast<QToolButton*>(tb->widgetForAction(act))) {
            btn->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(btn, &QWidget::customContextMenuRequested, this, [this, btn, tbId, idx](const QPoint& pos) {
                showToolButtonContextMenu(tbId, idx, btn->mapToGlobal(pos));
            });
        }
    }

    return tb;
}

void ToolbarManager::showToolButtonContextMenu(const QString& toolbarId, int itemIndex, const QPoint& globalPos) {
    int specIdx = -1;
    for (int i = 0; i < m_specs.size(); ++i) {
        if (m_specs[i].id == toolbarId) { specIdx = i; break; }
    }
    if (specIdx < 0 || itemIndex < 0 || itemIndex >= m_specs[specIdx].items.size()) return;
    const ToolbarItemSpec item = m_specs[specIdx].items[itemIndex];

    QMenu menu(m_mainWindow);
    menu.setStyleSheet(
        "QMenu { background-color: #202020; color: #ffffff; border: 1px solid #555; }"
        "QMenu::item { padding: 5px 20px; }"
        "QMenu::item:selected { background-color: #007acc; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #3a3a3a; margin: 4px 6px; }"
    );

    if (item.kind == "algorithm" || item.kind == "ppw" || item.kind == "pcl") {
        QAction* openCurAct = menu.addAction("Open (Current Settings)");
        connect(openCurAct, &QAction::triggered, this, [this, item]() {
            if (m_launchTool) m_launchTool(item.kind, item.targetId, QString(), "auto", false);
        });

        QAction* resetAct = menu.addAction("Open && Reset to Default");
        connect(resetAct, &QAction::triggered, this, [this, item]() {
            if (m_launchTool) m_launchTool(item.kind, item.targetId, QString(), "auto", true);
        });

        auto presets = PresetRegistry::instance().presetsForTarget(
            presetTargetTypeForKind(item.kind).toStdString(),
            item.targetId.toStdString());
        if (!presets.empty()) {
            menu.addSeparator();
            for (const auto& p : presets) {
                QString pName = QString::fromStdString(p.name);
                QString pScope = (p.scope == PresetScope::Project) ? "project" : "global";
                QString label = (p.scope == PresetScope::Project)
                                    ? QString("[Project] %1").arg(pName)
                                    : pName;
                QAction* pAct = menu.addAction(label);
                connect(pAct, &QAction::triggered, this, [this, item, pName, pScope]() {
                    if (m_launchTool) m_launchTool(item.kind, item.targetId, pName, pScope, false);
                });
            }
        }
        menu.addSeparator();
    }

    QAction* editBtnAct = menu.addAction("Edit Button...");
    connect(editBtnAct, &QAction::triggered, this, [this, toolbarId, itemIndex]() {
        openEditor(toolbarId, itemIndex);
    });

    QAction* removeBtnAct = menu.addAction("Remove from Toolbar");
    connect(removeBtnAct, &QAction::triggered, this, [this, specIdx, itemIndex]() {
        if (specIdx >= 0 && specIdx < m_specs.size() &&
            itemIndex >= 0 && itemIndex < m_specs[specIdx].items.size()) {
            m_specs[specIdx].items.removeAt(itemIndex);
            rebuildToolbars();
            save();
            emit toolbarsChanged();
        }
    });

    menu.addSeparator();
    QAction* customAct = menu.addAction("Customize Toolbars...");
    connect(customAct, &QAction::triggered, this, [this, toolbarId]() {
        openEditor(toolbarId, -1);
    });

    menu.exec(globalPos);
}

void ToolbarManager::showToolbarContextMenu(const QString& toolbarId, const QPoint& globalPos) {
    QMenu menu(m_mainWindow);
    menu.setStyleSheet(
        "QMenu { background-color: #202020; color: #ffffff; border: 1px solid #555; }"
        "QMenu::item { padding: 5px 20px; }"
        "QMenu::item:selected { background-color: #007acc; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #3a3a3a; margin: 4px 6px; }"
    );
    populateToolbarsMenu(&menu);
    menu.addSeparator();
    QAction* editThisAct = menu.addAction("Edit This Toolbar...");
    connect(editThisAct, &QAction::triggered, this, [this, toolbarId]() {
        openEditor(toolbarId, -1);
    });
    menu.exec(globalPos);
}

void ToolbarManager::populateToolbarsMenu(QMenu* menu) {
    if (!menu) return;

    for (int i = 0; i < m_specs.size(); ++i) {
        const QString id = m_specs[i].id;
        QToolBar* tb = m_toolbars.value(id, nullptr);
        QAction* toggleAct = menu->addAction(m_specs[i].name);
        toggleAct->setCheckable(true);
        toggleAct->setChecked(tb ? !tb->isHidden() : m_specs[i].visible);
        connect(toggleAct, &QAction::toggled, this, [this, id](bool checked) {
            for (auto& s : m_specs) {
                if (s.id == id) { s.visible = checked; break; }
            }
            if (auto* t = m_toolbars.value(id, nullptr)) {
                t->setVisible(checked);
            }
            save();
        });
    }

    menu->addSeparator();

    QMenu* styleMenu = menu->addMenu("Button Display Style");
    styleMenu->setStyleSheet(menu->styleSheet());
    auto* grp = new QActionGroup(styleMenu);
    grp->setExclusive(true);

    auto addStyleAct = [&](const QString& text, ToolbarLabelStyle st) {
        QAction* a = styleMenu->addAction(text);
        a->setCheckable(true);
        a->setChecked(m_globalLabelStyle == st);
        grp->addAction(a);
        connect(a, &QAction::triggered, this, [this, st]() { setGlobalLabelStyle(st); });
    };
    addStyleAct("Icons Only", ToolbarLabelStyle::IconOnly);
    addStyleAct("Text Under Icons", ToolbarLabelStyle::TextUnderIcon);
    addStyleAct("Text Beside Icons", ToolbarLabelStyle::TextBesideIcon);

    menu->addSeparator();

    QAction* customizeAct = menu->addAction("Customize Toolbars...");
    connect(customizeAct, &QAction::triggered, this, [this]() { openEditor(); });

    QAction* resetAct = menu->addAction("Reset Default Toolbars");
    connect(resetAct, &QAction::triggered, this, &ToolbarManager::resetToDefaults);
}

void ToolbarManager::openEditor(const QString& selectToolbarId, int selectItemIndex) {
    ToolbarEditorDialog dlg(this, selectToolbarId, selectItemIndex, m_mainWindow);
    if (dlg.exec() == QDialog::Accepted) {
        setSpecs(dlg.resultSpecs());
    }
}

void ToolbarManager::pinPresetToToolbar(const QString& targetType,
                                        const QString& targetId,
                                        const QString& presetName,
                                        const QString& toolbarId) {
    QString destId = toolbarId;
    if (destId.isEmpty()) {
        bool ok = false;
        QString name = QInputDialog::getText(m_mainWindow, "New Toolbar",
                                             "Toolbar name:", QLineEdit::Normal, "My Presets", &ok);
        if (!ok || name.trimmed().isEmpty()) return;
        ToolbarSpec spec;
        spec.id = generateUniqueToolbarId(name.trimmed());
        spec.name = name.trimmed();
        spec.defaultArea = Qt::TopToolBarArea;
        m_specs.append(spec);
        destId = spec.id;
    }

    QString kind = (targetType == "ppw") ? "ppw"
                 : (targetType == "pcl") ? "pcl" : "algorithm";

    QString defaultLabel = presetName.isEmpty() ? targetId : presetName;
    QString defaultBadge = presetName.isEmpty() ? QString() : presetName.left(4).toUpper();

    ToolbarItemSpec item = ToolbarItemSpec::makeTool(
        kind, targetId, defaultLabel, presetName, defaultBadge,
        presetName.isEmpty() ? QString() : QString("#007acc"));

    for (auto& spec : m_specs) {
        if (spec.id == destId) {
            spec.items.append(item);
            spec.visible = true;
            break;
        }
    }

    rebuildToolbars();
    save();
    emit toolbarsChanged();
}

} // namespace blastro
