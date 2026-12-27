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

#include "ColorCalibrationDialog.h"
#include "WorkspaceImageWindow.h"
#include "WorkspaceArea.h"
#include "MainWindow.h"
#include "PCCResultsWindow.h"
#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/SirilSpccDatabase.h"
#include "algorithms/PlatesolveAlgorithm.h"
#include "core/Logger.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QMessageBox>
#include <QFileDialog>
#include <QJsonObject>
#include <QMdiArea>
#include <QMainWindow>
#include <QApplication>
#include <QEventLoop>
#include <QMetaObject>
#include <cmath>

namespace blastro {

ColorCalibrationDialog::ColorCalibrationDialog(WorkspaceRegistry& workspace, QWidget* parent)
    : AlgorithmDialog(workspace, parent) {
    setWindowTitle("Color Calibration");

    if (auto mw = qobject_cast<QMainWindow*>(parent)) {
        if (auto wa = mw->findChild<WorkspaceArea*>()) {
            connect(wa, &QMdiArea::subWindowActivated, this, &ColorCalibrationDialog::onActiveSubWindowChanged);
            if (auto activeSub = wa->activeSubWindow()) {
                if (qobject_cast<WorkspaceImageWindow*>(activeSub->widget())) {
                    m_currentTrackedSub = activeSub;
                }
            }
        }
    }

    if (m_currentTrackedSub) {
        if (auto win = qobject_cast<WorkspaceImageWindow*>(m_currentTrackedSub->widget())) {
            connect(win, &WorkspaceImageWindow::imageUpdated, this, &ColorCalibrationDialog::refreshWorkspaceElements, Qt::UniqueConnection);
        }
    }

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 12, 12, 12);
    mainLayout->setSpacing(10);

    // Tabbed Calibration Modes
    m_tabWidget = new QTabWidget(this);

    // --- Tab 1: Automatic ---
    QWidget* autoTab = new QWidget(this);
    QVBoxLayout* autoLayout = new QVBoxLayout(autoTab);
    autoLayout->setContentsMargins(10, 10, 10, 10);
    autoLayout->setSpacing(10);

    QFormLayout* autoForm = new QFormLayout();
    m_autoBgCombo = new QComboBox(autoTab);
    m_autoBgCombo->addItem("Robust Median / Sigma Clip", "median");
    autoForm->addRow("Background Method:", m_autoBgCombo);

    m_autoWbCombo = new QComboBox(autoTab);
    m_autoWbCombo->addItem("Star Population Flux Average", "star_average");
    autoForm->addRow("White Balance Method:", m_autoWbCombo);

    m_autoMinSnrSpin = new QDoubleSpinBox(autoTab);
    m_autoMinSnrSpin->setRange(1.0, 50.0);
    m_autoMinSnrSpin->setValue(5.0);
    m_autoMinSnrSpin->setSingleStep(0.5);
    autoForm->addRow("Min Star SNR:", m_autoMinSnrSpin);

    m_autoMaxStarsSpin = new QSpinBox(autoTab);
    m_autoMaxStarsSpin->setRange(10, 10000);
    m_autoMaxStarsSpin->setValue(1000);
    m_autoMaxStarsSpin->setSingleStep(50);
    autoForm->addRow("Max Stars:", m_autoMaxStarsSpin);

    autoLayout->addLayout(autoForm);

    m_calcAutoBtn = new QPushButton("Calculate Automatic Calibration", autoTab);
    m_calcAutoBtn->setStyleSheet("font-weight: bold; padding: 6px;");
    autoLayout->addWidget(m_calcAutoBtn);

    m_autoStatusLabel = new QLabel("Click calculate to determine optimal shifts and scale gains.", autoTab);
    m_autoStatusLabel->setWordWrap(true);
    m_autoStatusLabel->setStyleSheet("color: #aaaaaa;");
    autoLayout->addWidget(m_autoStatusLabel);
    autoLayout->addStretch(1);

    m_tabWidget->addTab(autoTab, "Automatic");

    // --- Tab 2: Photometric ---
    QWidget* photoTab = new QWidget(this);
    QVBoxLayout* photoLayout = new QVBoxLayout(photoTab);
    photoLayout->setContentsMargins(10, 10, 10, 10);
    photoLayout->setSpacing(10);

    QGroupBox* wcsGroup = new QGroupBox("Astrometric Status (WCS)", photoTab);
    QHBoxLayout* wcsLayout = new QHBoxLayout(wcsGroup);
    m_wcsStatusLabel = new QLabel("WCS: Not Solved", wcsGroup);
    m_wcsStatusLabel->setStyleSheet("font-weight: bold;");
    m_platesolveBtn = new QPushButton("Platesolve Image", wcsGroup);
    wcsLayout->addWidget(m_wcsStatusLabel, 1);
    wcsLayout->addWidget(m_platesolveBtn);
    photoLayout->addWidget(wcsGroup);

    QFormLayout* photoForm = new QFormLayout();
    m_catalogCombo = new QComboBox(photoTab);
    m_catalogCombo->addItem("Gaia DR3 (Siril Local/Remote / VizieR)", "gaia_dr3");
    m_catalogCombo->addItem("APASS DR9 (Online VizieR)", "apass");
    photoForm->addRow("Catalog Source:", m_catalogCombo);

    m_photoMatchRadiusSpin = new QDoubleSpinBox(photoTab);
    m_photoMatchRadiusSpin->setRange(0.5, 30.0);
    m_photoMatchRadiusSpin->setValue(5.0);
    m_photoMatchRadiusSpin->setSuffix(" arcsec");
    photoForm->addRow("Match Radius:", m_photoMatchRadiusSpin);

    m_photoMaxCatalogStarsSpin = new QSpinBox(photoTab);
    m_photoMaxCatalogStarsSpin->setRange(10, 50000);
    m_photoMaxCatalogStarsSpin->setValue(2000);
    m_photoMaxCatalogStarsSpin->setToolTip("Maximum number of stars to fetch from the online catalog (VizieR query limit).");
    photoForm->addRow("Max Catalog Stars:", m_photoMaxCatalogStarsSpin);

    m_photoMaxImgStarsSpin = new QSpinBox(photoTab);
    m_photoMaxImgStarsSpin->setRange(10, 20000);
    m_photoMaxImgStarsSpin->setValue(2000);
    m_photoMaxImgStarsSpin->setToolTip("Maximum number of stars to detect in the image for cross-matching.");
    photoForm->addRow("Max Image Stars:", m_photoMaxImgStarsSpin);

    QHBoxLayout* magRow = new QHBoxLayout();
    m_photoMinMagSpin = new QDoubleSpinBox(photoTab);
    m_photoMinMagSpin->setRange(0.0, 30.0);
    m_photoMinMagSpin->setValue(8.0);
    m_photoMaxMagSpin = new QDoubleSpinBox(photoTab);
    m_photoMaxMagSpin->setRange(0.0, 30.0);
    m_photoMaxMagSpin->setValue(16.0);
    magRow->addWidget(new QLabel("Min Mag:", photoTab));
    magRow->addWidget(m_photoMinMagSpin);
    magRow->addWidget(new QLabel("Max Mag:", photoTab));
    magRow->addWidget(m_photoMaxMagSpin);
    photoForm->addRow("Magnitude Limit:", magRow);

    photoLayout->addLayout(photoForm);

    m_calcPhotoBtn = new QPushButton("Calculate Photometric Calibration", photoTab);
    m_calcPhotoBtn->setStyleSheet("font-weight: bold; padding: 6px;");
    photoLayout->addWidget(m_calcPhotoBtn);

    m_photoStatusLabel = new QLabel("Photometric calibration queries catalog data using WCS solved star positions.", photoTab);
    m_photoStatusLabel->setWordWrap(true);
    m_photoStatusLabel->setStyleSheet("color: #aaaaaa;");
    photoLayout->addWidget(m_photoStatusLabel);
    photoLayout->addStretch(1);

    m_tabWidget->addTab(photoTab, "Photometric");

    // --- Tab 3: Spectral ---
    QWidget* spectralTab = new QWidget(this);
    QVBoxLayout* spectralLayout = new QVBoxLayout(spectralTab);
    spectralLayout->setContentsMargins(10, 10, 10, 10);
    spectralLayout->setSpacing(10);

    QGroupBox* specWcsGroup = new QGroupBox("Astrometric Status (WCS)", spectralTab);
    QHBoxLayout* specWcsLayout = new QHBoxLayout(specWcsGroup);
    m_specWcsStatusLabel = new QLabel("WCS: Not Solved", specWcsGroup);
    m_specWcsStatusLabel->setStyleSheet("font-weight: bold;");
    m_specPlatesolveBtn = new QPushButton("Platesolve Image", specWcsGroup);
    connect(m_specPlatesolveBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onPlatesolveClicked);
    specWcsLayout->addWidget(m_specWcsStatusLabel, 1);
    specWcsLayout->addWidget(m_specPlatesolveBtn);
    spectralLayout->addWidget(specWcsGroup);

    QFormLayout* spectralForm = new QFormLayout();
    m_spectralCatalogCombo = new QComboBox(spectralTab);
    m_spectralCatalogCombo->addItem("Gaia DR3 XP (Siril Local/Remote / VizieR)", "gaia_dr3");
    m_spectralCatalogCombo->addItem("APASS DR9 (Online VizieR)", "apass");
    spectralForm->addRow("Catalog Source:", m_spectralCatalogCombo);

    m_spectralMatchRadiusSpin = new QDoubleSpinBox(spectralTab);
    m_spectralMatchRadiusSpin->setRange(0.5, 30.0);
    m_spectralMatchRadiusSpin->setValue(5.0);
    m_spectralMatchRadiusSpin->setSuffix(" arcsec");
    spectralForm->addRow("Match Radius:", m_spectralMatchRadiusSpin);

    m_spectralMaxCatalogStarsSpin = new QSpinBox(spectralTab);
    m_spectralMaxCatalogStarsSpin->setRange(10, 50000);
    m_spectralMaxCatalogStarsSpin->setValue(2000);
    m_spectralMaxCatalogStarsSpin->setToolTip("Maximum number of catalog stars to fetch for Spectral calibration.");
    spectralForm->addRow("Max Catalog Stars:", m_spectralMaxCatalogStarsSpin);

    m_spectralMaxImgStarsSpin = new QSpinBox(spectralTab);
    m_spectralMaxImgStarsSpin->setRange(10, 20000);
    m_spectralMaxImgStarsSpin->setValue(2000);
    spectralForm->addRow("Max Image Stars:", m_spectralMaxImgStarsSpin);

