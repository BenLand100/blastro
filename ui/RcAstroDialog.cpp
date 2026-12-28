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

#include "ui/RcAstroDialog.h"
#include "core/Preferences.h"
#include "ui/WorkspaceImageWindow.h"

#include <QDesktopServices>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonObject>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <set>

namespace blastro {

namespace {
constexpr int kFloatSliderSteps = 1000;

QString tooltipFor(const std::string& html, const std::string& plain, const std::string& fallback) {
    if (!html.empty()) return QString::fromStdString(html);
    if (!plain.empty()) return QString::fromStdString(plain);
    return QString::fromStdString(fallback);
}
} // namespace

RcAstroDialog::RcAstroDialog(const RcAstroProductSchema& schema,
                             WorkspaceRegistry& workspace,
                             QWidget* parent,
                             const std::string& algorithmOverride)
    : AlgorithmDialog(workspace, parent),
      m_schema(schema),
      m_algorithmOverride(algorithmOverride) {
    setWindowTitle(QString::fromStdString(m_schema.displayName));
    QString safeKey = QString::fromStdString(m_schema.key);
    safeKey.replace('-', '_');
    m_outputPattern = QString("{input}_%1").arg(safeKey);

    std::string binPath = m_schema.binaryPath.empty() ? RcAstroClient::resolveBinaryPath() : m_schema.binaryPath;
    QString iconPath = RcAstroClient::resolveProductIconPath(binPath, m_schema.key);
    if (!iconPath.isEmpty()) {
        setWindowIcon(QIcon(iconPath));
    }

    buildUi();
    refreshWorkspaceElements();
    updateConditionalStates();
    updateLicenseBanner();
}

int RcAstroDialog::valueToSlider(double val, const RcAstroParameter& p) {
    double lo = p.hasMin ? p.minValue : 0.0;
    double hi = p.hasMax ? p.maxValue : 1.0;
    if (hi <= lo) return 0;
    double clamped = std::clamp(val, lo, hi);
    double t = 0.0;
    if (p.logarithmic && lo > 0.0 && hi > lo) {
        t = (std::log(clamped) - std::log(lo)) / (std::log(hi) - std::log(lo));
    } else {
        t = (clamped - lo) / (hi - lo);
    }
    return std::clamp(static_cast<int>(std::llround(t * kFloatSliderSteps)), 0, kFloatSliderSteps);
}

double RcAstroDialog::sliderToValue(int pos, const RcAstroParameter& p) {
    double lo = p.hasMin ? p.minValue : 0.0;
    double hi = p.hasMax ? p.maxValue : 1.0;
    if (hi <= lo) return lo;
    double t = std::clamp(static_cast<double>(pos) / static_cast<double>(kFloatSliderSteps), 0.0, 1.0);
    if (p.logarithmic && lo > 0.0 && hi > lo) {
        return std::exp(std::log(lo) + t * (std::log(hi) - std::log(lo)));
    }
    return lo + t * (hi - lo);
}

void RcAstroDialog::buildUi() {
    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(15, 15, 15, 15);
    mainLayout->setSpacing(10);

    // Compact license status banner (hidden when permanently licensed)
    m_licenseBanner = new QWidget(this);
    QHBoxLayout* bannerLayout = new QHBoxLayout(m_licenseBanner);
    bannerLayout->setContentsMargins(8, 5, 8, 5);
    bannerLayout->setSpacing(8);
    m_licenseLabel = new QLabel(m_licenseBanner);
    m_licenseLabel->setWordWrap(true);
    bannerLayout->addWidget(m_licenseLabel, 1);
    QPushButton* bannerLicBtn = new QPushButton("License...", m_licenseBanner);
    connect(bannerLicBtn, &QPushButton::clicked, this, &RcAstroDialog::onLicenseClicked);
    bannerLayout->addWidget(bannerLicBtn);
    mainLayout->addWidget(m_licenseBanner);

    // Target & Output section
    QFormLayout* targetForm = new QFormLayout();
    targetForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    targetForm->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    targetForm->setSpacing(6);

    m_targetInputCombo = new QComboBox(this);
    m_targetInputCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    targetForm->addRow("Target Image:", m_targetInputCombo);

    m_inPlaceChk = new QCheckBox("Apply In-Place", this);
    m_inPlaceChk->setChecked(true);
    targetForm->addRow("", m_inPlaceChk);

    m_outputName = new QLineEdit(this);
    m_outputName->setEnabled(false);
    targetForm->addRow("Output Name:", m_outputName);

    connect(m_inPlaceChk, &QCheckBox::toggled, this, [this](bool inPlace) {
        m_outputName->setEnabled(!inPlace);
    });

    connect(m_targetInputCombo, &QComboBox::currentTextChanged, this, [this](const QString& text) {
        if (!text.isEmpty()) {
            QString name = m_outputPattern;
            name.replace("{input}", text);
            m_outputName->setText(name);
        }
    });

    connect(m_outputName, &QLineEdit::textEdited, this, [this](const QString& text) {
        m_outputPattern = text;
    });

    mainLayout->addLayout(targetForm);

    // Build groups from schema (or single fallback group if groups is absent)
    std::vector<RcAstroGroup> effectiveGroups = m_schema.groups;
    if (effectiveGroups.empty()) {
        RcAstroGroup fallback;
        fallback.name = "parametersGroup";
        fallback.label = "Parameters";
        for (const auto& p : m_schema.parameters) {
            fallback.params.push_back(p.name);
        }
        for (const auto& m : m_schema.modes) {
            fallback.modes.push_back(m.name);
        }
        effectiveGroups.push_back(std::move(fallback));
    }

    for (const auto& grp : effectiveGroups) {
        QGroupBox* box = new QGroupBox(QString::fromStdString(grp.label.empty() ? grp.name : grp.label), this);
        if (!grp.description.empty()) {
            box->setToolTip(QString::fromStdString(grp.description));
        }

        QFormLayout* form = new QFormLayout(box);
        form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        form->setSpacing(6);

        for (const std::string& paramName : grp.params) {
            if (const RcAstroParameter* p = m_schema.findParameter(paramName)) {
                addParameterRow(form, *p);
            }
        }

        for (const std::string& modeName : grp.modes) {
            if (const RcAstroMode* m = m_schema.findMode(modeName)) {
                QCheckBox* chk = new QCheckBox(QString::fromStdString(m->label.empty() ? m->name : m->label), box);
                chk->setToolTip(tooltipFor(m->detailedDescriptionHtml, m->description, m->label));
                form->addRow("", chk);

                ModeWidgets mw;
                mw.def = *m;
                mw.checkBox = chk;
                m_modeWidgets[m->name] = mw;

                std::string capturedName = m->name;
                connect(chk, &QCheckBox::toggled, this, [this, capturedName](bool checked) {
                    if (m_updatingControls) return;
                    if (checked) {
                        m_updatingControls = true;
                        for (auto& kv : m_modeWidgets) {
                            if (kv.first != capturedName && kv.second.checkBox) {
                                kv.second.checkBox->setChecked(false);
                            }
                        }
                        m_updatingControls = false;
                    }
                    updateConditionalStates();
                });
            }
        }

        mainLayout->addWidget(box);
        m_groupWidgets.push_back(GroupWidgets{grp, box});
    }

    // Execution options group (only shown when plugin declares compute devices or multiple ML versions)
    const bool showDevicePicker = !m_schema.devices.empty();
    const bool showMlPicker = m_schema.mlVersions.size() > 1;
    if (showDevicePicker || showMlPicker) {
        QGroupBox* execGroup = new QGroupBox("Execution", this);
        QFormLayout* execForm = new QFormLayout(execGroup);
        execForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        execForm->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
        execForm->setSpacing(6);

        if (showDevicePicker) {
            m_deviceCombo = new QComboBox(this);
            m_deviceCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            for (const auto& dev : m_schema.devices) {
                QString label;
                if (dev.kind == "auto") {
                    if (!dev.name.empty()) {
                        label = QString("Auto (%1)").arg(QString::fromStdString(dev.name));
                    } else if (!dev.resolvedDevice.empty()) {
                        label = QString("Auto (%1)").arg(QString::fromStdString(dev.resolvedDevice));
                    } else {
                        label = "Auto";
                    }
                } else if (!dev.name.empty()) {
                    label = QString("%1 — %2").arg(QString::fromStdString(dev.id), QString::fromStdString(dev.name));
                } else {
                    label = QString::fromStdString(dev.id).toUpper();
                }
                m_deviceCombo->addItem(label, QString::fromStdString(dev.id));
            }

            QString prefDev = QString::fromStdString(Preferences::instance().getRcAstroDevice());
            int devIdx = m_deviceCombo->findData(prefDev);
            if (devIdx >= 0) {
                m_deviceCombo->setCurrentIndex(devIdx);
            }
            execForm->addRow("Compute Device:", m_deviceCombo);
        }

        if (showMlPicker) {
            m_mlVersionCombo = new QComboBox(this);
            m_mlVersionCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            m_mlVersionCombo->addItem(
                QString("Latest (ML %1)").arg(RcAstroClient::formatMlVersion(m_schema.mlVersions.front())),
                "");
            for (double ver : m_schema.mlVersions) {
                QString verStr = RcAstroClient::formatMlVersion(ver);
                m_mlVersionCombo->addItem(QString("ML %1").arg(verStr), verStr);
            }
            execForm->addRow("ML Version:", m_mlVersionCombo);
        }

        mainLayout->addWidget(execGroup);
    }
    mainLayout->addStretch(1);

    // Bottom buttons
    QHBoxLayout* btnLayout = new QHBoxLayout();
    QPushButton* resetBtn = new QPushButton("Reset", this);
    connect(resetBtn, &QPushButton::clicked, this, &RcAstroDialog::onResetClicked);
    btnLayout->addWidget(resetBtn);

    if (m_schema.license.present) {
        QPushButton* licenseBtn = new QPushButton("License...", this);
        connect(licenseBtn, &QPushButton::clicked, this, &RcAstroDialog::onLicenseClicked);
        btnLayout->addWidget(licenseBtn);
    }

    btnLayout->addStretch(1);

    QPushButton* closeBtn = new QPushButton("Close", this);
    connect(closeBtn, &QPushButton::clicked, this, &AlgorithmDialog::onClose);
    btnLayout->addWidget(closeBtn);

    m_runBtn = new QPushButton("Run", this);
    m_runBtn->setObjectName("primaryButton");
    connect(m_runBtn, &QPushButton::clicked, this, &RcAstroDialog::onRunClicked);
    btnLayout->addWidget(m_runBtn);

    mainLayout->addLayout(btnLayout);
}

void RcAstroDialog::addParameterRow(QFormLayout* form, const RcAstroParameter& param) {
    QString tip = tooltipFor(param.detailedDescriptionHtml, param.description, param.label);
    ParamWidgets pw;
    pw.def = param;

    if (param.type == "bool") {
        QCheckBox* chk = new QCheckBox(QString::fromStdString(param.label.empty() ? param.name : param.label), this);
        chk->setChecked(param.defaultBool);
        chk->setToolTip(tip);
        pw.checkBox = chk;
        pw.fieldContainer = chk;

        QLabel* emptyLbl = new QLabel("", this);
        pw.labelWidget = emptyLbl;
        form->addRow(emptyLbl, chk);

        connect(chk, &QCheckBox::toggled, this, [this](bool) {
            if (!m_updatingControls) updateConditionalStates();
        });
    } else if (param.type == "int") {
        QLabel* lbl = new QLabel(QString::fromStdString(param.label.empty() ? param.name : param.label) + ":", this);
        lbl->setToolTip(tip);
        pw.labelWidget = lbl;

        QWidget* container = new QWidget(this);
        QHBoxLayout* hl = new QHBoxLayout(container);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(8);

        int lo = param.hasMin ? static_cast<int>(std::llround(param.minValue)) : 0;
        int hi = param.hasMax ? static_cast<int>(std::llround(param.maxValue)) : 100;
        int defVal = static_cast<int>(std::llround(param.defaultNumber));

        QSlider* slider = new QSlider(Qt::Horizontal, container);
        slider->setRange(lo, hi);
        slider->setValue(defVal);
        slider->setToolTip(tip);

        QSpinBox* spin = new QSpinBox(container);
        spin->setRange(lo, hi);
        spin->setValue(defVal);
        if (!param.unit.empty()) {
            spin->setSuffix(" " + QString::fromStdString(param.unit));
        }
        spin->setToolTip(tip);
        spin->setMinimumWidth(75);

        hl->addWidget(slider, 1);
        hl->addWidget(spin);

        pw.slider = slider;
        pw.intSpin = spin;
        pw.fieldContainer = container;
        form->addRow(lbl, container);

        connect(slider, &QSlider::valueChanged, this, [this, spin](int v) {
            if (m_updatingControls) return;
            m_updatingControls = true;
            spin->setValue(v);
            m_updatingControls = false;
            updateConditionalStates();
        });
        connect(spin, QOverload<int>::of(&QSpinBox::valueChanged), this, [this, slider](int v) {
            if (m_updatingControls) return;
            m_updatingControls = true;
            slider->setValue(v);
            m_updatingControls = false;
            updateConditionalStates();
        });
    } else if (param.type == "enum") {
        QLabel* lbl = new QLabel(QString::fromStdString(param.label.empty() ? param.name : param.label) + ":", this);
        lbl->setToolTip(tip);
        pw.labelWidget = lbl;

        QComboBox* combo = new QComboBox(this);
        combo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        combo->setToolTip(tip);
        for (const auto& opt : param.options) {
            combo->addItem(QString::fromStdString(opt.label), QString::fromStdString(opt.value));
        }
        int defIdx = combo->findData(QString::fromStdString(param.defaultString));
        if (defIdx >= 0) combo->setCurrentIndex(defIdx);

        pw.comboBox = combo;
        pw.fieldContainer = combo;
        form->addRow(lbl, combo);

        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
            if (!m_updatingControls) updateConditionalStates();
        });
    } else {
        // "float"
        QLabel* lbl = new QLabel(QString::fromStdString(param.label.empty() ? param.name : param.label) + ":", this);
        lbl->setToolTip(tip);
        pw.labelWidget = lbl;

        QWidget* container = new QWidget(this);
        QHBoxLayout* hl = new QHBoxLayout(container);
        hl->setContentsMargins(0, 0, 0, 0);
        hl->setSpacing(8);

        double lo = param.hasMin ? param.minValue : 0.0;
        double hi = param.hasMax ? param.maxValue : 1.0;

        QSlider* slider = new QSlider(Qt::Horizontal, container);
        slider->setRange(0, kFloatSliderSteps);
        slider->setValue(valueToSlider(param.defaultNumber, param));
        slider->setToolTip(tip);

        QDoubleSpinBox* spin = new QDoubleSpinBox(container);
        spin->setRange(lo, hi);
        spin->setDecimals(std::clamp(param.precision, 0, 6));
        spin->setSingleStep(std::pow(10.0, -std::clamp(param.precision, 0, 4)));
        spin->setValue(param.defaultNumber);
        if (!param.unit.empty()) {
            spin->setSuffix(" " + QString::fromStdString(param.unit));
        }
        spin->setToolTip(tip);
        spin->setMinimumWidth(85);

        hl->addWidget(slider, 1);
        hl->addWidget(spin);

        pw.slider = slider;
        pw.doubleSpin = spin;
        pw.fieldContainer = container;
        form->addRow(lbl, container);

        RcAstroParameter paramCopy = param;
        connect(slider, &QSlider::valueChanged, this, [this, spin, paramCopy](int pos) {
            if (m_updatingControls) return;
            m_updatingControls = true;
            spin->setValue(sliderToValue(pos, paramCopy));
            m_updatingControls = false;
            updateConditionalStates();
        });
        connect(spin, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, [this, slider, paramCopy](double v) {
            if (m_updatingControls) return;
            m_updatingControls = true;
            slider->setValue(valueToSlider(v, paramCopy));
            m_updatingControls = false;
            updateConditionalStates();
        });
    }

    m_paramWidgets[param.name] = pw;
}

