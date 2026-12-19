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

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace blastro {

struct SirilCatalogStar {
    double ra = 0.0;        // Right Ascension in degrees [0, 360)
    double dec = 0.0;       // Declination in degrees [-90, +90]
    double gMag = 0.0;      // Gaia G magnitude
    double bpMag = 0.0;     // Synthetic Gaia BP magnitude (from XP spectrum)
    double rpMag = 0.0;     // Synthetic Gaia RP magnitude (from XP spectrum)
    std::vector<float> xpSpectrum; // 343 flux samples: 336 nm to 1020 nm (2 nm step), W/m^2/nm
};

class SirilCatalogReader {
public:
    static constexpr int XP_NUM_SAMPLES = 343;
    static constexpr double XP_LAMBDA_START_NM = 336.0;
    static constexpr double XP_LAMBDA_STEP_NM = 2.0;

    // HEALPix NESTED coordinate helpers
    static uint32_t ang2pixNest(int order, double raDeg, double decDeg);
    static void pix2angNest(int order, uint32_t ipix, double& raDeg, double& decDeg);
    static std::vector<uint32_t> queryDiscNest(int order, double raDeg, double decDeg, double radiusDeg);

    // IEEE 754 binary16 (float16) to float32 decoder
    static float float16ToFloat32(uint16_t bits);

    // Query Siril Gaia DR3 XP spectrophotometric catalog (chunked level-1 / indexed level-8):
    // 1. Reads local .dat files from localFolder if available
    // 2. Falls back to remote HTTP Range requests (primaryUrl, then backupUrl)
    // Sets sourceUsed to "local", "remote_primary", "remote_backup", or empty on failure.
    static std::vector<SirilCatalogStar> querySpccCatalog(
        double raCenter,
        double decCenter,
        double radiusDeg,
        const std::string& localFolder,
        const std::string& remotePrimaryUrlTemplate,
        const std::string& remoteBackupUrlTemplate,
        std::string& sourceUsed,
        std::string& errorMsg,
        int maxStars = 500,
        double minMag = 8.0,
        double maxMag = 16.0,
        const std::atomic<bool>* cancelFlag = nullptr);
};

} // namespace blastro
