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

namespace blastro {

class WorkspaceImageWindow;

enum class MdiLayer {
    Image = 0,
    Informational = 1,
    Algorithm = 2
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

    MdiLayer layer() const { return m_layer; }
    void setLayer(MdiLayer layer);

protected:
    bool event(QEvent* event) override;
    void showEvent(QShowEvent* showEvent) override;
    void changeEvent(QEvent* changeEvent) override;

private:
    QSize m_originalSize;
    MdiLayer m_layer = MdiLayer::Algorithm;
    bool m_maximizeRestoresOriginalSize = true;
    bool m_handlingMaximize = false;
};

class WorkspaceArea : public QMdiArea {
    Q_OBJECT
public:
    explicit WorkspaceArea(QWidget* parent = nullptr);
    ~WorkspaceArea() override;

    // Wraps widgets in WorkspaceSubWindow with tiered Z-order and maximize behavior
    QMdiSubWindow* addSubWindow(QWidget* widget, Qt::WindowFlags windowFlags = Qt::WindowFlags());
    QMdiSubWindow* addSubWindow(QWidget* widget, MdiLayer layer, Qt::WindowFlags windowFlags = Qt::WindowFlags());

    // Enforces 3-tier Z-order (Algorithm > Informational > Image) while preserving
    // last-focused occlusion order within each tier.
    void enforceLayerOrder();

    // Adds a workspace element visually as an MDI window (visible or hidden)
    QMdiSubWindow* addElementView(const QString& name, const WorkspaceElement& element, bool visible = true);
    
    // Shows an existing element view, creating it if needed
    void showElementView(const QString& name);

    // Checks if an element view is currently visible on screen
    bool isElementViewVisible(const QString& name) const;

    // Removes the view of a workspace element
    void removeElementView(const QString& name);
    
    // Renames an existing view's window title
    void renameElementView(const QString& oldName, const QString& newName);

    // Retrieves a WorkspaceImageWindow pointer by name
    WorkspaceImageWindow* getImageWindow(const QString& name) const;
    
    // Retrieves the currently active image view (handles single image or active frame of batch)
    ImageVariant getActiveImage() const;
    QString getActiveImageName() const;

signals:
    void elementRenameRequested(const QString& oldName, const QString& newName);
    void elementClosed(const QString& name);
    void maskVisibilityToggleRequested(const QString& targetName);

private:
    QMap<QString, QMdiSubWindow*> m_subWindows;
    bool m_destroying = false;
    bool m_enforcingLayerOrder = false;
    int m_cascadeIndex = 0;
    int m_cascadeColumn = 0;
};

} // namespace blastro
