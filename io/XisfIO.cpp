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

#include "io/XisfIO.h"
#include "core/ImageMetadata.h"
#include <QByteArray>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <QtEndian>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef BLASTRO_HAS_LZ4
#include <lz4.h>
#endif

#ifdef BLASTRO_HAS_ZSTD
#include <zstd.h>
#endif

namespace blastro {

namespace {

constexpr double PI = 3.14159265358979323846;
constexpr uint32_t MAX_XISF_XML_HEADER_BYTES = 256u * 1024u * 1024u;

struct XisfImageDesc {
    QString id;
    int width = 0;
    int height = 0;
    int channels = 1;
    QString sampleFormat = "Float32";
    bool hasBounds = false;
    double boundsLow = 0.0;
    double boundsHigh = 1.0;
    bool bigEndian = false;
    bool planar = true; // "Planar" default, false for "Normal"
    QString location;
    QString compression;
    QString imageType;
    QByteArray embeddedBase64;
    std::map<std::string, std::string> fitsKeywords;
    std::map<std::string, std::string> properties;
};

static std::string cleanFitsValue(const QString& raw) {
    std::string valStr = raw.trimmed().toStdString();
    if (valStr.size() >= 2 && valStr.front() == '\'' && valStr.back() == '\'') {
        valStr = valStr.substr(1, valStr.size() - 2);
        while (!valStr.empty() && valStr.back() == ' ') {
            valStr.pop_back();
        }
    }
    return valStr;
}

static bool readXisfXmlHeader(QFile& file, QByteArray& xmlBytes, std::string& errOut) {
    char sig[16];
    if (file.read(sig, 16) != 16) {
        errOut = "File too short to be a valid XISF 1.0 file";
        return false;
    }
    if (std::memcmp(sig, "XISF0100", 8) != 0) {
        errOut = "Invalid XISF signature (expected 'XISF0100')";
        return false;
    }
    uint32_t hdrLen = qFromLittleEndian<uint32_t>(reinterpret_cast<const uchar*>(sig + 8));
    if (hdrLen == 0 || hdrLen > MAX_XISF_XML_HEADER_BYTES) {
        errOut = "Invalid XISF XML header length: " + std::to_string(hdrLen);
        return false;
    }
    xmlBytes = file.read(static_cast<qint64>(hdrLen));
    if (static_cast<uint32_t>(xmlBytes.size()) != hdrLen) {
        errOut = "Unexpected EOF while reading XISF XML header";
        return false;
    }
    return true;
}

static bool parseXisfXml(const QByteArray& xmlBytes,
                         bool readEmbeddedData,
                         XisfImageDesc& selectedImage,
                         std::string& errOut) {
    QXmlStreamReader xml(xmlBytes);
    std::vector<XisfImageDesc> images;
    std::map<std::string, std::string> globalProperties;

    bool inXisf = false;
    bool inImage = false;
    bool inMetadata = false;
    XisfImageDesc current;

    while (!xml.atEnd()) {
        QXmlStreamReader::TokenType token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            QStringView name = xml.name();
            if (name == QLatin1String("xisf")) {
                inXisf = true;
            } else if (inXisf && name == QLatin1String("Metadata")) {
                inMetadata = true;
            } else if (inXisf && name == QLatin1String("Image")) {
                inImage = true;
                current = XisfImageDesc{};
                const auto attrs = xml.attributes();
                current.id = attrs.value(QLatin1String("id")).toString();
                current.sampleFormat = attrs.value(QLatin1String("sampleFormat")).toString();
                if (current.sampleFormat.isEmpty()) {
                    current.sampleFormat = "Float32";
                }
                current.location = attrs.value(QLatin1String("location")).toString();
                current.compression = attrs.value(QLatin1String("compression")).toString();
                current.imageType = attrs.value(QLatin1String("imageType")).toString();

                QString byteOrder = attrs.value(QLatin1String("byteOrder")).toString().toLower();
                current.bigEndian = (byteOrder == "big");

                QString storage = attrs.value(QLatin1String("pixelStorage")).toString().toLower();
                current.planar = (storage != "normal");

                QString geom = attrs.value(QLatin1String("geometry")).toString();
                QStringList parts = geom.split(':', Qt::SkipEmptyParts);
                if (parts.size() >= 2) {
                    current.width = parts[0].toInt();
                    current.height = parts[1].toInt();
                    current.channels = (parts.size() >= 3) ? parts[2].toInt() : 1;
                }

                QString bounds = attrs.value(QLatin1String("bounds")).toString();
                if (!bounds.isEmpty()) {
                    QStringList bParts = bounds.split(':', Qt::SkipEmptyParts);
                    if (bParts.size() == 2) {
                        bool ok1 = false, ok2 = false;
                        double lo = bParts[0].toDouble(&ok1);
                        double hi = bParts[1].toDouble(&ok2);
                        if (ok1 && ok2 && hi > lo) {
                            current.hasBounds = true;
                            current.boundsLow = lo;
                            current.boundsHigh = hi;
                        }
                    }
                }
            } else if (inImage && name == QLatin1String("FITSKeyword")) {
                const auto attrs = xml.attributes();
                std::string kname = attrs.value(QLatin1String("name")).toString().trimmed().toStdString();
                if (!kname.empty() && kname != "COMMENT" && kname != "HISTORY") {
                    std::string kval = cleanFitsValue(attrs.value(QLatin1String("value")).toString());
                    current.fitsKeywords[kname] = kval;
                }
            } else if ((inImage || inMetadata) && name == QLatin1String("Property")) {
                const auto attrs = xml.attributes();
                std::string pid = attrs.value(QLatin1String("id")).toString().trimmed().toStdString();
                std::string pval;
                if (attrs.hasAttribute(QLatin1String("value"))) {
                    pval = attrs.value(QLatin1String("value")).toString().trimmed().toStdString();
                } else {
                    pval = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed().toStdString();
                }
                if (!pid.empty() && !pval.empty()) {
                    if (inImage) {
                        current.properties[pid] = pval;
                    } else {
                        globalProperties[pid] = pval;
                    }
                }
            } else if (inImage && name == QLatin1String("Data")) {
                if (readEmbeddedData) {
                    QString encoding = xml.attributes().value(QLatin1String("encoding")).toString().toLower();
                    QString text = xml.readElementText(QXmlStreamReader::SkipChildElements);
                    if (encoding.isEmpty() || encoding == "base64") {
                        current.embeddedBase64 = text.toLatin1();
                    }
                } else {
                    xml.skipCurrentElement();
                }
            }
        } else if (token == QXmlStreamReader::Characters && inImage && readEmbeddedData) {
            if (current.location.startsWith("inline:", Qt::CaseInsensitive) ||
                current.location.compare("embedded", Qt::CaseInsensitive) == 0) {
                QStringView txt = xml.text().trimmed();
                if (!txt.isEmpty()) {
                    current.embeddedBase64.append(txt.toLatin1());
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            QStringView name = xml.name();
            if (name == QLatin1String("Image") && inImage) {
                images.push_back(std::move(current));
                inImage = false;
            } else if (name == QLatin1String("Metadata")) {
                inMetadata = false;
            }
        }
    }

    if (xml.hasError()) {
        errOut = "XML parse error in XISF header: " + xml.errorString().toStdString();
        return false;
    }

    if (images.empty()) {
        errOut = "No <Image> element found in XISF header";
        return false;
    }

    // Prefer <Image id="integration"> (PixInsight WBPP masters), otherwise take first <Image>
    size_t bestIdx = 0;
    for (size_t i = 0; i < images.size(); ++i) {
        if (images[i].id.compare("integration", Qt::CaseInsensitive) == 0) {
            bestIdx = i;
            break;
        }
    }

    selectedImage = std::move(images[bestIdx]);
    // Merge global <Metadata> properties as fallbacks
    for (const auto& kv : globalProperties) {
        if (selectedImage.properties.find(kv.first) == selectedImage.properties.end()) {
            selectedImage.properties[kv.first] = kv.second;
        }
    }
    return true;
}

static void populateImageMetadata(const XisfImageDesc& desc, ImageMetadata& metadata) {
    for (const auto& kv : desc.fitsKeywords) {
        const std::string& name = kv.first;
        if (name == "SIMPLE" || name == "BITPIX" || name == "NAXIS" || name == "NAXIS1" ||
            name == "NAXIS2" || name == "NAXIS3" || name == "EXTEND" || name == "BSCALE" ||
            name == "BZERO" || name == "COMMENT" || name == "HISTORY") {
            continue;
        }
        metadata.fitsKeywords[name] = kv.second;
    }

    auto getDoubleKw = [&](const std::string& key, double& outVal) {
        auto it = metadata.fitsKeywords.find(key);
        if (it != metadata.fitsKeywords.end()) {
            try {
                outVal = std::stod(it->second);
                return true;
            } catch (...) {}
        }
        return false;
    };

    auto getDoubleProp = [&](const std::string& key, double& outVal) {
        auto it = desc.properties.find(key);
        if (it != desc.properties.end()) {
            try {
                outVal = std::stod(it->second);
                return true;
            } catch (...) {}
        }
        return false;
    };

    if (!getDoubleKw("EXPTIME", metadata.exposureTime)) {
        if (!getDoubleKw("EXPOSURE", metadata.exposureTime)) {
            if (!getDoubleProp("Instrument:ExposureTime", metadata.exposureTime)) {
                getDoubleProp("Instrument:FrameExposureTime", metadata.exposureTime);
            }
        }
    }

    if (!getDoubleKw("GAIN", metadata.gain)) {
        getDoubleProp("Instrument:Camera:Gain", metadata.gain);
    }

    auto itF = metadata.fitsKeywords.find("FILTER");
    if (itF != metadata.fitsKeywords.end() && !itF->second.empty()) {
        metadata.filter = itF->second;
    } else {
        itF = metadata.fitsKeywords.find("FILTNAM");
        if (itF != metadata.fitsKeywords.end() && !itF->second.empty()) {
            metadata.filter = itF->second;
        } else {
            auto itP = desc.properties.find("Instrument:Filter:Name");
            if (itP != desc.properties.end() && !itP->second.empty()) {
                metadata.filter = itP->second;
            }
        }
    }

    double crval1 = 0.0, crval2 = 0.0;
    if (getDoubleKw("CRVAL1", crval1) && getDoubleKw("CRVAL2", crval2)) {
        metadata.wcsSolved = true;
        metadata.wcsRaCenter = crval1;
        metadata.wcsDecCenter = crval2;

        double cd11 = 0.0, cd12 = 0.0, cd21 = 0.0, cd22 = 0.0;
        bool hasCD = getDoubleKw("CD1_1", cd11) && getDoubleKw("CD1_2", cd12) &&
                     getDoubleKw("CD2_1", cd21) && getDoubleKw("CD2_2", cd22);
        if (hasCD) {
            metadata.wcsPixelScale = std::sqrt(cd11 * cd11 + cd21 * cd21) * 3600.0;
            metadata.wcsRotation = std::atan2(cd12, cd11) * 180.0 / PI;
        } else {
            double cdelt1 = 0.0;
            if (getDoubleKw("CDELT1", cdelt1)) {
                metadata.wcsPixelScale = std::abs(cdelt1) * 3600.0;
            }
            getDoubleKw("CROTA2", metadata.wcsRotation);
        }
    } else {
        metadata.wcsSolved = false;
    }
}

static void populateHeaderInfo(const XisfImageDesc& desc, FitsHeaderInfo& info) {
    info = FitsHeaderInfo{};
    info.width = desc.width;
    info.height = desc.height;

    auto getDoubleKw = [&](const std::string& key, double& outVal) {
        auto it = desc.fitsKeywords.find(key);
        if (it != desc.fitsKeywords.end()) {
            try {
                outVal = std::stod(it->second);
                return true;
            } catch (...) {}
        }
        return false;
    };

    auto getIntKw = [&](const std::string& key, int& outVal) {
        auto it = desc.fitsKeywords.find(key);
        if (it != desc.fitsKeywords.end()) {
            try {
                outVal = static_cast<int>(std::round(std::stod(it->second)));
                return true;
            } catch (...) {}
        }
        return false;
    };

    auto getDoubleProp = [&](const std::string& key, double& outVal) {
        auto it = desc.properties.find(key);
        if (it != desc.properties.end()) {
            try {
                outVal = std::stod(it->second);
                return true;
            } catch (...) {}
        }
        return false;
    };

    // Exposure time
    if (!getDoubleKw("EXPTIME", info.exposureTime)) {
        if (!getDoubleKw("EXPOSURE", info.exposureTime)) {
            if (!getDoubleProp("Instrument:ExposureTime", info.exposureTime)) {
                getDoubleProp("Instrument:FrameExposureTime", info.exposureTime);
            }
        }
    }

    // Filter
    auto itF = desc.fitsKeywords.find("FILTER");
    if (itF != desc.fitsKeywords.end() && !itF->second.empty()) {
        info.filter = itF->second;
    } else {
        itF = desc.fitsKeywords.find("FILTNAM");
        if (itF != desc.fitsKeywords.end() && !itF->second.empty()) {
            info.filter = itF->second;
        } else {
            auto itP = desc.properties.find("Instrument:Filter:Name");
            if (itP != desc.properties.end() && !itP->second.empty()) {
                info.filter = itP->second;
            }
        }
    }

    // Image type & master flag: check FITS IMAGETYP first, then XISF imageType attribute
    auto classifyImageType = [&](std::string raw) {
        std::transform(raw.begin(), raw.end(), raw.begin(), ::tolower);
        if (raw.find("master") != std::string::npos) {
            info.isMaster = true;
        }
        if (raw.find("bias") != std::string::npos) {
            info.imageType = "Bias";
            return true;
        }
        if (raw.find("dark") != std::string::npos) {
            info.imageType = "Dark";
            return true;
        }
        if (raw.find("flat") != std::string::npos) {
            info.imageType = "Flat";
            return true;
        }
        if (raw.find("light") != std::string::npos) {
            info.imageType = "Light";
            return true;
        }
        return false;
    };

    bool classified = false;
    auto itType = desc.fitsKeywords.find("IMAGETYP");
    if (itType != desc.fitsKeywords.end() && !itType->second.empty()) {
        classified = classifyImageType(itType->second);
    }
    if (!desc.imageType.isEmpty()) {
        std::string xisfType = desc.imageType.toStdString();
        std::string xisfTypeLower = xisfType;
        std::transform(xisfTypeLower.begin(), xisfTypeLower.end(), xisfTypeLower.begin(), ::tolower);
        if (xisfTypeLower.find("master") != std::string::npos) {
            info.isMaster = true;
        }
        if (!classified) {
            classifyImageType(xisfType);
        }
    }
    if (!info.isMaster && (info.imageType == "Bias" || info.imageType == "Dark" || info.imageType == "Flat")) {
        int stackCnt = 0;
        if (getIntKw("STACKCNT", stackCnt) && stackCnt > 1) {
            info.isMaster = true;
        }
    }

    // Binning
    if (!getIntKw("XBINNING", info.binningX)) {
        double bx = 1.0;
        if (getDoubleProp("Instrument:Camera:XBinning", bx) ||
            getDoubleProp("Instrument:Sensor:XBinning", bx)) {
            info.binningX = static_cast<int>(std::round(bx));
        }
    }
    if (!getIntKw("YBINNING", info.binningY)) {
        double by = 1.0;
        if (getDoubleProp("Instrument:Camera:YBinning", by) ||
            getDoubleProp("Instrument:Sensor:YBinning", by)) {
            info.binningY = static_cast<int>(std::round(by));
        }
    }

    // Gain
    if (getDoubleKw("GAIN", info.gain) || getDoubleProp("Instrument:Camera:Gain", info.gain)) {
        info.hasGain = true;
    } else {
        info.gain = 0.0;
        info.hasGain = false;
    }

    // Object name
    auto itObj = desc.fitsKeywords.find("OBJECT");
    if (itObj != desc.fitsKeywords.end() && !itObj->second.empty()) {
        info.objectName = itObj->second;
    } else {
        auto itObjP = desc.properties.find("Observation:Object:Name");
        if (itObjP != desc.properties.end()) {
            info.objectName = itObjP->second;
        }
    }

    // Focal length (FITS is in mm; XISF Instrument:Telescope:FocalLength is in meters)
    if (!getDoubleKw("FOCALLEN", info.focalLength)) {
        double flMeters = 0.0;
        if (getDoubleProp("Instrument:Telescope:FocalLength", flMeters) && flMeters > 0.0) {
            info.focalLength = flMeters * 1000.0;
        }
    }

    // Pixel size (um)
    if (!getDoubleKw("XPIXSZ", info.pixelSize)) {
        getDoubleKw("YPIXSZ", info.pixelSize);
    }

    // RA / Dec
    double ra = -1.0, dec = -99.0;
    bool foundRaDec = (getDoubleKw("CRVAL1", ra) && getDoubleKw("CRVAL2", dec)) ||
                      (getDoubleKw("RA", ra) && getDoubleKw("DEC", dec)) ||
                      (getDoubleKw("OBJCTRA", ra) && getDoubleKw("OBJCTDEC", dec)) ||
                      (getDoubleProp("Observation:Center:RA", ra) && getDoubleProp("Observation:Center:Dec", dec));
    if (foundRaDec && ra >= 0.0 && dec >= -90.0) {
        info.raHint = ra;
        info.decHint = dec;
        info.hasRaDec = true;
    }
}

static std::vector<uint8_t> byteShuffle(const uint8_t* src, size_t size, size_t itemSize) {
    if (itemSize <= 1 || size < itemSize) {
        return std::vector<uint8_t>(src, src + size);
    }
    std::vector<uint8_t> dst(size);
    const size_t items = size / itemSize;
    const size_t rem = size % itemSize;

    #pragma omp parallel for schedule(static) if(items >= 16384)
    for (size_t i = 0; i < items; ++i) {
        const uint8_t* inPtr = src + i * itemSize;
        for (size_t b = 0; b < itemSize; ++b) {
            dst[b * items + i] = inPtr[b];
        }
    }
    if (rem > 0) {
        std::memcpy(dst.data() + items * itemSize, src + items * itemSize, rem);
    }
    return dst;
}

static std::vector<uint8_t> byteUnshuffle(const uint8_t* src, size_t size, size_t itemSize) {
    if (itemSize <= 1 || size < itemSize) {
        return std::vector<uint8_t>(src, src + size);
    }
    std::vector<uint8_t> dst(size);
    const size_t items = size / itemSize;
    const size_t rem = size % itemSize;

    #pragma omp parallel for schedule(static) if(items >= 16384)
    for (size_t i = 0; i < items; ++i) {
        uint8_t* outPtr = dst.data() + i * itemSize;
        for (size_t b = 0; b < itemSize; ++b) {
            outPtr[b] = src[b * items + i];
        }
    }
    if (rem > 0) {
        std::memcpy(dst.data() + items * itemSize, src + items * itemSize, rem);
    }
    return dst;
}

static std::vector<uint8_t> decompressPayload(const QByteArray& raw, const QString& compressionSpec) {
    if (compressionSpec.isEmpty()) {
        std::vector<uint8_t> out(static_cast<size_t>(raw.size()));
        if (!out.empty()) {
            std::memcpy(out.data(), raw.constData(), out.size());
        }
        return out;
    }

    QStringList parts = compressionSpec.split(':', Qt::SkipEmptyParts);
    if (parts.size() < 2) {
        throw std::runtime_error("Invalid XISF compression attribute: " + compressionSpec.toStdString());
    }

    QString codec = parts[0].toLower();
    bool okSize = false;
    uint64_t uncompressedSize = parts[1].toULongLong(&okSize);
    if (!okSize || uncompressedSize == 0) {
        throw std::runtime_error("Invalid XISF uncompressed size in compression attribute: " + compressionSpec.toStdString());
    }

    bool shuffled = codec.endsWith("+sh");
    QString baseCodec = shuffled ? codec.left(codec.size() - 3) : codec;
    size_t itemSize = 0;
    if (shuffled) {
        if (parts.size() < 3) {
            throw std::runtime_error("Missing byte-shuffle itemSize in XISF compression attribute: " + compressionSpec.toStdString());
        }
        itemSize = static_cast<size_t>(parts[2].toULongLong());
    }

    std::vector<uint8_t> decompressed;

    if (baseCodec == "zlib") {
        if (uncompressedSize > std::numeric_limits<uint32_t>::max()) {
            throw std::runtime_error("XISF zlib payload exceeds 4GB limit for qUncompress");
        }
        QByteArray prefixed;
        prefixed.resize(4 + raw.size());
        qToBigEndian<uint32_t>(static_cast<uint32_t>(uncompressedSize),
                               reinterpret_cast<uchar*>(prefixed.data()));
        if (!raw.isEmpty()) {
            std::memcpy(prefixed.data() + 4, raw.constData(), static_cast<size_t>(raw.size()));
        }
        QByteArray out = qUncompress(prefixed);
        if (static_cast<uint64_t>(out.size()) != uncompressedSize) {
            throw std::runtime_error("XISF zlib decompression failed (expected " +
                                     std::to_string(uncompressedSize) + " bytes, got " +
                                     std::to_string(out.size()) + ")");
        }
        decompressed.resize(static_cast<size_t>(uncompressedSize));
        std::memcpy(decompressed.data(), out.constData(), decompressed.size());
    } else if (baseCodec == "lz4" || baseCodec == "lz4hc") {
#ifdef BLASTRO_HAS_LZ4
        if (uncompressedSize > static_cast<uint64_t>(std::numeric_limits<int>::max()) ||
            raw.size() > std::numeric_limits<int>::max()) {
            throw std::runtime_error("XISF LZ4 payload exceeds LZ4 block size limit");
        }
        decompressed.resize(static_cast<size_t>(uncompressedSize));
        int res = LZ4_decompress_safe(raw.constData(),
                                      reinterpret_cast<char*>(decompressed.data()),
                                      static_cast<int>(raw.size()),
                                      static_cast<int>(uncompressedSize));
        if (res < 0 || static_cast<uint64_t>(res) != uncompressedSize) {
            throw std::runtime_error("XISF LZ4 decompression failed (code " + std::to_string(res) + ")");
        }
#else
        throw std::runtime_error("XISF LZ4 decompression is not supported (built without liblz4)");
#endif
    } else if (baseCodec == "zstd") {
#ifdef BLASTRO_HAS_ZSTD
        decompressed.resize(static_cast<size_t>(uncompressedSize));
        size_t res = ZSTD_decompress(decompressed.data(),
                                     decompressed.size(),
                                     raw.constData(),
                                     static_cast<size_t>(raw.size()));
        if (ZSTD_isError(res) || res != uncompressedSize) {
            throw std::runtime_error(std::string("XISF Zstd decompression failed: ") + ZSTD_getErrorName(res));
        }
#else
        throw std::runtime_error("XISF Zstd decompression is not supported (built without libzstd)");
#endif
    } else {
        throw std::runtime_error("Unsupported XISF compression codec: " + codec.toStdString());
    }

    if (shuffled && itemSize > 1) {
        return byteUnshuffle(decompressed.data(), decompressed.size(), itemSize);
    }
    return decompressed;
}

template <typename T>
static T readSampleRaw(const uint8_t* ptr, bool bigEndian) {
    T val;
    std::memcpy(&val, ptr, sizeof(T));
    if constexpr (sizeof(T) == 2) {
        uint16_t u;
        std::memcpy(&u, &val, 2);
        u = bigEndian ? qFromBigEndian(u) : qFromLittleEndian(u);
        std::memcpy(&val, &u, 2);
    } else if constexpr (sizeof(T) == 4) {
        uint32_t u;
        std::memcpy(&u, &val, 4);
        u = bigEndian ? qFromBigEndian(u) : qFromLittleEndian(u);
        std::memcpy(&val, &u, 4);
    } else if constexpr (sizeof(T) == 8) {
        uint64_t u;
        std::memcpy(&u, &val, 8);
        u = bigEndian ? qFromBigEndian(u) : qFromLittleEndian(u);
        std::memcpy(&val, &u, 8);
    }
    return val;
}

template <typename SampleT>
static void decodeSamples(const uint8_t* rawBytes,
                          size_t numPixels,
                          int channels,
                          bool planar,
                          bool bigEndian,
                          double offset,
                          double invScale,
                          float* dstPlanes[3]) {
    constexpr size_t elemSize = sizeof(SampleT);
    if (channels == 1) {
        float* dst = dstPlanes[0];
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < numPixels; ++i) {
            SampleT s = readSampleRaw<SampleT>(rawBytes + i * elemSize, bigEndian);
            dst[i] = static_cast<float>((static_cast<double>(s) - offset) * invScale);
        }
    } else if (planar) {
        for (int c = 0; c < channels; ++c) {
            const uint8_t* planeBytes = rawBytes + static_cast<size_t>(c) * numPixels * elemSize;
            float* dst = dstPlanes[c];
            #pragma omp parallel for schedule(static)
            for (size_t i = 0; i < numPixels; ++i) {
                SampleT s = readSampleRaw<SampleT>(planeBytes + i * elemSize, bigEndian);
                dst[i] = static_cast<float>((static_cast<double>(s) - offset) * invScale);
            }
        }
    } else {
        // Normal (interleaved) RGB
        float* dstR = dstPlanes[0];
        float* dstG = dstPlanes[1];
        float* dstB = dstPlanes[2];
        const size_t stride = static_cast<size_t>(channels) * elemSize;
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < numPixels; ++i) {
            const uint8_t* px = rawBytes + i * stride;
            SampleT r = readSampleRaw<SampleT>(px + 0 * elemSize, bigEndian);
            SampleT g = readSampleRaw<SampleT>(px + 1 * elemSize, bigEndian);
            SampleT b = readSampleRaw<SampleT>(px + 2 * elemSize, bigEndian);
            dstR[i] = static_cast<float>((static_cast<double>(r) - offset) * invScale);
            dstG[i] = static_cast<float>((static_cast<double>(g) - offset) * invScale);
            dstB[i] = static_cast<float>((static_cast<double>(b) - offset) * invScale);
        }
    }
}

} // namespace

