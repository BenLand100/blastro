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

#include "WorkspaceImageWindow.h"
#include "BatchImageWidget.h"
#include "algorithms/ImageOperations.h"
#include "core/MaskUtils.h"
#include "core/Preferences.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QCloseEvent>

namespace blastro {

WorkspaceImageWindow::WorkspaceImageWindow(const QString& name, const WorkspaceElement& element, QWidget* parent)
    : QWidget(parent),
      m_name(name),
      m_element(element),
      m_imageView(nullptr),
      m_viewportWidget(nullptr),
      m_headerBar(new QWidget(this)),
      m_modeGroup(new QButtonGroup(this)),
      m_normalBtn(new QPushButton("Normal", this)),
      m_stretchBtn(new QPushButton("Manual", this)),
      m_autoBtn(new QPushButton("Auto", this)),
      m_localHistBtn(new QPushButton("Hist", this)),
      m_linkedBtn(new QPushButton(QString::fromUtf8("\xF0\x9F\x94\x97"), this)), // 🔗
      m_expandHistBtn(new QPushButton("▼", this)),
      m_headerHistContainer(new QWidget(this)),
      m_expandedHistBar(new QWidget(this)),
      m_channelGroup(new QButtonGroup(this)),
      m_rChanBtn(new QPushButton("R", this)),
      m_gChanBtn(new QPushButton("G", this)),
      m_bChanBtn(new QPushButton("B", this)),
      m_rgbChanBtn(new QPushButton("RGB", this)),
      m_histogramWidget(new HtWidget(this)) {

    // 1. Create viewport based on element type
    m_histogramWidget->setIsImageWindow(true);
    if (std::holds_alternative<GrayscaleImagePtr>(element) || std::holds_alternative<RGBImagePtr>(element)) {
        ImageView* iv = new ImageView(this);
        if (std::holds_alternative<GrayscaleImagePtr>(element)) {
            auto g = std::get<GrayscaleImagePtr>(element);
            iv->setImage(g);
            if (g && !g->metadata().operationHistory.empty()) {
                m_history = g->metadata().operationHistory.appliedClone();
            }
        } else {
            auto rgb = std::get<RGBImagePtr>(element);
            iv->setImage(rgb);
            if (rgb && !rgb->metadata().operationHistory.empty()) {
                m_history = rgb->metadata().operationHistory.appliedClone();
            }
        }
        m_imageView = iv;
        m_viewportWidget = iv;
    } else if (std::holds_alternative<ImageBatchPtr>(element)) {
        auto batch = std::get<ImageBatchPtr>(element);
        BatchImageWidget* bw = new BatchImageWidget(batch, this);
        m_imageView = bw->imageView();
        m_viewportWidget = bw;
        connect(bw, &BatchImageWidget::frameChanged, this, &WorkspaceImageWindow::onFrameChanged);
    }

    if (m_imageView) {
        connect(m_imageView, &ImageView::selectionChanged, this, &WorkspaceImageWindow::undoRedoStateChanged);
    }

    // 2. Setup layouts
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);

    // Header bar layout
    m_headerBar->setStyleSheet("background-color: #242424; border-bottom: 1px solid #333;");
    QHBoxLayout* headerLayout = new QHBoxLayout(m_headerBar);
    headerLayout->setContentsMargins(10, 4, 10, 4);
    headerLayout->setSpacing(0);

    // Expanded Histogram bar layout
    m_expandedHistBar->setStyleSheet("background-color: #1e1e1e; border-bottom: 1px solid #333;");
    m_expandedHistBar->hide();
    QHBoxLayout* expandedLayout = new QHBoxLayout(m_expandedHistBar);
    expandedLayout->setContentsMargins(10, 4, 10, 4);
    expandedLayout->setSpacing(0);

    // Header Histogram container layout
    QHBoxLayout* containerLayout = new QHBoxLayout(m_headerHistContainer);
    containerLayout->setContentsMargins(0, 0, 0, 0);
    containerLayout->setSpacing(0);
    containerLayout->addWidget(m_histogramWidget);

    // Segmented button styling for dark theme
    QString segmentedStyle = 
        "QPushButton { background-color: #333; color: #aaa; border: 1px solid #555; padding: 4px 12px; font-size: 11px; font-weight: bold; }"
        "QPushButton:hover { background-color: #444; color: #fff; }"
        "QPushButton:checked { background-color: #007acc; color: #fff; border-color: #007acc; }"
        "QPushButton:disabled { background-color: #1a1a1a; color: #555; border-color: #2a2a2a; }"
        "QPushButton:checked:disabled { background-color: #224466; color: #888; border-color: #224466; }"
        "QPushButton#normal { border-top-left-radius: 4px; border-bottom-left-radius: 4px; border-right: none; }"
        "QPushButton#auto { border-radius: 0px; border-right: none; }"
        "QPushButton#stretch { border-radius: 0px; border-right: none; }"
        "QPushButton#localHist { border-top-right-radius: 4px; border-bottom-right-radius: 4px; }"
        "QPushButton#linkedBtn { background-color: transparent; border: none; color: #888; font-size: 14px; padding: 0px 4px; }"
        "QPushButton#linkedBtn:hover { color: #fff; }"
        "QPushButton#linkedBtn:checked { color: #007acc; }";

    m_normalBtn->setObjectName("normal");
    m_normalBtn->setCheckable(true);
    m_normalBtn->setChecked(true);
    m_autoBtn->setObjectName("auto");
    m_autoBtn->setCheckable(true);
    m_stretchBtn->setObjectName("stretch");
    m_stretchBtn->setCheckable(true);
    m_localHistBtn->setObjectName("localHist");
    m_localHistBtn->setCheckable(true);
    
    m_linkedBtn->setObjectName("linkedBtn");
    m_linkedBtn->setCheckable(true);
    m_linkedBtn->setChecked(true);
    m_linkedBtn->setToolTip("Toggle RGB Channel Linking");

    m_normalBtn->setStyleSheet(segmentedStyle);
    m_autoBtn->setStyleSheet(segmentedStyle);
    m_stretchBtn->setStyleSheet(segmentedStyle);
    m_localHistBtn->setStyleSheet(segmentedStyle);
    m_linkedBtn->setStyleSheet(segmentedStyle);

    // Ensure buttons have fixed minimum widths to contain "Auto H" and "Hist H" without shifting layout
    QFontMetrics autoFm(m_autoBtn->font());
    int minW = autoFm.horizontalAdvance("Auto H") + 24;
    m_autoBtn->setMinimumWidth(minW);
    
    QFontMetrics histFm(m_localHistBtn->font());
    int histMinW = histFm.horizontalAdvance("Hist H") + 24;
    m_localHistBtn->setMinimumWidth(histMinW);

