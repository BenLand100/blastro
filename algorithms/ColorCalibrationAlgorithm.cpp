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

#include "algorithms/ColorCalibrationAlgorithm.h"
#include "algorithms/SirilCatalogReader.h"
#include "algorithms/StarFinder.h"
#include "core/MathUtils.h"
#include "core/WorkspaceRegistry.h"
#include "core/Logger.h"
#include "core/Preferences.h"
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QByteArray>
#include <cmath>
#include <algorithm>
#include <numeric>
#include <stdexcept>
#include <sstream>
#include <mutex>
#include <map>

namespace blastro {

static std::mutex s_catalogCacheMutex;
static std::map<std::string, std::vector<CatalogStar>> s_catalogCache;

// ─────────────────────────────────────────────────────────────────────────────
// File-static helpers (downsample, pixel-to-sky, VizieR fetch)
// ─────────────────────────────────────────────────────────────────────────────

static GrayscaleImagePtr downsample2x(GrayscaleImagePtr src) {
    int sw = src->width(), sh = src->height();
    int dw = sw / 2, dh = sh / 2;
    auto dst = std::make_shared<GrayscaleImage>(dw, dh);
    const float* s = src->buffer()->data();
    float* d = dst->buffer()->data();
    #pragma omp parallel for schedule(static)
    for (int y = 0; y < dh; ++y) {
        for (int x = 0; x < dw; ++x) {
            d[y * dw + x] = 0.25f * (s[(2*y)*sw+(2*x)] + s[(2*y)*sw+(2*x+1)] + s[(2*y+1)*sw+(2*x)] + s[(2*y+1)*sw+(2*x+1)]);
        }
    }
    return dst;
}

// ─────────────────────────────────────────────────────────────────────────────
// pixelToSky, fetchCatalogStars, computeBackgroundOffsets — class member statics
// ─────────────────────────────────────────────────────────────────────────────

bool ColorCalibrationAlgorithm::pixelToSky(double px, double py,
                                            const ImageMetadata& meta,
                                            int width, int height,
                                            double& ra, double& dec) {
    auto getDouble = [&](const std::string& key, double& outVal) {
        auto it = meta.fitsKeywords.find(key);
        if (it != meta.fitsKeywords.end()) {
            try { outVal = std::stod(it->second); return true; } catch (...) {}
        }
        return false;
    };

    double crval1 = meta.wcsRaCenter;
    double crval2 = meta.wcsDecCenter;
    double crpix1 = width / 2.0;
    double crpix2 = height / 2.0;
    getDouble("CRPIX1", crpix1);
    getDouble("CRPIX2", crpix2);

    double cd11 = 0.0, cd12 = 0.0, cd21 = 0.0, cd22 = 0.0;
    bool hasCD = getDouble("CD1_1", cd11) && getDouble("CD1_2", cd12) &&
                 getDouble("CD2_1", cd21) && getDouble("CD2_2", cd22);

    if (hasCD) {
        double dx = px - crpix1;
        double dy = py - crpix2;
        double xiDeg  = cd11 * dx + cd12 * dy;
        double etaDeg = cd21 * dx + cd22 * dy;

        double radConv = 3.14159265358979323846 / 180.0;
        double xi = xiDeg * radConv;
        double eta = etaDeg * radConv;
        double ra0 = crval1 * radConv;
        double dec0 = crval2 * radConv;

        double r = std::sqrt(xi * xi + eta * eta);
        if (r < 1e-10) {
            ra = crval1;
            dec = crval2;
            return true;
        }

        double sinDec0 = std::sin(dec0);
        double cosDec0 = std::cos(dec0);
        double atanR = std::atan(r);
        double sinAtanR = std::sin(atanR);
        double cosAtanR = std::cos(atanR);

        double decRad = std::asin(cosAtanR * sinDec0 + (eta * sinAtanR * cosDec0) / r);
        double raRad = ra0 + std::atan2(xi * sinAtanR, r * cosDec0 * cosAtanR - eta * sinDec0 * sinAtanR);

        ra = raRad / radConv;
        dec = decRad / radConv;

        while (ra < 0.0) ra += 360.0;
        while (ra >= 360.0) ra -= 360.0;
        return true;
    }

    double cx = width  / 2.0;
    double cy = height / 2.0;
    double dx = px - cx;
    double dy = cy - py;  // FITS Y coordinate (bottom to top)
    double scale = meta.wcsPixelScale / 3600.0;  // arcsec/px -> deg/px
    double rad = meta.wcsRotation * 3.141592653589793 / 180.0;
    double cosT = std::cos(rad);
    double sinT = std::sin(rad);
    double dRa  = scale * (dx * cosT - dy * sinT);
    double dDec = scale * (dx * sinT + dy * cosT);
    ra  = meta.wcsRaCenter  - dRa / std::cos(meta.wcsDecCenter * 3.141592653589793 / 180.0);
    dec = meta.wcsDecCenter + dDec;
    return true;
}

std::vector<CatalogStar> ColorCalibrationAlgorithm::fetchCatalogStars(
        double raCenter, double decCenter, double radiusDeg,
        const std::string& catalog, const std::string& catalogPath,
        std::string& infoMsg, int maxStars, double minMag, double maxMag) {
    std::vector<CatalogStar> result;

    double sirilRadius = std::min(5.0, std::max(0.05, radiusDeg));
    double qRadius = std::min(0.5, std::max(0.05, radiusDeg));
    std::string cacheKey = (QString("%1_%2_%3_%4_%5_%6_%7")
                            .arg(QString::fromStdString(catalog))
                            .arg(raCenter, 0, 'f', 3)
                            .arg(decCenter, 0, 'f', 3)
                            .arg((catalog == "gaia_dr3") ? sirilRadius : qRadius, 0, 'f', 3)
                            .arg(maxStars)
                            .arg(minMag, 0, 'f', 1)
                            .arg(maxMag, 0, 'f', 1)).toStdString();

    {
        std::lock_guard<std::mutex> lock(s_catalogCacheMutex);
        auto it = s_catalogCache.find(cacheKey);
        if (it != s_catalogCache.end() && !it->second.empty()) {
            return it->second;
        }
    }

    // Primary path for Gaia DR3: Siril HEALPix .dat catalog (1. local disk, 2. remote HTTP Range)
    // Legacy VizieR TAP / ASU servers below serve as automatic fallback.
    if (catalog == "gaia_dr3") {
        std::string localFolder = !catalogPath.empty()
            ? catalogPath
            : Preferences::instance().getSirilSpccCatalogFolder();
        std::string remotePrimary = Preferences::instance().getSirilRemotePrimaryUrl();
        std::string remoteBackup  = Preferences::instance().getSirilRemoteBackupUrl();

        std::string sirilSource, sirilErr;
        std::vector<SirilCatalogStar> sirilStars = SirilCatalogReader::querySpccCatalog(
            raCenter, decCenter, sirilRadius,
            localFolder, remotePrimary, remoteBackup,
            sirilSource, sirilErr, maxStars, minMag, maxMag);

        if (!sirilStars.empty()) {
            result.reserve(sirilStars.size());
            for (auto& s : sirilStars) {
                CatalogStar cs;
                cs.ra = s.ra;
                cs.dec = s.dec;
                cs.gMag = s.gMag;
                cs.bpMag = s.bpMag;
                cs.rpMag = s.rpMag;
                cs.xpSpectrum = std::move(s.xpSpectrum);
                result.push_back(std::move(cs));
            }
            Logger::info("ColorCalibration",
                         QString("Loaded %1 Gaia DR3 XP stars from Siril HEALPix catalog (%2)")
                             .arg(result.size())
                             .arg(QString::fromStdString(sirilSource)));
            std::lock_guard<std::mutex> lock(s_catalogCacheMutex);
            s_catalogCache[cacheKey] = result;
            return result;
        }

        Logger::warning("ColorCalibration",
                        QString("Siril Gaia DR3 catalog unavailable (%1); falling back to legacy VizieR TAP/ASU servers.")
                            .arg(QString::fromStdString(sirilErr.empty() ? "no stars in cone" : sirilErr)));
    }

    std::string primaryUrl, backupUrl;
    QString adql;
    if (catalog == "gaia_dr3") {
        adql = QString(
            "SELECT TOP %1 RA_ICRS,DE_ICRS,Gmag,BPmag,RPmag "
            "FROM \"I/355/gaiadr3\" "
            "WHERE CONTAINS(POINT('ICRS',RA_ICRS,DE_ICRS),CIRCLE('ICRS',%2,%3,%4))=1 "
            "AND Gmag>%5 AND Gmag<%6 "
            "ORDER BY Gmag ASC")
            .arg(maxStars).arg(raCenter,0,'f',6).arg(decCenter,0,'f',6)
            .arg(qRadius,0,'f',6).arg(minMag,0,'f',2).arg(maxMag,0,'f',2);
        primaryUrl = Preferences::instance().getGaiaPrimaryUrl();
        backupUrl  = Preferences::instance().getGaiaBackupUrl();
    } else if (catalog == "apass") {
        adql = QString(
            "SELECT TOP %1 RAJ2000,DEJ2000,Vmag,Bmag,\"r'mag\" FROM \"II/336/apass9\" "
            "WHERE CONTAINS(POINT('ICRS',RAJ2000,DEJ2000),CIRCLE('ICRS',%2,%3,%4))=1 "
            "AND Vmag>%5 AND Vmag<%6 ORDER BY Vmag ASC")
            .arg(maxStars).arg(raCenter,0,'f',6).arg(decCenter,0,'f',6)
            .arg(qRadius,0,'f',6).arg(minMag,0,'f',2).arg(maxMag,0,'f',2);
        primaryUrl = Preferences::instance().getApassPrimaryUrl();
        backupUrl  = Preferences::instance().getApassBackupUrl();
    } else {
        infoMsg = "Unknown catalog: " + catalog;
        return result;
    }

    std::vector<std::string> urlsToTry;
    if (!primaryUrl.empty()) urlsToTry.push_back(primaryUrl);
    if (!backupUrl.empty() && backupUrl != primaryUrl) urlsToTry.push_back(backupUrl);
    if (urlsToTry.empty()) {
        urlsToTry.push_back("https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync");
    }

    QStringList mirrorErrors;

    auto getShortMirrorName = [](const std::string& url, size_t idx) -> QString {
        QUrl u(QString::fromStdString(url));
        QString host = u.host();
        if (host.isEmpty()) host = QString::fromStdString(url);
        return (idx == 0) ? QString("Primary (%1)").arg(host) : QString("Backup (%1)").arg(host);
    };

    for (size_t urlIdx = 0; urlIdx < urlsToTry.size(); ++urlIdx) {
        const std::string& vizierUrl = urlsToTry[urlIdx];
        QString mirrorTag = getShortMirrorName(vizierUrl, urlIdx);
        QStringList args;
        args << "-s" << "-w" << "\nHTTP_STATUS:%{http_code}" << "-m" << "60"
             << "--data-urlencode" << ("QUERY=" + adql)
             << "-d" << "REQUEST=doQuery&LANG=ADQL&FORMAT=json&VERSION=1.0"
             << QString::fromStdString(vizierUrl);
        QProcess proc;
        proc.start("curl", args);
        if (!proc.waitForFinished(70000)) {
            mirrorErrors.push_back(QString("[%1: Timeout (60s)]").arg(mirrorTag));
            continue;
        }
        QByteArray raw = proc.readAllStandardOutput();
        if (raw.isEmpty()) {
            mirrorErrors.push_back(QString("[%1: Empty Response]").arg(mirrorTag));
            continue;
        }

        int statusMarker = raw.lastIndexOf("HTTP_STATUS:");
        int httpCode = 0;
        QByteArray jsonPayload = raw;
        if (statusMarker != -1) {
            jsonPayload = raw.left(statusMarker).trimmed();
            QString codeStr = QString::fromUtf8(raw.mid(statusMarker + 12)).trimmed();
            httpCode = codeStr.toInt();
        }

        if (httpCode != 200) {
            std::string codeDesc;
            if (httpCode == 0) codeDesc = "Connection Failed";
            else if (httpCode == 429) codeDesc = "HTTP 429 (Rate Limited)";
            else if (httpCode == 503) codeDesc = "HTTP 503 (Service Overloaded)";
            else if (httpCode == 500) codeDesc = "HTTP 500 (Server Error)";
            else codeDesc = "HTTP " + std::to_string(httpCode);
            mirrorErrors.push_back(QString("[%1: %2]").arg(mirrorTag).arg(QString::fromStdString(codeDesc)));
            continue;
        }

        if (jsonPayload.trimmed().startsWith('<')) {
            mirrorErrors.push_back(QString("[%1: Server Returned HTML Error Page]").arg(mirrorTag));
            continue;
        }

        QJsonParseError parseErr;
        QJsonDocument doc = QJsonDocument::fromJson(jsonPayload, &parseErr);
        if (doc.isNull() || !doc.isObject()) {
            mirrorErrors.push_back(QString("[%1: JSON Parse Error '%2']").arg(mirrorTag).arg(parseErr.errorString()));
            continue;
        }
        QJsonObject root = doc.object();
        if (!root.contains("data") || !root["data"].isArray()) {
            mirrorErrors.push_back(QString("[%1: Missing Data Array]").arg(mirrorTag));
            continue;
        }
        QJsonArray cols = root["metadata"].toArray();
        QJsonArray data = root["data"].toArray();
        if (catalog == "gaia_dr3") {
            int iRa=-1,iDec=-1,iG=-1,iBP=-1,iRP=-1;
            for (int i=0;i<cols.size();++i) {
                QString nm=cols[i].toObject()["name"].toString();
                if(nm=="ra"||nm=="RA_ICRS")iRa=i; else if(nm=="dec"||nm=="DE_ICRS")iDec=i;
                else if(nm=="phot_g_mean_mag"||nm=="Gmag")iG=i;
                else if(nm=="phot_bp_mean_mag"||nm=="BPmag")iBP=i;
                else if(nm=="phot_rp_mean_mag"||nm=="RPmag")iRP=i;
            }
            if(iRa<0||iDec<0||iG<0){
                mirrorErrors.push_back(QString("[%1: Unexpected Gaia DR3 Layout]").arg(mirrorTag));
                continue;
            }
            for(const auto& row:data){
                QJsonArray r=row.toArray();
                CatalogStar cs;
                cs.ra=r[iRa].toDouble(); cs.dec=r[iDec].toDouble(); cs.gMag=r[iG].toDouble();
                cs.bpMag=(iBP>=0&&!r[iBP].isNull())?r[iBP].toDouble():cs.gMag;
                cs.rpMag=(iRP>=0&&!r[iRP].isNull())?r[iRP].toDouble():cs.gMag;
                result.push_back(cs);
            }
        } else {
            int iRa=-1,iDec=-1,iV=-1,iB=-1,iR=-1;
            for(int i=0;i<cols.size();++i){
                QString nm=cols[i].toObject()["name"].toString();
                if(nm=="RAJ2000")iRa=i; else if(nm=="DEJ2000")iDec=i;
                else if(nm=="Vmag")iV=i; else if(nm=="Bmag")iB=i; else if(nm=="r_mag"||nm=="r'mag")iR=i;
            }
            if(iRa<0||iDec<0||iV<0){
                mirrorErrors.push_back(QString("[%1: Unexpected APASS Layout]").arg(mirrorTag));
                continue;
            }
            for(const auto& row:data){
                QJsonArray r=row.toArray();
                CatalogStar cs;
                cs.ra=r[iRa].toDouble(); cs.dec=r[iDec].toDouble(); cs.gMag=r[iV].toDouble();
                cs.bpMag=(iB>=0&&!r[iB].isNull())?r[iB].toDouble():cs.gMag;
                cs.rpMag=(iR>=0&&!r[iR].isNull())?r[iR].toDouble():cs.gMag;
                result.push_back(cs);
            }
        }
        if (!result.empty()) {
            std::lock_guard<std::mutex> lock(s_catalogCacheMutex);
            s_catalogCache[cacheKey] = result;
            return result;
        }
    }

    // Fallback 2: ASU TSV Endpoint if TAP endpoints return HTTP 503 or fail
    if (result.empty()) {
        Logger::info("ColorCalibration", "TAP database query unavailable/throttled. Falling back to VizieR ASU lightweight REST interface...");
        std::vector<std::string> asuUrls = {
            "https://vizier.cds.unistra.fr/viz-bin/asu-tsv",
            "https://vizier.cfa.harvard.edu/viz-bin/asu-tsv"
        };
        for (const auto& asuUrl : asuUrls) {
            QString srcName = (catalog == "gaia_dr3") ? "I/355/gaiadr3" : "II/336/apass9";
            QString outCols = (catalog == "gaia_dr3") ? "RA_ICRS,DE_ICRS,Gmag,BPmag,RPmag" : "RAJ2000,DEJ2000,Vmag,Bmag,r'mag";
            double rArcsec = qRadius * 3600.0;

            QStringList args;
            args << "-s" << "-w" << "\nHTTP_STATUS:%{http_code}" << "-m" << "30"
                 << "-G"
                 << "--data-urlencode" << ("-source=" + srcName)
                 << "--data-urlencode" << QString("-c=%1 %2").arg(raCenter, 0, 'f', 6).arg(decCenter, 0, 'f', 6)
                 << "--data-urlencode" << QString("-c.rs=%1").arg(rArcsec, 0, 'f', 1)
                 << "--data-urlencode" << ("-out=" + outCols)
                 << "--data-urlencode" << QString("-out.max=%1").arg(maxStars)
                 << QString::fromStdString(asuUrl);

            QProcess proc;
            proc.start("curl", args);
            if (!proc.waitForFinished(35000)) continue;
            QByteArray raw = proc.readAllStandardOutput();
            int statusMarker = raw.lastIndexOf("HTTP_STATUS:");
            int httpCode = 0;
            if (statusMarker != -1) {
                QString codeStr = QString::fromUtf8(raw.mid(statusMarker + 12)).trimmed();
                httpCode = codeStr.toInt();
                raw = raw.left(statusMarker).trimmed();
            }
            if (httpCode != 200 && httpCode != 0) continue;

            QList<QByteArray> lines = raw.split('\n');
            bool dataStarted = false;
            for (const auto& line : lines) {
                QByteArray trimmed = line.trimmed();
                if (trimmed.startsWith('#') || trimmed.isEmpty()) continue;
                if (trimmed.startsWith("RA_ICRS") || trimmed.startsWith("RAJ2000") || trimmed.startsWith("---")) {
                    if (trimmed.startsWith("---")) dataStarted = true;
                    continue;
                }
                if (!dataStarted && !trimmed.contains('\t')) continue;

                QList<QByteArray> tokens = trimmed.split('\t');
                if (tokens.size() < 3) continue;

                bool ok1=false, ok2=false, ok3=false;
                double raVal = tokens[0].trimmed().toDouble(&ok1);
                double decVal = tokens[1].trimmed().toDouble(&ok2);
                double gVal = tokens[2].trimmed().toDouble(&ok3);
                if (!ok1 || !ok2 || !ok3) continue;

                if (gVal < minMag || gVal > maxMag) continue;

                CatalogStar cs;
                cs.ra = raVal;
                cs.dec = decVal;
                cs.gMag = gVal;
                cs.bpMag = (tokens.size() > 3) ? tokens[3].trimmed().toDouble() : gVal;
                cs.rpMag = (tokens.size() > 4) ? tokens[4].trimmed().toDouble() : gVal;
                if (cs.bpMag == 0.0) cs.bpMag = cs.gMag;
                if (cs.rpMag == 0.0) cs.rpMag = cs.gMag;

                result.push_back(cs);
            }

            if (!result.empty()) {
                // Do NOT store in s_catalogCache (caching is for TAP database queries only)
                return result;
            }
        }
    }

    if (result.empty()) {
        if (!mirrorErrors.isEmpty()) {
            infoMsg = "Catalog query failed: " + mirrorErrors.join(" | ").toStdString();
        } else {
            infoMsg = "No catalog stars matched criteria in search radius.";
        }
    }
    return result;
}

void ColorCalibrationAlgorithm::computeBackgroundOffsets(RGBImagePtr src,
                                                          double& rShift, double& gShift, double& bShift,
                                                          const std::string& /*method*/) {
    if (!src) { rShift = gShift = bShift = 0.0; return; }
    size_t n = static_cast<size_t>(src->width()) * src->height();
    size_t step = std::max<size_t>(1, n / 50000);

    auto scMedian = [&](const float* ch) -> double {
        std::vector<float> v;
        v.reserve(n / step + 1);
        for (size_t i = 0; i < n; i += step) {
            float val = ch[i];
            if (!std::isnan(val)) {
                v.push_back(val);
            }
        }
        if (v.empty()) return 0.0;

        float m = MathUtils::computeMedian(v);
        for (int it = 0; it < 5; ++it) {
            std::vector<float> ad(v.size());
            for (size_t i = 0; i < v.size(); ++i) {
                ad[i] = std::abs(v[i] - m);
            }
            float mad = MathUtils::computeMedian(ad);
            float sigma = 1.4826f * mad;
            if (sigma < 1e-6f) break;

            std::vector<float> cl;
            cl.reserve(v.size());
            for (size_t i = 0; i < v.size(); ++i) {
                if (std::abs(v[i] - m) < 3.0f * sigma) {
                    cl.push_back(v[i]);
                }
            }
            if (cl.empty()) break;
            v = std::move(cl);
            m = MathUtils::computeMedian(v);
        }
        return static_cast<double>(m);
    };

    rShift = scMedian(src->r()->buffer()->data());
    gShift = scMedian(src->g()->buffer()->data());
    bShift = scMedian(src->b()->buffer()->data());
}

RGBImagePtr ColorCalibrationAlgorithm::applyCalibration(RGBImagePtr src,
                                                         double rShift, double gShift, double bShift,
                                                         double rScale, double gScale, double bScale,
                                                         double targetBg) {
    if (!src) return nullptr;
    int w = src->width();
    int h = src->height();
    size_t n = static_cast<size_t>(w) * h;
    auto dst = std::make_shared<RGBImage>(w, h);
    dst->setMetadata(src->metadata());

    const float* rS = src->r()->buffer()->data();
    const float* gS = src->g()->buffer()->data();
    const float* bS = src->b()->buffer()->data();

    float* rD = dst->r()->buffer()->data();
    float* gD = dst->g()->buffer()->data();
    float* bD = dst->b()->buffer()->data();

    float rs = static_cast<float>(rScale);
    float gs = static_cast<float>(gScale);
    float bs = static_cast<float>(bScale);
    float rSh = static_cast<float>(rShift);
    float gSh = static_cast<float>(gShift);
    float bSh = static_cast<float>(bShift);
    float tBg = static_cast<float>(targetBg);

    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < n; ++i) {
        rD[i] = std::clamp((rS[i] - rSh) * rs + tBg, 0.0f, 1.0f);
        gD[i] = std::clamp((gS[i] - gSh) * gs + tBg, 0.0f, 1.0f);
        bD[i] = std::clamp((bS[i] - bSh) * bs + tBg, 0.0f, 1.0f);
    }
    return dst;
}

