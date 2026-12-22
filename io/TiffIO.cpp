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

#include "io/TiffIO.h"
#include "io/QtImageIO.h"
#include <QFileInfo>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <omp.h>
#include <stdexcept>
#include <vector>

#ifdef BLASTRO_HAS_LIBTIFF
#include <tiffio.h>
#endif

#ifndef BLASTRO_VERSION
#define BLASTRO_VERSION "0.6.0"
#endif

namespace blastro {

namespace {

inline uint8_t floatToU8(float v) {
    if (!std::isfinite(v)) return 0;
    float c = std::clamp(v, 0.0f, 1.0f);
    return static_cast<uint8_t>(c * 255.0f + 0.5f);
}

inline uint16_t floatToU16(float v) {
    if (!std::isfinite(v)) return 0;
    float c = std::clamp(v, 0.0f, 1.0f);
    return static_cast<uint16_t>(c * 65535.0f + 0.5f);
}

#ifdef BLASTRO_HAS_LIBTIFF
inline float sampleToFloat(const uint8_t* ptr, uint16_t bitsPerSample, uint16_t sampleFormat) {
    if (sampleFormat == SAMPLEFORMAT_IEEEFP) {
        if (bitsPerSample == 32) {
            float v = 0.0f;
            std::memcpy(&v, ptr, sizeof(float));
            return v;
        }
        if (bitsPerSample == 64) {
            double v = 0.0;
            std::memcpy(&v, ptr, sizeof(double));
            return static_cast<float>(v);
        }
    }
    if (bitsPerSample == 8) {
        return static_cast<float>(*ptr) * (1.0f / 255.0f);
    }
    if (bitsPerSample == 16) {
        uint16_t v = 0;
        std::memcpy(&v, ptr, sizeof(uint16_t));
        return static_cast<float>(v) * (1.0f / 65535.0f);
    }
    if (bitsPerSample == 32) {
        uint32_t v = 0;
        std::memcpy(&v, ptr, sizeof(uint32_t));
        return static_cast<float>(static_cast<double>(v) / 4294967295.0);
    }
    return 0.0f;
}
#endif

} // namespace

bool TiffIO::isAvailable() {
#ifdef BLASTRO_HAS_LIBTIFF
    return true;
#else
    return false;
#endif
}

bool TiffIO::supportsExtension(const std::string& ext) const {
    std::string lowerExt = ext;
    std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(), ::tolower);
    return lowerExt == "tif" || lowerExt == "tiff" ||
           lowerExt == ".tif" || lowerExt == ".tiff";
}

