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

#include "algorithms/RcAstroClient.h"
#include "core/Logger.h"
#include "core/Preferences.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QProcess>
#include <QStandardPaths>
#include <cctype>
#include <cmath>
#include <set>

#ifndef BLASTRO_VERSION
#define BLASTRO_VERSION "0.5.0"
#endif

namespace blastro {

const RcAstroParameter* RcAstroProductSchema::findParameter(const std::string& paramName) const {
    for (const auto& p : parameters) {
        if (p.name == paramName) return &p;
    }
    return nullptr;
}

const RcAstroMode* RcAstroProductSchema::findMode(const std::string& modeName) const {
    for (const auto& m : modes) {
        if (m.name == modeName) return &m;
    }
    return nullptr;
}

std::string RcAstroClient::hostIdentifier() {
    return std::string("BLastro-") + BLASTRO_VERSION;
}

std::string RcAstroClient::resolveBinaryPath(const std::string& binaryOverride) {
    if (!binaryOverride.empty()) {
        QString qPath = QString::fromStdString(binaryOverride).trimmed();
        QFileInfo fi(qPath);
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.absoluteFilePath().toStdString();
        }
        QString found = QStandardPaths::findExecutable(qPath);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
        return "";
    }
    return Preferences::instance().resolveRcAstroBinaryPath();
}

QString RcAstroClient::resolveProductIconPath(const std::string& binaryPath, const std::string& productKey) {
    if (binaryPath.empty() || productKey.empty()) return {};
    QFileInfo binInfo(QString::fromStdString(binaryPath));
    QString canonical = binInfo.canonicalFilePath();
    if (canonical.isEmpty()) {
        canonical = binInfo.absoluteFilePath();
    }
    QDir binDir = QFileInfo(canonical).dir();
    QString iconPath = binDir.filePath(QString("rsc/%1.svg").arg(QString::fromStdString(productKey)));
    if (QFileInfo::exists(iconPath)) {
        return iconPath;
    }
    return {};
}

QString RcAstroClient::formatMlVersion(double version) {
    double rounded = std::round(version);
    if (std::abs(version - rounded) < 1e-6) {
        return QString::number(static_cast<int>(rounded));
    }
    return QString::number(version, 'f', 1);
}

// ---------------------------------------------------------------------------
// Recursive-descent boolean expression parser for visibleIf / disabledIf
// Grammar:
//   expr      := orExpr
//   orExpr    := andExpr ( '||' andExpr )*
//   andExpr   := unaryExpr ( '&&' unaryExpr )*
//   unaryExpr := '!' unaryExpr | '(' expr ')' | IDENT
// ---------------------------------------------------------------------------
namespace {

class ConditionParser {
public:
    ConditionParser(const std::string& src,
                    const std::map<std::string, bool>& bools,
                    const std::map<std::string, double>& nums,
                    const std::map<std::string, std::string>& strs)
        : m_src(src), m_bools(bools), m_nums(nums), m_strs(strs) {}

    bool parse() {
        skipWs();
        if (m_pos >= m_src.size()) return true;
        return parseOr();
    }

private:
    void skipWs() {
        while (m_pos < m_src.size() && std::isspace(static_cast<unsigned char>(m_src[m_pos]))) {
            ++m_pos;
        }
    }

    bool match(const char* tok) {
        skipWs();
        size_t len = std::char_traits<char>::length(tok);
        if (m_pos + len <= m_src.size() && m_src.compare(m_pos, len, tok) == 0) {
            m_pos += len;
            return true;
        }
        return false;
    }

    bool parseOr() {
        bool lhs = parseAnd();
        while (match("||")) {
            bool rhs = parseAnd();
            lhs = lhs || rhs;
        }
        return lhs;
    }

    bool parseAnd() {
        bool lhs = parseUnary();
        while (match("&&")) {
            bool rhs = parseUnary();
            lhs = lhs && rhs;
        }
        return lhs;
    }