    QHBoxLayout* specMagRow = new QHBoxLayout();
    m_spectralMinMagSpin = new QDoubleSpinBox(spectralTab);
    m_spectralMinMagSpin->setRange(0.0, 30.0);
    m_spectralMinMagSpin->setValue(8.0);
    m_spectralMaxMagSpin = new QDoubleSpinBox(spectralTab);
    m_spectralMaxMagSpin->setRange(0.0, 30.0);
    m_spectralMaxMagSpin->setValue(16.0);
    specMagRow->addWidget(new QLabel("Min Mag:", spectralTab));
    specMagRow->addWidget(m_spectralMinMagSpin);
    specMagRow->addWidget(new QLabel("Max Mag:", spectralTab));
    specMagRow->addWidget(m_spectralMaxMagSpin);
    spectralForm->addRow("Magnitude Limit:", specMagRow);

    QHBoxLayout* modeRow = new QHBoxLayout();
    m_spectralModeCombo = new QComboBox(spectralTab);
    m_spectralModeCombo->addItem("OSC (One-Shot Color)", "osc");
    m_spectralModeCombo->addItem("Mono (RGB Filters)", "mono");
    m_spectralAutoDetectBtn = new QPushButton("Auto-Detect FITS", spectralTab);
    m_spectralAutoDetectBtn->setToolTip("Match camera mode, sensor, and filter(s) from the active image's FITS headers (INSTRUME, FILTER, BAYERPAT, XPIXSZ).");
    modeRow->addWidget(m_spectralModeCombo, 1);
    modeRow->addWidget(m_spectralAutoDetectBtn);
    spectralForm->addRow("Camera Type:", modeRow);

    spectralLayout->addLayout(spectralForm);

    // OSC Equipment Sub-panel
    m_oscEquipGroup = new QWidget(spectralTab);
    QFormLayout* oscForm = new QFormLayout(m_oscEquipGroup);
    oscForm->setContentsMargins(0, 0, 0, 0);
    m_spectralSensorCombo = new QComboBox(m_oscEquipGroup);
    oscForm->addRow("OSC Sensor:", m_spectralSensorCombo);
    m_spectralOscFilterCombo = new QComboBox(m_oscEquipGroup);
    oscForm->addRow("OSC Filter:", m_spectralOscFilterCombo);
    m_spectralOscLpfCombo = new QComboBox(m_oscEquipGroup);
    oscForm->addRow("Camera LPF / Block:", m_spectralOscLpfCombo);
    spectralLayout->addWidget(m_oscEquipGroup);

    // Mono Equipment Sub-panel
    m_monoEquipGroup = new QWidget(spectralTab);
    QFormLayout* monoForm = new QFormLayout(m_monoEquipGroup);
    monoForm->setContentsMargins(0, 0, 0, 0);
    m_spectralMonoSensorCombo = new QComboBox(m_monoEquipGroup);
    monoForm->addRow("Mono Sensor:", m_spectralMonoSensorCombo);
    m_spectralFilterCombo = new QComboBox(m_monoEquipGroup);
    monoForm->addRow("RGB Filter Set:", m_spectralFilterCombo);
    m_spectralMonoRCombo = new QComboBox(m_monoEquipGroup);
    monoForm->addRow("Red Filter:", m_spectralMonoRCombo);
    m_spectralMonoGCombo = new QComboBox(m_monoEquipGroup);
    monoForm->addRow("Green Filter:", m_spectralMonoGCombo);
    m_spectralMonoBCombo = new QComboBox(m_monoEquipGroup);
    monoForm->addRow("Blue Filter:", m_spectralMonoBCombo);
    spectralLayout->addWidget(m_monoEquipGroup);

    QFormLayout* wbForm = new QFormLayout();
    wbForm->setContentsMargins(0, 0, 0, 0);
    m_spectralWhiteRefCombo = new QComboBox(spectralTab);
    wbForm->addRow("White Reference SED:", m_spectralWhiteRefCombo);
    spectralLayout->addLayout(wbForm);

    m_spectralDbCreditLabel = new QLabel(spectralTab);
    m_spectralDbCreditLabel->setWordWrap(true);
    m_spectralDbCreditLabel->setStyleSheet("color: #88a0b8; font-size: 8.5pt;");
    spectralLayout->addWidget(m_spectralDbCreditLabel);

    m_calcSpectralBtn = new QPushButton("Calculate Spectral Calibration (SPCC)", spectralTab);
    m_calcSpectralBtn->setStyleSheet("font-weight: bold; padding: 6px;");
    spectralLayout->addWidget(m_calcSpectralBtn);

    m_spectralStatusLabel = new QLabel("SPCC integrates Gaia DR3 XP spectra with Siril sensor QE and filter transmission curves.", spectralTab);
    m_spectralStatusLabel->setWordWrap(true);
    m_spectralStatusLabel->setStyleSheet("color: #aaaaaa;");
    spectralLayout->addWidget(m_spectralStatusLabel);
    spectralLayout->addStretch(1);

    populateSpccEquipmentCombos();
    updateSpccModeVisibility();

    m_tabWidget->addTab(spectralTab, "Spectral (SPCC)");

    // --- Tab 4: Manual ---
    QWidget* manualTab = new QWidget(this);
    QVBoxLayout* manualLayout = new QVBoxLayout(manualTab);
    manualLayout->setContentsMargins(10, 10, 10, 10);
    manualLayout->setSpacing(8);

    QGroupBox* shiftGroup = new QGroupBox("Channel Shifts (Background Neutralization)", manualTab);
    QFormLayout* shiftForm = new QFormLayout(shiftGroup);

    auto createSliderSpin = [&](QSlider*& slider, QDoubleSpinBox*& spin, double minVal, double maxVal, double step) {
        slider = new QSlider(Qt::Horizontal, manualTab);
        slider->setRange(0, 10000);
        spin = new QDoubleSpinBox(manualTab);
        spin->setRange(minVal, maxVal);
        spin->setSingleStep(step);
        spin->setDecimals(4);

        QHBoxLayout* row = new QHBoxLayout();
        row->addWidget(slider, 1);
        row->addWidget(spin);
        return row;
    };

    shiftForm->addRow("Red Shift:", createSliderSpin(m_rShiftSlider, m_rShiftSpin, -0.5, 0.5, 0.001));
    shiftForm->addRow("Green Shift:", createSliderSpin(m_gShiftSlider, m_gShiftSpin, -0.5, 0.5, 0.001));
    shiftForm->addRow("Blue Shift:", createSliderSpin(m_bShiftSlider, m_bShiftSpin, -0.5, 0.5, 0.001));
    manualLayout->addWidget(shiftGroup);

    QGroupBox* scaleGroup = new QGroupBox("Channel Scales (White Balance Gains)", manualTab);
    QFormLayout* scaleForm = new QFormLayout(scaleGroup);

    scaleForm->addRow("Red Scale:", createSliderSpin(m_rScaleSlider, m_rScaleSpin, 0.1, 5.0, 0.01));
    scaleForm->addRow("Green Scale:", createSliderSpin(m_gScaleSlider, m_gScaleSpin, 0.1, 5.0, 0.01));
    scaleForm->addRow("Blue Scale:", createSliderSpin(m_bScaleSlider, m_bScaleSpin, 0.1, 5.0, 0.01));
    manualLayout->addWidget(scaleGroup);

    QHBoxLayout* manualBtns = new QHBoxLayout();
    m_sampleBgBtn = new QPushButton("Sample Background Neutralization", manualTab);
    m_resetGainsBtn = new QPushButton("Reset Gains to 1.0", manualTab);
    manualBtns->addWidget(m_sampleBgBtn);
    manualBtns->addWidget(m_resetGainsBtn);
    manualLayout->addLayout(manualBtns);

    m_tabWidget->addTab(manualTab, "Manual");

    mainLayout->addWidget(m_tabWidget);

    // Bottom Options & Action Bar
    QHBoxLayout* optionsLayout = new QHBoxLayout();
    m_preserveBgChk = new QCheckBox("Preserve Background Median Level", this);
    m_preserveBgChk->setChecked(true);
    m_preserveBgChk->setToolTip("Restores the original sky background median after color balancing so the background is not subtracted to zero.");
    optionsLayout->addWidget(m_preserveBgChk);
    optionsLayout->addStretch(1);

    m_previewChk = new QCheckBox("Live Preview", this);
    m_previewChk->setChecked(true);
    optionsLayout->addWidget(m_previewChk);
    mainLayout->addLayout(optionsLayout);

    QHBoxLayout* bottomLayout = new QHBoxLayout();
    bottomLayout->addStretch(1);

    QPushButton* resetBtn = new QPushButton("Reset", this);
    m_applyBtn = new QPushButton("Apply", this);
    m_applyBtn->setDefault(true);
    m_applyBtn->setObjectName("primaryButton");
    m_applyBtn->setStyleSheet(
        "QPushButton#primaryButton { background-color: #2b5b84; color: #ffffff; font-weight: bold; border: 1px solid #3b6b94; border-radius: 3px; padding: 5px 14px; }"
        "QPushButton#primaryButton:hover { background-color: #3b6b94; }"
        "QPushButton#primaryButton:disabled { background-color: #1a1a1a; color: #555555; border: 1px solid #2c2c2c; }"
    );

    bottomLayout->addWidget(resetBtn);
    bottomLayout->addWidget(m_applyBtn);

    mainLayout->addLayout(bottomLayout);

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(15);
    connect(m_previewTimer, &QTimer::timeout, this, &ColorCalibrationDialog::updatePreview);

