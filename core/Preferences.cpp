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

#include "Preferences.h"
#include <QSettings>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>
#include <set>
#include <thread>

namespace blastro {

Preferences& Preferences::instance() {
    static Preferences inst;
    return inst;
}

Preferences::Preferences() {
    // Default values pointing to AppConfigLocation (~/.config/BLastro on Linux)
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    if (configDir.isEmpty()) {
        configDir = QDir::homePath() + "/.config/BLastro";
    }
    m_pclModuleFolder = QDir(configDir).filePath("plugins/bin").toStdString();
    m_pclLibFolder = QDir(configDir).filePath("plugins/lib").toStdString();
    m_pclLibraryFolder = QDir(configDir).filePath("plugins/library").toStdString();
    m_pclPreloadLibDir = false;
    m_pclTensorflowDownloadUrl = "https://download.starnetastro.com/pixinsight/legacy/tensorflow-runtime/pixinsight_tensorflow_runtime_linux_TF_x64.zip";
    m_temporaryFolder = "/tmp";
    m_processFolderName = "{workdir}/process";
    
    // Default thread count to hardware concurrency
    unsigned int cores = std::thread::hardware_concurrency();
    m_threadCount = (cores > 0) ? static_cast<int>(cores) : 4;
    m_stackingMode = "ram";
    m_maxRamUsage = 16;
    m_updateRepositories = { "https://pixinsight.deepsnrastro.com/" };
    m_astapBinaryPath = "/usr/bin/astap";
    m_solveFieldBinaryPath = "/usr/bin/solve-field";
    m_rcAstroBinaryPath = "";
    m_rcAstroDevice = "auto";
    m_cliPluginFolder = QDir(configDir).filePath("cli_plugins").toStdString();
    m_cliPluginBinaries.clear();
    m_starNetBinaryPath = "";
    m_graXpertBinaryPath = "";
    m_graXpertUseGpu = true;
    m_histogramLineWidth = 1.5f;
    m_interpolateZoomedPixels = false;
    m_snapImageTiles = true;

    m_apassPrimaryUrl = "https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync";
    m_apassBackupUrl = "https://tapvizier.u-strasbg.fr/TAPVizieR/tap/sync";
    m_gaiaPrimaryUrl = "https://tapvizier.cds.unistra.fr/TAPVizieR/tap/sync";
    m_gaiaBackupUrl = "https://tapvizier.u-strasbg.fr/TAPVizieR/tap/sync";

    m_sirilAstrometryCatalogFolder = "";
    m_sirilSpccCatalogFolder = "";
    m_sirilSpccDatabaseFolder = "";
    m_sirilRemotePrimaryUrl = "https://zenodo.org/api/records/17988559/files/siril_cat1_healpix8_xpsamp_{chunk}.dat/content";
    m_sirilRemoteBackupUrl = "https://huggingface.co/datasets/siril-spcc/gaia/resolve/main/siril_cat1_healpix8_xpsamp_{chunk}.dat";
    
    load();
}

std::string Preferences::getPclModuleFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pclModuleFolder;
}

void Preferences::setPclModuleFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pclModuleFolder = path;
}

std::string Preferences::getPclLibFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pclLibFolder;
}

void Preferences::setPclLibFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pclLibFolder = path;
}

std::string Preferences::getPclLibraryFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pclLibraryFolder;
}

void Preferences::setPclLibraryFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pclLibraryFolder = path;
}

bool Preferences::getPclPreloadLibDir() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pclPreloadLibDir;
}

void Preferences::setPclPreloadLibDir(bool preload) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pclPreloadLibDir = preload;
}

std::string Preferences::getPclTensorflowDownloadUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_pclTensorflowDownloadUrl;
}

void Preferences::setPclTensorflowDownloadUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pclTensorflowDownloadUrl = url;
}

std::string Preferences::getTemporaryFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_temporaryFolder;
}

void Preferences::setTemporaryFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_temporaryFolder = path;
}

std::string Preferences::getProcessFolderName() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_processFolderName;
}

void Preferences::setProcessFolderName(const std::string& name) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_processFolderName = name;
}

