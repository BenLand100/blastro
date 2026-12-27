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


#include "ui/PreprocessingWizardDialog.h"
#include "ui/MainWindow.h"
#include "ui/WorkspaceImageWindow.h"
#include "ui/BatchImageWidget.h"
#include "algorithms/PreprocessingPipeline.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include "core/TempDirectory.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QMdiSubWindow>
#include <QMainWindow>
#include <QMdiArea>
#include <QHeaderView>
#include <QLabel>
#include <QDirIterator>
#include <QFileInfo>
#include <QListView>
#include <QTreeView>
#include <QSplitter>
#include <QKeyEvent>
#include <QEvent>
#include <QCloseEvent>
#include <QResizeEvent>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <algorithm>
#include <cmath>

namespace blastro {

QWidget* PreprocessingWizardDialog::createControlTab() {
    QWidget* controlTab = new QWidget(this);
    QVBoxLayout* controlTabOuterLayout = new QVBoxLayout(controlTab);
    controlTabOuterLayout->setContentsMargins(0, 0, 0, 0);
    controlTabOuterLayout->setSpacing(0);

    // Pinned top header bar (Control tab only): PresetBar on left, Expand/Collapse on right
    QWidget* controlHeader = new QWidget(controlTab);
    controlHeader->setStyleSheet("QWidget#ppwControlHeader { border-bottom: 1px solid #3a3a3a; }");
    controlHeader->setObjectName("ppwControlHeader");
    m_controlHeaderLayout = new QHBoxLayout(controlHeader);
    m_controlHeaderLayout->setContentsMargins(12, 6, 12, 6);
    m_controlHeaderLayout->setSpacing(8);

    m_controlHeaderLayout->addStretch(1);

    QPushButton* expandAllBtn = new QPushButton("Expand All", controlHeader);
    expandAllBtn->setStyleSheet("QPushButton { padding: 3px 10px; font-size: 11px; }");
    connect(expandAllBtn, &QPushButton::clicked, this, [this]() {
        for (QPushButton* hdr : m_controlSectionHeaders) {
            if (hdr && !hdr->isChecked()) hdr->setChecked(true);
        }
    });
    m_controlHeaderLayout->addWidget(expandAllBtn);

    QPushButton* collapseAllBtn = new QPushButton("Collapse All", controlHeader);
    collapseAllBtn->setStyleSheet("QPushButton { padding: 3px 10px; font-size: 11px; }");
    connect(collapseAllBtn, &QPushButton::clicked, this, [this]() {
        for (QPushButton* hdr : m_controlSectionHeaders) {
            if (hdr && hdr->isChecked()) hdr->setChecked(false);
        }
    });
    m_controlHeaderLayout->addWidget(collapseAllBtn);

    controlTabOuterLayout->addWidget(controlHeader);

    QScrollArea* controlScroll = new QScrollArea(controlTab);
    controlScroll->setWidgetResizable(true);
    controlScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    controlScroll->setFrameShape(QFrame::NoFrame);

    QWidget* controlScrollContent = new QWidget();
    QVBoxLayout* controlLayout = new QVBoxLayout(controlScrollContent);
    controlLayout->setContentsMargins(12, 10, 12, 10);
    controlLayout->setSpacing(6);

    m_controlSectionHeaders.clear();

    // Helper lambda to build a collapsible section
    // Returns {headerBtn, contentWidget, contentLayout}
    auto makeSectionHeader = [&](const QString& title, bool expanded) -> std::tuple<QPushButton*, QWidget*, QFormLayout*> {
        QPushButton* hdr = new QPushButton(
            (expanded ? "▼  " : "▶  ") + title, controlScrollContent);
        hdr->setCheckable(true);
        hdr->setChecked(expanded);
        hdr->setStyleSheet("QPushButton { text-align: left; }");
        hdr->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_controlSectionHeaders.push_back(hdr);

        QWidget* body = new QWidget(controlScrollContent);
        body->setVisible(expanded);
        QFormLayout* form = new QFormLayout(body);
        form->setContentsMargins(14, 10, 14, 10);
        form->setSpacing(9);
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);

        QObject::connect(hdr, &QPushButton::toggled, body, [hdr, body](bool checked) {
            body->setVisible(checked);
            hdr->setText((checked ? "▼  " : "▶  ") + hdr->text().mid(3));
        });

        return {hdr, body, form};
    };

    // Helper lambda to build a stacking sub-form (method + rejection + sigma)
    // Returns the combo pointers via out-params
    auto addStackingRows = [&](QFormLayout* form,
                               QComboBox* methodCombo,
                               QComboBox* rejCombo,
                               QDoubleSpinBox* sigLowSpin,
                               QDoubleSpinBox* sigHighSpin,
                               const QString& defaultMethod,
                               const QString& defaultRej,
                               double sigLow, double sigHigh)
    {
        methodCombo->addItem("Average (Mean)", "average");
        methodCombo->addItem("Median", "median");
        if (defaultMethod == "average") methodCombo->setCurrentIndex(0);
        else if (defaultMethod == "median") methodCombo->setCurrentIndex(1);
        form->addRow("Stacking Method:", methodCombo);

        rejCombo->addItem("Sigma Clipping", "sigmaclip");
        rejCombo->addItem("Winsorized Sigma Clipping", "winsorized");
        rejCombo->addItem("No Rejection", "none");
        if (defaultRej == "sigmaclip") rejCombo->setCurrentIndex(0);
        else if (defaultRej == "winsorized") rejCombo->setCurrentIndex(1);
        else rejCombo->setCurrentIndex(2);
        form->addRow("Rejection:", rejCombo);

        sigLowSpin->setRange(0.5, 10.0);
        sigLowSpin->setSingleStep(0.5);
        sigLowSpin->setValue(sigLow);
        sigLowSpin->setDecimals(1);

        sigHighSpin->setRange(0.5, 10.0);
        sigHighSpin->setSingleStep(0.5);
        sigHighSpin->setValue(sigHigh);
        sigHighSpin->setDecimals(1);

        QWidget* sigRow = new QWidget();
        QHBoxLayout* sigLayout = new QHBoxLayout(sigRow);
        sigLayout->setContentsMargins(0, 0, 0, 0);
        sigLayout->setSpacing(6);
        sigLayout->addWidget(sigLowSpin);
        sigLayout->addWidget(new QLabel("  /  "));
        sigLayout->addWidget(sigHighSpin);
        sigLayout->addStretch(1);
        form->addRow("σ Low / High:", sigRow);

        // Toggle sigma row enabled state based on rejection
        auto updateSigmaEnabled = [sigLowSpin, sigHighSpin, rejCombo]() {
            bool enabled = (rejCombo->currentData().toString() != "none");
            sigLowSpin->setEnabled(enabled);
            sigHighSpin->setEnabled(enabled);
        };
        updateSigmaEnabled();
        QObject::connect(rejCombo, qOverload<int>(&QComboBox::currentIndexChanged), [updateSigmaEnabled](int) {
            updateSigmaEnabled();
        });
    };

