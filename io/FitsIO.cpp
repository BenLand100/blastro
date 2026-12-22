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

#include "io/FitsIO.h"
#include <fitsio.h>
#include <memory>
#include <stdexcept>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cerrno>
#include <fstream>
#include <iostream>
#include <limits>
#include <set>
#include <omp.h>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>
#if defined(__linux__) || defined(__APPLE__) || defined(__unix__)
#include <fcntl.h>
#include <unistd.h>
#endif

#ifndef BLASTRO_VERSION
#define BLASTRO_VERSION "0.6.1"
#endif

namespace blastro {

const double PI = 3.14159265358979323846;

// For large batch/scratch FITS writes on Linux, kick off asynchronous writeback
// immediately (non-blocking) and advise the kernel to drop clean pages from the
// page cache so multi-gigabyte intermediate batches stream steadily to storage
// instead of piling up into a vm.dirty_ratio stall.
static void adviseWriteBehindAndDropCache(const std::string& filepath, size_t byteSize) {
#if defined(__linux__)
    constexpr size_t kMinBytes = 16 * 1024 * 1024; // 16 MiB
    if (byteSize < kMinBytes) return;
    int fd = ::open(filepath.c_str(), O_RDONLY);
    if (fd >= 0) {
        (void)::sync_file_range(fd, 0, 0, SYNC_FILE_RANGE_WRITE);
        (void)::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
        ::close(fd);
    }
#else
    (void)filepath;
    (void)byteSize;
#endif
}

static bool isStructuralFitsKey(const std::string& name) {
    return name == "SIMPLE" || name == "BITPIX" || name == "NAXIS" ||
           name == "NAXIS1" || name == "NAXIS2" || name == "NAXIS3" ||
           name == "EXTEND" || name == "BSCALE" || name == "BZERO" ||
           name == "XTENSION" || name == "PCOUNT" || name == "GCOUNT" ||
           name == "TFIELDS" || name == "ZIMAGE" || name == "ZBITPIX" ||
           name == "ZNAXIS" || name == "ZNAXIS1" || name == "ZNAXIS2" ||
           name == "ZNAXIS3" || name == "ZCMPTYPE" || name == "ZTILE1" ||
           name == "ZTILE2" || name == "ZTILE3" || name == "ZQUANTIZ" ||
           name == "ZDITHER0" || name == "END" || name == "DATASUM" ||
           name == "CHECKSUM";
}

// Reads all header cards from the current HDU into `metadata` (appending/updating).
static void readHeaderCardsFromCurrentHdu(fitsfile* fptr, ImageMetadata& metadata) {
    int nkeys = 0;
    int status = 0;
    fits_get_hdrspace(fptr, &nkeys, nullptr, &status);
    for (int i = 1; i <= nkeys; ++i) {
        char keyname[FLEN_KEYWORD] = {0};
        char value[FLEN_VALUE] = {0};
        char comment[FLEN_COMMENT] = {0};
        fits_read_keyn(fptr, i, keyname, value, comment, &status);
        if (status != 0) {
            status = 0;
            continue;
        }
        std::string name = keyname;
        if (name.empty() || name == "CONTINUE") {
            continue;
        }
        if (name == "HISTORY") {
            char card[FLEN_CARD] = {0};
            int cardStatus = 0;
            fits_read_record(fptr, i, card, &cardStatus);
            if (cardStatus == 0) {
                std::string line(card);
                if (line.size() > 8) {
                    line = line.substr(8);
                    while (!line.empty() && line.back() == ' ') line.pop_back();
                    if (!line.empty() && line.rfind("BLastro:", 0) != 0) {
                        metadata.fitsHistory.push_back(line);
                    }
                }
            }
            continue;
        }
        if (name == "COMMENT") {
            char card[FLEN_CARD] = {0};
            int cardStatus = 0;
            fits_read_record(fptr, i, card, &cardStatus);
            if (cardStatus == 0) {
                std::string line(card);
                if (line.size() > 8) {
                    line = line.substr(8);
                    while (!line.empty() && line.back() == ' ') line.pop_back();
                    if (!line.empty()) {
                        FitsCard c;
                        c.key = "COMMENT";
                        c.value = line;
                        c.type = FitsCard::Type::Comment;
                        metadata.fitsCards.push_back(std::move(c));
                    }
                }
            }
            continue;
        }
        if (isStructuralFitsKey(name)) {
            continue;
        }

        std::string rawVal = value;
        std::string valStr = rawVal;
        FitsCard::Type cardType = FitsCard::Type::String;

        if (rawVal.size() >= 2 && rawVal.front() == '\'' && rawVal.back() == '\'') {
            // Check for FITS LONGSTRN continuation via cfitsio
            char* longVal = nullptr;
            int lsStatus = 0;
            if (fits_read_key_longstr(fptr, keyname, &longVal, nullptr, &lsStatus) == 0 && longVal) {
                valStr = longVal;
                fits_free_memory(longVal, &lsStatus);
            } else {
                valStr = rawVal.substr(1, rawVal.size() - 2);
            }
            while (!valStr.empty() && valStr.back() == ' ') {
                valStr.pop_back();
            }
            cardType = FitsCard::Type::String;
        } else if (rawVal == "T" || rawVal == "F") {
            cardType = FitsCard::Type::Bool;
        } else if (!rawVal.empty()) {
            bool hasFloatChars = (rawVal.find('.') != std::string::npos ||
                                  rawVal.find('e') != std::string::npos ||
                                  rawVal.find('E') != std::string::npos);
            try {
                size_t idx = 0;
                if (!hasFloatChars) {
                    (void)std::stoll(rawVal, &idx);
                    if (idx == rawVal.size()) {
                        cardType = FitsCard::Type::Int;
                    }
                } else {
                    (void)std::stod(rawVal, &idx);
                    if (idx == rawVal.size()) {
                        cardType = FitsCard::Type::Float;
                    }
                }
            } catch (...) {
                cardType = FitsCard::Type::String;
            }
        }

        std::string commentStr = comment;
        while (!commentStr.empty() && commentStr.back() == ' ') {
            commentStr.pop_back();
        }

        metadata.fitsKeywords[name] = valStr;
        FitsCard card;
        card.key = name;
        card.value = valStr;
        card.comment = commentStr;
        card.type = cardType;
        metadata.fitsCards.push_back(std::move(card));
    }
}

static void populateMetadata(fitsfile* fptr, ImageMetadata& metadata) {
    int origHdu = 1;
    fits_get_hdu_num(fptr, &origHdu);

    // If reading from an extension HDU (e.g. MEF or tile-compressed .fits.fz),
    // inherit primary HDU keywords first, then overlay the image HDU's keywords.
    if (origHdu != 1) {
        int hduType = 0;
        int status = 0;
        if (fits_movabs_hdu(fptr, 1, &hduType, &status) == 0) {
            readHeaderCardsFromCurrentHdu(fptr, metadata);
        }
        status = 0;
        fits_movabs_hdu(fptr, origHdu, &hduType, &status);
    }
    readHeaderCardsFromCurrentHdu(fptr, metadata);

    auto getDouble = [&](const std::string& key, double& outVal) {
        auto it = metadata.fitsKeywords.find(key);
        if (it != metadata.fitsKeywords.end()) {
            try {
                outVal = std::stod(it->second);
                return true;
            } catch (...) {}
        }
        return false;
    };

    if (!getDouble("EXPTIME", metadata.exposureTime)) {
        getDouble("EXPOSURE", metadata.exposureTime);
    }
    getDouble("GAIN", metadata.gain);

    auto itF = metadata.fitsKeywords.find("FILTER");
    if (itF != metadata.fitsKeywords.end()) {
        metadata.filter = itF->second;
    } else {
        itF = metadata.fitsKeywords.find("FILTNAM");
        if (itF != metadata.fitsKeywords.end()) {
            metadata.filter = itF->second;
        }
    }

    double crval1 = 0.0, crval2 = 0.0;
    if (getDouble("CRVAL1", crval1) && getDouble("CRVAL2", crval2)) {
        metadata.wcsSolved = true;
        metadata.wcsRaCenter = crval1;
        metadata.wcsDecCenter = crval2;

        double cd11 = 0.0, cd12 = 0.0, cd21 = 0.0, cd22 = 0.0;
        bool hasCD = getDouble("CD1_1", cd11) && getDouble("CD1_2", cd12) &&
                     getDouble("CD2_1", cd21) && getDouble("CD2_2", cd22);
        if (hasCD) {
            metadata.wcsPixelScale = std::sqrt(cd11 * cd11 + cd21 * cd21) * 3600.0;
            metadata.wcsRotation = std::atan2(cd12, cd11) * 180.0 / PI;
        } else {
            double cdelt1 = 0.0;
            if (getDouble("CDELT1", cdelt1)) {
                metadata.wcsPixelScale = std::abs(cdelt1) * 3600.0;
            }
            getDouble("CROTA2", metadata.wcsRotation);
        }
    } else {
        metadata.wcsSolved = false;
    }

    // Read optional BLASTR0_HISTORY extension HDU containing lossless JSON operation history
    int hStatus = 0;
    fits_movnam_hdu(fptr, IMAGE_HDU, const_cast<char*>("BLASTRO_HISTORY"), 0, &hStatus);
    if (hStatus == 0) {
        int naxis = 0;
        long naxes[2] = {0, 0};
        fits_get_img_dim(fptr, &naxis, &hStatus);
        if (hStatus == 0 && naxis == 1) {
            fits_get_img_size(fptr, 1, naxes, &hStatus);
            if (hStatus == 0 && naxes[0] > 0 && naxes[0] < 16 * 1024 * 1024) {
                QByteArray jsonBytes(static_cast<int>(naxes[0]), '\0');
                int anynul = 0;
                fits_read_img(fptr, TBYTE, 1, naxes[0], nullptr, jsonBytes.data(), &anynul, &hStatus);
                if (hStatus == 0) {
                    QJsonParseError err;
                    QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
                    if (err.error == QJsonParseError::NoError && doc.isObject()) {
                        metadata.operationHistory = OperationHistory::fromJson(doc.object());
                    }
                }
            }
        }
        int dummyType = 0;
        int rStatus = 0;
        fits_movabs_hdu(fptr, origHdu, &dummyType, &rStatus);
    }
}

struct FitsFileGuard {
    fitsfile* fptr = nullptr;
    ~FitsFileGuard() { close(); }
    void close() {
        if (fptr) {
            int s = 0;
            fits_close_file(fptr, &s);
            fptr = nullptr;
        }
    }
};

static std::string cfitsioErrorString(int status) {
    char errMsg[FLEN_STATUS] = {0};
    fits_get_errstatus(status, errMsg);
    return std::string(errMsg);
}

static bool openFitsReadOnly(const std::string& filepath, FitsFileGuard& guard, int& status) {
    status = 0;
    if (fits_open_file(&guard.fptr, filepath.c_str(), READONLY, &status) == 0) {
        return true;
    }
    guard.fptr = nullptr;
    int diskStatus = 0;
    if (fits_open_diskfile(&guard.fptr, filepath.c_str(), READONLY, &diskStatus) == 0) {
        status = 0;
        return true;
    }
    guard.fptr = nullptr;
    return false;
}

static bool readFitsKeyInt(fitsfile* fptr, const char* key, int& outVal) {
    int status = 0;
    int val = 0;
    if (fits_read_key(fptr, TINT, key, &val, nullptr, &status) == 0) {
        outVal = val;
        return true;
    }
    return false;
}

static bool readFitsKeyDouble(fitsfile* fptr, const char* key, double& outVal) {
    int status = 0;
    double val = 0.0;
    if (fits_read_key(fptr, TDOUBLE, key, &val, nullptr, &status) == 0) {
        outVal = val;
        return true;
    }
    return false;
}

static bool readFitsKeyString(fitsfile* fptr, const char* key, std::string& outVal) {
    int status = 0;
    char buf[FLEN_VALUE] = {0};
    if (fits_read_key(fptr, TSTRING, key, buf, nullptr, &status) == 0) {
        std::string s(buf);
        while (!s.empty() && s.back() == ' ') s.pop_back();
        outVal = std::move(s);
        return true;
    }
    return false;
}

static void updateFitsKeyInt(fitsfile* fptr, const std::string& key, int val, const char* comment) {
    int status = 0;
    fits_update_key(fptr, TINT, key.c_str(), &val, comment, &status);
}

static void updateFitsKeyDouble(fitsfile* fptr, const std::string& key, double val, const char* comment) {
    int status = 0;
    fits_update_key(fptr, TDOUBLE, key.c_str(), &val, comment, &status);
}

static void updateFitsKeyString(fitsfile* fptr, const std::string& key, const std::string& val, const char* comment) {
    int status = 0;
    fits_update_key(fptr, TSTRING, key.c_str(), const_cast<char*>(val.c_str()), comment, &status);
}

static void writeTypedCard(fitsfile* fptr, const std::string& name, const std::string& val,
                           const std::string& comment, FitsCard::Type type, bool inferType) {
    int status = 0;
    const char* cKey = name.c_str();
    const char* cCom = comment.empty() ? nullptr : comment.c_str();

    if (type == FitsCard::Type::Comment) {
        fits_write_comment(fptr, val.c_str(), &status);
        return;
    }

    if (inferType) {
        if (val == "T" || val == "F" || val == "true" || val == "false") {
            type = FitsCard::Type::Bool;
        } else {
            bool hasFloatChars = (val.find('.') != std::string::npos ||
                                  val.find('e') != std::string::npos ||
                                  val.find('E') != std::string::npos);
            try {
                size_t idx = 0;
                if (!hasFloatChars) {
                    (void)std::stoll(val, &idx);
                    if (idx == val.size()) type = FitsCard::Type::Int;
                } else {
                    (void)std::stod(val, &idx);
                    if (idx == val.size()) type = FitsCard::Type::Float;
                }
            } catch (...) {
                type = FitsCard::Type::String;
            }
        }
    }

    if (type == FitsCard::Type::Bool) {
        int bVal = (val == "T" || val == "true" || val == "1") ? 1 : 0;
        fits_update_key(fptr, TLOGICAL, cKey, &bVal, cCom, &status);
    } else if (type == FitsCard::Type::Int) {
        try {
            long long lVal = std::stoll(val);
            fits_update_key(fptr, TLONGLONG, cKey, &lVal, cCom, &status);
        } catch (...) {
            fits_update_key_longstr(fptr, cKey, val.c_str(), cCom, &status);
        }
    } else if (type == FitsCard::Type::Float) {
        try {
            double dVal = std::stod(val);
            fits_update_key(fptr, TDOUBLE, cKey, &dVal, cCom, &status);
        } catch (...) {
            fits_update_key_longstr(fptr, cKey, val.c_str(), cCom, &status);
        }
    } else {
        if (val.size() > 68) {
            fits_write_key_longwarn(fptr, &status);
            status = 0;
            fits_update_key_longstr(fptr, cKey, val.c_str(), cCom, &status);
        } else {
            fits_update_key(fptr, TSTRING, cKey, const_cast<char*>(val.c_str()), cCom, &status);
        }
    }
}

static void writeWrappedHistory(fitsfile* fptr, const std::string& line, bool isBlastroLine) {
    if (line.empty()) return;
    constexpr size_t kMaxLen = 70; // 80-char FITS card minus "HISTORY " (8 chars) with margin
    if (line.size() <= kMaxLen) {
        int status = 0;
        fits_write_history(fptr, line.c_str(), &status);
        return;
    }

    const std::string contPrefix = isBlastroLine ? "BLastro:   " : "  ";
    size_t pos = 0;
    bool first = true;
    while (pos < line.size()) {
        std::string prefix = first ? "" : contPrefix;
        size_t avail = (kMaxLen > prefix.size()) ? (kMaxLen - prefix.size()) : 20;
        size_t take = std::min(avail, line.size() - pos);
        if (pos + take < line.size()) {
            // Try to break at a space for readability
            size_t sp = line.rfind(' ', pos + take);
            if (sp != std::string::npos && sp > pos + avail / 2) {
                take = sp - pos;
            }
        }
        std::string chunk = prefix + line.substr(pos, take);
        int status = 0;
        fits_write_history(fptr, chunk.c_str(), &status);
        pos += take;
        while (pos < line.size() && line[pos] == ' ') ++pos;
        first = false;
    }
}

static void writeMetadata(fitsfile* fptr, const ImageMetadata& metadata) {

    auto hasValidDouble = [&](const std::string& key) -> bool {
        auto it = metadata.fitsKeywords.find(key);
        if (it == metadata.fitsKeywords.end()) return false;
        try {
            size_t idx = 0;
            double v = std::stod(it->second, &idx);
            return idx == it->second.size() && std::isfinite(v);
        } catch (...) {
            return false;
        }
    };

    // Preserve exact WCS CD matrix whenever present so sky parity/handedness and SIP
    // distortion keywords stay consistent instead of being overwritten by a synthetic rotation.
    const bool hasExactCD = hasValidDouble("CD1_1") && hasValidDouble("CD1_2") &&
                            hasValidDouble("CD2_1") && hasValidDouble("CD2_2");

    auto shouldSkipKey = [&](const std::string& name) -> bool {
        if (isStructuralFitsKey(name)) return true;
        if (name == "SWCREATE" || name == "DATE" || name == "DRIZZLED") return true;
        if (name == "EXPTIME" || name == "GAIN" || name == "FILTER" || name == "FILTNAM") return true;
        if (name == "WCS_SLVD") return true;
        if (metadata.wcsSolved && (name == "CRVAL1" || name == "CRVAL2")) return true;
        if (!hasExactCD && (name == "CD1_1" || name == "CD1_2" || name == "CD2_1" || name == "CD2_2")) {
            return true;
        }
        return false;
    };

    std::set<std::string> writtenKeys;

    // 1. Write ordered, typed cards (preserving original comments, types, and COMMENT cards)
    for (const auto& card : metadata.fitsCards) {
        if (card.type == FitsCard::Type::Comment) {
            writeTypedCard(fptr, "COMMENT", card.value, "", FitsCard::Type::Comment, false);
            continue;
        }
        if (shouldSkipKey(card.key)) continue;

        // Respect deletions from fitsKeywords (e.g. Debayer / CFA Drizzle erasing BAYERPAT)
        auto kwIt = metadata.fitsKeywords.find(card.key);
        if (kwIt == metadata.fitsKeywords.end()) continue;
        const std::string& val = kwIt->second;
        bool mutated = (val != card.value);
        writeTypedCard(fptr, card.key, val, card.comment, card.type, mutated);
        writtenKeys.insert(card.key);
    }

    // 2. Write any additional keywords added directly to fitsKeywords
    for (const auto& pair : metadata.fitsKeywords) {
        const std::string& name = pair.first;
        if (writtenKeys.count(name) || shouldSkipKey(name)) continue;
        writeTypedCard(fptr, name, pair.second, "", FitsCard::Type::String, /*inferType=*/true);
        writtenKeys.insert(name);
    }

    // 3. Canonical exposure / gain / filter keywords
    int status = 0;
    if (metadata.exposureTime > 0.0) {
        double v = metadata.exposureTime;
        fits_update_key(fptr, TDOUBLE, "EXPTIME", &v, "Exposure time in seconds", &status);
        status = 0;
    }
    if (metadata.gain > 0.0) {
        double v = metadata.gain;
        fits_update_key(fptr, TDOUBLE, "GAIN", &v, "Detector gain", &status);
        status = 0;
    }
    if (metadata.filter != "None" && !metadata.filter.empty()) {
        fits_update_key(fptr, TSTRING, "FILTER", const_cast<char*>(metadata.filter.c_str()),
                        "Filter used", &status);
        status = 0;
    }

    // 4. WCS summary (preserve exact CD matrix if already written above; synthesize only as fallback)
    if (metadata.wcsSolved) {
        int solved = 1;
        double ra = metadata.wcsRaCenter;
        double dec = metadata.wcsDecCenter;
        fits_update_key(fptr, TINT, "WCS_SLVD", &solved, "WCS solved by BLastro", &status);
        status = 0;
        fits_update_key(fptr, TDOUBLE, "CRVAL1", &ra, "RA at reference pixel", &status);
        status = 0;
        fits_update_key(fptr, TDOUBLE, "CRVAL2", &dec, "DEC at reference pixel", &status);
        status = 0;

        if (!hasExactCD) {
            double scaleDeg = metadata.wcsPixelScale / 3600.0;
            double rotRad = metadata.wcsRotation * PI / 180.0;
            double cd11 = scaleDeg * std::cos(rotRad);
            double cd12 = scaleDeg * std::sin(rotRad);
            double cd21 = -scaleDeg * std::sin(rotRad);
            double cd22 = scaleDeg * std::cos(rotRad);

            fits_update_key(fptr, TDOUBLE, "CD1_1", &cd11, "WCS CD matrix 1_1", &status); status = 0;
            fits_update_key(fptr, TDOUBLE, "CD1_2", &cd12, "WCS CD matrix 1_2", &status); status = 0;
            fits_update_key(fptr, TDOUBLE, "CD2_1", &cd21, "WCS CD matrix 2_1", &status); status = 0;
            fits_update_key(fptr, TDOUBLE, "CD2_2", &cd22, "WCS CD matrix 2_2", &status); status = 0;
        }
    }

    // 5. Provenance cards
    std::string swcreate = std::string("BLastro ") + BLASTRO_VERSION;
    std::string dateUtc = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    fits_update_key(fptr, TSTRING, "SWCREATE", const_cast<char*>(swcreate.c_str()),
                    "Software that created this FITS file", &status);
    status = 0;
    fits_update_key(fptr, TSTRING, "DATE", const_cast<char*>(dateUtc.c_str()),
                    "UTC date this FITS file was written", &status);
    status = 0;

    // 6. Preserve upstream FITS HISTORY cards
    for (const auto& hLine : metadata.fitsHistory) {
        if (!hLine.empty()) {
            writeWrappedHistory(fptr, hLine, /*isBlastroLine=*/false);
        }
    }
    // 7. Emit concise human-readable HISTORY cards for BLastro operations
    for (const auto& rec : metadata.operationHistory.appliedEntries()) {
        writeWrappedHistory(fptr, rec.fitsHistoryLine(), /*isBlastroLine=*/true);
    }
}

// Advances to the first HDU containing a >=2D image (supports MEF and tile-compressed .fits.fz).
static bool moveToFirstImageHdu(fitsfile* fptr, int& outNaxis, long outNaxes[3], int& outBitpix) {
    int numHdus = 0;
    int status = 0;
    if (fits_get_num_hdus(fptr, &numHdus, &status) != 0 || numHdus < 1) {
        return false;
    }
    for (int hdu = 1; hdu <= numHdus; ++hdu) {
        int hduType = 0;
        status = 0;
        if (fits_movabs_hdu(fptr, hdu, &hduType, &status) != 0) continue;
        if (hduType != IMAGE_HDU) continue;
        int naxis = 0;
        if (fits_get_img_dim(fptr, &naxis, &status) != 0 || naxis < 2) continue;
        long naxes[3] = {0, 0, 1};
        if (fits_get_img_size(fptr, std::min(naxis, 3), naxes, &status) != 0) continue;
        if (naxes[0] <= 0 || naxes[1] <= 0) continue;
        int bitpix = 0;
        if (fits_get_img_equivtype(fptr, &bitpix, &status) != 0) {
            status = 0;
            fits_get_img_type(fptr, &bitpix, &status);
        }
        outNaxis = naxis;
        outNaxes[0] = naxes[0];
        outNaxes[1] = naxes[1];
        outNaxes[2] = (naxis >= 3) ? naxes[2] : 1;
        outBitpix = bitpix;
        return true;
    }
    return false;
}

static void writeHistoryExtension(fitsfile* fptr, const ImageMetadata& metadata) {
    if (!fptr || metadata.operationHistory.appliedEntries().empty()) {
        return;
    }
    QByteArray jsonBytes = QJsonDocument(metadata.operationHistory.toJson(/*appliedOnly=*/true))
                               .toJson(QJsonDocument::Compact);
    if (jsonBytes.isEmpty()) return;

    int status = 0;
    long naxis = static_cast<long>(jsonBytes.size());
    fits_create_img(fptr, BYTE_IMG, 1, &naxis, &status);
    fits_write_key(fptr, TSTRING, "EXTNAME", const_cast<char*>("BLASTRO_HISTORY"),
                   "BLastro operation history JSON", &status);
    int histVer = 1;
    fits_write_key(fptr, TINT, "BLHISTV", &histVer, "BLastro history schema version", &status);
    fits_write_key(fptr, TSTRING, "ENCODING", const_cast<char*>("UTF-8/JSON"),
                   "Payload encoding", &status);
    fits_write_img(fptr, TBYTE, 1, naxis, const_cast<char*>(jsonBytes.constData()), &status);
}

static float determineScaleFactor(int bitpix) {
    float scaleFactor = 1.0f;
    if (bitpix == BYTE_IMG || bitpix == SBYTE_IMG) {
        scaleFactor = 255.0f;
    } else if (bitpix == SHORT_IMG || bitpix == USHORT_IMG) {
        scaleFactor = 65535.0f;
    } else if (bitpix == LONG_IMG || bitpix == ULONG_IMG) {
        scaleFactor = 4294967295.0f;
    } else if (bitpix == LONGLONG_IMG || bitpix == ULONGLONG_IMG) {
        scaleFactor = static_cast<float>(std::numeric_limits<uint64_t>::max());
    }
    // bitpix < 0 means floating-point FITS (FLOAT_IMG / DOUBLE_IMG).
    // Values are stored as true floats — no integer-range normalisation needed.
    return scaleFactor;
}

bool FitsIO::supportsExtension(const std::string& ext) const {
    std::string lowerExt = ext;
    std::transform(lowerExt.begin(), lowerExt.end(), lowerExt.begin(), ::tolower);
    return (lowerExt == "fits" || lowerExt == "fit" || lowerExt == "fts" || lowerExt == "fz" ||
            lowerExt == ".fits" || lowerExt == ".fit" || lowerExt == ".fts" || lowerExt == ".fz");
}

ImageVariant FitsIO::readImage(const std::string& filepath) {
    fitsfile* fptr = nullptr;
    int status = 0;
    if (fits_open_file(&fptr, filepath.c_str(), READONLY, &status) != 0) {
        char errMsg[FLEN_STATUS] = {0};
        fits_get_errstatus(status, errMsg);
        throw std::runtime_error(std::string("CFITSIO Error opening ") + filepath + ": " + errMsg);
    }

    struct FitsGuard {
        fitsfile* f = nullptr;
        ~FitsGuard() {
            if (f) {
                int s = 0;
                fits_close_file(f, &s);
            }
        }
    } guard{fptr};

    int axes = 0;
    long naxes[3] = {0, 0, 1};
    int bitpix = 0;
    if (!moveToFirstImageHdu(fptr, axes, naxes, bitpix)) {
        throw std::runtime_error("FITS file must have at least 2 dimensions");
    }

    const long width = naxes[0];
    const long height = naxes[1];
    const long planeSize = width * height;
    const float invScale = 1.0f / determineScaleFactor(bitpix);

    if (axes == 2) {
        auto grayImg = std::make_shared<GrayscaleImage>(width, height);
        populateMetadata(fptr, grayImg->metadata());
        float* dst = grayImg->buffer()->data();
        int anynul = 0;
        status = 0;
        if (fits_read_img(fptr, TFLOAT, 1, planeSize, nullptr, dst, &anynul, &status) != 0) {
            char errMsg[FLEN_STATUS] = {0};
            fits_get_errstatus(status, errMsg);
            throw std::runtime_error(std::string("CFITSIO Error reading 2D image: ") + errMsg);
        }
        if (invScale != 1.0f) {
            #pragma omp parallel for schedule(static)
            for (long idx = 0; idx < planeSize; ++idx) {
                dst[idx] *= invScale;
            }
        }
        return grayImg;
    } else if (axes == 3) {
        const long depth = naxes[2];
        int drizzled = 0;
        int dStatus = 0;
        if (fits_read_key(fptr, TINT, "DRIZZLED", &drizzled, nullptr, &dStatus) != 0) {
            drizzled = 0;
        }

        auto readPlane = [&](long plane1Based, float* outBuf) {
            long fpixel[3] = {1, 1, plane1Based};
            int anynul = 0;
            int rStatus = 0;
            if (fits_read_pix(fptr, TFLOAT, fpixel, planeSize, nullptr, outBuf, &anynul, &rStatus) != 0) {
                char errMsg[FLEN_STATUS] = {0};
                fits_get_errstatus(rStatus, errMsg);
                throw std::runtime_error(std::string("CFITSIO Error reading 3D plane: ") + errMsg);
            }
        };

        if (drizzled) {
            const float nanVal = std::numeric_limits<float>::quiet_NaN();
            if (depth == 2) {
                auto grayImg = std::make_shared<GrayscaleImage>(width, height);
                populateMetadata(fptr, grayImg->metadata());
                float* dst = grayImg->buffer()->data();
                std::vector<float> weightPlane(planeSize);
                readPlane(1, dst);
                readPlane(2, weightPlane.data());
                #pragma omp parallel for schedule(static)
                for (long idx = 0; idx < planeSize; ++idx) {
                    float w = weightPlane[idx];
                    float v = dst[idx];
                    dst[idx] = (w > 0.0f && !std::isnan(v)) ? ((v / w) * invScale) : nanVal;
                }
                return grayImg;
            } else if (depth == 6) {
                auto rgbImg = std::make_shared<RGBImage>(width, height);
                populateMetadata(fptr, rgbImg->metadata());
                float* dstR = rgbImg->r()->buffer()->data();
                float* dstG = rgbImg->g()->buffer()->data();
                float* dstB = rgbImg->b()->buffer()->data();
                std::vector<float> rWeight(planeSize), gWeight(planeSize), bWeight(planeSize);
                readPlane(1, dstR);
                readPlane(2, rWeight.data());
                readPlane(3, dstG);
                readPlane(4, gWeight.data());
                readPlane(5, dstB);
                readPlane(6, bWeight.data());

                #pragma omp parallel for schedule(static)
                for (long idx = 0; idx < planeSize; ++idx) {
                    float wr = rWeight[idx];
                    float wg = gWeight[idx];
                    float wb = bWeight[idx];
                    dstR[idx] = (wr > 0.0f && !std::isnan(dstR[idx])) ? ((dstR[idx] / wr) * invScale) : nanVal;
                    dstG[idx] = (wg > 0.0f && !std::isnan(dstG[idx])) ? ((dstG[idx] / wg) * invScale) : nanVal;
                    dstB[idx] = (wb > 0.0f && !std::isnan(dstB[idx])) ? ((dstB[idx] / wb) * invScale) : nanVal;
                }
                return rgbImg;
            } else {
                throw std::runtime_error("Drizzled FITS cube must have depth of 2 or 6");
            }
        } else if (depth == 3) {
            auto rgbImg = std::make_shared<RGBImage>(width, height);
            populateMetadata(fptr, rgbImg->metadata());
            float* dstR = rgbImg->r()->buffer()->data();
            float* dstG = rgbImg->g()->buffer()->data();
            float* dstB = rgbImg->b()->buffer()->data();
            readPlane(1, dstR);
            readPlane(2, dstG);
            readPlane(3, dstB);
            if (invScale != 1.0f) {
                #pragma omp parallel for schedule(static)
                for (long idx = 0; idx < planeSize; ++idx) {
                    dstR[idx] *= invScale;
                    dstG[idx] *= invScale;
                    dstB[idx] *= invScale;
                }
            }
            return rgbImg;
        } else {
            throw std::runtime_error("3D FITS cube with depth != 3 must be loaded as a Batch");
        }
    } else {
        throw std::runtime_error("Unsupported FITS dimensions");
    }
}

ImageBatchPtr FitsIO::readBatch(const std::vector<std::string>& filepaths) {
    if (filepaths.empty()) {
        throw std::invalid_argument("Filepath list is empty");
    }

    // Check if the first file is a FITS cube (3D where depth > 3 or just any 3D)
    // If it's a single file and it's a 3D cube, we can make a batch out of its planes.
    if (filepaths.size() == 1) {
        const std::string& filepath = filepaths[0];
        FitsFileGuard guard;
        int status = 0;
        int axes = 0;
        long naxes[3] = {0, 0, 1};
        int bitpix = 0;
        if (openFitsReadOnly(filepath, guard, status) &&
            moveToFirstImageHdu(guard.fptr, axes, naxes, bitpix) &&
            axes == 3) {
            long width = naxes[0];
            long height = naxes[1];
            long depth = naxes[2];

            // Precompute plane names
            std::vector<std::string> names(depth);
            std::string baseName = QFileInfo(QString::fromStdString(filepath)).fileName().toStdString();
            for (int i = 0; i < depth; ++i) {
                names[i] = baseName + " (Plane " + std::to_string(i + 1) + ")";
            }

            std::vector<std::string> framePaths(depth, filepath);
            auto loader = [filepath, width, height](int index) -> ImageVariant {
                FitsFileGuard innerGuard;
                int innerStatus = 0;
                if (!openFitsReadOnly(filepath, innerGuard, innerStatus)) {
                    throw std::runtime_error("CFITSIO Error in batch loader opening " + filepath + ": " +
                                             cfitsioErrorString(innerStatus));
                }
                int innerAxes = 0;
                long innerNaxes[3] = {0, 0, 1};
                int innerBitpix = 0;
                if (!moveToFirstImageHdu(innerGuard.fptr, innerAxes, innerNaxes, innerBitpix) || innerAxes != 3) {
                    throw std::runtime_error("CFITSIO Error in batch loader: expected 3D image in " + filepath);
                }

                auto grayImg = std::make_shared<GrayscaleImage>(width, height);
                float* dst = grayImg->buffer()->data();
                long fp[3] = { 1, 1, index + 1 };
                long lp[3] = { width, height, index + 1 };
                long inc[3] = { 1, 1, 1 };
                int anynul = 0;
                if (fits_read_subset(innerGuard.fptr, TFLOAT, fp, lp, inc, nullptr, dst, &anynul, &innerStatus) != 0) {
                    throw std::runtime_error("CFITSIO Error in batch loader reading plane: " +
                                             cfitsioErrorString(innerStatus));
                }

                float scale = determineScaleFactor(innerBitpix);
                if (scale != 1.0f) {
                    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
                    const float invScale = 1.0f / scale;
                    #pragma omp parallel for schedule(static)
                    for (size_t p = 0; p < pixelCount; ++p) {
                        dst[p] *= invScale;
                    }
                }
                return grayImg;
            };
            auto batch = std::make_shared<ImageBatch>(depth, loader, names, framePaths);

            // Read registration and WCS metadata from primary HDU header if present
            ImageMetadata mainMeta;
            populateMetadata(guard.fptr, mainMeta);

            for (int i = 0; i < depth; ++i) {
                std::string idxStr = std::to_string(i + 1);
                FrameMetadata meta = batch->frameMetadata(i);
                meta.baseMetadata = mainMeta;

                int reg = 0;
                if (readFitsKeyInt(guard.fptr, ("R" + idxStr + "REG").c_str(), reg) && reg) {
                    meta.registered = true;
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "DX").c_str(), meta.dx);
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "DY").c_str(), meta.dy);
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "TH").c_str(), meta.theta);
                    readFitsKeyInt(guard.fptr, ("R" + idxStr + "ST").c_str(), meta.starCount);
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "FW").c_str(), meta.fwhm);
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "SN").c_str(), meta.snr);

                    int sel = 1;
                    readFitsKeyInt(guard.fptr, ("R" + idxStr + "SL").c_str(), sel);
                    batch->setFrameSelected(i, sel != 0);
                }

                // Read WCS and base metadata overrides
                int wcs = 0;
                if (readFitsKeyInt(guard.fptr, ("R" + idxStr + "WCS").c_str(), wcs) && wcs) {
                    meta.baseMetadata.wcsSolved = true;
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "WRA").c_str(), meta.baseMetadata.wcsRaCenter);
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "WDEC").c_str(), meta.baseMetadata.wcsDecCenter);
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "WSCL").c_str(), meta.baseMetadata.wcsPixelScale);
                    readFitsKeyDouble(guard.fptr, ("R" + idxStr + "WROT").c_str(), meta.baseMetadata.wcsRotation);
                }
                readFitsKeyDouble(guard.fptr, ("R" + idxStr + "EXP").c_str(), meta.baseMetadata.exposureTime);
                readFitsKeyDouble(guard.fptr, ("R" + idxStr + "GAIN").c_str(), meta.baseMetadata.gain);
                std::string filt;
                if (readFitsKeyString(guard.fptr, ("R" + idxStr + "FILT").c_str(), filt)) {
                    meta.baseMetadata.filter = filt;
                }

                batch->setFrameMetadata(i, meta);
            }
            return batch;
        }
    }

    // Otherwise, treat as a list of independent FITS files
    std::vector<std::string> names(filepaths.size());
    for (size_t i = 0; i < filepaths.size(); ++i) {
        names[i] = QFileInfo(QString::fromStdString(filepaths[i])).fileName().toStdString();
    }

    auto loader = [filepaths](int index) -> ImageVariant {
        FitsIO reader;
        return reader.readImage(filepaths[index]);
    };
    auto batch = std::make_shared<ImageBatch>(filepaths.size(), loader, names, filepaths);

    // Read registration and WCS metadata from each individual file header if present
    for (size_t i = 0; i < filepaths.size(); ++i) {
        FitsFileGuard guard;
        int status = 0;
        int axes = 0;
        long naxes[3] = {0, 0, 1};
        int bitpix = 0;
        if (openFitsReadOnly(filepaths[i], guard, status) &&
            moveToFirstImageHdu(guard.fptr, axes, naxes, bitpix)) {
            FrameMetadata meta = batch->frameMetadata(i);
            populateMetadata(guard.fptr, meta.baseMetadata);

            int reg = 0;
            if (!readFitsKeyInt(guard.fptr, "REG_REG", reg)) {
                readFitsKeyInt(guard.fptr, "REG", reg);
            }
            if (reg) {
                meta.registered = true;
                readFitsKeyDouble(guard.fptr, "REG_DX", meta.dx);
                readFitsKeyDouble(guard.fptr, "REG_DY", meta.dy);
                readFitsKeyDouble(guard.fptr, "REG_TH", meta.theta);
                readFitsKeyInt(guard.fptr, "REG_ST", meta.starCount);
                readFitsKeyDouble(guard.fptr, "REG_FW", meta.fwhm);
                readFitsKeyDouble(guard.fptr, "REG_SN", meta.snr);

                int sel = 1;
                readFitsKeyInt(guard.fptr, "REG_SEL", sel);
                batch->setFrameSelected(i, sel != 0);
            }
            batch->setFrameMetadata(i, meta);
        }
    }
    return batch;
}