bool ColorCalibrationAlgorithm::computeAutomaticCalibration(RGBImagePtr src,
                                                              double& rShift, double& gShift, double& bShift,
                                                              double& rScale, double& gScale, double& bScale,
                                                              const std::string& bgMethod,
                                                              const std::string& /*wbMethod*/,
                                                              double minSnr, int maxStars) {
    if (!src) return false;
    computeBackgroundOffsets(src, rShift, gShift, bShift, bgMethod);
    int w=src->width(), h=src->height();
    auto lum=std::make_shared<GrayscaleImage>(w,h);
    const float* rD=src->r()->buffer()->data(), *gD=src->g()->buffer()->data(), *bD=src->b()->buffer()->data();
    float* lumD=lum->buffer()->data();
    size_t np=static_cast<size_t>(w)*h;
    #pragma omp parallel for schedule(static)
    for(size_t i=0;i<np;++i) lumD[i]=0.2126f*rD[i]+0.7152f*gD[i]+0.0722f*bD[i];
    GrayscaleImagePtr lumProc=lum; double sf=1.0;
    if(w>2000||h>2000){sf=2.0;lumProc=downsample2x(lum);}
    std::vector<Star> stars=StarFinder::findStars(lumProc,maxStars,minSnr,"adaptive",8,1.5,0.85,maxStars/2);
    if(stars.empty()) return false;
    if(sf>1.0) for(auto& s:stars){s.x=s.x*sf+0.5;s.y=s.y*sf+0.5;s.fwhm*=sf;}
    float rSh=(float)rShift, gSh=(float)gShift, bSh=(float)bShift;
    double sumR=0,sumG=0,sumB=0; int count=0;
    for(const auto& st:stars){
        int cx=(int)std::round(st.x), cy=(int)std::round(st.y);
        int rad=std::max(2,(int)std::ceil(st.fwhm*1.5));
        if(cx-rad<0||cx+rad>=w||cy-rad<0||cy+rad>=h) continue;
        double sR=0,sG=0,sB=0; bool sat=false;
        for(int dy=-rad;dy<=rad&&!sat;++dy) for(int dx=-rad;dx<=rad;++dx){
            if(dx*dx+dy*dy>rad*rad) continue;
            size_t idx=static_cast<size_t>(cy+dy)*w+(cx+dx);
            float pR=rD[idx],pG=gD[idx],pB=bD[idx];
            if(pR>0.95f||pG>0.95f||pB>0.95f){sat=true;break;}
            sR+=std::max(0.0f,pR-rSh); sG+=std::max(0.0f,pG-gSh); sB+=std::max(0.0f,pB-bSh);
        }
        if(!sat&&sR>1e-4&&sG>1e-4&&sB>1e-4){sumR+=sR/sG;sumG+=1.0;sumB+=sB/sG;++count;}
    }
    if(count<3) return false;
    double mRG=sumR/sumG, mBG=sumB/sumG;
    gScale=1.0; rScale=(mRG>1e-6)?(1.0/mRG):1.0; bScale=(mBG>1e-6)?(1.0/mBG):1.0;
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// computePhotometricCalibration
// ─────────────────────────────────────────────────────────────────────────────

bool ColorCalibrationAlgorithm::computePhotometricCalibration(RGBImagePtr src,
                                                               double& rShift, double& gShift, double& bShift,
                                                               double& rScale, double& gScale, double& bScale,
                                                               std::string& infoMsg,
                                                               const std::string& catalog,
                                                               const std::string& catalogPath,
                                                               double matchRadiusArcsec,
                                                               int maxCatalogStars,
                                                               int maxImgStars,
                                                               double minMag,
                                                               double maxMag,
                                                               std::vector<PCCStarMatch>* starMatches) {
    if (!src) {
        infoMsg = "Invalid RGB image.";
        return false;
    }

    ImageMetadata meta = src->metadata();
    if (!meta.wcsSolved) {
        infoMsg = "Image is not platesolved. Please run Platesolving first.";
        return false;
    }

    computeBackgroundOffsets(src, rShift, gShift, bShift);

    int w = src->width();
    int h = src->height();
    auto lum = std::make_shared<GrayscaleImage>(w, h);
    const float* rData = src->r()->buffer()->data();
    const float* gData = src->g()->buffer()->data();
    const float* bData = src->b()->buffer()->data();
    float* lumData = lum->buffer()->data();

    size_t numPixels = static_cast<size_t>(w) * h;
    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < numPixels; ++i) {
        lumData[i] = 0.2126f * rData[i] + 0.7152f * gData[i] + 0.0722f * bData[i];
    }

    GrayscaleImagePtr lumProc = lum;
    double scaleFactor = 1.0;
    if (w > 2000 || h > 2000) {
        scaleFactor = 2.0;
        lumProc = downsample2x(lum);
    }

    std::vector<Star> imgStars = StarFinder::findStars(lumProc, maxImgStars, 5.0, "adaptive", 8, 1.5, 0.85, maxImgStars / 2);
    if (imgStars.empty()) {
        infoMsg = "No stars detected in target image.";
        return false;
    }

    if (scaleFactor > 1.0) {
        for (auto& st : imgStars) {
            st.x = st.x * scaleFactor + 0.5;
            st.y = st.y * scaleFactor + 0.5;
            st.fwhm *= scaleFactor;
        }
    }

    double centerRa = meta.wcsRaCenter, centerDec = meta.wcsDecCenter;
    pixelToSky(w / 2.0, h / 2.0, meta, w, h, centerRa, centerDec);

    double radiusDeg = (std::max(w, h) * (meta.wcsPixelScale > 0 ? meta.wcsPixelScale : 1.0)) / 3600.0 * 0.7;
    if (radiusDeg < 0.1) radiusDeg = 0.5;

    std::vector<CatalogStar> catStars = fetchCatalogStars(centerRa, centerDec, radiusDeg, catalog, catalogPath, infoMsg, maxCatalogStars, minMag, maxMag);
    if (catStars.empty()) {
        return false;
    }

    // ── Aperture photometry + cross-match ────────────────────────────────────

    struct MatchedStar {
        double obsR    = 0.0;
        double obsG    = 0.0;
        double obsB    = 0.0;
        double catFluxR = 0.0;
        double catFluxG = 0.0;
        double catFluxB = 0.0;
    };

    std::vector<MatchedStar> matched;
    float rShiftF = static_cast<float>(rShift);
    float gShiftF = static_cast<float>(gShift);
    float bShiftF = static_cast<float>(bShift);

    double effectiveMatchArcsec = std::max(45.0, matchRadiusArcsec);
    double matchRadiusDeg = effectiveMatchArcsec / 3600.0;

    for (const auto& st : imgStars) {
        double starRa = 0.0, starDec = 0.0;
        if (!pixelToSky(st.x, st.y, meta, w, h, starRa, starDec)) continue;

        double minDist = matchRadiusDeg;
        const CatalogStar* bestCat = nullptr;

        for (const auto& cat : catStars) {
            double dRa = (cat.ra - starRa) * std::cos(starDec * 3.141592653589793 / 180.0);
            double dDec = cat.dec - starDec;
            double dist = std::sqrt(dRa * dRa + dDec * dDec);
            if (dist < minDist) {
                minDist = dist;
                bestCat = &cat;
            }
        }

        if (bestCat) {
            int cx = static_cast<int>(std::round(st.x));
            int cy = static_cast<int>(std::round(st.y));
            int rad = std::max(2, static_cast<int>(std::ceil(st.fwhm * 1.5)));

            if (cx - rad < 0 || cx + rad >= w || cy - rad < 0 || cy + rad >= h) continue;

            double sumR = 0.0, sumG = 0.0, sumB = 0.0;
            bool saturated = false;

            for (int dy = -rad; dy <= rad; ++dy) {
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (dx * dx + dy * dy > rad * rad) continue;
                    size_t idx = static_cast<size_t>(cy + dy) * w + (cx + dx);

                    float pR = rData[idx];
                    float pG = gData[idx];
                    float pB = bData[idx];

                    if (pR > 0.95f || pG > 0.95f || pB > 0.95f) {
                        saturated = true;
                        break;
                    }

                    sumR += std::max(0.0f, pR - rShiftF);
                    sumG += std::max(0.0f, pG - gShiftF);
                    sumB += std::max(0.0f, pB - bShiftF);
                }
                if (saturated) break;
            }

            if (!saturated && sumR > 1e-4 && sumG > 1e-4 && sumB > 1e-4) {
                double catG  = std::pow(10.0, -0.4 * bestCat->gMag);
                double catBP = (bestCat->bpMag != 0.0) ? std::pow(10.0, -0.4 * bestCat->bpMag) : catG;
                double catRP = (bestCat->rpMag != 0.0) ? std::pow(10.0, -0.4 * bestCat->rpMag) : catG;

                MatchedStar ms;
                ms.obsR     = sumR;
                ms.obsG     = sumG;
                ms.obsB     = sumB;
                ms.catFluxR = catRP;
                ms.catFluxG = catG;
                ms.catFluxB = catBP;
                matched.push_back(ms);
            }
        }
    }

    if (matched.size() < 5) {
        infoMsg = "Matched only " + std::to_string(matched.size()) + " stars out of "
                + std::to_string(catStars.size()) + " catalog stars. Requires at least 5.";
        return false;
    }

    // ── Ratio-space weighted least squares with first-order color term ────────
    //
    // For each matched star i with SNR weight w_i = obsG_i:
    //
    //   obsRG_i  ≈  (a0_R + a1_R * colorIdx_i) * catRG_i
    //   obsBG_i  ≈  (a0_B + a1_B * colorIdx_i) * catBG_i
    //
    // where colorIdx_i = BP_mag - RP_mag  (positive for blue stars)
    //
    // Expanding:  obsRG_i = a0_R * catRG_i + a1_R * (colorIdx_i * catRG_i)
    //
    // This is a 2-parameter weighted regression per channel (no intercept):
    //   basis vectors: [catRG,  colorIdx * catRG]
    //   solution via 2x2 normal equations: (Xᵀ W X) a = Xᵀ W y
    //
    // a1 ≠ 0 means the scale factor varies with stellar temperature — this is
    // exactly the color transform error that a simple single-gain fit cannot capture.
    //
    // SNR weighting: w_i = obsG_i  (∝ photon count, hence ∝ SNR²) ensures
    // bright well-measured stars dominate the fit.
    //
    // Sigma clipping: up to 5 iterations, rejecting >2.5σ weighted residuals
    // independently for the R/G and B/G channels.
    // ─────────────────────────────────────────────────────────────────────────

    struct RatioEntry {
        double obsRG;     // observed R/G flux ratio
        double obsBG;     // observed B/G flux ratio
        double catRG;     // catalog RP/G flux ratio
        double catBG;     // catalog BP/G flux ratio
        double colorIdx;  // BP_mag − RP_mag  (positive = bluer star)
        double weight;    // SNR proxy = observed G flux
        bool   active;    // survives sigma clipping
    };

    std::vector<RatioEntry> entries;
    entries.reserve(matched.size());

    for (const auto& ms : matched) {
        if (ms.catFluxG < 1e-20 || ms.obsG < 1e-6) continue;

        RatioEntry e;
        e.obsRG   = ms.obsR / ms.obsG;
        e.obsBG   = ms.obsB / ms.obsG;
        e.catRG   = ms.catFluxR / ms.catFluxG;
        e.catBG   = ms.catFluxB / ms.catFluxG;

        // Color index in magnitude units: BP_mag − RP_mag
        // Falls back to 0 if either band is missing (no color correction for that star)
        bool hasBP = (ms.catFluxB > 1e-20);
        bool hasRP = (ms.catFluxR > 1e-20);
        if (hasBP && hasRP) {
            double bpMag = -2.5 * std::log10(ms.catFluxB);
            double rpMag = -2.5 * std::log10(ms.catFluxR);
            e.colorIdx = bpMag - rpMag;
        } else {
            e.colorIdx = 0.0;
        }

        e.weight = ms.obsG;   // weight ∝ SNR²
        e.active = true;
        entries.push_back(e);
    }

    if (entries.size() < 5) {
        infoMsg = "Too few valid ratio entries for regression.";
        return false;
    }

    // ── 2-parameter weighted regression (no intercept) ───────────────────────
    // Fits:  y_i = p0 * x0_i + p1 * x1_i
    // Normal equations: [A00 A01] [p0]   [b0]
    //                   [A01 A11] [p1] = [b1]
    auto fitWeighted2 = [](const std::vector<RatioEntry>& ents,
                            auto getX0, auto getX1, auto getY,
                            double& p0, double& p1) -> bool {
        double A00 = 0, A01 = 0, A11 = 0, b0 = 0, b1 = 0;
        for (const auto& e : ents) {
            if (!e.active) continue;
            double w  = e.weight;
            double x0 = getX0(e);
            double x1 = getX1(e);
            double y  = getY(e);
            A00 += w * x0 * x0;
            A01 += w * x0 * x1;
            A11 += w * x1 * x1;
            b0  += w * x0 * y;
            b1  += w * x1 * y;
        }
        double det = A00 * A11 - A01 * A01;
        if (std::abs(det) < 1e-20) return false;
        p0 = ( A11 * b0 - A01 * b1) / det;
        p1 = (-A01 * b0 + A00 * b1) / det;
        return true;
    };

    // ── Weighted residual RMS ─────────────────────────────────────────────────
    auto residualRMS = [](const std::vector<RatioEntry>& ents,
                           auto getX0, auto getX1, auto getY,
                           double p0, double p1) -> double {
        double sumW = 0, sumWR2 = 0;
        for (const auto& e : ents) {
            if (!e.active) continue;
            double pred  = p0 * getX0(e) + p1 * getX1(e);
            double resid = getY(e) - pred;
            sumW   += e.weight;
            sumWR2 += e.weight * resid * resid;
        }
        return (sumW > 1e-12) ? std::sqrt(sumWR2 / sumW) : 0.0;
    };

    // ── Iterative sigma-clipping fit ─────────────────────────────────────────
    auto fitWithSigmaClip = [&](auto getX0, auto getX1, auto getY,
                                 double& p0, double& p1) -> bool {
        const int    maxIter     = 5;
        const double sigmaThresh = 2.5;

        if (!fitWeighted2(entries, getX0, getX1, getY, p0, p1)) return false;

        for (int iter = 0; iter < maxIter; ++iter) {
            double rms = residualRMS(entries, getX0, getX1, getY, p0, p1);
            if (rms < 1e-12) break;

            int rejected = 0;
            for (auto& e : entries) {
                if (!e.active) continue;
                double pred  = p0 * getX0(e) + p1 * getX1(e);
                double resid = std::abs(getY(e) - pred);
                if (resid > sigmaThresh * rms) {
                    e.active = false;
                    ++rejected;
                }
            }
            if (rejected == 0) break;

            // Ensure minimum survivors before re-fitting
            size_t nActive = std::count_if(entries.begin(), entries.end(),
                                           [](const RatioEntry& e){ return e.active; });
            if (nActive < 5) {
                // Too aggressive — restore all and accept previous fit
                for (auto& e : entries) e.active = true;
                fitWeighted2(entries, getX0, getX1, getY, p0, p1);
                break;
            }

            if (!fitWeighted2(entries, getX0, getX1, getY, p0, p1)) {
                for (auto& e : entries) e.active = true;
                fitWeighted2(entries, getX0, getX1, getY, p0, p1);
                break;
            }
        }
        return true;
    };

    // ── Fit R/G channel ───────────────────────────────────────────────────────
    // basis: [catRG,  colorIdx * catRG]   y: obsRG
    double a0_R = 1.0, a1_R = 0.0;
    {
        auto x0 = [](const RatioEntry& e) { return e.catRG; };
        auto x1 = [](const RatioEntry& e) { return e.colorIdx * e.catRG; };
        auto y  = [](const RatioEntry& e) { return e.obsRG; };
        if (!fitWithSigmaClip(x0, x1, y, a0_R, a1_R)) {
            infoMsg = "R/G regression failed (degenerate system — check catalog magnitudes).";
            return false;
        }
    }
    size_t activeR = std::count_if(entries.begin(), entries.end(),
                                    [](const RatioEntry& e){ return e.active; });

    // Reset active flags — B/G sigma clipping runs independently
    for (auto& e : entries) e.active = true;

    // ── Fit B/G channel ───────────────────────────────────────────────────────
    double a0_B = 1.0, a1_B = 0.0;
    {
        auto x0 = [](const RatioEntry& e) { return e.catBG; };
        auto x1 = [](const RatioEntry& e) { return e.colorIdx * e.catBG; };
        auto y  = [](const RatioEntry& e) { return e.obsBG; };
        if (!fitWithSigmaClip(x0, x1, y, a0_B, a1_B)) {
            infoMsg = "B/G regression failed (degenerate system — check catalog magnitudes).";
            return false;
        }
    }
    size_t activeB = std::count_if(entries.begin(), entries.end(),
                                    [](const RatioEntry& e){ return e.active; });

    // ── Evaluate scales at the median color index ─────────────────────────────
    // Using the population median BP-RP avoids bias from outlier spectral types.
    // This represents the "neutral" star the calibration targets.
    std::vector<double> allColors;
    allColors.reserve(entries.size());
    for (const auto& e : entries) allColors.push_back(e.colorIdx);
    std::sort(allColors.begin(), allColors.end());
    double medianColor = allColors[allColors.size() / 2];

    // Scale factor at median color:  obsRG = kR * catRG  →  kR = a0_R + a1_R * medianColor
    // To calibrate: we want obs/kR = cat  →  multiply channel by 1/kR
    double kR = a0_R + a1_R * medianColor;
    double kB = a0_B + a1_B * medianColor;

    gScale = 1.0;
    rScale = (std::abs(kR) > 1e-6) ? (1.0 / kR) : 1.0;
    bScale = (std::abs(kB) > 1e-6) ? (1.0 / kB) : 1.0;

    // ── Populate scatter-plot data ────────────────────────────────────────────
    // Store the color-term-corrected model prediction alongside the observed
    // ratio so the scatter plot shows the residual after color correction.
    if (starMatches) {
        starMatches->clear();
        for (const auto& ms : matched) {
            if (ms.catFluxG < 1e-20 || ms.obsG < 1e-6) continue;

            bool hasBP = (ms.catFluxB > 1e-20);
            bool hasRP = (ms.catFluxR > 1e-20);
            double ci = 0.0;
            if (hasBP && hasRP) {
                ci = (-2.5 * std::log10(ms.catFluxB)) - (-2.5 * std::log10(ms.catFluxR));
            }

            double kR_i = a0_R + a1_R * ci;  // per-star model prediction scale
            double kB_i = a0_B + a1_B * ci;

            PCCStarMatch sm;
            sm.obsRG   = ms.obsR / ms.obsG;
            sm.obsBG   = ms.obsB / ms.obsG;
            // Color-corrected model prediction: what our model says obs SHOULD be
            // A tight scatter around the 45° line here means the color term works
            sm.catRG   = ms.catFluxR / ms.catFluxG * kR_i;
            sm.catBG   = ms.catFluxB / ms.catFluxG * kB_i;
            sm.catGMag = (ms.catFluxG > 1e-20) ? (-2.5 * std::log10(ms.catFluxG)) : 0.0;
            starMatches->push_back(sm);
        }
    }

    infoMsg = "Photometric calibration solved: "
            + std::to_string(matched.size()) + " stars matched, "
            + std::to_string(activeR) + "/" + std::to_string(activeB)
            + " survived R/B sigma clipping. "
            + "Color terms: dR/G=" + std::to_string(a1_R).substr(0, 7)
            + " dB/G=" + std::to_string(a1_B).substr(0, 7)
            + " (median BP-RP=" + std::to_string(medianColor).substr(0, 5) + ").";
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// computeSpectralCalibration (SPCC)
// ─────────────────────────────────────────────────────────────────────────────

