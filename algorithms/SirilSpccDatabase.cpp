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

#include "algorithms/SirilSpccDatabase.h"
#include "core/Preferences.h"
#include "core/Logger.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <mutex>
#include <numeric>

namespace blastro {

namespace {

std::string toLowerTrimmed(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    std::string out;
    out.reserve(end - start);
    for (size_t i = start; i < end; ++i) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[i]))));
    }
    return out;
}

std::string normalizeKey(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    return out;
}

double wavelengthUnitScaleToNm(const std::string& unitsRaw) {
    std::string u = toLowerTrimmed(unitsRaw);
    if (u == "nm" || u == "nanometer" || u == "nanometers" || u == "nanometre" || u == "nanometres") {
        return 1.0;
    }
    if (u == "angstrom" || u == "angstroms" || u == "a") {
        return 0.1;
    }
    if (u == "micrometer" || u == "micrometers" || u == "micrometre" || u == "micrometres" || u == "um" || u == "micron" || u == "microns") {
        return 1000.0;
    }
    if (u == "m" || u == "meter" || u == "meters" || u == "metre" || u == "metres") {
        return 1e9;
    }
    return 1.0;
}

std::string getFitsKeyword(const ImageMetadata& meta, const std::string& key) {
    auto it = meta.fitsKeywords.find(key);
    if (it == meta.fitsKeywords.end()) return "";
    std::string v = it->second;
    // Strip surrounding quotes/whitespace
    while (!v.empty() && (v.front() == '\'' || v.front() == '"' || std::isspace(static_cast<unsigned char>(v.front())))) {
        v.erase(v.begin());
    }
    while (!v.empty() && (v.back() == '\'' || v.back() == '"' || std::isspace(static_cast<unsigned char>(v.back())))) {
        v.pop_back();
    }
    return v;
}

// Map common astrophotography camera model strings to their Sony/CMOS/CCD sensor chip name
std::string inferSensorChipFromInstrument(const std::string& instrLower) {
    struct Alias { const char* needle; const char* chip; };
    static const Alias kAliases[] = {
        {"2600", "imx571"}, {"qhy268", "imx571"}, {"atr3", "imx571"}, {"poseidon", "imx571"}, {"imx571", "imx571"},
        {"6200", "imx455"}, {"qhy600", "imx455"}, {"zeus", "imx455"}, {"imx455", "imx455"},
        {"533",  "imx533"}, {"ares",   "imx533"}, {"imx533", "imx533"},
        {"294",  "imx294"}, {"imx294", "imx294"},
        {"585",  "imx585"}, {"uranus", "imx585"}, {"imx585", "imx585"},
        {"183",  "imx183"}, {"imx183", "imx183"},
        {"178",  "imx178"}, {"imx178", "imx178"},
        {"071",  "imx071"}, {"imx071", "imx071"},
        {"462",  "imx462"}, {"imx462", "imx462"},
        {"678",  "imx678"}, {"imx678", "imx678"},
        {"676",  "imx676"}, {"imx676", "imx676"},
        {"662",  "imx662"}, {"imx662", "imx662"},
        {"482",  "imx482"}, {"imx482", "imx482"},
        {"410",  "imx410"}, {"2400",   "imx410"}, {"imx410", "imx410"},
        {"224",  "imx224"}, {"imx224", "imx224"},
        {"385",  "imx385"}, {"imx385", "imx385"},
        {"492",  "imx492"}, {"imx492", "imx492"},
        {"1600", "mn34230"}, {"mn34230", "mn34230"},
        {"8300", "kaf8300"},
        {"16200","kaf16200"},
        {"16803","kaf16803"},
        {"seestar s50 pro", "seestar s50 pro"},
        {"seestar s50",     "seestar s50"},
        {"seestar s30",     "seestar s30"}
    };
    for (const auto& a : kAliases) {
        if (instrLower.find(a.needle) != std::string::npos) {
            return a.chip;
        }
    }
    return "";
}

std::mutex s_dbCacheMutex;
std::string s_cachedFolder;
bool s_hasCachedDb = false;
SirilSpccDatabase s_cachedDb;

} // namespace

// ─────────────────────────────────────────────────────────────────────────────
// SpectralCurve
// ─────────────────────────────────────────────────────────────────────────────

void SpectralCurve::sanitize() {
    if (wavelengthsNm.size() != values.size() || wavelengthsNm.empty()) {
        wavelengthsNm.clear();
        values.clear();
        return;
    }

    std::vector<std::pair<double, double>> pts;
    pts.reserve(wavelengthsNm.size());
    for (size_t i = 0; i < wavelengthsNm.size(); ++i) {
        double w = wavelengthsNm[i];
        double v = values[i];
        if (!std::isfinite(w) || !std::isfinite(v) || w <= 0.0) continue;
        pts.emplace_back(w, std::max(0.0, v));
    }

    std::sort(pts.begin(), pts.end(), [](const auto& a, const auto& b) {
        return a.first < b.first;
    });

    wavelengthsNm.clear();
    values.clear();
    wavelengthsNm.reserve(pts.size());
    values.reserve(pts.size());

    for (size_t i = 0; i < pts.size(); ) {
        double w = pts[i].first;
        double sumV = pts[i].second;
        int count = 1;
        size_t j = i + 1;
        while (j < pts.size() && std::abs(pts[j].first - w) < 1e-9) {
            sumV += pts[j].second;
            ++count;
            ++j;
        }
        wavelengthsNm.push_back(w);
        values.push_back(sumV / count);
        i = j;
    }
}

