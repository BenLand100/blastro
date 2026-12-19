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

#include "algorithms/SirilCatalogReader.h"
#include "core/Logger.h"

#include <QByteArray>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QTimer>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>

namespace blastro {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kDeg2Rad = kPi / 180.0;
constexpr double kRad2Deg = 180.0 / kPi;
constexpr double kRaDecScale = 360.0 / 2147483647.0;

constexpr uint64_t kHeaderSize = 128;
constexpr uint32_t kChunkPixels = 16384; // 12 * 256^2 / 48
constexpr uint64_t kIndexSize = static_cast<uint64_t>(kChunkPixels) * 4;
constexpr uint64_t kDataOffset = kHeaderSize + kIndexSize;
constexpr uint64_t kXpRecordSize = 701;

uint32_t readU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

int32_t readI32LE(const uint8_t* p) {
    return static_cast<int32_t>(readU32LE(p));
}

uint16_t readU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) |
           (static_cast<uint16_t>(p[1]) << 8);
}

int16_t readI16LE(const uint8_t* p) {
    return static_cast<int16_t>(readU16LE(p));
}

// Spread 16-bit integer bits to even bit positions for Morton interleaving
uint32_t spreadBits(uint32_t x) {
    x &= 0x0000FFFFu;
    x = (x | (x << 8)) & 0x00FF00FFu;
    x = (x | (x << 4)) & 0x0F0F0F0Fu;
    x = (x | (x << 2)) & 0x33333333u;
    x = (x | (x << 1)) & 0x55555555u;
    return x;
}

// Compact even bits of 32-bit Morton code back to 16-bit integer
uint32_t compactBits(uint32_t x) {
    x &= 0x55555555u;
    x = (x | (x >> 1)) & 0x33333333u;
    x = (x | (x >> 2)) & 0x0F0F0F0Fu;
    x = (x | (x >> 4)) & 0x00FF00FFu;
    x = (x | (x >> 8)) & 0x0000FFFFu;
    return x;
}

double angularSepRad(double ra1Deg, double dec1Deg, double ra2Deg, double dec2Deg) {
    double r1 = ra1Deg * kDeg2Rad, d1 = dec1Deg * kDeg2Rad;
    double r2 = ra2Deg * kDeg2Rad, d2 = dec2Deg * kDeg2Rad;
    double sinHalfD = std::sin(0.5 * (d2 - d1));
    double sinHalfR = std::sin(0.5 * (r2 - r1));
    double a = sinHalfD * sinHalfD + std::cos(d1) * std::cos(d2) * sinHalfR * sinHalfR;
    a = std::clamp(a, 0.0, 1.0);
    return 2.0 * std::asin(std::sqrt(a));
}

std::string substituteChunk(const std::string& urlTemplate, uint32_t chunk) {
    std::string url = urlTemplate;
    const std::string token = "{chunk}";
    size_t pos = url.find(token);
    if (pos != std::string::npos) {
        url.replace(pos, token.size(), std::to_string(chunk));
    }
    return url;
}

