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
#include "core/WorkspaceRegistry.h"
#include "ImageView.h"
#include "BatchImageWidget.h"
#include <QMdiArea>
#include <QMdiSubWindow>
#include <QMap>
#include <QLine>
#include <QPoint>
#include <QRect>
#include <QVector>

namespace blastro {

class WorkspaceImageWindow;
class MinimizedImageTile;
class TileSnapOverlay;

enum class MdiLayer {
    Image = 0,
    Informational = 1,
    Algorithm = 2
};

enum class TileArrangeMode {
    ByHierarchy,
    ByName,
    ByType,
    ByOrder,
    SnapToGrid
};

class WorkspaceSubWindow : public QMdiSubWindow {
    Q_OBJECT
public:
    explicit WorkspaceSubWindow(QWidget* parent = nullptr,
                                Qt::WindowFlags flags = Qt::WindowFlags());

    QSize originalSize() const { return m_originalSize; }
    void setOriginalSize(const QSize& size);
    void captureOriginalSizeIfUnset();
    void restoreOriginalSize();

    bool maximizeRestoresOriginalSize() const { return m_maximizeRestoresOriginalSize; }
    void setMaximizeRestoresOriginalSize(bool enabled) { m_maximizeRestoresOriginalSize = enabled; }

    bool minimizeToTile() const { return m_minimizeToTile; }
    void setMinimizeToTile(bool enabled) { m_minimizeToTile = enabled; }

    bool isTiled() const { return m_isTiled; }
    void setTiled(bool tiled) { m_isTiled = tiled; }

    bool hasTilePosition() const { return m_hasTilePos; }
    QPoint tilePosition() const { return m_tilePos; }
    void setTilePosition(const QPoint& pos) { m_tilePos = pos; m_hasTilePos = true; }
    void clearTilePosition() { m_hasTilePos = false; }

    QRect savedNormalGeometry() const { return m_savedNormalGeometry; }
    void setSavedNormalGeometry(const QRect& r) { m_savedNormalGeometry = r; }

    MdiLayer layer() const { return m_layer; }
    void setLayer(MdiLayer layer);

signals:
    void minimizeToTileRequested(WorkspaceSubWindow* sub);

protected:
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* showEvent) override;
    void changeEvent(QEvent* changeEvent) override;

private:
    QSize m_originalSize;
    MdiLayer m_layer = MdiLayer::Algorithm;
    bool m_maximizeRestoresOriginalSize = true;
    bool m_handlingMaximize = false;
    bool m_minimizeToTile = false;
    bool m_handlingMinimize = false;
    bool m_isTiled = false;
    bool m_hasTilePos = false;
    QPoint m_tilePos;
    QRect m_savedNormalGeometry;
};

class WorkspaceArea : public QMdiArea {
    Q_OBJECT
public:
    explicit WorkspaceArea(QWidget* parent = nullptr);
    ~WorkspaceArea() override;

    void setWorkspaceRegistry(WorkspaceRegistry* registry) { m_registry = registry; }

    // Wraps widgets in WorkspaceSubWindow with tiered Z-order and maximize behavior
    QMdiSubWindow* addSubWindow(QWidget* widget, Qt::WindowFlags windowFlags = Qt::WindowFlags());
    QMdiSubWindow* addSubWindow(QWidget* widget, MdiLayer layer, Qt::WindowFlags windowFlags = Qt::WindowFlags());

    // Enforces 4-tier Z-order:
    // Algorithm (top) > Informational > MinimizedImageTile > Open Image (bottom)
    // while preserving last-focused occlusion order within each tier.
    void enforceLayerOrder();

    // Adds a workspace element visually as an MDI window (visible or hidden)
    QMdiSubWindow* addElementView(const QString& name, const WorkspaceElement& element, bool visible = true);
    
    // Shows an existing element view (restoring from tile if minimized), creating if needed
    void showElementView(const QString& name);

    // Checks if an element view is currently visible on screen (open or tiled)
    bool isElementViewVisible(const QString& name) const;

    // Minimized image tile management
    bool isElementTiled(const QString& name) const;
    MinimizedImageTile* tileForElement(const QString& name) const;
    void minimizeElementView(const QString& name);
    void restoreElementView(const QString& name);
    void minimizeAllImages();
    void restoreAllImages();
    void arrangeMinimizedTiles(TileArrangeMode mode);
    void clearTileSelection();

    bool snapTilesEnabled() const { return m_snapTilesEnabled; }
    void setSnapTilesEnabled(bool enabled);

    // Called by MinimizedImageTile during drag for border snapping & alignment guides
    QPoint computeSnappedTilePosition(MinimizedImageTile* tile, const QPoint& rawPos, bool bypassSnap);
    void clearTileSnapGuides();

    // Removes the view (and any tile) of a workspace element
    void removeElementView(const QString& name);
    
    // Renames an existing view's window title (and tile label)
    void renameElementView(const QString& oldName, const QString& newName);

    // Retrieves a WorkspaceImageWindow pointer by name
    WorkspaceImageWindow* getImageWindow(const QString& name) const;
    
    // Retrieves the currently active image view (skips tiled/hidden windows)
    ImageVariant getActiveImage() const;
    QString getActiveImageName() const;

signals:
    void elementRenameRequested(const QString& oldName, const QString& newName);
    void elementClosed(const QString& name);
    void maskVisibilityToggleRequested(const QString& targetName);
    void tileStateChanged();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;
    bool viewportEvent(QEvent* event) override;

private:
    QPoint findNextTileSlot() const;
    void handleMinimizeToTile(WorkspaceSubWindow* sub);
    void onTileSelected(MinimizedImageTile* tile);

    WorkspaceRegistry* m_registry = nullptr;
    QMap<QString, QMdiSubWindow*> m_subWindows;
    QMap<QString, MinimizedImageTile*> m_tiles;
    QStringList m_creationOrder;
    TileSnapOverlay* m_snapOverlay = nullptr;
    bool m_snapTilesEnabled = true;
    bool m_destroying = false;
    bool m_enforcingLayerOrder = false;
    int m_cascadeIndex = 0;
    int m_cascadeColumn = 0;
};

} // namespace blastro
