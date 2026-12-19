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
#include "core/WorkspaceRegistry.h"
#include "core/ParameterSchema.h"
#include <string>
#include <map>
#include <memory>
#include <vector>
#include <functional>

namespace blastro {

using ProgressCallback = std::function<void(int percent)>;

class Algorithm {
public:
    virtual ~Algorithm() = default;
    
    virtual std::string name() const = 0;

    // Formal parameter schema (defaults to centralized schemaForName(name()))
    virtual ParameterSchema parameterSchema() const;

    // Validates a config map against parameterSchema()
    bool validateConfig(const std::map<std::string, std::string>& config,
                        std::string* errorOut = nullptr) const;
    
    // Whether this algorithm respects an attached mask when modifying a target image in-place.
    virtual bool supportsMask() const { return true; }

    // Executes the algorithm, mutating or creating elements in the workspace
    virtual void execute(WorkspaceRegistry& workspace, 
                         const std::map<std::string, std::string>& config, 
                         ProgressCallback progress = nullptr) = 0;

    // Executes the algorithm and automatically blends the result against the target's active mask
    // when supportsMask() is true and the target image is modified in-place.
    void executeWithMask(WorkspaceRegistry& workspace,
                         const std::map<std::string, std::string>& config,
                         ProgressCallback progress = nullptr);

    // Factory & schema registry for all built-in algorithms
    static std::unique_ptr<Algorithm> createByName(const std::string& name);
    static ParameterSchema schemaForName(const std::string& name);
    static std::vector<ParameterSchema> allSchemas();
    static std::vector<std::string> registeredNames();
};

} // namespace blastro