bool XisfIO::supportsExtension(const std::string& ext) const {
    std::string lowerExt = ext;
    std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(), ::tolower);
    return (lowerExt == "xisf" || lowerExt == ".xisf");
}

bool XisfIO::readHeaderInfo(const std::string& filepath, FitsHeaderInfo& info) {
    QFile file(QString::fromStdString(filepath));
    if (!file.open(QIODevice::ReadOnly)) {
        return false;
    }

    QByteArray xmlBytes;
    std::string err;
    if (!readXisfXmlHeader(file, xmlBytes, err)) {
        return false;
    }

    XisfImageDesc desc;
    if (!parseXisfXml(xmlBytes, /*readEmbeddedData=*/false, desc, err)) {
        return false;
    }

    populateHeaderInfo(desc, info);
    if (!info.isMaster && (info.imageType == "Bias" || info.imageType == "Dark" || info.imageType == "Flat")) {
        QString baseName = QFileInfo(QString::fromStdString(filepath)).fileName().toLower();
        if (baseName.contains("master")) {
            info.isMaster = true;
        }
    }
    return true;
}

ImageVariant XisfIO::readImage(const std::string& filepath) {
    QFile file(QString::fromStdString(filepath));
    if (!file.open(QIODevice::ReadOnly)) {
        throw std::runtime_error("Failed to open XISF file: " + filepath);
    }

    QByteArray xmlBytes;
    std::string err;
    if (!readXisfXmlHeader(file, xmlBytes, err)) {
        throw std::runtime_error("XISF read error (" + filepath + "): " + err);
    }

    XisfImageDesc desc;
    if (!parseXisfXml(xmlBytes, /*readEmbeddedData=*/true, desc, err)) {
        throw std::runtime_error("XISF XML error (" + filepath + "): " + err);
    }

    if (desc.width <= 0 || desc.height <= 0) {
        throw std::runtime_error("Invalid XISF geometry in " + filepath);
    }
    if (desc.channels != 1 && desc.channels != 3) {
        throw std::runtime_error("Unsupported XISF channel count (" +
                                 std::to_string(desc.channels) + ") in " + filepath);
    }

    // Read raw (possibly compressed) payload
    QByteArray rawPayload;
    if (desc.location.startsWith("attachment:", Qt::CaseInsensitive)) {
        QStringList parts = desc.location.split(':', Qt::SkipEmptyParts);
        if (parts.size() < 3) {
            throw std::runtime_error("Invalid XISF attachment location: " + desc.location.toStdString());
        }
        bool okOff = false, okSz = false;
        qint64 offset = parts[1].toLongLong(&okOff);
        qint64 size = parts[2].toLongLong(&okSz);
        if (!okOff || !okSz || offset < 0 || size <= 0) {
            throw std::runtime_error("Invalid XISF attachment offset/size: " + desc.location.toStdString());
        }
        if (!file.seek(offset)) {
            throw std::runtime_error("Failed to seek to XISF attachment offset " + std::to_string(offset));
        }
        rawPayload = file.read(size);
        if (rawPayload.size() != size) {
            throw std::runtime_error("Unexpected EOF reading XISF attachment payload");
        }
    } else if (desc.location.compare("embedded", Qt::CaseInsensitive) == 0 ||
               desc.location.startsWith("inline:", Qt::CaseInsensitive)) {
        if (desc.embeddedBase64.isEmpty()) {
            throw std::runtime_error("Empty embedded/inline data in XISF file: " + filepath);
        }
        rawPayload = QByteArray::fromBase64(desc.embeddedBase64);
    } else {
        throw std::runtime_error("Unsupported XISF data location: " + desc.location.toStdString());
    }

    std::vector<uint8_t> pixelBytes = decompressPayload(rawPayload, desc.compression);

    const size_t numPixels = static_cast<size_t>(desc.width) * static_cast<size_t>(desc.height);
    const QString fmt = desc.sampleFormat.toLower();

    size_t sampleSize = 0;
    if (fmt == "uint8") sampleSize = 1;
    else if (fmt == "uint16") sampleSize = 2;
    else if (fmt == "uint32" || fmt == "float32") sampleSize = 4;
    else if (fmt == "uint64" || fmt == "float64") sampleSize = 8;
    else {
        throw std::runtime_error("Unsupported XISF sampleFormat: " + desc.sampleFormat.toStdString());
    }

    const size_t expectedBytes = numPixels * static_cast<size_t>(desc.channels) * sampleSize;
    if (pixelBytes.size() < expectedBytes) {
        throw std::runtime_error("XISF pixel buffer too small (expected " +
                                 std::to_string(expectedBytes) + " bytes, got " +
                                 std::to_string(pixelBytes.size()) + ")");
    }

    float* dstPlanes[3] = {nullptr, nullptr, nullptr};
    GrayscaleImagePtr grayImg;
    RGBImagePtr rgbImg;

    if (desc.channels == 1) {
        grayImg = std::make_shared<GrayscaleImage>(desc.width, desc.height);
        populateImageMetadata(desc, grayImg->metadata());
        dstPlanes[0] = grayImg->buffer()->data();
    } else {
        rgbImg = std::make_shared<RGBImage>(desc.width, desc.height);
        populateImageMetadata(desc, rgbImg->metadata());
        dstPlanes[0] = rgbImg->r()->buffer()->data();
        dstPlanes[1] = rgbImg->g()->buffer()->data();
        dstPlanes[2] = rgbImg->b()->buffer()->data();
    }

    // Determine normalization offset & inverse scale
    double offset = 0.0;
    double invScale = 1.0;

    if (fmt == "float32" || fmt == "float64") {
        if (desc.hasBounds && (desc.boundsLow != 0.0 || desc.boundsHigh != 1.0)) {
            offset = desc.boundsLow;
            invScale = 1.0 / (desc.boundsHigh - desc.boundsLow);
        }
    } else {
        if (desc.hasBounds) {
            offset = desc.boundsLow;
            invScale = 1.0 / (desc.boundsHigh - desc.boundsLow);
        } else if (fmt == "uint8") {
            invScale = 1.0 / 255.0;
        } else if (fmt == "uint16") {
            invScale = 1.0 / 65535.0;
        } else if (fmt == "uint32") {
            invScale = 1.0 / 4294967295.0;
        } else if (fmt == "uint64") {
            invScale = 1.0 / 18446744073709551615.0;
        }
    }

    if (fmt == "float32") {
        decodeSamples<float>(pixelBytes.data(), numPixels, desc.channels, desc.planar, desc.bigEndian, offset, invScale, dstPlanes);
    } else if (fmt == "float64") {
        decodeSamples<double>(pixelBytes.data(), numPixels, desc.channels, desc.planar, desc.bigEndian, offset, invScale, dstPlanes);
    } else if (fmt == "uint8") {
        decodeSamples<uint8_t>(pixelBytes.data(), numPixels, desc.channels, desc.planar, desc.bigEndian, offset, invScale, dstPlanes);
    } else if (fmt == "uint16") {
        decodeSamples<uint16_t>(pixelBytes.data(), numPixels, desc.channels, desc.planar, desc.bigEndian, offset, invScale, dstPlanes);
    } else if (fmt == "uint32") {
        decodeSamples<uint32_t>(pixelBytes.data(), numPixels, desc.channels, desc.planar, desc.bigEndian, offset, invScale, dstPlanes);
    } else if (fmt == "uint64") {
        decodeSamples<uint64_t>(pixelBytes.data(), numPixels, desc.channels, desc.planar, desc.bigEndian, offset, invScale, dstPlanes);
    }

    if (desc.channels == 1) {
        return grayImg;
    }
    return rgbImg;
}