    // Order: [Normal] [Auto] [Manual] [Hist]
    m_modeGroup->addButton(m_normalBtn, 0);
    m_modeGroup->addButton(m_autoBtn, 2);
    m_modeGroup->addButton(m_stretchBtn, 1);
    m_modeGroup->addButton(m_localHistBtn, 3);
    m_modeGroup->setExclusive(true);

    headerLayout->addWidget(m_normalBtn);
    headerLayout->addWidget(m_autoBtn);
    headerLayout->addWidget(m_stretchBtn);
    headerLayout->addWidget(m_localHistBtn);
    headerLayout->addWidget(m_linkedBtn);

    // Raw OSC / CFA Preview button & popup menu (for grayscale images & batches)
    m_cfaBtn = new QToolButton(m_headerBar);
    m_cfaBtn->setText("CFA");
    m_cfaBtn->setPopupMode(QToolButton::InstantPopup);
    m_cfaBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_cfaMenu = new QMenu(m_cfaBtn);
    m_cfaMenu->setStyleSheet(
        "QMenu { background-color: #2b2b2b; color: #ddd; border: 1px solid #555; font-size: 11px; }"
        "QMenu::item { padding: 4px 20px 4px 22px; }"
        "QMenu::item:selected { background-color: #007acc; color: #fff; }"
        "QMenu::separator { height: 1px; background: #444; margin: 3px 6px; }"
    );

    QActionGroup* cfaModeGroup = new QActionGroup(m_cfaMenu);
    cfaModeGroup->setExclusive(true);
    m_cfaOffAct = m_cfaMenu->addAction("Grayscale (Off)");
    m_cfaOffAct->setCheckable(true);
    m_cfaOffAct->setChecked(true);
    cfaModeGroup->addAction(m_cfaOffAct);

    m_cfaMosaicAct = m_cfaMenu->addAction("RGB per Pixel (CFA Mosaic)");
    m_cfaMosaicAct->setCheckable(true);
    cfaModeGroup->addAction(m_cfaMosaicAct);

    m_cfaDebayerAct = m_cfaMenu->addAction("On-the-Fly Debayer (Bilinear)");
    m_cfaDebayerAct->setCheckable(true);
    cfaModeGroup->addAction(m_cfaDebayerAct);

    m_cfaMenu->addSeparator();

    QActionGroup* cfaPatGroup = new QActionGroup(m_cfaMenu);
    cfaPatGroup->setExclusive(true);
    m_cfaPatAutoAct = m_cfaMenu->addAction("Pattern: Auto (RGGB)");
    m_cfaPatAutoAct->setCheckable(true);
    m_cfaPatAutoAct->setChecked(true);
    cfaPatGroup->addAction(m_cfaPatAutoAct);

    m_cfaPatRggbAct = m_cfaMenu->addAction("Pattern: RGGB");
    m_cfaPatRggbAct->setCheckable(true);
    cfaPatGroup->addAction(m_cfaPatRggbAct);

    m_cfaPatBggrAct = m_cfaMenu->addAction("Pattern: BGGR");
    m_cfaPatBggrAct->setCheckable(true);
    cfaPatGroup->addAction(m_cfaPatBggrAct);

    m_cfaPatGrbgAct = m_cfaMenu->addAction("Pattern: GRBG");
    m_cfaPatGrbgAct->setCheckable(true);
    cfaPatGroup->addAction(m_cfaPatGrbgAct);

    m_cfaPatGbrgAct = m_cfaMenu->addAction("Pattern: GBRG");
    m_cfaPatGbrgAct->setCheckable(true);
    cfaPatGroup->addAction(m_cfaPatGbrgAct);

    m_cfaBtn->setMenu(m_cfaMenu);
    headerLayout->addSpacing(6);
    headerLayout->addWidget(m_cfaBtn);

    auto applyCfaMode = [this](ImageView::CfaPreviewMode mode) {
        if (!m_imageView) return;
        m_imageView->setCfaPreviewMode(mode);
        if (mode == ImageView::CfaOff && !isNativeRGBElement()) {
            m_rgbChanBtn->setChecked(true);
            m_imageView->setChannelMode(ImageView::RGB_ALL);
            m_linkedBtn->setChecked(true);
        }
        updateCfaControls();
        updateHistogram();
    };
    connect(m_cfaOffAct, &QAction::triggered, this, [applyCfaMode]() { applyCfaMode(ImageView::CfaOff); });
    connect(m_cfaMosaicAct, &QAction::triggered, this, [applyCfaMode]() { applyCfaMode(ImageView::CfaMosaic); });
    connect(m_cfaDebayerAct, &QAction::triggered, this, [applyCfaMode]() { applyCfaMode(ImageView::CfaDebayer); });

    auto applyCfaPattern = [this](const std::string& pat) {
        if (!m_imageView) return;
        m_imageView->setCfaPatternOverride(pat);
        updateCfaControls();
        updateHistogram();
    };
    connect(m_cfaPatAutoAct, &QAction::triggered, this, [applyCfaPattern]() { applyCfaPattern(""); });
    connect(m_cfaPatRggbAct, &QAction::triggered, this, [applyCfaPattern]() { applyCfaPattern("RGGB"); });
    connect(m_cfaPatBggrAct, &QAction::triggered, this, [applyCfaPattern]() { applyCfaPattern("BGGR"); });
    connect(m_cfaPatGrbgAct, &QAction::triggered, this, [applyCfaPattern]() { applyCfaPattern("GRBG"); });
    connect(m_cfaPatGbrgAct, &QAction::triggered, this, [applyCfaPattern]() { applyCfaPattern("GBRG"); });
    
    // Setup Link Button toggle
    connect(m_linkedBtn, &QPushButton::toggled, this, [this](bool checked) {
        if (checked) {
            m_linkedBtn->setText(QString::fromUtf8("\xF0\x9F\x94\x97")); // 🔗
        } else {
            m_linkedBtn->setText(QString::fromUtf8("\xE2\x9B\x93")); // ⛓ (maybe broken chain is better, but this works) or just use text
        }
        if (m_imageView) {
            m_imageView->setChannelsLinked(checked);
            if (m_imageView->displayMode() == ImageView::Autostretch) {
                m_imageView->runAutostretch();
            }
            updateHistogram();
        }
    });

    // Setup Summon/Expand Button
    m_expandHistBtn->setObjectName("expandHist");
    m_expandHistBtn->setStyleSheet(
        "QPushButton { background: transparent; border: none; color: #888; font-weight: bold; font-size: 11px; padding: 4px 6px; }"
        "QPushButton:hover { color: #fff; }"
    );
    connect(m_expandHistBtn, &QPushButton::clicked, this, &WorkspaceImageWindow::onExpandHistClicked);