void RcAstroDialog::collectCurrentValues(std::map<std::string, bool>& boolVals,
                                         std::map<std::string, double>& numVals,
                                         std::map<std::string, std::string>& strVals) const {
    for (const auto& kv : m_paramWidgets) {
        const ParamWidgets& pw = kv.second;
        if (pw.def.type == "bool" && pw.checkBox) {
            bool b = pw.checkBox->isChecked();
            boolVals[kv.first] = b;
            numVals[kv.first] = b ? 1.0 : 0.0;
        } else if (pw.def.type == "int" && pw.intSpin) {
            numVals[kv.first] = static_cast<double>(pw.intSpin->value());
        } else if (pw.def.type == "float" && pw.doubleSpin) {
            numVals[kv.first] = pw.doubleSpin->value();
        } else if (pw.def.type == "enum" && pw.comboBox) {
            strVals[kv.first] = pw.comboBox->currentData().toString().toStdString();
        }
    }
}

void RcAstroDialog::applyParameterValue(const std::string& paramName,
                                        double numVal,
                                        bool boolVal,
                                        const std::string& strVal) {
    auto it = m_paramWidgets.find(paramName);
    if (it == m_paramWidgets.end()) return;
    ParamWidgets& pw = it->second;
    if (pw.def.type == "bool" && pw.checkBox) {
        pw.checkBox->setChecked(boolVal);
    } else if (pw.def.type == "int" && pw.intSpin && pw.slider) {
        int iv = static_cast<int>(std::llround(numVal));
        pw.intSpin->setValue(iv);
        pw.slider->setValue(iv);
    } else if (pw.def.type == "float" && pw.doubleSpin && pw.slider) {
        pw.doubleSpin->setValue(numVal);
        pw.slider->setValue(valueToSlider(numVal, pw.def));
    } else if (pw.def.type == "enum" && pw.comboBox) {
        int idx = pw.comboBox->findData(QString::fromStdString(strVal));
        if (idx >= 0) pw.comboBox->setCurrentIndex(idx);
    }
}

