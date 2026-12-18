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

#include "algorithms/RcAstroClient.h"
#include "ui/AlgorithmDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <map>
#include <string>

namespace blastro {

class RcAstroDialog : public AlgorithmDialog {
    Q_OBJECT
public:
    RcAstroDialog(const RcAstroProductSchema& schema,
                  WorkspaceRegistry& workspace,
                  QWidget* parent = nullptr,
                  const std::string& algorithmOverride = "");
    ~RcAstroDialog() override = default;

    const RcAstroProductSchema& productSchema() const { return m_schema; }
    std::string productKey() const { return m_schema.key; }

    std::map<std::string, std::string> getConfig() const override;
    std::string algorithmName() const override {
        return m_algorithmOverride.empty() ? ("RcAstro_" + m_schema.key) : m_algorithmOverride;
    }
    QJsonObject serializeState() const override;
    void restoreState(const QJsonObject& obj) override;
    void refreshWorkspaceElements() override;

    /// Updates cached license status (e.g. after activation in another dialog).
    void updateLicenseStatus(const RcAstroLicense& license);

signals:
    void licenseStatusChanged();

private slots:
    void onRunClicked();
    void onResetClicked();
    void onLicenseClicked();

private:
    struct ParamWidgets {
        RcAstroParameter def;
        QLabel* labelWidget = nullptr;
        QWidget* fieldContainer = nullptr;
        QDoubleSpinBox* doubleSpin = nullptr;
        QSpinBox* intSpin = nullptr;
        QSlider* slider = nullptr;
        QCheckBox* checkBox = nullptr;
        QComboBox* comboBox = nullptr;
    };

    struct ModeWidgets {
        RcAstroMode def;
        QCheckBox* checkBox = nullptr;
    };

    struct GroupWidgets {
        RcAstroGroup def;
        QGroupBox* groupBox = nullptr;
    };

    void buildUi();
    void addParameterRow(QFormLayout* form, const RcAstroParameter& param);
    void updateConditionalStates();
    void updateLicenseBanner();
    void collectCurrentValues(std::map<std::string, bool>& boolVals,
                              std::map<std::string, double>& numVals,
                              std::map<std::string, std::string>& strVals) const;
    void applyParameterValue(const std::string& paramName, double numVal, bool boolVal, const std::string& strVal);
    std::string activeModeName() const;

    static int valueToSlider(double val, const RcAstroParameter& p);
    static double sliderToValue(int pos, const RcAstroParameter& p);

    RcAstroProductSchema m_schema;
    std::string m_algorithmOverride;
    bool m_updatingControls = false;

    // License banner
    QWidget* m_licenseBanner = nullptr;
    QLabel* m_licenseLabel = nullptr;

    // Target & output
    QComboBox* m_targetInputCombo = nullptr;
    QCheckBox* m_inPlaceChk = nullptr;
    QLineEdit* m_outputName = nullptr;
    QString m_outputPattern;

    // Dynamic schema controls
    std::map<std::string, ParamWidgets> m_paramWidgets;
    std::map<std::string, ModeWidgets> m_modeWidgets;
    std::vector<GroupWidgets> m_groupWidgets;

    // Execution options
    QComboBox* m_deviceCombo = nullptr;
    QComboBox* m_mlVersionCombo = nullptr;
    QPushButton* m_runBtn = nullptr;
};

} // namespace blastro