    // Place the HistogramWidget directly in the container, stretching horizontally.
    m_histogramWidget->setActive(false);
    m_histogramWidget->setVisible(true);
    m_histogramWidget->setContentsMargins(0, 0, 0, 0);
    m_histogramWidget->setFixedHeight(24);
    m_histogramWidget->setDrawCurve(false);
    
    // Add spacing and the collapsible widgets to the header
    headerLayout->addSpacing(15);
    headerLayout->addWidget(m_expandHistBtn);
    headerLayout->addWidget(m_headerHistContainer, 1); // Container gets stretch factor 1
    headerLayout->addSpacing(15);

    // Clickable button for name readout (renaming)
    m_nameBtn = new QPushButton("", m_headerBar);
    m_nameBtn->setStyleSheet(
        "QPushButton { background: transparent; border: none; color: #888; font-weight: bold; font-family: monospace; font-size: 11px; text-align: right; padding: 0px; }"
        "QPushButton:hover { color: #007acc; text-decoration: underline; }"
    );
    headerLayout->addWidget(m_nameBtn);
    connect(m_nameBtn, &QPushButton::clicked, this, &WorkspaceImageWindow::onRenameClicked);

    // Compact mask status badge (hidden unless a mask is attached)
    m_maskBadgeBtn = new QPushButton("", m_headerBar);
    m_maskBadgeBtn->setToolTip("Attached mask (click to toggle overlay visibility)");
    m_maskBadgeBtn->hide();
    headerLayout->addSpacing(6);
    headerLayout->addWidget(m_maskBadgeBtn);
    connect(m_maskBadgeBtn, &QPushButton::clicked, this, [this]() {
        emit maskVisibilityToggleRequested(m_name);
    });

    // Channel selection styling and configuration (shown for RGB images or active CFA preview)
    QString chanStyle = 
        "QPushButton { background-color: #2b2b2b; color: #888; border: 1px solid #444; padding: 2px 6px; font-size: 10px; font-weight: bold; min-width: 20px; }"
        "QPushButton:hover { background-color: #3b3b3b; color: #fff; }"
        "QPushButton:checked { color: #fff; font-weight: bold; }"
        "QPushButton:disabled { background-color: #1c1c1c; color: #555; border-color: #2a2a2a; }"
        "QPushButton#rgbChan { border-top-left-radius: 3px; border-bottom-left-radius: 3px; border-right: none; }"
        "QPushButton#rgbChan:checked { background-color: #555; border-color: #555; }"
        "QPushButton#rgbChan:checked:disabled { background-color: #333; border-color: #333; }"
        "QPushButton#rChan { border-radius: 0px; border-right: none; }"
        "QPushButton#rChan:checked { background-color: #a33; border-color: #a33; }"
        "QPushButton#rChan:checked:disabled { background-color: #533; border-color: #533; }"
        "QPushButton#gChan { border-radius: 0px; border-right: none; }"
        "QPushButton#gChan:checked { background-color: #3a3; border-color: #3a3; }"
        "QPushButton#gChan:checked:disabled { background-color: #353; border-color: #353; }"
        "QPushButton#bChan { border-top-right-radius: 3px; border-bottom-right-radius: 3px; }"
        "QPushButton#bChan:checked { background-color: #33a; border-color: #33a; }"
        "QPushButton#bChan:checked:disabled { background-color: #335; border-color: #335; }";

    m_rgbChanBtn->setObjectName("rgbChan");
    m_rgbChanBtn->setCheckable(true);
    m_rgbChanBtn->setChecked(true);
    m_rChanBtn->setObjectName("rChan");
    m_rChanBtn->setCheckable(true);
    m_gChanBtn->setObjectName("gChan");
    m_gChanBtn->setCheckable(true);
    m_bChanBtn->setObjectName("bChan");
    m_bChanBtn->setCheckable(true);

    m_rgbChanBtn->setStyleSheet(chanStyle);
    m_rChanBtn->setStyleSheet(chanStyle);
    m_gChanBtn->setStyleSheet(chanStyle);
    m_bChanBtn->setStyleSheet(chanStyle);

    m_channelGroup->addButton(m_rgbChanBtn, 0);
    m_channelGroup->addButton(m_rChanBtn, 1);
    m_channelGroup->addButton(m_gChanBtn, 2);
    m_channelGroup->addButton(m_bChanBtn, 3);
    m_channelGroup->setExclusive(true);

    headerLayout->addSpacing(8);
    headerLayout->addWidget(m_rgbChanBtn);
    headerLayout->addWidget(m_rChanBtn);
    headerLayout->addWidget(m_gChanBtn);
    headerLayout->addWidget(m_bChanBtn);

    connect(m_channelGroup, qOverload<int>(&QButtonGroup::idClicked), this, [this](int id) {
        if (!m_imageView) return;
        if (id == 0) {
            m_imageView->setChannelMode(ImageView::RGB_ALL);
        } else if (id == 1) {
            m_imageView->setChannelMode(ImageView::RED_ONLY);
        } else if (id == 2) {
            m_imageView->setChannelMode(ImageView::GREEN_ONLY);
        } else if (id == 3) {
            m_imageView->setChannelMode(ImageView::BLUE_ONLY);
        }
        updateHistogram();
    });

    mainLayout->addWidget(m_headerBar);
    mainLayout->addWidget(m_expandedHistBar);

    // Add viewport
    mainLayout->addWidget(m_viewportWidget, 1);

    // Connect signals
    connect(m_modeGroup, qOverload<int>(&QButtonGroup::idClicked), this, &WorkspaceImageWindow::onModeButtonClicked);
    
    // Bidirectional sync between HistogramWidget and ImageView
    connect(m_histogramWidget, &HtWidget::stretchParamsChanged, this, &WorkspaceImageWindow::onStretchParamsChangedInWidget);
    connect(m_imageView, &ImageView::stretchParamsChanged, this, &WorkspaceImageWindow::onStretchParamsChangedInView);
    connect(m_imageView, &ImageView::cfaPreviewChanged, this, [this](ImageView::CfaPreviewMode, const QString&) {
        updateCfaControls();
    });

    // Apply default raw OSC CFA preview preference if this grayscale image/batch has BAYERPAT metadata
    if (!isNativeRGBElement() && m_imageView && m_imageView->hasBayerMetadata()) {
        const std::string defCfa = Preferences::instance().getDefaultCfaPreviewMode();
        if (defCfa == "mosaic") {
            m_imageView->setCfaPreviewMode(ImageView::CfaMosaic);
        } else if (defCfa == "debayer") {
            m_imageView->setCfaPreviewMode(ImageView::CfaDebayer);
        }
    }

