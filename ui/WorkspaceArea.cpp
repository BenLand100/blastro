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

#include "ui/WorkspaceArea.h"
#include "ui/WorkspaceImageWindow.h"
#include "ui/MinimizedImageTile.h"
#include "core/Preferences.h"
#include <QMdiSubWindow>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QIcon>
#include <QWindowStateChangeEvent>
#include <QContextMenuEvent>
#include <QInputDialog>
#include <QMenu>
#include <QPainter>
#include <QCollator>
#include <algorithm>
#include <cmath>
#include <set>

namespace blastro {

// Transparent overlay painted over WorkspaceArea::viewport() to show cyan alignment guides while dragging tiles.
class TileSnapOverlay : public QWidget {
public:
    explicit TileSnapOverlay(QWidget* parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAutoFillBackground(false);
        setStyleSheet("background: transparent;");
        hide();
    }

    void setGuides(const QVector<QLine>& guides) {
        if (m_guides == guides && isVisible() == !guides.isEmpty()) {
            return;
        }
        const QVector<QLine> oldGuides = m_guides;
        m_guides = guides;

        auto repaintGuideRects = [this](const QVector<QLine>& lines) {
            QWidget* parent = parentWidget();
            if (!parent) return;
            for (const QLine& l : lines) {
                QRect r(std::min(l.x1(), l.x2()) - 2,
                        std::min(l.y1(), l.y2()) - 2,
                        std::abs(l.x2() - l.x1()) + 5,
                        std::abs(l.y2() - l.y1()) + 5);
                parent->update(r);
            }
        };

        if (m_guides.isEmpty()) {
            hide();
            repaintGuideRects(oldGuides);
        } else {
            if (parentWidget() && geometry() != parentWidget()->rect()) {
                setGeometry(parentWidget()->rect());
            }
            if (!isVisible()) {
                show();
            }
            repaintGuideRects(oldGuides);
            repaintGuideRects(m_guides);
            update();
        }
    }

    void clearGuides() {
        if (m_guides.isEmpty() && !isVisible()) return;
        const QVector<QLine> oldGuides = m_guides;
        m_guides.clear();
        hide();
        if (QWidget* parent = parentWidget()) {
            for (const QLine& l : oldGuides) {
                QRect r(std::min(l.x1(), l.x2()) - 2,
                        std::min(l.y1(), l.y2()) - 2,
                        std::abs(l.x2() - l.x1()) + 5,
                        std::abs(l.y2() - l.y1()) + 5);
                parent->update(r);
            }
        }
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (m_guides.isEmpty()) return;
        QPainter p(this);
        QPen pen(QColor(0, 188, 212, 210), 1.0, Qt::DashLine);
        p.setPen(pen);
        for (const QLine& l : m_guides) {
            p.drawLine(l);
        }
    }

private:
    QVector<QLine> m_guides;
};

// ─── WorkspaceSubWindow ──────────────────────────────────────────────────────

WorkspaceSubWindow::WorkspaceSubWindow(QWidget* parent, Qt::WindowFlags flags)
    : QMdiSubWindow(parent, flags) {}

void WorkspaceSubWindow::setOriginalSize(const QSize& size) {
    if (size.isValid()) {
        m_originalSize = size;
    }
}

void WorkspaceSubWindow::captureOriginalSizeIfUnset() {
    if (m_originalSize.isValid()) return;
    ensurePolished();
    if (testAttribute(Qt::WA_Resized) && size().isValid()) {
        m_originalSize = size();
        return;
    }
    QSize hint = sizeHint().expandedTo(minimumSizeHint());
    if (hint.isValid()) {
        m_originalSize = hint;
    } else if (size().isValid()) {
        m_originalSize = size();
    }
}

void WorkspaceSubWindow::restoreOriginalSize() {
    if (m_originalSize.isValid()) {
        resize(m_originalSize);
    }
}

void WorkspaceSubWindow::setLayer(MdiLayer layer) {
    if (m_layer == layer) return;
    m_layer = layer;
    if (auto* ws = qobject_cast<WorkspaceArea*>(mdiArea())) {
        ws->enforceLayerOrder();
    }
}

bool WorkspaceSubWindow::event(QEvent* event) {
    const bool handled = QMdiSubWindow::event(event);
    if (event->type() == QEvent::ZOrderChange) {
        if (auto* ws = qobject_cast<WorkspaceArea*>(mdiArea())) {
            ws->enforceLayerOrder();
        }
    }
    return handled;
}

void WorkspaceSubWindow::showEvent(QShowEvent* event) {
    QMdiSubWindow::showEvent(event);
    if (!m_originalSize.isValid() && !isMinimized() && !isMaximized() && size().isValid()) {
        m_originalSize = size();
    }
    if (auto* ws = qobject_cast<WorkspaceArea*>(mdiArea())) {
        ws->enforceLayerOrder();
    }
}

void WorkspaceSubWindow::changeEvent(QEvent* event) {
    if (event->type() == QEvent::WindowStateChange) {
        if (m_minimizeToTile && !m_handlingMinimize && (windowState() & Qt::WindowMinimized)) {
            auto* stateEvent = static_cast<QWindowStateChangeEvent*>(event);
            if (!(stateEvent->oldState() & Qt::WindowMinimized)) {
                if (!(stateEvent->oldState() & Qt::WindowMaximized) && geometry().isValid()) {
                    m_savedNormalGeometry = geometry();
                } else if (!m_savedNormalGeometry.isValid()) {
                    m_savedNormalGeometry = QRect(pos(), m_originalSize.isValid() ? m_originalSize : QSize(800, 600));
                }
            }
            m_handlingMinimize = true;
            setWindowState(windowState() & ~Qt::WindowMinimized);
            m_handlingMinimize = false;
            emit minimizeToTileRequested(this);
            return;
        }

        if (m_maximizeRestoresOriginalSize) {
            if (m_handlingMaximize) {
                return;
            }
            if (windowState() & Qt::WindowMaximized) {
                auto* stateEvent = static_cast<QWindowStateChangeEvent*>(event);
                const bool wasMinimized = (stateEvent->oldState() & Qt::WindowMinimized) != 0;

                m_handlingMaximize = true;
                setWindowState(windowState() & ~(Qt::WindowMaximized | Qt::WindowMinimized));
                m_handlingMaximize = false;

                if (wasMinimized) {
                    QMdiSubWindow::changeEvent(event);
                }
                restoreOriginalSize();
                return;
            }
        }
    }
    QMdiSubWindow::changeEvent(event);
}

// ─── WorkspaceArea ───────────────────────────────────────────────────────────

WorkspaceArea::WorkspaceArea(QWidget* parent)
    : QMdiArea(parent) {
    setViewMode(QMdiArea::SubWindowView);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setStyleSheet("background-color: #121212;");
    m_snapTilesEnabled = Preferences::instance().getSnapImageTiles();
    m_snapOverlay = new TileSnapOverlay(viewport());

    connect(this, &QMdiArea::subWindowActivated, this, [this](QMdiSubWindow* sub) {
        if (sub) {
            clearTileSelection();
        }
        enforceLayerOrder();
    });
}

WorkspaceArea::~WorkspaceArea() {
    m_destroying = true;
    for (auto* sub : std::as_const(m_subWindows)) {
        if (sub) {
            sub->disconnect(this);
        }
    }
    m_subWindows.clear();
    m_tiles.clear();
}

QMdiSubWindow* WorkspaceArea::addSubWindow(QWidget* widget, Qt::WindowFlags windowFlags) {
    return addSubWindow(widget, MdiLayer::Algorithm, windowFlags);
}

QMdiSubWindow* WorkspaceArea::addSubWindow(QWidget* widget, MdiLayer layer, Qt::WindowFlags windowFlags) {
    if (!widget) return nullptr;
    if (auto* existing = qobject_cast<QMdiSubWindow*>(widget)) {
        if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(existing)) {
            wsSub->setLayer(layer);
        }
        return QMdiArea::addSubWindow(existing, windowFlags);
    }
    auto* sub = new WorkspaceSubWindow(viewport(), windowFlags);
    sub->setAttribute(Qt::WA_DeleteOnClose);
    sub->setLayer(layer);
    sub->setWidget(widget);
    QMdiSubWindow* result = QMdiArea::addSubWindow(sub, windowFlags);
    enforceLayerOrder();
    return result;
}

