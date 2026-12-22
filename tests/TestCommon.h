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

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include "core/Preferences.h"
#include "core/TempDirectory.h"
#include <fitsio.h>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <cmath>
#include <cassert>
#include <map>
#include <string>
#include <vector>

// Redefine assert to throw an exception so we can catch it and print the buffered log
#undef assert
#define assert(expr) \
    do { \
        if (!(expr)) { \
            throw std::runtime_error(std::string("Assertion failed: ") + #expr + " at " + __FILE__ + ":" + std::to_string(__LINE__)); \
        } \
    } while (0)

namespace blastro_test {

inline QtMessageHandler g_originalHandler = nullptr;
inline std::stringstream* g_currentLogBuffer = nullptr;

inline void silentMessageHandler(QtMsgType type, const QMessageLogContext &context, const QString &msg) {
    if (g_currentLogBuffer) {
        (*g_currentLogBuffer) << msg.toStdString() << "\n";
    } else if (g_originalHandler) {
        g_originalHandler(type, context, msg);
    }
}

inline void installSilentMessageHandler() {
    g_originalHandler = qInstallMessageHandler(silentMessageHandler);
}

inline bool approxEqual(double a, double b, double tolerance = 1e-2) {
    return std::abs(a - b) <= tolerance;
}

struct TestConfig {
    bool loaded = false;
    std::string configPath;
    std::string sirilSpccCatalogFolder;
    std::string sirilAstrometryCatalogFolder;
    std::string sirilSpccDatabaseFolder;
    std::string solveFieldBinary;
    std::string astapBinary;
    std::string referenceOscFits;
    bool enableNetworkTests = false;
};

inline std::string resolveTestRepoPath(const std::string& path) {
    if (path.empty()) return path;
    QFileInfo fi(QString::fromStdString(path));
    if (fi.isAbsolute()) return fi.absoluteFilePath().toStdString();
#ifdef BLASTRO_SOURCE_DIR
    return QDir(QStringLiteral(BLASTRO_SOURCE_DIR)).filePath(QString::fromStdString(path)).toStdString();
#else
    return fi.absoluteFilePath().toStdString();
#endif
}

inline TestConfig loadTestConfig(bool applyToPreferences = true) {
    TestConfig cfg;
    QString envPath = qEnvironmentVariable("BLASTRO_TEST_CONFIG");
    QString candidatePath = !envPath.isEmpty()
        ? envPath
        : QString::fromStdString(resolveTestRepoPath("tests/test_config.local.json"));

    QFile f(candidatePath);
    if (!f.exists() || !f.open(QIODevice::ReadOnly)) {
        return cfg;
    }

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        return cfg;
    }

    QJsonObject obj = doc.object();
    cfg.loaded = true;
    cfg.configPath = candidatePath.toStdString();
    cfg.sirilSpccCatalogFolder       = obj.value("siril_spcc_catalog_folder").toString().toStdString();
    cfg.sirilAstrometryCatalogFolder = obj.value("siril_astrometry_catalog_folder").toString().toStdString();
    cfg.sirilSpccDatabaseFolder      = obj.value("siril_spcc_database_folder").toString().toStdString();
    cfg.solveFieldBinary             = obj.value("solve_field_binary").toString().toStdString();
    cfg.astapBinary                  = obj.value("astap_binary").toString().toStdString();
    cfg.referenceOscFits             = resolveTestRepoPath(obj.value("reference_osc_fits").toString().toStdString());
    cfg.enableNetworkTests           = obj.value("enable_network_tests").toBool(false);

    if (applyToPreferences) {
        auto& prefs = blastro::Preferences::instance();
        if (!cfg.sirilSpccCatalogFolder.empty())       prefs.setSirilSpccCatalogFolder(cfg.sirilSpccCatalogFolder);
        if (!cfg.sirilAstrometryCatalogFolder.empty()) prefs.setSirilAstrometryCatalogFolder(cfg.sirilAstrometryCatalogFolder);
        if (!cfg.sirilSpccDatabaseFolder.empty())      prefs.setSirilSpccDatabaseFolder(cfg.sirilSpccDatabaseFolder);
        if (!cfg.solveFieldBinary.empty())             prefs.setSolveFieldBinaryPath(cfg.solveFieldBinary);
        if (!cfg.astapBinary.empty())                  prefs.setAstapBinaryPath(cfg.astapBinary);
    }

    return cfg;
}

inline std::map<std::string, std::string> stackConfig(
        const std::string& input, const std::string& output,
        const std::string& mode = "ram") {
    return {
        {"input_name",    input},
        {"output_name",   output},
        {"method",        "average"},
        {"rejection",     "none"},
        {"sigma_low",     "3.0"},
        {"sigma_high",    "3.0"},
        {"quantile_low",  "0.0"},
        {"quantile_high", "0.0"},
        {"stacking_mode", mode},
        {"patch_size",    "256"}
    };
}

inline void createDummyFitsWithHeader(const std::string& filepath,
                                      const std::string& type,
                                      double exposure,
                                      const std::string& filter,
                                      bool addStars = false,
                                      double gain = 100.0,
                                      float bgOverride = -1.0f) {
    long naxes[2] = { 512, 512 };
    fitsfile* fptr = nullptr;
    int status = 0;
    std::string writePath = "!" + filepath;
    if (fits_create_file(&fptr, writePath.c_str(), &status) != 0 ||
        fits_create_img(fptr, FLOAT_IMG, 2, naxes, &status) != 0) {
        if (fptr) {
            int s = 0;
            fits_close_file(fptr, &s);
        }
        throw std::runtime_error("CFITSIO failed to create dummy FITS: " + filepath);
    }
    struct FitsGuard {
        fitsfile* f = nullptr;
        ~FitsGuard() {
            if (f) {
                int s = 0;
                fits_close_file(f, &s);
            }
        }
    } guard{fptr};

    fits_update_key(fptr, TSTRING, "IMAGETYP", const_cast<char*>(type.c_str()), "Image type", &status);
    fits_update_key(fptr, TDOUBLE, "EXPTIME", &exposure, "Exposure time", &status);
    fits_update_key(fptr, TSTRING, "FILTER", const_cast<char*>(filter.c_str()), "Filter name", &status);
    int bin = 1;
    fits_update_key(fptr, TINT, "XBINNING", &bin, "Binning X", &status);
    fits_update_key(fptr, TINT, "YBINNING", &bin, "Binning Y", &status);
    if (gain >= 0.0) {
        fits_update_key(fptr, TDOUBLE, "GAIN", &gain, "Gain", &status);
    }

    float bg = 0.01f;
    if (bgOverride >= 0.0f) bg = bgOverride;
    else if (type == "BIAS") bg = 0.1f;
    else if (type == "DARK") bg = 0.2f;
    else if (type == "FLAT") bg = 0.5f;
    else if (type == "LIGHT") bg = 0.3f;

    std::vector<float> arrayData(512 * 512, bg);

    if (addStars) {
        struct StarDef { double x, y, peak, fwhm; };
        std::vector<StarDef> stars = {
            {100.0, 100.0, 50.0, 3.5},
            {120.0, 350.0, 75.0, 4.0},
            {350.0, 150.0, 100.0, 3.0},
            {400.0, 400.0, 120.0, 4.5},
            {256.0, 256.0, 60.0, 3.8}
        };
        for (const auto& s : stars) {
            int r = static_cast<int>(std::ceil(s.fwhm * 3));
            double sigma2 = (s.fwhm / 2.3548) * (s.fwhm / 2.3548);
            int x0 = std::max(0, static_cast<int>(s.x) - r);
            int x1 = std::min(511, static_cast<int>(s.x) + r);
            int y0 = std::max(0, static_cast<int>(s.y) - r);
            int y1 = std::min(511, static_cast<int>(s.y) + r);
            for (int py = y0; py <= y1; ++py) {
                for (int px = x0; px <= x1; ++px) {
                    double dx = px - s.x;
                    double dy = py - s.y;
                    arrayData[py * 512 + px] += static_cast<float>(s.peak * std::exp(-(dx*dx + dy*dy) / (2.0 * sigma2)));
                }
            }
        }
    }
    if (fits_write_img(fptr, TFLOAT, 1, 512 * 512, arrayData.data(), &status) != 0) {
        throw std::runtime_error("CFITSIO failed to write dummy FITS pixels: " + filepath);
    }
}

} // namespace blastro_test