    // Initialize controls and histogram
    updateCfaControls();
    updateHistogram();
    updateNameLabelText();
}

ImageVariant WorkspaceImageWindow::currentImage() const {
    if (auto iv = qobject_cast<ImageView*>(m_viewportWidget)) {
        return iv->currentImage();
    } else if (auto bw = qobject_cast<BatchImageWidget*>(m_viewportWidget)) {
        return bw->currentImage();
    }
    return ImageVariant();
}

ImageVariant WorkspaceImageWindow::originalImage() const {
    return currentImage();
}

void WorkspaceImageWindow::onModeButtonClicked(int id) {
    if (id == 0) { // Normal
        m_imageView->setDisplayMode(ImageView::Normal);
        m_histogramWidget->setActive(false);
        m_autoBtn->setText("Auto");
        m_localHistBtn->setText("Hist");
        updateHistogram();
    } else if (id == 1) { // Stretch (Manual)
        m_imageView->setDisplayMode(ImageView::Stretch);
        m_histogramWidget->setActive(true);
        m_autoBtn->setText("Auto");
        m_localHistBtn->setText("Hist");
        updateHistogram(); // Refresh histogram display
    } else if (id == 2) { // Auto
        m_imageView->setDisplayMode(ImageView::Autostretch, true);
        m_histogramWidget->setActive(true);
        m_localHistBtn->setText("Hist");
        int lvl = m_imageView->autoStretchLevel();
        if (lvl == 0) {
            m_autoBtn->setText("Auto L");
        } else if (lvl == 1) {
            m_autoBtn->setText("Auto M");
        } else {
            m_autoBtn->setText("Auto H");
        }
        updateHistogram();
        m_histogramWidget->snapToBlackToMid();
    } else if (id == 3) { // Hist (Local Hist)
        m_imageView->setDisplayMode(ImageView::LocalHist, true);
        m_histogramWidget->setActive(false);
        m_autoBtn->setText("Auto");
        int lvl = m_imageView->localHistLevel();
        if (lvl == 0) {
            m_localHistBtn->setText("Hist L");
        } else if (lvl == 1) {
            m_localHistBtn->setText("Hist M");
        } else {
            m_localHistBtn->setText("Hist H");
        }
        updateHistogram();
    }
}

void WorkspaceImageWindow::onStretchParamsChangedInWidget(const std::array<double, 6>& b, const std::array<double, 6>& w, const std::array<double, 6>& m) {
    std::array<double, 3> b3, w3, m3;
    if (m_imageView->channelsLinked()) {
        b3.fill(b[0]);
        w3.fill(w[0]);
        m3.fill(m[0]);
    } else {
        b3 = { b[1], b[2], b[3] };
        w3 = { w[1], w[2], w[3] };
        m3 = { m[1], m[2], m[3] };
    }

    m_imageView->blockSignals(true);
    m_imageView->setStretchParams(b3, w3, m3);
    m_imageView->blockSignals(false);

    if (m_modeGroup->checkedId() == 0 || m_modeGroup->checkedId() == 2 || m_modeGroup->checkedId() == 3) {
        m_modeGroup->button(1)->setChecked(true); // Switch checked button to Stretch
        m_imageView->setDisplayMode(ImageView::Stretch); // Ensure image view actually uses it
        m_histogramWidget->setActive(true);
        m_autoBtn->setText("Auto");
        m_localHistBtn->setText("Hist");
    }
}

void WorkspaceImageWindow::onStretchParamsChangedInView(const std::array<double, 3>& b, const std::array<double, 3>& w, const std::array<double, 3>& m) {
    // Synchronize channels linked state and active channel
    bool linked = m_imageView->channelsLinked();
    m_histogramWidget->setChannelsLinked(linked);
    if (linked) {
        m_histogramWidget->setActiveChannel(HistogramBaseWidget::K);
    } else {
        int chanMode = m_channelGroup->checkedId();
        if (chanMode == 1) {
            m_histogramWidget->setActiveChannel(HistogramBaseWidget::R);
        } else if (chanMode == 2) {
            m_histogramWidget->setActiveChannel(HistogramBaseWidget::G);
        } else if (chanMode == 3) {
            m_histogramWidget->setActiveChannel(HistogramBaseWidget::B);
        } else {
            int currentActive = m_histogramWidget->activeChannel();
            if (currentActive < HistogramBaseWidget::R || currentActive > HistogramBaseWidget::B) {
                m_histogramWidget->setActiveChannel(HistogramBaseWidget::R);
            }
        }
    }

    auto make6 = [this](const std::array<double, 3>& val, double defVal) {
        std::array<double, 6> arr;
        if (m_imageView->channelsLinked()) {
            arr = { val[0], defVal, defVal, defVal, defVal, defVal };
        } else {
            arr = { defVal, val[0], val[1], val[2], defVal, defVal };
        }
        return arr;
    };

    m_histogramWidget->blockSignals(true);
    m_histogramWidget->setStretchParams(
        make6(b, 0.0),
        make6(w, 1.0),
        make6(m, 0.5)
    );
    m_histogramWidget->blockSignals(false);

    if (m_imageView->displayMode() == ImageView::Autostretch) {
        m_autoBtn->setChecked(true);
        m_histogramWidget->setActive(true);
        m_localHistBtn->setText("Hist");
        int lvl = m_imageView->autoStretchLevel();
        if (lvl == 0) {
            m_autoBtn->setText("Auto L");
        } else if (lvl == 1) {
            m_autoBtn->setText("Auto M");
        } else {
            m_autoBtn->setText("Auto H");
        }
        m_histogramWidget->snapToBlackToMid(); // Ensure zoom matches new autostretch level params
    } else if (m_imageView->displayMode() == ImageView::Stretch) {
        m_stretchBtn->setChecked(true);
        m_histogramWidget->setActive(true);
        m_autoBtn->setText("Auto");
        m_localHistBtn->setText("Hist");
    } else if (m_imageView->displayMode() == ImageView::LocalHist) {
        m_localHistBtn->setChecked(true);
        m_histogramWidget->setActive(false);
        m_autoBtn->setText("Auto");
        int lvl = m_imageView->localHistLevel();
        if (lvl == 0) {
            m_localHistBtn->setText("Hist L");
        } else if (lvl == 1) {
            m_localHistBtn->setText("Hist M");
        } else {
            m_localHistBtn->setText("Hist H");
        }
    } else {
        m_normalBtn->setChecked(true);
        m_histogramWidget->setActive(false);
        m_autoBtn->setText("Auto");
        m_localHistBtn->setText("Hist");
    }
}