ImageBatchPtr XisfIO::readBatch(const std::vector<std::string>& filepaths) {
    std::vector<std::string> names(filepaths.size());
    for (size_t i = 0; i < filepaths.size(); ++i) {
        names[i] = QFileInfo(QString::fromStdString(filepaths[i])).fileName().toStdString();
    }

    auto loader = [filepaths](int index) -> ImageVariant {
        XisfIO reader;
        return reader.readImage(filepaths[index]);
    };
    return std::make_shared<ImageBatch>(static_cast<int>(filepaths.size()), loader, names, filepaths);
}

static QByteArray buildXisfXmlHeader(int width,
                                     int height,
                                     int channels,
                                     const ImageMetadata& metadata,
                                     uint64_t attachmentOffset,
                                     uint64_t attachmentSize,
                                     const QString& compressionAttr) {
    QByteArray xmlBytes;
    QXmlStreamWriter xml(&xmlBytes);
    xml.setAutoFormatting(true);
    xml.writeStartDocument("1.0");
    xml.writeStartElement("xisf");
    xml.writeAttribute("version", "1.0");
    xml.writeAttribute("xmlns", "http://www.pixinsight.com/xisf");

    xml.writeStartElement("Image");
    xml.writeAttribute("geometry", QString("%1:%2:%3").arg(width).arg(height).arg(channels));
    xml.writeAttribute("sampleFormat", "Float32");
    xml.writeAttribute("bounds", "0:1");
    xml.writeAttribute("colorSpace", channels == 1 ? "Gray" : "RGB");
    xml.writeAttribute("pixelStorage", "Planar");
    xml.writeAttribute("byteOrder", "little");
    xml.writeAttribute("location", QString("attachment:%1:%2").arg(attachmentOffset).arg(attachmentSize));
    if (!compressionAttr.isEmpty()) {
        xml.writeAttribute("compression", compressionAttr);
    }

    auto writeFitsKw = [&](const QString& name, const QString& value, const QString& comment = QString()) {
        xml.writeEmptyElement("FITSKeyword");
        xml.writeAttribute("name", name);
        xml.writeAttribute("value", value);
        xml.writeAttribute("comment", comment);
    };

    auto isNumeric = [](const std::string& val) {
        if (val.empty()) return false;
        size_t idx = 0;
        try {
            std::stod(val, &idx);
            return idx == val.size();
        } catch (...) {
            return false;
        }
    };

    auto hasValidDouble = [&](const std::string& key) -> bool {
        auto it = metadata.fitsKeywords.find(key);
        if (it == metadata.fitsKeywords.end()) return false;
        try {
            double v = std::stod(it->second);
            return std::isfinite(v);
        } catch (...) {
            return false;
        }
    };

    const bool hasExactCD = hasValidDouble("CD1_1") && hasValidDouble("CD1_2") &&
                            hasValidDouble("CD2_1") && hasValidDouble("CD2_2");
    const bool hasPcCdelt = hasValidDouble("CDELT1") && hasValidDouble("CDELT2") &&
                            (hasValidDouble("PC1_1") || hasValidDouble("PC1_2") ||
                             hasValidDouble("PC2_1") || hasValidDouble("PC2_2"));
    const bool hasExactWcsMatrix = hasExactCD || hasPcCdelt;

    for (const auto& pair : metadata.fitsKeywords) {
        const std::string& name = pair.first;
        const std::string& val = pair.second;
        if (name == "SIMPLE" || name == "BITPIX" || name == "NAXIS" || name == "NAXIS1" ||
            name == "NAXIS2" || name == "NAXIS3" || name == "EXTEND" || name == "BSCALE" ||
            name == "BZERO") {
            continue;
        }
        if (name == "EXPTIME" || name == "GAIN" || name == "FILTER" || name == "FILTNAM" ||
            (metadata.wcsSolved && (name == "CRVAL1" || name == "CRVAL2")) ||
            (!hasExactCD && (name == "CD1_1" || name == "CD1_2" || name == "CD2_1" || name == "CD2_2")) ||
            name == "WCS_SLVD") {
            continue;
        }
        QString formattedVal;
        if (val == "T" || val == "F" || isNumeric(val)) {
            formattedVal = QString::fromStdString(val);
        } else {
            formattedVal = QString("'%1'").arg(QString::fromStdString(val));
        }
        writeFitsKw(QString::fromStdString(name), formattedVal);
    }

    if (metadata.exposureTime > 0.0) {
        writeFitsKw("EXPTIME", QString::number(metadata.exposureTime, 'g', 10), "Exposure time in seconds");
    }
    if (metadata.gain > 0.0) {
        writeFitsKw("GAIN", QString::number(metadata.gain, 'g', 10), "Detector gain");
    }
    if (metadata.filter != "None" && !metadata.filter.empty()) {
        writeFitsKw("FILTER", QString("'%1'").arg(QString::fromStdString(metadata.filter)), "Filter used");
    }
    if (metadata.wcsSolved) {
        writeFitsKw("WCS_SLVD", "1", "WCS solved by BLastro");
        writeFitsKw("CRVAL1", QString::number(metadata.wcsRaCenter, 'g', 12), "RA at reference pixel");
        writeFitsKw("CRVAL2", QString::number(metadata.wcsDecCenter, 'g', 12), "DEC at reference pixel");

        if (!hasExactWcsMatrix) {
            double scaleDeg = metadata.wcsPixelScale / 3600.0;
            double rotRad = metadata.wcsRotation * PI / 180.0;
            double cd11 = -scaleDeg * std::cos(rotRad);
            double cd12 =  scaleDeg * std::sin(rotRad);
            double cd21 =  scaleDeg * std::sin(rotRad);
            double cd22 =  scaleDeg * std::cos(rotRad);

            writeFitsKw("CD1_1", QString::number(cd11, 'g', 12), "WCS CD matrix 1_1");
            writeFitsKw("CD1_2", QString::number(cd12, 'g', 12), "WCS CD matrix 1_2");
            writeFitsKw("CD2_1", QString::number(cd21, 'g', 12), "WCS CD matrix 2_1");
            writeFitsKw("CD2_2", QString::number(cd22, 'g', 12), "WCS CD matrix 2_2");
        }
    }

    xml.writeEndElement(); // </Image>

    xml.writeStartElement("Metadata");
    xml.writeStartElement("Property");
    xml.writeAttribute("id", "XISF:CreatorApplication");
    xml.writeAttribute("type", "String");
    xml.writeCharacters("BLastro");
    xml.writeEndElement(); // </Property>
    xml.writeEndElement(); // </Metadata>

    xml.writeEndElement(); // </xisf>
    xml.writeEndDocument();
    return xmlBytes;
}

