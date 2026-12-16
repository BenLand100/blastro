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

#include "core/ImageBatch.h"
#include <map>
#include <string>
#include <vector>

namespace blastro {

struct CachedFrameEntry {
    std::string name;
    std::string filepath;
    bool selected = true;
    FrameMetadata metadata;
};

class StageCache {
public:
    static constexpr int kManifestVersion = 1;

    // Sanitize an arbitrary batch/stage identifier into a safe directory name.
    static std::string sanitizeKey(const std::string& raw);

    // Return deterministic cache directory: {processDir}/cache/{sanitizeKey(stageKey)}
    static std::string stageDir(const std::string& processDir, const std::string& stageKey);

    // Fast stat-based signature for a file: canonicalPath|size|mtimeMs
    static std::string fileSignature(const std::string& filepath);

    // Compute SHA-256 fingerprint for a stage from ordered input signatures and key-value params.
    static std::string computeFingerprint(const std::string& stageName,
                                          const std::vector<std::string>& inputSignatures,
                                          const std::map<std::string, std::string>& params);

    // Save a batch stage manifest (file paths, frame names, selection flags, and FrameMetadata).
    static bool saveBatchManifest(const std::string& stageDirectory,
                                  const std::string& stageName,
                                  const std::string& fingerprint,
                                  const ImageBatchPtr& batch,
                                  bool includeStars = false);

    // Load a batch stage manifest if fingerprint matches (and all output files exist when verifyFilesExist=true).
    static bool loadBatchManifest(const std::string& stageDirectory,
                                  const std::string& expectedFingerprint,
                                  std::vector<CachedFrameEntry>& outEntries,
                                  bool verifyFilesExist = true);

    // Save/verify a single-file stage manifest (e.g., calibration masters).
    static bool saveFileManifest(const std::string& stageDirectory,
                                 const std::string& stageName,
                                 const std::string& fingerprint,
                                 const std::string& outputFilepath);

    static bool checkFileManifest(const std::string& stageDirectory,
                                  const std::string& expectedFingerprint,
                                  const std::string& expectedOutputFilepath);

    // Clear stale files inside a stage directory before writing fresh outputs.
    static bool resetStageDir(const std::string& stageDirectory);
};

} // namespace blastro