static double getSensorQEProfile(const std::string& sensor, double lambdaNm) {
    if (sensor == "imx294") {
        double mu = 535.0, sig = 85.0;
        return 0.82 * std::exp(-0.5 * std::pow((lambdaNm - mu)/sig, 2));
    } else if (sensor == "kaf8300") {
        double mu = 550.0, sig = 70.0;
        return 0.58 * std::exp(-0.5 * std::pow((lambdaNm - mu)/sig, 2));
    } else if (sensor == "flat") {
        return 1.0;
    }
    // Default: imx571 (BSI CMOS)
    double mu = 530.0, sig = 95.0;
    return 0.90 * std::exp(-0.5 * std::pow((lambdaNm - mu)/sig, 2));
}

static double getFilterTransmissionProfile(const std::string& filter, int channel, double lambdaNm) {
    if (filter == "astrodon_lrgb") {
        if (channel == 0) return (lambdaNm >= 595.0 && lambdaNm <= 710.0) ? 0.96 : 0.0;
        if (channel == 1) return (lambdaNm >= 495.0 && lambdaNm <= 575.0) ? 0.95 : 0.0;
        if (channel == 2) return (lambdaNm >= 390.0 && lambdaNm <= 510.0) ? 0.95 : 0.0;
    } else if (filter == "optolong_lrgb") {
        if (channel == 0) return (lambdaNm >= 605.0 && lambdaNm <= 700.0) ? 0.92 : 0.0;
        if (channel == 1) return (lambdaNm >= 500.0 && lambdaNm <= 570.0) ? 0.93 : 0.0;
        if (channel == 2) return (lambdaNm >= 400.0 && lambdaNm <= 500.0) ? 0.93 : 0.0;
    } else if (filter == "zwo_lrgb") {
        if (channel == 0) return (lambdaNm >= 600.0 && lambdaNm <= 700.0) ? 0.90 : 0.0;
        if (channel == 1) return (lambdaNm >= 500.0 && lambdaNm <= 580.0) ? 0.90 : 0.0;
        if (channel == 2) return (lambdaNm >= 400.0 && lambdaNm <= 510.0) ? 0.90 : 0.0;
    } else if (filter == "antlia_lrgb") {
        if (channel == 0) return (lambdaNm >= 600.0 && lambdaNm <= 710.0) ? 0.95 : 0.0;
        if (channel == 1) return (lambdaNm >= 500.0 && lambdaNm <= 580.0) ? 0.95 : 0.0;
        if (channel == 2) return (lambdaNm >= 400.0 && lambdaNm <= 505.0) ? 0.95 : 0.0;
    } else if (filter == "boxcar") {
        if (channel == 0) return (lambdaNm >= 600.0 && lambdaNm <= 700.0) ? 1.0 : 0.0;
        if (channel == 1) return (lambdaNm >= 500.0 && lambdaNm <= 600.0) ? 1.0 : 0.0;
        if (channel == 2) return (lambdaNm >= 400.0 && lambdaNm <= 500.0) ? 1.0 : 0.0;
    }
    // Default: baader_lrgb
    if (channel == 0) return (lambdaNm >= 590.0 && lambdaNm <= 690.0) ? 0.95 : 0.0;
    if (channel == 1) return (lambdaNm >= 490.0 && lambdaNm <= 580.0) ? 0.95 : 0.0;
    if (channel == 2) return (lambdaNm >= 400.0 && lambdaNm <= 510.0) ? 0.95 : 0.0;
    return 0.0;
}