double SpectralCurve::evaluate(double lambdaNm) const {
    if (!isValid()) return 0.0;
    if (lambdaNm < wavelengthsNm.front() || lambdaNm > wavelengthsNm.back()) {
        return 0.0;
    }
    auto it = std::lower_bound(wavelengthsNm.begin(), wavelengthsNm.end(), lambdaNm);
    if (it == wavelengthsNm.begin()) {
        return values.front();
    }
    if (it == wavelengthsNm.end()) {
        return values.back();
    }
    size_t idx = static_cast<size_t>(std::distance(wavelengthsNm.begin(), it));
    double x1 = wavelengthsNm[idx];
    if (std::abs(x1 - lambdaNm) < 1e-12) {
        return values[idx];
    }
    double x0 = wavelengthsNm[idx - 1];
    double y0 = values[idx - 1];
    double y1 = values[idx];
    double t = (lambdaNm - x0) / (x1 - x0);
    return y0 + t * (y1 - y0);
}

double SpectralCurve::effectiveWavelengthNm() const {
    if (!isValid()) return 0.0;
    double num = 0.0;
    double den = 0.0;
    for (size_t i = 1; i < wavelengthsNm.size(); ++i) {
        double dw = wavelengthsNm[i] - wavelengthsNm[i - 1];
        double f0 = values[i - 1];
        double f1 = values[i];
        num += 0.5 * (wavelengthsNm[i - 1] * f0 + wavelengthsNm[i] * f1) * dw;
        den += 0.5 * (f0 + f1) * dw;
    }
    return (den > 1e-18) ? (num / den) : 0.0;
}

double SpectralCurve::peakValue() const {
    double pk = 0.0;
    for (double v : values) {
        if (v > pk) pk = v;
    }
    return pk;
}

// ─────────────────────────────────────────────────────────────────────────────
// SirilSpccDatabase Loading
// ─────────────────────────────────────────────────────────────────────────────

SirilSpccDatabase SirilSpccDatabase::load(const std::string& folder, bool forceReload) {
    std::string targetFolder = folder.empty()
        ? Preferences::instance().getSirilSpccDatabaseFolder()
        : folder;

    std::lock_guard<std::mutex> lock(s_dbCacheMutex);
    if (!forceReload && s_hasCachedDb && s_cachedFolder == targetFolder) {
        return s_cachedDb;
    }

    SirilSpccDatabase db;
    if (!targetFolder.empty() && QDir(QString::fromStdString(targetFolder)).exists()) {
        db.loadFromDirectory(targetFolder);
    }

    s_cachedFolder = targetFolder;
    s_cachedDb = db;
    s_hasCachedDb = true;
    return db;
}