std::string RcAstroDialog::activeModeName() const {
    for (const auto& kv : m_modeWidgets) {
        if (kv.second.checkBox && kv.second.checkBox->isChecked()) {
            return kv.first;
        }
    }
    return "";
}

void RcAstroDialog::updateConditionalStates() {
    m_updatingControls = true;

    // 1. Apply active mode pins first
    std::set<std::string> pinnedParams;
    std::string modeName = activeModeName();
    if (!modeName.empty()) {
        auto mIt = m_modeWidgets.find(modeName);
        if (mIt != m_modeWidgets.end()) {
            for (const auto& kv : mIt->second.def.pins) {
                pinnedParams.insert(kv.first);
                applyParameterValue(kv.first, kv.second.numberValue, kv.second.boolValue, kv.second.stringValue);
            }
        }
    }

    // 2. Collect values after applying mode pins
    std::map<std::string, bool> boolVals;
    std::map<std::string, double> numVals;
    std::map<std::string, std::string> strVals;
    collectCurrentValues(boolVals, numVals, strVals);

    // 3. Apply disabledIf and mode pinning enable/disable states
    for (auto& kv : m_paramWidgets) {
        ParamWidgets& pw = kv.second;
        bool isPinned = pinnedParams.count(kv.first) > 0;
        bool isDisabledByExpr = !pw.def.disabledIf.empty() &&
                                RcAstroClient::evaluateCondition(pw.def.disabledIf, boolVals, numVals, strVals);

        if (!isPinned && isDisabledByExpr && pw.def.hasDisabledValue) {
            applyParameterValue(kv.first, pw.def.disabledNumber, pw.def.disabledBool, pw.def.disabledString);
            if (pw.def.type == "bool") {
                boolVals[kv.first] = pw.def.disabledBool;
                numVals[kv.first] = pw.def.disabledBool ? 1.0 : 0.0;
            } else if (pw.def.type == "int" || pw.def.type == "float") {
                numVals[kv.first] = pw.def.disabledNumber;
            } else if (pw.def.type == "enum") {
                strVals[kv.first] = pw.def.disabledString;
            }
        }

        bool enabled = !isPinned && !isDisabledByExpr;
        if (pw.labelWidget) pw.labelWidget->setEnabled(enabled);
        if (pw.fieldContainer) pw.fieldContainer->setEnabled(enabled);
    }

    // 4. Apply visibleIf for parameters
    for (auto& kv : m_paramWidgets) {
        ParamWidgets& pw = kv.second;
        bool visible = pw.def.visibleIf.empty() ||
                       RcAstroClient::evaluateCondition(pw.def.visibleIf, boolVals, numVals, strVals);
        if (pw.labelWidget) pw.labelWidget->setVisible(visible);
        if (pw.fieldContainer) pw.fieldContainer->setVisible(visible);
    }

    // 5. Apply visibleIf for groups
    for (auto& gw : m_groupWidgets) {
        if (!gw.groupBox) continue;
        bool visible = gw.def.visibleIf.empty() ||
                       RcAstroClient::evaluateCondition(gw.def.visibleIf, boolVals, numVals, strVals);
        gw.groupBox->setVisible(visible);
    }

    m_updatingControls = false;
}