    bool parseUnary() {
        if (match("!")) {
            return !parseUnary();
        }
        if (match("(")) {
            bool val = parseOr();
            match(")");
            return val;
        }
        skipWs();
        size_t start = m_pos;
        while (m_pos < m_src.size() &&
               (std::isalnum(static_cast<unsigned char>(m_src[m_pos])) || m_src[m_pos] == '_')) {
            ++m_pos;
        }
        if (m_pos == start) {
            return false;
        }
        std::string ident = m_src.substr(start, m_pos - start);
        // Optional string equality / inequality: IDENT == 'lit' or IDENT != 'lit'
        bool isEq = match("==");
        bool isNe = !isEq && match("!=");
        if (isEq || isNe) {
            skipWs();
            std::string rhs;
            if (m_pos < m_src.size() && (m_src[m_pos] == '\'' || m_src[m_pos] == '"')) {
                char q = m_src[m_pos++];
                size_t litStart = m_pos;
                while (m_pos < m_src.size() && m_src[m_pos] != q) ++m_pos;
                rhs = m_src.substr(litStart, m_pos - litStart);
                if (m_pos < m_src.size() && m_src[m_pos] == q) ++m_pos;
            } else {
                size_t litStart = m_pos;
                while (m_pos < m_src.size() &&
                       (std::isalnum(static_cast<unsigned char>(m_src[m_pos])) || m_src[m_pos] == '_' || m_src[m_pos] == '-')) {
                    ++m_pos;
                }
                rhs = m_src.substr(litStart, m_pos - litStart);
            }
            auto sIt = m_strs.find(ident);
            std::string lhs = (sIt != m_strs.end()) ? sIt->second : "";
            return isEq ? (lhs == rhs) : (lhs != rhs);
        }
        auto bIt = m_bools.find(ident);
        if (bIt != m_bools.end()) {
            return bIt->second;
        }
        auto nIt = m_nums.find(ident);
        if (nIt != m_nums.end()) {
            return std::abs(nIt->second) > 1e-12;
        }
        auto sIt = m_strs.find(ident);
        if (sIt != m_strs.end()) {
            return !sIt->second.empty();
        }
        return false;
    }

    const std::string& m_src;
    const std::map<std::string, bool>& m_bools;
    const std::map<std::string, double>& m_nums;
    const std::map<std::string, std::string>& m_strs;
    size_t m_pos = 0;
};

RcAstroLicense parseLicenseObject(const QJsonObject& obj) {
    RcAstroLicense lic;
    lic.present = true;
    lic.status = obj.value("status").toString("required").toStdString();
    lic.valid = obj.value("valid").toBool(false);
    lic.message = obj.value("message").toString().toStdString();
    if (obj.contains("daysLeft") && obj.value("daysLeft").isDouble()) {
        lic.daysLeft = obj.value("daysLeft").toInt(-1);
    }
    if (obj.contains("email") && obj.value("email").isString()) {
        lic.email = obj.value("email").toString().toStdString();
    }
    return lic;
}

std::vector<RcAstroDevice> parseDevicesArray(const QJsonArray& arr) {
    std::vector<RcAstroDevice> devices;
    devices.reserve(static_cast<size_t>(arr.size()));
    for (const QJsonValue& v : arr) {
        if (!v.isObject()) continue;
        QJsonObject obj = v.toObject();
        RcAstroDevice dev;
        dev.id = obj.value("id").toString().toStdString();
        dev.kind = obj.value("kind").toString().toStdString();
        dev.resolvedDevice = obj.value("device").toString().toStdString();
        dev.name = obj.value("name").toString().toStdString();
        if (!dev.id.empty()) {
            devices.push_back(std::move(dev));
        }
    }
    return devices;
}

void warnIfNewerSchema(int schemaVersion) {
    if (schemaVersion > RcAstroClient::kSupportedSchemaVersion) {
        Logger::warning("RC-Astro",
                        QString("rc-astro CLI reports schemaVersion %1 (newer than supported %2); "
                                "unknown fields will be ignored.")
                            .arg(schemaVersion)
                            .arg(RcAstroClient::kSupportedSchemaVersion));
    }
}

bool parseBoolString(const std::string& s, bool fallback) {
    if (s == "true" || s == "1" || s == "yes" || s == "on") return true;
    if (s == "false" || s == "0" || s == "no" || s == "off") return false;
    return fallback;
}

} // namespace

