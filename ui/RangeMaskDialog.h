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

#include "ui/AlgorithmDialog.h"
#include "algorithms/RangeMaskAlgorithm.h"
#include <QComboBox>
#include <QLineEdit>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QPointer>
#include <QTimer>
#include <QMdiSubWindow>
#include <vector>

namespace blastro {

class RangeHistogramWidget : public QWidget {
    Q_OBJECT
public:
    explicit RangeHistogramWidget(QWidget* parent = nullptr);

    void setHistogram(const std::vector<int>& bins);
    void setRangeParams(float lower, float upper, float fuzziness, bool isHue, bool invert);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::vector<int> m_bins;
    float m_lower = 0.0f;
    float m_upper = 1.0f;
    float m_fuzziness = 0.0f;
    bool m_isHue = false;
    bool m_invert = false;
};

class RangeMaskDialog : public AlgorithmDialog {
    Q_OBJECT
public:
    RangeMaskDialog(WorkspaceRegistry& workspace, QWidget* parent = nullptr);
    ~RangeMaskDialog() override;

    void refreshWorkspaceElements() override;
    std::map<std::string, std::string> getConfig() const override;
    std::string algorithmName() const override { return "RangeMask"; }
    QJsonObject serializeState() const override;
    void restoreState(const QJsonObject& obj) override;

    bool hasActivePreview() const override;
    void clearPreview() override;
    QMdiSubWindow* getTargetWindow() const override;

protected:
    void hideEvent(QHideEvent* event) override;

private slots:
    void onSourceChanged();
    void onQuantityChanged();
    void onResetClicked();
    void onApplyClicked();
    void schedulePreview();
    void updatePreview();

private:
    RangeMaskAlgorithm::Params currentParams() const;
    bool ensureQuantityCache(const std::string& sourceName, RangeMaskAlgorithm::Quantity qty);
    void updateQuantityAvailability();
    void updateHistogramDisplay();
    void updateDefaultOutputName();

    QComboBox* m_sourceCombo = nullptr;
    QLineEdit* m_outputEdit = nullptr;
    QComboBox* m_quantityCombo = nullptr;
    RangeHistogramWidget* m_histWidget = nullptr;

    QSlider* m_lowerSlider = nullptr;
    QDoubleSpinBox* m_lowerSpin = nullptr;
    QSlider* m_upperSlider = nullptr;
    QDoubleSpinBox* m_upperSpin = nullptr;
    QSlider* m_fuzzSlider = nullptr;
    QDoubleSpinBox* m_fuzzSpin = nullptr;
    QSlider* m_smoothSlider = nullptr;
    QDoubleSpinBox* m_smoothSpin = nullptr;

    QCheckBox* m_screeningChk = nullptr;
    QCheckBox* m_invertChk = nullptr;
    QCheckBox* m_applyAsMaskChk = nullptr;

    QCheckBox* m_previewChk = nullptr;
    QComboBox* m_previewModeCombo = nullptr;

    QTimer* m_previewTimer = nullptr;
    QPointer<QMdiSubWindow> m_trackedSub;

    // Quantity cache for fast slider updates
    std::string m_cachedSourceName;
    const void* m_cachedImagePtr = nullptr;
    RangeMaskAlgorithm::Quantity m_cachedQuantity = RangeMaskAlgorithm::Quantity::Luminance;
    ImageBufferPtr m_cachedQuantityBuf;
    std::vector<int> m_cachedHistogram;
    bool m_userEditedOutputName = false;
};

} // namespace blastro
