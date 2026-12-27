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
#include "core/OperationHistory.h"
#include "ImageView.h"
#include "HtWidget.h"
#include <QWidget>
#include <QJsonObject>
#include <QPushButton>
#include <QToolButton>
#include <QMenu>
#include <QAction>
#include <QActionGroup>
#include <QButtonGroup>
#include <QLabel>
#include <QCloseEvent>

namespace blastro {

class WorkspaceImageWindow : public QWidget {
    Q_OBJECT
public:
    WorkspaceImageWindow(const QString& name, const WorkspaceElement& element, QWidget* parent = nullptr);
    ~WorkspaceImageWindow() override = default;

    ImageVariant currentImage() const;
    ImageVariant originalImage() const;
    ImageView* imageView() const { return m_imageView; }
    WorkspaceElement element() const { return m_element; }
    QWidget* viewportWidget() const { return m_viewportWidget; }
    QString name() const { return m_name; }

    void updateName(const QString& newName);
    void notifyImageUpdated();
    void setUpdatesSuspended(bool suspended);

    void setElement(const WorkspaceElement& element, bool preserveZoom = false);

    // Undo/Redo & Operation History support
    void undo();
    void redo();
    bool canUndo() const { return !m_undoStack.empty(); }
    bool canRedo() const { return !m_redoStack.empty(); }
    size_t undoDepth() const { return m_undoStack.size(); }
    size_t redoDepth() const { return m_redoStack.size(); }
    void setMaxUndoDepth(size_t depth) { m_maxUndoDepth = std::max<size_t>(1, depth); }
    size_t maxUndoDepth() const { return m_maxUndoDepth; }
    void saveUndoState(const OperationRecord& record = OperationRecord::makeUnknown());
    void rollbackUndoState(bool restoreImage = true);
    void clearUndoRedo();

    const OperationHistory& operationHistory() const { return m_history; }
    void setOperationHistory(const OperationHistory& history);
    void appendHistoryRecord(const OperationRecord& record);
    size_t snapshotFloorCursor() const;
    bool jumpToHistoryCursor(size_t targetCursor);
    QString undoActionLabel() const;
    QString redoActionLabel() const;

    // Serialization
    QJsonObject serializeWindowState() const;
    void restoreWindowState(const QJsonObject& obj);

    // Live Preview Support
    bool hasPreviewActive() const {
        return m_imageView && (m_imageView->hasPreviewImage() ||
                               m_imageView->hasLivePreview() ||
                               m_imageView->hasPreviewMaskOverlay());
    }
    void setPreviewImage(const ImageVariant& previewImage, bool applyMask = true);
    void setLivePreview(const std::vector<std::vector<unsigned char>>& liveLut,
                        const std::vector<unsigned char>& liveSatLut,
                        const std::vector<unsigned char>& liveLumLut = std::vector<unsigned char>());
    void setPreviewMaskOverlay(GrayscaleImagePtr mask);
    void restoreOriginalImage();
    void commitPreviewImage(const ImageVariant& finalImage);

    // Attached Mask UI state (synced from WorkspaceRegistry)
    void setMaskState(const QString& maskName, GrayscaleImagePtr mask, bool enabled, bool inverted, bool visible);
    void clearMaskState();

signals:
    void renameRequested(const QString& oldName, const QString& newName);
    void closeRequested(const QString& name);
    void undoRedoStateChanged();
    void imageUpdated();
    void frameChanged(int index);
    void maskVisibilityToggleRequested(const QString& targetName);

private slots:
    void onModeButtonClicked(int id);
    void onStretchParamsChangedInWidget(const std::array<double, 6>& b, const std::array<double, 6>& w, const std::array<double, 6>& m);
    void onStretchParamsChangedInView(const std::array<double, 3>& b, const std::array<double, 3>& w, const std::array<double, 3>& m);
    void onFrameChanged(int index);
    void onRenameClicked();

private:
    void updateHistogram();

    QString m_name;
    WorkspaceElement m_element;
    
    ImageView* m_imageView;
    QWidget* m_viewportWidget; // ImageView or BatchImageWidget


    // UI elements
    QWidget* m_headerBar;
    QButtonGroup* m_modeGroup;
    QPushButton* m_normalBtn;
    QPushButton* m_stretchBtn;
    QPushButton* m_autoBtn;
    QPushButton* m_localHistBtn;
    QPushButton* m_linkedBtn;
    QToolButton* m_cfaBtn = nullptr;
    QMenu* m_cfaMenu = nullptr;
    QAction* m_cfaOffAct = nullptr;
    QAction* m_cfaMosaicAct = nullptr;
    QAction* m_cfaDebayerAct = nullptr;
    QAction* m_cfaPatAutoAct = nullptr;
    QAction* m_cfaPatRggbAct = nullptr;
    QAction* m_cfaPatBggrAct = nullptr;
    QAction* m_cfaPatGrbgAct = nullptr;
    QAction* m_cfaPatGbrgAct = nullptr;
    QPushButton* m_expandHistBtn;
    QPushButton* m_nameBtn;
    QPushButton* m_maskBadgeBtn = nullptr;

    // Collapsible Histogram layout elements
    QWidget* m_headerHistContainer;
    QWidget* m_expandedHistBar;
    bool m_histExpanded = false;
    int m_currentFrame = 0;  // tracks current batch frame for serialization

    // Channel selection buttons for RGB Images
    QButtonGroup* m_channelGroup;
    QPushButton* m_rChanBtn;
    QPushButton* m_gChanBtn;
    QPushButton* m_bChanBtn;
    QPushButton* m_rgbChanBtn;

    HtWidget* m_histogramWidget;

    struct UndoState {
        ImageVariant image;
    };
    std::vector<UndoState> m_undoStack;
    std::vector<UndoState> m_redoStack;
    OperationHistory m_history;
    size_t m_maxUndoDepth = 20;

    void syncHistoryToElementMetadata();

protected:
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void onExpandHistClicked();
    void updateNameLabelText();
    void updateCfaControls();
    bool isNativeRGBElement() const;
};

} // namespace blastro