    // Connect slider & spinbox sync
    auto setupSync = [this](QSlider* slider, QDoubleSpinBox* spin, double minVal, double maxVal, double& targetVal) {
        connect(slider, &QSlider::valueChanged, this, [this, slider, spin, minVal, maxVal, &targetVal](int val) {
            if (m_ignoreUiUpdates) return;
            m_ignoreUiUpdates = true;
            double norm = val / 10000.0;
            targetVal = minVal + norm * (maxVal - minVal);
            spin->setValue(targetVal);
            m_ignoreUiUpdates = false;
            if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
                m_previewTimer->start(15);
            }
        });

        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, slider, spin, minVal, maxVal, &targetVal](double val) {
            if (m_ignoreUiUpdates) return;
            m_ignoreUiUpdates = true;
            targetVal = val;
            double norm = (val - minVal) / (maxVal - minVal);
            slider->setValue(static_cast<int>(std::clamp(norm, 0.0, 1.0) * 10000));
            m_ignoreUiUpdates = false;
            if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
                m_previewTimer->start(15);
            }
        });
    };

    setupSync(m_rShiftSlider, m_rShiftSpin, -0.5, 0.5, m_rShift);
    setupSync(m_gShiftSlider, m_gShiftSpin, -0.5, 0.5, m_gShift);
    setupSync(m_bShiftSlider, m_bShiftSpin, -0.5, 0.5, m_bShift);

    setupSync(m_rScaleSlider, m_rScaleSpin, 0.1, 5.0, m_rScale);
    setupSync(m_gScaleSlider, m_gScaleSpin, 0.1, 5.0, m_gScale);
    setupSync(m_bScaleSlider, m_bScaleSpin, 0.1, 5.0, m_bScale);

    auto updateCalcStates = [this]() {
        updateCalculateButtonStates();
    };
    connect(m_autoBgCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_autoWbCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_autoMinSnrSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, updateCalcStates);
    connect(m_autoMaxStarsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, updateCalcStates);

    connect(m_catalogCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_photoMatchRadiusSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, updateCalcStates);
    connect(m_photoMaxCatalogStarsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, updateCalcStates);
    connect(m_photoMaxImgStarsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, updateCalcStates);
    connect(m_photoMinMagSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, updateCalcStates);
    connect(m_photoMaxMagSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, updateCalcStates);

    connect(m_spectralCatalogCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralMatchRadiusSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, updateCalcStates);
    connect(m_spectralMaxCatalogStarsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, updateCalcStates);
    connect(m_spectralMaxImgStarsSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, updateCalcStates);
    connect(m_spectralMinMagSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, updateCalcStates);
    connect(m_spectralMaxMagSpin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, updateCalcStates);
    connect(m_spectralModeCombo, &QComboBox::currentIndexChanged, this, &ColorCalibrationDialog::onSpectralModeChanged);
    connect(m_spectralAutoDetectBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onAutoDetectSpccEquipmentClicked);
    connect(m_spectralSensorCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralOscFilterCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralOscLpfCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralMonoSensorCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralFilterCombo, &QComboBox::currentIndexChanged, this, [this]() {
        if (m_ignoreUiUpdates) return;
        std::string setModel = m_spectralFilterCombo->currentData().toString().toStdString();
        SirilSpccDatabase db = SirilSpccDatabase::load();
        if (const auto* fSet = db.findMonoFilterSet(setModel)) {
            m_ignoreUiUpdates = true;
            auto selectByData = [](QComboBox* cb, const std::string& val) {
                int idx = cb->findData(QString::fromStdString(val));
                if (idx >= 0) cb->setCurrentIndex(idx);
            };
            selectByData(m_spectralMonoRCombo, fSet->redFilterId);
            selectByData(m_spectralMonoGCombo, fSet->greenFilterId);
            selectByData(m_spectralMonoBCombo, fSet->blueFilterId);
            m_ignoreUiUpdates = false;
        }
        updateCalculateButtonStates();
    });
    connect(m_spectralMonoRCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralMonoGCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralMonoBCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);
    connect(m_spectralWhiteRefCombo, &QComboBox::currentIndexChanged, this, updateCalcStates);

    connect(m_previewChk, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked && m_previewChk->isEnabled()) {
            updatePreview();
        } else {
            clearPreview();
        }
    });

    connect(m_preserveBgChk, &QCheckBox::toggled, this, [this]() {
        if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
            m_previewTimer->start(15);
        }
    });

    connect(m_calcAutoBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onCalculateAutoClicked);
    connect(m_calcPhotoBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onCalculatePhotometricClicked);
    connect(m_calcSpectralBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onCalculateSpectralClicked);
    connect(m_platesolveBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onPlatesolveClicked);
    connect(m_sampleBgBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onSampleBackgroundClicked);
    connect(m_resetGainsBtn, &QPushButton::clicked, this, [this]() {
        m_rScale = 1.0; m_gScale = 1.0; m_bScale = 1.0;
        syncUiFromValues();
        if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
            m_previewTimer->start(15);
        }
    });

    connect(m_tabWidget, &QTabWidget::currentChanged, this, [this](int index) {
        m_modeIndex = index;
        if (index == 0) { // Automatic
            if (m_hasCalculatedAuto) {
                m_rShift = m_calcAutoRShift; m_gShift = m_calcAutoGShift; m_bShift = m_calcAutoBShift;
                m_rScale = m_calcAutoRScale; m_gScale = m_calcAutoGScale; m_bScale = m_calcAutoBScale;
                syncUiFromValues();
                updateApplyButtonState();
                if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
                    m_previewTimer->start(15);
                }
            } else {
                updateApplyButtonState();
                clearPreview();
            }
        } else if (index == 1) { // Photometric
            if (m_hasCalculatedPhoto) {
                m_rShift = m_calcPhotoRShift; m_gShift = m_calcPhotoGShift; m_bShift = m_calcPhotoBShift;
                m_rScale = m_calcPhotoRScale; m_gScale = m_calcPhotoGScale; m_bScale = m_calcPhotoBScale;
                syncUiFromValues();
                updateApplyButtonState();
                if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
                    m_previewTimer->start(15);
                }
            } else {
                updateApplyButtonState();
                clearPreview();
            }
        } else if (index == 2) { // Spectral
            if (m_hasCalculatedSpectral) {
                m_rShift = m_calcSpectralRShift; m_gShift = m_calcSpectralGShift; m_bShift = m_calcSpectralBShift;
                m_rScale = m_calcSpectralRScale; m_gScale = m_calcSpectralGScale; m_bScale = m_calcSpectralBScale;
                syncUiFromValues();
                updateApplyButtonState();
                if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
                    m_previewTimer->start(15);
                }
            } else {
                updateApplyButtonState();
                clearPreview();
            }
        } else if (index == 3) { // Manual
            syncUiFromValues();
            updateApplyButtonState();
            if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
                m_previewTimer->start(15);
            }
        }
    });

    connect(m_applyBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onApplyClicked);
    connect(resetBtn, &QPushButton::clicked, this, &ColorCalibrationDialog::onResetClicked);

    refreshWorkspaceElements();
    syncUiFromValues();
    updateCalculateButtonStates();
    updateApplyButtonState();
}

ColorCalibrationDialog::~ColorCalibrationDialog() {
    cancelRunningCalculation();
    joinCalcThread();
    clearPreview();
}

void ColorCalibrationDialog::joinCalcThread() {
    if (m_calcThread.joinable()) {
        m_calcThread.join();
    }
}

void ColorCalibrationDialog::cancelRunningCalculation() {
    if (m_calcRunning.load()) {
        m_calcCancel.store(true);
        QPushButton* activeBtn = (m_calcActiveMode == 0) ? m_calcAutoBtn
                               : (m_calcActiveMode == 1) ? m_calcPhotoBtn
                               : (m_calcActiveMode == 2) ? m_calcSpectralBtn
                               : nullptr;
        if (activeBtn) {
            activeBtn->setText("Cancelling...");
            activeBtn->setEnabled(false);
        }
    }
}

void ColorCalibrationDialog::setCalculationBusy(bool busy, int modeIdx) {
    m_calcRunning.store(busy);
    m_calcActiveMode = busy ? modeIdx : -1;

    static const QString kNormalStyle = "font-weight: bold; padding: 6px;";
    static const QString kCancelStyle = "font-weight: bold; padding: 6px; background-color: #8b2e2e; color: #ffffff;";

    if (m_calcAutoBtn) {
        if (busy && modeIdx == 0) {
            m_calcAutoBtn->setText("Cancel Calculation");
            m_calcAutoBtn->setStyleSheet(kCancelStyle);
            m_calcAutoBtn->setEnabled(true);
        } else {
            m_calcAutoBtn->setText("Calculate Automatic Calibration");
            m_calcAutoBtn->setStyleSheet(kNormalStyle);
        }
    }
    if (m_calcPhotoBtn) {
        if (busy && modeIdx == 1) {
            m_calcPhotoBtn->setText("Cancel Calculation");
            m_calcPhotoBtn->setStyleSheet(kCancelStyle);
            m_calcPhotoBtn->setEnabled(true);
        } else {
            m_calcPhotoBtn->setText("Calculate Photometric Calibration");
            m_calcPhotoBtn->setStyleSheet(kNormalStyle);
        }
    }
    if (m_calcSpectralBtn) {
        if (busy && modeIdx == 2) {
            m_calcSpectralBtn->setText("Cancel Calculation");
            m_calcSpectralBtn->setStyleSheet(kCancelStyle);
            m_calcSpectralBtn->setEnabled(true);
        } else {
            m_calcSpectralBtn->setText("Calculate Spectral Calibration (SPCC)");
            m_calcSpectralBtn->setStyleSheet(kNormalStyle);
        }
    }

    updateCalculateButtonStates();
    updateApplyButtonState();
}

void ColorCalibrationDialog::updateApplyButtonState() {
    if (!m_applyBtn || !m_previewChk) return;
    if (m_calcRunning.load()) {
        m_applyBtn->setEnabled(false);
        m_previewChk->setEnabled(false);
        return;
    }
    int mode = m_tabWidget ? m_tabWidget->currentIndex() : 0;

    if (mode == 3) { // Manual
        m_applyBtn->setEnabled(true);
        m_previewChk->setEnabled(true);
    } else if (mode == 0) { // Automatic
        m_applyBtn->setEnabled(m_hasCalculatedAuto);
        m_previewChk->setEnabled(m_hasCalculatedAuto);
    } else if (mode == 1) { // Photometric
        m_applyBtn->setEnabled(m_hasCalculatedPhoto);
        m_previewChk->setEnabled(m_hasCalculatedPhoto);
    } else if (mode == 2) { // Spectral
        m_applyBtn->setEnabled(m_hasCalculatedSpectral);
        m_previewChk->setEnabled(m_hasCalculatedSpectral);
    }
}

void ColorCalibrationDialog::updateCalculateButtonStates() {
    if (!m_calcAutoBtn || !m_calcPhotoBtn || !m_calcSpectralBtn) return;
    if (m_calcRunning.load()) {
        m_calcAutoBtn->setEnabled(m_calcActiveMode == 0 && !m_calcCancel.load());
        m_calcPhotoBtn->setEnabled(m_calcActiveMode == 1 && !m_calcCancel.load());
        m_calcSpectralBtn->setEnabled(m_calcActiveMode == 2 && !m_calcCancel.load());
        return;
    }
    WorkspaceImageWindow* win = getActiveImageWindow();
    bool hasTarget = (win != nullptr);

    m_calcAutoBtn->setEnabled(hasTarget);
    m_calcPhotoBtn->setEnabled(hasTarget);
    m_calcSpectralBtn->setEnabled(hasTarget);
}

