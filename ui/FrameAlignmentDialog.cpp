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

#include "ui/FrameAlignmentDialog.h"
#include "algorithms/FrameAlignmentAlgorithm.h"
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QVBoxLayout>

namespace blastro {

FrameAlignmentDialog::FrameAlignmentDialog(WorkspaceRegistry& workspace, QWidget* parent)
    : AlgorithmDialog(workspace, parent) {

    setWindowTitle("Frame Alignment");

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(15, 15, 15, 15);
    mainLayout->setSpacing(10);

    // -------------------------------------------------------------------------
    // 1. Images Group
    // -------------------------------------------------------------------------
    QGroupBox* imagesGroup = new QGroupBox("Images", this);
    QFormLayout* imgForm = new QFormLayout(imagesGroup);
    imgForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    imgForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    imgForm->setSpacing(6);

    m_refCombo = new QComboBox(imagesGroup);
    m_refCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_refCombo->setToolTip("Reference image whose pixel grid, dimensions, and WCS define the output space.");
    imgForm->addRow("Reference Image:", m_refCombo);

    m_refStatusLbl = new QLabel(imagesGroup);
    m_refStatusLbl->setStyleSheet("color: #9aa0a6; font-size: 11px;");
    imgForm->addRow("", m_refStatusLbl);

    QHBoxLayout* targetRow = new QHBoxLayout();
    targetRow->setSpacing(6);
    m_targetCombo = new QComboBox(imagesGroup);
    m_targetCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_targetCombo->setToolTip("Target (moving) image to transform into the reference image's coordinate space.");
    m_swapBtn = new QPushButton("Swap", imagesGroup);
    m_swapBtn->setFixedWidth(56);
    m_swapBtn->setToolTip("Swap Reference and Target images.");
    targetRow->addWidget(m_targetCombo, 1);
    targetRow->addWidget(m_swapBtn);
    imgForm->addRow("Target Image:", targetRow);

    m_targetStatusLbl = new QLabel(imagesGroup);
    m_targetStatusLbl->setStyleSheet("color: #9aa0a6; font-size: 11px;");
    imgForm->addRow("", m_targetStatusLbl);

    m_outputEdit = new QLineEdit(imagesGroup);
    m_outputEdit->setPlaceholderText("<target>_aligned");
    imgForm->addRow("Output Name:", m_outputEdit);

    mainLayout->addWidget(imagesGroup);

    // -------------------------------------------------------------------------
    // 2. Alignment Method Group
    // -------------------------------------------------------------------------
    QGroupBox* methodGroup = new QGroupBox("Alignment Method", this);
    QFormLayout* methodForm = new QFormLayout(methodGroup);
    methodForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    methodForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    methodForm->setSpacing(6);

    m_methodCombo = new QComboBox(methodGroup);
    m_methodCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_methodCombo->addItem("Auto (WCS if solved, else Constellation)", "auto");
    m_methodCombo->addItem("Image Solution (WCS Reprojection)", "wcs");
    m_methodCombo->addItem("Constellation Matching (Stars)", "constellation");
    methodForm->addRow("Method:", m_methodCombo);

    m_methodHintLbl = new QLabel(methodGroup);
    m_methodHintLbl->setWordWrap(true);
    m_methodHintLbl->setStyleSheet("color: #9aa0a6; font-size: 11px;");
    methodForm->addRow("", m_methodHintLbl);

    mainLayout->addWidget(methodGroup);

    // -------------------------------------------------------------------------
    // 3. Constellation Matching Options Group
    // -------------------------------------------------------------------------
    m_constellationGroup = new QGroupBox("Constellation Matching Options", this);
    QFormLayout* constForm = new QFormLayout(m_constellationGroup);
    constForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    constForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    constForm->setSpacing(6);

    m_modelCombo = new QComboBox(m_constellationGroup);
    m_modelCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_modelCombo->addItem("Affine (Rotation, Scale, Shear, Flip)", "affine");
    m_modelCombo->addItem("Rigid (Rotation & Translation Only)", "rigid");
    constForm->addRow("Transform Model:", m_modelCombo);

    m_allowScaleChk = new QCheckBox("Allow Scale / Focal Length Difference", m_constellationGroup);
    m_allowScaleChk->setChecked(true);
    m_allowScaleChk->setToolTip("Permits triangle matching across different pixel scales, focal lengths, binning, or mirror flips.");
    constForm->addRow("", m_allowScaleChk);

    m_snrSpin = new QDoubleSpinBox(m_constellationGroup);
    m_snrSpin->setRange(1.0, 100.0);
    m_snrSpin->setSingleStep(0.5);
    m_snrSpin->setDecimals(1);
    m_snrSpin->setValue(5.0);
    constForm->addRow("Min Star SNR:", m_snrSpin);

    m_maxStarsSpin = new QSpinBox(m_constellationGroup);
    m_maxStarsSpin->setRange(10, 2000);
    m_maxStarsSpin->setSingleStep(50);
    m_maxStarsSpin->setValue(250);
    constForm->addRow("Max Stars:", m_maxStarsSpin);

    m_tolSpin = new QDoubleSpinBox(m_constellationGroup);
    m_tolSpin->setRange(0.2, 20.0);
    m_tolSpin->setSingleStep(0.25);
    m_tolSpin->setDecimals(2);
    m_tolSpin->setValue(2.0);
    m_tolSpin->setSuffix(" px");
    constForm->addRow("Match Tolerance:", m_tolSpin);

    mainLayout->addWidget(m_constellationGroup);

    // -------------------------------------------------------------------------
    // 4. Resampling & Output Group
    // -------------------------------------------------------------------------
    QGroupBox* warpGroup = new QGroupBox("Resampling", this);
    QFormLayout* warpForm = new QFormLayout(warpGroup);
    warpForm->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    warpForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    warpForm->setSpacing(6);

    m_interpCombo = new QComboBox(warpGroup);
    m_interpCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_interpCombo->addItem("Lanczos-3 (Sharp, Recommended)", "lanczos3");
    m_interpCombo->addItem("Lanczos-4 (Sharpest)", "lanczos4");
    m_interpCombo->addItem("Bicubic", "bicubic");
    m_interpCombo->addItem("Bilinear (Fast)", "bilinear");
    warpForm->addRow("Interpolation:", m_interpCombo);

    m_fillModeCombo = new QComboBox(warpGroup);
    m_fillModeCombo->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_fillModeCombo->addItem("Black (0.0)", "zero");
    m_fillModeCombo->addItem("NaN (Transparent / Mask)", "nan");
    warpForm->addRow("Out-of-Bounds Fill:", m_fillModeCombo);

    mainLayout->addWidget(warpGroup);

    // -------------------------------------------------------------------------
    // 5. Action Buttons
    // -------------------------------------------------------------------------
    QHBoxLayout* btnLayout = new QHBoxLayout();
    btnLayout->setSpacing(8);
    QPushButton* resetBtn = new QPushButton("Reset", this);
    QPushButton* applyBtn = new QPushButton("Align Frame", this);
    applyBtn->setDefault(true);
    btnLayout->addStretch(1);
    btnLayout->addWidget(resetBtn);
    btnLayout->addWidget(applyBtn);
    mainLayout->addLayout(btnLayout);

    // Connections
    connect(m_refCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &FrameAlignmentDialog::onReferenceChanged);
    connect(m_targetCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &FrameAlignmentDialog::onTargetChanged);
    connect(m_swapBtn, &QPushButton::clicked,
            this, &FrameAlignmentDialog::onSwapClicked);
    connect(m_outputEdit, &QLineEdit::textEdited, this, [this]() {
        m_userEditedOutput = true;
    });
    connect(m_methodCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &FrameAlignmentDialog::onMethodChanged);
    connect(m_modelCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &FrameAlignmentDialog::onTransformModelChanged);
    connect(resetBtn, &QPushButton::clicked,
            this, &FrameAlignmentDialog::onResetClicked);
    connect(applyBtn, &QPushButton::clicked,
            this, &FrameAlignmentDialog::onApplyClicked);

    setMinimumWidth(420);
    refreshWorkspaceElements();
    onMethodChanged();
    onTransformModelChanged();
}

QString FrameAlignmentDialog::formatImageSummary(const std::string& name, bool& outHasWcs) const {
    outHasWcs = false;
    if (name.empty() || !m_workspace.contains(name)) {
        return "No image selected";
    }
    WorkspaceElement elem = m_workspace.getElement(name);
    int w = 0, h = 0;
    QString typeStr;
    ImageMetadata meta;
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        auto g = std::get<GrayscaleImagePtr>(elem);
        if (!g) return "Invalid image";
        w = g->width(); h = g->height();
        typeStr = "Mono";
        meta = g->metadata();
    } else if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto rgb = std::get<RGBImagePtr>(elem);
        if (!rgb) return "Invalid image";
        w = rgb->width(); h = rgb->height();
        typeStr = "RGB";
        meta = rgb->metadata();
    } else {
        return "Not a single image";
    }

    FrameAlignmentAlgorithm::WcsModel model;
    outHasWcs = FrameAlignmentAlgorithm::WcsModel::fromMetadata(meta, w, h, model);
    if (outHasWcs) {
        return QString("%1×%2 %3  •  WCS Solved (%4\"/px)")
            .arg(w).arg(h).arg(typeStr).arg(model.pixelScaleArcsec, 0, 'f', 2);
    }
    return QString("%1×%2 %3  •  No WCS solution").arg(w).arg(h).arg(typeStr);
}