std::string Preferences::expandProcessDirTemplate(const std::string& tmpl, const std::string& workdir) {
    QString baseDir = workdir.empty() ? QDir::currentPath() : QDir::cleanPath(QString::fromStdString(workdir));
    QString raw = QString::fromStdString(tmpl).trimmed();
    if (raw.isEmpty()) {
        raw = "{workdir}/process";
    }
    raw.replace("{workdir}", baseDir);
    QFileInfo fi(raw);
    if (fi.isAbsolute()) {
        return QDir::cleanPath(raw).toStdString();
    }
    return QDir::cleanPath(QDir(baseDir).filePath(raw)).toStdString();
}

std::string Preferences::resolveProcessDir(const std::string& workdir) const {
    std::string tmpl = getProcessFolderName();
    return expandProcessDirTemplate(tmpl, workdir);
}

int Preferences::getThreadCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_threadCount;
}

void Preferences::setThreadCount(int count) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_threadCount = count;
}

std::string Preferences::getStackingMode() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_stackingMode;
}

void Preferences::setStackingMode(const std::string& mode) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_stackingMode = mode;
}

int Preferences::getMaxRamUsage() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_maxRamUsage;
}

void Preferences::setMaxRamUsage(int gb) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_maxRamUsage = gb;
}

std::vector<std::string> Preferences::getUpdateRepositories() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_updateRepositories;
}

void Preferences::setUpdateRepositories(const std::vector<std::string>& repos) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_updateRepositories = repos;
}

std::string Preferences::getAstapBinaryPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_astapBinaryPath;
}

void Preferences::setAstapBinaryPath(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_astapBinaryPath = path;
}

std::string Preferences::getSolveFieldBinaryPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_solveFieldBinaryPath;
}

void Preferences::setSolveFieldBinaryPath(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_solveFieldBinaryPath = path;
}

std::string Preferences::getRcAstroBinaryPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_rcAstroBinaryPath;
}

void Preferences::setRcAstroBinaryPath(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rcAstroBinaryPath = path;
}

std::string Preferences::getRcAstroDevice() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_rcAstroDevice;
}

void Preferences::setRcAstroDevice(const std::string& device) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_rcAstroDevice = device.empty() ? "auto" : device;
}

std::string Preferences::resolveRcAstroBinaryPath() const {
    std::string configured = getRcAstroBinaryPath();
    QString qConfigured = QString::fromStdString(configured).trimmed();
    if (!qConfigured.isEmpty()) {
        QFileInfo fi(qConfigured);
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.absoluteFilePath().toStdString();
        }
        QString found = QStandardPaths::findExecutable(qConfigured);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
        return "";
    }
    QString found = QStandardPaths::findExecutable("rc-astro");
    if (!found.isEmpty()) {
        return found.toStdString();
    }
    return "";
}

std::string Preferences::getCliPluginFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cliPluginFolder;
}

void Preferences::setCliPluginFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cliPluginFolder = path;
}

std::vector<std::string> Preferences::getCliPluginBinaries() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_cliPluginBinaries;
}

void Preferences::setCliPluginBinaries(const std::vector<std::string>& paths) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_cliPluginBinaries = paths;
}

std::vector<std::string> Preferences::resolveAllCliPluginBinaries() const {
    std::vector<std::string> result;
    std::set<std::string> seenCanonical;

    auto addIfExecutable = [&](const QString& rawPath) {
        QString trimmed = rawPath.trimmed();
        if (trimmed.isEmpty()) return;
        QString resolved;
        QFileInfo fi(trimmed);
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            resolved = fi.absoluteFilePath();
        } else {
            QString found = QStandardPaths::findExecutable(trimmed);
            if (!found.isEmpty()) {
                resolved = found;
            }
        }
        if (resolved.isEmpty()) return;
        QFileInfo rfi(resolved);
        QString canon = rfi.canonicalFilePath();
        if (canon.isEmpty()) canon = rfi.absoluteFilePath();
        std::string canonStr = canon.toStdString();
        if (seenCanonical.insert(canonStr).second) {
            result.push_back(resolved.toStdString());
        }
    };

    // 1. RC-Astro CLI (if configured or on PATH)
    std::string rcBin = resolveRcAstroBinaryPath();
    if (!rcBin.empty()) {
        addIfExecutable(QString::fromStdString(rcBin));
    }

    // 2. Explicitly configured CLI plugin binaries
    for (const auto& entry : getCliPluginBinaries()) {
        addIfExecutable(QString::fromStdString(entry));
    }

    // 3. Auto-discovered executables in CliPluginFolder (direct children + 1-level subdirs)
    std::string folder = getCliPluginFolder();
    if (!folder.empty()) {
        QDir dir(QString::fromStdString(folder));
        if (dir.exists()) {
            const QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
            for (const QFileInfo& info : entries) {
                if (info.isFile() && info.isExecutable()) {
                    addIfExecutable(info.absoluteFilePath());
                } else if (info.isDir() && info.fileName() != "rsc") {
                    QDir subDir(info.absoluteFilePath());
                    const QFileInfoList subEntries = subDir.entryInfoList(QDir::Files, QDir::Name);
                    for (const QFileInfo& subInfo : subEntries) {
                        if (subInfo.isFile() && subInfo.isExecutable()) {
                            addIfExecutable(subInfo.absoluteFilePath());
                        }
                    }
                }
            }
        }
    }

    return result;
}

