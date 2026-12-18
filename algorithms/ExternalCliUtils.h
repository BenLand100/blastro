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

#include "algorithms/ImageOperations.h"
#include "core/GrayscaleImage.h"
#include "core/ImageMetadata.h"
#include "core/Preferences.h"
#include "core/RGBImage.h"
#include "core/WorkspaceRegistry.h"

#include <QDir>
#include <QString>
#include <QTemporaryDir>
#include <algorithm>
#include <cctype>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace blastro {
namespace external_cli {

inline std::string normalizedRowOrder(const ImageMetadata& meta) {
    auto it = meta.fitsKeywords.find("ROWORDER");
    if (it != meta.fitsKeywords.end()) {
        std::string val = it->second;
        std::transform(val.begin(), val.end(), val.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        if (val == "TOP-DOWN") return "TOP-DOWN";
    }
    return "BOTTOM-UP";
}

inline ImageMetadata& metadataOf(ImageVariant& img) {
    if (std::holds_alternative<GrayscaleImagePtr>(img)) {
        return std::get<GrayscaleImagePtr>(img)->metadata();
    }
    return std::get<RGBImagePtr>(img)->metadata();
}

inline void mergeResultMetadata(ImageVariant& result,
                                const ImageMetadata& origMeta,
                                const std::string& inputRowOrder) {
    ImageMetadata& resMeta = metadataOf(result);
    std::string outRowOrder = normalizedRowOrder(resMeta);
    if (outRowOrder != inputRowOrder) {
        ImageOperations::flipVertical(result);
    }

    // Preserve original BLastro metadata (WCS, operationHistory, keywords) while appending new FITS HISTORY cards
    std::vector<std::string> extraHistory = resMeta.fitsHistory;
    resMeta = origMeta;
    for (const auto& h : extraHistory) {
        if (std::find(resMeta.fitsHistory.begin(), resMeta.fitsHistory.end(), h) == resMeta.fitsHistory.end()) {
            resMeta.fitsHistory.push_back(h);
        }
    }
}

inline std::string uniqueWorkspaceName(const WorkspaceRegistry& ws, const std::string& base) {
    if (!ws.contains(base)) return base;
    int suffix = 1;
    std::string candidate = base + "_" + std::to_string(suffix);
    while (ws.contains(candidate)) {
        ++suffix;
        candidate = base + "_" + std::to_string(suffix);
    }
    return candidate;
}

inline std::unique_ptr<QTemporaryDir> createExternalTempDir(const QString& prefix) {
    QString tempBase = QString::fromStdString(Preferences::instance().getTemporaryFolder());
    if (tempBase.isEmpty() || !QDir(tempBase).exists()) {
        tempBase = QDir::tempPath();
    }
    auto dir = std::make_unique<QTemporaryDir>(QDir(tempBase).filePath(prefix + "_XXXXXX"));
    if (!dir->isValid()) {
        throw std::runtime_error("Failed to create temporary directory for external CLI tool.");
    }
    return dir;
}

} // namespace external_cli
} // namespace blastro
