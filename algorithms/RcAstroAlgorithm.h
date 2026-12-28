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

#include "algorithms/Algorithm.h"

namespace blastro {

class RcAstroAlgorithm : public Algorithm {
public:
    std::string name() const override { return "RcAstro"; }

    void execute(WorkspaceRegistry& workspace,
                 const std::map<std::string, std::string>& config,
                 ProgressCallback progress = nullptr) override;

    /// Extracts a PixelMath-friendly underscore-separated companion suffix
    /// from a secondary output filename (e.g. "output-stars.fits" -> "stars").
    static std::string extractCompanionSuffix(const std::string& filePath);
};

} // namespace blastro
