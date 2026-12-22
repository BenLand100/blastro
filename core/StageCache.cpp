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

#include "core/StageCache.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <cctype>

namespace blastro {

namespace {

QJsonObject serializeFrameMetadata(const FrameMetadata& meta, bool includeStars) {
    QJsonObject obj;
    obj["registered"] = meta.registered;
    obj["dx"] = meta.dx;
    obj["dy"] = meta.dy;
    obj["theta"] = meta.theta;

    QJsonArray tf;
    for (double v : meta.transform) {
        tf.append(v);
    }
    obj["transform"] = tf;

    obj["starCount"] = meta.starCount;
    obj["fwhm"] = meta.fwhm;
    obj["snr"] = meta.snr;
    obj["skyBackground"] = meta.skyBackground;
    obj["dateObs"] = QString::fromStdString(meta.dateObs);
    obj["sourceWidth"] = meta.sourceWidth;
    obj["sourceHeight"] = meta.sourceHeight;

    QJsonObject baseObj;
    baseObj["exposureTime"] = meta.baseMetadata.exposureTime;
    baseObj["wcsSolved"] = meta.baseMetadata.wcsSolved;
    baseObj["wcsRaCenter"] = meta.baseMetadata.wcsRaCenter;
    baseObj["wcsDecCenter"] = meta.baseMetadata.wcsDecCenter;
    baseObj["wcsPixelScale"] = meta.baseMetadata.wcsPixelScale;
    baseObj["wcsRotation"] = meta.baseMetadata.wcsRotation;
    QJsonObject kwObj;
    for (const auto& kv : meta.baseMetadata.fitsKeywords) {
        kwObj[QString::fromStdString(kv.first)] = QString::fromStdString(kv.second);
    }
    baseObj["fitsKeywords"] = kwObj;
    obj["baseMetadata"] = baseObj;

    if (includeStars && !meta.stars.empty()) {
        QJsonArray starsArr;
        for (const auto& st : meta.stars) {
            QJsonArray s;
            s.append(st.x);
            s.append(st.y);
            s.append(st.fwhm);
            s.append(st.peak);
            s.append(st.background);
            s.append(st.eccentricity);
            s.append(st.snr);
            starsArr.append(s);
        }
        obj["stars"] = starsArr;
    }
    return obj;
}

FrameMetadata deserializeFrameMetadata(const QJsonObject& obj) {
    FrameMetadata meta;
    meta.registered = obj.value("registered").toBool(false);
    meta.dx = obj.value("dx").toDouble(0.0);
    meta.dy = obj.value("dy").toDouble(0.0);
    meta.theta = obj.value("theta").toDouble(0.0);

    QJsonArray tf = obj.value("transform").toArray();
    if (tf.size() == 6) {
        for (int i = 0; i < 6; ++i) {
            meta.transform[i] = tf[i].toDouble();
        }
    }

    meta.starCount = obj.value("starCount").toInt(0);
    meta.fwhm = obj.value("fwhm").toDouble(0.0);
    meta.snr = obj.value("snr").toDouble(0.0);
    meta.skyBackground = obj.value("skyBackground").toDouble(0.0);
    meta.dateObs = obj.value("dateObs").toString().toStdString();
    meta.sourceWidth = obj.value("sourceWidth").toInt(0);
    meta.sourceHeight = obj.value("sourceHeight").toInt(0);

    QJsonObject baseObj = obj.value("baseMetadata").toObject();
    meta.baseMetadata.exposureTime = baseObj.value("exposureTime").toDouble(0.0);
    meta.baseMetadata.wcsSolved = baseObj.value("wcsSolved").toBool(false);
    meta.baseMetadata.wcsRaCenter = baseObj.value("wcsRaCenter").toDouble(0.0);
    meta.baseMetadata.wcsDecCenter = baseObj.value("wcsDecCenter").toDouble(0.0);
    meta.baseMetadata.wcsPixelScale = baseObj.value("wcsPixelScale").toDouble(0.0);
    meta.baseMetadata.wcsRotation = baseObj.value("wcsRotation").toDouble(0.0);
    QJsonObject kwObj = baseObj.value("fitsKeywords").toObject();
    for (auto it = kwObj.begin(); it != kwObj.end(); ++it) {
        meta.baseMetadata.fitsKeywords[it.key().toStdString()] = it.value().toString().toStdString();
    }

    if (obj.contains("stars") && obj["stars"].isArray()) {
        QJsonArray starsArr = obj["stars"].toArray();
        meta.stars.reserve(starsArr.size());
        for (const auto& v : starsArr) {
            QJsonArray s = v.toArray();
            if (s.size() >= 7) {
                Star st;
                st.x = s[0].toDouble();
                st.y = s[1].toDouble();
                st.fwhm = s[2].toDouble();
                st.peak = s[3].toDouble();
                st.background = s[4].toDouble();
                st.eccentricity = s[5].toDouble();
                st.snr = s[6].toDouble();
                meta.stars.push_back(st);
            }
        }
    }
    return meta;
}

bool writeJsonAtomic(const QString& path, const QJsonObject& root) {
    QFileInfo fi(path);
    QDir().mkpath(fi.absolutePath());
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly)) {
        return false;
    }
    QJsonDocument doc(root);
    if (f.write(doc.toJson(QJsonDocument::Compact)) == -1) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

} // namespace