ImageVariant TiffIO::readImage(const std::string& filepath) {
#ifdef BLASTRO_HAS_LIBTIFF
    TIFFErrorHandler prevWarn = TIFFSetWarningHandler(nullptr);
    TIFF* tif = TIFFOpen(filepath.c_str(), "r");
    TIFFSetWarningHandler(prevWarn);
    if (!tif) {
        throw std::runtime_error("Failed to open TIFF file: " + filepath);
    }

    struct TiffGuard {
        TIFF* t = nullptr;
        ~TiffGuard() { if (t) TIFFClose(t); }
    } guard{tif};

    uint32_t width = 0, height = 0;
    uint16_t bitsPerSample = 8;
    uint16_t samplesPerPixel = 1;
    uint16_t sampleFormat = SAMPLEFORMAT_UINT;
    uint16_t planarConfig = PLANARCONFIG_CONTIG;
    uint16_t photometric = PHOTOMETRIC_MINISBLACK;

    if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) ||
        !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height) ||
        width == 0 || height == 0) {
        throw std::runtime_error("Invalid TIFF dimensions in: " + filepath);
    }
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bitsPerSample);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samplesPerPixel);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sampleFormat);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planarConfig);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PHOTOMETRIC, &photometric);

    const bool isRgb = (samplesPerPixel >= 3) &&
                       (photometric == PHOTOMETRIC_RGB || photometric == PHOTOMETRIC_MINISBLACK);
    const bool supportedSample =
        (bitsPerSample == 8 || bitsPerSample == 16 || bitsPerSample == 32 ||
         (bitsPerSample == 64 && sampleFormat == SAMPLEFORMAT_IEEEFP)) &&
        (sampleFormat == SAMPLEFORMAT_UINT || sampleFormat == SAMPLEFORMAT_IEEEFP);

    // Fallback to RGBA8 decoding for exotic/tiled/palette/YCbCr TIFFs
    if (TIFFIsTiled(tif) || !supportedSample ||
        (photometric != PHOTOMETRIC_MINISBLACK && photometric != PHOTOMETRIC_MINISWHITE && photometric != PHOTOMETRIC_RGB)) {
        std::vector<uint32_t> raster(static_cast<size_t>(width) * height);
        if (!TIFFReadRGBAImageOriented(tif, width, height, raster.data(), ORIENTATION_TOPLEFT, 0)) {
            throw std::runtime_error("Failed to decode TIFF raster: " + filepath);
        }
        auto rgbImg = std::make_shared<RGBImage>(static_cast<int>(width), static_cast<int>(height));
        float* dstR = rgbImg->r()->buffer()->data();
        float* dstG = rgbImg->g()->buffer()->data();
        float* dstB = rgbImg->b()->buffer()->data();
        constexpr float inv255 = 1.0f / 255.0f;
        const size_t total = static_cast<size_t>(width) * height;
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < total; ++i) {
            uint32_t px = raster[i];
            dstR[i] = static_cast<float>(TIFFGetR(px)) * inv255;
            dstG[i] = static_cast<float>(TIFFGetG(px)) * inv255;
            dstB[i] = static_cast<float>(TIFFGetB(px)) * inv255;
        }
        return rgbImg;
    }

    const size_t bytesPerSample = bitsPerSample / 8;
    const tmsize_t scanlineBytes = TIFFScanlineSize(tif);
    std::vector<uint8_t> scanline(static_cast<size_t>(std::max<tmsize_t>(scanlineBytes, 1)));
    const bool invertMinIsWhite = (photometric == PHOTOMETRIC_MINISWHITE);

    if (!isRgb) {
        auto grayImg = std::make_shared<GrayscaleImage>(static_cast<int>(width), static_cast<int>(height));
        float* dst = grayImg->buffer()->data();
        const size_t stride = (planarConfig == PLANARCONFIG_CONTIG)
                                  ? (bytesPerSample * samplesPerPixel)
                                  : bytesPerSample;
        for (uint32_t y = 0; y < height; ++y) {
            if (TIFFReadScanline(tif, scanline.data(), y, 0) < 0) {
                throw std::runtime_error("Failed reading TIFF scanline in: " + filepath);
            }
            float* dstRow = dst + static_cast<size_t>(y) * width;
            for (uint32_t x = 0; x < width; ++x) {
                float v = sampleToFloat(scanline.data() + x * stride, bitsPerSample, sampleFormat);
                dstRow[x] = invertMinIsWhite ? (1.0f - v) : v;
            }
        }
        return grayImg;
    } else {
        auto rgbImg = std::make_shared<RGBImage>(static_cast<int>(width), static_cast<int>(height));
        float* dstR = rgbImg->r()->buffer()->data();
        float* dstG = rgbImg->g()->buffer()->data();
        float* dstB = rgbImg->b()->buffer()->data();

        if (planarConfig == PLANARCONFIG_CONTIG) {
            const size_t pixelStride = bytesPerSample * samplesPerPixel;
            for (uint32_t y = 0; y < height; ++y) {
                if (TIFFReadScanline(tif, scanline.data(), y, 0) < 0) {
                    throw std::runtime_error("Failed reading TIFF scanline in: " + filepath);
                }
                const size_t rowOff = static_cast<size_t>(y) * width;
                float* rRow = dstR + rowOff;
                float* gRow = dstG + rowOff;
                float* bRow = dstB + rowOff;
                for (uint32_t x = 0; x < width; ++x) {
                    const uint8_t* p = scanline.data() + x * pixelStride;
                    rRow[x] = sampleToFloat(p, bitsPerSample, sampleFormat);
                    gRow[x] = sampleToFloat(p + bytesPerSample, bitsPerSample, sampleFormat);
                    bRow[x] = sampleToFloat(p + 2 * bytesPerSample, bitsPerSample, sampleFormat);
                }
            }
        } else {
            float* planes[3] = {dstR, dstG, dstB};
            for (uint16_t s = 0; s < 3; ++s) {
                for (uint32_t y = 0; y < height; ++y) {
                    if (TIFFReadScanline(tif, scanline.data(), y, s) < 0) {
                        throw std::runtime_error("Failed reading planar TIFF scanline in: " + filepath);
                    }
                    float* dstRow = planes[s] + static_cast<size_t>(y) * width;
                    for (uint32_t x = 0; x < width; ++x) {
                        dstRow[x] = sampleToFloat(scanline.data() + x * bytesPerSample, bitsPerSample, sampleFormat);
                    }
                }
            }
        }
        return rgbImg;
    }
