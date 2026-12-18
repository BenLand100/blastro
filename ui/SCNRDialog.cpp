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

#include "ui/SCNRDialog.h"
#include "ui/WorkspaceArea.h"
#include "ui/WorkspaceImageWindow.h"
#include "algorithms/SCNRAlgorithm.h"
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QFormLayout>
#include <QGroupBox>
#include <QPushButton>
#include <QMessageBox>
#include <QHideEvent>

namespace blastro {

SCNRDialog::SCNRDialog(WorkspaceRegistry& workspace, QWidget* parent)
    : AlgorithmDialog(workspace, parent) {

    setWindowTitle("SCNR — Subtractive Chromatic Noise Reduction");

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(15, 15, 15, 15);
    mainLayout->setSpacing(12);

    QGroupBox* group = new QGroupBox("Chromatic Noise Suppression", this);
    QFormLayout* form = new QFormLayout(group);
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setSpacing(10);

    m_colorCombo = new QComboBox(this);
    m_colorCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_colorCombo->addItem("Green (Default)", "green");
    m_colorCombo->addItem("Red", "red");
    m_colorCombo->addItem("Blue", "blue");
    form->addRow("Color to Remove:", m_colorCombo);

    m_protectionCombo = new QComboBox(this);
    m_protectionCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_protectionCombo->addItem("Average Neutral", "average_neutral");
    m_protectionCombo->addItem("Maximum Neutral", "maximum_neutral");
    m_protectionCombo->addItem("Minimum Neutral", "minimum_neutral");
    m_protectionCombo->addItem("Maximum Mask", "maximum_mask");
    m_protectionCombo->addItem("Additive Mask", "additive_mask");
    form->addRow("Protection Method:", m_protectionCombo);

    QHBoxLayout* amountLayout = new QHBoxLayout();
    m_amountSlider = new QSlider(Qt::Horizontal, this);
    m_amountSlider->setRange(0, 100);
    m_amountSlider->setValue(100);
    m_amountSpin = new QDoubleSpinBox(this);
    m_amountSpin->setRange(0.0, 1.0);
    m_amountSpin->setSingleStep(0.05);
    m_amountSpin->setDecimals(2);
    m_amountSpin->setValue(1.0);
    amountLayout->addWidget(m_amountSlider, 1);
    amountLayout->addWidget(m_amountSpin);
    form->addRow("Amount:", amountLayout);

    m_preserveLightnessChk = new QCheckBox("Preserve Lightness", this);
    m_preserveLightnessChk->setChecked(true);
    form->addRow("", m_preserveLightnessChk);

    mainLayout->addWidget(group);
    mainLayout->addStretch(1);

    QHBoxLayout* previewLayout = new QHBoxLayout();
    m_previewChk = new QCheckBox("Live Preview", this);
    m_previewChk->setChecked(false);
    previewLayout->addWidget(m_previewChk);
    previewLayout->addStretch(1);
    mainLayout->addLayout(previewLayout);

    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->addStretch(1);

    QPushButton* closeBtn = new QPushButton("Close", this);
    connect(closeBtn, &QPushButton::clicked, this, &AlgorithmDialog::onClose);
    btnLayout->addWidget(closeBtn);

    QPushButton* applyBtn = new QPushButton("Apply", this);
    applyBtn->setObjectName("primaryButton");
    connect(applyBtn, &QPushButton::clicked, this, &SCNRDialog::onApplyClicked);
    btnLayout->addWidget(applyBtn);

    mainLayout->addLayout(btnLayout);

    m_previewTimer = new QTimer(this);
    m_previewTimer->setSingleShot(true);
    m_previewTimer->setInterval(80);
    connect(m_previewTimer, &QTimer::timeout, this, &SCNRDialog::updatePreview);

    connect(m_amountSlider, &QSlider::valueChanged, this, [this](int v) {
        m_amountSpin->blockSignals(true);
        m_amountSpin->setValue(v / 100.0);
        m_amountSpin->blockSignals(false);
        schedulePreview();
    });
    connect(m_amountSpin, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double v) {
        m_amountSlider->blockSignals(true);
        m_amountSlider->setValue(static_cast<int>(std::round(v * 100.0)));
        m_amountSlider->blockSignals(false);
        schedulePreview();
    });
    connect(m_colorCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &SCNRDialog::schedulePreview);
    connect(m_protectionCombo, qOverload<int>(&QComboBox::currentIndexChanged), this, &SCNRDialog::schedulePreview);
    connect(m_preserveLightnessChk, &QCheckBox::toggled, this, &SCNRDialog::schedulePreview);
    connect(m_previewChk, &QCheckBox::toggled, this, [this](bool checked) {
        if (checked) {
            updatePreview();
        } else {
            clearPreview();
        }
    });
}

SCNRDialog::~SCNRDialog() {
    clearPreview();
}