void ColorCalibrationDialog::showPccResultsWindow() {
    if (!m_hasCalculatedPhoto && !m_hasCalculatedSpectral) return;
    WorkspaceArea* area = findWorkspaceArea();
    if (!area) return;

    if (m_pccResultsSub) {
        m_pccResultsSub->close();
    }

    WorkspaceImageWindow* win = getActiveImageWindow();
    std::string targetName = win ? win->name().toStdString() : "";
    bool isSpectral = (m_tabWidget && m_tabWidget->currentIndex() == 2);
    std::string catalogName = isSpectral ? m_spectralCatalogCombo->currentText().toStdString() : m_catalogCombo->currentText().toStdString();

    auto* resultsWidget = new PCCResultsWindow();
    resultsWidget->setResults(m_pccStarMatches,
                              m_rShift, m_gShift, m_bShift,
                              m_rScale, m_gScale, m_bScale,
                              catalogName, targetName, isSpectral,
                              isSpectral ? &m_spccDiagnostics : nullptr);

    QMdiSubWindow* sub = area->addSubWindow(resultsWidget, MdiLayer::Informational);
    sub->setWindowTitle(isSpectral ? "SPCC Results" : "PCC Results");
    sub->setAttribute(Qt::WA_DeleteOnClose);
    sub->resize(740, isSpectral ? 680 : 580);
    sub->show();
    sub->raise();
    m_pccResultsSub = sub;
}

void ColorCalibrationDialog::invalidateCalculatedSolutions() {
    m_hasCalculatedAuto = false;
    m_hasCalculatedPhoto = false;
    m_hasCalculatedSpectral = false;
    m_calcAutoValid = false;
    m_calcPhotoValid = false;
    m_calcSpectralValid = false;
}

void ColorCalibrationDialog::refreshWorkspaceElements() {
    updateWcsStatus();
    updateCalculateButtonStates();
    updateApplyButtonState();
    if (isVisible() && m_previewChk->isChecked() && m_previewChk->isEnabled()) {
        m_previewTimer->start(15);
    }
}

void ColorCalibrationDialog::onActiveSubWindowChanged(QMdiSubWindow* window) {
    if (!window) return;

    auto imgWin = qobject_cast<WorkspaceImageWindow*>(window->widget());
    if (!imgWin) return;

    if (m_currentTrackedSub == window) return;

    if (imgWin->hasPreviewActive() && (!m_previewChk || !m_previewChk->isChecked())) {
        return;
    }

    if (m_currentTrackedSub) {
        if (auto oldWin = qobject_cast<WorkspaceImageWindow*>(m_currentTrackedSub->widget())) {
            disconnect(oldWin, &WorkspaceImageWindow::imageUpdated, this, &ColorCalibrationDialog::refreshWorkspaceElements);
        }
    }

    clearPreview();
    invalidateCalculatedSolutions();
    m_currentTrackedSub = window;

    if (m_currentTrackedSub) {
        if (auto newWin = qobject_cast<WorkspaceImageWindow*>(m_currentTrackedSub->widget())) {
            connect(newWin, &WorkspaceImageWindow::imageUpdated, this, &ColorCalibrationDialog::refreshWorkspaceElements, Qt::UniqueConnection);
        }
    }

    updateWcsStatus();
    updateCalculateButtonStates();
    updateApplyButtonState();
    if (isVisible() && m_previewChk->isChecked() && m_previewChk->isEnabled()) {
        m_previewTimer->start(15);
    }
}

void ColorCalibrationDialog::updateWcsStatus() {
    auto setStatus = [this](const QString& text, const QString& style) {
        if (m_wcsStatusLabel) {
            m_wcsStatusLabel->setText(text);
            m_wcsStatusLabel->setStyleSheet(style);
        }
        if (m_specWcsStatusLabel) {
            m_specWcsStatusLabel->setText(text);
            m_specWcsStatusLabel->setStyleSheet(style);
        }
    };

    WorkspaceImageWindow* win = getActiveImageWindow();
    if (!win) {
        setStatus("WCS: No Active Image", "color: #aaaaaa; font-weight: bold;");
        return;
    }

    std::string name = win->name().toStdString();
    if (name.empty() || !m_workspace.contains(name)) {
        setStatus("WCS: Target Not In Workspace", "color: #aaaaaa; font-weight: bold;");
        return;
    }

    auto elem = m_workspace.getElement(name);
    if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto img = std::get<RGBImagePtr>(elem);
        ImageMetadata meta = img->metadata();
        if (meta.wcsSolved) {
            setStatus(QString("WCS Solved (RA: %1 deg, Dec: %2 deg)")
                      .arg(meta.wcsRaCenter, 0, 'f', 3)
                      .arg(meta.wcsDecCenter, 0, 'f', 3),
                      "color: #4caf50; font-weight: bold;");
        } else {
            setStatus("WCS: Not Solved (Platesolving Required)", "color: #ff9800; font-weight: bold;");
        }
    } else {
        setStatus("WCS: Requires 3-Channel RGB Image", "color: #ff9800; font-weight: bold;");
    }
}

void ColorCalibrationDialog::populateSpccEquipmentCombos() {
    m_ignoreUiUpdates = true;
    SirilSpccDatabase db = SirilSpccDatabase::load();

    auto fmtTooltip = [](const SpccEntryMeta& m, const SpectralCurve& c) {
        QString tip;
        if (!m.manufacturer.empty()) tip += "Manufacturer: " + QString::fromStdString(m.manufacturer) + "\n";
        if (m.dataQualityMarker > 0) tip += QString("Quality Marker: %1/5\n").arg(m.dataQualityMarker);
        if (c.isValid()) {
            tip += QString("Wavelength: %1\u2013%2 nm (eff. %3 nm)\n")
                       .arg(c.minLambdaNm(), 0, 'f', 0)
                       .arg(c.maxLambdaNm(), 0, 'f', 0)
                       .arg(c.effectiveWavelengthNm(), 0, 'f', 1);
        }
        if (!m.comment.empty()) tip += QString::fromStdString(m.comment) + "\n";
        if (!m.dataSource.empty()) tip += "Source: " + QString::fromStdString(m.dataSource);
        return tip.trimmed();
    };

    // OSC Sensors
    m_spectralSensorCombo->clear();
    if (!db.oscSensors().empty()) {
        for (const auto& s : db.oscSensors()) {
            int idx = m_spectralSensorCombo->count();
            m_spectralSensorCombo->addItem(QString::fromStdString(s.displayName()),
                                           QString::fromStdString(s.id()));
            m_spectralSensorCombo->setItemData(idx, fmtTooltip(s.meta, s.green), Qt::ToolTipRole);
        }
        if (auto* def = db.findOscSensor("imx571")) {
            int idx = m_spectralSensorCombo->findData(QString::fromStdString(def->id()));
            if (idx >= 0) m_spectralSensorCombo->setCurrentIndex(idx);
        }
    } else {
        m_spectralSensorCombo->addItem("Sony IMX571 / IMX455 (Analytic Fallback)", "imx571");
        m_spectralSensorCombo->addItem("Sony IMX294 / IMX071 (Analytic Fallback)", "imx294");
        m_spectralSensorCombo->addItem("KAF-8300 (Analytic Fallback)", "kaf8300");
        m_spectralSensorCombo->addItem("Ideal Flat Response", "flat");
    }

    // OSC Filters
    m_spectralOscFilterCombo->clear();
    m_spectralOscFilterCombo->addItem("None (No Filter)", "");
    for (const auto& f : db.oscFilters()) {
        int idx = m_spectralOscFilterCombo->count();
        m_spectralOscFilterCombo->addItem(QString::fromStdString(f.displayName()),
                                          QString::fromStdString(f.id()));
        m_spectralOscFilterCombo->setItemData(idx, fmtTooltip(f.meta, f.transmission), Qt::ToolTipRole);
    }

    // OSC LPFs (DSLR blocking filters)
    m_spectralOscLpfCombo->clear();
    m_spectralOscLpfCombo->addItem("None / Full Spectrum", "");
    for (const auto& f : db.oscLpfs()) {
        int idx = m_spectralOscLpfCombo->count();
        m_spectralOscLpfCombo->addItem(QString::fromStdString(f.displayName()),
                                       QString::fromStdString(f.id()));
        m_spectralOscLpfCombo->setItemData(idx, fmtTooltip(f.meta, f.transmission), Qt::ToolTipRole);
    }

    // Mono Sensors
    m_spectralMonoSensorCombo->clear();
    if (!db.monoSensors().empty()) {
        for (const auto& s : db.monoSensors()) {
            int idx = m_spectralMonoSensorCombo->count();
            m_spectralMonoSensorCombo->addItem(QString::fromStdString(s.displayName()),
                                               QString::fromStdString(s.id()));
            m_spectralMonoSensorCombo->setItemData(idx, fmtTooltip(s.meta, s.qe), Qt::ToolTipRole);
        }
        if (auto* def = db.findMonoSensor("imx571")) {
            int idx = m_spectralMonoSensorCombo->findData(QString::fromStdString(def->id()));
            if (idx >= 0) m_spectralMonoSensorCombo->setCurrentIndex(idx);
        }
    } else {
        m_spectralMonoSensorCombo->addItem("Sony IMX571 / IMX455 (Analytic Fallback)", "imx571");
        m_spectralMonoSensorCombo->addItem("Sony IMX294 / IMX071 (Analytic Fallback)", "imx294");
        m_spectralMonoSensorCombo->addItem("KAF-8300 (Analytic Fallback)", "kaf8300");
        m_spectralMonoSensorCombo->addItem("Ideal Flat Response", "flat");
    }

    // Mono Filter Sets & Individual R/G/B Filters
    m_spectralFilterCombo->clear();
    m_spectralMonoRCombo->clear();
    m_spectralMonoGCombo->clear();
    m_spectralMonoBCombo->clear();
    if (!db.monoFilterSets().empty()) {
        for (const auto& set : db.monoFilterSets()) {
            m_spectralFilterCombo->addItem(QString::fromStdString(set.model),
                                           QString::fromStdString(set.model));
        }
        for (const auto& f : db.monoFilters()) {
            QString lbl = QString::fromStdString(f.displayName());
            QString id  = QString::fromStdString(f.id());
            QString tip = fmtTooltip(f.meta, f.transmission);
            if (f.channel == "RED") {
                int idx = m_spectralMonoRCombo->count();
                m_spectralMonoRCombo->addItem(lbl, id);
                m_spectralMonoRCombo->setItemData(idx, tip, Qt::ToolTipRole);
            } else if (f.channel == "GREEN") {
                int idx = m_spectralMonoGCombo->count();
                m_spectralMonoGCombo->addItem(lbl, id);
                m_spectralMonoGCombo->setItemData(idx, tip, Qt::ToolTipRole);
            } else if (f.channel == "BLUE") {
                int idx = m_spectralMonoBCombo->count();
                m_spectralMonoBCombo->addItem(lbl, id);
                m_spectralMonoBCombo->setItemData(idx, tip, Qt::ToolTipRole);
            }
        }
        if (const auto* defSet = db.findMonoFilterSet("baader")) {
            int idx = m_spectralFilterCombo->findData(QString::fromStdString(defSet->model));
            if (idx >= 0) m_spectralFilterCombo->setCurrentIndex(idx);
            int rIdx = m_spectralMonoRCombo->findData(QString::fromStdString(defSet->redFilterId));
            int gIdx = m_spectralMonoGCombo->findData(QString::fromStdString(defSet->greenFilterId));
            int bIdx = m_spectralMonoBCombo->findData(QString::fromStdString(defSet->blueFilterId));
            if (rIdx >= 0) m_spectralMonoRCombo->setCurrentIndex(rIdx);
            if (gIdx >= 0) m_spectralMonoGCombo->setCurrentIndex(gIdx);
            if (bIdx >= 0) m_spectralMonoBCombo->setCurrentIndex(bIdx);
        }
    } else {
        m_spectralFilterCombo->addItem("Baader LRGB (Analytic Fallback)", "baader_lrgb");
        m_spectralFilterCombo->addItem("Astrodon LRGB (Analytic Fallback)", "astrodon_lrgb");
        m_spectralFilterCombo->addItem("Optolong LRGB (Analytic Fallback)", "optolong_lrgb");
        m_spectralFilterCombo->addItem("ZWO LRGB (Analytic Fallback)", "zwo_lrgb");
        m_spectralFilterCombo->addItem("Antlia LRGB (Analytic Fallback)", "antlia_lrgb");
        m_spectralFilterCombo->addItem("Ideal Square / Boxcar", "boxcar");
        m_spectralMonoRCombo->addItem("(From Filter Set)", "");
        m_spectralMonoGCombo->addItem("(From Filter Set)", "");
        m_spectralMonoBCombo->addItem("(From Filter Set)", "");
    }

    // White Reference SEDs
    m_spectralWhiteRefCombo->clear();
    if (!db.whiteRefs().empty()) {
        for (const auto& w : db.whiteRefs()) {
            int idx = m_spectralWhiteRefCombo->count();
            m_spectralWhiteRefCombo->addItem(QString::fromStdString(w.displayName()),
                                             QString::fromStdString(w.id()));
            m_spectralWhiteRefCombo->setItemData(idx, fmtTooltip(w.meta, w.sed), Qt::ToolTipRole);
        }
    } else {
        m_spectralWhiteRefCombo->addItem("Average Spiral Galaxy (Analytic Fallback)", "avg_spiral");
        m_spectralWhiteRefCombo->addItem("G2V Star (Analytic Fallback)", "g2v");
        m_spectralWhiteRefCombo->addItem("Ideal Equal Energy SED", "equal_energy");
    }

    // Siril Database Status & Explicit Credit
    if (db.hasSirilData()) {
        m_spectralDbCreditLabel->setText(
            QString("Siril SPCC DB active (%1 OSC / %2 Mono sensors, %3 OSC / %4 Mono filters, %5 White Refs). "
                    "Equipment & Gaia DR3 XP datasets credited to the Siril team (siril.org, GPLv3).")
                .arg(db.oscSensors().size())
                .arg(db.monoSensors().size())
                .arg(db.oscFilters().size() + db.oscLpfs().size())
                .arg(db.monoFilters().size())
                .arg(db.whiteRefs().size()));
    } else {
        m_spectralDbCreditLabel->setText(
            "Siril SPCC DB not configured (using analytic fallbacks). Configure under File -> Preferences -> Catalogs. "
            "Datasets produced by the Siril team (siril.org, GPLv3).");
    }

    m_ignoreUiUpdates = false;
}