    // ── Section 1: Output Settings (expanded by default) ──────────────────────
    {
        auto [hdr, body, form] = makeSectionHeader("Output Settings", true);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        form->addRow("Output Prefix:", m_outPrefixEdit);

        m_processDirLabel->setStyleSheet("color: #aaa; font-size: 10px;");
        m_processDirLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        updateProcessDirLabel();
        QHBoxLayout* procDirRow = new QHBoxLayout();
        procDirRow->setContentsMargins(0, 0, 0, 0);
        procDirRow->addWidget(m_processDirLabel, 1);
        m_clearCacheBtn->setToolTip("Delete cached stage intermediates inside the Process / Cache Directory.");
        connect(m_clearCacheBtn, &QPushButton::clicked, this, [this]() {
            QString resolved = QString::fromStdString(Preferences::instance().resolveProcessDir());
            if (TempDirectory::cleanCacheDir(resolved.toStdString())) {
                Logger::info("Preprocessing", QString("Cleared stage cache in %1/cache").arg(resolved));
            }
        });
        procDirRow->addWidget(m_clearCacheBtn);
        form->addRow("Process / Cache Dir:", procDirRow);

        m_useCacheChk->setChecked(true);
        form->addRow("", m_useCacheChk);

        m_keepIntermediateChk->setChecked(false);
        form->addRow("", m_keepIntermediateChk);

        m_overwriteMastersChk->setChecked(false);
        form->addRow("", m_overwriteMastersChk);

        m_openCalibStacksChk->setChecked(true);
        form->addRow("", m_openCalibStacksChk);

        m_openLightMastersChk->setChecked(true);
        form->addRow("", m_openLightMastersChk);
    }

    controlLayout->addSpacing(4);

    // ── Section 2: Grouping (expanded by default) ─────────────────────────────
    {
        auto [hdr, body, form] = makeSectionHeader("Grouping", true);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        m_strictDarkChk->setChecked(false);
        form->addRow("Strict Dark Exposure Matching:", m_strictDarkChk);

        m_expToleranceSpin->setRange(0.01, 60.0);
        m_expToleranceSpin->setValue(0.5);
        m_expToleranceSpin->setSingleStep(0.05);
        m_expToleranceSpin->setSuffix(" s");
        m_expToleranceSpin->setDecimals(2);
        form->addRow("Exposure Tolerance:", m_expToleranceSpin);

        m_cosmeticCorrectionChk->setChecked(true);
        m_cosmeticCorrectionChk->setToolTip("Detect hot/cold pixels from each matched Master Dark and replace them via neighbor median (CFA-aware for OSC) during Light calibration.");
        form->addRow("", m_cosmeticCorrectionChk);

        m_cosmeticHotSigmaSpin->setRange(0.0, 50.0);
        m_cosmeticHotSigmaSpin->setSingleStep(0.5);
        m_cosmeticHotSigmaSpin->setValue(5.0);
        m_cosmeticHotSigmaSpin->setDecimals(1);
        m_cosmeticHotSigmaSpin->setSpecialValueText("Off");
        m_cosmeticHotSigmaSpin->setToolTip("Hot pixel threshold in sigma above local dark background (0 = Off).");

        m_cosmeticColdSigmaSpin->setRange(0.0, 50.0);
        m_cosmeticColdSigmaSpin->setSingleStep(0.5);
        m_cosmeticColdSigmaSpin->setValue(5.0);
        m_cosmeticColdSigmaSpin->setDecimals(1);
        m_cosmeticColdSigmaSpin->setSpecialValueText("Off");
        m_cosmeticColdSigmaSpin->setToolTip("Cold pixel threshold in sigma below local dark background (0 = Off).");

        QWidget* cosmeticSigRow = new QWidget();
        QHBoxLayout* cosmeticSigLayout = new QHBoxLayout(cosmeticSigRow);
        cosmeticSigLayout->setContentsMargins(0, 0, 0, 0);
        cosmeticSigLayout->setSpacing(6);
        cosmeticSigLayout->addWidget(m_cosmeticHotSigmaSpin);
        cosmeticSigLayout->addWidget(new QLabel("  /  "));
        cosmeticSigLayout->addWidget(m_cosmeticColdSigmaSpin);
        cosmeticSigLayout->addStretch(1);
        form->addRow("Hot / Cold σ:", cosmeticSigRow);

        auto updateCosmeticSigEnabled = [this]() {
            bool enabled = m_cosmeticCorrectionChk->isChecked();
            m_cosmeticHotSigmaSpin->setEnabled(enabled);
            m_cosmeticColdSigmaSpin->setEnabled(enabled);
        };
        updateCosmeticSigEnabled();
        connect(m_cosmeticCorrectionChk, &QCheckBox::toggled, this, [updateCosmeticSigEnabled](bool) {
            updateCosmeticSigEnabled();
        });

        form->addRow("", m_debayerChk);

        m_bayerPatternCombo->addItems({"RGGB", "BGGR", "GRBG", "GBRG"});
        form->addRow("Bayer Pattern:", m_bayerPatternCombo);

        m_debayerMethodCombo->addItems({"bilinear", "vng"});
        form->addRow("Debayer Method:", m_debayerMethodCombo);
    }

    controlLayout->addSpacing(4);

    auto initNormalizationCombo = [](QComboBox* combo, const QString& defaultMode) {
        combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        combo->addItem("None", "none");
        combo->addItem("Additive (Median Offset)", "additive");
        combo->addItem("Additive + Scaling (Median + Sn)", "additive_scaling");
        combo->addItem("Multiplicative (Proportional Median)", "multiplicative");
        int idx = combo->findData(defaultMode);
        if (idx >= 0) combo->setCurrentIndex(idx);
    };

    // ── Section 3: Bias / Dark Stacking Settings (collapsed) ─────────────────
    {
        auto [hdr, body, form] = makeSectionHeader("Bias / Dark Stacking Settings", false);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        addStackingRows(form,
            m_biasDarkStackMethodCombo, m_biasDarkRejectionCombo,
            m_biasDarkSigmaLowSpin,     m_biasDarkSigmaHighSpin,
            "average", "sigmaclip", 3.0, 3.0);

        initNormalizationCombo(m_biasDarkNormalizationCombo, "none");
        form->addRow("Normalization:", m_biasDarkNormalizationCombo);
    }