bool FitsIO::writeImage(const std::string& filepath, const ImageVariant& image) {
    // Create new FITS file, overwrite if exists
    std::string writePath = "!" + filepath; // '!' tells cfitsio to overwrite existing file

    long width = 0;
    long height = 0;
    int planes = 0;

    if (std::holds_alternative<GrayscaleImagePtr>(image)) {
        auto img = std::get<GrayscaleImagePtr>(image);
        width = img->width();
        height = img->height();
        planes = 1;
    } else {
        auto img = std::get<RGBImagePtr>(image);
        width = img->width();
        height = img->height();
        planes = 3;
    }

    int numAxes = (planes == 1) ? 2 : 3;
    long naxes[3] = { width, height, planes };

    FitsFileGuard guard;
    int status = 0;
    if (fits_create_file(&guard.fptr, writePath.c_str(), &status) != 0 ||
        fits_create_img(guard.fptr, FLOAT_IMG, numAxes, naxes, &status) != 0) {
        std::cerr << "FITS write error: " << cfitsioErrorString(status) << std::endl;
        return false;
    }

    if (std::holds_alternative<GrayscaleImagePtr>(image)) {
        writeMetadata(guard.fptr, std::get<GrayscaleImagePtr>(image)->metadata());
    } else {
        writeMetadata(guard.fptr, std::get<RGBImagePtr>(image)->metadata());
    }

    const long planeSize = width * height;

    if (planes == 1) {
        auto img = std::get<GrayscaleImagePtr>(image);
        float* src = img->buffer()->data();
        if (fits_write_img(guard.fptr, TFLOAT, 1, planeSize, src, &status) != 0) {
            std::cerr << "FITS write error: " << cfitsioErrorString(status) << std::endl;
            return false;
        }
    } else {
        auto img = std::get<RGBImagePtr>(image);
        long fpixelR[3] = {1, 1, 1};
        long fpixelG[3] = {1, 1, 2};
        long fpixelB[3] = {1, 1, 3};
        if (fits_write_pix(guard.fptr, TFLOAT, fpixelR, planeSize, img->r()->buffer()->data(), &status) != 0 ||
            fits_write_pix(guard.fptr, TFLOAT, fpixelG, planeSize, img->g()->buffer()->data(), &status) != 0 ||
            fits_write_pix(guard.fptr, TFLOAT, fpixelB, planeSize, img->b()->buffer()->data(), &status) != 0) {
            std::cerr << "FITS write error: " << cfitsioErrorString(status) << std::endl;
            return false;
        }
    }

    // Append lossless BLASTRO_HISTORY extension HDU if operation history is present
    if (std::holds_alternative<GrayscaleImagePtr>(image)) {
        writeHistoryExtension(guard.fptr, std::get<GrayscaleImagePtr>(image)->metadata());
    } else {
        writeHistoryExtension(guard.fptr, std::get<RGBImagePtr>(image)->metadata());
    }
    guard.close();
    adviseWriteBehindAndDropCache(filepath, static_cast<size_t>(planeSize) * static_cast<size_t>(planes) * sizeof(float));
    return true;
}