std::string StageCache::sanitizeKey(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '-' || c == '.') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) out = "default";
    return out;
}

std::string StageCache::stageDir(const std::string& processDir, const std::string& stageKey) {
    QDir base(QString::fromStdString(processDir));
    QString cacheRoot = base.filePath("cache");
    return QDir::cleanPath(QDir(cacheRoot).filePath(QString::fromStdString(sanitizeKey(stageKey)))).toStdString();
}

std::string StageCache::fileSignature(const std::string& filepath) {
    QFileInfo fi(QString::fromStdString(filepath));
    if (!fi.exists()) {
        return "MISSING|" + filepath;
    }
    QString canonical = fi.canonicalFilePath();
    if (canonical.isEmpty()) {
        canonical = fi.absoluteFilePath();
    }
    qint64 sz = fi.size();
    qint64 mtime = fi.lastModified().toMSecsSinceEpoch();
    return QString("%1|%2|%3").arg(canonical).arg(sz).arg(mtime).toStdString();
}

std::string StageCache::computeFingerprint(const std::string& stageName,
                                           const std::vector<std::string>& inputSignatures,
                                           const std::map<std::string, std::string>& params) {
    QCryptographicHash hash(QCryptographicHash::Sha256);
    auto addField = [&](const std::string& s) {
        hash.addData(QByteArray::fromRawData(s.data(), static_cast<qsizetype>(s.size())));
        hash.addData(QByteArray::fromRawData("\n", 1));
    };
    addField("v=" + std::to_string(kManifestVersion));
    addField("stage=" + stageName);
    addField("inputs=" + std::to_string(inputSignatures.size()));
    for (const auto& sig : inputSignatures) {
        addField(sig);
    }
    addField("params=" + std::to_string(params.size()));
    for (const auto& kv : params) {
        addField(kv.first + "=" + kv.second);
    }
    return hash.result().toHex().toStdString();
}

bool StageCache::saveBatchManifest(const std::string& stageDirectory,
                                   const std::string& stageName,
                                   const std::string& fingerprint,
                                   const ImageBatchPtr& batch,
                                   bool includeStars) {
    if (!batch || stageDirectory.empty()) return false;

    QJsonObject root;
    root["version"] = kManifestVersion;
    root["stage"] = QString::fromStdString(stageName);
    root["fingerprint"] = QString::fromStdString(fingerprint);

    QJsonArray framesArr;
    int count = batch->count();
    for (int i = 0; i < count; ++i) {
        QJsonObject entry;
        entry["name"] = QString::fromStdString(batch->frameName(i));
        entry["filepath"] = QString::fromStdString(batch->frameFilepath(i));
        entry["selected"] = batch->isFrameSelected(i);
        entry["metadata"] = serializeFrameMetadata(batch->frameMetadata(i), includeStars);
        framesArr.append(entry);
    }
    root["frames"] = framesArr;

    QString manifestPath = QDir(QString::fromStdString(stageDirectory)).filePath("cache_manifest.json");
    return writeJsonAtomic(manifestPath, root);
}

