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

#include "ui/ExportImageDialog.h"
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>

namespace blastro {

ExportImageDialog::ExportImageDialog(const QString& formatExt,
                                     bool hasActiveStretch,
                                     const QString& stretchModeName,
                                     QWidget* parent)
    : QDialog(parent), m_ext(formatExt.toLower()) {
    const bool isTiff = (m_ext == "tif" || m_ext == "tiff");
    const bool isPng  = (m_ext == "png");
    const bool isJpeg = (m_ext == "jpg" || m_ext == "jpeg");
    const bool isXisf = (m_ext == "xisf");

    QString formatTitle = m_ext.toUpper();
    if (isTiff) formatTitle = "TIFF";
    else if (isJpeg) formatTitle = "JPEG";
    else if (isXisf) formatTitle = "PixInsight XISF";

    setWindowTitle(QString("Export %1 Options").arg(formatTitle));
    setMinimumWidth(380);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);

    // 1. Display stretch baking option
    auto* stretchGroup = new QGroupBox("Tone Mapping / Display Stretch", this);
    auto* stretchLayout = new QVBoxLayout(stretchGroup);

    QString stretchLabel = hasActiveStretch
                               ? QString("Apply current display stretch (%1)").arg(stretchModeName)
                               : QString("Apply current display stretch (Viewport is Linear / Normal)");
    m_applyStretchCheck = new QCheckBox(stretchLabel, stretchGroup);
    m_applyStretchCheck->setEnabled(hasActiveStretch);
    // Default ON for display/8-bit formats when stretched; OFF for linear astro interchange formats (TIFF/XISF)
    m_applyStretchCheck->setChecked(hasActiveStretch && !isTiff && !isXisf);
    stretchLayout->addWidget(m_applyStretchCheck);

    auto* stretchHint = new QLabel(
        hasActiveStretch
            ? "Bakes the active viewport stretch into the exported pixel values at full float precision before encoding. Does not modify your workspace image."
            : "The active viewport is currently unstretched (Normal). Exported pixels will be written as-is.",
        stretchGroup);
    stretchHint->setWordWrap(true);
    stretchHint->setStyleSheet("color: #9aa0a6; font-size: 11px;");
    stretchLayout->addWidget(stretchHint);
    root->addWidget(stretchGroup);

    // 2. Format-specific options
    auto* fmtGroup = new QGroupBox(QString("%1 Settings").arg(formatTitle), this);
    auto* form = new QFormLayout(fmtGroup);

    if (isTiff) {
        m_tiffBitDepthCombo = new QComboBox(fmtGroup);
        m_tiffBitDepthCombo->addItem("16-bit Unsigned Integer (Recommended)", 16);
        m_tiffBitDepthCombo->addItem("32-bit IEEE Float (Linear)", 32);
        m_tiffBitDepthCombo->addItem("8-bit Unsigned Integer", 8);
        form->addRow("Bit Depth:", m_tiffBitDepthCombo);

        m_tiffCompressionCombo = new QComboBox(fmtGroup);
        m_tiffCompressionCombo->addItem("LZW (Lossless)", static_cast<int>(ImageExportOptions::TiffCompression::LZW));
        m_tiffCompressionCombo->addItem("Deflate / ZIP (Lossless)", static_cast<int>(ImageExportOptions::TiffCompression::Deflate));
        m_tiffCompressionCombo->addItem("None (Uncompressed)", static_cast<int>(ImageExportOptions::TiffCompression::None));
        form->addRow("Compression:", m_tiffCompressionCombo);
    } else if (isPng) {
        m_pngBitDepthCombo = new QComboBox(fmtGroup);
        m_pngBitDepthCombo->addItem("16-bit (Recommended)", 16);
        m_pngBitDepthCombo->addItem("8-bit", 8);
        form->addRow("Bit Depth:", m_pngBitDepthCombo);

        m_pngCompressionSpin = new QSpinBox(fmtGroup);
        m_pngCompressionSpin->setRange(0, 9);
        m_pngCompressionSpin->setValue(6);
        m_pngCompressionSpin->setToolTip("0 = fastest / largest file, 9 = slowest / smallest file");
        form->addRow("Compression Level:", m_pngCompressionSpin);

        m_srgbCheck = new QCheckBox("Embed sRGB color profile", fmtGroup);
        m_srgbCheck->setChecked(true);
        form->addRow("", m_srgbCheck);
    } else if (isJpeg) {
        auto* qualRow = new QHBoxLayout();
        m_jpegQualitySlider = new QSlider(Qt::Horizontal, fmtGroup);
        m_jpegQualitySlider->setRange(1, 100);
        m_jpegQualitySlider->setValue(95);
        m_jpegQualitySpin = new QSpinBox(fmtGroup);
        m_jpegQualitySpin->setRange(1, 100);
        m_jpegQualitySpin->setValue(95);
        m_jpegQualitySpin->setSuffix("%");
        connect(m_jpegQualitySlider, &QSlider::valueChanged, m_jpegQualitySpin, &QSpinBox::setValue);
        connect(m_jpegQualitySpin, QOverload<int>::of(&QSpinBox::valueChanged), m_jpegQualitySlider, &QSlider::setValue);
        qualRow->addWidget(m_jpegQualitySlider, 1);
        qualRow->addWidget(m_jpegQualitySpin);
        form->addRow("Quality:", qualRow);

        m_srgbCheck = new QCheckBox("Embed sRGB color profile", fmtGroup);
        m_srgbCheck->setChecked(true);
        form->addRow("", m_srgbCheck);
    } else if (isXisf) {
        auto* info = new QLabel(
            "Exports as 32-bit IEEE Float PixInsight XISF (.xisf) with FITS keywords and WCS metadata preserved.\n"
            "Note: BLastro's native lossless format (with full operation history) is FITS via File -> Save Active Image.",
            fmtGroup);
        info->setWordWrap(true);
        form->addRow(info);
    } else {
        auto* info = new QLabel("Exports as 8-bit standard image.", fmtGroup);
        info->setWordWrap(true);
        form->addRow(info);
    }

    root->addWidget(fmtGroup);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->button(QDialogButtonBox::Ok)->setText("Export");
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    root->addWidget(buttons);
}

ImageExportOptions ExportImageDialog::options() const {
    ImageExportOptions opts;
    opts.applyCurrentStretch = m_applyStretchCheck && m_applyStretchCheck->isEnabled() && m_applyStretchCheck->isChecked();

    if (m_tiffBitDepthCombo) {
        opts.bitDepth = m_tiffBitDepthCombo->currentData().toInt();
        opts.isFloat = (opts.bitDepth == 32);
    }
    if (m_tiffCompressionCombo) {
        opts.tiffCompression = static_cast<ImageExportOptions::TiffCompression>(
            m_tiffCompressionCombo->currentData().toInt());
    }
    if (m_pngBitDepthCombo) {
        opts.bitDepth = m_pngBitDepthCombo->currentData().toInt();
    }
    if (m_pngCompressionSpin) {
        opts.pngCompression = m_pngCompressionSpin->value();
    }
    if (m_jpegQualitySpin) {
        opts.jpegQuality = m_jpegQualitySpin->value();
        opts.bitDepth = 8;
    }
    if (m_srgbCheck) {
        opts.embedSrgbProfile = m_srgbCheck->isChecked();
    }
    return opts;
}

} // namespace blastro