void RcAstroDialog::updateLicenseBanner() {
    if (!m_licenseBanner || !m_licenseLabel) return;
    if (!m_schema.license.present) {
        m_licenseBanner->setVisible(false);
        return;
    }
    if (m_schema.license.valid) {
        if (m_schema.license.status == "trial" && !m_schema.license.message.empty()) {
            m_licenseBanner->setStyleSheet("QWidget { background-color: #2e2a1e; border: 1px solid #66582c; border-radius: 3px; }");
            m_licenseLabel->setStyleSheet("color: #e8c76b; font-size: 11px;");
            m_licenseLabel->setText(QString::fromStdString(m_schema.license.message));
            m_licenseBanner->setVisible(true);
        } else {
            m_licenseBanner->setVisible(false);
        }
    } else {
        m_licenseBanner->setStyleSheet("QWidget { background-color: #362222; border: 1px solid #7a3c3c; border-radius: 3px; }");
        m_licenseLabel->setStyleSheet("color: #f0a0a0; font-size: 11px;");
        QString msg = m_schema.license.message.empty()
                          ? "A license is required to use this product."
                          : QString::fromStdString(m_schema.license.message);
        m_licenseLabel->setText(msg);
        m_licenseBanner->setVisible(true);
    }
}

void RcAstroDialog::updateLicenseStatus(const RcAstroLicense& license) {
    m_schema.license = license;
    updateLicenseBanner();
}

