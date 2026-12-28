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

#include "ui/MinimizedImageTile.h"
#include "ui/WorkspaceImageWindow.h"
#include "ui/WorkspaceArea.h"
#include "ui/ImageView.h"
#include <QPainter>
#include <QPainterPath>
#include <QMouseEvent>
#include <QFocusEvent>
#include <QContextMenuEvent>
#include <QMenu>
#include <QFontMetrics>
#include <QInputDialog>

namespace blastro {

MinimizedImageTile::MinimizedImageTile(const QString& name,
                                       WorkspaceImageWindow* sourceWindow,
                                       WorkspaceArea* workspaceArea,
                                       QWidget* parent)
    : QWidget(parent),
      m_name(name),
      m_sourceWindow(sourceWindow),
      m_workspaceArea(workspaceArea) {
    setFixedSize(kTileWidth, kTileHeight);
    setMouseTracking(true);
    setCursor(Qt::OpenHandCursor);
    setFocusPolicy(Qt::ClickFocus);
    setAttribute(Qt::WA_StyledBackground, false);

    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(80);
    connect(m_refreshTimer, &QTimer::timeout, this, &MinimizedImageTile::refreshThumbnail);

    if (m_sourceWindow) {
        connect(m_sourceWindow, &WorkspaceImageWindow::imageUpdated,
                this, &MinimizedImageTile::scheduleThumbnailRefresh);
        connect(m_sourceWindow, &WorkspaceImageWindow::frameChanged,
                this, &MinimizedImageTile::scheduleThumbnailRefresh);
        if (m_sourceWindow->imageView()) {
            connect(m_sourceWindow->imageView(), &ImageView::displayModeChanged,
                    this, &MinimizedImageTile::scheduleThumbnailRefresh);
            connect(m_sourceWindow->imageView(), &ImageView::cfaPreviewChanged,
                    this, &MinimizedImageTile::scheduleThumbnailRefresh);
        }
    }

    refreshThumbnail();
}

void MinimizedImageTile::setElementName(const QString& name) {
    if (m_name == name) return;
    m_name = name;
    updateMetadataBadges();
    update();
}

void MinimizedImageTile::setSelected(bool selected) {
    if (m_selected == selected) return;
    m_selected = selected;
    update();
}

void MinimizedImageTile::scheduleThumbnailRefresh() {
    if (m_refreshTimer && isVisible()) {
        m_refreshTimer->start();
    }
}

void MinimizedImageTile::refreshThumbnail() {
    updateMetadataBadges();
    if (m_sourceWindow && m_sourceWindow->imageView()) {
        m_thumbnail = m_sourceWindow->imageView()->renderThumbnail(QSize(kThumbWidth, kThumbHeight));
    } else {
        m_thumbnail = QPixmap();
    }
    update();
}

void MinimizedImageTile::updateMetadataBadges() {
    m_badgeText.clear();
    m_hasMask = false;
    QString tip = m_name;

    if (m_sourceWindow) {
        WorkspaceElement elem = m_sourceWindow->element();
        if (std::holds_alternative<ImageBatchPtr>(elem)) {
            auto batch = std::get<ImageBatchPtr>(elem);
            if (batch) {
                m_badgeText = QString("%1f").arg(batch->count());
                tip += QString("\nBatch (%1 frames)").arg(batch->count());
            }
        } else if (std::holds_alternative<RGBImagePtr>(elem)) {
            auto rgb = std::get<RGBImagePtr>(elem);
            if (rgb) {
                tip += QString("\nRGB %1×%2").arg(rgb->width()).arg(rgb->height());
            }
        } else if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
            auto g = std::get<GrayscaleImagePtr>(elem);
            if (g) {
                tip += QString("\nMono %1×%2").arg(g->width()).arg(g->height());
            }
        }
        if (auto* iv = m_sourceWindow->imageView()) {
            m_hasMask = iv->hasMaskOverlay();
            if (m_hasMask) tip += "\nMask attached";
            QString modeStr = iv->hasShownDisplayMode() ? iv->displayModeName() : "Auto (preview)";
            tip += QString("\nPreview: %1").arg(modeStr);
        }
    }
    tip += "\nDouble-click to restore • Drag to organize";
    setToolTip(tip);
}

QRect MinimizedImageTile::closeButtonRect() const {
    return QRect(width() - 22, 6, 16, 16);
}