    controlLayout->addSpacing(4);

    // ── Section 4: Flat Stacking Settings (collapsed) ────────────────────────
    {
        auto [hdr, body, form] = makeSectionHeader("Flat Stacking Settings", false);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        addStackingRows(form,
            m_flatStackMethodCombo, m_flatRejectionCombo,
            m_flatSigmaLowSpin,     m_flatSigmaHighSpin,
            "average", "sigmaclip", 3.0, 3.0);

        initNormalizationCombo(m_flatNormalizationCombo, "multiplicative");
        form->addRow("Normalization:", m_flatNormalizationCombo);
    }

    controlLayout->addSpacing(4);

    // ── Section 5: Registration Settings / Star Finding (collapsed) ──────────
    {
        auto [hdr, body, form] = makeSectionHeader("Registration Settings", false);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        m_starDetectionMethodCombo->addItem("Advanced Adaptive", "adaptive");
        m_starDetectionMethodCombo->addItem("Basic Centroid", "centroid");
        m_starDetectionMethodCombo->addItem("Standard Gaussian", "gaussian");
        form->addRow("Detection Method:", m_starDetectionMethodCombo);

        m_starMinSnrSpin->setRange(1.0, 100.0);
        m_starMinSnrSpin->setValue(4.0);
        m_starMinSnrSpin->setSingleStep(0.5);
        m_starMinSnrSpin->setDecimals(1);
        form->addRow("Minimum Star SNR:", m_starMinSnrSpin);

        m_starMinFwhmSpin->setRange(0.5, 20.0);
        m_starMinFwhmSpin->setValue(1.5);
        m_starMinFwhmSpin->setSingleStep(0.5);
        m_starMinFwhmSpin->setDecimals(1);
        m_starMinFwhmSpin->setSuffix(" px");
        form->addRow("Minimum Star FWHM:", m_starMinFwhmSpin);

        m_starMaxStarsSpin->setRange(10, 50000);
        m_starMaxStarsSpin->setValue(10000);
        form->addRow("Max Stars to Detect:", m_starMaxStarsSpin);

        m_starMaxRefinedSpin->setRange(10, 5000);
        m_starMaxRefinedSpin->setValue(250);
        form->addRow("Max Stars to Refine:", m_starMaxRefinedSpin);

        m_starMaxEccentricitySpin->setRange(0.1, 1.0);
        m_starMaxEccentricitySpin->setValue(0.9);
        m_starMaxEccentricitySpin->setSingleStep(0.05);
        form->addRow("Max Star Eccentricity:", m_starMaxEccentricitySpin);

        m_starMatchToleranceSpin->setRange(0.1, 10.0);
        m_starMatchToleranceSpin->setValue(1.5);
        m_starMatchToleranceSpin->setSingleStep(0.1);
        m_starMatchToleranceSpin->setSuffix(" px");
        form->addRow("Constellation Match Tol:", m_starMatchToleranceSpin);

        m_transformationModelCombo->addItem("Rigid Body (Translation + Rotation)", "rigid");
        m_transformationModelCombo->addItem("Affine (Translation + Rotation + Scale + Shear)", "affine");
        form->addRow("Transformation Model:", m_transformationModelCombo);
    }

    controlLayout->addSpacing(4);

    // ── Section 6: Alignment Settings (collapsed) ────────────────────────────
    {
        auto [hdr, body, form] = makeSectionHeader("Alignment Settings", false);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        m_alignMethodCombo->addItem("Interpolate", "interpolate");
        m_alignMethodCombo->addItem("Drizzle", "drizzle");
        m_alignMethodCombo->setCurrentIndex(1); // Default to Drizzle
        form->addRow("Alignment Mode:", m_alignMethodCombo);

        m_interpolationMethodCombo->addItem("Bilinear (Fast, Softer)", "bilinear");
        m_interpolationMethodCombo->addItem("Bicubic Spline", "bicubic");
        m_interpolationMethodCombo->addItem("Lanczos-3 (High Quality, Sharper)", "lanczos3");
        m_interpolationMethodCombo->addItem("Lanczos-4 (Highest Quality)", "lanczos4");
        m_interpolationMethodCombo->setCurrentIndex(2); // Default to Lanczos-3
        form->addRow("Interpolation Method:", m_interpolationMethodCombo);

        m_drizzleScaleSpin->setRange(1.0, 3.0);
        m_drizzleScaleSpin->setValue(1.0);
        m_drizzleScaleSpin->setSingleStep(0.5);
        m_drizzleScaleSpin->setDecimals(1);
        m_drizzleScaleSpin->setSuffix("×");
        form->addRow("Scale Factor (Upscale):", m_drizzleScaleSpin);

        m_drizzleDropSizeSpin->setRange(0.1, 1.0);
        m_drizzleDropSizeSpin->setValue(1.0);
        m_drizzleDropSizeSpin->setSingleStep(0.1);
        m_drizzleDropSizeSpin->setDecimals(2);
        form->addRow("Drizzle Drop Size:", m_drizzleDropSizeSpin);

        m_cfaDrizzleChk->setChecked(false);
        m_cfaDrizzleChk->setToolTip("Skip pre-registration demosaicing and drizzle raw Bayer CFA photosites directly into R, G, and B channels using the Bayer Pattern from Grouping.");
        form->addRow("", m_cfaDrizzleChk);

        m_alignRefModeCombo->addItem("Find Centermost Frame", "average_center");
        m_alignRefModeCombo->addItem("Use Registration Reference", "registration");
        form->addRow("Reference Mode:", m_alignRefModeCombo);

        m_alignMutuallyChk->setChecked(true);
        form->addRow("Mutually Align Stacks:", m_alignMutuallyChk);

        connect(m_alignMethodCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &PreprocessingWizardDialog::onAlignMethodChanged);
        onAlignMethodChanged(m_alignMethodCombo->currentIndex());
    }

    controlLayout->addSpacing(4);