void FrameAlignmentDialog::refreshWorkspaceElements() {
    m_refreshing = true;
    const QString prevRef = m_refCombo->currentText();
    const QString prevTgt = m_targetCombo->currentText();

    m_refCombo->blockSignals(true);
    m_targetCombo->blockSignals(true);
    m_refCombo->clear();
    m_targetCombo->clear();

    QStringList singleImages;
    for (const auto& name : m_workspace.elementNames()) {
        WorkspaceElement elem = m_workspace.getElement(name);
        if (std::holds_alternative<GrayscaleImagePtr>(elem) ||
            std::holds_alternative<RGBImagePtr>(elem)) {
            singleImages.append(QString::fromStdString(name));
        }
    }

    m_refCombo->addItems(singleImages);
    m_targetCombo->addItems(singleImages);

    int refIdx = m_refCombo->findText(prevRef);
    int tgtIdx = m_targetCombo->findText(prevTgt);

    if (refIdx >= 0) {
        m_refCombo->setCurrentIndex(refIdx);
    } else if (m_refCombo->count() > 0) {
        m_refCombo->setCurrentIndex(0);
    }

    if (tgtIdx >= 0) {
        m_targetCombo->setCurrentIndex(tgtIdx);
    } else if (m_targetCombo->count() > 1) {
        m_targetCombo->setCurrentIndex(m_refCombo->currentIndex() == 0 ? 1 : 0);
    } else if (m_targetCombo->count() > 0) {
        m_targetCombo->setCurrentIndex(0);
    }

    m_refCombo->blockSignals(false);
    m_targetCombo->blockSignals(false);
    m_refreshing = false;

    if (!m_userEditedOutput) {
        updateDefaultOutputName();
    }
    updateStatusLabels();
}