void WorkspaceArea::enforceLayerOrder() {
    if (m_destroying || m_enforcingLayerOrder) return;
    QWidget* vp = viewport();
    if (!vp) return;

    // 4-tier Z-order (bottom to top):
    // 0: Open Image subwindows (MdiLayer::Image)
    // 1: MinimizedImageTile widgets (above images, below informational & algorithms)
    // 2: TileSnapOverlay (just above tiles while dragging)
    // 3: Informational subwindows (MdiLayer::Informational)
    // 4: Algorithm subwindows (MdiLayer::Algorithm)
    auto tierOf = [this](QWidget* w) -> int {
        if (auto* sub = qobject_cast<WorkspaceSubWindow*>(w)) {
            switch (sub->layer()) {
                case MdiLayer::Image:         return 0;
                case MdiLayer::Informational: return 3;
                case MdiLayer::Algorithm:     return 4;
            }
        }
        if (qobject_cast<MinimizedImageTile*>(w)) return 1;
        if (w == m_snapOverlay) return 2;
        return -1;
    };

    QList<QWidget*> current;
    for (QObject* child : vp->children()) {
        auto* w = qobject_cast<QWidget*>(child);
        if (!w || !w->isVisible()) continue;
        if (tierOf(w) >= 0) {
            current.append(w);
        }
    }
    if (current.size() < 2) return;

    QList<QWidget*> desired;
    desired.reserve(current.size());
    for (int tier = 0; tier <= 4; ++tier) {
        for (QWidget* w : current) {
            if (tierOf(w) == tier) {
                desired.append(w);
            }
        }
    }

    if (current == desired) return;

    m_enforcingLayerOrder = true;
    auto currentIndexOf = [vp](const QWidget* target) {
        const auto& kids = vp->children();
        for (int i = 0; i < kids.size(); ++i) {
            if (kids[i] == target) return i;
        }
        return -1;
    };
    for (int i = desired.size() - 2; i >= 0; --i) {
        if (currentIndexOf(desired[i]) > currentIndexOf(desired[i + 1])) {
            desired[i]->stackUnder(desired[i + 1]);
        }
    }
    m_enforcingLayerOrder = false;
}