bool StageCache::loadBatchManifest(const std::string& stageDirectory,
                                   const std::string& expectedFingerprint,
                                   std::vector<CachedFrameEntry>& outEntries,
                                   bool verifyFilesExist) {
    outEntries.clear();
    if (stageDirectory.empty()) return false;

    QString manifestPath = QDir(QString::fromStdString(stageDirectory)).filePath("cache_manifest.json");
    QFile f(manifestPath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();
    if (doc.isNull() || !doc.isObject()) {
        return false;
    }

    QJsonObject root = doc.object();
    if (root.value("version").toInt(0) != kManifestVersion) {
        return false;
    }
    if (root.value("fingerprint").toString().toStdString() != expectedFingerprint) {
        return false;
    }

    QJsonArray framesArr = root.value("frames").toArray();
    if (framesArr.isEmpty()) {
        return false;
    }

    outEntries.reserve(framesArr.size());
    for (const auto& v : framesArr) {
        if (!v.isObject()) return false;
        QJsonObject obj = v.toObject();
        CachedFrameEntry e;
        e.name = obj.value("name").toString().toStdString();
        e.filepath = obj.value("filepath").toString().toStdString();
        e.selected = obj.value("selected").toBool(true);
        e.metadata = deserializeFrameMetadata(obj.value("metadata").toObject());

        if (verifyFilesExist) {
            if (e.filepath.empty()) return false;
            QFileInfo fi(QString::fromStdString(e.filepath));
            if (!fi.exists() || fi.size() <= 0) {
                outEntries.clear();
                return false;
            }
        }
        outEntries.push_back(std::move(e));
    }

    return true;
}

bool StageCache::saveFileManifest(const std::string& stageDirectory,
                                  const std::string& stageName,
                                  const std::string& fingerprint,
                                  const std::string& outputFilepath) {
    if (stageDirectory.empty() || outputFilepath.empty()) return false;

    QJsonObject root;
    root["version"] = kManifestVersion;
    root["stage"] = QString::fromStdString(stageName);
    root["fingerprint"] = QString::fromStdString(fingerprint);
    root["output_filepath"] = QString::fromStdString(outputFilepath);

    QString manifestPath = QDir(QString::fromStdString(stageDirectory)).filePath("cache_manifest.json");
    return writeJsonAtomic(manifestPath, root);
}

bool StageCache::checkFileManifest(const std::string& stageDirectory,
                                   const std::string& expectedFingerprint,
                                   const std::string& expectedOutputFilepath) {
    if (stageDirectory.empty() || expectedOutputFilepath.empty()) return false;

    QFileInfo outFi(QString::fromStdString(expectedOutputFilepath));
    if (!outFi.exists() || outFi.size() <= 0) {
        return false;
    }

    QString manifestPath = QDir(QString::fromStdString(stageDirectory)).filePath("cache_manifest.json");
    QFile f(manifestPath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }

    QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    f.close();
    if (doc.isNull() || !doc.isObject()) {
        return false;
    }

    QJsonObject root = doc.object();
    if (root.value("version").toInt(0) != kManifestVersion) return false;
    if (root.value("fingerprint").toString().toStdString() != expectedFingerprint) return false;
    return true;
}

bool StageCache::resetStageDir(const std::string& stageDirectory) {
    if (stageDirectory.empty()) return false;
    QDir dir(QString::fromStdString(stageDirectory));
    if (dir.exists()) {
        dir.removeRecursively();
    }
    return QDir().mkpath(QString::fromStdString(stageDirectory));
}

} // namespace blastro