void FrameAlignmentDialog::updateDefaultOutputName() {
    const QString tgt = m_targetCombo->currentText();
    if (!tgt.isEmpty()) {
        m_outputEdit->setText(tgt + "_aligned");
    } else {
        m_outputEdit->clear();
    }
}

void FrameAlignmentDialog::updateStatusLabels() {
    bool refWcs = false;
    bool tgtWcs = false;
    m_refStatusLbl->setText(formatImageSummary(m_refCombo->currentText().toStdString(), refWcs));
    m_targetStatusLbl->setText(formatImageSummary(m_targetCombo->currentText().toStdString(), tgtWcs));

    const QString method = m_methodCombo->currentData().toString();
    if (method == "auto") {
        if (refWcs && tgtWcs) {
            m_methodHintLbl->setStyleSheet("color: #81c995; font-size: 11px;");
            m_methodHintLbl->setText("Both images are plate-solved — Auto will use exact WCS Reprojection.");
        } else {
            m_methodHintLbl->setStyleSheet("color: #9aa0a6; font-size: 11px;");
            m_methodHintLbl->setText("WCS not present on both images — Auto will use Constellation Matching.");
        }
    } else if (method == "wcs") {
        if (refWcs && tgtWcs) {
            m_methodHintLbl->setStyleSheet("color: #81c995; font-size: 11px;");
            m_methodHintLbl->setText("Ready: exact per-pixel TAN/SIP WCS reprojection into the reference frame.");
        } else {
            m_methodHintLbl->setStyleSheet("color: #f28b82; font-size: 11px;");
            m_methodHintLbl->setText("Both images must be plate-solved to use WCS Reprojection (run Platesolving first or switch to Constellation Matching).");
        }
    } else {
        m_methodHintLbl->setStyleSheet("color: #9aa0a6; font-size: 11px;");
        m_methodHintLbl->setText("Detects stars in both images and matches star constellations to compute the alignment transform.");
    }
}