bool XisfIO::writeImage(const std::string& filepath, const ImageVariant& image) {
    int width = 0;
    int height = 0;
    int channels = 0;
    ImageMetadata metadata;
    const float* srcPlanes[3] = {nullptr, nullptr, nullptr};

    if (std::holds_alternative<GrayscaleImagePtr>(image)) {
        auto gray = std::get<GrayscaleImagePtr>(image);
        if (!gray) return false;
        width = gray->width();
        height = gray->height();
        channels = 1;
        metadata = gray->metadata();
        srcPlanes[0] = gray->buffer()->data();
    } else if (std::holds_alternative<RGBImagePtr>(image)) {
        auto rgb = std::get<RGBImagePtr>(image);
        if (!rgb) return false;
        width = rgb->width();
        height = rgb->height();
        channels = 3;
        metadata = rgb->metadata();
        srcPlanes[0] = rgb->r()->buffer()->data();
        srcPlanes[1] = rgb->g()->buffer()->data();
        srcPlanes[2] = rgb->b()->buffer()->data();
    } else {
        return false;
    }

    if (width <= 0 || height <= 0) return false;

    const size_t numPixels = static_cast<size_t>(width) * static_cast<size_t>(height);
    const size_t planeBytes = numPixels * sizeof(float);
    const size_t totalBytes = planeBytes * static_cast<size_t>(channels);

    // Pack Float32 Planar little-endian bytes
    std::vector<uint8_t> rawBytes(totalBytes);
    for (int c = 0; c < channels; ++c) {
        const float* src = srcPlanes[c];
        uint8_t* dst = rawBytes.data() + static_cast<size_t>(c) * planeBytes;
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
        std::memcpy(dst, src, planeBytes);
#else
        #pragma omp parallel for schedule(static)
        for (size_t i = 0; i < numPixels; ++i) {
            uint32_t u;
            std::memcpy(&u, &src[i], 4);
            qToLittleEndian<uint32_t>(u, dst + i * 4);
        }
#endif
    }

    // Compress with zlib+sh (4-byte shuffle) when payload fits in qCompress (<= INT_MAX)
    QByteArray payload;
    QString compressionAttr;
    if (totalBytes <= static_cast<size_t>(std::numeric_limits<int>::max())) {
        std::vector<uint8_t> shuffled = byteShuffle(rawBytes.data(), rawBytes.size(), sizeof(float));
        QByteArray qComp = qCompress(shuffled.data(), static_cast<int>(shuffled.size()), 6);
        if (qComp.size() > 4) {
            // Strip Qt's 4-byte big-endian uncompressed-length prefix to get a standard zlib stream
            payload = qComp.mid(4);
            compressionAttr = QString("zlib+sh:%1:4").arg(static_cast<qulonglong>(totalBytes));
        }
    }

    const char* payloadPtr = nullptr;
    qint64 payloadSize = 0;
    if (!payload.isEmpty()) {
        payloadPtr = payload.constData();
        payloadSize = payload.size();
    } else {
        payloadPtr = reinterpret_cast<const char*>(rawBytes.data());
        payloadSize = static_cast<qint64>(rawBytes.size());
    }

    // Compute 4096-byte aligned attachment offset iteratively (converges in 1-2 steps)
    uint64_t attachmentOffset = 4096;
    QByteArray xmlBytes;
    for (int iter = 0; iter < 4; ++iter) {
        xmlBytes = buildXisfXmlHeader(width, height, channels, metadata,
                                      attachmentOffset, static_cast<uint64_t>(payloadSize),
                                      compressionAttr);
        uint64_t minEnd = 16 + static_cast<uint64_t>(xmlBytes.size());
        uint64_t alignedOffset = ((minEnd + 4095) / 4096) * 4096;
        if (alignedOffset == attachmentOffset) {
            break;
        }
        attachmentOffset = alignedOffset;
    }

    QFile file(QString::fromStdString(filepath));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }

    char header[16] = {0};
    std::memcpy(header, "XISF0100", 8);
    qToLittleEndian<uint32_t>(static_cast<uint32_t>(xmlBytes.size()),
                              reinterpret_cast<uchar*>(header + 8));

    if (file.write(header, 16) != 16) return false;
    if (file.write(xmlBytes) != xmlBytes.size()) return false;

    qint64 padLen = static_cast<qint64>(attachmentOffset) - (16 + xmlBytes.size());
    if (padLen > 0) {
        QByteArray pad(static_cast<int>(padLen), '\0');
        if (file.write(pad) != pad.size()) return false;
    }

    if (file.write(payloadPtr, payloadSize) != payloadSize) return false;
    file.close();
    return true;
}

} // namespace blastro