std::string Preferences::getStarNetBinaryPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_starNetBinaryPath;
}

void Preferences::setStarNetBinaryPath(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_starNetBinaryPath = path;
}

std::string Preferences::resolveStarNetBinaryPath() const {
    std::string configured = getStarNetBinaryPath();
    QString qConfigured = QString::fromStdString(configured).trimmed();
    if (!qConfigured.isEmpty()) {
        QFileInfo fi(qConfigured);
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.absoluteFilePath().toStdString();
        }
        QString found = QStandardPaths::findExecutable(qConfigured);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
        return "";
    }
    for (const char* candidate : {"starnet2", "starnet++", "starnetcli"}) {
        QString found = QStandardPaths::findExecutable(candidate);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
    }
    return "";
}

std::string Preferences::getGraXpertBinaryPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_graXpertBinaryPath;
}

void Preferences::setGraXpertBinaryPath(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_graXpertBinaryPath = path;
}

bool Preferences::getGraXpertUseGpu() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_graXpertUseGpu;
}

void Preferences::setGraXpertUseGpu(bool useGpu) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_graXpertUseGpu = useGpu;
}

std::string Preferences::resolveGraXpertBinaryPath() const {
    auto resolveBundleOrExec = [](const QString& raw) -> QString {
        QString trimmed = raw.trimmed();
        if (trimmed.isEmpty()) return {};
        QFileInfo fi(trimmed);
        // Resolve macOS .app bundle directory to Contents/MacOS/GraXpert
        if (fi.exists() && fi.isDir() && trimmed.endsWith(".app", Qt::CaseInsensitive)) {
            QString inner = QDir(fi.absoluteFilePath()).filePath("Contents/MacOS/GraXpert");
            QFileInfo innerFi(inner);
            if (innerFi.exists() && innerFi.isFile() && innerFi.isExecutable()) {
                return innerFi.absoluteFilePath();
            }
        }
        if (fi.exists() && fi.isFile() && fi.isExecutable()) {
            return fi.absoluteFilePath();
        }
        return QStandardPaths::findExecutable(trimmed);
    };

    std::string configured = getGraXpertBinaryPath();
    if (!configured.empty()) {
        QString found = resolveBundleOrExec(QString::fromStdString(configured));
        return found.toStdString();
    }

    for (const char* candidate : {"graxpert", "GraXpert", "GraXpert-linux", "GraXpert-win64.exe"}) {
        QString found = QStandardPaths::findExecutable(candidate);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
    }

    // Platform-standard installation paths
    QStringList fallbacks = {
        "/Applications/GraXpert.app/Contents/MacOS/GraXpert",
        "/opt/homebrew/bin/graxpert",
        "/usr/local/bin/graxpert",
        "/usr/bin/graxpert",
        "C:/Program Files/GraXpert/GraXpert.exe",
        "C:/Program Files/GraXpert/GraXpert-win64.exe"
    };
    QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty()) {
        fallbacks.prepend(QDir(localAppData).filePath("Programs/GraXpert/GraXpert.exe"));
    }
    for (const QString& path : fallbacks) {
        QString found = resolveBundleOrExec(path);
        if (!found.isEmpty()) {
            return found.toStdString();
        }
    }
    return "";
}

