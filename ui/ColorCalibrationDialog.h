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

#include "AlgorithmDialog.h"
#include "algorithms/ColorCalibrationAlgorithm.h"
#include <QTabWidget>
#include <QComboBox>
#include <QLineEdit>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QSpinBox>
#include <QCheckBox>
#include <QPushButton>
#include <QLabel>
#include <QTimer>
#include <QPointer>
#include <QMdiSubWindow>
#include <atomic>
#include <thread>

namespace blastro {

class ColorCalibrationDialog : public AlgorithmDialog {
    Q_OBJECT
public:
    ColorCalibrationDialog(WorkspaceRegistry& workspace, QWidget* parent = nullptr);
    ~ColorCalibrationDialog() override;

    std::map<std::string, std::string> getConfig() const override;
    std::string algorithmName() const override { return "Color Calibration"; }
    void refreshWorkspaceElements() override;

    QJsonObject serializeState() const override;
    void restoreState(const QJsonObject& obj) override;

    // Global preview management
    bool hasActivePreview() const override;
    void clearPreview() override;
    QMdiSubWindow* getTargetWindow() const override;
    bool isAssociatedSubWindow(QMdiSubWindow* window) const override;

    // UI Automation hook: calculates calibration in the specified mode ("auto", "photometric", "spectral")
    // and triggers Apply if valid. Returns true if Apply was emitted.
    bool runAutomatedCalibration(const QString& mode);

signals:
    void calculationFinished(bool ok);

protected:
    void closeEvent(QCloseEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private slots:
    void onApplyClicked();
    void onResetClicked();
    void onCalculateAutoClicked();
    void onCalculatePhotometricClicked();
    void onCalculateSpectralClicked();
    void onPlatesolveClicked();
    void onSampleBackgroundClicked();
    void onAutoDetectSpccEquipmentClicked();
    void onSpectralModeChanged();
    void updatePreview();
    void onActiveSubWindowChanged(QMdiSubWindow* window);

private:
    void populateSpccEquipmentCombos();
    void updateSpccModeVisibility();
    void syncUiFromValues();
    void updateWcsStatus();
    void updateApplyButtonState();
    void updateCalculateButtonStates();
    void invalidateCalculatedSolutions();
    void setCalculationBusy(bool busy, int modeIdx = -1);
    void cancelRunningCalculation();
    void joinCalcThread();
    void showPccResultsWindow();
    ImageVariant applyPreview(const ImageVariant& baseImg);

    // Main layout components
    QTabWidget* m_tabWidget;
    QCheckBox* m_preserveBgChk;
    QCheckBox* m_previewChk;
    QPushButton* m_applyBtn;
    QTimer* m_previewTimer;

    // Tab 1: Automatic
    QComboBox* m_autoBgCombo;
    QComboBox* m_autoWbCombo;
    QDoubleSpinBox* m_autoMinSnrSpin;
    QSpinBox* m_autoMaxStarsSpin;
    QPushButton* m_calcAutoBtn;
    QLabel* m_autoStatusLabel;

    // Tab 2: Photometric
    QLabel* m_wcsStatusLabel;
    QPushButton* m_platesolveBtn;
    QComboBox* m_catalogCombo;
    QDoubleSpinBox* m_photoMatchRadiusSpin;
    QSpinBox* m_photoMaxCatalogStarsSpin;  // Max stars fetched from catalog
    QSpinBox* m_photoMaxImgStarsSpin;      // Max stars detected in image
    QDoubleSpinBox* m_photoMinMagSpin;
    QDoubleSpinBox* m_photoMaxMagSpin;
    QPushButton* m_calcPhotoBtn;
    QLabel* m_photoStatusLabel;

    // Tab 3: Spectral (SPCC)
    QLabel* m_specWcsStatusLabel;
    QPushButton* m_specPlatesolveBtn;
    QComboBox* m_spectralCatalogCombo;
    QDoubleSpinBox* m_spectralMatchRadiusSpin;
    QSpinBox* m_spectralMaxCatalogStarsSpin;
    QSpinBox* m_spectralMaxImgStarsSpin;
    QDoubleSpinBox* m_spectralMinMagSpin;
    QDoubleSpinBox* m_spectralMaxMagSpin;
    QComboBox* m_spectralModeCombo;
    QPushButton* m_spectralAutoDetectBtn;
    QComboBox* m_spectralSensorCombo;       // OSC sensor
    QComboBox* m_spectralOscFilterCombo;    // OSC filter (UV/IR cut, LP, duoband)
    QComboBox* m_spectralOscLpfCombo;       // OSC LPF (DSLR blocking filter)
    QComboBox* m_spectralMonoSensorCombo;   // Mono sensor
    QComboBox* m_spectralFilterCombo;       // Mono filter set
    QComboBox* m_spectralMonoRCombo;        // Mono R filter
    QComboBox* m_spectralMonoGCombo;        // Mono G filter
    QComboBox* m_spectralMonoBCombo;        // Mono B filter
    QWidget* m_oscEquipGroup;
    QWidget* m_monoEquipGroup;
    QComboBox* m_spectralWhiteRefCombo;
    QLabel* m_spectralDbCreditLabel;
    QPushButton* m_calcSpectralBtn;
    QLabel* m_spectralStatusLabel;

    // Tab 4: Manual
    QSlider* m_rShiftSlider;
    QDoubleSpinBox* m_rShiftSpin;
    QSlider* m_gShiftSlider;
    QDoubleSpinBox* m_gShiftSpin;
    QSlider* m_bShiftSlider;
    QDoubleSpinBox* m_bShiftSpin;

    QSlider* m_rScaleSlider;
    QDoubleSpinBox* m_rScaleSpin;
    QSlider* m_gScaleSlider;
    QDoubleSpinBox* m_gScaleSpin;
    QSlider* m_bScaleSlider;
    QDoubleSpinBox* m_bScaleSpin;

    QPushButton* m_sampleBgBtn;
    QPushButton* m_resetGainsBtn;

    // Parameters
    int m_modeIndex = 0; // 0: Auto, 1: Photometric, 2: Spectral, 3: Manual
    double m_rShift = 0.0;
    double m_gShift = 0.0;
    double m_bShift = 0.0;
    double m_rScale = 1.0;
    double m_gScale = 1.0;
    double m_bScale = 1.0;

    bool m_hasCalculatedAuto = false;
    bool m_hasCalculatedPhoto = false;
    bool m_hasCalculatedSpectral = false;

    double m_calcAutoRShift = 0.0, m_calcAutoGShift = 0.0, m_calcAutoBShift = 0.0;
    double m_calcAutoRScale = 1.0, m_calcAutoGScale = 1.0, m_calcAutoBScale = 1.0;

    double m_calcPhotoRShift = 0.0, m_calcPhotoGShift = 0.0, m_calcPhotoBShift = 0.0;
    double m_calcPhotoRScale = 1.0, m_calcPhotoGScale = 1.0, m_calcPhotoBScale = 1.0;

    double m_calcSpectralRShift = 0.0, m_calcSpectralGShift = 0.0, m_calcSpectralBShift = 0.0;
    double m_calcSpectralRScale = 1.0, m_calcSpectralGScale = 1.0, m_calcSpectralBScale = 1.0;

    // Track parameter values used for the last calculation to control Calculate button states
    bool m_calcAutoValid = false;
    std::string m_calcAutoBgMethod;
    std::string m_calcAutoWbMethod;
    double m_calcAutoMinSnr = 0.0;
    int m_calcAutoMaxStars = 0;

    bool m_calcPhotoValid = false;
    std::string m_calcPhotoCatalog;
    double m_calcPhotoMatchRadius = 0.0;
    int m_calcPhotoMaxCatStars = 0;
    int m_calcPhotoMaxImgStars = 0;
    double m_calcPhotoMinMag = 0.0;
    double m_calcPhotoMaxMag = 0.0;

    bool m_calcSpectralValid = false;
    std::string m_calcSpectralCatalog;
    double m_calcSpectralMatchRadius = 0.0;
    int m_calcSpectralMaxCatStars = 0;
    int m_calcSpectralMaxImgStars = 0;
    double m_calcSpectralMinMag = 0.0;
    double m_calcSpectralMaxMag = 0.0;
    std::string m_calcSpectralSensor;
    std::string m_calcSpectralFilter;
    std::string m_calcSpectralWhiteRef;

    // PCC/SPCC match data & diagnostics for the results window scatter/response plots
    std::vector<PCCStarMatch> m_pccStarMatches;
    SpccDiagnostics m_spccDiagnostics;
    QPointer<QMdiSubWindow> m_pccResultsSub;  // tracks the (optional) MDI results window

    QPointer<QMdiSubWindow> m_currentTrackedSub;
    bool m_ignoreUiUpdates = false;

    // Background calculation worker state
    std::thread m_calcThread;
    std::atomic<bool> m_calcRunning{false};
    std::atomic<bool> m_calcCancel{false};
    int m_calcActiveMode = -1;
};

} // namespace blastro