    // ── Section 6.5: Background Normalization Settings (collapsed) ───────────
    {
        auto [hdr, body, form] = makeSectionHeader("Background Normalization", false);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        m_runBgeChk->setChecked(true);
        form->addRow("Run Background Subtraction:", m_runBgeChk);

        m_bgeMethodCombo->addItem("2D Polynomial Surface", "Polynomial");
        m_bgeMethodCombo->addItem("Radial Basis Function (RBF)", "RBF");
        form->addRow("Model Method:", m_bgeMethodCombo);

        m_bgeCorrectionCombo = new QComboBox(this);
        m_bgeCorrectionCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_bgeCorrectionCombo->addItem("Subtraction (Additive Gradient)", "Subtraction");
        m_bgeCorrectionCombo->addItem("Division (Multiplicative Vignetting)", "Division");
        form->addRow("Correction Mode:", m_bgeCorrectionCombo);

        // Polynomial Order
        QHBoxLayout* orderLayout = new QHBoxLayout();
        m_bgeOrderSlider->setRange(1, 5);
        m_bgeOrderSlider->setValue(3);
        m_bgeOrderSpin->setRange(1, 5);
        m_bgeOrderSpin->setValue(3);
        orderLayout->addWidget(m_bgeOrderSlider, 1);
        orderLayout->addWidget(m_bgeOrderSpin);
        form->addRow("Polynomial Order:", orderLayout);

        connect(m_bgeOrderSlider, &QSlider::valueChanged, m_bgeOrderSpin, &QSpinBox::setValue);
        connect(m_bgeOrderSpin, qOverload<int>(&QSpinBox::valueChanged), m_bgeOrderSlider, &QSlider::setValue);

        // RBF Smoothing (quadratic slider mapping 0..100 -> 0.0..1.0 for fine control near 0.01)
        QHBoxLayout* rbfSmoothingLayout = new QHBoxLayout();
        m_bgeRbfSmoothingSlider->setRange(0, 100);
        m_bgeRbfSmoothingSlider->setValue(10); // (10/100)^2 = 0.01
        m_bgeRbfSmoothingSpin->setRange(0.0, 100.0);
        m_bgeRbfSmoothingSpin->setDecimals(3);
        m_bgeRbfSmoothingSpin->setSingleStep(0.005);
        m_bgeRbfSmoothingSpin->setValue(0.01);
        rbfSmoothingLayout->addWidget(m_bgeRbfSmoothingSlider, 1);
        rbfSmoothingLayout->addWidget(m_bgeRbfSmoothingSpin);
        form->addRow("RBF Smoothing:", rbfSmoothingLayout);

        connect(m_bgeRbfSmoothingSlider, &QSlider::valueChanged, this, [this](int val) {
            m_bgeRbfSmoothingSpin->blockSignals(true);
            double t = val / 100.0;
            m_bgeRbfSmoothingSpin->setValue(t * t);
            m_bgeRbfSmoothingSpin->blockSignals(false);
        });
        connect(m_bgeRbfSmoothingSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double val) {
            m_bgeRbfSmoothingSlider->blockSignals(true);
            if (val >= 0.0 && val <= 1.0) {
                m_bgeRbfSmoothingSlider->setValue(static_cast<int>(std::round(std::sqrt(val) * 100.0)));
            } else {
                m_bgeRbfSmoothingSlider->setValue(100);
            }
            m_bgeRbfSmoothingSlider->blockSignals(false);
        });

        // Dynamic show/hide
        connect(m_bgeMethodCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, [this, form, orderLayout, rbfSmoothingLayout](int index) {
            form->setRowVisible(orderLayout, index == 0);
            form->setRowVisible(rbfSmoothingLayout, index == 1);
        });
        form->setRowVisible(rbfSmoothingLayout, false);

        // Grid Dimensions
        QHBoxLayout* gridLayout = new QHBoxLayout();
        gridLayout->addWidget(new QLabel("Cols:", this));
        m_bgeGridColsSpin->setRange(3, 30);
        m_bgeGridColsSpin->setValue(5);
        m_bgeGridColsSpin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        gridLayout->addWidget(m_bgeGridColsSpin);

        gridLayout->addWidget(new QLabel("Rows:", this));
        m_bgeGridRowsSpin->setRange(3, 30);
        m_bgeGridRowsSpin->setValue(5);
        m_bgeGridRowsSpin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        gridLayout->addWidget(m_bgeGridRowsSpin);
        form->addRow("Grid Dimensions:", gridLayout);

        // Bad Point Rejection
        QHBoxLayout* rejectLayout = new QHBoxLayout();
        m_bgeAutoExcludeChk->setChecked(true);
        rejectLayout->addWidget(m_bgeAutoExcludeChk);

        rejectLayout->addWidget(new QLabel("Max Dev:", this));
        m_bgeMaxDeviationSpin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_bgeMaxDeviationSpin->setRange(0.5, 10.0);
        m_bgeMaxDeviationSpin->setSingleStep(0.5);
        m_bgeMaxDeviationSpin->setValue(3.0);
        rejectLayout->addWidget(m_bgeMaxDeviationSpin);

        rejectLayout->addWidget(new QLabel("Max Struct:", this));
        m_bgeMaxStructureSpin->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_bgeMaxStructureSpin->setRange(0.1, 10.0);
        m_bgeMaxStructureSpin->setSingleStep(0.1);
        m_bgeMaxStructureSpin->setValue(1.5);
        rejectLayout->addWidget(m_bgeMaxStructureSpin);
        form->addRow("Bad Point Rejection:", rejectLayout);

        connect(m_bgeAutoExcludeChk, &QCheckBox::toggled, this, [this](bool checked) {
            m_bgeMaxDeviationSpin->setEnabled(checked);
            m_bgeMaxStructureSpin->setEnabled(checked);
        });

        connect(m_runBgeChk, &QCheckBox::toggled, this, [this, form, orderLayout, rbfSmoothingLayout](bool checked) {
            m_bgeMethodCombo->setEnabled(checked);
            m_bgeCorrectionCombo->setEnabled(checked);
            if (checked) {
                form->setRowVisible(orderLayout, m_bgeMethodCombo->currentIndex() == 0);
                form->setRowVisible(rbfSmoothingLayout, m_bgeMethodCombo->currentIndex() == 1);
            } else {
                form->setRowVisible(orderLayout, false);
                form->setRowVisible(rbfSmoothingLayout, false);
            }
            m_bgeGridColsSpin->setEnabled(checked);
            m_bgeGridRowsSpin->setEnabled(checked);
            m_bgeAutoExcludeChk->setEnabled(checked);
            m_bgeMaxDeviationSpin->setEnabled(checked && m_bgeAutoExcludeChk->isChecked());
            m_bgeMaxStructureSpin->setEnabled(checked && m_bgeAutoExcludeChk->isChecked());
        });

