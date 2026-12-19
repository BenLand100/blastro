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

#include "WorkspaceArea.h"
#include "WorkspaceImageWindow.h"
#include <QMdiSubWindow>
#include <QVBoxLayout>
#include <QMessageBox>
#include <QIcon>
#include <QWindowStateChangeEvent>

namespace blastro {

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
    if (m_maximizeRestoresOriginalSize && event->type() == QEvent::WindowStateChange) {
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
    QMdiSubWindow::changeEvent(event);
}

WorkspaceArea::WorkspaceArea(QWidget* parent)
    : QMdiArea(parent) {
    setViewMode(QMdiArea::SubWindowView);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setStyleSheet("background-color: #121212;");
    connect(this, &QMdiArea::subWindowActivated, this, [this](QMdiSubWindow*) {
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

    QList<WorkspaceSubWindow*> current;
    for (QObject* child : vp->children()) {
        if (auto* sub = qobject_cast<WorkspaceSubWindow*>(child)) {
            if (sub->isVisible()) {
                current.append(sub);
            }
        }
    }
    if (current.size() < 2) return;

    QList<WorkspaceSubWindow*> desired;
    desired.reserve(current.size());
    for (int tier = static_cast<int>(MdiLayer::Image);
         tier <= static_cast<int>(MdiLayer::Algorithm); ++tier) {
        for (WorkspaceSubWindow* sub : current) {
            if (static_cast<int>(sub->layer()) == tier) {
                desired.append(sub);
            }
        }
    }

    if (current == desired) return;

    m_enforcingLayerOrder = true;
    auto currentIndexOf = [vp](const WorkspaceSubWindow* target) {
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
            sub->show();
            sub->raise();
            sub->setFocus();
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
    }
    
    // Calculate cascading position: offset in x and y sequentially, then offset in x and repeat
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
        if (m_subWindows.contains(closedName)) {
            m_subWindows.remove(closedName);
            emit elementClosed(closedName);
        }
    });

    // Connect window destroyed signal to clean up our local map and notify
    connect(sub, &QObject::destroyed, this, [this, name]() {
        if (m_destroying) return;
        if (m_subWindows.contains(name)) {
            m_subWindows.remove(name);
            emit elementClosed(name);
        }
    });

    m_subWindows[name] = sub;
    if (visible) {
        sub->show();
    } else {
        sub->hide();
    }
    return sub;
}

void WorkspaceArea::showElementView(const QString& name) {
    if (m_subWindows.contains(name)) {
        QMdiSubWindow* sub = m_subWindows[name];
        if (sub) {
            sub->show();
            sub->raise();
            sub->setFocus();
        }
    }
}

bool WorkspaceArea::isElementViewVisible(const QString& name) const {
    if (m_subWindows.contains(name)) {
        QMdiSubWindow* sub = m_subWindows[name];
        return sub && sub->isVisible();
    }
    return false;
}

void WorkspaceArea::removeElementView(const QString& name) {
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
    if (m_subWindows.contains(oldName)) {
        QMdiSubWindow* sub = m_subWindows[oldName];
        m_subWindows.remove(oldName);
        m_subWindows[newName] = sub;
        sub->setWindowTitle(newName);
        
        // Update destruction connection
        disconnect(sub, &QObject::destroyed, this, nullptr);
        connect(sub, &QObject::destroyed, this, [this, newName]() {
            if (m_subWindows.contains(newName)) {
                m_subWindows.remove(newName);
                emit elementClosed(newName);
            }
        });

        if (auto* win = qobject_cast<WorkspaceImageWindow*>(sub->widget())) {
            win->updateName(newName);
            disconnect(win, &WorkspaceImageWindow::closeRequested, this, nullptr);
            connect(win, &WorkspaceImageWindow::closeRequested, this, [this, newName](const QString&) {
                if (m_subWindows.contains(newName)) {
                    m_subWindows.remove(newName);
                    emit elementClosed(newName);
                }
            });
        }
    }
}

ImageVariant WorkspaceArea::getActiveImage() const {
    // Search in activation history order (most recently active first)
    QList<QMdiSubWindow*> windows = subWindowList(QMdiArea::ActivationHistoryOrder);
    for (int i = windows.size() - 1; i >= 0; --i) {
        QMdiSubWindow* sub = windows[i];
        if (!sub) continue;
        QWidget* widget = sub->widget();
        if (auto win = qobject_cast<WorkspaceImageWindow*>(widget)) {
            return win->currentImage();
        }
    }
    return ImageVariant();
}

QString WorkspaceArea::getActiveImageName() const {
    // Search in activation history order (most recently active first)
    QList<QMdiSubWindow*> windows = subWindowList(QMdiArea::ActivationHistoryOrder);
    for (int i = windows.size() - 1; i >= 0; --i) {
        QMdiSubWindow* sub = windows[i];
        if (!sub) continue;
        QWidget* widget = sub->widget();
        if (auto win = qobject_cast<WorkspaceImageWindow*>(widget)) {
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

} // namespace blastro