void ColorCalibrationDialog::updateSpccModeVisibility() {
    bool isOsc = (m_spectralModeCombo && m_spectralModeCombo->currentData().toString() == "osc");
    if (m_oscEquipGroup) m_oscEquipGroup->setVisible(isOsc);
    if (m_monoEquipGroup) m_monoEquipGroup->setVisible(!isOsc);
}

void ColorCalibrationDialog::onSpectralModeChanged() {
    updateSpccModeVisibility();
    updateCalculateButtonStates();
}

void ColorCalibrationDialog::onAutoDetectSpccEquipmentClicked() {
    WorkspaceImageWindow* win = getActiveImageWindow();
    if (!win) return;

    std::string name = win->name().toStdString();
    if (!m_workspace.contains(name)) return;

    auto elem = m_workspace.getElement(name);
    if (!std::holds_alternative<RGBImagePtr>(elem)) return;

    auto img = std::get<RGBImagePtr>(elem);
    SirilSpccDatabase db = SirilSpccDatabase::load();
    SpccEquipmentMatch match = db.matchFromMetadata(img->metadata());

    m_ignoreUiUpdates = true;
    int modeIdx = m_spectralModeCombo->findData(QString::fromStdString(match.mode));
    if (modeIdx >= 0) m_spectralModeCombo->setCurrentIndex(modeIdx);
    updateSpccModeVisibility();

    auto selectData = [](QComboBox* cb, const std::string& id) {
        if (id.empty()) return;
        int idx = cb->findData(QString::fromStdString(id));
        if (idx >= 0) cb->setCurrentIndex(idx);
    };

    if (match.mode == "osc") {
        selectData(m_spectralSensorCombo, match.sensorId);
        selectData(m_spectralOscFilterCombo, match.oscFilterId);
        selectData(m_spectralOscLpfCombo, match.oscLpfId);
    } else {
        selectData(m_spectralMonoSensorCombo, match.sensorId);
        selectData(m_spectralFilterCombo, match.monoFilterSetModel);
        selectData(m_spectralMonoRCombo, match.monoRFilterId);
        selectData(m_spectralMonoGCombo, match.monoGFilterId);
        selectData(m_spectralMonoBCombo, match.monoBFilterId);
    }
    m_ignoreUiUpdates = false;

    m_spectralStatusLabel->setText(
        QString("Auto-detected (%1): %2")
            .arg(match.mode == "osc" ? "OSC" : "Mono")
            .arg(QString::fromStdString(match.matchReason)));
    m_spectralStatusLabel->setStyleSheet("color: #88c0f0;");
    updateCalculateButtonStates();
}

void ColorCalibrationDialog::syncUiFromValues() {
    m_ignoreUiUpdates = true;

    auto updatePair = [this](QSlider* slider, QDoubleSpinBox* spin, double minVal, double maxVal, double val) {
        spin->setValue(val);
        double norm = (val - minVal) / (maxVal - minVal);
        slider->setValue(static_cast<int>(std::clamp(norm, 0.0, 1.0) * 10000));
    };

    updatePair(m_rShiftSlider, m_rShiftSpin, -0.5, 0.5, m_rShift);
    updatePair(m_gShiftSlider, m_gShiftSpin, -0.5, 0.5, m_gShift);
    updatePair(m_bShiftSlider, m_bShiftSpin, -0.5, 0.5, m_bShift);

    updatePair(m_rScaleSlider, m_rScaleSpin, 0.1, 5.0, m_rScale);
    updatePair(m_gScaleSlider, m_gScaleSpin, 0.1, 5.0, m_gScale);
    updatePair(m_bScaleSlider, m_bScaleSpin, 0.1, 5.0, m_bScale);

    m_ignoreUiUpdates = false;
}

void ColorCalibrationDialog::onCalculateAutoClicked() {
    if (m_calcRunning.load()) {
        if (m_calcActiveMode == 0) cancelRunningCalculation();
        return;
    }

    WorkspaceImageWindow* win = getActiveImageWindow();
    if (!win) {
        m_autoStatusLabel->setText("No active workspace window selected.");
        m_autoStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
        m_hasCalculatedAuto = false;
        m_calcAutoValid = false;
        updateCalculateButtonStates();
        updateApplyButtonState();
        emit calculationFinished(false);
        return;
    }

    std::string name = win->name().toStdString();
    if (!m_workspace.contains(name)) { emit calculationFinished(false); return; }

    auto elem = m_workspace.getElement(name);
    if (!std::holds_alternative<RGBImagePtr>(elem)) {
        m_autoStatusLabel->setText("Color Calibration requires an RGB Image.");
        m_autoStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
        m_hasCalculatedAuto = false;
        m_calcAutoValid = false;
        updateCalculateButtonStates();
        updateApplyButtonState();
        emit calculationFinished(false);
        return;
    }

    auto img = std::get<RGBImagePtr>(elem);
    std::string bgMethod = m_autoBgCombo->currentData().toString().toStdString();
    std::string wbMethod = m_autoWbCombo->currentData().toString().toStdString();
    double minSnr = m_autoMinSnrSpin->value();
    int maxStars = m_autoMaxStarsSpin->value();

    joinCalcThread();
    m_calcCancel.store(false);
    setCalculationBusy(true, 0);
    m_autoStatusLabel->setText("Calculating automatic color calibration...");
    m_autoStatusLabel->setStyleSheet("color: #88c0f0;");

    QPointer<ColorCalibrationDialog> self(this);
    m_calcThread = std::thread([this, self, img, bgMethod, wbMethod, minSnr, maxStars]() {
        double rSh = 0.0, gSh = 0.0, bSh = 0.0;
        double rSc = 1.0, gSc = 1.0, bSc = 1.0;

        auto statusCb = [self](const std::string& msg) {
            QString qMsg = QString::fromStdString(msg);
            QMetaObject::invokeMethod(self, [self, qMsg]() {
                if (self && self->m_autoStatusLabel) {
                    self->m_autoStatusLabel->setText(qMsg);
                }
            }, Qt::QueuedConnection);
        };

        bool ok = ColorCalibrationAlgorithm::computeAutomaticCalibration(
            img, rSh, gSh, bSh, rSc, gSc, bSc, bgMethod, wbMethod, minSnr, maxStars,
            &m_calcCancel, statusCb);
        bool cancelled = m_calcCancel.load();

        QMetaObject::invokeMethod(self, [self, ok, cancelled, rSh, gSh, bSh, rSc, gSc, bSc,
                                         bgMethod, wbMethod, minSnr, maxStars]() {
            if (!self) return;
            self->setCalculationBusy(false);
            if (cancelled) {
                self->m_autoStatusLabel->setText("Automatic calibration cancelled.");
                self->m_autoStatusLabel->setStyleSheet("color: #ff9800; font-weight: bold;");
                emit self->calculationFinished(false);
                return;
            }
            if (ok) {
                self->m_rShift = rSh; self->m_gShift = gSh; self->m_bShift = bSh;
                self->m_rScale = rSc; self->m_gScale = gSc; self->m_bScale = bSc;
                self->m_calcAutoRShift = rSh; self->m_calcAutoGShift = gSh; self->m_calcAutoBShift = bSh;
                self->m_calcAutoRScale = rSc; self->m_calcAutoGScale = gSc; self->m_calcAutoBScale = bSc;
                self->syncUiFromValues();
                self->m_autoStatusLabel->setText(QString("Calculated Offsets (R: %1, G: %2, B: %3) | Gains (R: %4, B: %5)")
                                           .arg(rSh, 0, 'f', 4)
                                           .arg(gSh, 0, 'f', 4)
                                           .arg(bSh, 0, 'f', 4)
                                           .arg(rSc, 0, 'f', 4)
                                           .arg(bSc, 0, 'f', 4));
                self->m_autoStatusLabel->setStyleSheet("color: #4caf50; font-weight: bold;");
                self->m_hasCalculatedAuto = true;
                self->m_calcAutoValid = true;
                self->m_calcAutoBgMethod = bgMethod;
                self->m_calcAutoWbMethod = wbMethod;
                self->m_calcAutoMinSnr = minSnr;
                self->m_calcAutoMaxStars = maxStars;
                self->updateCalculateButtonStates();
                self->updateApplyButtonState();
                if (self->isVisible() && self->m_previewChk->isEnabled()) {
                    self->m_previewChk->blockSignals(true);
                    self->m_previewChk->setChecked(true);
                    self->m_previewChk->blockSignals(false);
                    self->m_previewTimer->start(15);
                }
                emit self->calculationFinished(true);
            } else {
                self->m_autoStatusLabel->setText("Failed to calculate automatic color calibration (No stars detected).");
                self->m_autoStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
                self->m_hasCalculatedAuto = false;
                self->m_calcAutoValid = false;
                self->updateCalculateButtonStates();
                self->updateApplyButtonState();
                emit self->calculationFinished(false);
            }
        }, Qt::QueuedConnection);
    });
}