void SirilSpccDatabase::loadFromDirectory(const std::string& rootDir) {
    m_loadedFolder = rootDir;
    m_loadedFileCount = 0;

    std::vector<std::pair<SpccEntryMeta, std::pair<std::string, SpectralCurve>>> oscSensorChannels;

    QDirIterator it(QString::fromStdString(rootDir),
                    QStringList() << "*.json",
                    QDir::Files,
                    QDirIterator::Subdirectories);

    std::vector<std::string> jsonFiles;
    while (it.hasNext()) {
        QString path = it.next();
        QFileInfo fi(path);
        QString fname = fi.fileName().toLower();
        if (fname == "spcc-database-schema.json" || fname.startsWith(".")) {
            continue;
        }
        // Skip hidden directories (e.g. .git, .gitlab) and utils/
        if (path.contains("/.git/") || path.contains("/.gitlab/") || path.contains("/utils/")) {
            continue;
        }
        jsonFiles.push_back(path.toStdString());
    }
    std::sort(jsonFiles.begin(), jsonFiles.end());

    for (const auto& filePath : jsonFiles) {
        parseJsonFile(filePath, oscSensorChannels);
    }

    // Group OSC_SENSOR channels by model name
    std::map<std::string, OscSensorProfile> oscByModel;
    for (auto& item : oscSensorChannels) {
        const SpccEntryMeta& meta = item.first;
        const std::string& ch = item.second.first;
        SpectralCurve& curve = item.second.second;

        std::string key = !meta.model.empty() ? meta.model : meta.name;
        if (key.empty()) continue;

        auto& prof = oscByModel[key];
        if (prof.meta.model.empty()) {
            prof.meta = meta;
            prof.meta.name = key;
        } else {
            prof.meta.isDslr = prof.meta.isDslr || meta.isDslr;
            if (prof.meta.comment.empty() && !meta.comment.empty()) prof.meta.comment = meta.comment;
            if (prof.meta.dataSource.empty() && !meta.dataSource.empty()) prof.meta.dataSource = meta.dataSource;
            if (prof.meta.manufacturer.empty() && !meta.manufacturer.empty()) prof.meta.manufacturer = meta.manufacturer;
            if (prof.meta.dataQualityMarker == 0) prof.meta.dataQualityMarker = meta.dataQualityMarker;
        }

        if (ch == "RED") {
            prof.red = std::move(curve);
        } else if (ch == "GREEN") {
            prof.green = std::move(curve);
        } else if (ch == "BLUE") {
            prof.blue = std::move(curve);
        }
    }

    for (auto& kv : oscByModel) {
        if (kv.second.isValid()) {
            m_oscSensors.push_back(std::move(kv.second));
        }
    }

    // Sort all catalogs deterministically by display name
    std::sort(m_oscSensors.begin(), m_oscSensors.end(), [](const auto& a, const auto& b) {
        return toLowerTrimmed(a.displayName()) < toLowerTrimmed(b.displayName());
    });
    std::sort(m_monoSensors.begin(), m_monoSensors.end(), [](const auto& a, const auto& b) {
        return toLowerTrimmed(a.displayName()) < toLowerTrimmed(b.displayName());
    });
    std::sort(m_monoFilters.begin(), m_monoFilters.end(), [](const auto& a, const auto& b) {
        return toLowerTrimmed(a.displayName()) < toLowerTrimmed(b.displayName());
    });
    std::sort(m_oscFilters.begin(), m_oscFilters.end(), [](const auto& a, const auto& b) {
        // Keep "No filter" first if present
        bool aNone = (normalizeKey(a.displayName()).find("nofilter") != std::string::npos);
        bool bNone = (normalizeKey(b.displayName()).find("nofilter") != std::string::npos);
        if (aNone != bNone) return aNone;
        return toLowerTrimmed(a.displayName()) < toLowerTrimmed(b.displayName());
    });
    std::sort(m_oscLpfs.begin(), m_oscLpfs.end(), [](const auto& a, const auto& b) {
        bool aFull = (normalizeKey(a.displayName()).find("fullspectrum") != std::string::npos);
        bool bFull = (normalizeKey(b.displayName()).find("fullspectrum") != std::string::npos);
        if (aFull != bFull) return aFull;
        return toLowerTrimmed(a.displayName()) < toLowerTrimmed(b.displayName());
    });
    std::sort(m_whiteRefs.begin(), m_whiteRefs.end(), [](const auto& a, const auto& b) {
        auto rank = [](const WhiteRefProfile& w) {
            std::string k = normalizeKey(w.id() + " " + w.displayName());
            if (k.find("avgspiral") != std::string::npos || k.find("averagespiral") != std::string::npos) return 0;
            if (k.find("g2v") != std::string::npos) return 1;
            if (k.find("d65") != std::string::npos) return 2;
            if (k.find("d50") != std::string::npos) return 3;
            return 10;
        };
        int ra = rank(a), rb = rank(b);
        if (ra != rb) return ra < rb;
        return toLowerTrimmed(a.displayName()) < toLowerTrimmed(b.displayName());
    });

    buildMonoFilterSets();

    m_hasSirilData = !m_oscSensors.empty() || !m_monoSensors.empty() ||
                     !m_monoFilters.empty() || !m_oscFilters.empty() || !m_whiteRefs.empty();

    if (m_hasSirilData) {
        Logger::info("SirilSpccDatabase",
                     QString("Loaded Siril SPCC equipment database from '%1' (%2 files: %3 OSC sensors, %4 Mono sensors, %5 OSC filters, %6 OSC LPFs, %7 Mono filters / %8 RGB sets, %9 White Refs). "
                             "Credit: Siril team (https://siril.org, free-astro/siril-spcc-database, GPLv3).")
                         .arg(QString::fromStdString(rootDir))
                         .arg(m_loadedFileCount)
                         .arg(m_oscSensors.size())
                         .arg(m_monoSensors.size())
                         .arg(m_oscFilters.size())
                         .arg(m_oscLpfs.size())
                         .arg(m_monoFilters.size())
                         .arg(m_monoFilterSets.size())
                         .arg(m_whiteRefs.size()));
    }
}