void FrameAlignmentDialog::onReferenceChanged() {
    if (m_refreshing) return;
    updateStatusLabels();
}

void FrameAlignmentDialog::onTargetChanged() {
    if (m_refreshing) return;
    m_userEditedOutput = false;
    updateDefaultOutputName();
    updateStatusLabels();
}

void FrameAlignmentDialog::onSwapClicked() {
    const int refIdx = m_refCombo->currentIndex();
    const int tgtIdx = m_targetCombo->currentIndex();
    if (refIdx < 0 || tgtIdx < 0) return;

    m_refreshing = true;
    m_refCombo->setCurrentIndex(tgtIdx);
    m_targetCombo->setCurrentIndex(refIdx);
    m_refreshing = false;

    m_userEditedOutput = false;
    updateDefaultOutputName();
    updateStatusLabels();
}

void FrameAlignmentDialog::onMethodChanged() {
    const QString method = m_methodCombo->currentData().toString();
    m_constellationGroup->setEnabled(method != "wcs");
    updateStatusLabels();
}

void FrameAlignmentDialog::onTransformModelChanged() {
    const bool isAffine = (m_modelCombo->currentData().toString() == "affine");
    m_allowScaleChk->setEnabled(isAffine);
}

void FrameAlignmentDialog::onResetClicked() {
    m_methodCombo->setCurrentIndex(0); // auto
    m_modelCombo->setCurrentIndex(0);  // affine
    m_allowScaleChk->setChecked(true);
    m_snrSpin->setValue(5.0);
    m_maxStarsSpin->setValue(250);
    m_tolSpin->setValue(2.0);
    m_interpCombo->setCurrentIndex(0); // lanczos3
    m_fillModeCombo->setCurrentIndex(0); // zero
    m_userEditedOutput = false;
    updateDefaultOutputName();
    onMethodChanged();
    onTransformModelChanged();
}

void FrameAlignmentDialog::onApplyClicked() {
    const QString refName = m_refCombo->currentText();
    const QString tgtName = m_targetCombo->currentText();

    if (refName.isEmpty() || tgtName.isEmpty()) {
        QMessageBox::warning(this, "Frame Alignment",
                             "Please select both a Reference Image and a Target Image.");
        return;
    }
    if (refName == tgtName) {
        QMessageBox::warning(this, "Frame Alignment",
                             "Reference Image and Target Image are the same image. Please select two different images.");
        return;
    }

    emit algorithmExecuted("FrameAlignment", getConfig());
}