void ColorCalibrationDialog::onCalculatePhotometricClicked() {
    if (m_calcRunning.load()) {
        if (m_calcActiveMode == 1) cancelRunningCalculation();
        return;
    }

    WorkspaceImageWindow* win = getActiveImageWindow();
    if (!win) {
        m_photoStatusLabel->setText("No active workspace window selected.");
        m_photoStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
        m_hasCalculatedPhoto = false;
        m_calcPhotoValid = false;
        updateCalculateButtonStates();
        updateApplyButtonState();
        emit calculationFinished(false);
        return;
    }

    std::string name = win->name().toStdString();
    if (!m_workspace.contains(name)) { emit calculationFinished(false); return; }

    auto elem = m_workspace.getElement(name);
    if (!std::holds_alternative<RGBImagePtr>(elem)) {
        m_photoStatusLabel->setText("Color Calibration requires an RGB Image.");
        m_photoStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
        m_hasCalculatedPhoto = false;
        m_calcPhotoValid = false;
        updateCalculateButtonStates();
        updateApplyButtonState();
        emit calculationFinished(false);
        return;
    }

    auto img = std::get<RGBImagePtr>(elem);
    std::string catalog = m_catalogCombo->currentData().toString().toStdString();
    double matchRadius = m_photoMatchRadiusSpin->value();
    int maxCatalogStars = m_photoMaxCatalogStarsSpin->value();
    int maxImgStars = m_photoMaxImgStarsSpin->value();
    double minMag = m_photoMinMagSpin->value();
    double maxMag = m_photoMaxMagSpin->value();

    joinCalcThread();
    m_calcCancel.store(false);
    setCalculationBusy(true, 1);
    m_photoStatusLabel->setText("Starting photometric calibration...");
    m_photoStatusLabel->setStyleSheet("color: #88c0f0;");

    QPointer<ColorCalibrationDialog> self(this);
    m_calcThread = std::thread([this, self, img, catalog, matchRadius, maxCatalogStars, maxImgStars, minMag, maxMag]() {
        double rSh = 0.0, gSh = 0.0, bSh = 0.0;
        double rSc = 1.0, gSc = 1.0, bSc = 1.0;
        std::string infoMsg;
        std::vector<PCCStarMatch> matches;

        auto statusCb = [self](const std::string& msg) {
            QString qMsg = QString::fromStdString(msg);
            QMetaObject::invokeMethod(self, [self, qMsg]() {
                if (self && self->m_photoStatusLabel) {
                    self->m_photoStatusLabel->setText(qMsg);
                }
            }, Qt::QueuedConnection);
        };

        bool ok = ColorCalibrationAlgorithm::computePhotometricCalibration(
            img, rSh, gSh, bSh, rSc, gSc, bSc, infoMsg, catalog, "",
            matchRadius, maxCatalogStars, maxImgStars, minMag, maxMag,
            &matches, &m_calcCancel, statusCb);
        bool cancelled = m_calcCancel.load();

        QMetaObject::invokeMethod(self, [self, ok, cancelled, rSh, gSh, bSh, rSc, gSc, bSc,
                                         infoMsg = std::move(infoMsg), matches = std::move(matches),
                                         catalog, matchRadius, maxCatalogStars, maxImgStars, minMag, maxMag]() mutable {
            if (!self) return;
            self->setCalculationBusy(false);
            if (cancelled) {
                self->m_photoStatusLabel->setText("Photometric calibration cancelled.");
                self->m_photoStatusLabel->setStyleSheet("color: #ff9800; font-weight: bold;");
                emit self->calculationFinished(false);
                return;
            }
            if (ok) {
                self->m_rShift = rSh; self->m_gShift = gSh; self->m_bShift = bSh;
                self->m_rScale = rSc; self->m_gScale = gSc; self->m_bScale = bSc;
                self->m_calcPhotoRShift = rSh; self->m_calcPhotoGShift = gSh; self->m_calcPhotoBShift = bSh;
                self->m_calcPhotoRScale = rSc; self->m_calcPhotoGScale = gSc; self->m_calcPhotoBScale = bSc;
                self->m_pccStarMatches = std::move(matches);
                self->syncUiFromValues();
                self->m_photoStatusLabel->setText(QString::fromStdString(infoMsg));
                self->m_photoStatusLabel->setStyleSheet("color: #4caf50; font-weight: bold;");
                self->m_hasCalculatedPhoto = true;
                self->m_calcPhotoValid = true;
                self->m_calcPhotoCatalog = catalog;
                self->m_calcPhotoMatchRadius = matchRadius;
                self->m_calcPhotoMaxCatStars = maxCatalogStars;
                self->m_calcPhotoMaxImgStars = maxImgStars;
                self->m_calcPhotoMinMag = minMag;
                self->m_calcPhotoMaxMag = maxMag;
                self->updateCalculateButtonStates();
                self->updateApplyButtonState();
                self->showPccResultsWindow();
                if (self->isVisible() && self->m_previewChk->isEnabled()) {
                    self->m_previewChk->blockSignals(true);
                    self->m_previewChk->setChecked(true);
                    self->m_previewChk->blockSignals(false);
                    self->m_previewTimer->start(15);
                }
                emit self->calculationFinished(true);
            } else {
                Logger::warning("ColorCalibration", QString("Photometric calibration failed: %1").arg(QString::fromStdString(infoMsg)));
                self->m_photoStatusLabel->setText(QString::fromStdString(infoMsg));
                self->m_photoStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
                self->m_hasCalculatedPhoto = false;
                self->m_calcPhotoValid = false;
                self->updateCalculateButtonStates();
                self->updateApplyButtonState();
                emit self->calculationFinished(false);
            }
        }, Qt::QueuedConnection);
    });
}