QMdiSubWindow* WorkspaceArea::addElementView(const QString& name, const WorkspaceElement& element, bool visible) {
    if (m_subWindows.contains(name)) {
        QMdiSubWindow* sub = m_subWindows[name];
        if (visible) {
            showElementView(name);
        }
        return sub;
    }

    WorkspaceImageWindow* viewWidget = new WorkspaceImageWindow(name, element, this);
    connect(viewWidget, &WorkspaceImageWindow::renameRequested, this, &WorkspaceArea::elementRenameRequested);
    connect(viewWidget, &WorkspaceImageWindow::maskVisibilityToggleRequested, this, &WorkspaceArea::maskVisibilityToggleRequested);

    // Create MDI subwindow
    QMdiSubWindow* sub = addSubWindow(viewWidget, MdiLayer::Image);
    sub->setWindowTitle(name);
    sub->setWindowIcon(QIcon(":/icons/bl_symbol_icon.png"));
    sub->setAttribute(Qt::WA_DeleteOnClose);
    sub->resize(800, 600);
    if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(sub)) {
        wsSub->setOriginalSize(QSize(800, 600));
        wsSub->setMaximizeRestoresOriginalSize(false);
        wsSub->setMinimizeToTile(true);
        connect(wsSub, &WorkspaceSubWindow::minimizeToTileRequested,
                this, &WorkspaceArea::handleMinimizeToTile, Qt::QueuedConnection);
    }

    // Calculate cascading position
    int startX = 15;
    int startY = 15;
    int stepX = 25;
    int stepY = 25;
    int colOffset = 150;
    int maxSteps = 6;
    int maxCols = 4;

    int x = startX + (m_cascadeColumn * colOffset) + (m_cascadeIndex * stepX);
    int y = startY + (m_cascadeIndex * stepY);
    sub->move(x, y);

    m_cascadeIndex++;
    if (m_cascadeIndex >= maxSteps) {
        m_cascadeIndex = 0;
        m_cascadeColumn = (m_cascadeColumn + 1) % maxCols;
    }

    connect(viewWidget, &WorkspaceImageWindow::closeRequested, this, [this](const QString& closedName) {
        if (m_destroying) return;
        if (m_tiles.contains(closedName)) {
            if (auto* tile = m_tiles.take(closedName)) {
                tile->deleteLater();
            }
        }
        m_creationOrder.removeAll(closedName);
        if (m_subWindows.contains(closedName)) {
            m_subWindows.remove(closedName);
            emit elementClosed(closedName);
        }
    });

    connect(sub, &QObject::destroyed, this, [this, name]() {
        if (m_destroying) return;
        if (m_tiles.contains(name)) {
            if (auto* tile = m_tiles.take(name)) {
                tile->deleteLater();
            }
        }
        m_creationOrder.removeAll(name);
        if (m_subWindows.contains(name)) {
            m_subWindows.remove(name);
            emit elementClosed(name);
        }
    });

    m_subWindows[name] = sub;
    m_creationOrder.append(name);
    if (visible) {
        sub->show();
    } else {
        sub->hide();
    }
    return sub;
}

void WorkspaceArea::showElementView(const QString& name) {
    if (isElementTiled(name)) {
        restoreElementView(name);
        return;
    }
    if (m_subWindows.contains(name)) {
        QMdiSubWindow* sub = m_subWindows[name];
        if (sub) {
            if (sub->widget()) sub->widget()->show();
            sub->show();
            sub->raise();
            setActiveSubWindow(sub);
            sub->setFocus();
            enforceLayerOrder();
        }
    }
}

bool WorkspaceArea::isElementViewVisible(const QString& name) const {
    if (isElementTiled(name)) return true;
    if (m_subWindows.contains(name)) {
        QMdiSubWindow* sub = m_subWindows[name];
        return sub && sub->isVisible();
    }
    return false;
}

bool WorkspaceArea::isElementTiled(const QString& name) const {
    auto it = m_tiles.find(name);
    return it != m_tiles.end() && it.value() != nullptr && it.value()->isVisible();
}

MinimizedImageTile* WorkspaceArea::tileForElement(const QString& name) const {
    return m_tiles.value(name, nullptr);
}

QPoint WorkspaceArea::findNextTileSlot() const {
    const int margin = 12;
    const int gap = 8;
    const int stepX = MinimizedImageTile::kTileWidth + gap;
    const int stepY = MinimizedImageTile::kTileHeight + gap;
    const int vpH = viewport() ? std::max(stepY + margin * 2, viewport()->height()) : 600;
    const int maxRows = std::max(1, (vpH - margin * 2 + gap) / stepY);

    auto isOccupied = [this](const QPoint& candidate) {
        QRect candRect(candidate, QSize(MinimizedImageTile::kTileWidth, MinimizedImageTile::kTileHeight));
        for (auto* tile : std::as_const(m_tiles)) {
            if (tile && tile->isVisible() && tile->geometry().intersects(candRect.adjusted(4, 4, -4, -4))) {
                return true;
            }
        }
        return false;
    };

    for (int col = 0; col < 50; ++col) {
        for (int row = 0; row < maxRows; ++row) {
            QPoint pt(margin + col * stepX, margin + row * stepY);
            if (!isOccupied(pt)) {
                return pt;
            }
        }
    }
    return QPoint(margin, margin);
}

