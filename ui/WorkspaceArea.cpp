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

namespace blastro {

WorkspaceArea::WorkspaceArea(QWidget* parent)
    : QMdiArea(parent) {
    setViewMode(QMdiArea::SubWindowView);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setStyleSheet("background-color: #121212;");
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

    // Create MDI subwindow
    QMdiSubWindow* sub = addSubWindow(viewWidget);
    sub->setWindowTitle(name);
    sub->setWindowIcon(QIcon(":/icons/bl_symbol_icon.png"));
    sub->setAttribute(Qt::WA_DeleteOnClose);
    sub->resize(800, 600);
    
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