bool RcAstroClient::evaluateCondition(const std::string& expr,
                                      const std::map<std::string, bool>& boolValues,
                                      const std::map<std::string, double>& numValues,
                                      const std::map<std::string, std::string>& strValues) {
    if (expr.empty()) return true;
    ConditionParser parser(expr, boolValues, numValues, strValues);
    return parser.parse();
}

bool RcAstroClient::parseProductsDocument(const QByteArray& jsonBytes,
                                          RcAstroProductsDoc& outDoc,
                                          std::string* errorOut) {
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut) {
            *errorOut = "Failed to parse rc-astro products JSON: " + err.errorString().toStdString();
        }
        return false;
    }

    QJsonObject root = doc.object();
    outDoc = RcAstroProductsDoc{};
    outDoc.schemaVersion = root.value("schemaVersion").toInt(0);
    warnIfNewerSchema(outDoc.schemaVersion);
    outDoc.cliVersion = root.value("cliVersion").toString().toStdString();
    outDoc.devices = parseDevicesArray(root.value("devices").toArray());
    if (root.contains("account") && root.value("account").isObject()) {
        outDoc.accountEmail = root.value("account").toObject().value("email").toString().toStdString();
    }
    outDoc.activationUrl = root.value("activationUrl").toString().toStdString();

    QJsonArray productsArr = root.value("products").toArray();
    for (const QJsonValue& pv : productsArr) {
        if (!pv.isObject()) continue;
        QJsonObject pobj = pv.toObject();
        RcAstroProductSummary prod;
        prod.key = pobj.value("key").toString().toStdString();
        prod.name = pobj.value("name").toString().toStdString();
        prod.displayName = pobj.value("displayName").toString().toStdString();
        if (prod.displayName.empty()) prod.displayName = prod.name;
        if (prod.displayName.empty()) prod.displayName = prod.key;

        for (const QJsonValue& mv : pobj.value("mlVersions").toArray()) {
            if (mv.isDouble()) {
                prod.mlVersions.push_back(mv.toDouble());
            }
        }
        if (pobj.contains("license") && pobj.value("license").isObject()) {
            prod.license = parseLicenseObject(pobj.value("license").toObject());
        }
        if (!prod.key.empty()) {
            outDoc.products.push_back(std::move(prod));
        }
    }
    return true;
}

