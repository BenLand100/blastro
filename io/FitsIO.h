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
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "ImageReader.h"
#include "ImageWriter.h"

namespace blastro {

struct FitsRawLayout {
    bool valid = false;          // true if uncompressed primary HDU eligible for lock-free direct pread
    int64_t dataOffset = 0;      // byte offset of pixel data in file
    int width = 0;
    int height = 0;
    int depth = 1;               // 1 for 2D, NAXIS3 for 3D
    int bitpix = 0;              // FLOAT_IMG (-32) or SHORT_IMG (16)
    bool isUnsigned16 = false;   // true when bitpix == 16 && bzero == 32768 && bscale == 1
    bool isDrizzled = false;     // DRIZZLED != 0
    float invScale = 1.0f;       // 1.0f for float32, 1.0f/65535.0f for 16-bit
};

class FitsIO : public ImageReader, public ImageWriter {
public:
    FitsIO() = default;
    ~FitsIO() override = default;

    static bool readHeaderInfo(const std::string& filepath, FitsHeaderInfo& info);
    static bool readMetadata(const std::string& filepath, ImageMetadata& metadata);
    static bool probeRawLayout(const std::string& filepath, FitsRawLayout& outLayout);

    // Lock-free direct horizontal strip reader for uncompressed primary-HDU FITS files.
    // Reads contiguous rows [yStart, yStart + stripH) for each plane in planeIndices
    // directly into dstPlanes[k] (must hold stripH * layout.width floats) in a single open/close.
    static bool readRawStripPlanes(const FitsRawLayout& layout,
                                   const std::string& filepath,
                                   int yStart, int stripH,
                                   const std::vector<int>& planeIndices,
                                   const std::vector<float*>& dstPlanes);

    // Lock-free direct row-subsampled reader for fast statistics estimation.
    // Reads up to maxRows evenly spaced full rows across [0, layout.height) for all planes [0..depth-1].
    static bool readRawSampledRows(const FitsRawLayout& layout,
                                   const std::string& filepath,
                                   int maxRows,
                                   std::vector<std::vector<float>>& outPlaneSamples);

    // Kept for API compatibility (readImagePatch no longer holds persistent file handles).
    void clearCache();

    // ImageReader interface
    bool supportsExtension(const std::string& ext) const override;
    ImageVariant readImage(const std::string& filepath) override;
    ImageBatchPtr readBatch(const std::vector<std::string>& filepaths) override;

    // 2D Patch support
    ImageVariant readImagePatch(const std::string& filepath, int xStart, int yStart, int patchW, int patchH, int planeIndex = 0);
    bool writeImagePatch(const std::string& filepath, const ImageVariant& patch, int xStart, int yStart);

    // ImageWriter interface
    bool writeImage(const std::string& filepath, const ImageVariant& image) override;
    bool writeBatch(const std::string& filepath, ImageBatchPtr batch);
    bool writeDrizzleImage(const std::string& filepath, GrayscaleImagePtr data, GrayscaleImagePtr weight);
    bool writeDrizzleRGBImage(const std::string& filepath, 
                              GrayscaleImagePtr rData, GrayscaleImagePtr rWeight,
                              GrayscaleImagePtr gData, GrayscaleImagePtr gWeight,
                              GrayscaleImagePtr bData, GrayscaleImagePtr bWeight);
};

} // namespace blastro