bool FitsIO::writeBatch(const std::string& filepath, ImageBatchPtr batch) {
    std::string writePath = "!" + filepath;
    int count = batch->count();
    if (count <= 0) return false;

    // Get dimensions from the first frame
    ImageVariant firstImg = batch->getImage(0);
    long width = 0;
    long height = 0;
    if (std::holds_alternative<GrayscaleImagePtr>(firstImg)) {
        auto img = std::get<GrayscaleImagePtr>(firstImg);
        width = img->width();
        height = img->height();
    } else {
        auto img = std::get<RGBImagePtr>(firstImg);
        width = img->width();
        height = img->height();
    }

    long naxes[3] = { width, height, count };

    FitsFileGuard guard;
    int status = 0;
    if (fits_create_file(&guard.fptr, writePath.c_str(), &status) != 0 ||
        fits_create_img(guard.fptr, FLOAT_IMG, 3, naxes, &status) != 0) {
        std::cerr << "FITS write batch error: " << cfitsioErrorString(status) << std::endl;
        return false;
    }

    // Write primary batch metadata
    if (count > 0) {
        FrameMetadata meta0 = batch->frameMetadata(0);
        writeMetadata(guard.fptr, meta0.baseMetadata);
    }

    for (int i = 0; i < count; ++i) {
        FrameMetadata meta = batch->frameMetadata(i);
        bool selected = batch->isFrameSelected(i);
        std::string idxStr = std::to_string(i + 1);

        updateFitsKeyInt(guard.fptr, "R" + idxStr + "REG", static_cast<int>(meta.registered), "Is registered");
        updateFitsKeyDouble(guard.fptr, "R" + idxStr + "DX", meta.dx, "dx offset");
        updateFitsKeyDouble(guard.fptr, "R" + idxStr + "DY", meta.dy, "dy offset");
        updateFitsKeyDouble(guard.fptr, "R" + idxStr + "TH", meta.theta, "theta offset");
        updateFitsKeyInt(guard.fptr, "R" + idxStr + "ST", meta.starCount, "Star count");
        updateFitsKeyDouble(guard.fptr, "R" + idxStr + "FW", meta.fwhm, "Average FWHM");
        updateFitsKeyDouble(guard.fptr, "R" + idxStr + "SN", meta.snr, "SNR value");
        updateFitsKeyInt(guard.fptr, "R" + idxStr + "SL", static_cast<int>(selected), "Is frame selected");

        // Write frame specific metadata
        updateFitsKeyDouble(guard.fptr, "R" + idxStr + "EXP", meta.baseMetadata.exposureTime, "Exposure time");
        updateFitsKeyDouble(guard.fptr, "R" + idxStr + "GAIN", meta.baseMetadata.gain, "Gain");
        updateFitsKeyString(guard.fptr, "R" + idxStr + "FILT", meta.baseMetadata.filter, "Filter");
        if (meta.baseMetadata.wcsSolved) {
            updateFitsKeyInt(guard.fptr, "R" + idxStr + "WCS", 1, "WCS solved");
            updateFitsKeyDouble(guard.fptr, "R" + idxStr + "WRA", meta.baseMetadata.wcsRaCenter, "WCS RA");
            updateFitsKeyDouble(guard.fptr, "R" + idxStr + "WDEC", meta.baseMetadata.wcsDecCenter, "WCS DEC");
            updateFitsKeyDouble(guard.fptr, "R" + idxStr + "WSCL", meta.baseMetadata.wcsPixelScale, "WCS Pixel Scale");
            updateFitsKeyDouble(guard.fptr, "R" + idxStr + "WROT", meta.baseMetadata.wcsRotation, "WCS Rotation");
        }
    }

    const long planeSize = width * height;
    std::vector<float> grayScratch;

    for (int i = 0; i < count; ++i) {
        ImageVariant frameImg = batch->getImage(i);
        long fpixel[3] = {1, 1, i + 1};
        if (std::holds_alternative<GrayscaleImagePtr>(frameImg)) {
            auto img = std::get<GrayscaleImagePtr>(frameImg);
            if (fits_write_pix(guard.fptr, TFLOAT, fpixel, planeSize, img->buffer()->data(), &status) != 0) {
                std::cerr << "FITS write batch error: " << cfitsioErrorString(status) << std::endl;
                return false;
            }
        } else {
            auto img = std::get<RGBImagePtr>(frameImg);
            const float* r = img->r()->buffer()->data();
            const float* g = img->g()->buffer()->data();
            const float* b = img->b()->buffer()->data();
            grayScratch.resize(planeSize);
            #pragma omp parallel for schedule(static)
            for (long idx = 0; idx < planeSize; ++idx) {
                grayScratch[idx] = (r[idx] + g[idx] + b[idx]) * (1.0f / 3.0f);
            }
            if (fits_write_pix(guard.fptr, TFLOAT, fpixel, planeSize, grayScratch.data(), &status) != 0) {
                std::cerr << "FITS write batch error: " << cfitsioErrorString(status) << std::endl;
                return false;
            }
        }
    }

    if (count > 0) {
        writeHistoryExtension(guard.fptr, batch->frameMetadata(0).baseMetadata);
    }
    guard.close();
    adviseWriteBehindAndDropCache(filepath, static_cast<size_t>(planeSize) * static_cast<size_t>(count) * sizeof(float));
    return true;
}

