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
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include <string>
#include <vector>
#include <memory>

namespace blastro {

struct FitsHeaderInfo {
    double exposureTime = 0.0;
    std::string filter = "None";
    std::string imageType = "Light";
    bool isMaster = false;
    int binningX = 1;
    int binningY = 1;
    int width = 0;
    int height = 0;
    double gain = 0.0;
    bool hasGain = false;
    std::string objectName = "";
    double raHint = -1.0;
    double decHint = -99.0;
    double focalLength = 0.0;
    double pixelSize = 0.0;
    bool hasRaDec = false;
};

class ImageReader;
using ImageReaderPtr = std::shared_ptr<ImageReader>;

class ImageReader {
public:
    virtual ~ImageReader() = default;
    
    virtual bool supportsExtension(const std::string& ext) const = 0;
    virtual ImageVariant readImage(const std::string& filepath) = 0;
    virtual ImageBatchPtr readBatch(const std::vector<std::string>& filepaths) = 0;

    // Extension-based dispatch helpers supporting FITS, XISF, and Qt image formats
    static ImageReaderPtr createForFile(const std::string& filepath);
    static ImageVariant readImageAuto(const std::string& filepath);
    static ImageBatchPtr readBatchAuto(const std::vector<std::string>& filepaths);
    static bool readHeaderInfoAuto(const std::string& filepath, FitsHeaderInfo& info);
};

} // namespace blastro
