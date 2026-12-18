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

#include "io/QtImageIO.h"
#include <QColorSpace>
#include <QFileInfo>
#include <QImageReader>
#include <QImageWriter>
#include <QRgba64>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <omp.h>
#include <stdexcept>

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

bool is16BitQImageFormat(QImage::Format fmt) {
    return fmt == QImage::Format_Grayscale16 ||
           fmt == QImage::Format_RGBX64 ||
           fmt == QImage::Format_RGBA64 ||
           fmt == QImage::Format_RGBA64_Premultiplied;
}

} // namespace

bool QtImageIO::supportsExtension(const std::string& ext) const {
    QString qext = QString::fromStdString(ext).toLower();
    if (qext.startsWith(".")) {
        qext = qext.mid(1);
    }

    QList<QByteArray> formats = QImageReader::supportedImageFormats();
    for (const auto& fmt : formats) {
        if (QString::fromLatin1(fmt).toLower() == qext) {
            return true;
        }
    }
    return false;
}

ImageVariant QtImageIO::readImage(const std::string& filepath) {
    // Allow arbitrarily large 16-bit astro images (Qt6 defaults to 128 MB)
    QImageReader::setAllocationLimit(0);

    QImageReader reader(QString::fromStdString(filepath));
    reader.setAutoTransform(true);
    QImage img = reader.read();
    if (img.isNull()) {
        throw std::runtime_error("Failed to load image: " + filepath +
                                 " (" + reader.errorString().toStdString() + ")");
    }

    const int width = img.width();
    const int height = img.height();
    const bool is16Bit = is16BitQImageFormat(img.format());

    if (img.isGrayscale()) {
        auto grayImg = std::make_shared<GrayscaleImage>(width, height);
        float* dst = grayImg->buffer()->data();

        if (is16Bit) {
            QImage g16 = (img.format() == QImage::Format_Grayscale16)
                             ? img
                             : img.convertToFormat(QImage::Format_Grayscale16);
            constexpr float inv65535 = 1.0f / 65535.0f;
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                const uint16_t* srcRow = reinterpret_cast<const uint16_t*>(g16.constScanLine(y));
                float* dstRow = dst + static_cast<size_t>(y) * width;
                for (int x = 0; x < width; ++x) {
                    dstRow[x] = static_cast<float>(srcRow[x]) * inv65535;
                }
            }
        } else {
            QImage g8 = (img.format() == QImage::Format_Grayscale8)
                            ? img
                            : img.convertToFormat(QImage::Format_Grayscale8);
            constexpr float inv255 = 1.0f / 255.0f;
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                const uint8_t* srcRow = g8.constScanLine(y);
                float* dstRow = dst + static_cast<size_t>(y) * width;
                for (int x = 0; x < width; ++x) {
                    dstRow[x] = static_cast<float>(srcRow[x]) * inv255;
                }
            }
        }
        return grayImg;
    } else {
        auto rgbImg = std::make_shared<RGBImage>(width, height);
        float* dstR = rgbImg->r()->buffer()->data();
        float* dstG = rgbImg->g()->buffer()->data();
        float* dstB = rgbImg->b()->buffer()->data();

        if (is16Bit) {
            QImage rgba64 = (img.format() == QImage::Format_RGBA64 || img.format() == QImage::Format_RGBX64)
                                ? img
                                : img.convertToFormat(QImage::Format_RGBA64);
            constexpr float inv65535 = 1.0f / 65535.0f;
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                const QRgba64* srcRow = reinterpret_cast<const QRgba64*>(rgba64.constScanLine(y));
                const size_t rowOff = static_cast<size_t>(y) * width;
                float* rRow = dstR + rowOff;
                float* gRow = dstG + rowOff;
                float* bRow = dstB + rowOff;
                for (int x = 0; x < width; ++x) {
                    rRow[x] = static_cast<float>(srcRow[x].red()) * inv65535;
                    gRow[x] = static_cast<float>(srcRow[x].green()) * inv65535;
                    bRow[x] = static_cast<float>(srcRow[x].blue()) * inv65535;
                }
            }
        } else {
            QImage rgb888 = (img.format() == QImage::Format_RGB888)
                                ? img
                                : img.convertToFormat(QImage::Format_RGB888);
            constexpr float inv255 = 1.0f / 255.0f;
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                const uint8_t* srcRow = rgb888.constScanLine(y);
                const size_t rowOff = static_cast<size_t>(y) * width;
                float* rRow = dstR + rowOff;
                float* gRow = dstG + rowOff;
                float* bRow = dstB + rowOff;
                for (int x = 0; x < width; ++x) {
                    rRow[x] = static_cast<float>(srcRow[3 * x]) * inv255;
                    gRow[x] = static_cast<float>(srcRow[3 * x + 1]) * inv255;
                    bRow[x] = static_cast<float>(srcRow[3 * x + 2]) * inv255;
                }
            }
        }
        return rgbImg;
    }
}