bool httpFetchRange(QNetworkAccessManager& nam,
                    const std::string& url, uint64_t startByte, uint64_t endByte,
                    QByteArray& outData, std::string& errOut,
                    const std::atomic<bool>* cancelFlag = nullptr,
                    int timeoutMs = 12000) {
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        errOut = "Cancelled";
        return false;
    }
    if (endByte < startByte) {
        outData.clear();
        return true;
    }

    QNetworkRequest req{QUrl(QString::fromStdString(url))};
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    req.setRawHeader("User-Agent", "BLastro-SirilCatalogReader/1.0");
    req.setRawHeader("Range", QString("bytes=%1-%2").arg(startByte).arg(endByte).toUtf8());

    QNetworkReply* reply = nam.get(req);
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QTimer cancelTimer;
    cancelTimer.setInterval(100);

    bool timedOut = false;
    bool cancelled = false;
    QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
        timedOut = true;
        reply->abort();
        loop.quit();
    });
    if (cancelFlag) {
        QObject::connect(&cancelTimer, &QTimer::timeout, &loop, [&]() {
            if (cancelFlag->load(std::memory_order_relaxed)) {
                cancelled = true;
                reply->abort();
                loop.quit();
            }
        });
        cancelTimer.start();
    }
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);

    timer.start(timeoutMs);
    loop.exec();
    timer.stop();
    cancelTimer.stop();

    if (cancelled) {
        errOut = "Cancelled";
        reply->deleteLater();
        return false;
    }

    if (timedOut) {
        errOut = "HTTP Range request timed out";
        reply->deleteLater();
        return false;
    }

    int statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (reply->error() != QNetworkReply::NoError || (statusCode != 206 && statusCode != 200)) {
        errOut = "HTTP " + std::to_string(statusCode) + " (" + reply->errorString().toStdString() + ")";
        reply->deleteLater();
        return false;
    }

    QByteArray body = reply->readAll();
    reply->deleteLater();

    const uint64_t expectedLen = endByte - startByte + 1;
    if (statusCode == 200) {
        if (static_cast<uint64_t>(body.size()) < endByte + 1) {
            errOut = "HTTP 200 response shorter than requested range";
            return false;
        }
        outData = body.mid(static_cast<qsizetype>(startByte), static_cast<qsizetype>(expectedLen));
        return true;
    }

    if (static_cast<uint64_t>(body.size()) != expectedLen) {
        errOut = "HTTP 206 size mismatch: expected " + std::to_string(expectedLen) +
                 ", got " + std::to_string(body.size());
        return false;
    }

    outData = std::move(body);
    return true;
}

void decodeXpRecord(const uint8_t* rec, SirilCatalogStar& out) {
    int32_t raScaled = readI32LE(rec + 0);
    int32_t decScaled = readI32LE(rec + 4);
    int16_t gMagScaled = readI16LE(rec + 12);
    int8_t fexpo = static_cast<int8_t>(rec[14]);

    double ra = static_cast<double>(raScaled) * kRaDecScale;
    while (ra < 0.0) ra += 360.0;
    while (ra >= 360.0) ra -= 360.0;

    out.ra = ra;
    out.dec = static_cast<double>(decScaled) * kRaDecScale;
    out.gMag = static_cast<double>(gMagScaled) / 1000.0;

    const double scale = std::pow(10.0, -static_cast<double>(fexpo));
    out.xpSpectrum.resize(SirilCatalogReader::XP_NUM_SAMPLES);

    // Also integrate synthetic Gaia BP (380-640 nm), G (400-900 nm), RP (640-960 nm)
    // flux proxies so PCC can use Gaia BP/RP magnitudes directly from Siril XP catalogs.
    double sumBP = 0.0, sumG = 0.0, sumRP = 0.0;
    int cntBP = 0, cntG = 0, cntRP = 0;

    for (int i = 0; i < SirilCatalogReader::XP_NUM_SAMPLES; ++i) {
        uint16_t bits = readU16LE(rec + 15 + i * 2);
        float f = static_cast<float>(static_cast<double>(SirilCatalogReader::float16ToFloat32(bits)) * scale);
        if (!std::isfinite(f) || f < 0.0f) f = 0.0f;
        out.xpSpectrum[i] = f;

        double lam = SirilCatalogReader::XP_LAMBDA_START_NM + i * SirilCatalogReader::XP_LAMBDA_STEP_NM;
        if (lam >= 380.0 && lam <= 640.0) { sumBP += f; ++cntBP; }
        if (lam >= 400.0 && lam <= 900.0) { sumG  += f; ++cntG;  }
        if (lam >= 640.0 && lam <= 960.0) { sumRP += f; ++cntRP; }
    }

    double meanBP = (cntBP > 0) ? (sumBP / cntBP) : 0.0;
    double meanG  = (cntG  > 0) ? (sumG  / cntG)  : 0.0;
    double meanRP = (cntRP > 0) ? (sumRP / cntRP) : 0.0;

    if (meanG > 1e-30 && meanBP > 1e-30 && meanRP > 1e-30) {
        out.bpMag = out.gMag - 2.5 * std::log10(meanBP / meanG);
        out.rpMag = out.gMag - 2.5 * std::log10(meanRP / meanG);
    } else {
        out.bpMag = out.gMag;
        out.rpMag = out.gMag;
    }
}