bool RcAstroClient::parseProductSchemaDocument(const QByteArray& jsonBytes,
                                               RcAstroProductSchema& outSchema,
                                               std::string* errorOut) {
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(jsonBytes, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (errorOut) {
            *errorOut = "Failed to parse rc-astro product schema JSON: " + err.errorString().toStdString();
        }
        return false;
    }

    QJsonObject root = doc.object();
    outSchema = RcAstroProductSchema{};
    outSchema.schemaVersion = root.value("schemaVersion").toInt(0);
    warnIfNewerSchema(outSchema.schemaVersion);
    outSchema.cliVersion = root.value("cliVersion").toString().toStdString();
    outSchema.key = root.value("key").toString().toStdString();
    outSchema.name = root.value("name").toString().toStdString();
    outSchema.displayName = root.value("displayName").toString().toStdString();
    if (outSchema.displayName.empty()) outSchema.displayName = outSchema.name;
    if (outSchema.displayName.empty()) outSchema.displayName = outSchema.key;
    outSchema.mlVersion = root.value("mlVersion").toDouble(0.0);
    if (root.contains("license") && root.value("license").isObject()) {
        outSchema.license = parseLicenseObject(root.value("license").toObject());
    }
    if (root.contains("account") && root.value("account").isObject()) {
        outSchema.accountEmail = root.value("account").toObject().value("email").toString().toStdString();
    }
    outSchema.activationUrl = root.value("activationUrl").toString().toStdString();
    outSchema.devices = parseDevicesArray(root.value("devices").toArray());

    // Parameters
    for (const QJsonValue& pv : root.value("parameters").toArray()) {
        if (!pv.isObject()) continue;
        QJsonObject po = pv.toObject();
        RcAstroParameter p;
        p.label = po.value("label").toString().toStdString();
        p.name = po.value("name").toString().toStdString();
        p.flag = po.value("flag").toString().toStdString();
        p.description = po.value("description").toString().toStdString();
        p.detailedDescriptionHtml = po.value("detailedDescriptionHtml").toString().toStdString();
        p.type = po.value("type").toString("float").toStdString();
        p.precision = po.value("precision").toInt(2);
        p.unit = po.value("unit").toString().toStdString();
        p.logarithmic = po.value("logarithmic").toBool(false);
        p.guiOnly = po.value("guiOnly").toBool(false) || p.flag.empty();
        p.disabledIf = po.value("disabledIf").toString().toStdString();
        p.visibleIf = po.value("visibleIf").toString().toStdString();

        if (po.contains("min") && po.value("min").isDouble()) {
            p.hasMin = true;
            p.minValue = po.value("min").toDouble();
        }
        if (po.contains("max") && po.value("max").isDouble()) {
            p.hasMax = true;
            p.maxValue = po.value("max").toDouble();
        }

        QJsonValue defVal = po.value("default");
        if (p.type == "bool") {
            p.defaultBool = defVal.toBool(false);
            p.defaultNumber = p.defaultBool ? 1.0 : 0.0;
        } else if (p.type == "enum") {
            p.defaultString = defVal.isString() ? defVal.toString().toStdString()
                                                : (defVal.isDouble() ? QString::number(defVal.toDouble()).toStdString() : "");
        } else {
            p.defaultNumber = defVal.toDouble(0.0);
        }

        if (po.contains("disabledValue") && !po.value("disabledValue").isNull() && !po.value("disabledValue").isUndefined()) {
            p.hasDisabledValue = true;
            QJsonValue dv = po.value("disabledValue");
            if (p.type == "bool") {
                p.disabledBool = dv.toBool(false);
                p.disabledNumber = p.disabledBool ? 1.0 : 0.0;
            } else if (p.type == "enum") {
                p.disabledString = dv.toString().toStdString();
            } else {
                p.disabledNumber = dv.toDouble(0.0);
            }
        }

        for (const QJsonValue& ov : po.value("options").toArray()) {
            RcAstroParamOption opt;
            if (ov.isString()) {
                opt.value = ov.toString().toStdString();
                opt.label = opt.value;
            } else if (ov.isObject()) {
                QJsonObject oo = ov.toObject();
                opt.value = oo.value("value").toString().toStdString();
                opt.label = oo.value("label").toString().toStdString();
                if (opt.label.empty()) opt.label = opt.value;
            }
            if (!opt.value.empty()) {
                p.options.push_back(std::move(opt));
            }
        }

        if (!p.name.empty()) {
            outSchema.parameters.push_back(std::move(p));
        }
    }

    // Groups (optional)
    for (const QJsonValue& gv : root.value("groups").toArray()) {
        if (!gv.isObject()) continue;
        QJsonObject go = gv.toObject();
        RcAstroGroup g;
        g.name = go.value("name").toString().toStdString();
        g.label = go.value("label").toString().toStdString();
        g.description = go.value("description").toString().toStdString();
        g.visibleIf = go.value("visibleIf").toString().toStdString();
        for (const QJsonValue& pn : go.value("params").toArray()) {
            if (pn.isString()) g.params.push_back(pn.toString().toStdString());
        }
        for (const QJsonValue& mn : go.value("modes").toArray()) {
            if (mn.isString()) g.modes.push_back(mn.toString().toStdString());
        }
        outSchema.groups.push_back(std::move(g));
    }

    // Modes (optional)
    for (const QJsonValue& mv : root.value("modes").toArray()) {
        if (!mv.isObject()) continue;
        QJsonObject mo = mv.toObject();
        RcAstroMode m;
        m.flag = mo.value("flag").toString().toStdString();
        m.name = mo.value("name").toString().toStdString();
        m.label = mo.value("label").toString().toStdString();
        m.description = mo.value("description").toString().toStdString();
        m.detailedDescriptionHtml = mo.value("detailedDescriptionHtml").toString().toStdString();

        QJsonObject pinsObj = mo.value("pins").toObject();
        for (auto it = pinsObj.begin(); it != pinsObj.end(); ++it) {
            RcAstroModePin pin;
            if (it.value().isBool()) {
                pin.isBool = true;
                pin.boolValue = it.value().toBool();
                pin.numberValue = pin.boolValue ? 1.0 : 0.0;
            } else if (it.value().isDouble()) {
                pin.numberValue = it.value().toDouble();
            } else if (it.value().isString()) {
                pin.stringValue = it.value().toString().toStdString();
            }
            m.pins[it.key().toStdString()] = pin;
        }
        if (!m.name.empty()) {
            outSchema.modes.push_back(std::move(m));
        }
    }

    return !outSchema.key.empty();
}

