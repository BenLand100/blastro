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

#include <algorithm>
#include <cmath>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace blastro {

enum class ParamType {
    Bool,
    Int,
    Double,
    Enum,
    String,
    WorkspaceRef
};

struct ParameterDef {
    std::string key;
    std::string label;
    ParamType type = ParamType::String;
    std::string defaultValue;
    std::string description;
    bool required = false;
    bool hasMin = false;
    bool hasMax = false;
    double minValue = 0.0;
    double maxValue = 0.0;
    std::vector<std::string> enumValues;
    bool presettable = true;

    static ParameterDef makeBool(std::string key, std::string label, bool defVal, std::string desc = "") {
        ParameterDef d;
        d.key = std::move(key);
        d.label = std::move(label);
        d.type = ParamType::Bool;
        d.defaultValue = defVal ? "true" : "false";
        d.description = std::move(desc);
        return d;
    }

    static ParameterDef makeInt(std::string key, std::string label, int defVal,
                                bool hasMin, int minVal, bool hasMax, int maxVal,
                                std::string desc = "") {
        ParameterDef d;
        d.key = std::move(key);
        d.label = std::move(label);
        d.type = ParamType::Int;
        d.defaultValue = std::to_string(defVal);
        d.description = std::move(desc);
        d.hasMin = hasMin;
        d.hasMax = hasMax;
        d.minValue = static_cast<double>(minVal);
        d.maxValue = static_cast<double>(maxVal);
        return d;
    }

    static ParameterDef makeDouble(std::string key, std::string label, double defVal,
                                   bool hasMin, double minVal, bool hasMax, double maxVal,
                                   std::string desc = "") {
        ParameterDef d;
        d.key = std::move(key);
        d.label = std::move(label);
        d.type = ParamType::Double;
        std::ostringstream oss;
        oss << defVal;
        d.defaultValue = oss.str();
        d.description = std::move(desc);
        d.hasMin = hasMin;
        d.hasMax = hasMax;
        d.minValue = minVal;
        d.maxValue = maxVal;
        return d;
    }

    static ParameterDef makeEnum(std::string key, std::string label, std::string defVal,
                                 std::vector<std::string> choices, std::string desc = "") {
        ParameterDef d;
        d.key = std::move(key);
        d.label = std::move(label);
        d.type = ParamType::Enum;
        d.defaultValue = std::move(defVal);
        d.enumValues = std::move(choices);
        d.description = std::move(desc);
        return d;
    }

    static ParameterDef makeString(std::string key, std::string label, std::string defVal,
                                   std::string desc = "", bool presettable = true) {
        ParameterDef d;
        d.key = std::move(key);
        d.label = std::move(label);
        d.type = ParamType::String;
        d.defaultValue = std::move(defVal);
        d.description = std::move(desc);
        d.presettable = presettable;
        return d;
    }

    static ParameterDef makeWorkspaceRef(std::string key, std::string label,
                                         bool required = false, std::string desc = "") {
        ParameterDef d;
        d.key = std::move(key);
        d.label = std::move(label);
        d.type = ParamType::WorkspaceRef;
        d.required = required;
        d.description = std::move(desc);
        d.presettable = false;
        return d;
    }
};

class ParameterSchema {
public:
    ParameterSchema() = default;
    ParameterSchema(std::string algorithmName, std::string summary, std::vector<ParameterDef> params)
        : m_algorithmName(std::move(algorithmName))
        , m_summary(std::move(summary))
        , m_params(std::move(params)) {}

    const std::string& algorithmName() const { return m_algorithmName; }
    const std::string& summary() const { return m_summary; }
    const std::vector<ParameterDef>& parameters() const { return m_params; }

    const ParameterDef* find(const std::string& key) const {
        for (const auto& p : m_params) {
            if (p.key == key) return &p;
        }
        return nullptr;
    }

    /// Returns a map of all default values (optionally restricted to presettable parameters).
    std::map<std::string, std::string> defaultValues(bool presettableOnly = false) const {
        std::map<std::string, std::string> defs;
        for (const auto& p : m_params) {
            if (presettableOnly && !p.presettable) continue;
            if (!p.defaultValue.empty()) {
                defs[p.key] = p.defaultValue;
            }
        }
        return defs;
    }