struct ByteRange {
    uint64_t start = 0;
    uint64_t end = 0; // inclusive
};

std::vector<ByteRange> coalesceRanges(std::vector<ByteRange> ranges, uint64_t maxGapBytes) {
    if (ranges.empty()) return {};
    std::sort(ranges.begin(), ranges.end(), [](const ByteRange& a, const ByteRange& b) {
        return a.start < b.start;
    });
    std::vector<ByteRange> merged;
    merged.push_back(ranges[0]);
    for (size_t i = 1; i < ranges.size(); ++i) {
        if (ranges[i].start <= merged.back().end + 1 + maxGapBytes) {
            merged.back().end = std::max(merged.back().end, ranges[i].end);
        } else {
            merged.push_back(ranges[i]);
        }
    }
    return merged;
}

bool readChunkLocal(const std::string& filePath,
                    const std::vector<uint32_t>& localPixels,
                    double raCenter, double decCenter, double radiusRad,
                    double minMag, double maxMag,
                    std::vector<SirilCatalogStar>& outStars,
                    std::string& errOut) {
    std::ifstream f(filePath, std::ios::binary);
    if (!f.is_open()) {
        errOut = "Cannot open local catalog file: " + filePath;
        return false;
    }

    uint8_t hdr[kHeaderSize];
    if (!f.read(reinterpret_cast<char*>(hdr), kHeaderSize)) {
        errOut = "Failed to read 128-byte header from " + filePath;
        return false;
    }
    uint8_t level = hdr[49];
    uint8_t catType = hdr[50];
    uint8_t chunked = hdr[51];
    if (level != 8 || catType != 2 || chunked != 1) {
        errOut = "Unexpected Siril catalog header in " + filePath;
        return false;
    }

    uint32_t minPix = localPixels.front();
    uint32_t maxPix = localPixels.back();
    uint32_t idxReadStart = (minPix > 0) ? (minPix - 1) : 0;
    uint32_t idxCount = maxPix - idxReadStart + 1;

    std::vector<uint8_t> idxBuf(static_cast<size_t>(idxCount) * 4);
    f.seekg(static_cast<std::streamoff>(kHeaderSize + static_cast<uint64_t>(idxReadStart) * 4));
    if (!f.read(reinterpret_cast<char*>(idxBuf.data()), static_cast<std::streamsize>(idxBuf.size()))) {
        errOut = "Failed to read index section from " + filePath;
        return false;
    }

    auto getCumCount = [&](uint32_t pix) -> uint32_t {
        size_t off = static_cast<size_t>(pix - idxReadStart) * 4;
        return readU32LE(idxBuf.data() + off);
    };

    std::vector<ByteRange> recRanges;
    for (uint32_t lp : localPixels) {
        uint32_t recStart = (lp == 0) ? 0 : getCumCount(lp - 1);
        uint32_t recEnd = getCumCount(lp);
        if (recEnd > recStart) {
            uint64_t bStart = kDataOffset + static_cast<uint64_t>(recStart) * kXpRecordSize;
            uint64_t bEnd = kDataOffset + static_cast<uint64_t>(recEnd) * kXpRecordSize - 1;
            recRanges.push_back({bStart, bEnd});
        }
    }

    auto merged = coalesceRanges(std::move(recRanges), 16 * 1024);
    std::vector<uint8_t> buf;
    for (const auto& r : merged) {
        uint64_t len = r.end - r.start + 1;
        buf.resize(static_cast<size_t>(len));
        f.seekg(static_cast<std::streamoff>(r.start));
        if (!f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(len))) {
            errOut = "Failed to read star records from " + filePath;
            return false;
        }
        size_t nRecs = static_cast<size_t>(len / kXpRecordSize);
        for (size_t i = 0; i < nRecs; ++i) {
            SirilCatalogStar cs;
            decodeXpRecord(buf.data() + i * kXpRecordSize, cs);
            if (cs.gMag < minMag || cs.gMag > maxMag) continue;
            if (angularSepRad(raCenter, decCenter, cs.ra, cs.dec) <= radiusRad) {
                outStars.push_back(std::move(cs));
            }
        }
    }
    return true;
}