void WorkspaceArea::handleMinimizeToTile(WorkspaceSubWindow* sub) {
    if (!sub || m_destroying) return;
    auto* win = qobject_cast<WorkspaceImageWindow*>(sub->widget());
    if (!win) return;
    const QString name = win->name();
    if (name.isEmpty()) return;

    if (sub->isTiled() && m_tiles.contains(name) && m_tiles[name]->isVisible()) {
        sub->hide();
        return;
    }

    if (!sub->savedNormalGeometry().isValid() && sub->geometry().isValid()) {
        sub->setSavedNormalGeometry(sub->geometry());
    }
    sub->setTiled(true);
    sub->hide();

    MinimizedImageTile* tile = m_tiles.value(name, nullptr);
    if (!tile) {
        tile = new MinimizedImageTile(name, win, this, viewport());
        connect(tile, &MinimizedImageTile::restoreRequested, this, &WorkspaceArea::restoreElementView);
        connect(tile, &MinimizedImageTile::closeRequested, this, [this](const QString& n) {
            removeElementView(n);
            emit elementClosed(n);
        });
        connect(tile, &MinimizedImageTile::renameRequested, this, [this](const QString& n) {
            bool ok = false;
            QString newName = QInputDialog::getText(this, "Rename Workspace Element",
                                                    "New name:", QLineEdit::Normal, n, &ok);
            if (ok && !newName.trimmed().isEmpty() && newName.trimmed() != n) {
                emit elementRenameRequested(n, newName.trimmed());
            }
        });
        connect(tile, &MinimizedImageTile::selectedChanged, this, &WorkspaceArea::onTileSelected);
        connect(tile, &MinimizedImageTile::positionCommitted, this, [this](const QString& n, const QPoint& pos) {
            if (auto* s = qobject_cast<WorkspaceSubWindow*>(m_subWindows.value(n, nullptr))) {
                s->setTilePosition(pos);
            }
        });
        m_tiles[name] = tile;
    } else {
        tile->refreshThumbnail();
    }

    QPoint targetPos = sub->hasTilePosition() ? sub->tilePosition() : findNextTileSlot();
    tile->move(targetPos);
    sub->setTilePosition(targetPos);
    tile->show();
    tile->raise();
    enforceLayerOrder();
    emit tileStateChanged();
}

void WorkspaceArea::minimizeElementView(const QString& name) {
    if (!m_subWindows.contains(name)) return;
    if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(m_subWindows[name])) {
        if (!wsSub->isTiled()) {
            if (wsSub->geometry().isValid() && !wsSub->isMaximized()) {
                wsSub->setSavedNormalGeometry(wsSub->geometry());
            }
            handleMinimizeToTile(wsSub);
        }
    }
}

void WorkspaceArea::restoreElementView(const QString& name) {
    if (!m_subWindows.contains(name)) return;
    QMdiSubWindow* sub = m_subWindows[name];
    if (!sub) return;

    if (auto* tile = m_tiles.value(name, nullptr)) {
        if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(sub)) {
            wsSub->setTilePosition(tile->pos());
            wsSub->setTiled(false);
        }
        tile->hide();
    }

    if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(sub)) {
        if (wsSub->savedNormalGeometry().isValid()) {
            wsSub->setGeometry(wsSub->savedNormalGeometry());
        }
    }
    if (sub->widget()) sub->widget()->show();
    sub->showNormal();
    sub->raise();
    setActiveSubWindow(sub);
    sub->setFocus();
    enforceLayerOrder();
    emit tileStateChanged();
}

void WorkspaceArea::minimizeAllImages() {
    const QStringList names = m_subWindows.keys();
    for (const QString& name : names) {
        if (!isElementTiled(name)) {
            minimizeElementView(name);
        }
    }
}

void WorkspaceArea::restoreAllImages() {
    const QStringList names = m_tiles.keys();
    for (const QString& name : names) {
        if (isElementTiled(name)) {
            restoreElementView(name);
        }
    }
}

void WorkspaceArea::setSnapTilesEnabled(bool enabled) {
    if (m_snapTilesEnabled == enabled) return;
    m_snapTilesEnabled = enabled;
    Preferences::instance().setSnapImageTiles(enabled);
    Preferences::instance().save();
}

void WorkspaceArea::clearTileSelection() {
    onTileSelected(nullptr);
}

void WorkspaceArea::onTileSelected(MinimizedImageTile* selected) {
    for (auto* tile : std::as_const(m_tiles)) {
        if (tile) {
            tile->setSelected(tile == selected);
        }
    }
}

