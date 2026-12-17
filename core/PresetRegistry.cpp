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

#include "core/PresetRegistry.h"
#include "core/Logger.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>
#include <algorithm>

namespace blastro {

QJsonObject PresetEntry::toJson() const {
    QJsonObject obj;
    obj["target_type"] = QString::fromStdString(targetType);
    obj["target_id"]   = QString::fromStdString(targetId);
    obj["name"]        = QString::fromStdString(name);

    QJsonObject paramsObj;
    for (const auto& kv : params) {
        paramsObj[QString::fromStdString(kv.first)] = QString::fromStdString(kv.second);
    }
    obj["params"] = paramsObj;

    if (!state.isEmpty()) {
        obj["state"] = state;
    }
    return obj;
}

std::optional<PresetEntry> PresetEntry::fromJson(const QJsonObject& obj, PresetScope scope) {
    QString tType = obj["target_type"].toString().trimmed();
    QString tId   = obj["target_id"].toString().trimmed();
    QString name  = obj["name"].toString().trimmed();
    if (tType.isEmpty() || tId.isEmpty() || name.isEmpty()) {
        return std::nullopt;
    }

    PresetEntry e;
    e.targetType = tType.toStdString();
    e.targetId   = tId.toStdString();
    e.name       = name.toStdString();
    e.scope      = scope;

    QJsonObject paramsObj = obj["params"].toObject();
    for (auto it = paramsObj.begin(); it != paramsObj.end(); ++it) {
        if (it.value().isString()) {
            e.params[it.key().toStdString()] = it.value().toString().toStdString();
        } else if (it.value().isBool()) {
            e.params[it.key().toStdString()] = it.value().toBool() ? "true" : "false";
        } else if (it.value().isDouble()) {
            e.params[it.key().toStdString()] = QString::number(it.value().toDouble(), 'g', 12).toStdString();
        }
    }

    if (obj.contains("state") && obj["state"].isObject()) {
        e.state = obj["state"].toObject();
    }
    return e;
}

PresetRegistry& PresetRegistry::instance() {
    static PresetRegistry s_inst;
    return s_inst;
}

PresetRegistry::PresetRegistry() {
    m_globalPath = defaultGlobalPresetsPath();
    loadGlobalPresets(m_globalPath);
}

QString PresetRegistry::defaultGlobalPresetsPath() {
    QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (cfgDir.isEmpty()) {
        cfgDir = QDir::homePath() + "/.config/BLastro";
    }
    return QDir(cfgDir).filePath("presets.json");
}

std::string PresetRegistry::canonicalTargetId(const std::string& targetType, const std::string& targetId) {
    if (targetType == "algorithm" && targetId == "Color Calibration") {
        return "ColorCalibration";
    }
    return targetId;
}

bool PresetRegistry::loadGlobalPresets(const QString& path) {
    QString targetPath = path.isEmpty() ? m_globalPath : path;
    if (targetPath.isEmpty()) targetPath = defaultGlobalPresetsPath();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_globalPath = targetPath;
        m_globalPresets.clear();
    }

    QFile f(targetPath);
    if (!f.exists()) {
        return true; // Fresh install — no presets file yet
    }
    if (!f.open(QIODevice::ReadOnly)) {
        Logger::warning("Presets", QString("Could not open presets file: %1").arg(targetPath));
        return false;
    }

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        Logger::warning("Presets", QString("Invalid JSON in presets file %1: %2").arg(targetPath, err.errorString()));
        return false;
    }

    QJsonArray arr = doc.object()["presets"].toArray();
    std::vector<PresetEntry> loaded;
    for (const auto& val : arr) {
        if (!val.isObject()) continue;
        auto entry = PresetEntry::fromJson(val.toObject(), PresetScope::Global);
        if (entry) {
            entry->targetId = canonicalTargetId(entry->targetType, entry->targetId);
            loaded.push_back(std::move(*entry));
        }
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_globalPresets = std::move(loaded);
    }

    emit presetsChanged("", "");
    return true;
}

