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
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "algorithms/StarFinder.h"
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QGraphicsPixmapItem>
#include <QJsonObject>
#include <QWheelEvent>
#include <array>


namespace blastro {

class ImageView : public QGraphicsView {
    Q_OBJECT
public:
    enum DisplayMode {
        Normal,
        Stretch,
        Autostretch,
        LocalHist,
        CustomLUT
    };

    enum ChannelMode {
        RGB_ALL,
        RED_ONLY,
        GREEN_ONLY,
        BLUE_ONLY
    };

    enum CfaPreviewMode {
        CfaOff = 0,
        CfaMosaic = 1,
        CfaDebayer = 2
    };

    explicit ImageView(QWidget* parent = nullptr);
    ~ImageView() override = default;

    void setImage(const ImageVariant& image, bool preserveStretch = false, bool preserveZoom = false);
    ImageVariant currentImage() const { return m_currentImage; }
    int autoStretchLevel() const { return m_autoStretchLevel; }
    int localHistLevel() const { return m_localHistLevel; }

    void setUpdatesSuspended(bool suspended);
    bool isUpdatesSuspended() const { return m_updatesSuspended; }
    
    // Channel mode
    ChannelMode channelMode() const { return m_channelMode; }
    void setChannelMode(ChannelMode mode);

    // Raw OSC / CFA preview mode (display-only for grayscale images)
    CfaPreviewMode cfaPreviewMode() const { return m_cfaPreviewMode; }
    void setCfaPreviewMode(CfaPreviewMode mode);
    std::string cfaPatternOverride() const { return m_cfaPatternOverride; }
    void setCfaPatternOverride(const std::string& pattern);
    std::string resolvedCfaPattern() const;
    bool hasBayerMetadata() const;
    bool isCfaPreviewActive() const;
    
    // Display modes and stretching
    DisplayMode displayMode() const { return m_displayMode; }
    bool hasActiveDisplayStretch() const { return m_displayMode != Normal; }
    bool hasShownDisplayMode() const { return m_hasShownDisplayMode; }
    QString displayModeName() const;
    ImageVariant renderCurrentStretch();
    QPixmap renderThumbnail(const QSize& maxSize) const;
    void setDisplayMode(DisplayMode mode, bool cycle = false);
    void setAutoStretchLevel(int level);
    void setLocalHistLevel(int level);
    ImageVariant renderLocalHistImage(int level);
    
    double blackpoint(int channel = 0) const { return m_blackpoint[std::clamp(channel, 0, 2)]; }
    double whitepoint(int channel = 0) const { return m_whitepoint[std::clamp(channel, 0, 2)]; }
    double midpoint(int channel = 0) const { return m_midpoint[std::clamp(channel, 0, 2)]; }
    const std::array<double, 3>& blackpoints() const { return m_blackpoint; }
    const std::array<double, 3>& whitepoints() const { return m_whitepoint; }
    const std::array<double, 3>& midpoints() const { return m_midpoint; }
    void setStretchParams(double b, double w, double m, int channel = 0);
    void setStretchParams(const std::array<double, 3>& b, const std::array<double, 3>& w, const std::array<double, 3>& m);
    void setPreviewImage(const ImageVariant& previewImage);
    void clearPreviewImage();
    bool hasPreviewImage() const {
        if (std::holds_alternative<GrayscaleImagePtr>(m_previewImage))
            return std::get<GrayscaleImagePtr>(m_previewImage) != nullptr;
        if (std::holds_alternative<RGBImagePtr>(m_previewImage))
            return std::get<RGBImagePtr>(m_previewImage) != nullptr;
        return false;
    }

    void setLivePreview(const std::vector<std::vector<unsigned char>>& liveLut,
                        const std::vector<unsigned char>& liveSatLut = std::vector<unsigned char>(),
                        const std::vector<unsigned char>& liveLumLut = std::vector<unsigned char>());
    void clearLivePreview();
    bool hasLivePreview() const;
    
    bool channelsLinked() const { return m_channelsLinked; }
    void setChannelsLinked(bool linked);
    
    void runAutostretch();
    
    std::vector<std::vector<int>> getHistogram(int bins = 2048) const;

    void zoomIn();
    void zoomOut();
    void resetZoom();
    bool fitToWindow();

    // Serialization
    QJsonObject serializeViewState() const;
    void restoreViewState(const QJsonObject& obj);

    void setFrameSelectedStatus(bool selected);

    QRect selectionRect() const { return m_selectionRect; }
    bool hasSelection() const { return m_hasSelection; }
    void clearSelection();
    QSize currentImageSize() const;

    // Star/Constellation Visualization
    void setShowStars(bool show);
    void setShowConstellations(bool show);
    void setStars(const std::vector<Star>& stars);