        // Trigger initial state
        m_bgeMethodCombo->currentIndexChanged(m_bgeMethodCombo->currentIndex());
    }

    controlLayout->addSpacing(4);

    // ── Section 7: Light Stacking Settings (expanded by default) ─────────────
    {
        auto [hdr, body, form] = makeSectionHeader("Light Stacking Settings", true);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        addStackingRows(form,
            m_lightStackMethodCombo, m_lightRejectionCombo,
            m_lightSigmaLowSpin,     m_lightSigmaHighSpin,
            "average", "winsorized", 3.0, 3.0);

        m_lightWeightingCombo = new QComboBox(this);
        m_lightWeightingCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_lightWeightingCombo->addItem("None (Equal Weights)", "none");
        m_lightWeightingCombo->addItem("PSF Signal (SNR + FWHM + Noise)", "psf_signal");
        m_lightWeightingCombo->addItem("Star SNR", "snr");
        m_lightWeightingCombo->addItem("Sharpness (1 / FWHM²)", "fwhm");
        m_lightWeightingCombo->addItem("Inverse Noise (1 / σ²)", "noise");
        form->addRow("Quality Weighting:", m_lightWeightingCombo);

        m_lightOutputRejMapsChk = new QCheckBox("Generate Low/High Rejection Maps", this);
        m_lightOutputRejMapsChk->setChecked(false);
        form->addRow("Rejection Maps:", m_lightOutputRejMapsChk);

        initNormalizationCombo(m_lightNormalizationCombo, "additive_scaling");
        form->addRow("Normalization:", m_lightNormalizationCombo);
    }

    controlLayout->addSpacing(4);

    // ── Section 8: Postprocessing Settings (collapsed by default) ─────────────
    {
        auto [hdr, body, form] = makeSectionHeader("Postprocessing Settings", false);
        controlLayout->addWidget(hdr);
        controlLayout->addWidget(body);

        m_autocropChk->setChecked(true);
        form->addRow("", m_autocropChk);

        m_correctPedestalChk->setChecked(false);
        form->addRow("", m_correctPedestalChk);

        m_clampMaxChk->setChecked(false);
        form->addRow("", m_clampMaxChk);

        m_platesolveStacksChk->setChecked(false);
        form->addRow("", m_platesolveStacksChk);

        m_platesolveSolverCombo->addItem("ASTAP", "astap");
        m_platesolveSolverCombo->addItem("solve-field (Astrometry.net)", "solve-field");
        form->addRow("Solver Engine:", m_platesolveSolverCombo);

        m_platesolveBlindChk->setChecked(true);
        form->addRow("", m_platesolveBlindChk);

        m_platesolveRaSpin->setRange(0.0, 360.0);
        m_platesolveRaSpin->setValue(0.0);
        m_platesolveRaSpin->setSuffix(" deg");
        m_platesolveRaSpin->setEnabled(false);
        form->addRow("RA Hint:", m_platesolveRaSpin);

        m_platesolveDecSpin->setRange(-90.0, 90.0);
        m_platesolveDecSpin->setValue(0.0);
        m_platesolveDecSpin->setSuffix(" deg");
        m_platesolveDecSpin->setEnabled(false);
        form->addRow("DEC Hint:", m_platesolveDecSpin);

        connect(m_platesolveBlindChk, &QCheckBox::toggled, this, [this](bool checked) {
            m_platesolveRaSpin->setEnabled(!checked && m_platesolveStacksChk->isChecked());
            m_platesolveDecSpin->setEnabled(!checked && m_platesolveStacksChk->isChecked());
        });

        m_platesolveFocalLengthSpin->setRange(0.0, 100000.0);
        m_platesolveFocalLengthSpin->setValue(0.0);
        m_platesolveFocalLengthSpin->setSuffix(" mm (0 for auto)");
        form->addRow("Focal Length:", m_platesolveFocalLengthSpin);

        m_platesolvePixelSizeSpin->setRange(0.0, 100.0);
        m_platesolvePixelSizeSpin->setValue(0.0);
        m_platesolvePixelSizeSpin->setSuffix(" um (0 for auto)");
        form->addRow("Pixel Size:", m_platesolvePixelSizeSpin);

        auto updatePlatesolveEnabled = [this]() {
            bool checked = m_platesolveStacksChk->isChecked();
            m_platesolveSolverCombo->setEnabled(checked);
            m_platesolveBlindChk->setEnabled(checked);
            m_platesolveRaSpin->setEnabled(checked && !m_platesolveBlindChk->isChecked());
            m_platesolveDecSpin->setEnabled(checked && !m_platesolveBlindChk->isChecked());
            m_platesolveFocalLengthSpin->setEnabled(checked);
            m_platesolvePixelSizeSpin->setEnabled(checked);
        };
        updatePlatesolveEnabled();
        connect(m_platesolveStacksChk, &QCheckBox::toggled, this, [updatePlatesolveEnabled](bool) {
            updatePlatesolveEnabled();
        });

        auto markRaDecManual = [this]() {
            if (!m_isAutoUpdatingHints) {
                m_raManuallyEdited = true;
                m_decManuallyEdited = true;
            }
        };
        connect(m_platesolveRaSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, markRaDecManual);
        connect(m_platesolveDecSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, markRaDecManual);
        connect(m_platesolveBlindChk, &QCheckBox::toggled, this, markRaDecManual);

        connect(m_platesolveFocalLengthSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double val) {
            if (!m_isAutoUpdatingHints && val > 0.0) {
                m_focalLengthManuallyEdited = true;
            }
        });

        connect(m_platesolvePixelSizeSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this](double val) {
            if (!m_isAutoUpdatingHints && val > 0.0) {
                m_pixelSizeManuallyEdited = true;
            }
        });
    }

    controlLayout->addStretch(1);
    controlScroll->setWidget(controlScrollContent);
    controlTabOuterLayout->addWidget(controlScroll);
    return controlTab;
}

