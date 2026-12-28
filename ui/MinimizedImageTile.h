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

#include <QWidget>
#include <QPixmap>
#include <QPoint>
#include <QString>
#include <QTimer>

namespace blastro {

class WorkspaceImageWindow;
class WorkspaceArea;

/// Draggable 2D preview tile representing a minimized WorkspaceImageWindow on the
/// WorkspaceArea viewport. Sits above open image windows and below informational/algorithm dialogs.
class MinimizedImageTile : public QWidget {
    Q_OBJECT
public:
    static constexpr int kTileWidth  = 152;
    static constexpr int kTileHeight = 132;
    static constexpr int kThumbWidth = 140;
    static constexpr int kThumbHeight = 96;

    MinimizedImageTile(const QString& name,
                       WorkspaceImageWindow* sourceWindow,
                       WorkspaceArea* workspaceArea,
                       QWidget* parent = nullptr);
    ~MinimizedImageTile() override = default;

    QString elementName() const { return m_name; }
    void setElementName(const QString& name);

    WorkspaceImageWindow* sourceWindow() const { return m_sourceWindow; }

    bool isSelected() const { return m_selected; }
    void setSelected(bool selected);

    QPixmap thumbnail() const { return m_thumbnail; }

    /// Immediately refreshes the cached thumbnail from the source WorkspaceImageWindow.
    void refreshThumbnail();

    /// Schedules a debounced thumbnail refresh (used on background image updates).
    void scheduleThumbnailRefresh();

signals:
    void restoreRequested(const QString& name);
    void closeRequested(const QString& name);
    void renameRequested(const QString& name);
    void selectedChanged(MinimizedImageTile* tile);
    void positionCommitted(const QString& name, const QPoint& pos);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    QRect closeButtonRect() const;
    void updateMetadataBadges();

    QString m_name;
    WorkspaceImageWindow* m_sourceWindow = nullptr;
    WorkspaceArea* m_workspaceArea = nullptr;

    QPixmap m_thumbnail;
    QString m_badgeText;     // e.g. "24f" for batch
    bool m_hasMask = false;
    bool m_selected = false;
    bool m_hovered = false;
    bool m_closeHovered = false;

    bool m_dragging = false;
    QPoint m_dragOffset;
    QPoint m_pressGlobalPos;
    bool m_movedDuringDrag = false;

    QTimer* m_refreshTimer = nullptr;
};

} // namespace blastro
