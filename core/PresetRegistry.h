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

#include <QObject>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace blastro {

enum class PresetScope {
    Global,
    Project
};

struct PresetEntry {
    std::string targetType;  // "algorithm", "pcl", "ppw"
    std::string targetId;    // e.g., "Stacking", "BlurXTerminator", "PPW"
    std::string name;        // Human-readable preset name
    PresetScope scope = PresetScope::Global;
    std::map<std::string, std::string> params; // Canonical parameter map (used by WorkflowRunner / headless)
    QJsonObject state;       // Optional rich UI dialog state (used by AlgorithmDialog::restoreState)

    QJsonObject toJson() const;
    static std::optional<PresetEntry> fromJson(const QJsonObject& obj, PresetScope scope);
};

/// Thread-safe singleton registry managing Global (user-wide presets.json) and
/// Project-scoped presets (serialized inside project.json independently of image data).
class PresetRegistry : public QObject {
    Q_OBJECT
public:
    static PresetRegistry& instance();

    /// Returns the default path to the standalone global presets JSON file
    /// (separate from Preferences settings.json).
    static QString defaultGlobalPresetsPath();

    /// Loads global presets from disk (defaults to defaultGlobalPresetsPath()).
    bool loadGlobalPresets(const QString& path = QString());

    /// Saves global presets to disk (defaults to m_globalPath or defaultGlobalPresetsPath()).
    bool saveGlobalPresets(const QString& path = QString()) const;

    /// Returns all presets for a given (targetType, targetId), Project scope first then Global.
    std::vector<PresetEntry> presetsForTarget(const std::string& targetType,
                                              const std::string& targetId) const;

    /// Returns all presets across all targets (optionally filtered by scope).
    std::vector<PresetEntry> allPresets(std::optional<PresetScope> scopeFilter = std::nullopt) const;

    /// Finds a preset by (targetType, targetId, name). Checks Project scope first, then Global.
    std::optional<PresetEntry> findPreset(const std::string& targetType,
                                          const std::string& targetId,
                                          const std::string& name,
                                          std::optional<PresetScope> scopeFilter = std::nullopt) const;

    /// Adds or updates a preset. Automatically persists global presets when scope == Global.
    void savePreset(const PresetEntry& entry, bool autoPersistGlobal = true);

    /// Removes a preset by (targetType, targetId, name, scope).
    bool deletePreset(const std::string& targetType,
                      const std::string& targetId,
                      const std::string& name,
                      PresetScope scope,
                      bool autoPersistGlobal = true);

    /// Renames an existing preset in-place.
    bool renamePreset(const std::string& targetType,
                      const std::string& targetId,
                      const std::string& oldName,
                      const std::string& newName,
                      PresetScope scope,
                      bool autoPersistGlobal = true);

    /// Copies a preset between Project and Global scopes.
    bool copyPresetToScope(const std::string& targetType,
                           const std::string& targetId,
                           const std::string& name,
                           PresetScope fromScope,
                           PresetScope toScope,
                           bool autoPersistGlobal = true);

    /// Clears all Project-scoped presets (e.g. when closing/starting a new project).
    void clearProjectPresets();

    /// Serializes Project-scoped presets into a JSON array for project.json.
    QJsonArray serializeProjectPresets() const;

    /// Restores Project-scoped presets from a JSON array loaded from project.json.
    void restoreProjectPresets(const QJsonArray& arr);

    /// Exports presets (optionally filtered by scope and/or targetId) to a portable .blpresets.json file.
    bool exportPresetsToFile(const QString& filePath,
                             std::optional<PresetScope> scopeFilter = std::nullopt,
                             const std::string& targetIdFilter = "") const;

    /// Imports presets from a portable .blpresets.json file into `destScope`.
    /// Returns number of imported presets, or -1 on read/parse error.
    int importPresetsFromFile(const QString& filePath,
                              PresetScope destScope = PresetScope::Global,
                              bool overwriteExisting = true,
                              bool autoPersistGlobal = true);

signals:
    void presetsChanged(const QString& targetType, const QString& targetId);

private:
    PresetRegistry();
    ~PresetRegistry() override = default;
    PresetRegistry(const PresetRegistry&) = delete;
    PresetRegistry& operator=(const PresetRegistry&) = delete;

    static std::string canonicalTargetId(const std::string& targetType, const std::string& targetId);

    mutable std::mutex m_mutex;
    QString m_globalPath;
    std::vector<PresetEntry> m_globalPresets;
    std::vector<PresetEntry> m_projectPresets;
};

} // namespace blastro