bool FitsIO::writeDrizzleImage(const std::string& filepath, GrayscaleImagePtr data, GrayscaleImagePtr weight) {
    std::string writePath = "!" + filepath;

    if (!data || !weight) return false;

    long width = data->width();
    long height = data->height();

    if (weight->width() != width || weight->height() != height) {
        return false;
    }

    long naxes[3] = { width, height, 2 };

    FitsFileGuard guard;
    int status = 0;
    if (fits_create_file(&guard.fptr, writePath.c_str(), &status) != 0 ||
        fits_create_img(guard.fptr, FLOAT_IMG, 3, naxes, &status) != 0) {
        std::cerr << "FITS write drizzle error: " << cfitsioErrorString(status) << std::endl;
        return false;
    }

    writeMetadata(guard.fptr, data->metadata());
    updateFitsKeyInt(guard.fptr, "DRIZZLED", 1, "Image contains Drizzle Data and Weight planes");

    const long planeSize = width * height;
    long fp1[3] = {1, 1, 1};
    long fp2[3] = {1, 1, 2};
    if (fits_write_pix(guard.fptr, TFLOAT, fp1, planeSize, data->buffer()->data(), &status) != 0 ||
        fits_write_pix(guard.fptr, TFLOAT, fp2, planeSize, weight->buffer()->data(), &status) != 0) {
        std::cerr << "FITS write drizzle error: " << cfitsioErrorString(status) << std::endl;
        return false;
    }
    writeHistoryExtension(guard.fptr, data->metadata());
    guard.close();
    adviseWriteBehindAndDropCache(filepath, static_cast<size_t>(planeSize) * 2 * sizeof(float));
    return true;
}

