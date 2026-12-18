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
#include "core/OperationHistory.h"
#include <string>
#include <map>
#include <vector>

namespace blastro {

struct FitsCard {
    enum class Type {
        String,
        Int,
        Float,
        Bool,
        Comment
    };
    std::string key;
    std::string value;
    std::string comment;
    Type type = Type::String;
};

struct ImageMetadata {
    bool wcsSolved = false;
    double wcsRaCenter = 0.0;    // CRVAL1
    double wcsDecCenter = 0.0;   // CRVAL2
    double wcsPixelScale = 0.0;  // derived from CD matrix or CDELT
    double wcsRotation = 0.0;    // derived from CD matrix or CROTA

    double exposureTime = 0.0;
    double gain = 0.0;
    std::string filter = "None";

    std::map<std::string, std::string> fitsKeywords;
    std::vector<FitsCard> fitsCards;       // Ordered, typed FITS header cards (with comments & COMMENT cards)
    std::vector<std::string> fitsHistory;  // Pre-existing FITS HISTORY cards (non-BLastro or upstream)
    OperationHistory operationHistory;     // Structured BLastro operation history
};

} // namespace blastro