float Preferences::getHistogramLineWidth() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_histogramLineWidth;
}

void Preferences::setHistogramLineWidth(float width) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_histogramLineWidth = width;
}

bool Preferences::getInterpolateZoomedPixels() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_interpolateZoomedPixels;
}

void Preferences::setInterpolateZoomedPixels(bool interpolate) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_interpolateZoomedPixels = interpolate;
}

std::string Preferences::getDefaultCfaPreviewMode() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_defaultCfaPreviewMode;
}

void Preferences::setDefaultCfaPreviewMode(const std::string& mode) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (mode == "mosaic" || mode == "debayer") {
        m_defaultCfaPreviewMode = mode;
    } else {
        m_defaultCfaPreviewMode = "off";
    }
}

bool Preferences::getSnapImageTiles() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_snapImageTiles;
}

void Preferences::setSnapImageTiles(bool snap) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_snapImageTiles = snap;
}

std::string Preferences::getApassPrimaryUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_apassPrimaryUrl;
}

void Preferences::setApassPrimaryUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_apassPrimaryUrl = url;
}

std::string Preferences::getApassBackupUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_apassBackupUrl;
}

void Preferences::setApassBackupUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_apassBackupUrl = url;
}

std::string Preferences::getGaiaPrimaryUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_gaiaPrimaryUrl;
}

void Preferences::setGaiaPrimaryUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_gaiaPrimaryUrl = url;
}

std::string Preferences::getGaiaBackupUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_gaiaBackupUrl;
}

void Preferences::setGaiaBackupUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_gaiaBackupUrl = url;
}

std::string Preferences::getSirilAstrometryCatalogFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sirilAstrometryCatalogFolder;
}

void Preferences::setSirilAstrometryCatalogFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sirilAstrometryCatalogFolder = path;
}

std::string Preferences::getSirilSpccCatalogFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sirilSpccCatalogFolder;
}

void Preferences::setSirilSpccCatalogFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sirilSpccCatalogFolder = path;
}

std::string Preferences::getSirilSpccDatabaseFolder() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sirilSpccDatabaseFolder;
}

void Preferences::setSirilSpccDatabaseFolder(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sirilSpccDatabaseFolder = path;
}

std::string Preferences::getSirilRemotePrimaryUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sirilRemotePrimaryUrl;
}

void Preferences::setSirilRemotePrimaryUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sirilRemotePrimaryUrl = url;
}

std::string Preferences::getSirilRemoteBackupUrl() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sirilRemoteBackupUrl;
}

void Preferences::setSirilRemoteBackupUrl(const std::string& url) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sirilRemoteBackupUrl = url;
}