bool PresetRegistry::saveGlobalPresets(const QString& path) const {
    QString targetPath;
    QJsonArray arr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        targetPath = path.isEmpty() ? m_globalPath : path;
        if (targetPath.isEmpty()) targetPath = defaultGlobalPresetsPath();
        for (const auto& p : m_globalPresets) {
            arr.append(p.toJson());
        }
    }

    QFileInfo fi(targetPath);
    QDir().mkpath(fi.absolutePath());

    QJsonObject root;
    root["schema_version"] = 1;
    root["presets"] = arr;

    QFile f(targetPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        Logger::error("Presets", QString("Failed to write presets file: %1").arg(targetPath));
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

std::vector<PresetEntry> PresetRegistry::presetsForTarget(const std::string& targetType,
                                                          const std::string& targetId) const {
    std::string canonId = canonicalTargetId(targetType, targetId);
    std::vector<PresetEntry> out;
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& p : m_projectPresets) {
        if (p.targetType == targetType && p.targetId == canonId) {
            out.push_back(p);
        }
    }
    for (const auto& p : m_globalPresets) {
        if (p.targetType == targetType && p.targetId == canonId) {
            out.push_back(p);
        }
    }
    return out;
}

std::vector<PresetEntry> PresetRegistry::allPresets(std::optional<PresetScope> scopeFilter) const {
    std::vector<PresetEntry> out;
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!scopeFilter || *scopeFilter == PresetScope::Project) {
        out.insert(out.end(), m_projectPresets.begin(), m_projectPresets.end());
    }
    if (!scopeFilter || *scopeFilter == PresetScope::Global) {
        out.insert(out.end(), m_globalPresets.begin(), m_globalPresets.end());
    }
    return out;
}

std::optional<PresetEntry> PresetRegistry::findPreset(const std::string& targetType,
                                                      const std::string& targetId,
                                                      const std::string& name,
                                                      std::optional<PresetScope> scopeFilter) const {
    std::string canonId = canonicalTargetId(targetType, targetId);
    std::lock_guard<std::mutex> lock(m_mutex);
    if (!scopeFilter || *scopeFilter == PresetScope::Project) {
        for (const auto& p : m_projectPresets) {
            if (p.targetType == targetType && p.targetId == canonId && p.name == name) {
                return p;
            }
        }
    }
    if (!scopeFilter || *scopeFilter == PresetScope::Global) {
        for (const auto& p : m_globalPresets) {
            if (p.targetType == targetType && p.targetId == canonId && p.name == name) {
                return p;
            }
        }
    }
    return std::nullopt;
}

void PresetRegistry::savePreset(const PresetEntry& entry, bool autoPersistGlobal) {
    PresetEntry norm = entry;
    norm.targetId = canonicalTargetId(norm.targetType, norm.targetId);

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& list = (norm.scope == PresetScope::Project) ? m_projectPresets : m_globalPresets;
        bool updated = false;
        for (auto& p : list) {
            if (p.targetType == norm.targetType && p.targetId == norm.targetId && p.name == norm.name) {
                p = norm;
                updated = true;
                break;
            }
        }
        if (!updated) {
            list.push_back(norm);
        }
    }

    if (norm.scope == PresetScope::Global && autoPersistGlobal) {
        saveGlobalPresets();
    }
    emit presetsChanged(QString::fromStdString(norm.targetType), QString::fromStdString(norm.targetId));
}

bool PresetRegistry::deletePreset(const std::string& targetType,
                                  const std::string& targetId,
                                  const std::string& name,
                                  PresetScope scope,
                                  bool autoPersistGlobal) {
    std::string canonId = canonicalTargetId(targetType, targetId);
    bool removed = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& list = (scope == PresetScope::Project) ? m_projectPresets : m_globalPresets;
        auto it = std::remove_if(list.begin(), list.end(), [&](const PresetEntry& p) {
            return p.targetType == targetType && p.targetId == canonId && p.name == name;
        });
        if (it != list.end()) {
            list.erase(it, list.end());
            removed = true;
        }
    }

    if (removed) {
        if (scope == PresetScope::Global && autoPersistGlobal) {
            saveGlobalPresets();
        }
        emit presetsChanged(QString::fromStdString(targetType), QString::fromStdString(canonId));
    }
    return removed;
}