void PreprocessingWizardDialog::sampleLightFrameHints(const std::vector<QString>& newLightPaths) {
    std::vector<QString> lightPathsToSample = newLightPaths;
    if (lightPathsToSample.empty()) {
        for (const auto& f : m_stagedFiles) {
            if (f.imageType == "Light") {
                lightPathsToSample.push_back(f.filepath);
            }
        }
    }

    if (lightPathsToSample.empty()) return;

    size_t sampleCount = std::min<size_t>(5, lightPathsToSample.size());
    for (size_t i = 0; i < sampleCount; ++i) {
        FitsHeaderInfo info;
        if (!ImageReader::readHeaderInfoAuto(lightPathsToSample[i].toStdString(), info)) {
            continue;
        }

        // RA / DEC hint
        bool canUpdateRaDec = !m_raManuallyEdited && (m_platesolveBlindChk->isChecked() || m_autoUpdatedRaDec || (m_platesolveRaSpin->value() == 0.0 && m_platesolveDecSpin->value() == 0.0));
        if (canUpdateRaDec && info.hasRaDec) {
            m_isAutoUpdatingHints = true;
            m_platesolveRaSpin->setValue(info.raHint);
            m_platesolveDecSpin->setValue(info.decHint);
            m_platesolveBlindChk->setChecked(false);
            m_autoUpdatedRaDec = true;
            m_isAutoUpdatingHints = false;
        }

        // Focal Length hint
        bool canUpdateFocalLength = !m_focalLengthManuallyEdited && (m_autoUpdatedFocalLength || m_platesolveFocalLengthSpin->value() == 0.0);
        if (canUpdateFocalLength && info.focalLength > 0.0) {
            m_isAutoUpdatingHints = true;
            m_platesolveFocalLengthSpin->setValue(info.focalLength);
            m_autoUpdatedFocalLength = true;
            m_isAutoUpdatingHints = false;
        }

        // Pixel Size hint
        bool canUpdatePixelSize = !m_pixelSizeManuallyEdited && (m_autoUpdatedPixelSize || m_platesolvePixelSizeSpin->value() == 0.0);
        if (canUpdatePixelSize && info.pixelSize > 0.0) {
            m_isAutoUpdatingHints = true;
            m_platesolvePixelSizeSpin->setValue(info.pixelSize);
            m_autoUpdatedPixelSize = true;
            m_isAutoUpdatingHints = false;
        }
    }
}


void PreprocessingWizardDialog::updateProcessDirLabel() {
    QString resolved = QString::fromStdString(Preferences::instance().resolveProcessDir());
    m_processDirLabel->setText(resolved);
    m_processDirLabel->setToolTip(resolved);
}

QJsonObject PreprocessingWizardDialog::serializeControlState() const {
    QJsonObject obj;
    obj["out_prefix"] = m_outPrefixEdit->text();
    obj["use_cache"] = m_useCacheChk->isChecked();
    obj["keep_intermediate"] = m_keepIntermediateChk->isChecked();
    obj["overwrite_masters"] = m_overwriteMastersChk->isChecked();
    obj["open_calib_stacks"] = m_openCalibStacksChk->isChecked();
    obj["open_light_masters"] = m_openLightMastersChk->isChecked();
    // Grouping
    obj["strict_dark"] = m_strictDarkChk->isChecked();
    obj["exp_tolerance"] = m_expToleranceSpin->value();
    obj["cosmetic_correction"] = m_cosmeticCorrectionChk->isChecked();
    obj["hot_sigma"] = m_cosmeticHotSigmaSpin->value();
    obj["cold_sigma"] = m_cosmeticColdSigmaSpin->value();
    obj["debayer"] = m_debayerChk->isChecked();
    obj["bayer_pattern"] = m_bayerPatternCombo->currentText();
    obj["debayer_method"] = m_debayerMethodCombo->currentText();
    // Bias/Dark Stacking
    obj["bias_dark_stack_method"] = m_biasDarkStackMethodCombo->currentData().toString();
    obj["bias_dark_rejection"] = m_biasDarkRejectionCombo->currentData().toString();
    obj["bias_dark_sigma_low"] = m_biasDarkSigmaLowSpin->value();
    obj["bias_dark_sigma_high"] = m_biasDarkSigmaHighSpin->value();
    obj["bias_dark_normalization"] = m_biasDarkNormalizationCombo->currentData().toString();
    // Flat Stacking
    obj["flat_stack_method"] = m_flatStackMethodCombo->currentData().toString();
    obj["flat_rejection"] = m_flatRejectionCombo->currentData().toString();
    obj["flat_sigma_low"] = m_flatSigmaLowSpin->value();
    obj["flat_sigma_high"] = m_flatSigmaHighSpin->value();
    obj["flat_normalization"] = m_flatNormalizationCombo->currentData().toString();
    // Registration
    obj["star_min_snr"] = m_starMinSnrSpin->value();
    obj["star_min_fwhm"] = m_starMinFwhmSpin->value();
    obj["star_detection_method"] = m_starDetectionMethodCombo->currentData().toString();
    obj["star_max_stars"] = m_starMaxStarsSpin->value();
    obj["star_max_refined_stars"] = m_starMaxRefinedSpin->value();
    obj["star_max_eccentricity"] = m_starMaxEccentricitySpin->value();
    obj["match_tolerance"] = m_starMatchToleranceSpin->value();
    obj["transformation_model"] = m_transformationModelCombo->currentData().toString();
    // Alignment
    obj["align_method"] = m_alignMethodCombo->currentData().toString();
    obj["align_ref_mode"] = m_alignRefModeCombo->currentData().toString();
    obj["drizzle_scale"] = m_drizzleScaleSpin->value();
    obj["drizzle_drop_size"] = m_drizzleDropSizeSpin->value();
    obj["cfa_drizzle"] = m_cfaDrizzleChk->isChecked();
    obj["align_mutually"] = m_alignMutuallyChk->isChecked();
    obj["interpolation_method"] = m_interpolationMethodCombo->currentData().toString();
    // Light Stacking
    obj["light_stack_method"] = m_lightStackMethodCombo->currentData().toString();
    obj["light_weighting"] = m_lightWeightingCombo->currentData().toString();
    obj["light_rejection"] = m_lightRejectionCombo->currentData().toString();
    obj["light_sigma_low"] = m_lightSigmaLowSpin->value();
    obj["light_sigma_high"] = m_lightSigmaHighSpin->value();
    obj["light_output_rejection_maps"] = m_lightOutputRejMapsChk->isChecked();
    // Background Normalization
    obj["run_bge"] = m_runBgeChk->isChecked();
    obj["bge_model_method"] = m_bgeMethodCombo->currentData().toString();
    obj["bge_correction_mode"] = m_bgeCorrectionCombo->currentData().toString();
    obj["bge_poly_order"] = m_bgeOrderSpin->value();
    obj["bge_grid_cols"] = m_bgeGridColsSpin->value();
    obj["bge_grid_rows"] = m_bgeGridRowsSpin->value();
    obj["bge_rbf_smoothing"] = m_bgeRbfSmoothingSpin->value();
    obj["bge_auto_exclude"] = m_bgeAutoExcludeChk->isChecked();
    obj["bge_max_deviation"] = m_bgeMaxDeviationSpin->value();
    obj["bge_max_structure"] = m_bgeMaxStructureSpin->value();
    // Light Stacking Normalization
    obj["light_normalization"] = m_lightNormalizationCombo->currentData().toString();
    // Postprocessing
    obj["autocrop"] = m_autocropChk->isChecked();
    obj["correct_pedestal"] = m_correctPedestalChk->isChecked();
    obj["clamp_max"] = m_clampMaxChk->isChecked();
    obj["platesolve_stacks"] = m_platesolveStacksChk->isChecked();
    obj["platesolve_solver"] = m_platesolveSolverCombo->currentData().toString();
    obj["platesolve_blind"] = m_platesolveBlindChk->isChecked();
    obj["platesolve_ra_hint"] = m_platesolveRaSpin->value();
    obj["platesolve_dec_hint"] = m_platesolveDecSpin->value();
    obj["platesolve_focal_length"] = m_platesolveFocalLengthSpin->value();
    obj["platesolve_pixel_size"] = m_platesolvePixelSizeSpin->value();
    obj["auto_updated_radec"] = m_autoUpdatedRaDec;
    obj["auto_updated_focal_length"] = m_autoUpdatedFocalLength;
    obj["auto_updated_pixel_size"] = m_autoUpdatedPixelSize;
    return obj;
}