void ColorCalibrationDialog::onCalculateSpectralClicked() {
    if (m_calcRunning.load()) {
        if (m_calcActiveMode == 2) cancelRunningCalculation();
        return;
    }

    WorkspaceImageWindow* win = getActiveImageWindow();
    if (!win) {
        m_spectralStatusLabel->setText("No active workspace window selected.");
        m_spectralStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
        m_hasCalculatedSpectral = false;
        m_calcSpectralValid = false;
        updateCalculateButtonStates();
        updateApplyButtonState();
        emit calculationFinished(false);
        return;
    }

    std::string name = win->name().toStdString();
    if (!m_workspace.contains(name)) { emit calculationFinished(false); return; }

    auto elem = m_workspace.getElement(name);
    if (!std::holds_alternative<RGBImagePtr>(elem)) {
        m_spectralStatusLabel->setText("Spectral Color Calibration requires an RGB Image.");
        m_spectralStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
        m_hasCalculatedSpectral = false;
        m_calcSpectralValid = false;
        updateCalculateButtonStates();
        updateApplyButtonState();
        emit calculationFinished(false);
        return;
    }

    auto img = std::get<RGBImagePtr>(elem);
    SpccParameters spcc;
    spcc.catalog           = m_spectralCatalogCombo->currentData().toString().toStdString();
    spcc.spccMode          = m_spectralModeCombo->currentData().toString().toStdString();
    spcc.matchRadiusArcsec = m_spectralMatchRadiusSpin->value();
    spcc.maxCatalogStars   = m_spectralMaxCatalogStarsSpin->value();
    spcc.maxImgStars       = m_spectralMaxImgStarsSpin->value();
    spcc.minMag            = m_spectralMinMagSpin->value();
    spcc.maxMag            = m_spectralMaxMagSpin->value();
    if (spcc.spccMode == "osc") {
        spcc.sensorProfile = m_spectralSensorCombo->currentData().toString().toStdString();
        spcc.filterProfile = m_spectralOscFilterCombo->currentData().toString().toStdString();
        spcc.oscLpfProfile = m_spectralOscLpfCombo->currentData().toString().toStdString();
    } else {
        spcc.sensorProfile = m_spectralMonoSensorCombo->currentData().toString().toStdString();
        spcc.filterProfile = m_spectralFilterCombo->currentData().toString().toStdString();
        spcc.monoRFilter   = m_spectralMonoRCombo->currentData().toString().toStdString();
        spcc.monoGFilter   = m_spectralMonoGCombo->currentData().toString().toStdString();
        spcc.monoBFilter   = m_spectralMonoBCombo->currentData().toString().toStdString();
    }
    spcc.whiteRefProfile = m_spectralWhiteRefCombo->currentData().toString().toStdString();

    joinCalcThread();
    m_calcCancel.store(false);
    setCalculationBusy(true, 2);
    m_spectralStatusLabel->setText("Starting spectral calibration (SPCC)...");
    m_spectralStatusLabel->setStyleSheet("color: #88c0f0;");

    QPointer<ColorCalibrationDialog> self(this);
    m_calcThread = std::thread([this, self, img, spcc]() {
        double rSh = 0.0, gSh = 0.0, bSh = 0.0;
        double rSc = 1.0, gSc = 1.0, bSc = 1.0;
        std::string infoMsg;
        std::vector<PCCStarMatch> matches;
        SpccDiagnostics diag;

        auto statusCb = [self](const std::string& msg) {
            QString qMsg = QString::fromStdString(msg);
            QMetaObject::invokeMethod(self, [self, qMsg]() {
                if (self && self->m_spectralStatusLabel) {
                    self->m_spectralStatusLabel->setText(qMsg);
                }
            }, Qt::QueuedConnection);
        };

        bool ok = ColorCalibrationAlgorithm::computeSpectralCalibration(
            img, rSh, gSh, bSh, rSc, gSc, bSc,
            infoMsg, spcc, &matches, &diag, &m_calcCancel, statusCb);
        bool cancelled = m_calcCancel.load();

        QMetaObject::invokeMethod(self, [self, ok, cancelled, rSh, gSh, bSh, rSc, gSc, bSc,
                                         infoMsg = std::move(infoMsg), matches = std::move(matches),
                                         diag = std::move(diag), spcc]() mutable {
            if (!self) return;
            self->setCalculationBusy(false);
            if (cancelled) {
                self->m_spectralStatusLabel->setText("Spectral calibration cancelled.");
                self->m_spectralStatusLabel->setStyleSheet("color: #ff9800; font-weight: bold;");
                emit self->calculationFinished(false);
                return;
            }
            if (ok) {
                self->m_rShift = rSh; self->m_gShift = gSh; self->m_bShift = bSh;
                self->m_rScale = rSc; self->m_gScale = gSc; self->m_bScale = bSc;
                self->m_calcSpectralRShift = rSh; self->m_calcSpectralGShift = gSh; self->m_calcSpectralBShift = bSh;
                self->m_calcSpectralRScale = rSc; self->m_calcSpectralGScale = gSc; self->m_calcSpectralBScale = bSc;
                self->m_pccStarMatches = std::move(matches);
                self->m_spccDiagnostics = std::move(diag);
                self->syncUiFromValues();
                self->m_spectralStatusLabel->setText(QString::fromStdString(infoMsg));
                self->m_spectralStatusLabel->setStyleSheet("color: #4caf50; font-weight: bold;");
                self->m_hasCalculatedSpectral = true;
                self->m_calcSpectralValid = true;
                self->m_calcSpectralCatalog = spcc.catalog;
                self->m_calcSpectralMatchRadius = spcc.matchRadiusArcsec;
                self->m_calcSpectralMaxCatStars = spcc.maxCatalogStars;
                self->m_calcSpectralMaxImgStars = spcc.maxImgStars;
                self->m_calcSpectralMinMag = spcc.minMag;
                self->m_calcSpectralMaxMag = spcc.maxMag;
                self->m_calcSpectralSensor = spcc.sensorProfile;
                self->m_calcSpectralFilter = spcc.filterProfile;
                self->m_calcSpectralWhiteRef = spcc.whiteRefProfile;
                self->updateCalculateButtonStates();
                self->updateApplyButtonState();
                self->showPccResultsWindow();
                if (self->isVisible() && self->m_previewChk->isEnabled()) {
                    self->m_previewChk->blockSignals(true);
                    self->m_previewChk->setChecked(true);
                    self->m_previewChk->blockSignals(false);
                    self->m_previewTimer->start(15);
                }
                emit self->calculationFinished(true);
            } else {
                Logger::warning("ColorCalibration", QString("Spectral calibration failed: %1").arg(QString::fromStdString(infoMsg)));
                self->m_spectralStatusLabel->setText(QString::fromStdString(infoMsg));
                self->m_spectralStatusLabel->setStyleSheet("color: #f44336; font-weight: bold;");
                self->m_hasCalculatedSpectral = false;
                self->m_calcSpectralValid = false;
                self->updateCalculateButtonStates();
                self->updateApplyButtonState();
                emit self->calculationFinished(false);
            }
        }, Qt::QueuedConnection);
    });
}

void ColorCalibrationDialog::onPlatesolveClicked() {
    WorkspaceArea* area = findWorkspaceArea();
    if (area) {
        auto mainWin = qobject_cast<MainWindow*>(area->window());
        if (mainWin) {
            mainWin->onOpenPlatesolve();
        }
    }
}

void ColorCalibrationDialog::onSampleBackgroundClicked() {
    WorkspaceImageWindow* win = getActiveImageWindow();
    if (!win) return;

    std::string name = win->name().toStdString();
    if (!m_workspace.contains(name)) return;

    auto elem = m_workspace.getElement(name);
    if (!std::holds_alternative<RGBImagePtr>(elem)) return;

    auto img = std::get<RGBImagePtr>(elem);
    ColorCalibrationAlgorithm::computeBackgroundOffsets(img, m_rShift, m_gShift, m_bShift);
    syncUiFromValues();
    if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
        m_previewTimer->start(15);
    }
}

bool ColorCalibrationDialog::hasActivePreview() const {
    return isVisible() && m_previewChk && m_previewChk->isChecked() && m_previewChk->isEnabled();
}

void ColorCalibrationDialog::clearPreview() {
    if (m_previewTimer) {
        m_previewTimer->stop();
    }
    if (m_previewChk) {
        m_previewChk->blockSignals(true);
        m_previewChk->setChecked(false);
        m_previewChk->blockSignals(false);
    }
    WorkspaceImageWindow* win = nullptr;
    if (QMdiSubWindow* targetSub = getTargetWindow()) {
        win = qobject_cast<WorkspaceImageWindow*>(targetSub->widget());
    }
    if (!win) {
        win = getActiveImageWindow();
    }
    if (win) {
        win->restoreOriginalImage();
    }
}

QMdiSubWindow* ColorCalibrationDialog::getTargetWindow() const {
    return m_currentTrackedSub;
}

bool ColorCalibrationDialog::isAssociatedSubWindow(QMdiSubWindow* window) const {
    return window != nullptr && window == m_pccResultsSub;
}

ImageVariant ColorCalibrationDialog::applyPreview(const ImageVariant& baseImg) {
    if (std::holds_alternative<RGBImagePtr>(baseImg)) {
        auto rgb = std::get<RGBImagePtr>(baseImg);
        double targetBg = m_preserveBgChk->isChecked() ? ((m_rShift + m_gShift + m_bShift) / 3.0) : 0.0;
        return ColorCalibrationAlgorithm::applyCalibration(rgb, m_rShift, m_gShift, m_bShift, m_rScale, m_gScale, m_bScale, targetBg);
    }
    return baseImg;
}

void ColorCalibrationDialog::updatePreview() {
    if (!isVisible() || !m_previewChk || !m_previewChk->isChecked() || !m_previewChk->isEnabled()) {
        if (m_previewTimer) m_previewTimer->stop();
        if (QMdiSubWindow* targetSub = getTargetWindow()) {
            if (auto win = qobject_cast<WorkspaceImageWindow*>(targetSub->widget())) {
                win->restoreOriginalImage();
            }
        }
        return;
    }

    WorkspaceImageWindow* win = getActiveImageWindow();
    if (!win) return;

    ImageVariant current = win->originalImage();
    if (!std::holds_alternative<RGBImagePtr>(current)) return;

    auto src = std::get<RGBImagePtr>(current);
    if (!src) return;

    double targetBg = m_preserveBgChk->isChecked() ? ((m_rShift + m_gShift + m_bShift) / 3.0) : 0.0;

    auto previewRgb = ColorCalibrationAlgorithm::applyCalibration(src, m_rShift, m_gShift, m_bShift, m_rScale, m_gScale, m_bScale, targetBg);

    win->setPreviewImage(previewRgb);
}

std::map<std::string, std::string> ColorCalibrationDialog::getConfig() const {
    std::map<std::string, std::string> cfg;
    WorkspaceImageWindow* win = getActiveImageWindow();
    std::string targetName = win ? win->name().toStdString() : "";

    cfg["target"] = targetName;
    cfg["output_name"] = targetName;

    std::string mode = "automatic";
    int currentIdx = m_tabWidget->currentIndex();
    if (currentIdx == 1) mode = "photometric";
    else if (currentIdx == 2) mode = "spectral";
    else if (currentIdx == 3) mode = "manual";

    cfg["mode"] = mode;
    cfg["r_shift"] = std::to_string(m_rShift);
    cfg["g_shift"] = std::to_string(m_gShift);
    cfg["b_shift"] = std::to_string(m_bShift);

    cfg["r_scale"] = std::to_string(m_rScale);
    cfg["g_scale"] = std::to_string(m_gScale);
    cfg["b_scale"] = std::to_string(m_bScale);

    bool hasCachedSolution = (currentIdx == 0 && m_hasCalculatedAuto) ||
                             (currentIdx == 1 && m_hasCalculatedPhoto) ||
                             (currentIdx == 2 && m_hasCalculatedSpectral);
    if (hasCachedSolution) {
        cfg["use_cached_solution"] = "true";
    }

    cfg["preserve_bg"] = m_preserveBgChk->isChecked() ? "true" : "false";

    cfg["min_snr"] = std::to_string(m_autoMinSnrSpin->value());
    cfg["max_stars"] = std::to_string(m_autoMaxStarsSpin->value());

    if (currentIdx == 2) {
        std::string spccMode = m_spectralModeCombo->currentData().toString().toStdString();
        cfg["catalog"] = m_spectralCatalogCombo->currentData().toString().toStdString();
        cfg["spcc_mode"] = spccMode;
        cfg["match_radius"] = std::to_string(m_spectralMatchRadiusSpin->value());
        cfg["max_catalog_stars"] = std::to_string(m_spectralMaxCatalogStarsSpin->value());
        cfg["max_img_stars"] = std::to_string(m_spectralMaxImgStarsSpin->value());
        cfg["min_mag"] = std::to_string(m_spectralMinMagSpin->value());
        cfg["max_mag"] = std::to_string(m_spectralMaxMagSpin->value());
        if (spccMode == "osc") {
            cfg["sensor_profile"]  = m_spectralSensorCombo->currentData().toString().toStdString();
            cfg["filter_profile"]  = m_spectralOscFilterCombo->currentData().toString().toStdString();
            cfg["osc_lpf_profile"] = m_spectralOscLpfCombo->currentData().toString().toStdString();
        } else {
            cfg["sensor_profile"] = m_spectralMonoSensorCombo->currentData().toString().toStdString();
            cfg["filter_profile"] = m_spectralFilterCombo->currentData().toString().toStdString();
            cfg["mono_r_filter"]  = m_spectralMonoRCombo->currentData().toString().toStdString();
            cfg["mono_g_filter"]  = m_spectralMonoGCombo->currentData().toString().toStdString();
            cfg["mono_b_filter"]  = m_spectralMonoBCombo->currentData().toString().toStdString();
        }
        cfg["white_ref_profile"] = m_spectralWhiteRefCombo->currentData().toString().toStdString();
    } else {
        cfg["catalog"] = m_catalogCombo->currentData().toString().toStdString();
        cfg["match_radius"] = std::to_string(m_photoMatchRadiusSpin->value());
        cfg["max_catalog_stars"] = std::to_string(m_photoMaxCatalogStarsSpin->value());
        cfg["max_img_stars"] = std::to_string(m_photoMaxImgStarsSpin->value());
        cfg["min_mag"] = std::to_string(m_photoMinMagSpin->value());
        cfg["max_mag"] = std::to_string(m_photoMaxMagSpin->value());
    }

    return cfg;
}