QPoint WorkspaceArea::computeSnappedTilePosition(MinimizedImageTile* tile, const QPoint& rawPos, bool bypassSnap) {
    QWidget* vp = viewport();
    const int vpW = vp ? vp->width() : 1024;
    const int vpH = vp ? vp->height() : 768;
    const int tw = tile->width();
    const int th = tile->height();

    int x = std::clamp(rawPos.x(), 0, std::max(0, vpW - tw));
    int y = std::clamp(rawPos.y(), 0, std::max(0, vpH - th));

    if (!m_snapTilesEnabled || bypassSnap) {
        clearTileSnapGuides();
        return QPoint(x, y);
    }

    constexpr int kSnapDist = 10;
    constexpr int kBorderGap = 6;
    constexpr int kMargin = 12;

    int bestDx = kSnapDist + 1;
    int bestDy = kSnapDist + 1;
    int snapX = x;
    int snapY = y;
    QVector<QLine> guides;
    QLine bestVGuide;
    QLine bestHGuide;
    bool hasVGuide = false;
    bool hasHGuide = false;

    auto trySnapX = [&](int candidateX, int guideX, int y1, int y2) {
        int d = std::abs(candidateX - x);
        if (d < bestDx) {
            bestDx = d;
            snapX = candidateX;
            bestVGuide = QLine(guideX, std::min(y1, y), guideX, std::max(y2, y + th));
            hasVGuide = true;
        }
    };
    auto trySnapY = [&](int candidateY, int guideY, int x1, int x2) {
        int d = std::abs(candidateY - y);
        if (d < bestDy) {
            bestDy = d;
            snapY = candidateY;
            bestHGuide = QLine(std::min(x1, x), guideY, std::max(x2, x + tw), guideY);
            hasHGuide = true;
        }
    };

    // Viewport margin snaps
    trySnapX(kMargin, kMargin, 0, vpH);
    trySnapX(std::max(0, vpW - tw - kMargin), vpW - kMargin, 0, vpH);
    trySnapY(kMargin, kMargin, 0, vpW);
    trySnapY(std::max(0, vpH - th - kMargin), vpH - kMargin, 0, vpW);

    // Neighbor tile edge-to-edge & alignment snaps
    for (auto* other : std::as_const(m_tiles)) {
        if (!other || other == tile || !other->isVisible()) continue;
        const QRect r = other->geometry();
        const int oCx = r.left() + r.width() / 2;
        const int oCy = r.top() + r.height() / 2;

        // Horizontal alignment (left-left, right-right, center-center)
        trySnapX(r.left(), r.left(), r.top(), r.bottom());
        trySnapX(r.right() + 1 - tw, r.right() + 1, r.top(), r.bottom());
        trySnapX(oCx - tw / 2, oCx, r.top(), r.bottom());

        // Border-to-border horizontal (adjacent left/right with kBorderGap)
        trySnapX(r.right() + 1 + kBorderGap, r.right() + 1 + kBorderGap / 2, r.top(), r.bottom());
        trySnapX(r.left() - tw - kBorderGap, r.left() - kBorderGap / 2, r.top(), r.bottom());

        // Vertical alignment (top-top, bottom-bottom, center-center)
        trySnapY(r.top(), r.top(), r.left(), r.right());
        trySnapY(r.bottom() + 1 - th, r.bottom() + 1, r.left(), r.right());
        trySnapY(oCy - th / 2, oCy, r.left(), r.right());

        // Border-to-border vertical (adjacent top/bottom with kBorderGap)
        trySnapY(r.bottom() + 1 + kBorderGap, r.bottom() + 1 + kBorderGap / 2, r.left(), r.right());
        trySnapY(r.top() - th - kBorderGap, r.top() - kBorderGap / 2, r.left(), r.right());
    }

    if (hasVGuide && bestDx <= kSnapDist) {
        x = std::clamp(snapX, 0, std::max(0, vpW - tw));
        guides.append(bestVGuide);
    }
    if (hasHGuide && bestDy <= kSnapDist) {
        y = std::clamp(snapY, 0, std::max(0, vpH - th));
        guides.append(bestHGuide);
    }

    if (m_snapOverlay) {
        m_snapOverlay->setGuides(guides);
        enforceLayerOrder();
    }
    return QPoint(x, y);
}

void WorkspaceArea::clearTileSnapGuides() {
    if (m_snapOverlay) {
        m_snapOverlay->clearGuides();
    }
}