bool FitsIO::writeDrizzleRGBImage(const std::string& filepath,
                                  GrayscaleImagePtr rData, GrayscaleImagePtr rWeight,
                                  GrayscaleImagePtr gData, GrayscaleImagePtr gWeight,
                                  GrayscaleImagePtr bData, GrayscaleImagePtr bWeight) {
    std::string writePath = "!" + filepath;

    if (!rData || !rWeight || !gData || !gWeight || !bData || !bWeight) return false;

    long width = rData->width();
    long height = rData->height();

    if (rWeight->width() != width || rWeight->height() != height ||
        gData->width() != width || gData->height() != height ||
        gWeight->width() != width || gWeight->height() != height ||
        bData->width() != width || bData->height() != height ||
        bWeight->width() != width || bWeight->height() != height) {
        return false;
    }

    long naxes[3] = { width, height, 6 };

    FitsFileGuard guard;
    int status = 0;
    if (fits_create_file(&guard.fptr, writePath.c_str(), &status) != 0 ||
        fits_create_img(guard.fptr, FLOAT_IMG, 3, naxes, &status) != 0) {
        std::cerr << "FITS write drizzle RGB error: " << cfitsioErrorString(status) << std::endl;
        return false;
    }

    writeMetadata(guard.fptr, rData->metadata());
    updateFitsKeyInt(guard.fptr, "DRIZZLED", 1, "Image contains Drizzle Data and Weight planes");

    const long planeSize = width * height;
    long fp1[3] = {1, 1, 1}, fp2[3] = {1, 1, 2}, fp3[3] = {1, 1, 3};
    long fp4[3] = {1, 1, 4}, fp5[3] = {1, 1, 5}, fp6[3] = {1, 1, 6};
    if (fits_write_pix(guard.fptr, TFLOAT, fp1, planeSize, rData->buffer()->data(), &status) != 0 ||
        fits_write_pix(guard.fptr, TFLOAT, fp2, planeSize, rWeight->buffer()->data(), &status) != 0 ||
        fits_write_pix(guard.fptr, TFLOAT, fp3, planeSize, gData->buffer()->data(), &status) != 0 ||
        fits_write_pix(guard.fptr, TFLOAT, fp4, planeSize, gWeight->buffer()->data(), &status) != 0 ||
        fits_write_pix(guard.fptr, TFLOAT, fp5, planeSize, bData->buffer()->data(), &status) != 0 ||
        fits_write_pix(guard.fptr, TFLOAT, fp6, planeSize, bWeight->buffer()->data(), &status) != 0) {
        std::cerr << "FITS write drizzle RGB error: " << cfitsioErrorString(status) << std::endl;
        return false;
    }
    writeHistoryExtension(guard.fptr, rData->metadata());
    guard.close();
    adviseWriteBehindAndDropCache(filepath, static_cast<size_t>(planeSize) * 6 * sizeof(float));
    return true;
}