void SirilSpccDatabase::parseJsonFile(
        const std::string& filePath,
        std::vector<std::pair<SpccEntryMeta, std::pair<std::string, SpectralCurve>>>& oscSensorChannels) {
    QFile f(QString::fromStdString(filePath));
    if (!f.open(QIODevice::ReadOnly)) return;

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || doc.isNull()) {
        return;
    }

    QJsonArray arr;
    if (doc.isArray()) {
        arr = doc.array();
    } else if (doc.isObject()) {
        arr.append(doc.object());
    } else {
        return;
    }

    bool parsedAny = false;
    for (const QJsonValue& val : arr) {
        if (!val.isObject()) continue;
        QJsonObject obj = val.toObject();

        std::string type = obj.value("type").toString().trimmed().toUpper().toStdString();
        if (type.empty()) continue;

        QJsonObject wlObj = obj.value("wavelength").toObject();
        QJsonObject valObj = obj.value("values").toObject();
        QJsonArray wlArr = wlObj.value("value").toArray();
        QJsonArray vArr  = valObj.value("value").toArray();
        if (wlArr.size() < 2 || wlArr.size() != vArr.size()) continue;

        double unitScale = wavelengthUnitScaleToNm(wlObj.value("units").toString("nm").toStdString());
        double valRange  = valObj.value("range").toDouble(1.0);
        if (valRange <= 0.0 || !std::isfinite(valRange)) valRange = 1.0;

        SpectralCurve curve;
        curve.wavelengthsNm.reserve(static_cast<size_t>(wlArr.size()));
        curve.values.reserve(static_cast<size_t>(vArr.size()));
        for (int i = 0; i < wlArr.size(); ++i) {
            curve.wavelengthsNm.push_back(wlArr[i].toDouble() * unitScale);
            curve.values.push_back(vArr[i].toDouble() / valRange);
        }
        curve.sanitize();
        if (!curve.isValid()) continue;

        SpccEntryMeta meta;
        meta.model             = obj.value("model").toString().trimmed().toStdString();
        meta.name              = obj.value("name").toString().trimmed().toStdString();
        meta.manufacturer      = obj.value("manufacturer").toString().trimmed().toStdString();
        meta.dataSource        = obj.value("dataSource").toString().trimmed().toStdString();
        meta.comment           = obj.value("comment").toString().trimmed().toStdString();
        meta.dataQualityMarker = obj.value("dataQualityMarker").toInt(0);
        meta.isDslr            = obj.value("is_dslr").toBool(false);
        meta.isBuiltIn         = false;

        std::string channel = obj.value("channel").toString().trimmed().toUpper().toStdString();

        if (type == "OSC_SENSOR") {
            if (channel == "RED" || channel == "GREEN" || channel == "BLUE") {
                oscSensorChannels.emplace_back(std::move(meta), std::make_pair(channel, std::move(curve)));
                parsedAny = true;
            }
        } else if (type == "MONO_SENSOR") {
            MonoSensorProfile p;
            p.meta = std::move(meta);
            p.qe = std::move(curve);
            m_monoSensors.push_back(std::move(p));
            parsedAny = true;
        } else if (type == "MONO_FILTER") {
            MonoFilterProfile p;
            p.meta = std::move(meta);
            p.channel = channel;
            p.transmission = std::move(curve);
            m_monoFilters.push_back(std::move(p));
            parsedAny = true;
        } else if (type == "OSC_FILTER") {
            OscFilterProfile p;
            p.meta = std::move(meta);
            p.isLpf = false;
            p.transmission = std::move(curve);
            m_oscFilters.push_back(std::move(p));
            parsedAny = true;
        } else if (type == "OSC_LPF") {
            OscFilterProfile p;
            p.meta = std::move(meta);
            p.isLpf = true;
            p.transmission = std::move(curve);
            m_oscLpfs.push_back(std::move(p));
            parsedAny = true;
        } else if (type == "WB_REF") {
            WhiteRefProfile p;
            p.meta = std::move(meta);
            p.sed = std::move(curve);
            m_whiteRefs.push_back(std::move(p));
            parsedAny = true;
        }
    }

    if (parsedAny) {
        ++m_loadedFileCount;
    }
}

void SirilSpccDatabase::buildMonoFilterSets() {
    m_monoFilterSets.clear();
    std::map<std::string, MonoFilterSet> byModel;
    for (const auto& f : m_monoFilters) {
        if (f.meta.model.empty()) continue;
        auto& set = byModel[f.meta.model];
        if (set.model.empty()) {
            set.model = f.meta.model;
            set.manufacturer = f.meta.manufacturer;
        }
        if (f.channel == "RED" && set.redFilterId.empty()) {
            set.redFilterId = f.id();
        } else if (f.channel == "GREEN" && set.greenFilterId.empty()) {
            set.greenFilterId = f.id();
        } else if (f.channel == "BLUE" && set.blueFilterId.empty()) {
            set.blueFilterId = f.id();
        }
    }
    for (auto& kv : byModel) {
        if (kv.second.isComplete()) {
            m_monoFilterSets.push_back(std::move(kv.second));
        }
    }
    std::sort(m_monoFilterSets.begin(), m_monoFilterSets.end(), [](const auto& a, const auto& b) {
        return toLowerTrimmed(a.model) < toLowerTrimmed(b.model);
    });
}