void RcAstroDialog::refreshWorkspaceElements() {
    if (!m_targetInputCombo) return;
    QString prevSelection = m_targetInputCombo->currentText();

    m_targetInputCombo->blockSignals(true);
    m_targetInputCombo->clear();

    for (const auto& name : m_workspace.elementNames()) {
        WorkspaceElement elem = m_workspace.getElement(name);
        if (std::holds_alternative<GrayscaleImagePtr>(elem) || std::holds_alternative<RGBImagePtr>(elem)) {
            m_targetInputCombo->addItem(QString::fromStdString(name));
        }
    }

    // Prefer active image window if available
    QString preferred = prevSelection;
    if (auto* activeWin = getActiveImageWindow()) {
        QString activeName = activeWin->name();
        if (m_targetInputCombo->findText(activeName) >= 0) {
            preferred = activeName;
        }
    }

    int idx = m_targetInputCombo->findText(preferred);
    if (idx >= 0) {
        m_targetInputCombo->setCurrentIndex(idx);
    } else if (m_targetInputCombo->count() > 0) {
        m_targetInputCombo->setCurrentIndex(0);
    }
    m_targetInputCombo->blockSignals(false);

    QString currentText = m_targetInputCombo->currentText();
    if (!currentText.isEmpty()) {
        QString out = m_outputPattern;
        out.replace("{input}", currentText);
        m_outputName->setText(out);
    }
}