void WorkspaceImageWindow::onFrameChanged(int index) {
    m_currentFrame = index;
    updateCfaControls();
    updateHistogram();
    emit frameChanged(index);
}

bool WorkspaceImageWindow::isNativeRGBElement() const {
    if (std::holds_alternative<RGBImagePtr>(m_element)) {
        return true;
    }
    if (std::holds_alternative<ImageBatchPtr>(m_element)) {
        auto batch = std::get<ImageBatchPtr>(m_element);
        if (batch && batch->count() > 0) {
            try {
                ImageVariant cur = currentImage();
                if (std::holds_alternative<RGBImagePtr>(cur)) return true;
                if (std::holds_alternative<GrayscaleImagePtr>(cur)) return false;
                return std::holds_alternative<RGBImagePtr>(batch->getImage(0));
            } catch (const std::exception&) {
                return false;
            }
        }
    }
    return false;
}

void WorkspaceImageWindow::updateCfaControls() {
    const bool nativeRGB = isNativeRGBElement();
    const bool cfaActive = (!nativeRGB && m_imageView && m_imageView->isCfaPreviewActive());
    const bool showRgbControls = nativeRGB || cfaActive;

    m_linkedBtn->setVisible(showRgbControls);
    m_rgbChanBtn->setVisible(showRgbControls);
    m_rChanBtn->setVisible(showRgbControls);
    m_gChanBtn->setVisible(showRgbControls);
    m_bChanBtn->setVisible(showRgbControls);

    if (!m_cfaBtn) return;
    m_cfaBtn->setVisible(!nativeRGB);
    if (nativeRGB || !m_imageView) return;

    const ImageView::CfaPreviewMode mode = m_imageView->cfaPreviewMode();
    const std::string patOverride = m_imageView->cfaPatternOverride();
    const std::string resolvedPat = m_imageView->resolvedCfaPattern();
    const bool hasMeta = m_imageView->hasBayerMetadata();

    // Update menu checkmarks & Auto label
    if (m_cfaOffAct)     m_cfaOffAct->setChecked(mode == ImageView::CfaOff);
    if (m_cfaMosaicAct)  m_cfaMosaicAct->setChecked(mode == ImageView::CfaMosaic);
    if (m_cfaDebayerAct) m_cfaDebayerAct->setChecked(mode == ImageView::CfaDebayer);

    if (m_cfaPatAutoAct) {
        QString autoLabel = hasMeta
            ? QString("Pattern: Auto (%1)").arg(QString::fromStdString(resolvedPat))
            : QString("Pattern: Auto (RGGB default)");
        if (!patOverride.empty() && hasMeta) {
            // Re-query metadata pattern for Auto label display
            ImageVariant cur = m_imageView->currentImage();
            if (std::holds_alternative<GrayscaleImagePtr>(cur)) {
                auto g = std::get<GrayscaleImagePtr>(cur);
                if (g) {
                    auto it = g->metadata().fitsKeywords.find("BAYERPAT");
                    if (it != g->metadata().fitsKeywords.end()) {
                        autoLabel = QString("Pattern: Auto (%1)").arg(QString::fromStdString(it->second).trimmed().remove('\''));
                    }
                }
            }
        }
        m_cfaPatAutoAct->setText(autoLabel);
        m_cfaPatAutoAct->setChecked(patOverride.empty());
    }
    if (m_cfaPatRggbAct) m_cfaPatRggbAct->setChecked(patOverride == "RGGB");
    if (m_cfaPatBggrAct) m_cfaPatBggrAct->setChecked(patOverride == "BGGR");
    if (m_cfaPatGrbgAct) m_cfaPatGrbgAct->setChecked(patOverride == "GRBG");
    if (m_cfaPatGbrgAct) m_cfaPatGbrgAct->setChecked(patOverride == "GBRG");

    // Update button label, tooltip, and active styling
    QString patSrc = patOverride.empty() ? (hasMeta ? "Auto" : "Default") : "Manual";
    if (mode == ImageView::CfaMosaic) {
        m_cfaBtn->setText("CFA: Pixel");
        m_cfaBtn->setToolTip(QString("Raw OSC Preview: RGB per Pixel (%1, %2)")
                                 .arg(QString::fromStdString(resolvedPat), patSrc));
        m_cfaBtn->setStyleSheet(
            "QToolButton { background-color: #007acc; color: #fff; border: 1px solid #007acc; border-radius: 3px; padding: 3px 8px; font-size: 10px; font-weight: bold; }"
            "QToolButton:hover { background-color: #008be5; }"
            "QToolButton::menu-indicator { image: none; }");
    } else if (mode == ImageView::CfaDebayer) {
        m_cfaBtn->setText("CFA: Debayer");
        m_cfaBtn->setToolTip(QString("Raw OSC Preview: On-the-Fly Bilinear Debayer (%1, %2)")
                                 .arg(QString::fromStdString(resolvedPat), patSrc));
        m_cfaBtn->setStyleSheet(
            "QToolButton { background-color: #007acc; color: #fff; border: 1px solid #007acc; border-radius: 3px; padding: 3px 8px; font-size: 10px; font-weight: bold; }"
            "QToolButton:hover { background-color: #008be5; }"
            "QToolButton::menu-indicator { image: none; }");
    } else {
        m_cfaBtn->setText(hasMeta ? QString("CFA (%1)").arg(QString::fromStdString(resolvedPat)) : "CFA");
        m_cfaBtn->setToolTip(hasMeta
            ? QString("Raw OSC Preview: Off (detected BAYERPAT=%1). Click to preview as RGB per pixel or on-the-fly debayer.").arg(QString::fromStdString(resolvedPat))
            : "Raw OSC Preview: Off. Click to preview raw Bayer data as RGB per pixel or on-the-fly debayer.");
        m_cfaBtn->setStyleSheet(
            "QToolButton { background-color: #2b2b2b; color: #aaa; border: 1px solid #555; border-radius: 3px; padding: 3px 8px; font-size: 10px; font-weight: bold; }"
            "QToolButton:hover { background-color: #3b3b3b; color: #fff; }"
            "QToolButton::menu-indicator { image: none; }");
    }
}