bool RcAstroClient::queryProducts(RcAstroProductsDoc& outDoc,
                                  std::string* errorOut,
                                  const std::string& binaryOverride) {
    std::string bin = resolveBinaryPath(binaryOverride);
    if (bin.empty()) {
        if (errorOut) *errorOut = "rc-astro CLI binary not found.";
        return false;
    }

    QProcess proc;
    proc.start(QString::fromStdString(bin), QStringList{"--json"});
    if (!proc.waitForStarted(5000)) {
        if (errorOut) *errorOut = "Failed to start rc-astro binary: " + bin;
        return false;
    }
    if (!proc.waitForFinished(15000)) {
        proc.kill();
        proc.waitForFinished(2000);
        if (errorOut) *errorOut = "Timed out querying rc-astro --json.";
        return false;
    }

    QByteArray stdoutData = proc.readAllStandardOutput();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        QByteArray stderrData = proc.readAllStandardError();
        if (errorOut) {
            *errorOut = "rc-astro --json exited with code " + std::to_string(proc.exitCode()) +
                        (stderrData.isEmpty() ? "" : ": " + stderrData.trimmed().toStdString());
        }
        return false;
    }

    if (!parseProductsDocument(stdoutData, outDoc, errorOut)) {
        return false;
    }
    outDoc.binaryPath = bin;
    return true;
}

bool RcAstroClient::queryProductSchema(const std::string& productKey,
                                       RcAstroProductSchema& outSchema,
                                       std::string* errorOut,
                                       const std::string& binaryOverride,
                                       int knownSchemaVersion) {
    std::string bin = resolveBinaryPath(binaryOverride);
    if (bin.empty()) {
        if (errorOut) *errorOut = "rc-astro CLI binary not found.";
        return false;
    }

    QStringList args;
    args << QString::fromStdString(productKey) << "--json";
    if (knownSchemaVersion >= 6) {
        args << "--host" << QString::fromStdString(hostIdentifier());
    }

    QProcess proc;
    proc.start(QString::fromStdString(bin), args);
    if (!proc.waitForStarted(5000)) {
        if (errorOut) *errorOut = "Failed to start rc-astro binary: " + bin;
        return false;
    }
    if (!proc.waitForFinished(15000)) {
        proc.kill();
        proc.waitForFinished(2000);
        if (errorOut) *errorOut = "Timed out querying rc-astro " + productKey + " --json.";
        return false;
    }

    QByteArray stdoutData = proc.readAllStandardOutput();
    if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
        QByteArray stderrData = proc.readAllStandardError();
        if (errorOut) {
            *errorOut = "rc-astro " + productKey + " --json exited with code " + std::to_string(proc.exitCode()) +
                        (stderrData.isEmpty() ? "" : ": " + stderrData.trimmed().toStdString());
        }
        return false;
    }

    if (!parseProductSchemaDocument(stdoutData, outSchema, errorOut)) {
        return false;
    }
    outSchema.binaryPath = bin;
    return true;
}

