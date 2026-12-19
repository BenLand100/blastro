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
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>

namespace blastro {

class FrameAlignmentDialog : public AlgorithmDialog {
    Q_OBJECT
public:
    FrameAlignmentDialog(WorkspaceRegistry& workspace, QWidget* parent = nullptr);
    ~FrameAlignmentDialog() override = default;

    std::map<std::string, std::string> getConfig() const override;
    std::string algorithmName() const override { return "FrameAlignment"; }
    void refreshWorkspaceElements() override;

    QJsonObject serializeState() const override;
    void restoreState(const QJsonObject& obj) override;

private slots:
    void onReferenceChanged();
    void onTargetChanged();
    void onSwapClicked();
    void onMethodChanged();
    void onTransformModelChanged();
    void onResetClicked();
    void onApplyClicked();

private:
    void updateStatusLabels();
    void updateDefaultOutputName();
    QString formatImageSummary(const std::string& name, bool& outHasWcs) const;

    QComboBox* m_refCombo = nullptr;
    QLabel* m_refStatusLbl = nullptr;
    QComboBox* m_targetCombo = nullptr;
    QLabel* m_targetStatusLbl = nullptr;
    QPushButton* m_swapBtn = nullptr;
    QLineEdit* m_outputEdit = nullptr;

    QComboBox* m_methodCombo = nullptr;
    QLabel* m_methodHintLbl = nullptr;

    QGroupBox* m_constellationGroup = nullptr;
    QComboBox* m_modelCombo = nullptr;
    QCheckBox* m_allowScaleChk = nullptr;
    QDoubleSpinBox* m_snrSpin = nullptr;
    QSpinBox* m_maxStarsSpin = nullptr;
    QDoubleSpinBox* m_tolSpin = nullptr;

    QComboBox* m_interpCombo = nullptr;
    QComboBox* m_fillModeCombo = nullptr;

    bool m_userEditedOutput = false;
    bool m_refreshing = false;
};

} // namespace blastro