void WorkspaceImageWindow::updateHistogram() {
    if (m_imageView && m_imageView->isUpdatesSuspended()) {
        return;
    }

    // Sync channels linked state and active channel
    bool linked = m_imageView->channelsLinked();
    m_histogramWidget->setChannelsLinked(linked);
    if (linked) {
        m_histogramWidget->setActiveChannel(HistogramBaseWidget::K);
    } else {
        int chanMode = m_channelGroup->checkedId();
        if (chanMode == 1) {
            m_histogramWidget->setActiveChannel(HistogramBaseWidget::R);
        } else if (chanMode == 2) {
            m_histogramWidget->setActiveChannel(HistogramBaseWidget::G);
        } else if (chanMode == 3) {
            m_histogramWidget->setActiveChannel(HistogramBaseWidget::B);
        } else {
            m_histogramWidget->setActiveChannel(HistogramBaseWidget::K);
        }
    }

    // Query histogram with 16-bit (65536 bins) resolution for high-detail zooming
    m_histogramWidget->setHistograms(m_imageView->getHistogram(65536));
    
    auto make6 = [this](const std::array<double, 3>& val, double defVal) {
        std::array<double, 6> arr;
        if (m_imageView->channelsLinked()) {
            arr = { val[0], defVal, defVal, defVal, defVal, defVal };
        } else {
            arr = { defVal, val[0], val[1], val[2], defVal, defVal };
        }
        return arr;
    };

    m_histogramWidget->setStretchParams(
        make6(m_imageView->blackpoints(), 0.0),
        make6(m_imageView->whitepoints(), 1.0),
        make6(m_imageView->midpoints(), 0.5)
    );
}

void WorkspaceImageWindow::onExpandHistClicked() {
    m_histExpanded = !m_histExpanded;
    QHBoxLayout* headerLayout = qobject_cast<QHBoxLayout*>(m_headerBar->layout());
    if (m_histExpanded) {
        // Move summon button and histogram to expanded bar
        if (headerLayout) {
            headerLayout->removeWidget(m_expandHistBtn);
            headerLayout->setStretchFactor(m_nameBtn, 1);
            headerLayout->setStretchFactor(m_headerHistContainer, 0);
        }
        m_headerHistContainer->layout()->removeWidget(m_histogramWidget);
        m_headerHistContainer->hide();
        
        static_cast<QHBoxLayout*>(m_expandedHistBar->layout())->addWidget(m_expandHistBtn);
        static_cast<QHBoxLayout*>(m_expandedHistBar->layout())->addWidget(m_histogramWidget, 1);
        m_expandedHistBar->show();
        
        m_histogramWidget->setFixedHeight(40);
        m_expandHistBtn->setText("▲");
        
        if (m_nameBtn) {
            m_nameBtn->setMaximumWidth(width() - 250);
        }
    } else {
        // Move back to header
        m_expandedHistBar->layout()->removeWidget(m_expandHistBtn);
        m_expandedHistBar->layout()->removeWidget(m_histogramWidget);
        m_expandedHistBar->hide();
        
        if (headerLayout) {
            int idx = headerLayout->indexOf(m_headerHistContainer);
            if (idx >= 0) {
                headerLayout->insertWidget(idx, m_expandHistBtn);
            } else {
                headerLayout->addWidget(m_expandHistBtn);
            }
            headerLayout->setStretchFactor(m_nameBtn, 0);
            headerLayout->setStretchFactor(m_headerHistContainer, 1);
        }
        
        static_cast<QHBoxLayout*>(m_headerHistContainer->layout())->addWidget(m_histogramWidget);
        m_headerHistContainer->show();
        
        m_histogramWidget->setFixedHeight(24);
        m_expandHistBtn->setText("▼");
        
        if (m_nameBtn) {
            m_nameBtn->setMaximumWidth(width() / 3.0);
        }
    }
    updateNameLabelText();
}

void WorkspaceImageWindow::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (m_nameBtn) {
        if (m_histExpanded) {
            m_nameBtn->setMaximumWidth(width() - 250);
        } else {
            m_nameBtn->setMaximumWidth(width() / 3.0);
        }
        updateNameLabelText();
    }
}

void WorkspaceImageWindow::updateNameLabelText() {
    if (!m_nameBtn) return;
    int maxAllowedWidth = m_histExpanded ? (width() - 250) : (width() / 3.0);
    maxAllowedWidth = std::max(20, maxAllowedWidth - 10);
    
    QFontMetrics fm(m_nameBtn->font());
    QString displayName = m_name;
    if (hasPreviewActive()) {
        displayName += " (Preview)";
    }
    QString elided = fm.elidedText(displayName, Qt::ElideMiddle, maxAllowedWidth);
    m_nameBtn->setText(elided);
    m_nameBtn->setToolTip(displayName);
    setWindowTitle(displayName);
    if (parentWidget()) {
        parentWidget()->setWindowTitle(displayName);
    }
}

void WorkspaceImageWindow::onRenameClicked() {
    bool ok;
    QString newName = QInputDialog::getText(this, "Rename Workspace Item",
                                          "Enter new unique name:",
                                          QLineEdit::Normal, m_name, &ok);
    if (ok && !newName.trimmed().isEmpty() && newName.trimmed() != m_name) {
        emit renameRequested(m_name, newName.trimmed());
    }
}

void WorkspaceImageWindow::updateName(const QString& newName) {
    m_name = newName;
    updateNameLabelText();
}

void WorkspaceImageWindow::notifyImageUpdated() {
    if (std::holds_alternative<ImageBatchPtr>(m_element)) {
        auto* bw = qobject_cast<BatchImageWidget*>(m_viewportWidget);
        if (bw) {
            bw->notifyBatchUpdated();
        }
    }
    if (m_imageView) {
        if (m_imageView->displayMode() == ImageView::Autostretch) {
            m_imageView->runAutostretch();
        } else {
            m_imageView->setDisplayMode(m_imageView->displayMode());
        }
    }
    updateHistogram();
    emit imageUpdated();
}

void WorkspaceImageWindow::setUpdatesSuspended(bool suspended) {
    if (m_imageView) {
        m_imageView->setUpdatesSuspended(suspended);
    }
}

void WorkspaceImageWindow::setPreviewImage(const ImageVariant& previewImage, bool applyMask) {
    if (m_imageView) {
        ImageVariant displayPreview = previewImage;
        if (applyMask && m_imageView->hasMaskOverlay() && m_imageView->isMaskEnabled()) {
            auto maskImg = m_imageView->maskOverlayImage();
            ImageVariant orig = originalImage();
            if (maskImg && orig.index() == displayPreview.index() && MaskUtils::dimensionsMatch(orig, maskImg)) {
                displayPreview = ImageOperations::cloneImageVariant(displayPreview);
                MaskUtils::blendImageWithMask(orig, displayPreview, maskImg, m_imageView->isMaskInverted());
            }
        }
        m_imageView->setPreviewImage(displayPreview);
    }
    updateNameLabelText();
}

