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
#include <string>
#include <mutex>
#include <vector>

namespace blastro {

class Preferences {
public:
    static Preferences& instance();

    // Getters and setters
    std::string getPclModuleFolder() const;
    void setPclModuleFolder(const std::string& path);

    std::string getPclLibFolder() const;
    void setPclLibFolder(const std::string& path);

    std::string getPclLibraryFolder() const;
    void setPclLibraryFolder(const std::string& path);

    bool getPclPreloadLibDir() const;
    void setPclPreloadLibDir(bool preload);

    std::string getPclTensorflowDownloadUrl() const;
    void setPclTensorflowDownloadUrl(const std::string& url);

    std::string getTemporaryFolder() const;
    void setTemporaryFolder(const std::string& path);

    std::string getProcessFolderName() const;
    void setProcessFolderName(const std::string& name);

    // Expands a process/cache directory template (default "{workdir}/process").
    // "{workdir}" expands to workdir (or QDir::currentPath() when empty).
    // Relative paths without "{workdir}" resolve relative to workdir; absolute paths are used as-is.
    static std::string expandProcessDirTemplate(const std::string& tmpl, const std::string& workdir = "");
    std::string resolveProcessDir(const std::string& workdir = "") const;

    int getThreadCount() const;
    void setThreadCount(int count);

    std::string getStackingMode() const;
    void setStackingMode(const std::string& mode);

    int getMaxRamUsage() const;
    void setMaxRamUsage(int gb);

    std::vector<std::string> getUpdateRepositories() const;
    void setUpdateRepositories(const std::vector<std::string>& repos);

    std::string getAstapBinaryPath() const;
    void setAstapBinaryPath(const std::string& path);

    std::string getSolveFieldBinaryPath() const;
    void setSolveFieldBinaryPath(const std::string& path);

    std::string getRcAstroBinaryPath() const;
    void setRcAstroBinaryPath(const std::string& path);

    std::string getRcAstroDevice() const;
    void setRcAstroDevice(const std::string& device);

    // Resolves the effective rc-astro CLI binary path: uses configured path if set
    // (or searches PATH if it is a bare executable name), otherwise searches PATH for "rc-astro".
    std::string resolveRcAstroBinaryPath() const;

    // Generalized schema-driven CLI plugin settings (wire-compatible with RC-Astro CLI v6)
    std::string getCliPluginFolder() const;
    void setCliPluginFolder(const std::string& path);

    std::vector<std::string> getCliPluginBinaries() const;
    void setCliPluginBinaries(const std::vector<std::string>& paths);

    // Resolves all unique executable CLI plugin binaries: rc-astro (if found),
    // configured cliPluginBinaries, and executable files in cliPluginFolder.
    std::vector<std::string> resolveAllCliPluginBinaries() const;

    // StarNet & GraXpert optional external CLI tool settings
    std::string getStarNetBinaryPath() const;
    void setStarNetBinaryPath(const std::string& path);
    std::string resolveStarNetBinaryPath() const;

    std::string getGraXpertBinaryPath() const;
    void setGraXpertBinaryPath(const std::string& path);
    bool getGraXpertUseGpu() const;
    void setGraXpertUseGpu(bool useGpu);
    std::string resolveGraXpertBinaryPath() const;

    float getHistogramLineWidth() const;
    void setHistogramLineWidth(float width);

    bool getInterpolateZoomedPixels() const;
    void setInterpolateZoomedPixels(bool interpolate);

    std::string getDefaultCfaPreviewMode() const;
    void setDefaultCfaPreviewMode(const std::string& mode);

    bool getSnapImageTiles() const;
    void setSnapImageTiles(bool snap);

    // Catalog mirror configurations
    std::string getApassPrimaryUrl() const;
    void setApassPrimaryUrl(const std::string& url);

    std::string getApassBackupUrl() const;
    void setApassBackupUrl(const std::string& url);

    std::string getGaiaPrimaryUrl() const;
    void setGaiaPrimaryUrl(const std::string& url);

    std::string getGaiaBackupUrl() const;
    void setGaiaBackupUrl(const std::string& url);

    // Local & remote Siril catalog / SPCC database settings
    std::string getSirilAstrometryCatalogFolder() const;
    void setSirilAstrometryCatalogFolder(const std::string& path);

    std::string getSirilSpccCatalogFolder() const;
    void setSirilSpccCatalogFolder(const std::string& path);

    std::string getSirilSpccDatabaseFolder() const;
    void setSirilSpccDatabaseFolder(const std::string& path);

    std::string getSirilRemotePrimaryUrl() const;
    void setSirilRemotePrimaryUrl(const std::string& url);

    std::string getSirilRemoteBackupUrl() const;
    void setSirilRemoteBackupUrl(const std::string& url);

    // Save and load
    void load();
    void save();

private:
    Preferences();
    ~Preferences() = default;

    std::string m_pclModuleFolder;
    std::string m_pclLibFolder;
    std::string m_pclLibraryFolder;
    bool m_pclPreloadLibDir;
    std::string m_pclTensorflowDownloadUrl;
    std::string m_temporaryFolder;
    std::string m_processFolderName;
    int m_threadCount;
    std::string m_stackingMode;
    int m_maxRamUsage;
    std::vector<std::string> m_updateRepositories;
    std::string m_astapBinaryPath;
    std::string m_solveFieldBinaryPath;
    std::string m_rcAstroBinaryPath;
    std::string m_rcAstroDevice;
    std::string m_cliPluginFolder;
    std::vector<std::string> m_cliPluginBinaries;
    std::string m_starNetBinaryPath;
    std::string m_graXpertBinaryPath;
    bool m_graXpertUseGpu = true;
    float m_histogramLineWidth;
    bool m_interpolateZoomedPixels = false;
    std::string m_defaultCfaPreviewMode = "off";
    bool m_snapImageTiles = true;

    std::string m_apassPrimaryUrl;
    std::string m_apassBackupUrl;
    std::string m_gaiaPrimaryUrl;
    std::string m_gaiaBackupUrl;

    std::string m_sirilAstrometryCatalogFolder;
    std::string m_sirilSpccCatalogFolder;
    std::string m_sirilSpccDatabaseFolder;
    std::string m_sirilRemotePrimaryUrl;
    std::string m_sirilRemoteBackupUrl;

    mutable std::mutex m_mutex;
};

} // namespace blastro