void PreprocessingWizardDialog::restoreControlState(const QJsonObject& obj) {
    m_isAutoUpdatingHints = true;
    auto setCombo = [](QComboBox* combo, const QString& data) {
        int idx = combo->findData(data);
        if (idx >= 0) combo->setCurrentIndex(idx);
    };
    if (obj.contains("out_prefix")) m_outPrefixEdit->setText(obj["out_prefix"].toString());
    if (obj.contains("use_cache")) m_useCacheChk->setChecked(obj["use_cache"].toBool());
    if (obj.contains("keep_intermediate")) m_keepIntermediateChk->setChecked(obj["keep_intermediate"].toBool());
    if (obj.contains("overwrite_masters")) m_overwriteMastersChk->setChecked(obj["overwrite_masters"].toBool());
    if (obj.contains("open_calib_stacks")) m_openCalibStacksChk->setChecked(obj["open_calib_stacks"].toBool());
    if (obj.contains("open_light_masters")) m_openLightMastersChk->setChecked(obj["open_light_masters"].toBool());
    if (obj.contains("strict_dark")) m_strictDarkChk->setChecked(obj["strict_dark"].toBool());
    if (obj.contains("exp_tolerance")) m_expToleranceSpin->setValue(obj["exp_tolerance"].toDouble());
    if (obj.contains("cosmetic_correction")) m_cosmeticCorrectionChk->setChecked(obj["cosmetic_correction"].toBool());
    if (obj.contains("hot_sigma")) m_cosmeticHotSigmaSpin->setValue(obj["hot_sigma"].toDouble());
    if (obj.contains("cold_sigma")) m_cosmeticColdSigmaSpin->setValue(obj["cold_sigma"].toDouble());
    if (obj.contains("debayer")) m_debayerChk->setChecked(obj["debayer"].toBool());
    if (obj.contains("bayer_pattern")) {
        int idx = m_bayerPatternCombo->findText(obj["bayer_pattern"].toString());
        if (idx >= 0) m_bayerPatternCombo->setCurrentIndex(idx);
    }
    if (obj.contains("debayer_method")) {
        int idx = m_debayerMethodCombo->findText(obj["debayer_method"].toString());
        if (idx >= 0) m_debayerMethodCombo->setCurrentIndex(idx);
    }
    if (obj.contains("bias_dark_stack_method")) setCombo(m_biasDarkStackMethodCombo, obj["bias_dark_stack_method"].toString());
    if (obj.contains("bias_dark_rejection")) setCombo(m_biasDarkRejectionCombo, obj["bias_dark_rejection"].toString());
    if (obj.contains("bias_dark_sigma_low")) m_biasDarkSigmaLowSpin->setValue(obj["bias_dark_sigma_low"].toDouble());
    if (obj.contains("bias_dark_sigma_high")) m_biasDarkSigmaHighSpin->setValue(obj["bias_dark_sigma_high"].toDouble());
    if (obj.contains("bias_dark_normalization")) {
        setCombo(m_biasDarkNormalizationCombo, obj["bias_dark_normalization"].toString());
    } else if (obj.contains("bias_dark_scale_additive") || obj.contains("bias_dark_scale_multiplicative")) {
        bool add = obj.value("bias_dark_scale_additive").toBool(false);
        bool mult = obj.value("bias_dark_scale_multiplicative").toBool(false);
        setCombo(m_biasDarkNormalizationCombo, (add && mult) ? "additive_scaling" : (add ? "additive" : (mult ? "multiplicative" : "none")));
    }
    if (obj.contains("flat_stack_method")) setCombo(m_flatStackMethodCombo, obj["flat_stack_method"].toString());
    if (obj.contains("flat_rejection")) setCombo(m_flatRejectionCombo, obj["flat_rejection"].toString());
    if (obj.contains("flat_sigma_low")) m_flatSigmaLowSpin->setValue(obj["flat_sigma_low"].toDouble());
    if (obj.contains("flat_sigma_high")) m_flatSigmaHighSpin->setValue(obj["flat_sigma_high"].toDouble());
    if (obj.contains("flat_normalization")) {
        setCombo(m_flatNormalizationCombo, obj["flat_normalization"].toString());
    } else if (obj.contains("flat_scale_additive") || obj.contains("flat_scale_multiplicative")) {
        bool add = obj.value("flat_scale_additive").toBool(false);
        bool mult = obj.value("flat_scale_multiplicative").toBool(false);
        setCombo(m_flatNormalizationCombo, (add && mult) ? "additive_scaling" : (add ? "additive" : (mult ? "multiplicative" : "none")));
    }
    if (obj.contains("star_min_snr")) m_starMinSnrSpin->setValue(obj["star_min_snr"].toDouble());
    if (obj.contains("star_min_fwhm")) m_starMinFwhmSpin->setValue(obj["star_min_fwhm"].toDouble());
    if (obj.contains("star_detection_method")) setCombo(m_starDetectionMethodCombo, obj["star_detection_method"].toString());
    if (obj.contains("star_max_stars")) m_starMaxStarsSpin->setValue(obj["star_max_stars"].toInt());
    if (obj.contains("star_max_refined_stars")) m_starMaxRefinedSpin->setValue(obj["star_max_refined_stars"].toInt());
    if (obj.contains("star_max_eccentricity")) m_starMaxEccentricitySpin->setValue(obj["star_max_eccentricity"].toDouble());
    if (obj.contains("match_tolerance")) m_starMatchToleranceSpin->setValue(obj["match_tolerance"].toDouble());
    if (obj.contains("transformation_model")) setCombo(m_transformationModelCombo, obj["transformation_model"].toString());
    if (obj.contains("align_method")) setCombo(m_alignMethodCombo, obj["align_method"].toString());
    if (obj.contains("align_ref_mode")) setCombo(m_alignRefModeCombo, obj["align_ref_mode"].toString());
    if (obj.contains("drizzle_scale")) m_drizzleScaleSpin->setValue(obj["drizzle_scale"].toDouble());
    if (obj.contains("drizzle_drop_size")) m_drizzleDropSizeSpin->setValue(obj["drizzle_drop_size"].toDouble());
    if (obj.contains("cfa_drizzle")) m_cfaDrizzleChk->setChecked(obj["cfa_drizzle"].toBool());
    if (obj.contains("align_mutually")) m_alignMutuallyChk->setChecked(obj["align_mutually"].toBool());
    if (obj.contains("interpolation_method")) setCombo(m_interpolationMethodCombo, obj["interpolation_method"].toString());
    onAlignMethodChanged(m_alignMethodCombo->currentIndex());
    if (obj.contains("light_stack_method")) setCombo(m_lightStackMethodCombo, obj["light_stack_method"].toString());
    if (obj.contains("light_weighting")) setCombo(m_lightWeightingCombo, obj["light_weighting"].toString());
    if (obj.contains("light_rejection")) setCombo(m_lightRejectionCombo, obj["light_rejection"].toString());
    if (obj.contains("light_sigma_low")) m_lightSigmaLowSpin->setValue(obj["light_sigma_low"].toDouble());
    if (obj.contains("light_sigma_high")) m_lightSigmaHighSpin->setValue(obj["light_sigma_high"].toDouble());
    if (obj.contains("light_output_rejection_maps")) m_lightOutputRejMapsChk->setChecked(obj["light_output_rejection_maps"].toBool());
    if (obj.contains("run_bge")) m_runBgeChk->setChecked(obj["run_bge"].toBool());
    if (obj.contains("bge_model_method")) setCombo(m_bgeMethodCombo, obj["bge_model_method"].toString());
    if (obj.contains("bge_correction_mode")) setCombo(m_bgeCorrectionCombo, obj["bge_correction_mode"].toString());
    if (obj.contains("bge_poly_order")) m_bgeOrderSpin->setValue(obj["bge_poly_order"].toInt());
    if (obj.contains("bge_grid_cols")) m_bgeGridColsSpin->setValue(obj["bge_grid_cols"].toInt());
    if (obj.contains("bge_grid_rows")) m_bgeGridRowsSpin->setValue(obj["bge_grid_rows"].toInt());
    if (obj.contains("bge_rbf_smoothing")) m_bgeRbfSmoothingSpin->setValue(obj["bge_rbf_smoothing"].toDouble());
    if (obj.contains("bge_auto_exclude")) m_bgeAutoExcludeChk->setChecked(obj["bge_auto_exclude"].toBool());
    if (obj.contains("bge_max_deviation")) m_bgeMaxDeviationSpin->setValue(obj["bge_max_deviation"].toDouble());
    if (obj.contains("bge_max_structure")) m_bgeMaxStructureSpin->setValue(obj["bge_max_structure"].toDouble());
    if (obj.contains("light_normalization")) {
        setCombo(m_lightNormalizationCombo, obj["light_normalization"].toString());
    } else if (obj.contains("scale_additive") || obj.contains("scale_multiplicative")) {
        bool add = obj.value("scale_additive").toBool(false);
        bool mult = obj.value("scale_multiplicative").toBool(false);
        setCombo(m_lightNormalizationCombo, (add && mult) ? "additive_scaling" : (add ? "additive" : (mult ? "multiplicative" : "none")));
    }
    if (obj.contains("autocrop")) m_autocropChk->setChecked(obj["autocrop"].toBool());
    if (obj.contains("correct_pedestal")) m_correctPedestalChk->setChecked(obj["correct_pedestal"].toBool());
    if (obj.contains("clamp_max")) m_clampMaxChk->setChecked(obj["clamp_max"].toBool());
    if (obj.contains("platesolve_stacks")) m_platesolveStacksChk->setChecked(obj["platesolve_stacks"].toBool());
    if (obj.contains("platesolve_solver")) setCombo(m_platesolveSolverCombo, obj["platesolve_solver"].toString());
    if (obj.contains("platesolve_blind")) m_platesolveBlindChk->setChecked(obj["platesolve_blind"].toBool());
    if (obj.contains("platesolve_ra_hint")) m_platesolveRaSpin->setValue(obj["platesolve_ra_hint"].toDouble());
    if (obj.contains("platesolve_dec_hint")) m_platesolveDecSpin->setValue(obj["platesolve_dec_hint"].toDouble());
    if (obj.contains("platesolve_focal_length")) m_platesolveFocalLengthSpin->setValue(obj["platesolve_focal_length"].toDouble());
    if (obj.contains("platesolve_pixel_size")) m_platesolvePixelSizeSpin->setValue(obj["platesolve_pixel_size"].toDouble());
    if (obj.contains("auto_updated_radec")) m_autoUpdatedRaDec = obj["auto_updated_radec"].toBool();
    if (obj.contains("auto_updated_focal_length")) m_autoUpdatedFocalLength = obj["auto_updated_focal_length"].toBool();
    if (obj.contains("auto_updated_pixel_size")) m_autoUpdatedPixelSize = obj["auto_updated_pixel_size"].toBool();
    m_isAutoUpdatingHints = false;
}

void PreprocessingWizardDialog::onAlignMethodChanged(int index) {
    Q_UNUSED(index);
    QString method = m_alignMethodCombo->currentData().toString();
    bool isDrizzle = (method == "drizzle");
    m_interpolationMethodCombo->setEnabled(!isDrizzle);
    m_drizzleScaleSpin->setEnabled(true);
    m_drizzleDropSizeSpin->setEnabled(isDrizzle);
    m_cfaDrizzleChk->setEnabled(isDrizzle);
}

void PreprocessingWizardDialog::attachPresetBar(QWidget* presetBar) {
    if (!presetBar || !m_controlHeaderLayout) return;
    QLabel* presetsLbl = new QLabel("Presets:", m_controlHeaderLayout->parentWidget());
    presetsLbl->setStyleSheet("QLabel { color: #aaaaaa; font-size: 11px; }");
    m_controlHeaderLayout->insertWidget(0, presetBar);
    m_controlHeaderLayout->insertWidget(0, presetsLbl);
}


} // namespace blastro