void Preferences::load() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QSettings settings("BLastro", "BLastro");
    m_pclModuleFolder = settings.value("Preferences/PclModuleFolder", QString::fromStdString(m_pclModuleFolder)).toString().toStdString();
    m_pclLibFolder = settings.value("Preferences/PclLibFolder", QString::fromStdString(m_pclLibFolder)).toString().toStdString();
    m_pclLibraryFolder = settings.value("Preferences/PclLibraryFolder", QString::fromStdString(m_pclLibraryFolder)).toString().toStdString();
    m_pclPreloadLibDir = settings.value("Preferences/PclPreloadLibDir", m_pclPreloadLibDir).toBool();
    m_pclTensorflowDownloadUrl = settings.value("Preferences/PclTensorflowDownloadUrl", QString::fromStdString(m_pclTensorflowDownloadUrl)).toString().toStdString();
    m_temporaryFolder = settings.value("Preferences/TemporaryFolder", QString::fromStdString(m_temporaryFolder)).toString().toStdString();
    m_processFolderName = settings.value("Preferences/ProcessFolderName", QString::fromStdString(m_processFolderName)).toString().toStdString();
    m_threadCount = settings.value("Preferences/ThreadCount", m_threadCount).toInt();
    m_stackingMode = settings.value("Preferences/StackingMode", QString::fromStdString(m_stackingMode)).toString().toStdString();
    m_maxRamUsage = settings.value("Preferences/MaxRamUsage", m_maxRamUsage).toInt();
    m_astapBinaryPath = settings.value("Preferences/AstapBinaryPath", QString::fromStdString(m_astapBinaryPath)).toString().toStdString();
    m_solveFieldBinaryPath = settings.value("Preferences/SolveFieldBinaryPath", QString::fromStdString(m_solveFieldBinaryPath)).toString().toStdString();
    m_rcAstroBinaryPath = settings.value("Preferences/RcAstroBinaryPath", QString::fromStdString(m_rcAstroBinaryPath)).toString().toStdString();
    m_rcAstroDevice = settings.value("Preferences/RcAstroDevice", QString::fromStdString(m_rcAstroDevice)).toString().toStdString();
    if (m_rcAstroDevice.empty()) m_rcAstroDevice = "auto";
    m_cliPluginFolder = settings.value("Preferences/CliPluginFolder", QString::fromStdString(m_cliPluginFolder)).toString().toStdString();
    QVariantList cliBins = settings.value("Preferences/CliPluginBinaries").toList();
    m_cliPluginBinaries.clear();
    for (const QVariant& v : cliBins) {
        std::string s = v.toString().trimmed().toStdString();
        if (!s.empty()) m_cliPluginBinaries.push_back(s);
    }
    m_starNetBinaryPath = settings.value("Preferences/StarNetBinaryPath", QString::fromStdString(m_starNetBinaryPath)).toString().toStdString();
    m_graXpertBinaryPath = settings.value("Preferences/GraXpertBinaryPath", QString::fromStdString(m_graXpertBinaryPath)).toString().toStdString();
    m_graXpertUseGpu = settings.value("Preferences/GraXpertUseGpu", m_graXpertUseGpu).toBool();

    m_apassPrimaryUrl = settings.value("Preferences/ApassPrimaryUrl", QString::fromStdString(m_apassPrimaryUrl)).toString().toStdString();
    m_apassBackupUrl = settings.value("Preferences/ApassBackupUrl", QString::fromStdString(m_apassBackupUrl)).toString().toStdString();
    m_gaiaPrimaryUrl = settings.value("Preferences/GaiaPrimaryUrl", QString::fromStdString(m_gaiaPrimaryUrl)).toString().toStdString();
    m_gaiaBackupUrl = settings.value("Preferences/GaiaBackupUrl", QString::fromStdString(m_gaiaBackupUrl)).toString().toStdString();

    m_sirilAstrometryCatalogFolder = settings.value("Preferences/SirilAstrometryCatalogFolder", QString::fromStdString(m_sirilAstrometryCatalogFolder)).toString().toStdString();
    m_sirilSpccCatalogFolder = settings.value("Preferences/SirilSpccCatalogFolder", QString::fromStdString(m_sirilSpccCatalogFolder)).toString().toStdString();
    m_sirilSpccDatabaseFolder = settings.value("Preferences/SirilSpccDatabaseFolder", QString::fromStdString(m_sirilSpccDatabaseFolder)).toString().toStdString();
    m_sirilRemotePrimaryUrl = settings.value("Preferences/SirilRemotePrimaryUrl", QString::fromStdString(m_sirilRemotePrimaryUrl)).toString().toStdString();
    m_sirilRemoteBackupUrl = settings.value("Preferences/SirilRemoteBackupUrl", QString::fromStdString(m_sirilRemoteBackupUrl)).toString().toStdString();

    m_astapBinaryPath = settings.value("astrometry/astap_binary", QString::fromStdString(m_astapBinaryPath)).toString().toStdString();
    m_solveFieldBinaryPath = settings.value("astrometry/solve_field_binary", QString::fromStdString(m_solveFieldBinaryPath)).toString().toStdString();

    QVariantList list = settings.value("Preferences/UpdateRepositories").toList();
    if (!list.isEmpty()) {
        m_updateRepositories.clear();
        for (const QVariant& v : list) {
            m_updateRepositories.push_back(v.toString().toStdString());
        }
    }
    
    m_histogramLineWidth = settings.value("ui/histogram_line_width", 1.5).toFloat();
    m_interpolateZoomedPixels = settings.value("ui/interpolate_zoomed_pixels", false).toBool();
    std::string cfaMode = settings.value("ui/default_cfa_preview_mode", "off").toString().toStdString();
    m_defaultCfaPreviewMode = (cfaMode == "mosaic" || cfaMode == "debayer") ? cfaMode : "off";
    m_snapImageTiles = settings.value("ui/snap_image_tiles", true).toBool();
}

