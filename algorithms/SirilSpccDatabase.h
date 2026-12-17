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

#include "core/ImageMetadata.h"
#include <string>
#include <vector>

namespace blastro {

// ─────────────────────────────────────────────────────────────────────────────
// Piecewise-linear spectral curve (wavelengths in nm, normalized values >= 0)
// ─────────────────────────────────────────────────────────────────────────────
struct SpectralCurve {
    std::vector<double> wavelengthsNm;
    std::vector<double> values;

    bool isValid() const {
        return wavelengthsNm.size() >= 2 && wavelengthsNm.size() == values.size();
    }

    double minLambdaNm() const { return wavelengthsNm.empty() ? 0.0 : wavelengthsNm.front(); }
    double maxLambdaNm() const { return wavelengthsNm.empty() ? 0.0 : wavelengthsNm.back(); }

    // Linearly interpolate value at lambdaNm; returns 0.0 outside [minLambdaNm, maxLambdaNm].
    double evaluate(double lambdaNm) const;

    // Sort by wavelength ascending, merge duplicate wavelengths, clamp negative values to 0.
    void sanitize();

    // Effective (flux-weighted mean) wavelength in nm via trapezoidal integration.
    double effectiveWavelengthNm() const;

    // Peak curve value.
    double peakValue() const;
};

// ─────────────────────────────────────────────────────────────────────────────
// Siril SPCC Equipment Database entries
// Schema: https://gitlab.com/free-astro/siril-spcc-database (GPLv3)
// ─────────────────────────────────────────────────────────────────────────────
struct SpccEntryMeta {
    std::string model;
    std::string name;
    std::string manufacturer;
    std::string dataSource;
    std::string comment;
    int dataQualityMarker = 0; // 1-5 per Siril SPCC schema
    bool isDslr = false;
    bool isBuiltIn = false;    // true for analytic fallback profiles
};

struct OscSensorProfile {
    SpccEntryMeta meta;
    SpectralCurve red;
    SpectralCurve green;
    SpectralCurve blue;

    bool isValid() const { return red.isValid() && green.isValid() && blue.isValid(); }
    std::string id() const { return !meta.model.empty() ? meta.model : meta.name; }
    std::string displayName() const { return id(); }
};

struct MonoSensorProfile {
    SpccEntryMeta meta;
    SpectralCurve qe;

    bool isValid() const { return qe.isValid(); }
    std::string id() const { return !meta.name.empty() ? meta.name : meta.model; }
    std::string displayName() const { return id(); }
};

struct MonoFilterProfile {
    SpccEntryMeta meta;
    std::string channel; // "RED", "GREEN", "BLUE", "LUM", etc.
    SpectralCurve transmission;

    bool isValid() const { return transmission.isValid(); }
    std::string id() const { return !meta.name.empty() ? meta.name : meta.model; }
    std::string displayName() const { return id(); }
};

struct MonoFilterSet {
    std::string model;
    std::string manufacturer;
    std::string redFilterId;
    std::string greenFilterId;
    std::string blueFilterId;

    bool isComplete() const {
        return !redFilterId.empty() && !greenFilterId.empty() && !blueFilterId.empty();
    }
};

struct OscFilterProfile {
    SpccEntryMeta meta;
    bool isLpf = false; // true for OSC_LPF (DSLR/camera built-in blocking filter)
    SpectralCurve transmission;

    bool isValid() const { return transmission.isValid(); }
    std::string id() const { return !meta.name.empty() ? meta.name : meta.model; }
    std::string displayName() const { return id(); }
};

struct WhiteRefProfile {
    SpccEntryMeta meta;
    SpectralCurve sed;