std::map<std::string, std::string> FrameAlignmentDialog::getConfig() const {
    std::map<std::string, std::string> cfg;
    cfg["reference_name"] = m_refCombo->currentText().toStdString();
    cfg["input_name"] = m_targetCombo->currentText().toStdString();

    std::string outName = m_outputEdit->text().trimmed().toStdString();
    if (outName.empty() && !cfg["input_name"].empty()) {
        outName = cfg["input_name"] + "_aligned";
    }
    cfg["output_name"] = outName;

    cfg["method"] = m_methodCombo->currentData().toString().toStdString();
    cfg["interpolation"] = m_interpCombo->currentData().toString().toStdString();
    cfg["fill_mode"] = m_fillModeCombo->currentData().toString().toStdString();
    cfg["transformation_model"] = m_modelCombo->currentData().toString().toStdString();
    cfg["allow_scale_change"] = m_allowScaleChk->isChecked() ? "true" : "false";
    cfg["snr_min"] = std::to_string(m_snrSpin->value());
    cfg["max_stars"] = std::to_string(m_maxStarsSpin->value());
    cfg["match_tolerance"] = std::to_string(m_tolSpin->value());
    return cfg;
}

QJsonObject FrameAlignmentDialog::serializeState() const {
    QJsonObject obj;
    obj["reference_name"] = m_refCombo->currentText();
    obj["input_name"] = m_targetCombo->currentText();
    obj["output_name"] = m_outputEdit->text();
    obj["method"] = m_methodCombo->currentData().toString();
    obj["interpolation"] = m_interpCombo->currentData().toString();
    obj["fill_mode"] = m_fillModeCombo->currentData().toString();
    obj["transformation_model"] = m_modelCombo->currentData().toString();
    obj["allow_scale_change"] = m_allowScaleChk->isChecked();
    obj["snr_min"] = m_snrSpin->value();
    obj["max_stars"] = m_maxStarsSpin->value();
    obj["match_tolerance"] = m_tolSpin->value();
    return obj;
}

void FrameAlignmentDialog::restoreState(const QJsonObject& obj) {
    auto setComboByData = [](QComboBox* combo, const QString& val) {
        int idx = combo->findData(val);
        if (idx >= 0) combo->setCurrentIndex(idx);
    };

    if (obj.contains("method"))
        setComboByData(m_methodCombo, obj["method"].toString());
    if (obj.contains("interpolation"))
        setComboByData(m_interpCombo, obj["interpolation"].toString());
    if (obj.contains("fill_mode"))
        setComboByData(m_fillModeCombo, obj["fill_mode"].toString());
    if (obj.contains("transformation_model"))
        setComboByData(m_modelCombo, obj["transformation_model"].toString());
    if (obj.contains("allow_scale_change"))
        m_allowScaleChk->setChecked(obj["allow_scale_change"].toBool(true));
    if (obj.contains("snr_min"))
        m_snrSpin->setValue(obj["snr_min"].toDouble(5.0));
    if (obj.contains("max_stars"))
        m_maxStarsSpin->setValue(obj["max_stars"].toInt(250));
    if (obj.contains("match_tolerance"))
        m_tolSpin->setValue(obj["match_tolerance"].toDouble(2.0));

    if (obj.contains("reference_name")) {
        int idx = m_refCombo->findText(obj["reference_name"].toString());
        if (idx >= 0) m_refCombo->setCurrentIndex(idx);
    }
    if (obj.contains("input_name")) {
        int idx = m_targetCombo->findText(obj["input_name"].toString());
        if (idx >= 0) m_targetCombo->setCurrentIndex(idx);
    }
    if (obj.contains("output_name") && !obj["output_name"].toString().isEmpty()) {
        m_outputEdit->setText(obj["output_name"].toString());
        m_userEditedOutput = true;
    }

    onMethodChanged();
    onTransformModelChanged();
    updateStatusLabels();
}

} // namespace blastro