void Preferences::save() {
    std::lock_guard<std::mutex> lock(m_mutex);
    QSettings settings("BLastro", "BLastro");
    settings.setValue("Preferences/PclModuleFolder", QString::fromStdString(m_pclModuleFolder));
    settings.setValue("Preferences/PclLibFolder", QString::fromStdString(m_pclLibFolder));
    settings.setValue("Preferences/PclLibraryFolder", QString::fromStdString(m_pclLibraryFolder));
    settings.setValue("Preferences/PclPreloadLibDir", m_pclPreloadLibDir);
    settings.setValue("Preferences/PclTensorflowDownloadUrl", QString::fromStdString(m_pclTensorflowDownloadUrl));
    settings.setValue("Preferences/TemporaryFolder", QString::fromStdString(m_temporaryFolder));
    settings.setValue("Preferences/ProcessFolderName", QString::fromStdString(m_processFolderName));
    settings.setValue("Preferences/ThreadCount", m_threadCount);
    settings.setValue("Preferences/StackingMode", QString::fromStdString(m_stackingMode));
    settings.setValue("Preferences/MaxRamUsage", m_maxRamUsage);
    settings.setValue("astrometry/astap_binary", QString::fromStdString(m_astapBinaryPath));
    settings.setValue("astrometry/solve_field_binary", QString::fromStdString(m_solveFieldBinaryPath));
    settings.setValue("Preferences/RcAstroBinaryPath", QString::fromStdString(m_rcAstroBinaryPath));
    settings.setValue("Preferences/RcAstroDevice", QString::fromStdString(m_rcAstroDevice));
    settings.setValue("Preferences/CliPluginFolder", QString::fromStdString(m_cliPluginFolder));
    QVariantList cliBinsList;
    for (const auto& b : m_cliPluginBinaries) {
        cliBinsList.append(QString::fromStdString(b));
    }
    settings.setValue("Preferences/CliPluginBinaries", cliBinsList);
    settings.setValue("Preferences/StarNetBinaryPath", QString::fromStdString(m_starNetBinaryPath));
    settings.setValue("Preferences/GraXpertBinaryPath", QString::fromStdString(m_graXpertBinaryPath));
    settings.setValue("Preferences/GraXpertUseGpu", m_graXpertUseGpu);

    settings.setValue("Preferences/ApassPrimaryUrl", QString::fromStdString(m_apassPrimaryUrl));
    settings.setValue("Preferences/ApassBackupUrl", QString::fromStdString(m_apassBackupUrl));
    settings.setValue("Preferences/GaiaPrimaryUrl", QString::fromStdString(m_gaiaPrimaryUrl));
    settings.setValue("Preferences/GaiaBackupUrl", QString::fromStdString(m_gaiaBackupUrl));

    settings.setValue("Preferences/SirilAstrometryCatalogFolder", QString::fromStdString(m_sirilAstrometryCatalogFolder));
    settings.setValue("Preferences/SirilSpccCatalogFolder", QString::fromStdString(m_sirilSpccCatalogFolder));
    settings.setValue("Preferences/SirilSpccDatabaseFolder", QString::fromStdString(m_sirilSpccDatabaseFolder));
    settings.setValue("Preferences/SirilRemotePrimaryUrl", QString::fromStdString(m_sirilRemotePrimaryUrl));
    settings.setValue("Preferences/SirilRemoteBackupUrl", QString::fromStdString(m_sirilRemoteBackupUrl));

    QVariantList reposList;
    for (const auto& r : m_updateRepositories) {
        reposList.append(QString::fromStdString(r));
    }
    settings.setValue("Preferences/UpdateRepositories", reposList);
    
    settings.setValue("ui/histogram_line_width", static_cast<double>(m_histogramLineWidth));
    settings.setValue("ui/interpolate_zoomed_pixels", m_interpolateZoomedPixels);
    settings.setValue("ui/default_cfa_preview_mode", QString::fromStdString(m_defaultCfaPreviewMode));
    settings.setValue("ui/snap_image_tiles", m_snapImageTiles);
}

} // namespace blastro
