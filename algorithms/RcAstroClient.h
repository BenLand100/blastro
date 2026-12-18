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

#include <QString>
#include <QStringList>
#include <map>
#include <string>
#include <vector>

namespace blastro {

struct RcAstroDevice {
    std::string id;
    std::string kind;           // "auto", "gpu", "cpu"
    std::string resolvedDevice; // present only on "auto"
    std::string name;           // human-readable GPU name (optional)
};

struct RcAstroLicense {
    bool present = false;
    std::string status = "required";
    bool valid = false;
    std::string message;
    int daysLeft = -1;
    std::string email;
};

struct RcAstroProductSummary {
    std::string key;
    std::string name;
    std::string displayName;
    std::vector<double> mlVersions; // highest first
    RcAstroLicense license;
};

struct RcAstroProductsDoc {
    int schemaVersion = 0;
    std::string cliVersion;
    std::string binaryPath;
    std::vector<RcAstroDevice> devices;
    std::string accountEmail; // empty when unregistered
    std::string activationUrl;
    std::vector<RcAstroProductSummary> products;
};

struct RcAstroParamOption {
    std::string value;
    std::string label;
};

struct RcAstroParameter {
    std::string label;
    std::string name;
    std::string flag; // empty for guiOnly parameters
    std::string description;
    std::string detailedDescriptionHtml;
    std::string type; // "float", "int", "bool", "enum"
    int precision = 2;

    double defaultNumber = 0.0;
    bool defaultBool = false;
    std::string defaultString;

    bool hasMin = false;
    bool hasMax = false;
    double minValue = 0.0;
    double maxValue = 1.0;

    std::string unit;
    bool logarithmic = false;
    bool guiOnly = false;

    std::string disabledIf;
    bool hasDisabledValue = false;
    double disabledNumber = 0.0;
    bool disabledBool = false;
    std::string disabledString;

    std::string visibleIf;
    std::vector<RcAstroParamOption> options;
};

struct RcAstroGroup {
    std::string name;
    std::string label;
    std::string description;
    std::string visibleIf;
    std::vector<std::string> params;
    std::vector<std::string> modes;
};

struct RcAstroModePin {
    bool isBool = false;
    bool boolValue = false;
    double numberValue = 0.0;
    std::string stringValue;
};

struct RcAstroMode {
    std::string flag;
    std::string name;
    std::string label;
    std::string description;
    std::string detailedDescriptionHtml;
    std::map<std::string, RcAstroModePin> pins;
};

struct RcAstroProductSchema {
    int schemaVersion = 0;
    std::string cliVersion;
    std::string binaryPath;
    std::string key;
    std::string name;
    std::string displayName;
    double mlVersion = 0.0;
    std::vector<double> mlVersions; // populated from products doc when available
    RcAstroLicense license;
    std::string accountEmail;
    std::string activationUrl;
    std::vector<RcAstroDevice> devices;
    std::vector<RcAstroParameter> parameters;
    std::vector<RcAstroGroup> groups;
    std::vector<RcAstroMode> modes;

    const RcAstroParameter* findParameter(const std::string& paramName) const;
    const RcAstroMode* findMode(const std::string& modeName) const;
};

struct RcAstroLicenseEntry {
    std::string product;
    std::string name;
    std::string status;
    std::string message;
    std::string command;
    std::string action;
    int daysLeft = -1;
    double mlVersion = 0.0;
};

struct RcAstroAttention {
    bool present = false;
    std::string reason;
    std::string message;
    std::string command;
};

struct RcAstroLicenseReport {
    std::string operation;
    std::string computer;
    std::string accountEmail;
    std::string activationUrl;
    std::vector<RcAstroLicenseEntry> entries;
    RcAstroAttention attention;
};

class RcAstroClient {
public:
    static constexpr int kSupportedSchemaVersion = 6;

    /// Returns the host identifier string passed to --host (schemaVersion >= 6).
    static std::string hostIdentifier();

    /// Resolves the configured or PATH rc-astro CLI binary.
    static std::string resolveBinaryPath(const std::string& binaryOverride = "");

    /// Resolves <canonical-binary-dir>/rsc/<productKey>.svg if present, else empty.
    static QString resolveProductIconPath(const std::string& binaryPath, const std::string& productKey);

    /// Evaluates a visibleIf / disabledIf boolean expression over parameter values.
    static bool evaluateCondition(const std::string& expr,
                                  const std::map<std::string, bool>& boolValues,
                                  const std::map<std::string, double>& numValues,
                                  const std::map<std::string, std::string>& strValues = {});

    /// Queries bare `rc-astro --json` for available products, devices, and license status.
    static bool queryProducts(RcAstroProductsDoc& outDoc,
                              std::string* errorOut = nullptr,
                              const std::string& binaryOverride = "");

    /// Queries `rc-astro <productKey> --json` for a product's complete UI & CLI schema.
    static bool queryProductSchema(const std::string& productKey,
                                   RcAstroProductSchema& outSchema,
                                   std::string* errorOut = nullptr,
                                   const std::string& binaryOverride = "",
                                   int knownSchemaVersion = 0);

    /// Parses a standalone products JSON document (useful for testing).
    static bool parseProductsDocument(const QByteArray& jsonBytes,
                                      RcAstroProductsDoc& outDoc,
                                      std::string* errorOut = nullptr);

    /// Parses a standalone per-product JSON document (useful for testing).
    static bool parseProductSchemaDocument(const QByteArray& jsonBytes,
                                           RcAstroProductSchema& outSchema,
                                           std::string* errorOut = nullptr);

    /// Runs `rc-astro license ... --json` and parses the licenseReport NDJSON stream.
    static bool runLicenseCommand(const QStringList& licenseArgs,
                                  RcAstroLicenseReport& outReport,
                                  std::string* errorOut = nullptr,
                                  const std::string& binaryOverride = "",
                                  int knownSchemaVersion = 0);

    /// Builds CLI arguments for running `rc-astro` on an image from a BLastro config map.
    static QStringList buildRunArguments(const RcAstroProductSchema& schema,
                                         const std::string& inputPath,
                                         const std::string& outputPath,
                                         const std::map<std::string, std::string>& config,
                                         int schemaVersion);

    /// Formats an ML version number cleanly (e.g., 4 -> "4", 3.1 -> "3.1").
    static QString formatMlVersion(double version);
};

} // namespace blastro