void MinimizedImageTile::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF cardRect = rect().adjusted(1, 1, -1, -1);
    QPainterPath cardPath;
    cardPath.addRoundedRect(cardRect, 6.0, 6.0);

    // Card background
    p.fillPath(cardPath, m_selected ? QColor(34, 42, 50) : QColor(28, 28, 30));

    // Thumbnail viewport frame
    const QRect thumbFrame(6, 6, kThumbWidth, kThumbHeight);
    p.fillRect(thumbFrame, QColor(12, 12, 14));

    if (!m_thumbnail.isNull()) {
        QSize pixSz = m_thumbnail.size();
        int px = thumbFrame.x() + (thumbFrame.width() - pixSz.width()) / 2;
        int py = thumbFrame.y() + (thumbFrame.height() - pixSz.height()) / 2;
        p.drawPixmap(px, py, m_thumbnail);
    } else {
        p.setPen(QColor(110, 110, 115));
        p.drawText(thumbFrame, Qt::AlignCenter, "No Preview");
    }

    // Subtle inner border around thumbnail
    p.setPen(QPen(QColor(52, 52, 56), 1.0));
    p.drawRect(thumbFrame);

    // Top-left badges (Batch frame count + Mask indicator)
    int badgeX = thumbFrame.left() + 4;
    const int badgeY = thumbFrame.top() + 4;
    QFont badgeFont = font();
    badgeFont.setPointSize(8);
    badgeFont.setBold(true);
    p.setFont(badgeFont);

    if (!m_badgeText.isEmpty()) {
        QFontMetrics fm(badgeFont);
        int bw = fm.horizontalAdvance(m_badgeText) + 10;
        QRect bRect(badgeX, badgeY, bw, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 122, 204, 210));
        p.drawRoundedRect(bRect, 3.0, 3.0);
        p.setPen(Qt::white);
        p.drawText(bRect, Qt::AlignCenter, m_badgeText);
        badgeX += bw + 4;
    }

    if (m_hasMask) {
        QRect mRect(badgeX, badgeY, 16, 16);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(210, 55, 55, 215));
        p.drawRoundedRect(mRect, 3.0, 3.0);
        p.setPen(Qt::white);
        p.drawText(mRect, Qt::AlignCenter, "M");
    }

    // Hover close button (top-right)
    if (m_hovered || m_closeHovered) {
        QRect cRect = closeButtonRect();
        p.setPen(Qt::NoPen);
        p.setBrush(m_closeHovered ? QColor(200, 50, 50, 230) : QColor(25, 25, 28, 190));
        p.drawRoundedRect(cRect, 3.0, 3.0);
        p.setPen(QPen(Qt::white, 1.5));
        p.drawLine(cRect.left() + 4, cRect.top() + 4, cRect.right() - 4, cRect.bottom() - 4);
        p.drawLine(cRect.right() - 4, cRect.top() + 4, cRect.left() + 4, cRect.bottom() - 4);
    }

    // Footer title label
    const QRect labelRect(8, thumbFrame.bottom() + 4, width() - 16, height() - thumbFrame.bottom() - 8);
    QFont labelFont = font();
    labelFont.setPointSize(9);
    labelFont.setBold(m_selected);
    p.setFont(labelFont);
    QFontMetrics lfm(labelFont);
    QString elided = lfm.elidedText(m_name, Qt::ElideMiddle, labelRect.width());
    p.setPen(m_selected ? QColor(240, 248, 255) : QColor(220, 220, 224));
    p.drawText(labelRect, Qt::AlignVCenter | Qt::AlignHCenter, elided);

    // Outer card border
    QColor borderColor = m_selected ? QColor(0, 150, 235)
                       : (m_hovered ? QColor(0, 188, 212) : QColor(64, 64, 70));
    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(borderColor, m_selected ? 2.0 : 1.0));
    p.drawPath(cardPath);
}