    /// Strips non-presettable keys (like input_name, output_name, target) from a config map.
    std::map<std::string, std::string> filterPresettable(const std::map<std::string, std::string>& config) const {
        std::map<std::string, std::string> out;
        for (const auto& kv : config) {
            const ParameterDef* def = find(kv.first);
            if (def) {
                if (def->presettable) {
                    out[kv.first] = kv.second;
                }
            } else {
                // Unknown keys: keep unless they are standard transient I/O keys
                if (kv.first != "input_name" && kv.first != "output_name" &&
                    kv.first != "target" && kv.first != "output_dir" && kv.first != "visible") {
                    out[kv.first] = kv.second;
                }
            }
        }
        return out;
    }

    /// Applies schema defaults for any missing keys in `config`.
    std::map<std::string, std::string> withDefaults(const std::map<std::string, std::string>& config) const {
        std::map<std::string, std::string> merged = defaultValues(false);
        for (const auto& kv : config) {
            merged[kv.first] = kv.second;
        }
        return merged;
    }

    /// Validates `config` against the schema. Returns true if valid; populates `errorOut` on failure.
    bool validate(const std::map<std::string, std::string>& config, std::string* errorOut = nullptr) const {
        auto fail = [&](const std::string& msg) {
            if (errorOut) *errorOut = msg;
            return false;
        };

        for (const auto& p : m_params) {
            auto it = config.find(p.key);
            if (it == config.end() || it->second.empty()) {
                if (p.required) {
                    return fail("Missing required parameter '" + p.key + "' for " + m_algorithmName);
                }
                continue;
            }
            const std::string& val = it->second;
            switch (p.type) {
                case ParamType::Bool: {
                    if (val != "true" && val != "false" && val != "1" && val != "0") {
                        return fail("Parameter '" + p.key + "' expects boolean (true/false), got '" + val + "'");
                    }
                    break;
                }
                case ParamType::Int: {
                    try {
                        size_t idx = 0;
                        int v = std::stoi(val, &idx);
                        if (idx != val.size()) {
                            return fail("Parameter '" + p.key + "' expects integer, got '" + val + "'");
                        }
                        if (p.hasMin && v < static_cast<int>(p.minValue)) {
                            return fail("Parameter '" + p.key + "' value " + val + " is below minimum " + std::to_string(static_cast<int>(p.minValue)));
                        }
                        if (p.hasMax && v > static_cast<int>(p.maxValue)) {
                            return fail("Parameter '" + p.key + "' value " + val + " exceeds maximum " + std::to_string(static_cast<int>(p.maxValue)));
                        }
                    } catch (...) {
                        return fail("Parameter '" + p.key + "' expects integer, got '" + val + "'");
                    }
                    break;
                }
                case ParamType::Double: {
                    try {
                        size_t idx = 0;
                        double v = std::stod(val, &idx);
                        if (idx != val.size() || !std::isfinite(v)) {
                            return fail("Parameter '" + p.key + "' expects finite number, got '" + val + "'");
                        }
                        if (p.hasMin && v < p.minValue) {
                            return fail("Parameter '" + p.key + "' value " + val + " is below minimum");
                        }
                        if (p.hasMax && v > p.maxValue) {
                            return fail("Parameter '" + p.key + "' value " + val + " exceeds maximum");
                        }
                    } catch (...) {
                        return fail("Parameter '" + p.key + "' expects number, got '" + val + "'");
                    }
                    break;
                }
                case ParamType::Enum: {
                    if (!p.enumValues.empty() &&
                        std::find(p.enumValues.begin(), p.enumValues.end(), val) == p.enumValues.end()) {
                        return fail("Parameter '" + p.key + "' has invalid enum value '" + val + "'");
                    }
                    break;
                }
                case ParamType::String:
                case ParamType::WorkspaceRef:
                    break;
            }
        }
        return true;
    }

private:
    std::string m_algorithmName;
    std::string m_summary;
    std::vector<ParameterDef> m_params;
};

} // namespace blastro