ImageBatchPtr QtImageIO::readBatch(const std::vector<std::string>& filepaths) {
    std::vector<std::string> names(filepaths.size());
    for (size_t i = 0; i < filepaths.size(); ++i) {
        names[i] = QFileInfo(QString::fromStdString(filepaths[i])).fileName().toStdString();
    }

    auto loader = [filepaths](int index) -> ImageVariant {
        QtImageIO reader;
        return reader.readImage(filepaths[index]);
    };
    return std::make_shared<ImageBatch>(static_cast<int>(filepaths.size()), loader, names, filepaths);
}

bool QtImageIO::writeImage(const std::string& filepath, const ImageVariant& image) {
    ImageExportOptions opts;
    QString ext = QFileInfo(QString::fromStdString(filepath)).suffix().toLower();
    opts.bitDepth = (ext == "png") ? 16 : 8;
    opts.jpegQuality = 95;
    opts.embedSrgbProfile = true;
    return writeImage(filepath, image, opts);
}

bool QtImageIO::writeImage(const std::string& filepath, const ImageVariant& image, const ImageExportOptions& options) {
    QString qpath = QString::fromStdString(filepath);
    QString ext = QFileInfo(qpath).suffix().toLower();
    const bool isJpeg = (ext == "jpg" || ext == "jpeg");
    const bool isPng = (ext == "png");
    const bool use16Bit = isPng && (options.bitDepth >= 16);

    QImage qimg;

    if (std::holds_alternative<GrayscaleImagePtr>(image)) {
        auto img = std::get<GrayscaleImagePtr>(image);
        if (!img || !img->buffer()) return false;
        const int width = img->width();
        const int height = img->height();
        const float* src = img->buffer()->data();

        if (use16Bit) {
            qimg = QImage(width, height, QImage::Format_Grayscale16);
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                uint16_t* dstRow = reinterpret_cast<uint16_t*>(qimg.scanLine(y));
                const float* srcRow = src + static_cast<size_t>(y) * width;
                for (int x = 0; x < width; ++x) {
                    dstRow[x] = floatToU16(srcRow[x]);
                }
            }
        } else {
            qimg = QImage(width, height, QImage::Format_Grayscale8);
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                uint8_t* dstRow = qimg.scanLine(y);
                const float* srcRow = src + static_cast<size_t>(y) * width;
                for (int x = 0; x < width; ++x) {
                    dstRow[x] = floatToU8(srcRow[x]);
                }
            }
        }
    } else {
        auto img = std::get<RGBImagePtr>(image);
        if (!img || !img->r() || !img->g() || !img->b()) return false;
        const int width = img->width();
        const int height = img->height();
        const float* srcR = img->r()->buffer()->data();
        const float* srcG = img->g()->buffer()->data();
        const float* srcB = img->b()->buffer()->data();

        if (use16Bit) {
            qimg = QImage(width, height, QImage::Format_RGBX64);
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                QRgba64* dstRow = reinterpret_cast<QRgba64*>(qimg.scanLine(y));
                const size_t rowOff = static_cast<size_t>(y) * width;
                const float* rRow = srcR + rowOff;
                const float* gRow = srcG + rowOff;
                const float* bRow = srcB + rowOff;
                for (int x = 0; x < width; ++x) {
                    dstRow[x] = QRgba64::fromRgba64(floatToU16(rRow[x]),
                                                    floatToU16(gRow[x]),
                                                    floatToU16(bRow[x]),
                                                    65535);
                }
            }
        } else {
            qimg = QImage(width, height, QImage::Format_RGB888);
            #pragma omp parallel for schedule(static)
            for (int y = 0; y < height; ++y) {
                uint8_t* dstRow = qimg.scanLine(y);
                const size_t rowOff = static_cast<size_t>(y) * width;
                const float* rRow = srcR + rowOff;
                const float* gRow = srcG + rowOff;
                const float* bRow = srcB + rowOff;
                for (int x = 0; x < width; ++x) {
                    dstRow[3 * x]     = floatToU8(rRow[x]);
                    dstRow[3 * x + 1] = floatToU8(gRow[x]);
                    dstRow[3 * x + 2] = floatToU8(bRow[x]);
                }
            }
        }
    }

    if (options.embedSrgbProfile) {
        qimg.setColorSpace(QColorSpace(QColorSpace::SRgb));
    }

    QImageWriter writer(qpath);
    if (isJpeg) {
        writer.setQuality(std::clamp(options.jpegQuality, 1, 100));
    } else if (isPng && options.pngCompression >= 0) {
        writer.setCompression(std::clamp(options.pngCompression, 0, 9));
    }
    return writer.write(qimg);
}

} // namespace blastro
