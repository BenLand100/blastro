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
#include <QIcon>
#include <QString>
#include <QVector>

namespace blastro {

struct BuiltinIconEntry {
    QString id;
    QString label;
    QString category;
};

/// Generates crisp dark-theme vector icons (zero QtSvg dependency) and customizable
/// badge/monogram overlays for dockable toolbar buttons.
class ToolbarIconHelper {
public:
    /// Returns the catalog of all built-in icon IDs for the toolbar editor icon picker.
    static QVector<BuiltinIconEntry> builtinIcons();

    /// Returns a default built-in icon ID for a given tool/action targetId.
    static QString defaultIconIdForTarget(const QString& targetId);

    /// Builds a QIcon from a built-in icon ID (e.g. "stretching"), a file path, or
    /// a standalone monogram ("monogram"), optionally compositing a colored text badge
    /// pill in the bottom-right corner when badgeText is non-empty.
    static QIcon buildIcon(const QString& iconId,
                           const QString& badgeText = QString(),
                           const QColor& badgeColor = QColor(),
                           const QString& fallbackMonogram = QString());

    /// Quick dark-theme accent color swatches for the badge color picker.
    static QVector<QColor> presetBadgeColors();
};

} // namespace blastro