bool readChunkRemote(QNetworkAccessManager& nam,
                     const std::string& url,
                     const std::vector<uint32_t>& localPixels,
                     double raCenter, double decCenter, double radiusRad,
                     double minMag, double maxMag,
                     std::vector<SirilCatalogStar>& outStars,
                     std::string& errOut,
                     const std::atomic<bool>* cancelFlag = nullptr) {
    uint32_t minPix = localPixels.front();
    uint32_t maxPix = localPixels.back();
    uint32_t idxReadStart = (minPix > 0) ? (minPix - 1) : 0;
    uint64_t idxByteStart = kHeaderSize + static_cast<uint64_t>(idxReadStart) * 4;
    uint64_t idxByteEnd = kHeaderSize + static_cast<uint64_t>(maxPix + 1) * 4 - 1;

    QByteArray idxBuf;
    if (!httpFetchRange(nam, url, idxByteStart, idxByteEnd, idxBuf, errOut, cancelFlag)) {
        return false;
    }

    const uint8_t* idxPtr = reinterpret_cast<const uint8_t*>(idxBuf.constData());
    auto getCumCount = [&](uint32_t pix) -> uint32_t {
        size_t off = static_cast<size_t>(pix - idxReadStart) * 4;
        return readU32LE(idxPtr + off);
    };

    std::vector<ByteRange> recRanges;
    for (uint32_t lp : localPixels) {
        uint32_t recStart = (lp == 0) ? 0 : getCumCount(lp - 1);
        uint32_t recEnd = getCumCount(lp);
        if (recEnd > recStart) {
            uint64_t bStart = kDataOffset + static_cast<uint64_t>(recStart) * kXpRecordSize;
            uint64_t bEnd = kDataOffset + static_cast<uint64_t>(recEnd) * kXpRecordSize - 1;
            recRanges.push_back({bStart, bEnd});
        }
    }

    // Coalesce nearby spans (<= 64 KB gap) to minimize HTTP round trips
    auto merged = coalesceRanges(std::move(recRanges), 64 * 1024);
    for (const auto& r : merged) {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
            errOut = "Cancelled";
            return false;
        }
        QByteArray recBuf;
        if (!httpFetchRange(nam, url, r.start, r.end, recBuf, errOut, cancelFlag)) {
            return false;
        }
        const uint8_t* ptr = reinterpret_cast<const uint8_t*>(recBuf.constData());
        size_t nRecs = static_cast<size_t>(recBuf.size()) / kXpRecordSize;
        for (size_t i = 0; i < nRecs; ++i) {
            SirilCatalogStar cs;
            decodeXpRecord(ptr + i * kXpRecordSize, cs);
            if (cs.gMag < minMag || cs.gMag > maxMag) continue;
            if (angularSepRad(raCenter, decCenter, cs.ra, cs.dec) <= radiusRad) {
                outStars.push_back(std::move(cs));
            }
        }
    }
    return true;
}

} // namespace