#else
    QtImageIO fallback;
    return fallback.readImage(filepath);
#endif
}

ImageBatchPtr TiffIO::readBatch(const std::vector<std::string>& filepaths) {
    std::vector<std::string> names(filepaths.size());
    for (size_t i = 0; i < filepaths.size(); ++i) {
        names[i] = QFileInfo(QString::fromStdString(filepaths[i])).fileName().toStdString();
    }
    auto loader = [filepaths](int index) -> ImageVariant {
        TiffIO reader;
        return reader.readImage(filepaths[index]);
    };
    return std::make_shared<ImageBatch>(static_cast<int>(filepaths.size()), loader, names, filepaths);
}

bool TiffIO::writeImage(const std::string& filepath, const ImageVariant& image) {
    ImageExportOptions opts;
    opts.bitDepth = 16;
    opts.isFloat = false;
    opts.tiffCompression = ImageExportOptions::TiffCompression::LZW;
    return writeImage(filepath, image, opts);
}

bool TiffIO::writeImage(const std::string& filepath, const ImageVariant& image, const ImageExportOptions& options) {
#ifdef BLASTRO_HAS_LIBTIFF
    TIFF* tif = TIFFOpen(filepath.c_str(), "w");
    if (!tif) return false;

    struct TiffGuard {
        TIFF* t = nullptr;
        ~TiffGuard() { if (t) TIFFClose(t); }
    } guard{tif};

    const bool isGray = std::holds_alternative<GrayscaleImagePtr>(image);
    int width = 0, height = 0;
    if (isGray) {
        auto img = std::get<GrayscaleImagePtr>(image);
        if (!img || !img->buffer()) return false;
        width = img->width();
        height = img->height();
    } else {
        auto img = std::get<RGBImagePtr>(image);
        if (!img || !img->r() || !img->g() || !img->b()) return false;
        width = img->width();
        height = img->height();
    }

    const bool writeFloat = options.isFloat || (options.bitDepth == 32);
    const uint16_t bitsPerSample = writeFloat ? 32 : ((options.bitDepth >= 16) ? 16 : 8);
    const uint16_t sampleFormat = writeFloat ? SAMPLEFORMAT_IEEEFP : SAMPLEFORMAT_UINT;
    const uint16_t samplesPerPixel = isGray ? 1 : 3;

    uint16_t compression = COMPRESSION_LZW;
    if (options.tiffCompression == ImageExportOptions::TiffCompression::None) {
        compression = COMPRESSION_NONE;
    } else if (options.tiffCompression == ImageExportOptions::TiffCompression::Deflate) {
        compression = COMPRESSION_ADOBE_DEFLATE;
    }

    TIFFSetField(tif, TIFFTAG_IMAGEWIDTH, static_cast<uint32_t>(width));
    TIFFSetField(tif, TIFFTAG_IMAGELENGTH, static_cast<uint32_t>(height));
    TIFFSetField(tif, TIFFTAG_SAMPLESPERPIXEL, samplesPerPixel);
    TIFFSetField(tif, TIFFTAG_BITSPERSAMPLE, bitsPerSample);
    TIFFSetField(tif, TIFFTAG_SAMPLEFORMAT, sampleFormat);
    TIFFSetField(tif, TIFFTAG_ORIENTATION, ORIENTATION_TOPLEFT);
    TIFFSetField(tif, TIFFTAG_PLANARCONFIG, PLANARCONFIG_CONTIG);
    TIFFSetField(tif, TIFFTAG_PHOTOMETRIC, isGray ? PHOTOMETRIC_MINISBLACK : PHOTOMETRIC_RGB);
    TIFFSetField(tif, TIFFTAG_COMPRESSION, compression);
    if (compression == COMPRESSION_LZW || compression == COMPRESSION_ADOBE_DEFLATE) {
        TIFFSetField(tif, TIFFTAG_PREDICTOR, writeFloat ? PREDICTOR_FLOATINGPOINT : PREDICTOR_HORIZONTAL);
    }
    TIFFSetField(tif, TIFFTAG_ROWSPERSTRIP, TIFFDefaultStripSize(tif, static_cast<uint32_t>(width * samplesPerPixel)));
    std::string software = std::string("BLastro ") + BLASTRO_VERSION;
    TIFFSetField(tif, TIFFTAG_SOFTWARE, software.c_str());

    const size_t bytesPerSample = bitsPerSample / 8;
    std::vector<uint8_t> rowBuf(static_cast<size_t>(width) * samplesPerPixel * bytesPerSample);

    if (isGray) {
        const float* src = std::get<GrayscaleImagePtr>(image)->buffer()->data();
        for (int y = 0; y < height; ++y) {
            const float* srcRow = src + static_cast<size_t>(y) * width;
            if (writeFloat) {
                float* dst = reinterpret_cast<float*>(rowBuf.data());
                for (int x = 0; x < width; ++x) {
                    dst[x] = std::isfinite(srcRow[x]) ? srcRow[x] : 0.0f;
                }
            } else if (bitsPerSample == 16) {
                uint16_t* dst = reinterpret_cast<uint16_t*>(rowBuf.data());
                for (int x = 0; x < width; ++x) {
                    dst[x] = floatToU16(srcRow[x]);
                }
            } else {
                uint8_t* dst = rowBuf.data();
                for (int x = 0; x < width; ++x) {
                    dst[x] = floatToU8(srcRow[x]);
                }
            }
            if (TIFFWriteScanline(tif, rowBuf.data(), static_cast<uint32_t>(y), 0) < 0) {
                return false;
            }
        }
    } else {
        auto img = std::get<RGBImagePtr>(image);
        const float* srcR = img->r()->buffer()->data();
        const float* srcG = img->g()->buffer()->data();
        const float* srcB = img->b()->buffer()->data();
        for (int y = 0; y < height; ++y) {
            const size_t rowOff = static_cast<size_t>(y) * width;
            const float* rRow = srcR + rowOff;
            const float* gRow = srcG + rowOff;
            const float* bRow = srcB + rowOff;
            if (writeFloat) {
                float* dst = reinterpret_cast<float*>(rowBuf.data());
                for (int x = 0; x < width; ++x) {
                    dst[3 * x]     = std::isfinite(rRow[x]) ? rRow[x] : 0.0f;
                    dst[3 * x + 1] = std::isfinite(gRow[x]) ? gRow[x] : 0.0f;
                    dst[3 * x + 2] = std::isfinite(bRow[x]) ? bRow[x] : 0.0f;
                }
            } else if (bitsPerSample == 16) {
                uint16_t* dst = reinterpret_cast<uint16_t*>(rowBuf.data());
                for (int x = 0; x < width; ++x) {
                    dst[3 * x]     = floatToU16(rRow[x]);
                    dst[3 * x + 1] = floatToU16(gRow[x]);
                    dst[3 * x + 2] = floatToU16(bRow[x]);
                }
            } else {
                uint8_t* dst = rowBuf.data();
                for (int x = 0; x < width; ++x) {
                    dst[3 * x]     = floatToU8(rRow[x]);
                    dst[3 * x + 1] = floatToU8(gRow[x]);
                    dst[3 * x + 2] = floatToU8(bRow[x]);
                }
            }
            if (TIFFWriteScanline(tif, rowBuf.data(), static_cast<uint32_t>(y), 0) < 0) {
                return false;
            }
        }
    }
    return true;
#else
    QtImageIO fallback;
    return fallback.writeImage(filepath, image, options);
#endif
}

} // namespace blastro