void WorkspaceArea::arrangeMinimizedTiles(TileArrangeMode mode) {
    QList<MinimizedImageTile*> visibleTiles;
    for (auto* tile : std::as_const(m_tiles)) {
        if (tile && tile->isVisible()) {
            visibleTiles.append(tile);
        }
    }
    if (visibleTiles.isEmpty()) return;

    const int margin = 12;
    const int gap = 8;
    const int stepX = MinimizedImageTile::kTileWidth + gap;
    const int stepY = MinimizedImageTile::kTileHeight + gap;
    const int vpW = viewport() ? std::max(stepX + margin * 2, viewport()->width()) : 800;
    const int maxCols = std::max(1, (vpW - margin * 2 + gap) / stepX);

    auto placeTile = [this](MinimizedImageTile* tile, const QPoint& pt) {
        tile->move(pt);
        if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(m_subWindows.value(tile->elementName(), nullptr))) {
            wsSub->setTilePosition(pt);
        }
    };

    if (mode == TileArrangeMode::SnapToGrid) {
        // Snap each tile to its nearest unoccupied grid slot
        std::set<std::pair<int, int>> used;
        // Sort by top-left first for deterministic conflict resolution
        std::sort(visibleTiles.begin(), visibleTiles.end(), [](const MinimizedImageTile* a, const MinimizedImageTile* b) {
            if (a->y() != b->y()) return a->y() < b->y();
            return a->x() < b->x();
        });
        for (auto* tile : visibleTiles) {
            int col = std::max(0, static_cast<int>(std::round(static_cast<double>(tile->x() - margin) / stepX)));
            int row = std::max(0, static_cast<int>(std::round(static_cast<double>(tile->y() - margin) / stepY)));
            while (used.count({col, row})) {
                col++;
                if (col >= maxCols) {
                    col = 0;
                    row++;
                }
            }
            used.insert({col, row});
            placeTile(tile, QPoint(margin + col * stepX, margin + row * stepY));
        }
        return;
    }

    QCollator collator;
    collator.setNumericMode(true);
    collator.setCaseSensitivity(Qt::CaseInsensitive);

    if (mode == TileArrangeMode::ByName) {
        std::sort(visibleTiles.begin(), visibleTiles.end(), [&](const MinimizedImageTile* a, const MinimizedImageTile* b) {
            return collator.compare(a->elementName(), b->elementName()) < 0;
        });
        for (int i = 0; i < visibleTiles.size(); ++i) {
            int col = i % maxCols;
            int row = i / maxCols;
            placeTile(visibleTiles[i], QPoint(margin + col * stepX, margin + row * stepY));
        }
        return;
    }

    if (mode == TileArrangeMode::ByOrder) {
        std::sort(visibleTiles.begin(), visibleTiles.end(), [&](const MinimizedImageTile* a, const MinimizedImageTile* b) {
            int ia = m_creationOrder.indexOf(a->elementName());
            int ib = m_creationOrder.indexOf(b->elementName());
            if (ia < 0) ia = 999999;
            if (ib < 0) ib = 999999;
            return ia < ib;
        });
        for (int i = 0; i < visibleTiles.size(); ++i) {
            int col = i % maxCols;
            int row = i / maxCols;
            placeTile(visibleTiles[i], QPoint(margin + col * stepX, margin + row * stepY));
        }
        return;
    }

    if (mode == TileArrangeMode::ByType) {
        // Group: 0 = Batch, 1 = RGB, 2 = Grayscale (non-mask), 3 = Attached Masks
        std::set<QString> maskNames;
        if (m_registry) {
            for (const auto& nm : m_registry->elementNames()) {
                if (auto att = m_registry->getMaskAttachment(nm)) {
                    maskNames.insert(QString::fromStdString(att->maskName));
                }
            }
        }
        auto groupOf = [&](const MinimizedImageTile* t) -> int {
            if (maskNames.count(t->elementName())) return 3;
            if (auto* w = t->sourceWindow()) {
                WorkspaceElement el = w->element();
                if (std::holds_alternative<ImageBatchPtr>(el)) return 0;
                if (std::holds_alternative<RGBImagePtr>(el)) return 1;
                if (std::holds_alternative<GrayscaleImagePtr>(el)) return 2;
            }
            return 2;
        };
        QMap<int, QList<MinimizedImageTile*>> groups;
        for (auto* t : visibleTiles) {
            groups[groupOf(t)].append(t);
        }
        int row = 0;
        for (int g = 0; g <= 3; ++g) {
            auto& list = groups[g];
            if (list.isEmpty()) continue;
            std::sort(list.begin(), list.end(), [&](const MinimizedImageTile* a, const MinimizedImageTile* b) {
                return collator.compare(a->elementName(), b->elementName()) < 0;
            });
            for (int i = 0; i < list.size(); ++i) {
                int col = i % maxCols;
                int r = row + (i / maxCols);
                placeTile(list[i], QPoint(margin + col * stepX, margin + r * stepY));
            }
            row += (list.size() + maxCols - 1) / maxCols;
        }
        return;
    }

    // TileArrangeMode::ByHierarchy:
    // Build parent-child lineage from:
    // 1) Mask attachment (mask is a child of its target image)
    // 2) OperationHistory prefix containment (longer history starting with parent's records)
    // 3) Name prefix match (e.g. "M31" -> "M31_calibrated" -> "M31_calibrated_bge")
    QMap<QString, MinimizedImageTile*> byName;
    for (auto* t : visibleTiles) byName[t->elementName()] = t;

    QMap<QString, QString> parentOf;
    QMap<QString, QStringList> childrenOf;

    // 1) Mask attachments
    if (m_registry) {
        for (auto* t : visibleTiles) {
            if (auto att = m_registry->getMaskAttachment(t->elementName().toStdString())) {
                QString mName = QString::fromStdString(att->maskName);
                if (byName.contains(mName) && mName != t->elementName() && !parentOf.contains(mName)) {
                    parentOf[mName] = t->elementName();
                }
            }
        }
    }

    // Helper: check if history A is a strict prefix of history B
    auto isHistoryPrefix = [](const OperationHistory& a, const OperationHistory& b) -> bool {
        const auto ra = a.appliedEntries();
        const auto rb = b.appliedEntries();
        if (ra.empty() || ra.size() >= rb.size()) return false;
        for (size_t i = 0; i < ra.size(); ++i) {
            if (ra[i].kind != rb[i].kind || ra[i].name != rb[i].name || ra[i].timestamp != rb[i].timestamp) {
                return false;
            }
        }
        return true;
    };

    // 2) OperationHistory prefix & 3) Name prefix
    for (auto* child : visibleTiles) {
        const QString cName = child->elementName();
        if (parentOf.contains(cName)) continue;

        QString bestParent;
        size_t bestHistLen = 0;
        int bestPrefixLen = 0;

        for (auto* cand : visibleTiles) {
            const QString pName = cand->elementName();
            if (pName == cName) continue;

            // Check history lineage first (strongest signal)
            if (child->sourceWindow() && cand->sourceWindow()) {
                const auto& ch = child->sourceWindow()->operationHistory();
                const auto& ph = cand->sourceWindow()->operationHistory();
                if (isHistoryPrefix(ph, ch) && ph.appliedEntries().size() > bestHistLen) {
                    bestHistLen = ph.appliedEntries().size();
                    bestParent = pName;
                }
            }

            // Fallback: name prefix lineage (e.g., "foo" -> "foo_bge", "foo_clone")
            if (bestHistLen == 0 && cName.startsWith(pName) && cName.size() > pName.size()) {
                QChar sep = cName.at(pName.size());
                if (sep == '_' || sep == '-' || sep == ' ' || sep == '.') {
                    if (pName.size() > bestPrefixLen) {
                        bestPrefixLen = pName.size();
                        bestParent = pName;
                    }
                }
            }
        }

        if (!bestParent.isEmpty()) {
            // Prevent cycles
            QString walk = bestParent;
            bool cycle = false;
            while (parentOf.contains(walk)) {
                walk = parentOf[walk];
                if (walk == cName) { cycle = true; break; }
            }
            if (!cycle) {
                parentOf[cName] = bestParent;
            }
        }
    }

    QStringList roots;
    for (auto* t : visibleTiles) {
        const QString nm = t->elementName();
        if (parentOf.contains(nm)) {
            childrenOf[parentOf[nm]].append(nm);
        } else {
            roots.append(nm);
        }
    }
    std::sort(roots.begin(), roots.end(), [&](const QString& a, const QString& b) {
        return collator.compare(a, b) < 0;
    });
    for (auto it = childrenOf.begin(); it != childrenOf.end(); ++it) {
        std::sort(it.value().begin(), it.value().end(), [&](const QString& a, const QString& b) {
            return collator.compare(a, b) < 0;
        });
    }

    // Lay out each lineage tree: root + BFS/DFS descendants along its own row(s)
    int currentRow = 0;
    for (const QString& root : roots) {
        QStringList lineage;
        std::function<void(const QString&)> collect = [&](const QString& node) {
            lineage.append(node);
            for (const QString& ch : childrenOf.value(node)) {
                collect(ch);
            }
        };
        collect(root);

        for (int i = 0; i < lineage.size(); ++i) {
            int col = i % maxCols;
            int r = currentRow + (i / maxCols);
            placeTile(byName[lineage[i]], QPoint(margin + col * stepX, margin + r * stepY));
        }
        currentRow += (lineage.size() + maxCols - 1) / maxCols;
    }
}

