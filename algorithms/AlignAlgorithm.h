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
#include "Algorithm.h"
#include "core/ImageBatch.h"

namespace blastro {

class AlignAlgorithm : public Algorithm {
public:
    AlignAlgorithm() = default;
    ~AlignAlgorithm() override = default;

    std::string name() const override { return "Align"; }
    bool supportsMask() const override { return false; }
    void execute(WorkspaceRegistry& workspace, 
                 const std::map<std::string, std::string>& config, 
                 ProgressCallback progress = nullptr) override;

    // Selects the registered, selected frame whose mapped image center is closest
    // to the mean mapped image center (invariant to rotation and 180-deg meridian flips).
    static int findCentermostFrame(const ImageBatchPtr& batch);
};

} // namespace blastro