float SirilCatalogReader::float16ToFloat32(uint16_t bits) {
    uint32_t sign = (static_cast<uint32_t>(bits) >> 15) & 0x1u;
    uint32_t exp = (static_cast<uint32_t>(bits) >> 10) & 0x1Fu;
    uint32_t frac = static_cast<uint32_t>(bits) & 0x3FFu;

    uint32_t f32Bits = 0;
    if (exp == 0) {
        if (frac == 0) {
            f32Bits = sign << 31;
        } else {
            // Subnormal binary16
            float val = std::ldexp(static_cast<float>(frac), -24);
            return sign ? -val : val;
        }
    } else if (exp == 31) {
        f32Bits = (sign << 31) | 0x7F800000u | (frac << 13);
    } else {
        f32Bits = (sign << 31) | ((exp + 112u) << 23) | (frac << 13);
    }
    float out = 0.0f;
    std::memcpy(&out, &f32Bits, sizeof(float));
    return out;
}

uint32_t SirilCatalogReader::ang2pixNest(int order, double raDeg, double decDeg) {
    const int nside = 1 << order;
    double ra = std::fmod(raDeg, 360.0);
    if (ra < 0.0) ra += 360.0;
    double dec = std::clamp(decDeg, -90.0, 90.0);

    double theta = (90.0 - dec) * kDeg2Rad;
    double phi = ra * kDeg2Rad;
    double z = std::cos(theta);
    double za = std::abs(z);
    double tt = std::fmod(phi, 2.0 * kPi);
    if (tt < 0.0) tt += 2.0 * kPi;
    tt /= (0.5 * kPi); // in [0, 4)

    int faceNum = 0;
    int ix = 0, iy = 0;

    if (za <= 2.0 / 3.0) {
        // Equatorial region
        double temp1 = nside * (0.5 + tt);
        double temp2 = nside * z * 0.75;
        int jp = static_cast<int>(temp1 - temp2);
        int jm = static_cast<int>(temp1 + temp2);
        int ifp = jp >> order;
        int ifm = jm >> order;
        if (ifp == ifm) {
            faceNum = (ifp == 4) ? 4 : (ifp + 4);
        } else if (ifp < ifm) {
            faceNum = ifp;
        } else {
            faceNum = ifm + 8;
        }
        ix = jm & (nside - 1);
        iy = nside - (jp & (nside - 1)) - 1;
    } else {
        // Polar caps
        int ntt = std::min(3, static_cast<int>(tt));
        double tp = tt - ntt;
        double tmp = nside * std::sqrt(3.0 * (1.0 - za));
        int jp = static_cast<int>(tp * tmp);
        int jm = static_cast<int>((1.0 - tp) * tmp);
        jp = std::min(jp, nside - 1);
        jm = std::min(jm, nside - 1);
        if (z >= 0.0) {
            faceNum = ntt;
            ix = nside - jm - 1;
            iy = nside - jp - 1;
        } else {
            faceNum = ntt + 8;
            ix = jp;
            iy = jm;
        }
    }

    uint32_t ipf = spreadBits(static_cast<uint32_t>(ix)) | (spreadBits(static_cast<uint32_t>(iy)) << 1);
    return (static_cast<uint32_t>(faceNum) << (2 * order)) + ipf;
}

