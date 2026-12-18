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

enum class StarNetMode {
    Unknown,
    ModernV2, // starnet2 CLI (v2.5.4+ with --machine-info / --machine-progress / native FITS)
    LegacyV2  // legacy starnet++ positional CLI (16-bit uncompressed TIFF + CWD weights)
};

struct StarNetInfo {
    StarNetMode mode = StarNetMode::Unknown;
    std::string binaryPath;
    std::string version;
    std::string productName;
};

class StarNetClient {
public:
    /// Resolves configured or PATH StarNet binary.
    static std::string resolveBinaryPath(const std::string& binaryOverride = "");

    /// Probes binary via `--machine-info` to classify as ModernV2 vs LegacyV2.
    static StarNetInfo probeBinary(const std::string& binaryOverride = "");

    /// Builds a schema-driven UI descriptor for RcAstroDialog (algorithmOverride = "StarNet").
    static RcAstroProductSchema buildSchema(StarNetMode mode = StarNetMode::ModernV2,
                                            const std::string& version = "");

    /// Builds CLI arguments for modern `starnet2`.
    static QStringList buildModernArgs(const std::string& inputPath,
                                       const std::string& outputPath,
                                       const std::string& maskPath,
                                       const std::string& unscreenPath,
                                       const std::map<std::string, std::string>& config);

    /// Builds positional CLI arguments for legacy `starnet++`.
    static QStringList buildLegacyArgs(const std::string& inputPath,
                                       const std::string& outputPath,
                                       const std::map<std::string, std::string>& config);

    /// Parses a JSON Lines progress event from modern `starnet2 --machine-progress`.
    /// Returns true if a percentage [0..100] was extracted.
    static bool parseModernProgressLine(const QByteArray& rawLine, int& outPercent, std::string* outMessage = nullptr);

    /// Parses a percentage line from legacy `starnet++` stdout (e.g. "Working: 42%").
    /// Returns true if a percentage [0..100] was extracted.
    static bool parseLegacyProgressLine(const QByteArray& rawLine, int& outPercent);
};

} // namespace blastro