// ─────────────────────────────────────────────────────────────────────────────
// Lookups
// ─────────────────────────────────────────────────────────────────────────────

const OscSensorProfile* SirilSpccDatabase::findOscSensor(const std::string& idOrAlias) const {
    if (idOrAlias.empty() || m_oscSensors.empty()) return nullptr;
    std::string needle = normalizeKey(idOrAlias);
    // 1. Exact normalized match on id / model / name
    for (const auto& s : m_oscSensors) {
        if (normalizeKey(s.id()) == needle || normalizeKey(s.meta.name) == needle) {
            return &s;
        }
    }
    // 2. Substring match on id / model / name (prioritized over comment mentions)
    for (const auto& s : m_oscSensors) {
        std::string hay = normalizeKey(s.id() + " " + s.meta.name);
        if (hay.find(needle) != std::string::npos) {
            return &s;
        }
    }
    // 3. Fallback substring match on comment
    for (const auto& s : m_oscSensors) {
        if (normalizeKey(s.meta.comment).find(needle) != std::string::npos) {
            return &s;
        }
    }
    return nullptr;
}

const MonoSensorProfile* SirilSpccDatabase::findMonoSensor(const std::string& idOrAlias) const {
    if (idOrAlias.empty() || m_monoSensors.empty()) return nullptr;
    std::string needle = normalizeKey(idOrAlias);
    for (const auto& s : m_monoSensors) {
        if (normalizeKey(s.id()) == needle || normalizeKey(s.meta.model) == needle) {
            return &s;
        }
    }
    // 2. Substring match on id / model (handles "imx571" -> "Sony IMX411/455/461/533/571", "kaf8300" -> "KAF-8300")
    for (const auto& s : m_monoSensors) {
        std::string hay = normalizeKey(s.id() + " " + s.meta.model);
        if (hay.find(needle) != std::string::npos) {
            return &s;
        }
    }
    // 3. Handle "imx571" specifically matching "imx411455461533571"
    if (needle.rfind("imx", 0) == 0 && needle.size() > 3) {
        std::string numPart = needle.substr(3);
        for (const auto& s : m_monoSensors) {
            std::string hay = normalizeKey(s.id());
            if (hay.find("imx") != std::string::npos && hay.find(numPart) != std::string::npos) {
                return &s;
            }
        }
    }
    // 4. Fallback substring match on comment
    for (const auto& s : m_monoSensors) {
        if (normalizeKey(s.meta.comment).find(needle) != std::string::npos) {
            return &s;
        }
    }
    return nullptr;
}

const OscFilterProfile* SirilSpccDatabase::findOscFilter(const std::string& idOrAlias) const {
    if (idOrAlias.empty() || m_oscFilters.empty()) return nullptr;
    std::string needle = normalizeKey(idOrAlias);
    if (needle == "none" || needle == "nofilter" || needle == "clear") {
        for (const auto& f : m_oscFilters) {
            if (normalizeKey(f.displayName()).find("nofilter") != std::string::npos) return &f;
        }
        return nullptr;
    }
    for (const auto& f : m_oscFilters) {
        if (normalizeKey(f.id()) == needle || normalizeKey(f.meta.model) == needle) {
            return &f;
        }
    }
    for (const auto& f : m_oscFilters) {
        std::string hay = normalizeKey(f.id() + " " + f.meta.model + " " + f.meta.manufacturer);
        if (hay.find(needle) != std::string::npos) {
            return &f;
        }
    }
    return nullptr;
}

const OscFilterProfile* SirilSpccDatabase::findOscLpf(const std::string& idOrAlias) const {
    if (idOrAlias.empty() || m_oscLpfs.empty()) return nullptr;
    std::string needle = normalizeKey(idOrAlias);
    if (needle == "none" || needle == "fullspectrum") {
        for (const auto& f : m_oscLpfs) {
            if (normalizeKey(f.displayName()).find("fullspectrum") != std::string::npos) return &f;
        }
        return nullptr;
    }
    for (const auto& f : m_oscLpfs) {
        if (normalizeKey(f.id()) == needle || normalizeKey(f.meta.model) == needle) {
            return &f;
        }
    }
    for (const auto& f : m_oscLpfs) {
        std::string hay = normalizeKey(f.id() + " " + f.meta.model);
        if (hay.find(needle) != std::string::npos) {
            return &f;
        }
    }
    return nullptr;
}