void MinimizedImageTile::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        if (closeButtonRect().contains(event->pos())) {
            emit closeRequested(m_name);
            event->accept();
            return;
        }
        setFocus(Qt::MouseFocusReason);
        emit selectedChanged(this);
        m_dragging = true;
        m_movedDuringDrag = false;
        m_dragOffset = event->pos();
        m_pressGlobalPos = event->globalPosition().toPoint();
        setCursor(Qt::ClosedHandCursor);
        raise();
        if (m_workspaceArea) {
            m_workspaceArea->enforceLayerOrder();
        }
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void MinimizedImageTile::mouseMoveEvent(QMouseEvent* event) {
    bool overClose = closeButtonRect().contains(event->pos());
    if (overClose != m_closeHovered) {
        m_closeHovered = overClose;
        setCursor(overClose ? Qt::PointingHandCursor : (m_dragging ? Qt::ClosedHandCursor : Qt::OpenHandCursor));
        update();
    }

    if (m_dragging && (event->buttons() & Qt::LeftButton)) {
        QPoint delta = event->globalPosition().toPoint() - m_pressGlobalPos;
        if (!m_movedDuringDrag && delta.manhattanLength() > 3) {
            m_movedDuringDrag = true;
        }
        if (m_movedDuringDrag && parentWidget()) {
            QPoint parentPos = mapToParent(event->pos()) - m_dragOffset;
            if (m_workspaceArea) {
                bool bypassSnap = (event->modifiers() & Qt::AltModifier) != 0;
                parentPos = m_workspaceArea->computeSnappedTilePosition(this, parentPos, bypassSnap);
            } else {
                parentPos.setX(std::max(0, parentPos.x()));
                parentPos.setY(std::max(0, parentPos.y()));
            }
            move(parentPos);
        }
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void MinimizedImageTile::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && m_dragging) {
        m_dragging = false;
        setCursor(closeButtonRect().contains(event->pos()) ? Qt::PointingHandCursor : Qt::OpenHandCursor);
        if (m_workspaceArea) {
            m_workspaceArea->clearTileSnapGuides();
        }
        if (m_movedDuringDrag) {
            emit positionCommitted(m_name, pos());
        }
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

void MinimizedImageTile::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && !closeButtonRect().contains(event->pos())) {
        emit restoreRequested(m_name);
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

void MinimizedImageTile::enterEvent(QEnterEvent* event) {
    m_hovered = true;
    update();
    QWidget::enterEvent(event);
}

void MinimizedImageTile::leaveEvent(QEvent* event) {
    m_hovered = false;
    m_closeHovered = false;
    update();
    QWidget::leaveEvent(event);
}

void MinimizedImageTile::focusOutEvent(QFocusEvent* event) {
    if (event->reason() != Qt::PopupFocusReason) {
        setSelected(false);
    }
    QWidget::focusOutEvent(event);
}

void MinimizedImageTile::contextMenuEvent(QContextMenuEvent* event) {
    QMenu menu(this);
    menu.setStyleSheet(
        "QMenu { background-color: #202020; color: #ffffff; border: 1px solid #555; }"
        "QMenu::item { padding: 5px 20px; }"
        "QMenu::item:selected { background-color: #007acc; color: #ffffff; }"
        "QMenu::separator { height: 1px; background: #3a3a3a; margin: 4px 6px; }"
    );

    QAction* restoreAct = menu.addAction("Restore Window");
    QAction* renameAct = menu.addAction("Rename...");
    menu.addSeparator();

    if (m_workspaceArea) {
        QMenu* arrangeMenu = menu.addMenu("Arrange All Tiles");
        QAction* arrHier = arrangeMenu->addAction("By Hierarchy (Lineage)");
        QAction* arrName = arrangeMenu->addAction("By Name");
        QAction* arrType = arrangeMenu->addAction("By Type");
        QAction* arrOrder = arrangeMenu->addAction("By Creation Order");
        arrangeMenu->addSeparator();
        QAction* arrGrid = arrangeMenu->addAction("Snap All to Grid");

        connect(arrHier, &QAction::triggered, m_workspaceArea, [ws = m_workspaceArea]() {
            ws->arrangeMinimizedTiles(TileArrangeMode::ByHierarchy);
        });
        connect(arrName, &QAction::triggered, m_workspaceArea, [ws = m_workspaceArea]() {
            ws->arrangeMinimizedTiles(TileArrangeMode::ByName);
        });
        connect(arrType, &QAction::triggered, m_workspaceArea, [ws = m_workspaceArea]() {
            ws->arrangeMinimizedTiles(TileArrangeMode::ByType);
        });
        connect(arrOrder, &QAction::triggered, m_workspaceArea, [ws = m_workspaceArea]() {
            ws->arrangeMinimizedTiles(TileArrangeMode::ByOrder);
        });
        connect(arrGrid, &QAction::triggered, m_workspaceArea, [ws = m_workspaceArea]() {
            ws->arrangeMinimizedTiles(TileArrangeMode::SnapToGrid);
        });

        QAction* snapAct = menu.addAction("Snap Borders && Align");
        snapAct->setCheckable(true);
        snapAct->setChecked(m_workspaceArea->snapTilesEnabled());
        connect(snapAct, &QAction::toggled, m_workspaceArea, &WorkspaceArea::setSnapTilesEnabled);

        menu.addSeparator();
        QAction* minAllAct = menu.addAction("Minimize All Images");
        connect(minAllAct, &QAction::triggered, m_workspaceArea, &WorkspaceArea::minimizeAllImages);
        QAction* resAllAct = menu.addAction("Restore All Images");
        connect(resAllAct, &QAction::triggered, m_workspaceArea, &WorkspaceArea::restoreAllImages);
    }

    menu.addSeparator();
    QAction* closeAct = menu.addAction("Close Image");

    connect(restoreAct, &QAction::triggered, this, [this]() { emit restoreRequested(m_name); });
    connect(renameAct, &QAction::triggered, this, [this]() { emit renameRequested(m_name); });
    connect(closeAct, &QAction::triggered, this, [this]() { emit closeRequested(m_name); });

    menu.exec(event->globalPos());
}

} // namespace blastro