static double getWhiteReferenceSedProfile(const std::string& whiteRef, double lambdaNm) {
    if (whiteRef == "g2v") {
        double T = 5778.0;
        double lamM = lambdaNm * 1e-9;
        return 1.0 / (std::pow(lamM, 5) * (std::exp(1.438777e-2 / (lamM * T)) - 1.0));
    } else if (whiteRef == "equal_energy") {
        return 1.0;
    }
    // Default: avg_spiral
    double T = 5500.0;
    double lamM = lambdaNm * 1e-9;
    return 1.0 / (std::pow(lamM, 5) * (std::exp(1.438777e-2 / (lamM * T)) - 1.0));
}

static double planckSedProfile(double lambdaNm, double tempK) {
    double lamM = lambdaNm * 1e-9;
    return 1.0 / (std::pow(lamM, 5) * (std::exp(1.438777e-2 / (lamM * tempK)) - 1.0));
}

bool ColorCalibrationAlgorithm::computeSpectralCalibration(RGBImagePtr src,
                                                            double& rShift, double& gShift, double& bShift,
                                                            double& rScale, double& gScale, double& bScale,
                                                            std::string& infoMsg,
                                                            const std::string& catalog,
                                                            double matchRadiusArcsec,
                                                            int maxCatalogStars,
                                                            int maxImgStars,
                                                            double minMag,
                                                            double maxMag,
                                                            const std::string& sensorProfile,
                                                            const std::string& filterProfile,
                                                            const std::string& whiteRefProfile,
                                                            std::vector<PCCStarMatch>* starMatches) {
    if (!src) {
        infoMsg = "Invalid RGB image.";
        return false;
    }

    ImageMetadata meta = src->metadata();
    if (!meta.wcsSolved) {
        infoMsg = "Image is not platesolved. Please run Platesolving first.";
        return false;
    }

    computeBackgroundOffsets(src, rShift, gShift, bShift);

    int w = src->width();
    int h = src->height();
    auto lum = std::make_shared<GrayscaleImage>(w, h);
    const float* rData = src->r()->buffer()->data();
    const float* gData = src->g()->buffer()->data();
    const float* bData = src->b()->buffer()->data();
    float* lumData = lum->buffer()->data();

    size_t numPixels = static_cast<size_t>(w) * h;
    #pragma omp parallel for schedule(static)
    for (size_t i = 0; i < numPixels; ++i) {
        lumData[i] = 0.2126f * rData[i] + 0.7152f * gData[i] + 0.0722f * bData[i];
    }

    GrayscaleImagePtr lumProc = lum;
    double scaleFactor = 1.0;
    if (w > 2000 || h > 2000) {
        scaleFactor = 2.0;
        lumProc = downsample2x(lum);
    }

    std::vector<Star> imgStars = StarFinder::findStars(lumProc, maxImgStars, 5.0, "adaptive", 8, 1.5, 0.85, maxImgStars / 2);
    if (imgStars.empty()) {
        infoMsg = "No stars detected in target image.";
        return false;
    }

    if (scaleFactor > 1.0) {
        for (auto& st : imgStars) {
            st.x = st.x * scaleFactor + 0.5;
            st.y = st.y * scaleFactor + 0.5;
            st.fwhm *= scaleFactor;
        }
    }

    double centerRa = meta.wcsRaCenter, centerDec = meta.wcsDecCenter;
    pixelToSky(w / 2.0, h / 2.0, meta, w, h, centerRa, centerDec);

    double radiusDeg = (std::max(w, h) * (meta.wcsPixelScale > 0 ? meta.wcsPixelScale : 1.0)) / 3600.0 * 0.7;
    if (radiusDeg < 0.1) radiusDeg = 0.5;

    std::vector<CatalogStar> catStars = fetchCatalogStars(centerRa, centerDec, radiusDeg, catalog, "", infoMsg, maxCatalogStars, minMag, maxMag);
    if (catStars.empty()) {
        return false;
    }

    // Integrate White Reference SED across response curves
    double whiteIntR = 0.0, whiteIntG = 0.0, whiteIntB = 0.0;
    for (double lam = 380.0; lam <= 750.0; lam += 2.0) {
        double qe = getSensorQEProfile(sensorProfile, lam);
        double wSed = getWhiteReferenceSedProfile(whiteRefProfile, lam);
        double tR = getFilterTransmissionProfile(filterProfile, 0, lam);
        double tG = getFilterTransmissionProfile(filterProfile, 1, lam);
        double tB = getFilterTransmissionProfile(filterProfile, 2, lam);
        whiteIntR += wSed * qe * tR;
        whiteIntG += wSed * qe * tG;
        whiteIntB += wSed * qe * tB;
    }
    if (whiteIntG <= 1e-12) whiteIntG = 1.0;
    if (whiteIntR <= 1e-12) whiteIntR = 1.0;
    if (whiteIntB <= 1e-12) whiteIntB = 1.0;

    double whiteNormR = whiteIntR / whiteIntG;
    double whiteNormB = whiteIntB / whiteIntG;

    // Cross-match image stars with catalog stars & calculate synthetic SED integrals
    struct SpccMatch {
        double obsR = 0.0;
        double obsG = 0.0;
        double obsB = 0.0;
        double synR = 0.0;
        double synG = 0.0;
        double synB = 0.0;
        double catGMag = 0.0;
    };

    std::vector<SpccMatch> matches;
    float rShiftF = static_cast<float>(rShift);
    float gShiftF = static_cast<float>(gShift);
    float bShiftF = static_cast<float>(bShift);

    double matchRadiusDeg = std::max(45.0, matchRadiusArcsec) / 3600.0;

    for (const auto& st : imgStars) {
        double starRa = 0.0, starDec = 0.0;
        if (!pixelToSky(st.x, st.y, meta, w, h, starRa, starDec)) continue;

        double minDist = matchRadiusDeg;
        const CatalogStar* bestCat = nullptr;

        for (const auto& cat : catStars) {
            double dRa = (cat.ra - starRa) * std::cos(starDec * 3.141592653589793 / 180.0);
            double dDec = cat.dec - starDec;
            double dist = std::sqrt(dRa * dRa + dDec * dDec);
            if (dist < minDist) {
                minDist = dist;
                bestCat = &cat;
            }
        }

        if (bestCat) {
            int cx = static_cast<int>(std::round(st.x));
            int cy = static_cast<int>(std::round(st.y));
            int rad = std::max(2, static_cast<int>(std::ceil(st.fwhm * 1.5)));

            if (cx - rad < 0 || cx + rad >= w || cy - rad < 0 || cy + rad >= h) continue;

            double sumR = 0.0, sumG = 0.0, sumB = 0.0;
            bool saturated = false;

            for (int dy = -rad; dy <= rad; ++dy) {
                for (int dx = -rad; dx <= rad; ++dx) {
                    if (dx * dx + dy * dy > rad * rad) continue;
                    size_t idx = static_cast<size_t>(cy + dy) * w + (cx + dx);

                    float pR = rData[idx];
                    float pG = gData[idx];
                    float pB = bData[idx];

                    if (pR > 0.95f || pG > 0.95f || pB > 0.95f) {
                        saturated = true;
                        break;
                    }

                    sumR += std::max(0.0f, pR - rShiftF);
                    sumG += std::max(0.0f, pG - gShiftF);
                    sumB += std::max(0.0f, pB - bShiftF);
                }
                if (saturated) break;
            }

            if (saturated || sumG < 1e-5 || sumR < 1e-5 || sumB < 1e-5) continue;

            // Compute synthetic flux for star using sensor QE + filter transmission.
            // Prefer real Gaia DR3 XP sampled spectrum when available (from Siril local/remote catalog);
            // fall back to Ballesteros/Planck blackbody SED for legacy VizieR broadband magnitudes.
            double synIntR = 0.0, synIntG = 0.0, synIntB = 0.0;
            if (bestCat->hasXpSpectrum()) {
                for (double lam = 380.0; lam <= 750.0; lam += 2.0) {
                    int idx = static_cast<int>(std::round((lam - SirilCatalogReader::XP_LAMBDA_START_NM) /
                                                          SirilCatalogReader::XP_LAMBDA_STEP_NM));
                    if (idx < 0 || idx >= SirilCatalogReader::XP_NUM_SAMPLES) continue;
                    double qe = getSensorQEProfile(sensorProfile, lam);
                    double sSed = static_cast<double>(bestCat->xpSpectrum[static_cast<size_t>(idx)]);
                    synIntR += sSed * qe * getFilterTransmissionProfile(filterProfile, 0, lam);
                    synIntG += sSed * qe * getFilterTransmissionProfile(filterProfile, 1, lam);
                    synIntB += sSed * qe * getFilterTransmissionProfile(filterProfile, 2, lam);
                }
            } else {
                double colorIdx = bestCat->bpMag - bestCat->rpMag;
                double teff = 4600.0 / (0.92 * colorIdx + 1.70) + 3000.0;
                teff = std::clamp(teff, 2500.0, 30000.0);
                for (double lam = 380.0; lam <= 750.0; lam += 2.0) {
                    double qe = getSensorQEProfile(sensorProfile, lam);
                    double sSed = planckSedProfile(lam, teff);
                    synIntR += sSed * qe * getFilterTransmissionProfile(filterProfile, 0, lam);
                    synIntG += sSed * qe * getFilterTransmissionProfile(filterProfile, 1, lam);
                    synIntB += sSed * qe * getFilterTransmissionProfile(filterProfile, 2, lam);
                }
            }
            // Real Gaia DR3 XP spectra are in physical W/m^2/nm (~1e-19 to 1e-13),
            // so only reject truly zero/non-positive integrals before taking ratios.
            if (synIntG <= 1e-35 || synIntR <= 1e-35 || synIntB <= 1e-35) continue;

            SpccMatch m;
            m.obsR = sumR;
            m.obsG = sumG;
            m.obsB = sumB;
            m.synR = (synIntR / synIntG) / whiteNormR;
            m.synB = (synIntB / synIntG) / whiteNormB;
            m.synG = 1.0;
            m.catGMag = bestCat->gMag;
            matches.push_back(m);
        }
    }

    if (matches.size() < 3) {
        infoMsg = "Insufficient matching unsaturated stars found for Spectral calibration (" + std::to_string(matches.size()) + " matched).";
        return false;
    }

    // Compute channel scale factors via robust median ratios
    std::vector<double> rScaleRatios, bScaleRatios;
    rScaleRatios.reserve(matches.size());
    bScaleRatios.reserve(matches.size());

    for (const auto& m : matches) {
        double obsRatioR = m.obsR / m.obsG;
        double obsRatioB = m.obsB / m.obsG;
        if (m.synR > 1e-6 && obsRatioR > 1e-6) {
            rScaleRatios.push_back(m.synR / obsRatioR);
        }
        if (m.synB > 1e-6 && obsRatioB > 1e-6) {
            bScaleRatios.push_back(m.synB / obsRatioB);
        }
    }

    if (rScaleRatios.empty() || bScaleRatios.empty()) {
        infoMsg = "Failed to calculate Spectral calibration channel gains.";
        return false;
    }

    std::sort(rScaleRatios.begin(), rScaleRatios.end());
    std::sort(bScaleRatios.begin(), bScaleRatios.end());

    rScale = rScaleRatios[rScaleRatios.size() / 2];
    gScale = 1.0;
    bScale = bScaleRatios[bScaleRatios.size() / 2];

    if (starMatches) {
        starMatches->clear();
        for (const auto& m : matches) {
            PCCStarMatch sm;
            sm.obsRG = m.obsR / m.obsG;
            sm.obsBG = m.obsB / m.obsG;
            sm.catRG = m.synR;
            sm.catBG = m.synB;
            sm.catGMag = m.catGMag;
            starMatches->push_back(sm);
        }
    }

    infoMsg = "Spectral calibration solved: " + std::to_string(matches.size()) + " stars matched using Sensor: " + sensorProfile + ", Filter: " + filterProfile + ", WhiteRef: " + whiteRefProfile + ".";
    return true;
}