    // BGE control points editing mode
    bool bgeMode() const { return m_bgeMode; }
    void setBgeMode(bool enabled);
    std::vector<std::pair<double, double>> getBgeControlPoints() const;
    void setBgeControlPoints(const std::vector<std::pair<double, double>>& pts, bool notify = true);
    void setBgeControlPointWeights(const std::vector<double>& weights);
    void clearBgeControlPointWeights();
    bool showBgeControlPoints() const { return m_showBgeControlPoints; }
    void setShowBgeControlPoints(bool show, bool manual = false);

    // Mask overlay & masked live preview
    void setMaskOverlay(GrayscaleImagePtr mask, bool enabled, bool inverted, bool visible);
    void clearMaskOverlay();
    bool hasMaskOverlay() const { return m_maskImage != nullptr; }
    GrayscaleImagePtr maskOverlayImage() const { return m_maskImage; }
    bool isMaskEnabled() const { return m_maskEnabled; }
    bool isMaskInverted() const { return m_maskInverted; }
    bool isMaskVisible() const { return m_maskVisible; }

    // Temporary preview mask overlay (used by RangeMaskDialog without mutating attached mask)
    void setPreviewMaskOverlay(GrayscaleImagePtr mask);
    void clearPreviewMaskOverlay();
    bool hasPreviewMaskOverlay() const { return m_previewMaskImage != nullptr; }

signals:
    void stretchParamsChanged(const std::array<double, 3>& b, const std::array<double, 3>& w, const std::array<double, 3>& m);
    void channelsLinkedChanged(bool linked);
    void mousePosChanged(int x, int y, bool isRGB, const std::vector<float>& values);
    void selectionChanged();
    void bgeControlPointsVisibilityChanged();
    void bgeControlPointsChanged();
    void cfaPreviewChanged(ImageView::CfaPreviewMode mode, const QString& resolvedPattern);
    void displayModeChanged();

protected:
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void drawBackground(QPainter* painter, const QRectF& rect) override;
    void drawForeground(QPainter* painter, const QRectF& rect) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void updateView();
    void updateLUT();
    float applyMTF(float v, float B, float W, float M);
    void clearCLAHE();
    void ensureLocalHistComputed();
    ImageVariant activeImage() const;
    void applyLivePreviewToPixel(float& r, float& g, float& b) const;
    float applyLivePreviewToGrayscale(float val) const;

    enum ResizeHandle {
        HandleNone,
        HandleTopLeft,
        HandleTopRight,
        HandleBottomLeft,
        HandleBottomRight,
        HandleLeft,
        HandleRight,
        HandleTop,
        HandleBottom
    };
    ResizeHandle getResizeHandleAt(const QPointF& scenePos) const;
    void updateResizeCursor(ResizeHandle handle);
    double bgeControlPointSize() const;

    QGraphicsScene* m_scene;
    ImageVariant m_currentImage;
    double m_zoomFactor;

    bool m_hasSelection = false;
    bool m_isSelecting = false;
    bool m_isResizing = false;
    QPoint m_selectionStart;
    QRect m_selectionRect;
    ResizeHandle m_activeHandle = HandleNone;

    // Stretching state
    DisplayMode m_displayMode;
    bool m_hasShownDisplayMode = false;
    ChannelMode m_channelMode = RGB_ALL;
    CfaPreviewMode m_cfaPreviewMode = CfaOff;
    std::string m_cfaPatternOverride; // empty = Auto from BAYERPAT (fallback RGGB)
    int m_autoStretchLevel = 0;
    int m_localHistLevel = 0;
    std::array<double, 3> m_blackpoint = {0.0, 0.0, 0.0};
    std::array<double, 3> m_whitepoint = {1.0, 1.0, 1.0};
    std::array<double, 3> m_midpoint = {0.5, 0.5, 0.5};
    bool m_channelsLinked = true;
    std::vector<std::vector<unsigned char>> m_lut;
    ImageVariant m_previewImage;
    std::vector<std::vector<unsigned char>> m_livePreviewLut;
    std::vector<unsigned char> m_livePreviewSatLut;
    std::vector<unsigned char> m_livePreviewLumLut;

    // CLAHE cache
    mutable std::vector<float> m_claheGray;
    mutable std::vector<float> m_claheR;
    mutable std::vector<float> m_claheG;
    mutable std::vector<float> m_claheB;

    // Panning state
    bool m_isPanning;
    QPoint m_lastMousePos;
    bool m_isFrameSelected;
    bool m_fitOnNextResize = false;
    bool m_updatesSuspended = false;
    QImage m_cachedViewportImage;

    bool m_showStars = false;
    bool m_showConstellations = false;
    std::vector<Star> m_stars;

    // BGE control points editing
    bool m_bgeMode = false;
    bool m_showBgeControlPoints = false;
    bool m_bgeControlPointsManuallyToggled = false;
    std::vector<double> m_bgeControlPointWeights;

    // Mask state
    GrayscaleImagePtr m_maskImage;
    bool m_maskEnabled = true;
    bool m_maskInverted = false;
    bool m_maskVisible = true;
    GrayscaleImagePtr m_previewMaskImage;
};

} // namespace blastro