void SirilCatalogReader::pix2angNest(int order, uint32_t ipix, double& raDeg, double& decDeg) {
    static constexpr int jrll[12] = {2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4};
    static constexpr int jpll[12] = {1, 3, 5, 7, 0, 2, 4, 6, 1, 3, 5, 7};

    const int nside = 1 << order;
    const uint32_t npface = static_cast<uint32_t>(nside) * static_cast<uint32_t>(nside);
    const int faceNum = static_cast<int>(ipix >> (2 * order));
    const uint32_t ipf = ipix & (npface - 1);

    const int ix = static_cast<int>(compactBits(ipf));
    const int iy = static_cast<int>(compactBits(ipf >> 1));

    const double fact2 = 4.0 / (12.0 * static_cast<double>(npface));
    const double fact1 = 2.0 * static_cast<double>(nside) * fact2;

    const int jr = (jrll[faceNum] * nside) - ix - iy - 1;
    int nr = 0;
    int kshift = 0;
    double z = 0.0;

    if (jr < nside) {
        nr = jr;
        z = 1.0 - static_cast<double>(nr * nr) * fact2;
        kshift = 0;
    } else if (jr > 3 * nside) {
        nr = 4 * nside - jr;
        z = static_cast<double>(nr * nr) * fact2 - 1.0;
        kshift = 0;
    } else {
        nr = nside;
        z = static_cast<double>(2 * nside - jr) * fact1;
        kshift = (jr - nside) & 1;
    }

    int jp = (jpll[faceNum] * nr + ix - iy + 1 + kshift) / 2;
    if (jp > 4 * nr) jp -= 4 * nr;
    if (jp < 1) jp += 4 * nr;

    double phi = (static_cast<double>(jp) - (kshift + 1) * 0.5) * (kPi / (2.0 * nr));
    double theta = std::acos(std::clamp(z, -1.0, 1.0));

    raDeg = phi * kRad2Deg;
    while (raDeg < 0.0) raDeg += 360.0;
    while (raDeg >= 360.0) raDeg -= 360.0;
    decDeg = 90.0 - theta * kRad2Deg;
}

std::vector<uint32_t> SirilCatalogReader::queryDiscNest(int order, double raDeg, double decDeg, double radiusDeg) {
    const double radiusRad = radiusDeg * kDeg2Rad;

    // Hierarchical subdivision from level 0 (12 base pixels) down to target order.
    // Conservative center-to-corner radius bound: 1.55 * sqrt(4*pi / (12 * nside^2)).
    std::vector<uint32_t> current;
    current.reserve(12);
    for (uint32_t f = 0; f < 12; ++f) {
        current.push_back(f);
    }

    for (int lvl = 0; lvl <= order; ++lvl) {
        const double nside = static_cast<double>(1 << lvl);
        const double pixMaxRad = 1.55 * std::sqrt(kPi / (3.0 * nside * nside));
        const double thresh = radiusRad + pixMaxRad;

        std::vector<uint32_t> next;
        for (uint32_t pix : current) {
            double pRa = 0.0, pDec = 0.0;
            pix2angNest(lvl, pix, pRa, pDec);
            if (angularSepRad(raDeg, decDeg, pRa, pDec) <= thresh) {
                if (lvl == order) {
                    next.push_back(pix);
                } else {
                    uint32_t base = pix << 2;
                    next.push_back(base + 0);
                    next.push_back(base + 1);
                    next.push_back(base + 2);
                    next.push_back(base + 3);
                }
            }
        }
        current = std::move(next);
    }

    std::sort(current.begin(), current.end());
    return current;
}