void FitsIO::clearCache() {
    // No-op: readImagePatch no longer retains persistent file handles.
}

namespace {

bool readExactAt(int fd, void* dst, size_t nbytes, int64_t offset) {
#if defined(__linux__) || defined(__APPLE__) || defined(__unix__)
    auto* out = static_cast<unsigned char*>(dst);
    size_t remaining = nbytes;
    int64_t curOff = offset;
    while (remaining > 0) {
        ssize_t got = ::pread(fd, out, remaining, static_cast<off_t>(curOff));
        if (got < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (got == 0) {
            return false;
        }
        out += got;
        remaining -= static_cast<size_t>(got);
        curOff += got;
    }
    return true;
#else
    (void)fd; (void)dst; (void)nbytes; (void)offset;
    return false;
#endif
}

void decodeBigEndianFloatsInPlace(float* dst, size_t count) {
#if Q_BYTE_ORDER == Q_LITTLE_ENDIAN
    auto* bytes = reinterpret_cast<unsigned char*>(dst);
    for (size_t i = 0; i < count; ++i) {
        quint32 v = qFromBigEndian<quint32>(bytes + i * 4);
        std::memcpy(bytes + i * 4, &v, 4);
    }
#else
    (void)dst; (void)count;
#endif
}

void decodeBigEndianInt16ToFloat(const unsigned char* srcBytes, float* dst, size_t count,
                                 bool isUnsigned16, float invScale) {
    if (isUnsigned16) {
        for (size_t i = 0; i < count; ++i) {
            quint16 u = qFromBigEndian<quint16>(srcBytes + i * 2);
            int phys = static_cast<int>(static_cast<int16_t>(u)) + 32768;
            dst[i] = static_cast<float>(phys) * invScale;
        }
    } else {
        for (size_t i = 0; i < count; ++i) {
            quint16 u = qFromBigEndian<quint16>(srcBytes + i * 2);
            dst[i] = static_cast<float>(static_cast<int16_t>(u)) * invScale;
        }
    }
}

} // namespace

bool FitsIO::readMetadata(const std::string& filepath, ImageMetadata& metadata) {
    fitsfile* fptr = nullptr;
    int status = 0;
    if (fits_open_file(&fptr, filepath.c_str(), READONLY, &status) != 0) {
        return false;
    }
    struct FitsGuard {
        fitsfile* f = nullptr;
        ~FitsGuard() {
            if (f) {
                int s = 0;
                fits_close_file(f, &s);
            }
        }
    } guard{fptr};

    int axes = 0;
    long naxes[3] = {0, 0, 1};
    int bitpix = 0;
    if (!moveToFirstImageHdu(fptr, axes, naxes, bitpix)) {
        return false;
    }
    populateMetadata(fptr, metadata);
    return true;
}

bool FitsIO::probeRawLayout(const std::string& filepath, FitsRawLayout& outLayout) {
    outLayout = FitsRawLayout{};
    fitsfile* fptr = nullptr;
    int status = 0;
    if (fits_open_file(&fptr, filepath.c_str(), READONLY, &status) != 0) {
        return false;
    }
    struct FitsGuard {
        fitsfile* f = nullptr;
        ~FitsGuard() {
            if (f) {
                int s = 0;
                fits_close_file(f, &s);
            }
        }
    } guard{fptr};

    // Check primary HDU (HDU 1) for uncompressed direct-pread eligibility
    int hduType = 0;
    if (fits_get_hdu_type(fptr, &hduType, &status) != 0 || hduType != IMAGE_HDU) {
        return false;
    }

    int naxis = 0;
    if (fits_get_img_dim(fptr, &naxis, &status) != 0 || (naxis != 2 && naxis != 3)) {
        return false;
    }

    long naxes[3] = {0, 0, 1};
    if (fits_get_img_size(fptr, naxis, naxes, &status) != 0) {
        return false;
    }
    if (naxes[0] <= 0 || naxes[1] <= 0 || (naxis == 3 && naxes[2] <= 0)) {
        return false;
    }

    int bitpix = 0;
    if (fits_get_img_type(fptr, &bitpix, &status) != 0) {
        return false;
    }

    int drizzled = 0;
    int dStatus = 0;
    if (fits_read_key(fptr, TINT, "DRIZZLED", &drizzled, nullptr, &dStatus) != 0) {
        drizzled = 0;
    }

    outLayout.width = static_cast<int>(naxes[0]);
    outLayout.height = static_cast<int>(naxes[1]);
    outLayout.depth = (naxis == 3) ? static_cast<int>(naxes[2]) : 1;
    outLayout.bitpix = bitpix;
    outLayout.isDrizzled = (drizzled != 0);

    // Reject tile-compressed images (ZIMAGE = T)
    int zimage = 0;
    int zStatus = 0;
    if (fits_read_key(fptr, TLOGICAL, "ZIMAGE", &zimage, nullptr, &zStatus) == 0 && zimage != 0) {
        return true; // dimensions/drizzled populated, valid remains false
    }

    double bscale = 1.0;
    double bzero = 0.0;
    int bsStatus = 0;
    if (fits_read_key(fptr, TDOUBLE, "BSCALE", &bscale, nullptr, &bsStatus) != 0) {
        bscale = 1.0;
    }
    int bzStatus = 0;
    if (fits_read_key(fptr, TDOUBLE, "BZERO", &bzero, nullptr, &bzStatus) != 0) {
        bzero = 0.0;
    }

    bool supportedType = false;
    int bytesPerPixel = 0;
    if (bitpix == FLOAT_IMG && std::abs(bscale - 1.0) < 1e-12 && std::abs(bzero) < 1e-12) {
        supportedType = true;
        bytesPerPixel = 4;
        outLayout.invScale = 1.0f;
        outLayout.isUnsigned16 = false;
    } else if (bitpix == SHORT_IMG && std::abs(bscale - 1.0) < 1e-12 &&
               (std::abs(bzero) < 1e-12 || std::abs(bzero - 32768.0) < 1e-12)) {
        supportedType = true;
        bytesPerPixel = 2;
        outLayout.isUnsigned16 = (std::abs(bzero - 32768.0) < 1e-12);
        outLayout.invScale = 1.0f / 65535.0f;
    }

    if (!supportedType) {
        return true;
    }

    LONGLONG headstart = 0, datastart = 0, dataend = 0;
    if (fits_get_hduaddrll(fptr, &headstart, &datastart, &dataend, &status) != 0 || datastart <= 0) {
        return true;
    }

    const int64_t expectedBytes = static_cast<int64_t>(outLayout.width) *
                                  static_cast<int64_t>(outLayout.height) *
                                  static_cast<int64_t>(outLayout.depth) *
                                  static_cast<int64_t>(bytesPerPixel);
    const int64_t fileSize = QFileInfo(QString::fromStdString(filepath)).size();
    if (fileSize < static_cast<int64_t>(datastart) + expectedBytes) {
        return true;
    }

    outLayout.dataOffset = static_cast<int64_t>(datastart);
    outLayout.valid = true;
    return true;
}

bool FitsIO::readRawStripPlanes(const FitsRawLayout& layout,
                                const std::string& filepath,
                                int yStart, int stripH,
                                const std::vector<int>& planeIndices,
                                const std::vector<float*>& dstPlanes) {
    if (!layout.valid || planeIndices.size() != dstPlanes.size() || planeIndices.empty()) {
        return false;
    }
    if (yStart < 0 || stripH <= 0 || yStart + stripH > layout.height) {
        return false;
    }

    const int64_t width = layout.width;
    const int64_t planeElems = width * static_cast<int64_t>(layout.height);
    const size_t stripElems = static_cast<size_t>(stripH) * static_cast<size_t>(width);
    const int64_t bytesPerElem = (layout.bitpix == FLOAT_IMG) ? 4 : 2;
    const size_t stripBytes = stripElems * static_cast<size_t>(bytesPerElem);

    std::vector<unsigned char> raw16Buf;
    if (layout.bitpix == SHORT_IMG) {
        raw16Buf.resize(stripBytes);
    }

#if defined(__linux__) || defined(__APPLE__) || defined(__unix__)
    int fd = ::open(filepath.c_str(), O_RDONLY);
    if (fd < 0) {
        return false;
    }
    struct FdGuard {
        int f;
        ~FdGuard() { if (f >= 0) ::close(f); }
    } fdGuard{fd};

    for (size_t k = 0; k < planeIndices.size(); ++k) {
        const int plane = planeIndices[k];
        if (plane < 0 || plane >= layout.depth || !dstPlanes[k]) {
            return false;
        }
        const int64_t elemOff = static_cast<int64_t>(plane) * planeElems + static_cast<int64_t>(yStart) * width;
        const int64_t byteOff = layout.dataOffset + elemOff * bytesPerElem;
        if (layout.bitpix == FLOAT_IMG) {
            if (!readExactAt(fd, dstPlanes[k], stripBytes, byteOff)) {
                return false;
            }
            decodeBigEndianFloatsInPlace(dstPlanes[k], stripElems);
        } else {
            if (!readExactAt(fd, raw16Buf.data(), stripBytes, byteOff)) {
                return false;
            }
            decodeBigEndianInt16ToFloat(raw16Buf.data(), dstPlanes[k], stripElems,
                                        layout.isUnsigned16, layout.invScale);
        }
    }
    return true;
#else
    std::ifstream ifs(filepath, std::ios::binary);
    if (!ifs.is_open()) {
        return false;
    }
    for (size_t k = 0; k < planeIndices.size(); ++k) {
        const int plane = planeIndices[k];
        if (plane < 0 || plane >= layout.depth || !dstPlanes[k]) {
            return false;
        }
        const int64_t elemOff = static_cast<int64_t>(plane) * planeElems + static_cast<int64_t>(yStart) * width;
        const int64_t byteOff = layout.dataOffset + elemOff * bytesPerElem;
        ifs.seekg(static_cast<std::streamoff>(byteOff), std::ios::beg);
        if (!ifs) return false;
        if (layout.bitpix == FLOAT_IMG) {
            ifs.read(reinterpret_cast<char*>(dstPlanes[k]), static_cast<std::streamsize>(stripBytes));
            if (!ifs) return false;
            decodeBigEndianFloatsInPlace(dstPlanes[k], stripElems);
        } else {
            ifs.read(reinterpret_cast<char*>(raw16Buf.data()), static_cast<std::streamsize>(stripBytes));
            if (!ifs) return false;
            decodeBigEndianInt16ToFloat(raw16Buf.data(), dstPlanes[k], stripElems,
                                        layout.isUnsigned16, layout.invScale);
        }
    }
    return true;
#endif
}

bool FitsIO::readRawSampledRows(const FitsRawLayout& layout,
                                const std::string& filepath,
                                int maxRows,
                                std::vector<std::vector<float>>& outPlaneSamples) {
    if (!layout.valid || layout.height <= 0 || layout.width <= 0 || layout.depth <= 0 || maxRows <= 0) {
        return false;
    }

    const int numRows = std::min(layout.height, maxRows);
    std::vector<int> rowIndices(numRows);
    if (numRows == layout.height) {
        for (int r = 0; r < numRows; ++r) rowIndices[r] = r;
    } else {
        for (int r = 0; r < numRows; ++r) {
            // Evenly spaced rows spanning the full height
            rowIndices[r] = static_cast<int>((static_cast<int64_t>(r) * layout.height + layout.height / 2) / numRows);
            if (rowIndices[r] >= layout.height) rowIndices[r] = layout.height - 1;
        }
    }

    const int64_t width = layout.width;
    const int64_t planeElems = width * static_cast<int64_t>(layout.height);
    const size_t rowElems = static_cast<size_t>(width);
    const int64_t bytesPerElem = (layout.bitpix == FLOAT_IMG) ? 4 : 2;
    const size_t rowBytes = rowElems * static_cast<size_t>(bytesPerElem);

    outPlaneSamples.assign(layout.depth, std::vector<float>(static_cast<size_t>(numRows) * rowElems));
    std::vector<unsigned char> raw16Buf;
    if (layout.bitpix == SHORT_IMG) {
        raw16Buf.resize(rowBytes);
    }

#if defined(__linux__) || defined(__APPLE__) || defined(__unix__)
    int fd = ::open(filepath.c_str(), O_RDONLY);
    if (fd < 0) {
        return false;
    }
    struct FdGuard {
        int f;
        ~FdGuard() { if (f >= 0) ::close(f); }
    } fdGuard{fd};

    for (int p = 0; p < layout.depth; ++p) {
        float* planeDst = outPlaneSamples[p].data();
        const int64_t planeBase = layout.dataOffset + static_cast<int64_t>(p) * planeElems * bytesPerElem;
        for (int r = 0; r < numRows; ++r) {
            const int64_t byteOff = planeBase + static_cast<int64_t>(rowIndices[r]) * width * bytesPerElem;
            float* rowDst = planeDst + static_cast<size_t>(r) * rowElems;
            if (layout.bitpix == FLOAT_IMG) {
                if (!readExactAt(fd, rowDst, rowBytes, byteOff)) return false;
                decodeBigEndianFloatsInPlace(rowDst, rowElems);
            } else {
                if (!readExactAt(fd, raw16Buf.data(), rowBytes, byteOff)) return false;
                decodeBigEndianInt16ToFloat(raw16Buf.data(), rowDst, rowElems,
                                            layout.isUnsigned16, layout.invScale);
            }
        }
    }
    return true;
#else
    std::ifstream ifs(filepath, std::ios::binary);
    if (!ifs.is_open()) return false;
    for (int p = 0; p < layout.depth; ++p) {
        float* planeDst = outPlaneSamples[p].data();
        const int64_t planeBase = layout.dataOffset + static_cast<int64_t>(p) * planeElems * bytesPerElem;
        for (int r = 0; r < numRows; ++r) {
            const int64_t byteOff = planeBase + static_cast<int64_t>(rowIndices[r]) * width * bytesPerElem;
            float* rowDst = planeDst + static_cast<size_t>(r) * rowElems;
            ifs.seekg(static_cast<std::streamoff>(byteOff), std::ios::beg);
            if (!ifs) return false;
            if (layout.bitpix == FLOAT_IMG) {
                ifs.read(reinterpret_cast<char*>(rowDst), static_cast<std::streamsize>(rowBytes));
                if (!ifs) return false;
                decodeBigEndianFloatsInPlace(rowDst, rowElems);
            } else {
                ifs.read(reinterpret_cast<char*>(raw16Buf.data()), static_cast<std::streamsize>(rowBytes));
                if (!ifs) return false;
                decodeBigEndianInt16ToFloat(raw16Buf.data(), rowDst, rowElems,
                                            layout.isUnsigned16, layout.invScale);
            }
        }
    }
    return true;
#endif
}

ImageVariant FitsIO::readImagePatch(const std::string& filepath, int xStart, int yStart, int patchW, int patchH, int planeIndex) {
    fitsfile* fptr = nullptr;
    int status = 0;
    if (fits_open_file(&fptr, filepath.c_str(), READONLY, &status) != 0) {
        char errMsg[FLEN_STATUS] = {0};
        fits_get_errstatus(status, errMsg);
        throw std::runtime_error(std::string("CFITSIO Error opening ") + filepath + ": " + errMsg);
    }

    struct FitsGuard {
        fitsfile* f = nullptr;
        ~FitsGuard() {
            if (f) {
                int s = 0;
                fits_close_file(f, &s);
            }
        }
    } guard{fptr};

    int axes = 0;
    long naxes[3] = {0, 0, 1};
    int bitpix = 0;
    if (!moveToFirstImageHdu(fptr, axes, naxes, bitpix)) {
        throw std::runtime_error("FITS file must have at least 2 dimensions");
    }

    const float invScale = 1.0f / determineScaleFactor(bitpix);
    const size_t patchElems = static_cast<size_t>(patchW) * static_cast<size_t>(patchH);

    if (axes == 2) {
        auto grayImg = std::make_shared<GrayscaleImage>(patchW, patchH);
        float* dst = grayImg->buffer()->data();
        long fpixel[2] = { xStart + 1, yStart + 1 };
        long lpixel[2] = { xStart + patchW, yStart + patchH };
        long inc[2] = { 1, 1 };
        int anynul = 0;
        status = 0;
        if (fits_read_subset(fptr, TFLOAT, fpixel, lpixel, inc, nullptr, dst, &anynul, &status) != 0) {
            char errMsg[FLEN_STATUS] = {0};
            fits_get_errstatus(status, errMsg);
            throw std::runtime_error(std::string("CFITSIO Error reading 2D patch: ") + errMsg);
        }
        if (invScale != 1.0f) {
            for (size_t idx = 0; idx < patchElems; ++idx) {
                dst[idx] *= invScale;
            }
        }
        return grayImg;
    } else if (axes == 3) {
        const long depth = naxes[2];
        auto readPlanePatch = [&](long plane1Based, float* outBuf) {
            long fpixel[3] = { xStart + 1, yStart + 1, plane1Based };
            long lpixel[3] = { xStart + patchW, yStart + patchH, plane1Based };
            long inc[3] = { 1, 1, 1 };
            int anynul = 0;
            int rStatus = 0;
            if (fits_read_subset(fptr, TFLOAT, fpixel, lpixel, inc, nullptr, outBuf, &anynul, &rStatus) != 0) {
                char errMsg[FLEN_STATUS] = {0};
                fits_get_errstatus(rStatus, errMsg);
                throw std::runtime_error(std::string("CFITSIO Error reading 3D patch plane: ") + errMsg);
            }
            if (invScale != 1.0f) {
                for (size_t idx = 0; idx < patchElems; ++idx) {
                    outBuf[idx] *= invScale;
                }
            }
        };

        if (depth == 3) {
            auto rgbImg = std::make_shared<RGBImage>(patchW, patchH);
            readPlanePatch(1, rgbImg->r()->buffer()->data());
            readPlanePatch(2, rgbImg->g()->buffer()->data());
            readPlanePatch(3, rgbImg->b()->buffer()->data());
            return rgbImg;
        } else {
            if (planeIndex < 0 || planeIndex >= depth) {
                throw std::runtime_error("FITS cube plane index out of range");
            }
            auto grayImg = std::make_shared<GrayscaleImage>(patchW, patchH);
            readPlanePatch(planeIndex + 1, grayImg->buffer()->data());
            return grayImg;
        }
    } else {
        throw std::runtime_error("Unsupported FITS dimensions for patch read");
    }
}

bool FitsIO::writeImagePatch(const std::string& filepath, const ImageVariant& patch, int xStart, int yStart) {
    FitsFileGuard guard;
    int status = 0;
    if (fits_open_file(&guard.fptr, filepath.c_str(), READWRITE, &status) != 0) {
        std::cerr << "FITS write patch error: " << cfitsioErrorString(status) << std::endl;
        return false;
    }

    if (std::holds_alternative<GrayscaleImagePtr>(patch)) {
        auto img = std::get<GrayscaleImagePtr>(patch);
        long patchW = img->width();
        long patchH = img->height();
        long fp[2] = { xStart + 1, yStart + 1 };
        long lp[2] = { xStart + patchW, yStart + patchH };
        if (fits_write_subset(guard.fptr, TFLOAT, fp, lp, img->buffer()->data(), &status) != 0) {
            std::cerr << "FITS write patch error: " << cfitsioErrorString(status) << std::endl;
            return false;
        }
    } else {
        auto img = std::get<RGBImagePtr>(patch);
        long patchW = img->width();
        long patchH = img->height();
        long fpR[3] = { xStart + 1, yStart + 1, 1 }, lpR[3] = { xStart + patchW, yStart + patchH, 1 };
        long fpG[3] = { xStart + 1, yStart + 1, 2 }, lpG[3] = { xStart + patchW, yStart + patchH, 2 };
        long fpB[3] = { xStart + 1, yStart + 1, 3 }, lpB[3] = { xStart + patchW, yStart + patchH, 3 };
        if (fits_write_subset(guard.fptr, TFLOAT, fpR, lpR, img->r()->buffer()->data(), &status) != 0 ||
            fits_write_subset(guard.fptr, TFLOAT, fpG, lpG, img->g()->buffer()->data(), &status) != 0 ||
            fits_write_subset(guard.fptr, TFLOAT, fpB, lpB, img->b()->buffer()->data(), &status) != 0) {
            std::cerr << "FITS write patch error: " << cfitsioErrorString(status) << std::endl;
            return false;
        }
    }
    return true;
}

bool FitsIO::readHeaderInfo(const std::string& filepath, FitsHeaderInfo& info) {
    FitsFileGuard guard;
    int status = 0;
    if (!openFitsReadOnly(filepath, guard, status)) {
        return false;
    }

    int axes = 0;
    long naxes[3] = {0, 0, 1};
    int bitpix = 0;
    if (!moveToFirstImageHdu(guard.fptr, axes, naxes, bitpix)) {
        return false;
    }

    info.width = static_cast<int>(naxes[0]);
    info.height = static_cast<int>(naxes[1]);

    int imageHdu = 1;
    fits_get_hdu_num(guard.fptr, &imageHdu);

    // Helper lambdas that check the image HDU first and fall back to primary HDU for MEF / .fits.fz
    auto readDouble = [&](const char* key, double& outVal) -> bool {
        if (readFitsKeyDouble(guard.fptr, key, outVal)) return true;
        if (imageHdu != 1) {
            int hduType = 0, s = 0;
            if (fits_movabs_hdu(guard.fptr, 1, &hduType, &s) == 0) {
                bool ok = readFitsKeyDouble(guard.fptr, key, outVal);
                s = 0;
                fits_movabs_hdu(guard.fptr, imageHdu, &hduType, &s);
                return ok;
            }
        }
        return false;
    };
    auto readInt = [&](const char* key, int& outVal) -> bool {
        if (readFitsKeyInt(guard.fptr, key, outVal)) return true;
        if (imageHdu != 1) {
            int hduType = 0, s = 0;
            if (fits_movabs_hdu(guard.fptr, 1, &hduType, &s) == 0) {
                bool ok = readFitsKeyInt(guard.fptr, key, outVal);
                s = 0;
                fits_movabs_hdu(guard.fptr, imageHdu, &hduType, &s);
                return ok;
            }
        }
        return false;
    };
    auto readString = [&](const char* key, std::string& outVal) -> bool {
        if (readFitsKeyString(guard.fptr, key, outVal)) return true;
        if (imageHdu != 1) {
            int hduType = 0, s = 0;
            if (fits_movabs_hdu(guard.fptr, 1, &hduType, &s) == 0) {
                bool ok = readFitsKeyString(guard.fptr, key, outVal);
                s = 0;
                fits_movabs_hdu(guard.fptr, imageHdu, &hduType, &s);
                return ok;
            }
        }
        return false;
    };

    // Read exposure time
    double exp = 0.0;
    if (readDouble("EXPTIME", exp) || readDouble("EXPOSURE", exp)) {
        info.exposureTime = exp;
    } else {
        info.exposureTime = 0.0;
    }

    // Read filter
    std::string filter;
    if (readString("FILTER", filter) || readString("FILTNAM", filter)) {
        info.filter = filter;
    } else {
        info.filter = "None";
    }

    // Read image type
    info.isMaster = false;
    std::string imgType;
    if (readString("IMAGETYP", imgType)) {
        std::transform(imgType.begin(), imgType.end(), imgType.begin(), ::tolower);
        if (imgType.find("master") != std::string::npos) {
            info.isMaster = true;
        }
        if (imgType.find("bias") != std::string::npos) {
            info.imageType = "Bias";
        } else if (imgType.find("dark") != std::string::npos) {
            info.imageType = "Dark";
        } else if (imgType.find("flat") != std::string::npos) {
            info.imageType = "Flat";
        } else {
            info.imageType = "Light";
        }
    } else {
        info.imageType = "Light";
    }

    // Also recognize pre-built calibration masters (e.g., Siril dark_master.fit / flat_master.fit)
    // that keep IMAGETYP='Dark Frame'/'Flat Frame' but set STACKCNT > 1 or include 'master' in the filename.
    if (!info.isMaster && (info.imageType == "Bias" || info.imageType == "Dark" || info.imageType == "Flat")) {
        int stackCnt = 0;
        if (readInt("STACKCNT", stackCnt) && stackCnt > 1) {
            info.isMaster = true;
        }
        if (!info.isMaster) {
            QString baseName = QFileInfo(QString::fromStdString(filepath)).fileName().toLower();
            if (baseName.contains("master")) {
                info.isMaster = true;
            }
        }
    }

    // Read binning
    int binX = 1, binY = 1;
    info.binningX = readInt("XBINNING", binX) ? binX : 1;
    info.binningY = readInt("YBINNING", binY) ? binY : 1;

    // Read gain
    double gain = 0.0;
    if (readDouble("GAIN", gain)) {
        info.gain = gain;
        info.hasGain = true;
    } else {
        info.gain = 0.0;
        info.hasGain = false;
    }

    // Read object/target name
    std::string obj;
    info.objectName = readString("OBJECT", obj) ? obj : "";

    // Read Focal Length
    double fl = 0.0;
    info.focalLength = readDouble("FOCALLEN", fl) ? fl : 0.0;

    // Read Pixel Size
    double pix = 0.0;
    info.pixelSize = (readDouble("XPIXSZ", pix) || readDouble("YPIXSZ", pix)) ? pix : 0.0;

    // Read RA / DEC
    double ra = -1.0, dec = -99.0;
    bool found = (readDouble("CRVAL1", ra) && readDouble("CRVAL2", dec)) ||
                 (readDouble("RA", ra) && readDouble("DEC", dec)) ||
                 (readDouble("OBJCTRA", ra) && readDouble("OBJCTDEC", dec));
    if (found && ra >= 0.0 && dec >= -90.0) {
        info.raHint = ra;
        info.decHint = dec;
        info.hasRaDec = true;
    } else {
        info.hasRaDec = false;
    }

    return true;
}

} // namespace blastro