// ─────────────────────────────────────────────────────────────────────────────
// execute()
// ─────────────────────────────────────────────────────────────────────────────

void ColorCalibrationAlgorithm::execute(WorkspaceRegistry& workspace,
                                         const std::map<std::string, std::string>& config,
                                         ProgressCallback progress) {
    auto getString = [&](const std::string& key, const std::string& defVal) {
        auto it = config.find(key);
        return (it != config.end()) ? it->second : defVal;
    };

    auto getDouble = [&](const std::string& key, double defVal) {
        auto it = config.find(key);
        if (it != config.end()) {
            try { return std::stod(it->second); } catch (...) {}
        }
        return defVal;
    };

    auto getInt = [&](const std::string& key, int defVal) {
        auto it = config.find(key);
        if (it != config.end()) {
            try { return std::stoi(it->second); } catch (...) {}
        }
        return defVal;
    };

    auto getBool = [&](const std::string& key, bool defVal) {
        auto it = config.find(key);
        if (it != config.end()) {
            return (it->second == "true" || it->second == "1");
        }
        return defVal;
    };

    std::string inputName = getString("target", "");
    if (inputName.empty() || !workspace.contains(inputName)) {
        throw std::runtime_error("Color Calibration: Target image '" + inputName + "' not found in workspace.");
    }

    std::string mode = getString("mode", "automatic");
    std::string outputName = getString("output_name", inputName);

    WorkspaceElement elem = workspace.getElement(inputName);
    if (!std::holds_alternative<RGBImagePtr>(elem)) {
        throw std::runtime_error("Color Calibration requires a 3-channel RGB image.");
    }

    RGBImagePtr src = std::get<RGBImagePtr>(elem);

    double rShift = 0.0, gShift = 0.0, bShift = 0.0;
    double rScale = 1.0, gScale = 1.0, bScale = 1.0;
    double targetBg = getBool("preserve_bg", true) ? -1.0 : 0.0; // sentinel; handled below

    if (mode == "automatic") {
        double minSnr = getDouble("min_snr", 5.0);
        int maxStars  = getInt("max_stars", 500);
        if (!computeAutomaticCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, "median", "star_average", minSnr, maxStars)) {
            throw std::runtime_error("Automatic Color Calibration failed.");
        }
    } else if (mode == "photometric") {
        std::string catalog     = getString("catalog", "gaia_dr3");
        std::string catalogPath = getString("catalog_path", "");
        double matchRadius      = getDouble("match_radius", 5.0);
        int maxCatStars         = getInt("max_catalog_stars", 2000);
        int maxImgStars         = getInt("max_img_stars", 2000);
        double minMag           = getDouble("min_mag", 8.0);
        double maxMag           = getDouble("max_mag", 16.0);
        std::string infoMsg;
        if (!computePhotometricCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg, catalog, catalogPath, matchRadius, maxCatStars, maxImgStars, minMag, maxMag)) {
            throw std::runtime_error("Photometric Color Calibration failed: " + infoMsg);
        }
    } else if (mode == "spectral") {
        std::string catalog     = getString("catalog", "gaia_dr3");
        double matchRadius      = getDouble("match_radius", 5.0);
        int maxCatStars         = getInt("max_catalog_stars", 2000);
        int maxImgStars         = getInt("max_img_stars", 2000);
        double minMag           = getDouble("min_mag", 8.0);
        double maxMag           = getDouble("max_mag", 16.0);
        std::string sensor      = getString("sensor_profile", "imx571");
        std::string filter      = getString("filter_profile", "baader_lrgb");
        std::string whiteRef    = getString("white_ref_profile", "avg_spiral");
        std::string infoMsg;
        if (!computeSpectralCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, infoMsg, catalog, matchRadius, maxCatStars, maxImgStars, minMag, maxMag, sensor, filter, whiteRef)) {
            throw std::runtime_error("Spectral Color Calibration failed: " + infoMsg);
        }
    } else if (mode == "manual") {
        rShift = getDouble("r_shift", 0.0);
        gShift = getDouble("g_shift", 0.0);
        bShift = getDouble("b_shift", 0.0);
        rScale = getDouble("r_scale", 1.0);
        gScale = getDouble("g_scale", 1.0);
        bScale = getDouble("b_scale", 1.0);
    } else {
        throw std::runtime_error("Unknown Color Calibration mode: " + mode);
    }

    // Apply calibration: if preserve_bg was requested, use the average background as targetBg
    double bgTarget = (targetBg < 0.0) ? ((rShift + gShift + bShift) / 3.0) : 0.0;
    Logger::info("ColorCalibration", QString("Applying %1 calibration to '%2': shifts=(R=%3, G=%4, B=%5), scales=(R=%6, G=%7, B=%8), targetBg=%9")
                 .arg(QString::fromStdString(mode), QString::fromStdString(inputName))
                 .arg(rShift, 0, 'f', 6).arg(gShift, 0, 'f', 6).arg(bShift, 0, 'f', 6)
                 .arg(rScale, 0, 'f', 4).arg(gScale, 0, 'f', 4).arg(bScale, 0, 'f', 4)
                 .arg(bgTarget, 0, 'f', 6));
    RGBImagePtr calibrated = applyCalibration(src, rShift, gShift, bShift, rScale, gScale, bScale, bgTarget);

    if (progress) progress(100);

    workspace.registerElement(outputName, calibrated);
}

} // namespace blastro
