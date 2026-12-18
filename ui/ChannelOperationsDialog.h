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
#include <QTabWidget>
#include <QComboBox>
#include <QLineEdit>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QPointer>
#include <QTimer>
#include <QMdiSubWindow>
#include <array>

namespace blastro {

class ChannelOperationsDialog : public AlgorithmDialog {
    Q_OBJECT
public:
    ChannelOperationsDialog(WorkspaceRegistry& workspace, QWidget* parent = nullptr);
    ~ChannelOperationsDialog() override;

    std::map<std::string, std::string> getConfig() const override;
    std::string algorithmName() const override { return "ChannelOperations"; }
    void refreshWorkspaceElements() override;
    QJsonObject serializeState() const override;
    void restoreState(const QJsonObject& obj) override;

    bool hasActivePreview() const override;
    void clearPreview() override;
    QMdiSubWindow* getTargetWindow() const override;

protected:
    void hideEvent(QHideEvent* event) override;

private slots:
    void onApplyClicked();
    void onSplitModeChanged();
    void onPaletteChanged();
    void schedulePreview();
    void updatePreview();

private:
    void populateImageCombo(QComboBox* combo, bool wantRGB, bool allowNone);

    QTabWidget* m_tabs = nullptr;

    // Tab 1: Split (RGB / CFA)
    QComboBox* m_splitModeCombo = nullptr;
    QComboBox* m_splitInputCombo = nullptr;
    QComboBox* m_bayerPatternCombo = nullptr;
    QCheckBox* m_extractLumChk = nullptr;
    QLineEdit* m_splitPrefixEdit = nullptr;

    // Tab 2: LRGB Combine
    QComboBox* m_rCombo = nullptr;
    QComboBox* m_gCombo = nullptr;
    QComboBox* m_bCombo = nullptr;
    QComboBox* m_lCombo = nullptr;
    QDoubleSpinBox* m_wRSpin = nullptr;
    QDoubleSpinBox* m_wGSpin = nullptr;
    QDoubleSpinBox* m_wBSpin = nullptr;
    QDoubleSpinBox* m_lWeightSpin = nullptr;
    QDoubleSpinBox* m_satSpin = nullptr;
    QCheckBox* m_lrgbLinearFitChk = nullptr;
    QComboBox* m_lrgbFitRefCombo = nullptr;
    QLineEdit* m_lrgbOutputEdit = nullptr;

    // Tab 3: Narrowband Palette Mixer
    QComboBox* m_paletteCombo = nullptr;
    QComboBox* m_siiCombo = nullptr;
    QComboBox* m_haCombo = nullptr;
    QComboBox* m_oiiiCombo = nullptr;
    QComboBox* m_nbLumCombo = nullptr;
    std::array<QDoubleSpinBox*, 9> m_matSpins{};
    QCheckBox* m_nbLinearFitChk = nullptr;
    QDoubleSpinBox* m_nbSatSpin = nullptr;
    QLineEdit* m_nbOutputEdit = nullptr;

    // Live Preview
    QCheckBox* m_previewChk = nullptr;
    QTimer* m_previewTimer = nullptr;
    QPointer<QMdiSubWindow> m_trackedSub;
};

} // namespace blastro