bool PresetRegistry::renamePreset(const std::string& targetType,
                                  const std::string& targetId,
                                  const std::string& oldName,
                                  const std::string& newName,
                                  PresetScope scope,
                                  bool autoPersistGlobal) {
    if (newName.empty() || oldName == newName) return false;
    std::string canonId = canonicalTargetId(targetType, targetId);
    bool renamed = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto& list = (scope == PresetScope::Project) ? m_projectPresets : m_globalPresets;
        // Ensure no collision with newName in same scope
        for (const auto& p : list) {
            if (p.targetType == targetType && p.targetId == canonId && p.name == newName) {
                return false;
            }
        }
        for (auto& p : list) {
            if (p.targetType == targetType && p.targetId == canonId && p.name == oldName) {
                p.name = newName;
                renamed = true;
                break;
            }
        }
    }

    if (renamed) {
        if (scope == PresetScope::Global && autoPersistGlobal) {
            saveGlobalPresets();
        }
        emit presetsChanged(QString::fromStdString(targetType), QString::fromStdString(canonId));
    }
    return renamed;
}

bool PresetRegistry::copyPresetToScope(const std::string& targetType,
                                       const std::string& targetId,
                                       const std::string& name,
                                       PresetScope fromScope,
                                       PresetScope toScope,
                                       bool autoPersistGlobal) {
    auto found = findPreset(targetType, targetId, name, fromScope);
    if (!found) return false;
    found->scope = toScope;
    savePreset(*found, autoPersistGlobal);
    return true;
}

void PresetRegistry::clearProjectPresets() {
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_projectPresets.clear();
    }
    emit presetsChanged("", "");
}

QJsonArray PresetRegistry::serializeProjectPresets() const {
    QJsonArray arr;
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& p : m_projectPresets) {
        arr.append(p.toJson());
    }
    return arr;
}

void PresetRegistry::restoreProjectPresets(const QJsonArray& arr) {
    std::vector<PresetEntry> loaded;
    for (const auto& val : arr) {
        if (!val.isObject()) continue;
        auto entry = PresetEntry::fromJson(val.toObject(), PresetScope::Project);
        if (entry) {
            entry->targetId = canonicalTargetId(entry->targetType, entry->targetId);
            loaded.push_back(std::move(*entry));
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_projectPresets = std::move(loaded);
    }
    emit presetsChanged("", "");
}

bool PresetRegistry::exportPresetsToFile(const QString& filePath,
                                         std::optional<PresetScope> scopeFilter,
                                         const std::string& targetIdFilter) const {
    QJsonArray arr;
    auto list = allPresets(scopeFilter);
    for (const auto& p : list) {
        if (!targetIdFilter.empty() && p.targetId != targetIdFilter) continue;
        arr.append(p.toJson());
    }

    QJsonObject root;
    root["schema_version"] = 1;
    root["format"] = "blastro_presets";
    root["presets"] = arr;

    QFileInfo fi(filePath);
    QDir().mkpath(fi.absolutePath());
    QFile f(filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return true;
}

int PresetRegistry::importPresetsFromFile(const QString& filePath,
                                          PresetScope destScope,
                                          bool overwriteExisting,
                                          bool autoPersistGlobal) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return -1;
    }

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return -1;
    }

    QJsonArray arr = doc.object()["presets"].toArray();
    int imported = 0;
    for (const auto& val : arr) {
        if (!val.isObject()) continue;
        auto entry = PresetEntry::fromJson(val.toObject(), destScope);
        if (!entry) continue;
        entry->targetId = canonicalTargetId(entry->targetType, entry->targetId);

        if (!overwriteExisting && findPreset(entry->targetType, entry->targetId, entry->name, destScope).has_value()) {
            continue;
        }
        savePreset(*entry, false);
        imported++;
    }

    if (destScope == PresetScope::Global && autoPersistGlobal && imported > 0) {
        saveGlobalPresets();
    }
    if (imported > 0) {
        emit presetsChanged("", "");
    }
    return imported;
}

} // namespace blastro
