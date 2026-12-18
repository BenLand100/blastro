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

#include "io/ImageReader.h"
#include "io/FitsIO.h"
#include "io/XisfIO.h"
#include "io/TiffIO.h"
#include "io/QtImageIO.h"
#include <QFileInfo>
#include <stdexcept>

namespace blastro {

ImageReaderPtr ImageReader::createForFile(const std::string& filepath) {
    std::string ext = QFileInfo(QString::fromStdString(filepath)).suffix().toLower().toStdString();
    auto xisf = std::make_shared<XisfIO>();
    if (xisf->supportsExtension(ext)) {
        return xisf;
    }
    auto fits = std::make_shared<FitsIO>();
    if (fits->supportsExtension(ext)) {
        return fits;
    }
    auto tiff = std::make_shared<TiffIO>();
    if (tiff->supportsExtension(ext)) {
        return tiff;
    }
    return std::make_shared<QtImageIO>();
}

ImageVariant ImageReader::readImageAuto(const std::string& filepath) {
    auto reader = createForFile(filepath);
    return reader->readImage(filepath);
}

ImageBatchPtr ImageReader::readBatchAuto(const std::vector<std::string>& filepaths) {
    if (filepaths.empty()) {
        throw std::runtime_error("Cannot read batch from empty file list");
    }

    // Preserve FITS 3D cube expansion when a single FITS file is passed
    if (filepaths.size() == 1) {
        std::string ext = QFileInfo(QString::fromStdString(filepaths[0])).suffix().toLower().toStdString();
        FitsIO fits;
        if (fits.supportsExtension(ext)) {
            return fits.readBatch(filepaths);
        }
    }

    std::vector<std::string> names(filepaths.size());
    for (size_t i = 0; i < filepaths.size(); ++i) {
        names[i] = QFileInfo(QString::fromStdString(filepaths[i])).fileName().toStdString();
    }

    auto loader = [filepaths](int index) -> ImageVariant {
        return ImageReader::readImageAuto(filepaths[index]);
    };
    return std::make_shared<ImageBatch>(static_cast<int>(filepaths.size()), loader, names, filepaths);
}

bool ImageReader::readHeaderInfoAuto(const std::string& filepath, FitsHeaderInfo& info) {
    std::string ext = QFileInfo(QString::fromStdString(filepath)).suffix().toLower().toStdString();
    XisfIO xisf;
    if (xisf.supportsExtension(ext)) {
        return XisfIO::readHeaderInfo(filepath, info);
    }
    FitsIO fits;
    if (fits.supportsExtension(ext)) {
        return FitsIO::readHeaderInfo(filepath, info);
    }
    return false;
}

} // namespace blastro