void WorkspaceArea::removeElementView(const QString& name) {
    if (m_tiles.contains(name)) {
        if (auto* tile = m_tiles.take(name)) {
            tile->deleteLater();
        }
    }
    m_creationOrder.removeAll(name);
    if (m_subWindows.contains(name)) {
        QMdiSubWindow* sub = m_subWindows[name];
        m_subWindows.remove(name);
        disconnect(sub, &QObject::destroyed, this, nullptr);
        if (auto* win = qobject_cast<WorkspaceImageWindow*>(sub->widget())) {
            disconnect(win, &WorkspaceImageWindow::closeRequested, this, nullptr);
        }
        sub->close();
    }
}

void WorkspaceArea::renameElementView(const QString& oldName, const QString& newName) {
    int idx = m_creationOrder.indexOf(oldName);
    if (idx >= 0) m_creationOrder[idx] = newName;

    if (m_tiles.contains(oldName)) {
        MinimizedImageTile* tile = m_tiles.take(oldName);
        if (tile) {
            tile->setElementName(newName);
            m_tiles[newName] = tile;
        }
    }

    if (m_subWindows.contains(oldName)) {
        QMdiSubWindow* sub = m_subWindows[oldName];
        m_subWindows.remove(oldName);
        m_subWindows[newName] = sub;
        sub->setWindowTitle(newName);
        
        disconnect(sub, &QObject::destroyed, this, nullptr);
        connect(sub, &QObject::destroyed, this, [this, newName]() {
            if (m_destroying) return;
            if (m_tiles.contains(newName)) {
                if (auto* tile = m_tiles.take(newName)) tile->deleteLater();
            }
            m_creationOrder.removeAll(newName);
            if (m_subWindows.contains(newName)) {
                m_subWindows.remove(newName);
                emit elementClosed(newName);
            }
        });

        if (auto* win = qobject_cast<WorkspaceImageWindow*>(sub->widget())) {
            win->updateName(newName);
            disconnect(win, &WorkspaceImageWindow::closeRequested, this, nullptr);
            connect(win, &WorkspaceImageWindow::closeRequested, this, [this, newName](const QString&) {
                if (m_destroying) return;
                if (m_tiles.contains(newName)) {
                    if (auto* tile = m_tiles.take(newName)) tile->deleteLater();
                }
                m_creationOrder.removeAll(newName);
                if (m_subWindows.contains(newName)) {
                    m_subWindows.remove(newName);
                    emit elementClosed(newName);
                }
            });
        }
    }
}