void WorkspaceImageWindow::setLivePreview(const std::vector<std::vector<unsigned char>>& liveLut,
                                          const std::vector<unsigned char>& liveSatLut,
                                          const std::vector<unsigned char>& liveLumLut) {
    if (m_imageView) {
        m_imageView->setLivePreview(liveLut, liveSatLut, liveLumLut);
    }
    updateNameLabelText();
}

void WorkspaceImageWindow::setPreviewMaskOverlay(GrayscaleImagePtr mask) {
    if (m_imageView) {
        m_imageView->setPreviewMaskOverlay(std::move(mask));
    }
    updateNameLabelText();
}

void WorkspaceImageWindow::restoreOriginalImage() {
    if (m_imageView) {
        m_imageView->clearPreviewImage();
        m_imageView->clearLivePreview();
        m_imageView->clearPreviewMaskOverlay();
    }
    updateNameLabelText();
}

void WorkspaceImageWindow::setMaskState(const QString& maskName, GrayscaleImagePtr mask,
                                        bool enabled, bool inverted, bool visible) {
    if (m_imageView) {
        m_imageView->setMaskOverlay(std::move(mask), enabled, inverted, visible);
    }
    if (m_maskBadgeBtn) {
        QString label = QString("Mask: %1").arg(maskName);
        if (inverted) label += " (Inv)";
        if (!enabled) label += " [Off]";
        else if (!visible) label += " [Hidden]";
        m_maskBadgeBtn->setText(label);

        if (!enabled) {
            m_maskBadgeBtn->setStyleSheet(
                "QPushButton { background-color: #2f2f2f; color: #888; border: 1px solid #555; border-radius: 3px; padding: 2px 6px; font-size: 10px; font-weight: bold; }"
                "QPushButton:hover { color: #ccc; border-color: #777; }");
        } else if (visible) {
            m_maskBadgeBtn->setStyleSheet(
                "QPushButton { background-color: #6b2222; color: #ffd4d4; border: 1px solid #a83a3a; border-radius: 3px; padding: 2px 6px; font-size: 10px; font-weight: bold; }"
                "QPushButton:hover { background-color: #822b2b; color: #fff; }");
        } else {
            m_maskBadgeBtn->setStyleSheet(
                "QPushButton { background-color: #4d3318; color: #f5d3a6; border: 1px solid #8a5c28; border-radius: 3px; padding: 2px 6px; font-size: 10px; font-weight: bold; }"
                "QPushButton:hover { background-color: #63421f; color: #fff; }");
        }
        m_maskBadgeBtn->show();
    }
}

void WorkspaceImageWindow::clearMaskState() {
    if (m_imageView) {
        m_imageView->clearMaskOverlay();
    }
    if (m_maskBadgeBtn) {
        m_maskBadgeBtn->hide();
        m_maskBadgeBtn->setText("");
    }
}

void WorkspaceImageWindow::commitPreviewImage(const ImageVariant& finalImage) {
    if (hasPreviewActive()) {
        // Save undo state using the unstretched original image before mutating it!
        saveUndoState(OperationRecord::makeUnknown("Commit Preview"));

        // Mutate the original image in-place
        ImageVariant origImg = currentImage();
        if (std::holds_alternative<GrayscaleImagePtr>(origImg) &&
            std::holds_alternative<GrayscaleImagePtr>(finalImage)) {
            auto dst = std::get<GrayscaleImagePtr>(origImg)->buffer();
            auto src = std::get<GrayscaleImagePtr>(finalImage)->buffer();
            if (dst->width() == src->width() && dst->height() == src->height()) {
                std::copy(src->data(), src->data() + src->width() * src->height(), dst->data());
            }
        } else if (std::holds_alternative<RGBImagePtr>(origImg) &&
                   std::holds_alternative<RGBImagePtr>(finalImage)) {
            auto dst = std::get<RGBImagePtr>(origImg);
            auto src = std::get<RGBImagePtr>(finalImage);
            if (dst->width() == src->width() && dst->height() == src->height()) {
                std::copy(src->r()->buffer()->data(), src->r()->buffer()->data() + src->width() * src->height(), dst->r()->buffer()->data());
                std::copy(src->g()->buffer()->data(), src->g()->buffer()->data() + src->width() * src->height(), dst->g()->buffer()->data());
                std::copy(src->b()->buffer()->data(), src->b()->buffer()->data() + src->width() * src->height(), dst->b()->buffer()->data());
            }
        }
        
        if (m_imageView) {
            m_imageView->clearPreviewImage();
            m_imageView->clearLivePreview();
        }
        notifyImageUpdated();
        updateNameLabelText();
    }
}

void WorkspaceImageWindow::setElement(const WorkspaceElement& element, bool preserveZoom) {
    m_element = element;
    syncHistoryToElementMetadata();
    if (auto iv = qobject_cast<ImageView*>(m_viewportWidget)) {
        if (std::holds_alternative<GrayscaleImagePtr>(element)) {
            iv->setImage(std::get<GrayscaleImagePtr>(element), false, preserveZoom);
        } else if (std::holds_alternative<RGBImagePtr>(element)) {
            iv->setImage(std::get<RGBImagePtr>(element), false, preserveZoom);
        }
        updateCfaControls();
        notifyImageUpdated();
    } else if (auto bw = qobject_cast<BatchImageWidget*>(m_viewportWidget)) {
        if (std::holds_alternative<ImageBatchPtr>(element)) {
            bw->setBatch(std::get<ImageBatchPtr>(element), preserveZoom);
        }
        if (m_imageView) {
            if (m_imageView->displayMode() == ImageView::Autostretch) {
                m_imageView->runAutostretch();
            } else {
                m_imageView->setDisplayMode(m_imageView->displayMode());
            }
        }
        updateCfaControls();
        updateHistogram();
        emit imageUpdated();
    } else {
        updateCfaControls();
        notifyImageUpdated();
    }
}

void WorkspaceImageWindow::syncHistoryToElementMetadata() {
    if (std::holds_alternative<GrayscaleImagePtr>(m_element)) {
        if (auto g = std::get<GrayscaleImagePtr>(m_element)) {
            g->metadata().operationHistory = m_history.appliedClone();
        }
    } else if (std::holds_alternative<RGBImagePtr>(m_element)) {
        if (auto rgb = std::get<RGBImagePtr>(m_element)) {
            rgb->metadata().operationHistory = m_history.appliedClone();
        }
    }
}

void WorkspaceImageWindow::saveUndoState(const OperationRecord& record) {
    if (std::holds_alternative<ImageBatchPtr>(m_element)) {
        m_history.push(record);
        emit undoRedoStateChanged();
        return;
    }
    UndoState state;
    state.image = ImageOperations::cloneImageVariant(currentImage());
    m_undoStack.push_back(state);
    while (m_undoStack.size() > m_maxUndoDepth) {
        m_undoStack.erase(m_undoStack.begin());
    }
    m_redoStack.clear();
    m_history.push(record);
    syncHistoryToElementMetadata();
    emit undoRedoStateChanged();
}

