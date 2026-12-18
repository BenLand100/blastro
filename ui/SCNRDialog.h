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
#include <QComboBox>
#include <QSlider>
#include <QDoubleSpinBox>
#include <QCheckBox>
#include <QPointer>
#include <QTimer>
#include <QMdiSubWindow>

namespace blastro {

class SCNRDialog : public AlgorithmDialog {
    Q_OBJECT
public:
    SCNRDialog(WorkspaceRegistry& workspace, QWidget* parent = nullptr);
    ~SCNRDialog() override;

    std::map<std::string, std::string> getConfig() const override;
    std::string algorithmName() const override { return "SCNR"; }
    QJsonObject serializeState() const override;
    void restoreState(const QJsonObject& obj) override;

    bool hasActivePreview() const override;
    void clearPreview() override;
    QMdiSubWindow* getTargetWindow() const override;

protected:
    void hideEvent(QHideEvent* event) override;

private slots:
    void onApplyClicked();
    void schedulePreview();
    void updatePreview();

private:
    QComboBox* m_colorCombo = nullptr;
    QComboBox* m_protectionCombo = nullptr;
    QSlider* m_amountSlider = nullptr;
    QDoubleSpinBox* m_amountSpin = nullptr;
    QCheckBox* m_preserveLightnessChk = nullptr;
    QCheckBox* m_previewChk = nullptr;
    QTimer* m_previewTimer = nullptr;
    QPointer<QMdiSubWindow> m_trackedSub;
};

} // namespace blastro