const MonoFilterProfile* SirilSpccDatabase::findMonoFilter(const std::string& idOrAlias,
                                                           const std::string& preferredChannel) const {
    if (idOrAlias.empty() || m_monoFilters.empty()) return nullptr;
    std::string needle = normalizeKey(idOrAlias);
    std::string chUpper = preferredChannel;
    std::transform(chUpper.begin(), chUpper.end(), chUpper.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

    // 1. Exact name match (respecting channel if given)
    for (const auto& f : m_monoFilters) {
        if (!chUpper.empty() && f.channel != chUpper) continue;
        if (normalizeKey(f.id()) == needle) return &f;
    }
    // 2. Exact model + channel match
    if (!chUpper.empty()) {
        for (const auto& f : m_monoFilters) {
            if (f.channel == chUpper && normalizeKey(f.meta.model) == needle) return &f;
        }
    }
    // 3. Substring match on model/name with channel
    for (const auto& f : m_monoFilters) {
        if (!chUpper.empty() && f.channel != chUpper) continue;
        std::string hay = normalizeKey(f.id() + " " + f.meta.model);
        if (hay.find(needle) != std::string::npos) return &f;
    }
    return nullptr;
}

const MonoFilterSet* SirilSpccDatabase::findMonoFilterSet(const std::string& modelOrAlias) const {
    if (modelOrAlias.empty() || m_monoFilterSets.empty()) return nullptr;
    std::string needle = normalizeKey(modelOrAlias);

    // Map legacy BLastro IDs to Siril filter set keywords
    if (needle == "baaderlrgb") needle = "baader";
    else if (needle == "astrodonlrgb") needle = "astrodon";
    else if (needle == "optolonglrgb") needle = "optolong";
    else if (needle == "zwolrgb") needle = "zwo";
    else if (needle == "antlialrgb") needle = "antlia";

    for (const auto& s : m_monoFilterSets) {
        if (normalizeKey(s.model) == needle) return &s;
    }
    for (const auto& s : m_monoFilterSets) {
        if (normalizeKey(s.model).find(needle) != std::string::npos) return &s;
    }
    return nullptr;
}

const WhiteRefProfile* SirilSpccDatabase::findWhiteRef(const std::string& idOrAlias) const {
    if (idOrAlias.empty() || m_whiteRefs.empty()) return nullptr;
    std::string needle = normalizeKey(idOrAlias);

    // Legacy BLastro aliases
    if (needle == "avgspiral" || needle == "averagespiral" || needle == "averagespiralgalaxy") {
        for (const auto& w : m_whiteRefs) {
            std::string k = normalizeKey(w.id() + " " + w.displayName());
            if (k.find("avgspiral") != std::string::npos || k.find("averagespiral") != std::string::npos) {
                return &w;
            }
        }
    } else if (needle == "g2v") {
        for (const auto& w : m_whiteRefs) {
            std::string k = normalizeKey(w.id() + " " + w.displayName());
            if (k.find("g2v") != std::string::npos) return &w;
        }
    } else if (needle == "equalenergy") {
        for (const auto& w : m_whiteRefs) {
            std::string k = normalizeKey(w.id() + " " + w.displayName());
            if (k == "e" || k.find("illuminante") != std::string::npos || k.find("stdillume") != std::string::npos) {
                return &w;
            }
        }
    }

    for (const auto& w : m_whiteRefs) {
        if (normalizeKey(w.id()) == needle || normalizeKey(w.displayName()) == needle) {
            return &w;
        }
    }
    for (const auto& w : m_whiteRefs) {
        std::string hay = normalizeKey(w.id() + " " + w.displayName());
        if (hay.find(needle) != std::string::npos) return &w;
    }
    return nullptr;
}

// ─────────────────────────────────────────────────────────────────────────────
// FITS Metadata -> Equipment Auto-Matching
// ─────────────────────────────────────────────────────────────────────────────

SpccEquipmentMatch SirilSpccDatabase::matchFromMetadata(const ImageMetadata& meta) const {
    SpccEquipmentMatch res;

    std::string instr  = getFitsKeyword(meta, "INSTRUME");
    if (instr.empty()) instr = getFitsKeyword(meta, "CAMERA");
    std::string filter = getFitsKeyword(meta, "FILTER");
    std::string bayer  = getFitsKeyword(meta, "BAYERPAT");

    std::string instrLower  = toLowerTrimmed(instr);
    std::string filterLower = toLowerTrimmed(filter);

    // Determine OSC vs Mono
    bool looksMono = false;
    bool looksOsc  = false;
    if (!bayer.empty()) looksOsc = true;
    if (instrLower.find("osc") != std::string::npos ||
        instrLower.find("mc") != std::string::npos ||
        instrLower.find("color") != std::string::npos ||
        instrLower.find("colour") != std::string::npos ||
        instrLower.find("canon") != std::string::npos ||
        instrLower.find("nikon") != std::string::npos ||
        instrLower.find("sony a") != std::string::npos ||
        instrLower.find("fujifilm") != std::string::npos ||
        instrLower.find("seestar") != std::string::npos) {
        looksOsc = true;
    }
    if (instrLower.find("mono") != std::string::npos ||
        instrLower.find("mm") != std::string::npos) {
        looksMono = true;
    }
    if (looksMono && !looksOsc) {
        res.mode = "mono";
    } else {
        res.mode = "osc";
    }

    std::string chipHint = inferSensorChipFromInstrument(instrLower);
    std::vector<std::string> reasons;
    if (!instr.empty()) reasons.push_back("INSTRUME='" + instr + "'");
    if (!filter.empty()) reasons.push_back("FILTER='" + filter + "'");
    if (!bayer.empty()) reasons.push_back("BAYERPAT='" + bayer + "'");

    if (res.mode == "osc") {
        // Match OSC sensor
        const OscSensorProfile* matchedSensor = nullptr;
        if (!instr.empty()) matchedSensor = findOscSensor(instr);
        if (!matchedSensor && !chipHint.empty()) matchedSensor = findOscSensor(chipHint);
        // Pixel size heuristic for Sony IMX571/533/455 (3.76 um) when INSTRUME is generic ("ZWO CCD OSC")
        if (!matchedSensor && !m_oscSensors.empty()) {
            std::string pixSz = getFitsKeyword(meta, "XPIXSZ");
            if (!pixSz.empty()) {
                try {
                    double px = std::stod(pixSz);
                    if (std::abs(px - 3.76) < 0.05) {
                        matchedSensor = findOscSensor("imx571");
                        if (matchedSensor) reasons.push_back("XPIXSZ=3.76um -> Sony IMX571");
                    } else if (std::abs(px - 4.63) < 0.05) {
                        matchedSensor = findOscSensor("imx294");
                        if (matchedSensor) reasons.push_back("XPIXSZ=4.63um -> Sony IMX294");
                    } else if (std::abs(px - 2.90) < 0.05) {
                        matchedSensor = findOscSensor("imx585");
                        if (matchedSensor) reasons.push_back("XPIXSZ=2.90um -> Sony IMX585");
                    }
                } catch (...) {}
            }
        }
        if (matchedSensor) {
            res.sensorId = matchedSensor->id();
            if (matchedSensor->meta.isDslr) {
                if (instrLower.find("canon") != std::string::npos) {
                    if (auto* lpf = findOscLpf("Canon")) res.oscLpfId = lpf->id();
                } else if (instrLower.find("nikon") != std::string::npos) {
                    if (auto* lpf = findOscLpf(instr)) res.oscLpfId = lpf->id();
                }
            }
        } else if (!m_oscSensors.empty()) {
            if (auto* def = findOscSensor("imx571")) res.sensorId = def->id();
            else res.sensorId = m_oscSensors.front().id();
        } else {
            res.sensorId = "imx571";
        }

        // Match OSC filter
        if (!filter.empty()) {
            if (auto* f = findOscFilter(filter)) {
                res.oscFilterId = f->id();
            }
        }
        if (res.oscFilterId.empty()) {
            if (auto* uv = findOscFilter("UV/IR")) res.oscFilterId = uv->id();
            else if (auto* nof = findOscFilter("No filter")) res.oscFilterId = nof->id();
        }
    } else {
        // Match Mono sensor
        const MonoSensorProfile* matchedSensor = nullptr;
        if (!instr.empty()) matchedSensor = findMonoSensor(instr);
        if (!matchedSensor && !chipHint.empty()) matchedSensor = findMonoSensor(chipHint);
        if (matchedSensor) {
            res.sensorId = matchedSensor->id();
        } else if (!m_monoSensors.empty()) {
            if (auto* def = findMonoSensor("imx571")) res.sensorId = def->id();
            else res.sensorId = m_monoSensors.front().id();
        } else {
            res.sensorId = "imx571";
        }

        // Match Mono filter set
        const MonoFilterSet* matchedSet = nullptr;
        if (!filter.empty()) matchedSet = findMonoFilterSet(filter);
        if (!matchedSet && !m_monoFilterSets.empty()) {
            matchedSet = findMonoFilterSet("baader");
            if (!matchedSet) matchedSet = &m_monoFilterSets.front();
        }
        if (matchedSet) {
            res.monoFilterSetModel = matchedSet->model;
            res.monoRFilterId = matchedSet->redFilterId;
            res.monoGFilterId = matchedSet->greenFilterId;
            res.monoBFilterId = matchedSet->blueFilterId;
        } else {
            res.monoFilterSetModel = "baader_lrgb";
        }
    }

    if (!reasons.empty()) {
        for (size_t i = 0; i < reasons.size(); ++i) {
            if (i > 0) res.matchReason += ", ";
            res.matchReason += reasons[i];
        }
    } else {
        res.matchReason = "Default equipment profile (no FITS instrument/filter tags)";
    }

    return res;
}

// ─────────────────────────────────────────────────────────────────────────────
// Built-in Analytic Fallbacks (when Siril SPCC DB is not installed)
// ─────────────────────────────────────────────────────────────────────────────

SpectralCurve SirilSpccDatabase::makeFlatCurve(double value) {
    SpectralCurve c;
    c.wavelengthsNm = {300.0, 1100.0};
    c.values = {value, value};
    return c;
}

SpectralCurve SirilSpccDatabase::makeAnalyticMonoSensor(const std::string& legacyId) {
    std::string k = normalizeKey(legacyId);
    if (k == "flat") return makeFlatCurve(1.0);

    double peak = 0.90, mu = 530.0, sig = 95.0; // imx571 default
    if (k == "imx294") {
        peak = 0.82; mu = 535.0; sig = 85.0;
    } else if (k == "kaf8300") {
        peak = 0.58; mu = 550.0; sig = 70.0;
    }

    SpectralCurve c;
    for (double lam = 336.0; lam <= 1020.0; lam += 2.0) {
        c.wavelengthsNm.push_back(lam);
        c.values.push_back(peak * std::exp(-0.5 * std::pow((lam - mu) / sig, 2.0)));
    }
    return c;
}

SpectralCurve SirilSpccDatabase::makeAnalyticOscSensorChannel(const std::string& legacyId, int channel) {
    // Approximate BSI CMOS Bayer CFA response if Siril DB is unavailable
    SpectralCurve monoQe = makeAnalyticMonoSensor(legacyId);
    double mu = 530.0, sig = 45.0;
    if (channel == 0) { mu = 615.0; sig = 45.0; }       // Red Bayer
    else if (channel == 1) { mu = 535.0; sig = 48.0; }  // Green Bayer
    else { mu = 460.0; sig = 38.0; }                    // Blue Bayer

    SpectralCurve c;
    for (double lam = 336.0; lam <= 1020.0; lam += 2.0) {
        double qe = monoQe.evaluate(lam);
        double cfa = std::exp(-0.5 * std::pow((lam - mu) / sig, 2.0));
        c.wavelengthsNm.push_back(lam);
        c.values.push_back(qe * cfa);
    }
    return c;
}

SpectralCurve SirilSpccDatabase::makeAnalyticMonoFilter(const std::string& legacyId, int channel) {
    std::string k = normalizeKey(legacyId);
    double lo = 590.0, hi = 690.0, tr = 0.95; // baader_lrgb default
    if (k == "astrodonlrgb") {
        if (channel == 0) { lo = 595.0; hi = 710.0; tr = 0.96; }
        else if (channel == 1) { lo = 495.0; hi = 575.0; tr = 0.95; }
        else { lo = 390.0; hi = 510.0; tr = 0.95; }
    } else if (k == "optolonglrgb") {
        if (channel == 0) { lo = 605.0; hi = 700.0; tr = 0.92; }
        else if (channel == 1) { lo = 500.0; hi = 570.0; tr = 0.93; }
        else { lo = 400.0; hi = 500.0; tr = 0.93; }
    } else if (k == "zwolrgb") {
        if (channel == 0) { lo = 600.0; hi = 700.0; tr = 0.90; }
        else if (channel == 1) { lo = 500.0; hi = 580.0; tr = 0.90; }
        else { lo = 400.0; hi = 510.0; tr = 0.90; }
    } else if (k == "antlialrgb") {
        if (channel == 0) { lo = 600.0; hi = 710.0; tr = 0.95; }
        else if (channel == 1) { lo = 500.0; hi = 580.0; tr = 0.95; }
        else { lo = 400.0; hi = 505.0; tr = 0.95; }
    } else if (k == "boxcar") {
        if (channel == 0) { lo = 600.0; hi = 700.0; tr = 1.0; }
        else if (channel == 1) { lo = 500.0; hi = 600.0; tr = 1.0; }
        else { lo = 400.0; hi = 500.0; tr = 1.0; }
    } else {
        if (channel == 0) { lo = 590.0; hi = 690.0; tr = 0.95; }
        else if (channel == 1) { lo = 490.0; hi = 580.0; tr = 0.95; }
        else { lo = 400.0; hi = 510.0; tr = 0.95; }
    }

    SpectralCurve c;
    for (double lam = 336.0; lam <= 1020.0; lam += 2.0) {
        c.wavelengthsNm.push_back(lam);
        c.values.push_back((lam >= lo && lam <= hi) ? tr : 0.0);
    }
    return c;
}

SpectralCurve SirilSpccDatabase::makeAnalyticWhiteRef(const std::string& legacyId) {
    std::string k = normalizeKey(legacyId);
    if (k == "equalenergy") {
        return makeFlatCurve(1.0);
    }
    double T = (k == "g2v") ? 5778.0 : 5500.0;
    SpectralCurve c;
    double maxVal = 0.0;
    for (double lam = 336.0; lam <= 1020.0; lam += 2.0) {
        double lamM = lam * 1e-9;
        double val = 1.0 / (std::pow(lamM, 5.0) * (std::exp(1.438777e-2 / (lamM * T)) - 1.0));
        c.wavelengthsNm.push_back(lam);
        c.values.push_back(val);
        if (val > maxVal) maxVal = val;
    }
    if (maxVal > 0.0) {
        for (double& v : c.values) v /= maxVal;
    }
    return c;
}

} // namespace blastro