void WorkspaceImageWindow::rollbackUndoState(bool restoreImage) {
    if (std::holds_alternative<ImageBatchPtr>(m_element)) {
        m_history.rollbackLast();
        emit undoRedoStateChanged();
        return;
    }
    if (m_undoStack.empty()) return;
    UndoState lastState = m_undoStack.back();
    m_undoStack.pop_back();
    m_history.rollbackLast();
    if (restoreImage) {
        WorkspaceElement elem;
        if (std::holds_alternative<GrayscaleImagePtr>(lastState.image)) {
            elem = std::get<GrayscaleImagePtr>(lastState.image);
        } else if (std::holds_alternative<RGBImagePtr>(lastState.image)) {
            elem = std::get<RGBImagePtr>(lastState.image);
        }
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            setElement(elem, true);
        }
    } else {
        syncHistoryToElementMetadata();
    }
    emit undoRedoStateChanged();
}

void WorkspaceImageWindow::clearUndoRedo() {
    m_undoStack.clear();
    m_redoStack.clear();
    m_history.clear();
    syncHistoryToElementMetadata();
    emit undoRedoStateChanged();
}

void WorkspaceImageWindow::setOperationHistory(const OperationHistory& history) {
    m_history = history.appliedClone();
    syncHistoryToElementMetadata();
    emit undoRedoStateChanged();
}

void WorkspaceImageWindow::appendHistoryRecord(const OperationRecord& record) {
    m_history.push(record);
    syncHistoryToElementMetadata();
    emit undoRedoStateChanged();
}

size_t WorkspaceImageWindow::snapshotFloorCursor() const {
    size_t cur = m_history.cursor();
    size_t depth = m_undoStack.size();
    return (cur > depth) ? (cur - depth) : 0;
}

bool WorkspaceImageWindow::jumpToHistoryCursor(size_t targetCursor) {
    if (targetCursor == m_history.cursor()) return true;
    size_t floor = snapshotFloorCursor();
    size_t ceiling = m_history.cursor() + m_redoStack.size();
    if (targetCursor < floor || targetCursor > ceiling) return false;

    while (m_history.cursor() > targetCursor && canUndo()) {
        undo();
    }
    while (m_history.cursor() < targetCursor && canRedo()) {
        redo();
    }
    return m_history.cursor() == targetCursor;
}

QString WorkspaceImageWindow::undoActionLabel() const {
    if (!canUndo()) return "&Undo";
    if (const auto* rec = m_history.lastApplied()) {
        return QString("&Undo %1").arg(QString::fromStdString(rec->label));
    }
    return "&Undo";
}

QString WorkspaceImageWindow::redoActionLabel() const {
    if (!canRedo()) return "&Redo";
    if (const auto* rec = m_history.nextRedo()) {
        return QString("&Redo %1").arg(QString::fromStdString(rec->label));
    }
    return "&Redo";
}

void WorkspaceImageWindow::undo() {
    if (m_undoStack.empty()) return;

    UndoState redoState;
    redoState.image = ImageOperations::cloneImageVariant(currentImage());
    m_redoStack.push_back(redoState);
    while (m_redoStack.size() > m_maxUndoDepth) {
        m_redoStack.erase(m_redoStack.begin());
    }

    UndoState undoState = m_undoStack.back();
    m_undoStack.pop_back();
    m_history.stepUndo();

    WorkspaceElement elem;
    if (std::holds_alternative<GrayscaleImagePtr>(undoState.image)) {
        elem = std::get<GrayscaleImagePtr>(undoState.image);
    } else {
        elem = std::get<RGBImagePtr>(undoState.image);
    }

    setElement(elem, true);
    emit undoRedoStateChanged();
}

void WorkspaceImageWindow::redo() {
    if (m_redoStack.empty()) return;

    UndoState undoState;
    undoState.image = ImageOperations::cloneImageVariant(currentImage());
    m_undoStack.push_back(undoState);
    while (m_undoStack.size() > m_maxUndoDepth) {
        m_undoStack.erase(m_undoStack.begin());
    }

    UndoState redoState = m_redoStack.back();
    m_redoStack.pop_back();
    m_history.stepRedo();

    WorkspaceElement elem;
    if (std::holds_alternative<GrayscaleImagePtr>(redoState.image)) {
        elem = std::get<GrayscaleImagePtr>(redoState.image);
    } else {
        elem = std::get<RGBImagePtr>(redoState.image);
    }

    setElement(elem, true);
    emit undoRedoStateChanged();
}

QJsonObject WorkspaceImageWindow::serializeWindowState() const {
    QJsonObject obj;
    obj["hist_expanded"] = m_histExpanded;
    obj["current_frame"] = m_currentFrame;
    if (m_imageView) {
        obj["view"] = m_imageView->serializeViewState();
    }
    if (!m_history.appliedEntries().empty()) {
        obj["operation_history"] = m_history.toJson(/*appliedOnly=*/true);
    }
    return obj;
}

void WorkspaceImageWindow::restoreWindowState(const QJsonObject& obj) {
    // Restore histogram expansion
    if (obj.contains("hist_expanded")) {
        bool expand = obj["hist_expanded"].toBool();
        if (expand != m_histExpanded) {
            onExpandHistClicked(); // toggles the state
        }
    }
    // Restore frame index for batches
    if (obj.contains("current_frame") && obj["current_frame"].toInt() != m_currentFrame) {
        onFrameChanged(obj["current_frame"].toInt());
    }
    // Restore view state
    if (m_imageView && obj.contains("view")) {
        m_imageView->restoreViewState(obj["view"].toObject());
        m_linkedBtn->setChecked(m_imageView->channelsLinked());
        int chanId = static_cast<int>(m_imageView->channelMode());
        if (auto* btn = m_channelGroup->button(chanId)) {
            btn->setChecked(true);
        }
        updateCfaControls();
        onStretchParamsChangedInView(m_imageView->blackpoints(), m_imageView->whitepoints(), m_imageView->midpoints());
        updateHistogram();
    }
    // Restore operation history (if present and not already loaded from FITS)
    if (obj.contains("operation_history") && obj["operation_history"].isObject()) {
        setOperationHistory(OperationHistory::fromJson(obj["operation_history"].toObject()));
    }
}

void WorkspaceImageWindow::closeEvent(QCloseEvent* event) {
    emit closeRequested(m_name);
    QWidget::closeEvent(event);
}

} // namespace blastro