std::map<std::string, std::string> RcAstroDialog::getConfig() const {
    std::map<std::string, std::string> cfg;
    if (m_algorithmOverride.empty()) {
        cfg["product"] = m_schema.key;
        if (!m_schema.displayName.empty()) {
            cfg["product_name"] = m_schema.displayName;
        }
        if (!m_schema.binaryPath.empty()) {
            cfg["plugin_binary"] = m_schema.binaryPath;
        }
    }

    QString target = m_targetInputCombo ? m_targetInputCombo->currentText().trimmed() : "";
    cfg["input_name"] = target.toStdString();
    cfg["target"] = target.toStdString();

    if (m_inPlaceChk && m_inPlaceChk->isChecked()) {
        cfg["output_name"] = target.toStdString();
    } else {
        QString out = m_outputName ? m_outputName->text().trimmed() : "";
        cfg["output_name"] = out.isEmpty() ? target.toStdString() : out.toStdString();
    }

    if (m_deviceCombo) {
        cfg["device"] = m_deviceCombo->currentData().toString().toStdString();
    }

    if (m_mlVersionCombo) {
        QString mlVer = m_mlVersionCombo->currentData().toString();
        if (!mlVer.isEmpty()) {
            cfg["ml_version"] = mlVer.toStdString();
        }
    }

    std::string mode = activeModeName();
    if (!mode.empty()) {
        cfg["mode"] = mode;
    }

    for (const auto& kv : m_paramWidgets) {
        const ParamWidgets& pw = kv.second;
        std::string key = "param_" + kv.first;
        if (pw.def.type == "bool" && pw.checkBox) {
            cfg[key] = pw.checkBox->isChecked() ? "true" : "false";
        } else if (pw.def.type == "int" && pw.intSpin) {
            cfg[key] = std::to_string(pw.intSpin->value());
        } else if (pw.def.type == "float" && pw.doubleSpin) {
            cfg[key] = QString::number(pw.doubleSpin->value(), 'f', pw.def.precision).toStdString();
        } else if (pw.def.type == "enum" && pw.comboBox) {
            cfg[key] = pw.comboBox->currentData().toString().toStdString();
        }
    }

    return cfg;
}