bool RcAstroClient::runLicenseCommand(const QStringList& licenseArgs,
                                      RcAstroLicenseReport& outReport,
                                      std::string* errorOut,
                                      const std::string& binaryOverride,
                                      int knownSchemaVersion) {
    std::string bin = resolveBinaryPath(binaryOverride);
    if (bin.empty()) {
        if (errorOut) *errorOut = "rc-astro CLI binary not found.";
        return false;
    }

    QStringList args;
    args << "license";
    args.append(licenseArgs);
    if (!args.contains("--json")) {
        args << "--json";
    }
    if (knownSchemaVersion >= 6 && !args.contains("--host")) {
        args << "--host" << QString::fromStdString(hostIdentifier());
    }

    QProcess proc;
    proc.start(QString::fromStdString(bin), args);
    if (!proc.waitForStarted(5000)) {
        if (errorOut) *errorOut = "Failed to start rc-astro binary: " + bin;
        return false;
    }
    if (!proc.waitForFinished(60000)) {
        proc.kill();
        proc.waitForFinished(2000);
        if (errorOut) *errorOut = "Timed out running rc-astro license command.";
        return false;
    }

    QByteArray stdoutData = proc.readAllStandardOutput();
    QByteArray stderrData = proc.readAllStandardError();
    bool gotReport = false;
    std::string lastError;

    const QList<QByteArray> lines = stdoutData.split('\n');
    for (const QByteArray& rawLine : lines) {
        QByteArray line = rawLine.trimmed();
        if (line.isEmpty()) continue;
        QJsonParseError perr;
        QJsonDocument doc = QJsonDocument::fromJson(line, &perr);
        if (perr.error != QJsonParseError::NoError || !doc.isObject()) continue;

        QJsonObject obj = doc.object();
        QString ev = obj.value("event").toString();
        if (ev == "error") {
            lastError = obj.value("message").toString().toStdString();
        } else if (ev == "info" && obj.value("topic").toString() == "licenseReport") {
            gotReport = true;
            outReport = RcAstroLicenseReport{};
            outReport.operation = obj.value("operation").toString().toStdString();
            outReport.computer = obj.value("computer").toString().toStdString();
            if (obj.contains("account") && obj.value("account").isObject()) {
                outReport.accountEmail = obj.value("account").toObject().value("email").toString().toStdString();
            }
            outReport.activationUrl = obj.value("activationUrl").toString().toStdString();

            for (const QJsonValue& evVal : obj.value("licenseStatus").toArray()) {
                if (!evVal.isObject()) continue;
                QJsonObject eo = evVal.toObject();
                RcAstroLicenseEntry e;
                e.product = eo.value("product").toString().toStdString();
                e.name = eo.value("name").toString().toStdString();
                e.status = eo.value("status").toString().toStdString();
                e.message = eo.value("message").toString().toStdString();
                e.command = eo.value("command").toString().toStdString();
                e.action = eo.value("action").toString().toStdString();
                if (eo.contains("daysLeft") && eo.value("daysLeft").isDouble()) {
                    e.daysLeft = eo.value("daysLeft").toInt(-1);
                }
                if (eo.contains("mlVersion") && eo.value("mlVersion").isDouble()) {
                    e.mlVersion = eo.value("mlVersion").toDouble(0.0);
                }
                outReport.entries.push_back(std::move(e));
            }

            if (obj.contains("attention") && obj.value("attention").isObject()) {
                QJsonObject ao = obj.value("attention").toObject();
                outReport.attention.present = true;
                outReport.attention.reason = ao.value("reason").toString().toStdString();
                outReport.attention.message = ao.value("message").toString().toStdString();
                outReport.attention.command = ao.value("command").toString().toStdString();
            }
        }
    }

    if (!lastError.empty() && errorOut) {
        *errorOut = lastError;
    } else if (proc.exitCode() != 0 && !gotReport && errorOut) {
        *errorOut = stderrData.isEmpty()
                        ? ("rc-astro license exited with code " + std::to_string(proc.exitCode()))
                        : stderrData.trimmed().toStdString();
    }

    return gotReport || (proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0);
}

