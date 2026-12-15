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
#include "io/ImageReader.h"
#include "io/ImageWriter.h"
#include <string>
#include <vector>

namespace blastro {

/**
 * Native reader and writer for monolithic XISF 1.0 (.xisf) astronomical image files.
 *
 * Supports:
 * - Multi-image XISF files (e.g., PixInsight WBPP masters): prefers id="integration",
 *   falling back to the first <Image> element.
 * - Sample formats: UInt8, UInt16, UInt32, UInt64, Float32, Float64 (little/big endian).
 * - Pixel storage: Planar (default) and Normal (interleaved).
 * - Data locations: attachment:<offset>:<size>, embedded (<Data encoding="base64">), inline:base64.
 * - Compression: uncompressed, zlib / zlib+sh, and optionally lz4 / lz4+sh / lz4hc / lz4hc+sh / zstd / zstd+sh.
 * - Metadata: <FITSKeyword> and XISF <Property> tags + fast header-only scanning.
 * - Writing: Float32 Planar monolithic XISF 1.0 with zlib+sh compression and full metadata.
 */
class XisfIO : public ImageReader, public ImageWriter {
public:
    XisfIO() = default;
    ~XisfIO() override = default;

    // Lightweight header-only reader (reads only the 16-byte signature + XML header, skipping pixel data)
    static bool readHeaderInfo(const std::string& filepath, FitsHeaderInfo& info);
    static bool readHeaderOnly(const std::string& filepath, FitsHeaderInfo& info) {
        return readHeaderInfo(filepath, info);
    }

    // ImageReader / ImageWriter interface
    bool supportsExtension(const std::string& ext) const override;
    ImageVariant readImage(const std::string& filepath) override;
    ImageBatchPtr readBatch(const std::vector<std::string>& filepaths) override;
    bool writeImage(const std::string& filepath, const ImageVariant& image) override;
};

} // namespace blastro