QJsonObject RcAstroDialog::serializeState() const {
    QJsonObject obj;
    obj["in_place"] = m_inPlaceChk ? m_inPlaceChk->isChecked() : true;
    obj["output_pattern"] = m_outputPattern;
    if (m_deviceCombo) {
        obj["device"] = m_deviceCombo->currentData().toString();
    }
    if (m_mlVersionCombo) {
        obj["ml_version"] = m_mlVersionCombo->currentData().toString();
    }
    obj["mode"] = QString::fromStdString(activeModeName());

    QJsonObject paramsObj;
    for (const auto& kv : m_paramWidgets) {
        const ParamWidgets& pw = kv.second;
        QString k = QString::fromStdString(kv.first);
        if (pw.def.type == "bool" && pw.checkBox) {
            paramsObj[k] = pw.checkBox->isChecked();
        } else if (pw.def.type == "int" && pw.intSpin) {
            paramsObj[k] = pw.intSpin->value();
        } else if (pw.def.type == "float" && pw.doubleSpin) {
            paramsObj[k] = pw.doubleSpin->value();
        } else if (pw.def.type == "enum" && pw.comboBox) {
            paramsObj[k] = pw.comboBox->currentData().toString();
        }
    }
    obj["params"] = paramsObj;
    return obj;
}

void RcAstroDialog::restoreState(const QJsonObject& obj) {
    if (obj.isEmpty()) return;
    m_updatingControls = true;

    if (obj.contains("in_place") && m_inPlaceChk) {
        m_inPlaceChk->setChecked(obj.value("in_place").toBool(true));
    }
    if (obj.contains("output_pattern")) {
        m_outputPattern = obj.value("output_pattern").toString(m_outputPattern);
    }
    if (obj.contains("device") && m_deviceCombo) {
        int idx = m_deviceCombo->findData(obj.value("device").toString());
        if (idx >= 0) m_deviceCombo->setCurrentIndex(idx);
    }
    if (obj.contains("ml_version") && m_mlVersionCombo) {
        int idx = m_mlVersionCombo->findData(obj.value("ml_version").toString());
        if (idx >= 0) m_mlVersionCombo->setCurrentIndex(idx);
    }

    QString savedMode = obj.value("mode").toString();
    for (auto& kv : m_modeWidgets) {
        if (kv.second.checkBox) {
            kv.second.checkBox->setChecked(QString::fromStdString(kv.first) == savedMode);
        }
    }

    QJsonObject paramsObj = obj.value("params").toObject();
    for (auto& kv : m_paramWidgets) {
        QString k = QString::fromStdString(kv.first);
        if (!paramsObj.contains(k)) continue;
        QJsonValue v = paramsObj.value(k);
        applyParameterValue(kv.first, v.toDouble(), v.toBool(), v.toString().toStdString());
    }

    m_updatingControls = false;
    updateConditionalStates();
}

void RcAstroDialog::onResetClicked() {
    m_updatingControls = true;
    for (auto& kv : m_modeWidgets) {
        if (kv.second.checkBox) kv.second.checkBox->setChecked(false);
    }
    for (auto& kv : m_paramWidgets) {
        const RcAstroParameter& p = kv.second.def;
        applyParameterValue(kv.first, p.defaultNumber, p.defaultBool, p.defaultString);
    }
    m_updatingControls = false;
    updateConditionalStates();
}

void RcAstroDialog::onRunClicked() {
    QString target = m_targetInputCombo ? m_targetInputCombo->currentText().trimmed() : "";
    if (target.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), "Please select a target image first.");
        return;
    }
    std::string algo = m_algorithmOverride.empty() ? "RcAstro" : m_algorithmOverride;
    emit algorithmExecuted(algo, getConfig());
}