void ColorCalibrationDialog::onApplyClicked() {
    if (m_applyBtn && !m_applyBtn->isEnabled()) return;
    auto cfg = getConfig();
    clearPreview();
    invalidateCalculatedSolutions();
    updateApplyButtonState();
    emit algorithmExecuted(algorithmName(), cfg);
}

bool ColorCalibrationDialog::runAutomatedCalibration(const QString& mode) {
    const QString m = mode.toLower().trimmed();
    QEventLoop loop;
    bool calcOk = false;
    QMetaObject::Connection conn = connect(this, &ColorCalibrationDialog::calculationFinished, &loop, [&](bool ok) {
        calcOk = ok;
        loop.quit();
    });

    if (m == "auto" || m == "automatic") {
        m_tabWidget->setCurrentIndex(0);
        onCalculateAutoClicked();
    } else if (m == "photometric" || m == "pcc") {
        m_tabWidget->setCurrentIndex(1);
        onCalculatePhotometricClicked();
    } else if (m == "spectral" || m == "spcc") {
        m_tabWidget->setCurrentIndex(2);
        onAutoDetectSpccEquipmentClicked();
        onCalculateSpectralClicked();
    } else {
        disconnect(conn);
        return false;
    }

    if (m_calcRunning.load()) {
        loop.exec();
    }
    disconnect(conn);

    if (calcOk && m_applyBtn && m_applyBtn->isEnabled()) {
        onApplyClicked();
        return true;
    }
    return false;
}

void ColorCalibrationDialog::onResetClicked() {
    m_rShift = 0.0; m_gShift = 0.0; m_bShift = 0.0;
    m_rScale = 1.0; m_gScale = 1.0; m_bScale = 1.0;
    m_hasCalculatedAuto = false;
    m_hasCalculatedPhoto = false;
    m_hasCalculatedSpectral = false;
    m_calcAutoValid = false;
    m_calcPhotoValid = false;
    m_calcSpectralValid = false;
    m_preserveBgChk->setChecked(true);
    m_autoMinSnrSpin->setValue(5.0);
    m_autoMaxStarsSpin->setValue(500);
    m_photoMatchRadiusSpin->setValue(5.0);
    m_photoMaxCatalogStarsSpin->setValue(2000);
    m_photoMaxImgStarsSpin->setValue(2000);
    m_photoMinMagSpin->setValue(8.0);
    m_photoMaxMagSpin->setValue(16.0);
    m_spectralMatchRadiusSpin->setValue(5.0);
    m_spectralMaxCatalogStarsSpin->setValue(2000);
    m_spectralMaxImgStarsSpin->setValue(2000);
    m_spectralMinMagSpin->setValue(8.0);
    m_spectralMaxMagSpin->setValue(16.0);
    syncUiFromValues();
    updateCalculateButtonStates();
    updateApplyButtonState();
    clearPreview();
    if (m_previewChk->isChecked() && m_previewChk->isEnabled()) {
        m_previewTimer->start(15);
    }
}

void ColorCalibrationDialog::closeEvent(QCloseEvent* event) {
    cancelRunningCalculation();
    clearPreview();
    AlgorithmDialog::closeEvent(event);
}

void ColorCalibrationDialog::hideEvent(QHideEvent* event) {
    cancelRunningCalculation();
    clearPreview();
    AlgorithmDialog::hideEvent(event);
}

QJsonObject ColorCalibrationDialog::serializeState() const {
    QJsonObject obj;
    obj["mode_index"] = m_tabWidget->currentIndex();
    obj["r_shift"] = m_rShift;
    obj["g_shift"] = m_gShift;
    obj["b_shift"] = m_bShift;
    obj["r_scale"] = m_rScale;
    obj["g_scale"] = m_gScale;
    obj["b_scale"] = m_bScale;
    obj["preserve_bg"] = m_preserveBgChk->isChecked();
    obj["min_snr"] = m_autoMinSnrSpin->value();
    obj["auto_max_stars"] = m_autoMaxStarsSpin->value();
    obj["catalog_index"] = m_catalogCombo->currentIndex();
    obj["match_radius"] = m_photoMatchRadiusSpin->value();
    obj["photo_max_catalog_stars"] = m_photoMaxCatalogStarsSpin->value();
    obj["photo_max_img_stars"] = m_photoMaxImgStarsSpin->value();
    obj["min_mag"] = m_photoMinMagSpin->value();
    obj["max_mag"] = m_photoMaxMagSpin->value();
    obj["spectral_catalog_index"] = m_spectralCatalogCombo->currentIndex();
    obj["spectral_match_radius"] = m_spectralMatchRadiusSpin->value();
    obj["spectral_max_catalog_stars"] = m_spectralMaxCatalogStarsSpin->value();
    obj["spectral_max_img_stars"] = m_spectralMaxImgStarsSpin->value();
    obj["spectral_min_mag"] = m_spectralMinMagSpin->value();
    obj["spectral_max_mag"] = m_spectralMaxMagSpin->value();
    obj["spectral_mode"] = m_spectralModeCombo->currentData().toString();
    obj["spectral_sensor_id"] = m_spectralSensorCombo->currentData().toString();
    obj["spectral_osc_filter_id"] = m_spectralOscFilterCombo->currentData().toString();
    obj["spectral_osc_lpf_id"] = m_spectralOscLpfCombo->currentData().toString();
    obj["spectral_mono_sensor_id"] = m_spectralMonoSensorCombo->currentData().toString();
    obj["spectral_filter_id"] = m_spectralFilterCombo->currentData().toString();
    obj["spectral_mono_r_id"] = m_spectralMonoRCombo->currentData().toString();
    obj["spectral_mono_g_id"] = m_spectralMonoGCombo->currentData().toString();
    obj["spectral_mono_b_id"] = m_spectralMonoBCombo->currentData().toString();
    obj["spectral_white_ref_id"] = m_spectralWhiteRefCombo->currentData().toString();
    obj["preview"] = m_previewChk->isChecked();
    return obj;
}

void ColorCalibrationDialog::restoreState(const QJsonObject& obj) {
    if (obj.contains("mode_index")) m_tabWidget->setCurrentIndex(obj["mode_index"].toInt());
    if (obj.contains("r_shift")) m_rShift = obj["r_shift"].toDouble();
    if (obj.contains("g_shift")) m_gShift = obj["g_shift"].toDouble();
    if (obj.contains("b_shift")) m_bShift = obj["b_shift"].toDouble();
    if (obj.contains("r_scale")) m_rScale = obj["r_scale"].toDouble();
    if (obj.contains("g_scale")) m_gScale = obj["g_scale"].toDouble();
    if (obj.contains("b_scale")) m_bScale = obj["b_scale"].toDouble();
    if (obj.contains("preserve_bg")) m_preserveBgChk->setChecked(obj["preserve_bg"].toBool());
    if (obj.contains("min_snr")) m_autoMinSnrSpin->setValue(obj["min_snr"].toDouble());
    if (obj.contains("auto_max_stars")) m_autoMaxStarsSpin->setValue(obj["auto_max_stars"].toInt());
    if (obj.contains("catalog_index")) m_catalogCombo->setCurrentIndex(obj["catalog_index"].toInt());
    if (obj.contains("match_radius")) m_photoMatchRadiusSpin->setValue(obj["match_radius"].toDouble());
    if (obj.contains("photo_max_catalog_stars")) m_photoMaxCatalogStarsSpin->setValue(obj["photo_max_catalog_stars"].toInt());
    if (obj.contains("photo_max_img_stars")) m_photoMaxImgStarsSpin->setValue(obj["photo_max_img_stars"].toInt());
    if (obj.contains("spectral_catalog_index")) m_spectralCatalogCombo->setCurrentIndex(obj["spectral_catalog_index"].toInt());
    if (obj.contains("spectral_match_radius")) m_spectralMatchRadiusSpin->setValue(obj["spectral_match_radius"].toDouble());
    if (obj.contains("spectral_max_catalog_stars")) m_spectralMaxCatalogStarsSpin->setValue(obj["spectral_max_catalog_stars"].toInt());
    if (obj.contains("spectral_max_img_stars")) m_spectralMaxImgStarsSpin->setValue(obj["spectral_max_img_stars"].toInt());
    if (obj.contains("spectral_min_mag")) m_spectralMinMagSpin->setValue(obj["spectral_min_mag"].toDouble());
    if (obj.contains("spectral_max_mag")) m_spectralMaxMagSpin->setValue(obj["spectral_max_mag"].toDouble());

    auto restoreByData = [&](QComboBox* cb, const QString& key) {
        if (!obj.contains(key)) return;
        int idx = cb->findData(obj[key].toString());
        if (idx >= 0) cb->setCurrentIndex(idx);
    };
    restoreByData(m_spectralModeCombo, "spectral_mode");
    updateSpccModeVisibility();
    restoreByData(m_spectralSensorCombo, "spectral_sensor_id");
    restoreByData(m_spectralOscFilterCombo, "spectral_osc_filter_id");
    restoreByData(m_spectralOscLpfCombo, "spectral_osc_lpf_id");
    restoreByData(m_spectralMonoSensorCombo, "spectral_mono_sensor_id");
    restoreByData(m_spectralFilterCombo, "spectral_filter_id");
    restoreByData(m_spectralMonoRCombo, "spectral_mono_r_id");
    restoreByData(m_spectralMonoGCombo, "spectral_mono_g_id");
    restoreByData(m_spectralMonoBCombo, "spectral_mono_b_id");
    restoreByData(m_spectralWhiteRefCombo, "spectral_white_ref_id");
    if (obj.contains("preview")) m_previewChk->setChecked(obj["preview"].toBool());

    syncUiFromValues();
    updateApplyButtonState();
}

} // namespace blastro