    bool isValid() const { return sed.isValid(); }
    std::string id() const { return !meta.model.empty() ? meta.model : meta.name; }
    std::string displayName() const { return !meta.name.empty() ? meta.name : meta.model; }
};

// Result of FITS metadata -> SPCC equipment auto-matching
struct SpccEquipmentMatch {
    std::string mode = "osc"; // "osc" or "mono"
    std::string sensorId;
    std::string oscFilterId;
    std::string oscLpfId;
    std::string monoFilterSetModel;
    std::string monoRFilterId;
    std::string monoGFilterId;
    std::string monoBFilterId;
    std::string matchReason;
};

// ─────────────────────────────────────────────────────────────────────────────
// SirilSpccDatabase: Loads, caches, and queries Siril SPCC JSON equipment files
// ─────────────────────────────────────────────────────────────────────────────
class SirilSpccDatabase {
public:
    static constexpr const char* SIRIL_DATASET_CREDIT =
        "SPCC equipment curves and Gaia DR3 XP catalogs are produced and maintained "
        "by the Siril team (https://siril.org) as open-source FOSS datasets (GPLv3): "
        "siril-spcc-database & Siril Gaia DR3 HEALPix catalogs (built on ESA Gaia DR3 open data).";

    // Load (or return cached) database from folder.
    // If folder is empty, uses Preferences::instance().getSirilSpccDatabaseFolder().
    static SirilSpccDatabase load(const std::string& folder = "", bool forceReload = false);

    bool hasSirilData() const { return m_hasSirilData; }
    const std::string& loadedFolder() const { return m_loadedFolder; }
    size_t loadedFileCount() const { return m_loadedFileCount; }

    const std::vector<OscSensorProfile>& oscSensors() const { return m_oscSensors; }
    const std::vector<MonoSensorProfile>& monoSensors() const { return m_monoSensors; }
    const std::vector<MonoFilterProfile>& monoFilters() const { return m_monoFilters; }
    const std::vector<MonoFilterSet>& monoFilterSets() const { return m_monoFilterSets; }
    const std::vector<OscFilterProfile>& oscFilters() const { return m_oscFilters; }
    const std::vector<OscFilterProfile>& oscLpfs() const { return m_oscLpfs; }
    const std::vector<WhiteRefProfile>& whiteRefs() const { return m_whiteRefs; }

    // Lookup helpers (case-insensitive, supports Siril names/models and legacy BLastro IDs)
    const OscSensorProfile* findOscSensor(const std::string& idOrAlias) const;
    const MonoSensorProfile* findMonoSensor(const std::string& idOrAlias) const;
    const OscFilterProfile* findOscFilter(const std::string& idOrAlias) const;
    const OscFilterProfile* findOscLpf(const std::string& idOrAlias) const;
    const MonoFilterProfile* findMonoFilter(const std::string& idOrAlias,
                                            const std::string& preferredChannel = "") const;
    const MonoFilterSet* findMonoFilterSet(const std::string& modelOrAlias) const;
    const WhiteRefProfile* findWhiteRef(const std::string& idOrAlias) const;

    // Auto-match OSC/Mono mode, sensor, and filter(s) from FITS metadata (INSTRUME, FILTER, BAYERPAT, etc.)
    SpccEquipmentMatch matchFromMetadata(const ImageMetadata& meta) const;

    // Built-in analytic fallback curves (used only when no Siril DB entry matches)
    static SpectralCurve makeAnalyticMonoSensor(const std::string& legacyId);
    static SpectralCurve makeAnalyticOscSensorChannel(const std::string& legacyId, int channel);
    static SpectralCurve makeAnalyticMonoFilter(const std::string& legacyId, int channel);
    static SpectralCurve makeAnalyticWhiteRef(const std::string& legacyId);
    static SpectralCurve makeFlatCurve(double value = 1.0);

private:
    void loadFromDirectory(const std::string& rootDir);
    void parseJsonFile(const std::string& filePath,
                       std::vector<std::pair<SpccEntryMeta, std::pair<std::string, SpectralCurve>>>& oscSensorChannels);
    void buildMonoFilterSets();

    bool m_hasSirilData = false;
    std::string m_loadedFolder;
    size_t m_loadedFileCount = 0;

    std::vector<OscSensorProfile> m_oscSensors;
    std::vector<MonoSensorProfile> m_monoSensors;
    std::vector<MonoFilterProfile> m_monoFilters;
    std::vector<MonoFilterSet> m_monoFilterSets;
    std::vector<OscFilterProfile> m_oscFilters;
    std::vector<OscFilterProfile> m_oscLpfs;
    std::vector<WhiteRefProfile> m_whiteRefs;
};

} // namespace blastro
