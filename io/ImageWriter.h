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
#include <memory>

namespace blastro {

struct ImageExportOptions {
    enum class TiffCompression {
        None,
        LZW,
        Deflate
    };

    int bitDepth = 16;             // 8, 16, or 32 (32 implies IEEE float for TIFF)
    bool isFloat = false;          // True for 32-bit float TIFF
    int jpegQuality = 95;          // 1..100 for JPEG
    int pngCompression = 6;        // 0..9 for PNG (higher = smaller file)
    TiffCompression tiffCompression = TiffCompression::LZW;
    bool embedSrgbProfile = true;  // Tag PNG/JPEG with sRGB ICC profile
    bool applyCurrentStretch = false;
};

class ImageWriter {
public:
    virtual ~ImageWriter() = default;
    
    virtual bool supportsExtension(const std::string& ext) const = 0;
    virtual bool writeImage(const std::string& filepath, const ImageVariant& image) = 0;
};

using ImageWriterPtr = std::shared_ptr<ImageWriter>;

} // namespace blastro