std::vector<SirilCatalogStar> SirilCatalogReader::querySpccCatalog(
        double raCenter,
        double decCenter,
        double radiusDeg,
        const std::string& localFolder,
        const std::string& remotePrimaryUrlTemplate,
        const std::string& remoteBackupUrlTemplate,
        std::string& sourceUsed,
        std::string& errorMsg,
        int maxStars,
        double minMag,
        double maxMag,
        const std::atomic<bool>* cancelFlag) {
    sourceUsed.clear();
    errorMsg.clear();

    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
        errorMsg = "Cancelled";
        return {};
    }

    const double radiusRad = radiusDeg * kDeg2Rad;
    std::vector<uint32_t> pixels = queryDiscNest(8, raCenter, decCenter, radiusDeg);
    if (pixels.empty()) {
        errorMsg = "No HEALPix pixels matched search cone.";
        return {};
    }

    // Group level-8 pixels by level-1 chunk (0..47)
    std::map<uint32_t, std::vector<uint32_t>> chunkPixels;
    for (uint32_t pix : pixels) {
        uint32_t chunk = pix >> 14;
        uint32_t localPix = pix & 0x3FFFu;
        chunkPixels[chunk].push_back(localPix);
    }

    std::vector<SirilCatalogStar> stars;
    bool usedLocal = false;
    bool usedRemotePrimary = false;
    bool usedRemoteBackup = false;
    std::unique_ptr<QNetworkAccessManager> sharedNam;

    for (const auto& [chunk, localPixList] : chunkPixels) {
        if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
            errorMsg = "Cancelled";
            return {};
        }

        bool chunkOk = false;
        std::string chunkErr;

        // 1. Try local .dat file if configured
        if (!localFolder.empty()) {
            std::string localFile = localFolder;
            if (!localFile.empty() && localFile.back() != '/' && localFile.back() != '\\') {
                localFile.push_back('/');
            }
            localFile += "siril_cat1_healpix8_xpsamp_" + std::to_string(chunk) + ".dat";
            if (QFileInfo::exists(QString::fromStdString(localFile))) {
                if (readChunkLocal(localFile, localPixList, raCenter, decCenter, radiusRad, minMag, maxMag, stars, chunkErr)) {
                    chunkOk = true;
                    usedLocal = true;
                } else {
                    Logger::warning("SirilCatalog", QString("Local chunk %1 read failed (%2); falling back to remote HTTP Range.")
                                    .arg(chunk).arg(QString::fromStdString(chunkErr)));
                }
            }
        }

        // 2. Try remote primary HTTP Range mirror
        if (!chunkOk && !remotePrimaryUrlTemplate.empty()) {
            if (!sharedNam) sharedNam = std::make_unique<QNetworkAccessManager>();
            std::string url = substituteChunk(remotePrimaryUrlTemplate, chunk);
            if (readChunkRemote(*sharedNam, url, localPixList, raCenter, decCenter, radiusRad, minMag, maxMag, stars, chunkErr, cancelFlag)) {
                chunkOk = true;
                usedRemotePrimary = true;
            } else {
                if (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
                    errorMsg = "Cancelled";
                    return {};
                }
                Logger::warning("SirilCatalog", QString("Remote primary chunk %1 failed (%2); trying backup mirror.")
                                .arg(chunk).arg(QString::fromStdString(chunkErr)));
            }
        }

        // 3. Try remote backup HTTP Range mirror
        if (!chunkOk && !remoteBackupUrlTemplate.empty() && remoteBackupUrlTemplate != remotePrimaryUrlTemplate) {
            if (!sharedNam) sharedNam = std::make_unique<QNetworkAccessManager>();
            std::string url = substituteChunk(remoteBackupUrlTemplate, chunk);
            if (readChunkRemote(*sharedNam, url, localPixList, raCenter, decCenter, radiusRad, minMag, maxMag, stars, chunkErr, cancelFlag)) {
                chunkOk = true;
                usedRemoteBackup = true;
            }
        }

        if (!chunkOk) {
            errorMsg = (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
                ? "Cancelled"
                : ("Siril chunk " + std::to_string(chunk) + " unavailable: " + chunkErr);
            return {};
        }
    }

    if (usedLocal && !usedRemotePrimary && !usedRemoteBackup) {
        sourceUsed = "local";
    } else if (usedRemotePrimary) {
        sourceUsed = usedLocal ? "local+remote_primary" : "remote_primary";
    } else if (usedRemoteBackup) {
        sourceUsed = usedLocal ? "local+remote_backup" : "remote_backup";
    }

    std::sort(stars.begin(), stars.end(), [](const SirilCatalogStar& a, const SirilCatalogStar& b) {
        return a.gMag < b.gMag;
    });
    if (maxStars > 0 && static_cast<int>(stars.size()) > maxStars) {
        stars.resize(static_cast<size_t>(maxStars));
    }

    return stars;
}

} // namespace blastro