void SCNRDialog::hideEvent(QHideEvent* event) {
    clearPreview();
    AlgorithmDialog::hideEvent(event);
}

void SCNRDialog::schedulePreview() {
    if (m_previewChk && m_previewChk->isChecked()) {
        m_previewTimer->start();
    }
}

void SCNRDialog::updatePreview() {
    if (!m_previewChk || !m_previewChk->isChecked()) return;

    WorkspaceImageWindow* win = nullptr;
    if (m_trackedSub) {
        win = qobject_cast<WorkspaceImageWindow*>(m_trackedSub->widget());
    }
    if (!win) {
        win = getActiveImageWindow();
        if (win) {
            if (auto* mdi = findWorkspaceArea()) {
                for (auto* sub : mdi->subWindowList()) {
                    if (qobject_cast<WorkspaceImageWindow*>(sub->widget()) == win) {
                        m_trackedSub = sub;
                        break;
                    }
                }
            }
        }
    }
    if (!win) return;

    ImageVariant orig = win->originalImage();
    if (!std::holds_alternative<RGBImagePtr>(orig)) return;

    auto rgb = std::get<RGBImagePtr>(orig);
    auto preview = SCNRAlgorithm::applySCNR(
        rgb,
        m_colorCombo->currentData().toString().toStdString(),
        m_protectionCombo->currentData().toString().toStdString(),
        m_amountSpin->value(),
        m_preserveLightnessChk->isChecked());
    win->setPreviewImage(preview);
}

void SCNRDialog::onApplyClicked() {
    WorkspaceImageWindow* win = nullptr;
    if (m_trackedSub) {
        win = qobject_cast<WorkspaceImageWindow*>(m_trackedSub->widget());
    }
    if (!win) {
        win = getActiveImageWindow();
    }
    if (!win) {
        QMessageBox::warning(this, "SCNR Error", "No active RGB image found.");
        return;
    }
    if (!std::holds_alternative<RGBImagePtr>(win->originalImage())) {
        QMessageBox::warning(this, "SCNR Error", "SCNR requires an RGB color image.");
        return;
    }

    std::string targetName = win->name().toStdString();
    clearPreview();

    auto config = getConfig();
    config["input_name"] = targetName;
    config["output_name"] = targetName;
    emit algorithmExecuted(algorithmName(), config);
}

std::map<std::string, std::string> SCNRDialog::getConfig() const {
    std::map<std::string, std::string> config;
    config["color"] = m_colorCombo->currentData().toString().toStdString();
    config["protection"] = m_protectionCombo->currentData().toString().toStdString();
    config["amount"] = std::to_string(m_amountSpin->value());
    config["preserve_lightness"] = m_preserveLightnessChk->isChecked() ? "true" : "false";
    if (auto* win = getActiveImageWindow()) {
        std::string activeName = win->name().toStdString();
        config["input_name"] = activeName;
        config["output_name"] = activeName;
    }
    return config;
}

bool SCNRDialog::hasActivePreview() const {
    return m_previewChk && m_previewChk->isChecked();
}

void SCNRDialog::clearPreview() {
    if (m_previewTimer) m_previewTimer->stop();
    WorkspaceImageWindow* win = nullptr;
    if (m_trackedSub) {
        win = qobject_cast<WorkspaceImageWindow*>(m_trackedSub->widget());
    } else {
        win = getActiveImageWindow();
    }
    if (m_previewChk) {
        m_previewChk->blockSignals(true);
        m_previewChk->setChecked(false);
        m_previewChk->blockSignals(false);
    }
    if (win) {
        win->restoreOriginalImage();
    }
    m_trackedSub = nullptr;
}

QMdiSubWindow* SCNRDialog::getTargetWindow() const {
    return m_trackedSub;
}

QJsonObject SCNRDialog::serializeState() const {
    QJsonObject obj;
    obj["color"] = m_colorCombo->currentData().toString();
    obj["protection"] = m_protectionCombo->currentData().toString();
    obj["amount"] = m_amountSpin->value();
    obj["preserve_lightness"] = m_preserveLightnessChk->isChecked();
    return obj;
}

void SCNRDialog::restoreState(const QJsonObject& obj) {
    if (obj.contains("color")) {
        int idx = m_colorCombo->findData(obj["color"].toString());
        if (idx >= 0) m_colorCombo->setCurrentIndex(idx);
    }
    if (obj.contains("protection")) {
        int idx = m_protectionCombo->findData(obj["protection"].toString());
        if (idx >= 0) m_protectionCombo->setCurrentIndex(idx);
    }
    if (obj.contains("amount")) {
        m_amountSpin->setValue(obj["amount"].toDouble());
    }
    if (obj.contains("preserve_lightness")) {
        m_preserveLightnessChk->setChecked(obj["preserve_lightness"].toBool());
    }
}

} // namespace blastro