void RcAstroDialog::onLicenseClicked() {
    QDialog dlg(this);
    dlg.setWindowTitle("RC-Astro Licensing");
    dlg.resize(480, 340);
    dlg.setStyleSheet(styleSheet());

    QVBoxLayout* layout = new QVBoxLayout(&dlg);
    layout->setContentsMargins(14, 14, 14, 14);
    layout->setSpacing(10);

    QLabel* infoLbl = new QLabel(
        "Manage your RC-Astro CLI account license. Obtain an 8-letter activation code "
        "from your RC-Astro account page, then enter it below to activate all owned products.",
        &dlg);
    infoLbl->setWordWrap(true);
    layout->addWidget(infoLbl);

    QPlainTextEdit* statusBox = new QPlainTextEdit(&dlg);
    statusBox->setReadOnly(true);
    statusBox->setStyleSheet("QPlainTextEdit { background-color: #181818; color: #dcdcdc; border: 1px solid #444; font-family: monospace; font-size: 11px; }");
    layout->addWidget(statusBox, 1);

    auto renderReport = [&](const RcAstroLicenseReport& rep, const std::string& errStr) {
        QString text;
        if (!rep.accountEmail.empty()) {
            text += QString("Account: %1\n").arg(QString::fromStdString(rep.accountEmail));
        } else {
            text += "Account: Not registered on this computer\n";
        }
        if (!rep.computer.empty()) {
            text += QString("Computer: %1\n").arg(QString::fromStdString(rep.computer));
        }
        text += "\n";
        for (const auto& e : rep.entries) {
            text += QString("%1 (%2): %3\n")
                        .arg(QString::fromStdString(e.name),
                             QString::fromStdString(e.product),
                             QString::fromStdString(e.message));
        }
        if (rep.attention.present) {
            text += QString("\nAction needed: %1\nRun in terminal: %2\n")
                        .arg(QString::fromStdString(rep.attention.message),
                             QString::fromStdString(rep.attention.command));
        }
        if (!errStr.empty()) {
            text += QString("\nNote: %1\n").arg(QString::fromStdString(errStr));
        }
        statusBox->setPlainText(text.trimmed());
    };

    // Initial check (live online check per README-DEVS section 16)
    RcAstroLicenseReport initRep;
    std::string initErr;
    if (RcAstroClient::runLicenseCommand({}, initRep, &initErr, m_schema.binaryPath, m_schema.schemaVersion)) {
        renderReport(initRep, initErr);
    } else {
        // Offline fallback: show local status from schema
        QString fallback = QString("%1: %2\n").arg(QString::fromStdString(m_schema.displayName),
                                                   QString::fromStdString(m_schema.license.message));
        if (!initErr.empty()) {
            fallback += QString("\nLive check unavailable: %1").arg(QString::fromStdString(initErr));
        }
        statusBox->setPlainText(fallback);
    }

    QHBoxLayout* codeLayout = new QHBoxLayout();
    QLineEdit* codeEdit = new QLineEdit(&dlg);
    codeEdit->setPlaceholderText("Enter 8-letter activation code...");
    QPushButton* activateBtn = new QPushButton("Activate Code", &dlg);
    activateBtn->setObjectName("primaryButton");
    codeLayout->addWidget(codeEdit, 1);
    codeLayout->addWidget(activateBtn);
    layout->addLayout(codeLayout);

    QHBoxLayout* bottomLayout = new QHBoxLayout();
    QString actUrl = m_schema.activationUrl.empty()
                         ? "https://www.rc-astro.com/account"
                         : QString::fromStdString(m_schema.activationUrl);
    QPushButton* getCodeBtn = new QPushButton("Get Code...", &dlg);
    connect(getCodeBtn, &QPushButton::clicked, &dlg, [actUrl]() {
        QDesktopServices::openUrl(QUrl(actUrl));
    });
    bottomLayout->addWidget(getCodeBtn);

    QPushButton* refreshBtn = new QPushButton("Refresh Status", &dlg);
    bottomLayout->addWidget(refreshBtn);
    bottomLayout->addStretch(1);

    QPushButton* closeBtn = new QPushButton("Close", &dlg);
    connect(closeBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
    bottomLayout->addWidget(closeBtn);
    layout->addLayout(bottomLayout);

    auto refreshSelfSchema = [&]() {
        RcAstroProductSchema updated;
        if (RcAstroClient::queryProductSchema(m_schema.key, updated, nullptr, m_schema.binaryPath, m_schema.schemaVersion)) {
            m_schema.license = updated.license;
            updateLicenseBanner();
            emit licenseStatusChanged();
        }
    };

    connect(activateBtn, &QPushButton::clicked, &dlg, [&]() {
        QString code = codeEdit->text().trimmed();
        if (code.isEmpty()) return;
        RcAstroLicenseReport rep;
        std::string err;
        RcAstroClient::runLicenseCommand({code}, rep, &err, m_schema.binaryPath, m_schema.schemaVersion);
        renderReport(rep, err);
        codeEdit->clear();
        refreshSelfSchema();
    });

    connect(refreshBtn, &QPushButton::clicked, &dlg, [&]() {
        RcAstroLicenseReport rep;
        std::string err;
        RcAstroClient::runLicenseCommand({}, rep, &err, m_schema.binaryPath, m_schema.schemaVersion);
        renderReport(rep, err);
        refreshSelfSchema();
    });

    dlg.exec();
}

} // namespace blastro
