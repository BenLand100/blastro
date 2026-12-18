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

#include "io/ImageWriter.h"
#include <QDialog>
#include <QString>

class QCheckBox;
class QComboBox;
class QSlider;
class QSpinBox;

namespace blastro {

class ExportImageDialog : public QDialog {
    Q_OBJECT
public:
    ExportImageDialog(const QString& formatExt,
                      bool hasActiveStretch,
                      const QString& stretchModeName,
                      QWidget* parent = nullptr);

    ImageExportOptions options() const;

private:
    QString m_ext;
    QCheckBox* m_applyStretchCheck = nullptr;
    QComboBox* m_tiffBitDepthCombo = nullptr;
    QComboBox* m_tiffCompressionCombo = nullptr;
    QComboBox* m_pngBitDepthCombo = nullptr;
    QSpinBox* m_pngCompressionSpin = nullptr;
    QSlider* m_jpegQualitySlider = nullptr;
    QSpinBox* m_jpegQualitySpin = nullptr;
    QCheckBox* m_srgbCheck = nullptr;
};

} // namespace blastro