using blastro_test::approxEqual;
using blastro_test::stackConfig;
using blastro_test::createDummyFitsWithHeader;

#define RUN_TEST(testFunc) \
    do { \
        std::cout << "Running " << #testFunc << "..." << std::flush; \
        std::stringstream buffer; \
        std::streambuf *oldOut = std::cout.rdbuf(buffer.rdbuf()); \
        std::streambuf *oldErr = std::cerr.rdbuf(buffer.rdbuf()); \
        blastro_test::g_currentLogBuffer = &buffer; \
        try { \
            testFunc(); \
            blastro::TempDirectory::cleanup(); \
            std::cout.rdbuf(oldOut); \
            std::cerr.rdbuf(oldErr); \
            blastro_test::g_currentLogBuffer = nullptr; \
            std::cout << " PASSED" << std::endl; \
        } catch (const std::exception& e) { \
            blastro::TempDirectory::cleanup(); \
            std::cout.rdbuf(oldOut); \
            std::cerr.rdbuf(oldErr); \
            blastro_test::g_currentLogBuffer = nullptr; \
            std::cout << " FAILED" << std::endl; \
            std::cerr << "--- TEST OUTPUT ---" << std::endl; \
            std::cerr << buffer.str() << std::endl; \
            std::cerr << "Exception: " << e.what() << std::endl; \
            std::exit(1); \
        } catch (...) { \
            blastro::TempDirectory::cleanup(); \
            std::cout.rdbuf(oldOut); \
            std::cerr.rdbuf(oldErr); \
            blastro_test::g_currentLogBuffer = nullptr; \
            std::cout << " FAILED" << std::endl; \
            std::cerr << "--- TEST OUTPUT ---" << std::endl; \
            std::cerr << buffer.str() << std::endl; \
            std::cerr << "Unknown Exception caught" << std::endl; \
            std::exit(1); \
        } \
    } while(0)
