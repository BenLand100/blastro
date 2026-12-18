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

#include "algorithms/RcAstroClient.h"

#include <QByteArray>
#include <QStringList>
#include <map>
#include <string>

namespace blastro {

struct GraXpertOutputs {
    std::string primaryPath;
    std::string backgroundPath;
};

class GraXpertClient {
public:
    /// Resolves configured, PATH, or platform-standard GraXpert binary (resolves macOS .app bundles).
    static std::string resolveBinaryPath(const std::string& binaryOverride = "");

    /// Builds a schema-driven UI descriptor for RcAstroDialog (algorithmOverride = "GraXpert").
    static RcAstroProductSchema buildSchema();

    /// Builds `-cli -cmd <operation> ...` arguments for GraXpert v3.x.
    static QStringList buildArgs(const std::string& inputPath,
                                 const std::string& outputBasePath,
                                 const std::map<std::string, std::string>& config);

    /// Locates produced primary and optional background FITS outputs inside tempDir.
    static GraXpertOutputs locateOutputs(const std::string& tempDirPath,
                                         const std::string& inputFileName,
                                         const std::string& outputBaseName);

    /// Parses percentage progress if present in GraXpert stdout/stderr line.
    static bool parseProgressLine(const QByteArray& rawLine, int& outPercent);
};

} // namespace blastro