QStringList RcAstroClient::buildRunArguments(const RcAstroProductSchema& schema,
                                             const std::string& inputPath,
                                             const std::string& outputPath,
                                             const std::map<std::string, std::string>& config,
                                             int schemaVersion) {
    QStringList args;
    args << QString::fromStdString(schema.key)
         << QString::fromStdString(inputPath)
         << "-o" << QString::fromStdString(outputPath)
         << "--json";

    if (schemaVersion >= 6) {
        args << "--host" << QString::fromStdString(hostIdentifier());
    }

    // Compute device (only emit when schema advertises devices or user explicitly set device)
    auto devIt = config.find("device");
    std::string device;
    if (devIt != config.end()) {
        device = devIt->second;
    } else if (!schema.devices.empty()) {
        device = Preferences::instance().getRcAstroDevice();
    }
    if (!device.empty() && device != "auto") {
        args << "--device" << QString::fromStdString(device);
    }

    // Optional ML version override
    auto mlIt = config.find("ml_version");
    if (mlIt != config.end() && !mlIt->second.empty() && mlIt->second != "0" && mlIt->second != "latest") {
        args << "--ml-version" << QString::fromStdString(mlIt->second);
    }

    // Collect effective parameter values for visibleIf / disabledIf evaluation
    std::map<std::string, bool> boolVals;
    std::map<std::string, double> numVals;
    std::map<std::string, std::string> strVals;

    for (const auto& p : schema.parameters) {
        std::string cfgKey = "param_" + p.name;
        auto it = config.find(cfgKey);
        if (it == config.end()) {
            it = config.find(p.name);
        }

        if (p.type == "bool") {
            bool v = (it != config.end()) ? parseBoolString(it->second, p.defaultBool) : p.defaultBool;
            boolVals[p.name] = v;
            numVals[p.name] = v ? 1.0 : 0.0;
        } else if (p.type == "enum") {
            std::string v = (it != config.end()) ? it->second : p.defaultString;
            strVals[p.name] = v;
        } else {
            double v = p.defaultNumber;
            if (it != config.end() && !it->second.empty()) {
                try {
                    v = std::stod(it->second);
                } catch (...) {
                    v = p.defaultNumber;
                }
            }
            numVals[p.name] = v;
        }
    }

    // Engaged mode (mutually exclusive preset)
    std::set<std::string> pinnedParams;
    auto modeIt = config.find("mode");
    if (modeIt != config.end() && !modeIt->second.empty()) {
        if (const RcAstroMode* mode = schema.findMode(modeIt->second)) {
            if (!mode->flag.empty()) {
                args << QString::fromStdString(mode->flag);
            }
            for (const auto& kv : mode->pins) {
                pinnedParams.insert(kv.first);
                if (kv.second.isBool) {
                    boolVals[kv.first] = kv.second.boolValue;
                    numVals[kv.first] = kv.second.boolValue ? 1.0 : 0.0;
                } else if (!kv.second.stringValue.empty()) {
                    strVals[kv.first] = kv.second.stringValue;
                } else {
                    numVals[kv.first] = kv.second.numberValue;
                }
            }
        }
    }

    // Emit non-default, non-guiOnly, non-pinned, non-disabled, visible parameters
    for (const auto& p : schema.parameters) {
        if (p.guiOnly || p.flag.empty()) continue;
        if (pinnedParams.count(p.name) > 0) continue;
        if (!p.visibleIf.empty() && !evaluateCondition(p.visibleIf, boolVals, numVals, strVals)) continue;
        if (!p.disabledIf.empty() && evaluateCondition(p.disabledIf, boolVals, numVals, strVals)) continue;

        if (p.type == "bool") {
            bool v = boolVals[p.name];
            if (v == p.defaultBool) continue;
            if (v) {
                args << QString::fromStdString(p.flag);
            } else {
                args << QString::fromStdString(p.flag + "=false");
            }
        } else if (p.type == "int") {
            int v = static_cast<int>(std::llround(numVals[p.name]));
            int defInt = static_cast<int>(std::llround(p.defaultNumber));
            if (v == defInt) continue;
            args << QString::fromStdString(p.flag) << QString::number(v);
        } else if (p.type == "float") {
            double v = numVals[p.name];
            double eps = std::pow(10.0, -(p.precision + 1)) * 0.5;
            if (std::abs(v - p.defaultNumber) <= eps) continue;
            args << QString::fromStdString(p.flag) << QString::number(v, 'f', p.precision);
        } else if (p.type == "enum") {
            const std::string& v = strVals[p.name];
            if (v.empty() || v == p.defaultString) continue;
            args << QString::fromStdString(p.flag) << QString::fromStdString(v);
        }
    }

    return args;
}

} // namespace blastro