ImageVariant WorkspaceArea::getActiveImage() const {
    QList<QMdiSubWindow*> windows = subWindowList(QMdiArea::ActivationHistoryOrder);
    for (int i = windows.size() - 1; i >= 0; --i) {
        QMdiSubWindow* sub = windows[i];
        if (!sub || !sub->isVisible()) continue;
        if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(sub)) {
            if (wsSub->isTiled()) continue;
        }
        if (auto* win = qobject_cast<WorkspaceImageWindow*>(sub->widget())) {
            return win->currentImage();
        }
    }
    return ImageVariant();
}

QString WorkspaceArea::getActiveImageName() const {
    QList<QMdiSubWindow*> windows = subWindowList(QMdiArea::ActivationHistoryOrder);
    for (int i = windows.size() - 1; i >= 0; --i) {
        QMdiSubWindow* sub = windows[i];
        if (!sub || !sub->isVisible()) continue;
        if (auto* wsSub = qobject_cast<WorkspaceSubWindow*>(sub)) {
            if (wsSub->isTiled()) continue;
        }
        if (auto* win = qobject_cast<WorkspaceImageWindow*>(sub->widget())) {
            return win->name();
        }
    }
    return QString();
}

WorkspaceImageWindow* WorkspaceArea::getImageWindow(const QString& name) const {
    if (m_subWindows.contains(name)) {
        QMdiSubWindow* sub = m_subWindows[name];
        if (sub) {
            return qobject_cast<WorkspaceImageWindow*>(sub->widget());
        }
    }
    return nullptr;
}

void WorkspaceArea::resizeEvent(QResizeEvent* event) {
    QMdiArea::resizeEvent(event);
    if (m_snapOverlay && viewport()) {
        m_snapOverlay->setGeometry(viewport()->rect());
    }
}

bool WorkspaceArea::viewportEvent(QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress) {
        auto* me = static_cast<QMouseEvent*>(event);
        QWidget* child = viewport() ? viewport()->childAt(me->pos()) : nullptr;
        if (!child || child == m_snapOverlay) {
            clearTileSelection();
        }
    }
    return QMdiArea::viewportEvent(event);
}

void WorkspaceArea::contextMenuEvent(QContextMenuEvent* event) {
    // Only show workspace background menu if click is on empty viewport (not inside a subwindow or tile)
    QWidget* child = viewport() ? viewport()->childAt(viewport()->mapFrom(this, event->pos())) : nullptr;
    if (child && child != m_snapOverlay) {
        QMdiArea::contextMenuEvent(event);
        return;
    }

    QMenu menu(this);
    menu.setStyleSheet(
        "QMenu { background-color: #202020; color: #ffffff; border: 1px solid #555; }"
        "QMenu::item { padding: 5px 20px; }"
        "QMenu::item:selected { background-color: #007acc; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #3a3a3a; margin: 4px 6px; }"
    );

    QMenu* arrangeMenu = menu.addMenu("Arrange Image Tiles");
    connect(arrangeMenu->addAction("By Hierarchy (Lineage)"), &QAction::triggered, this, [this]() {
        arrangeMinimizedTiles(TileArrangeMode::ByHierarchy);
    });
    connect(arrangeMenu->addAction("By Name"), &QAction::triggered, this, [this]() {
        arrangeMinimizedTiles(TileArrangeMode::ByName);
    });
    connect(arrangeMenu->addAction("By Type"), &QAction::triggered, this, [this]() {
        arrangeMinimizedTiles(TileArrangeMode::ByType);
    });
    connect(arrangeMenu->addAction("By Creation Order"), &QAction::triggered, this, [this]() {
        arrangeMinimizedTiles(TileArrangeMode::ByOrder);
    });
    arrangeMenu->addSeparator();
    connect(arrangeMenu->addAction("Snap All to Grid"), &QAction::triggered, this, [this]() {
        arrangeMinimizedTiles(TileArrangeMode::SnapToGrid);
    });

    QAction* snapAct = menu.addAction("Snap Tiles to Borders && Align");
    snapAct->setCheckable(true);
    snapAct->setChecked(m_snapTilesEnabled);
    connect(snapAct, &QAction::toggled, this, &WorkspaceArea::setSnapTilesEnabled);

    menu.addSeparator();
    connect(menu.addAction("Minimize All Images"), &QAction::triggered, this, &WorkspaceArea::minimizeAllImages);
    connect(menu.addAction("Restore All Images"), &QAction::triggered, this, &WorkspaceArea::restoreAllImages);

    menu.exec(event->globalPos());
}

} // namespace blastro
